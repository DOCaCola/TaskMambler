#include "system/process_collector.hpp"
#include "model/ui_text.hpp"
#include "system/app_tile.hpp"
#include "system/file_version.hpp"
#include "system/handles.hpp"
#include "system/resource_shortage.hpp"
#include <appmodel.h>
#include <dwmapi.h>
#include <propsys.h>
#include <propvarutil.h>
#include <sddl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <limits>
#include <new>
#include <unordered_set>

namespace TaskMambler {
namespace {

// The System interrupts row stands for the time all processors spend in deferred procedure calls
// and interrupts. No process has its ID, and no process key has its stamp, which starts the
// stamps of processes at 2.
constexpr std::uint32_t SystemInterruptsId = 1;
constexpr std::uint64_t SystemInterruptsKey = (1ull << 32) | SystemInterruptsId;
constexpr std::uint32_t SystemProcessId = 4;
// The System Idle Process's key: process ID 0 with stamp 0, which no other process has.
constexpr std::uint64_t IdleProcessKey = 0;
// Window keys have the top bit set, which process keys never have.
constexpr std::uint64_t WindowKeyFlag = 1ull << 63;
// The z-order bands whose windows the application looks at (ZBID_DESKTOP, ZBID_UIACCESS,
// ZBID_IMMERSIVE_INACTIVEMOBODY and ZBID_SYSTEM_TOOLS).
constexpr DWORD DesktopBand = 1;
constexpr DWORD AccessibilityBand = 2;
constexpr DWORD InactiveAppBand = 8;
constexpr DWORD SystemToolsBand = 16;
// The window composition attribute that tells whether the Shell ever showed a window
// (WCA_EVER_UNCLOAKED).
constexpr DWORD EverUncloakedAttribute = 21;
constexpr double TimeUnitsPerSecond = 1e7;
constexpr std::size_t PathCapacity = 32768;
// PKEY_Software_Publisher, which the application reads an immersive process's publisher with.
constexpr PROPERTYKEY SoftwarePublisher{{0x841e4f90, 0xff59, 0x4d16, {0x89, 0x47, 0xe8, 0x1b, 0xbf, 0xfa, 0xb3, 0x6d}}, 2};
// The application compatibility data of a process holds the GUID of the operating system
// context it runs in at this offset. A GUID whose first value is zero means none.
constexpr std::size_t CompatibilityContextOffset = 2064;
// The contexts of the compatibility manifest's supportedOS entries. The current context
// (Windows 10 and 11, 8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a) shows nothing.
constexpr std::array<std::pair<GUID, TOperatingSystemContext>, 5> CompatibilityContexts{{
    {{0x1f676c76, 0x80e1, 0x4239, {0x95, 0xbb, 0x83, 0xd0, 0xf6, 0xd0, 0xda, 0x78}}, TOperatingSystemContext::Windows81},
    {{0x4a2f28e3, 0x53b9, 0x4441, {0xba, 0x9c, 0xd6, 0x9d, 0x4a, 0x4a, 0x6e, 0x38}}, TOperatingSystemContext::Windows8},
    {{0x35138b9a, 0x5d96, 0x4fbd, {0x8e, 0x2d, 0xa2, 0x44, 0x02, 0x25, 0xf9, 0x3a}}, TOperatingSystemContext::Windows7},
    {{0xe2011457, 0x1546, 0x43c5, {0xa5, 0xfe, 0x00, 0x8d, 0xee, 0xe3, 0xd3, 0xf0}}, TOperatingSystemContext::WindowsVista},
    {{0xbeb1b341, 0x6837, 0x4c83, {0x83, 0x66, 0x2b, 0x45, 0x1e, 0x7c, 0xe6, 0x9b}}, TOperatingSystemContext::WindowsXp},
}};
// The notification state that holds the Windows Information Protection enforcement level
// (WNF_ENTR_EDPENFORCEMENTLEVEL_CACHED_POLICY_VALUE_CHANGED).
constexpr std::uint64_t EnforcementLevelState = 0x13920028a3bd5c75;

// The context EdpGetContextForProcess returns (EDP_CONTEXT of edputil).
struct TEdpContext {
    DWORD States;
    UINT EnterpriseIdCount;
    PWSTR EnterpriseIdForUiEnforcement;
    PWSTR EnterpriseIds[1];
};
// EDP_CONTEXT_STATES
constexpr DWORD EdpExempt = 0x1, EdpEnlightened = 0x2, EdpUnenlightened = 0x4, EdpPermissive = 0x8,
                EdpCopyExempt = 0x10, EdpDenied = 0x20;

std::wstring ExpandPath(const wchar_t* Path)
{
    std::array<wchar_t, MAX_PATH> Buffer{};
    ExpandEnvironmentStringsW(Path, Buffer.data(), static_cast<DWORD>(Buffer.size()));
    return Buffer.data();
}

bool EqualText(std::wstring_view A, std::wstring_view B)
{
    return CompareStringOrdinal(A.data(), static_cast<int>(A.size()), B.data(), static_cast<int>(B.size()), TRUE) ==
           CSTR_EQUAL;
}

template <typename TFunction>
TFunction ModuleFunction(HMODULE Module, LPCSTR Export, const char* Name)
{
    const auto Function = reinterpret_cast<TFunction>(GetProcAddress(Module, Export));
    if (!Function) ThrowLastError(Name);
    return Function;
}

template <typename TFunction>
TFunction User32Function(LPCSTR Export, const char* Name)
{
    return ModuleFunction<TFunction>(GetModuleHandleW(L"user32.dll"), Export, Name);
}

template <typename TFunction>
TFunction KernelBaseFunction(const char* Name)
{
    return ModuleFunction<TFunction>(GetModuleHandleW(L"kernelbase.dll"), Name, Name);
}

std::wstring_view ViewOf(const UNICODE_STRING& Text)
{
    return {Text.Buffer, Text.Length / sizeof(wchar_t)};
}

TPriorityClass PriorityOf(LONG BasePriority)
{
    if (BasePriority >= 24) return TPriorityClass::Realtime;
    if (BasePriority >= 13) return TPriorityClass::High;
    if (BasePriority >= 10) return TPriorityClass::AboveNormal;
    if (BasePriority >= 8) return TPriorityClass::Normal;
    if (BasePriority >= 6) return TPriorityClass::BelowNormal;
    return TPriorityClass::Idle;
}

// The Shell's display name of a file, such as codex.exe while Explorer shows file name
// extensions. The application does not ask the Shell about files on the network. The name is
// empty when the Shell cannot name the file.
std::wstring ShellNameOf(const std::wstring& Path)
{
    if (PathIsNetworkPathW(Path.c_str())) return {};
    Microsoft::WRL::ComPtr<IBindCtx> Context;
    if (FAILED(CreateBindCtx(0, &Context))) return {};
    BIND_OPTS Options{sizeof(Options)};
    Context->GetBindOptions(&Options);
    Options.grfFlags = BIND_JUSTTESTEXISTENCE;
    Context->SetBindOptions(&Options);
    PIDLIST_ABSOLUTE Item = nullptr;
    if (const auto Result = SHParseDisplayName(Path.c_str(), Context.Get(), &Item, 0, nullptr); FAILED(Result)) {
        ThrowIfShortage(Result, "SHParseDisplayName");
        return {};
    }
    std::array<wchar_t, MAX_PATH> Name{};
    Microsoft::WRL::ComPtr<IShellFolder> Folder;
    PCUITEMID_CHILD Child = nullptr;
    STRRET Text{};
    if (SUCCEEDED(SHBindToParent(Item, IID_PPV_ARGS(&Folder), &Child)) &&
        SUCCEEDED(Folder->GetDisplayNameOf(Child, SHGDN_NORMAL, &Text)))
        StrRetToBufW(&Text, Child, Name.data(), static_cast<UINT>(Name.size()));
    CoTaskMemFree(Item);
    return Name.data();
}

// The name for a program without a file description: the Shell's display name of its file, else
// the file name without its extension and with its first letter in upper case, without leading
// and trailing spaces.
std::wstring DesktopNameOf(const std::wstring& Path)
{
    auto Name = ShellNameOf(Path);
    if (Name.empty()) {
        const auto FileName = std::wstring_view(Path).substr(Path.rfind(L'\\') + 1);
        Name = FileName.substr(0, FileName.rfind(L'.'));
        if (!Name.empty()) CharUpperBuffW(Name.data(), 1);
    }
    Name.erase(Name.find_last_not_of(L' ') + 1);
    Name.erase(0, Name.find_first_not_of(L' '));
    return Name;
}

// A process is suspended when every one of its threads waits for being resumed.
bool Suspended(const Nt::TProcessInformation& Process)
{
    const auto* Threads = Process.Threads();
    return Process.NumberOfThreads > 0 &&
           std::all_of(Threads, Threads + Process.NumberOfThreads, [](const Nt::TThreadInformation& Thread) {
               return Thread.WaitReason == Nt::WaitReasonSuspended;
           });
}

// The machine type the process runs as, which the Details page's Architecture column shows.
std::uint16_t MachineOf(HANDLE Process)
{
    PROCESS_MACHINE_INFORMATION Machine{};
    if (!GetProcessInformation(Process, ProcessMachineTypeInfo, &Machine, sizeof(Machine))) return 0;
    return Machine.ProcessMachine;
}

// Whether Windows runs on an ARM64 processor.
bool NativeMachineIsArm64()
{
    USHORT ProcessMachine = 0;
    USHORT NativeMachine = 0;
    return IsWow64Process2(GetCurrentProcess(), &ProcessMachine, &NativeMachine) &&
           NativeMachine == IMAGE_FILE_MACHINE_ARM64;
}

// The ARM64 build of the application reads the main image of an x64 or x86 process from the
// process's memory and marks the process as ARM64 compatible when the image's load configuration
// holds a CHPE metadata pointer, which hybrid images have. An image whose headers it cannot read,
// or whose load configuration is too short for the pointer, stays x64 or x86.
bool HybridImageOf(HANDLE Process, std::uint16_t Machine)
{
    const auto Read = [Process](std::uintptr_t Address, void* Target, std::size_t Size) {
        return ReadProcessMemory(Process, reinterpret_cast<const void*>(Address), Target, Size, nullptr) != 0;
    };
    PROCESS_BASIC_INFORMATION Basic{};
    if (NtQueryInformationProcess(Process, ProcessBasicInformation, &Basic, sizeof(Basic), nullptr) < 0) return false;
    // The ImageBaseAddress of the native PEB, which also describes the image of an x86 process.
    constexpr std::size_t PebImageBaseOffset = 2 * sizeof(void*);
    std::uintptr_t ImageBase = 0;
    if (!Read(reinterpret_cast<std::uintptr_t>(Basic.PebBaseAddress) + PebImageBaseOffset, &ImageBase,
              sizeof(ImageBase)))
        return false;
    IMAGE_DOS_HEADER DosHeader{};
    if (!Read(ImageBase, &DosHeader, sizeof(DosHeader))) return false;
    const std::uintptr_t NtHeadersAddress = ImageBase + DosHeader.e_lfanew;
    IMAGE_DATA_DIRECTORY LoadConfig{};
    std::size_t PointerOffset = 0;
    std::size_t PointerSize = 0;
    if (Machine == IMAGE_FILE_MACHINE_AMD64) {
        IMAGE_NT_HEADERS64 Headers{};
        if (!Read(NtHeadersAddress, &Headers, sizeof(Headers))) return false;
        LoadConfig = Headers.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
        PointerOffset = offsetof(IMAGE_LOAD_CONFIG_DIRECTORY64, CHPEMetadataPointer);
        PointerSize = sizeof(IMAGE_LOAD_CONFIG_DIRECTORY64::CHPEMetadataPointer);
    } else {
        IMAGE_NT_HEADERS32 Headers{};
        if (!Read(NtHeadersAddress, &Headers, sizeof(Headers))) return false;
        LoadConfig = Headers.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
        PointerOffset = offsetof(IMAGE_LOAD_CONFIG_DIRECTORY32, CHPEMetadataPointer);
        PointerSize = sizeof(IMAGE_LOAD_CONFIG_DIRECTORY32::CHPEMetadataPointer);
    }
    if (LoadConfig.VirtualAddress == 0 || LoadConfig.Size < PointerOffset + PointerSize) return false;
    std::uint64_t MetadataPointer = 0;
    return Read(ImageBase + LoadConfig.VirtualAddress + PointerOffset, &MetadataPointer, PointerSize) &&
           MetadataPointer != 0;
}

// Whether the process's power throttling state turns execution speed throttling on.
bool EfficiencyModeOf(HANDLE Process)
{
    PROCESS_POWER_THROTTLING_STATE State{.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION};
    if (!GetProcessInformation(Process, ProcessPowerThrottling, &State, sizeof(State))) return false;
    return (State.ControlMask & State.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0;
}

// A second handle to the process with the query rights alone.
TUniqueHandle QueryHandleOf(HANDLE Process)
{
    HANDLE Duplicate = nullptr;
    DuplicateHandle(GetCurrentProcess(), Process, GetCurrentProcess(), &Duplicate,
                    PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION, FALSE, 0);
    return TUniqueHandle(Duplicate);
}

std::optional<bool> ElevatedOf(HANDLE Process)
{
    HANDLE TokenHandle = nullptr;
    if (!OpenProcessToken(Process, TOKEN_QUERY, &TokenHandle)) return std::nullopt;
    const TUniqueHandle Token(TokenHandle);
    TOKEN_ELEVATION Elevation{};
    DWORD Length = 0;
    if (!GetTokenInformation(Token.get(), TokenElevation, &Elevation, sizeof(Elevation), &Length)) return std::nullopt;
    return Elevation.TokenIsElevated != 0;
}

// The capability SID of an agentic AppContainer, derived once from the capability's name. Null
// when the system cannot derive it. The SDK's import libraries other than the umbrella libraries
// lack the function, so it comes from kernelbase.dll, which exports it.
PSID AgenticAppContainerCapability()
{
    static const PSID Capability = [] {
        const auto Derive =
            KernelBaseFunction<decltype(&DeriveCapabilitySidsFromName)>("DeriveCapabilitySidsFromName");
        PSID* GroupSids = nullptr;
        PSID* CapabilitySids = nullptr;
        DWORD GroupCount = 0, CapabilityCount = 0;
        if (!Derive(L"AgenticAppContainer", &GroupSids, &GroupCount, &CapabilitySids, &CapabilityCount))
            return PSID{};
        for (DWORD Index = 0; Index < GroupCount; ++Index) LocalFree(GroupSids[Index]);
        LocalFree(GroupSids);
        // The first capability SID is kept for the life of the process.
        for (DWORD Index = 1; Index < CapabilityCount; ++Index) LocalFree(CapabilitySids[Index]);
        const PSID First = CapabilitySids[0];
        LocalFree(CapabilitySids);
        return First;
    }();
    return Capability;
}

// The process's token, duplicated as the impersonation token that CheckTokenCapability requires,
// holds the AgenticAppContainer capability.
bool HasAgenticAppContainerCapability(HANDLE Process)
{
    const auto Capability = AgenticAppContainerCapability();
    HANDLE PrimaryHandle = nullptr;
    if (!Capability || !OpenProcessToken(Process, TOKEN_QUERY | TOKEN_DUPLICATE, &PrimaryHandle)) return false;
    const TUniqueHandle Primary(PrimaryHandle);
    HANDLE ImpersonationHandle = nullptr;
    if (!DuplicateTokenEx(Primary.get(), TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation,
                          &ImpersonationHandle))
        return false;
    const TUniqueHandle Impersonation(ImpersonationHandle);
    BOOL HasCapability = FALSE;
    return CheckTokenCapability(Impersonation.get(), Capability, &HasCapability) && HasCapability;
}

// A token of an app silo is Silo, else one of an AppContainer is AgenticAppContainer with the
// agentic capability and AppContainer without. TokenIsAppSilo is newer than the SDK's token
// classes, and a system that does not know it has no silos.
TIsolation IsolationOf(HANDLE Process)
{
    constexpr auto TokenIsAppSiloClass = static_cast<TOKEN_INFORMATION_CLASS>(0x30);
    HANDLE TokenHandle = nullptr;
    if (!OpenProcessToken(Process, TOKEN_QUERY, &TokenHandle)) return TIsolation::Unknown;
    const TUniqueHandle Token(TokenHandle);
    DWORD Value = 0;
    DWORD Length = 0;
    if (GetTokenInformation(Token.get(), TokenIsAppSiloClass, &Value, sizeof(Value), &Length) && Value != 0)
        return TIsolation::Silo;
    if (!GetTokenInformation(Token.get(), TokenIsAppContainer, &Value, sizeof(Value), &Length))
        return TIsolation::Unknown;
    if (Value == 0) return TIsolation::None;
    return HasAgenticAppContainerCapability(Process) ? TIsolation::AgenticAppContainer : TIsolation::AppContainer;
}

// Data execution prevention is on unless the process's execute options enable execution of data.
// The application shows it as on when it cannot read the options.
bool DataExecutionPreventionOf(HANDLE Process)
{
    ULONG Options = 0;
    return NtQueryInformationProcess(Process, Nt::ProcessExecuteFlagsClass, &Options, sizeof(Options), nullptr) < 0 ||
           (Options & Nt::ExecuteEnable) == 0;
}

TStackProtection StackProtectionOf(HANDLE Process)
{
    PROCESS_MITIGATION_USER_SHADOW_STACK_POLICY Policy{};
    if (!GetProcessMitigationPolicy(Process, ProcessUserShadowStackPolicy, &Policy, sizeof(Policy)))
        return TStackProtection::Unknown;
    if (Policy.EnableUserShadowStackStrictMode)
        return Policy.AuditUserShadowStack ? TStackProtection::AllModulesAudit : TStackProtection::AllModules;
    if (Policy.EnableUserShadowStack)
        return Policy.AuditUserShadowStack ? TStackProtection::CompatibleModulesAudit : TStackProtection::CompatibleModules;
    return TStackProtection::Disabled;
}

TExtendedFlowGuard ExtendedFlowGuardOf(HANDLE Process)
{
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY Policy{};
    if (!GetProcessMitigationPolicy(Process, ProcessControlFlowGuardPolicy, &Policy, sizeof(Policy)))
        return TExtendedFlowGuard::Unknown;
    if (!Policy.EnableXfg) return TExtendedFlowGuard::Disabled;
    return Policy.EnableXfgAuditMode ? TExtendedFlowGuard::EnabledAudit : TExtendedFlowGuard::Enabled;
}

TDpiAwareness DpiAwarenessOf(HANDLE Process)
{
    const std::array<std::pair<DPI_AWARENESS_CONTEXT, TDpiAwareness>, 5> Contexts{{
        {DPI_AWARENESS_CONTEXT_UNAWARE, TDpiAwareness::Unaware},
        {DPI_AWARENESS_CONTEXT_SYSTEM_AWARE, TDpiAwareness::System},
        {DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE, TDpiAwareness::PerMonitor},
        {DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, TDpiAwareness::PerMonitorV2},
        {DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED, TDpiAwareness::UnawareGdiScaled},
    }};
    const auto Context = GetDpiAwarenessContextForProcess(Process);
    for (const auto& [Known, Awareness] : Contexts)
        if (AreDpiAwarenessContextsEqual(Context, Known)) return Awareness;
    return TDpiAwareness::Unavailable;
}

// The processor's time stamp counter, which the Cycle column measures the cycles of the processes
// against.
std::uint64_t TimeStampCounter()
{
    struct TThreadCycleTime {
        ULONG64 AccumulatedCycles, CurrentCycleCount;
    } Cycles{};
    NtQueryInformationThread(GetCurrentThread(), Nt::ThreadCycleTimeClass, &Cycles, sizeof(Cycles), nullptr);
    return Cycles.CurrentCycleCount;
}

// The cycles all processors spent in interrupts and deferred procedure calls.
std::uint64_t InterruptCycles()
{
    std::array<SYSTEM_PROCESSOR_CYCLE_TIME_INFORMATION, 64> Processors{};
    std::uint64_t Cycles = 0;
    const auto Groups = GetActiveProcessorGroupCount();
    for (WORD Group = 0; Group < Groups; ++Group) {
        DWORD Length = sizeof(Processors);
        if (!GetProcessorSystemCycleTime(Group, Processors.data(), &Length)) continue;
        for (std::size_t Index = 0; Index < Length / sizeof(Processors[0]); ++Index)
            Cycles += Processors[Index].CycleTime;
    }
    return Cycles;
}

// ProcessCommandLineInformation needs only limited query access. The result contains
// a UNICODE_STRING and the text it points to, usually small enough for the stack.
std::wstring CommandLineOf(HANDLE Process)
{
    alignas(UNICODE_STRING) std::array<std::byte, sizeof(UNICODE_STRING) + 512 * sizeof(wchar_t)> Local;
    TQueryBuffer Large;
    auto* Buffer = Local.data();
    ULONG Capacity = static_cast<ULONG>(Local.size());
    for (;;) {
        ULONG Needed = 0;
        const auto Status = NtQueryInformationProcess(Process, Nt::ProcessCommandLineClass, Buffer, Capacity, &Needed);
        if (Status == Nt::InfoLengthMismatch && Needed > Capacity) {
            if (!Large.TryGrow(Needed)) throw std::bad_alloc();
            Buffer = Large.Data();
            Capacity = Large.Capacity();
            continue;
        }
        if (Status < 0) {
            ThrowIfShortage(RtlNtStatusToDosError(Status), "ProcessCommandLine");
            return {};
        }
        return std::wstring(ViewOf(*reinterpret_cast<const UNICODE_STRING*>(Buffer)));
    }
}

// Whether the system stops when the process ends, as for csrss.exe.
bool BreaksOnTermination(std::uint32_t ProcessId)
{
    const TUniqueHandle Process(OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, ProcessId));
    ULONG Breaks = 0;
    return Process &&
           NtQueryInformationProcess(Process.get(), Nt::ProcessBreakOnTerminationClass, &Breaks, sizeof(Breaks),
                                     nullptr) >= 0 &&
           Breaks != 0;
}

struct TPackageInfoCloser {
    void operator()(PACKAGE_INFO_REFERENCE Package) const noexcept { ClosePackageInfo(Package); }
};

// Application user model IDs from the package manifest.
std::vector<std::wstring> ApplicationIds(const wchar_t* PackageFullName)
{
    PACKAGE_INFO_REFERENCE Opened = nullptr;
    if (const auto Status = OpenPackageInfoByFullName(PackageFullName, 0, &Opened); Status != ERROR_SUCCESS) {
        ThrowIfShortage(Status, "OpenPackageInfoByFullName");
        return {};
    }
    const std::unique_ptr<std::remove_pointer_t<PACKAGE_INFO_REFERENCE>, TPackageInfoCloser> Package(Opened);
    UINT32 BufferLength = 0, Count = 0;
    GetPackageApplicationIds(Package.get(), &BufferLength, nullptr, &Count);
    std::vector<BYTE> Buffer(BufferLength);
    if (const auto Status = GetPackageApplicationIds(Package.get(), &BufferLength, Buffer.data(), &Count);
        Status != ERROR_SUCCESS) {
        ThrowIfShortage(Status, "GetPackageApplicationIds");
        return {};
    }
    const auto Ids = reinterpret_cast<const PCWSTR*>(Buffer.data());
    return std::vector<std::wstring>(Ids, Ids + Count);
}

} // namespace

// Whether the token lets UAC virtualize the process's writes, and whether it does. A
// process whose token cannot be read keeps the state read before.
TUacVirtualization UacVirtualizationOf(HANDLE Process, TUacVirtualization Previous)
{
    HANDLE TokenHandle = nullptr;
    if (!OpenProcessToken(Process, TOKEN_QUERY, &TokenHandle)) return Previous;
    const TUniqueHandle Token(TokenHandle);
    DWORD Value = 0, Length = 0;
    if (!GetTokenInformation(Token.get(), TokenVirtualizationAllowed, &Value, sizeof(Value), &Length)) return Previous;
    if (Value == 0) return TUacVirtualization::NotAllowed;
    if (!GetTokenInformation(Token.get(), TokenVirtualizationEnabled, &Value, sizeof(Value), &Length)) return Previous;
    return Value != 0 ? TUacVirtualization::Enabled : TUacVirtualization::Disabled;
}

TProcessCollector::TProcessCollector(std::uint32_t OwnSessionId)
    : ExplorerPath_(ExpandPath(L"%SystemRoot%\\explorer.exe")),
      ErrorReportingPath_(ExpandPath(L"%SystemRoot%\\System32\\WerFault.exe")),
      KernelPath_(ExpandPath(L"%SystemRoot%\\System32\\ntoskrnl.exe")),
      GetWindowBand_(User32Function<TGetWindowBand>("GetWindowBand", "GetWindowBand")),
      IsShellManagedWindow_(User32Function<TWindowTest>(MAKEINTRESOURCEA(2574), "IsShellManagedWindow")),
      IsShellFrameWindow_(User32Function<TWindowTest>(MAKEINTRESOURCEA(2573), "IsShellFrameWindow")),
      GetModernAppWindow_(User32Function<TGetModernAppWindow>(MAKEINTRESOURCEA(2569), "GetModernAppWindow")),
      GetWindowCompositionAttribute_(
          User32Function<TGetWindowCompositionAttribute>("GetWindowCompositionAttribute", "GetWindowCompositionAttribute")),
      GetProcessUIContextInformation_(User32Function<TGetProcessUIContextInformation>(
          "GetProcessUIContextInformation", "GetProcessUIContextInformation")),
      ReadAppCompatData_(KernelBaseFunction<TReadAppCompatData>("BaseReadAppCompatDataForProcess")),
      FreeAppCompatData_(KernelBaseFunction<TFreeMemory>("BaseFreeAppCompatDataForProcess")),
      QueryWnfStateData_(
          ModuleFunction<TQueryWnfStateData>(GetModuleHandleW(L"ntdll.dll"), "NtQueryWnfStateData", "NtQueryWnfStateData")),
      OwnSessionId_(OwnSessionId), ProcessorCount_(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)),
      NativeArm64_(NativeMachineIsArm64()),
      IdleText_(std::make_shared<const TProcessText>(TProcessText{
          .Name = std::wstring(UiText(IDS_SYSTEM_IDLE_PROCESS)),
          .ImageName = std::wstring(UiText(IDS_SYSTEM_IDLE_PROCESS)),
          .UserName = L"SYSTEM",
          .Description = std::wstring(UiText(IDS_ABOUT_SYSTEM_IDLE_PROCESS)),
      })),
      InterruptsText_(std::make_shared<const TProcessText>(TProcessText{
          .Name = std::wstring(UiText(IDS_SYSTEM_INTERRUPTS)),
          .ImageName = std::wstring(UiText(IDS_SYSTEM_INTERRUPTS)),
          .Description = std::wstring(UiText(IDS_ABOUT_SYSTEM_INTERRUPTS)),
      }))
{
    // The images that the application treats as critical system processes without asking them.
    for (const auto* Name : {L"winlogon", L"wininit", L"csrss", L"lsass", L"smss", L"services", L"taskeng",
                             L"taskhost", L"dwm", L"conhost", L"svchost", L"sihost"})
        CriticalPaths_.push_back(ExpandPath(std::format(L"%SystemRoot%\\System32\\{}.exe", Name).c_str()));
    for (const auto* Name : {L"MsMpEng", L"NisSrv"})
        CriticalPaths_.push_back(ExpandPath(std::format(L"%ProgramFiles%\\Windows Defender\\{}.exe", Name).c_str()));
    BrokerPaths_ = {ExpandPath(L"%SystemRoot%\\System32\\backgroundTaskHost.exe"),
                    ExpandPath(L"%SystemRoot%\\System32\\backgroundTransferHost.exe")};
    Text_.resize(PathCapacity);
}

const std::byte* TProcessSnapshot::TryRead()
{
    for (;;) {
        ULONG Needed = 0;
        const auto Status = NtQuerySystemInformation(Nt::SystemProcessInformationClass, Buffer_.Data(),
                                                     Buffer_.Capacity(), &Needed);
        if (Status == Nt::InfoLengthMismatch) {
            // Leave room for processes that start before the next call.
            const auto Required = std::max(Needed, Buffer_.Capacity());
            if (Required > std::numeric_limits<ULONG>::max() - 0x10000UL) throw std::bad_array_new_length();
            const auto Size = (Required + 0x10000UL) & ~0xFFFFUL;
            if (!Buffer_.TryGrow(Size)) return nullptr;
            continue;
        }
        if (Status < 0) Nt::ThrowStatus(Status, "SystemProcessInformation");
        return Buffer_.Data();
    }
}

// The application sorts windows by their band and by whether the Shell manages them, as it does
// for the frames and core windows of packaged apps. Windows in other bands are not app windows.
void TProcessCollector::AcceptWindow(HWND Window)
{
    if (!IsWindowVisible(Window)) return;
    DWORD Band = 0;
    if (!GetWindowBand_(Window, &Band)) return;
    const bool ShellManaged = IsShellManagedWindow_(Window) != FALSE;
    if ((Band == DesktopBand && !ShellManaged) || Band == AccessibilityBand || Band == SystemToolsBand)
        AcceptDesktopWindow(Window);
    else if ((Band == DesktopBand || Band == InactiveAppBand) && ShellManaged)
        AcceptShellWindow(Window);
}

// An ordinary window is an app window unless it is a tool or non-activating window or
// has a visible owner, each unless it asks for a taskbar button.
void TProcessCollector::AcceptDesktopWindow(HWND Window)
{
    const auto ExtendedStyle = GetWindowLongW(Window, GWL_EXSTYLE);
    const bool AppWindow = ExtendedStyle & WS_EX_APPWINDOW;
    if (!AppWindow && (ExtendedStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return;
    const auto Owner = GetWindow(Window, GW_OWNER);
    if (!AppWindow && Owner && IsWindowVisible(Owner)) return;
    std::array<wchar_t, 64> Class{};
    GetClassNameW(Window, Class.data(), static_cast<int>(Class.size()));
    if (EqualText(Class.data(), L"Shell_TrayWnd")) return;
    // A hung window is listed through itself, not through the ghost that stands in for it.
    if (EqualText(Class.data(), L"Ghost")) return;
    DWORD ProcessId = 0;
    GetWindowThreadProcessId(Window, &ProcessId);
    Windows_.push_back({Window, ProcessId});
}

// A window the Shell manages without an owner makes the app it shows an app once the Shell has
// shown it. For an app frame that is the app behind the frame. List them as the app's windows
// while they are not cloaked.
void TProcessCollector::AcceptShellWindow(HWND Window)
{
    if (GetWindow(Window, GW_OWNER)) return;
    BOOL EverUncloaked = FALSE;
    TCompositionData Data{EverUncloakedAttribute, &EverUncloaked, sizeof(EverUncloaked)};
    if (!GetWindowCompositionAttribute_(Window, &Data) || !EverUncloaked) return;
    const auto AppWindow = IsShellFrameWindow_(Window) ? GetModernAppWindow_(Window) : Window;
    if (!AppWindow) return;
    DWORD ProcessId = 0;
    GetWindowThreadProcessId(AppWindow, &ProcessId);
    ShellApps_.push_back(ProcessId);
    BOOL Cloaked = FALSE;
    DwmGetWindowAttribute(Window, DWMWA_CLOAKED, &Cloaked, sizeof(Cloaked));
    if (!Cloaked) Windows_.push_back({Window, ProcessId});
}

void TProcessCollector::EnumerateWindows()
{
    Windows_.clear();
    ShellApps_.clear();
    EnumWindows(
        [](HWND Window, LPARAM Self) {
            reinterpret_cast<TProcessCollector*>(Self)->AcceptWindow(Window);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(this));
    std::ranges::stable_sort(Windows_, {}, &TWindow::ProcessId);
    std::ranges::sort(ShellApps_);
}

bool TProcessCollector::TryCollect(const TProcessInputs& Inputs, TProcessCollection& Result)
{
    // Measures from the counter before the previous query to the counter after this one.
    const auto TimeStampBefore = TimeStampCounter();
    const auto* Buffer = Snapshot_.TryRead();
    if (!Buffer) return false;
    const auto TimeStampAfter = TimeStampCounter();
    const auto TimeStampDelta = TimeStamp_ == 0 ? 0 : TimeStampAfter - TimeStamp_;
    TimeStamp_ = TimeStampBefore;
    EnumerateWindows();
    ++Generation_;
    auto& Counts = Result.Counts;
    auto& Rows = Result.Processes;
    const auto WindowsOf = [this](std::uint32_t ProcessId) {
        return std::ranges::equal_range(Windows_, ProcessId, {}, &TWindow::ProcessId);
    };
    // The cycles of the time since the previous collection in percent of the cycles all
    // logical processors ran.
    const auto CycleShare = [&](std::uint64_t Cycles) {
        return TimeStampDelta > 0 ? static_cast<float>(static_cast<double>(Cycles) / static_cast<double>(TimeStampDelta) /
                                                       ProcessorCount_ * 100)
                                  : 0.0f;
    };

    // The first pass finds each process's state and the time all processes used since the
    // previous collection, which the application divides the system's processor utility by for
    // the CPU utility column.
    struct TPending {
        const Nt::TProcessInformation* Record;
        TState* State;
        std::int64_t CpuDelta;
        std::uint64_t DiskDelta;
        std::uint64_t CycleDelta;
        std::int64_t WorkingSetDelta, PageFaultDelta;
    };
    std::vector<TPending> Pending;
    const std::int64_t InterruptDelta =
        InterruptTime_ < 0 ? 0 : static_cast<std::int64_t>(Inputs.InterruptTime) - InterruptTime_;
    InterruptTime_ = static_cast<std::int64_t>(Inputs.InterruptTime);
    std::int64_t DeltaSum = InterruptDelta;
    for (std::size_t Offset = 0;;) {
        const auto& Record = *reinterpret_cast<const Nt::TProcessInformation*>(Buffer + Offset);
        ++Counts.Processes;
        Counts.Threads += Record.NumberOfThreads;
        Counts.Handles += Record.HandleCount;
        const auto ProcessId = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(Record.UniqueProcessId));
        if (ProcessId == 0) {
            const auto IdleCycles = std::exchange(IdleCycles_, Record.CycleTime);
            Result.IdleProcess = TProcessRow{
                .Key = IdleProcessKey,
                .ProcessId = 0,
                .Group = TProcessGroup::Windows,
                .Text = IdleText_,
                .Cpu = std::max(0.0f, 1.0f - Inputs.SystemCpu),
                .WorkingSet = Record.WorkingSetSize,
                .CpuSeconds = static_cast<double>(Record.KernelTime.QuadPart + Record.UserTime.QuadPart) /
                              TimeUnitsPerSecond,
                .Status = TProcessStatus::Running,
                .Priority = TPriorityClass::Idle,
                .ThreadCount = Record.NumberOfThreads,
                .HandleCount = Record.HandleCount,
                .CyclePercent = CycleShare(Record.CycleTime - IdleCycles),
            };
        } else {
            const auto CreateTime = Record.CreateTime.QuadPart;
            const auto CpuTime = Record.KernelTime.QuadPart + Record.UserTime.QuadPart;
            const auto& Extension = Nt::ExtensionOf(Record);
            const auto DiskBytes = Extension.DiskBytesRead + Extension.DiskBytesWritten;
            const auto WorkingSetKilobytes = static_cast<std::int64_t>(Record.WorkingSetSize >> 10);
            auto& State = States_[ProcessId];
            // A state without texts is new, or an error ended the collection that added it.
            if (!State.Metadata.Text || State.CreateTime != CreateTime)
                State = TState{
                    .Key = (static_cast<std::uint64_t>(NextStamp_++) << 32) | ProcessId,
                    .CreateTime = CreateTime,
                    .Generation = 0,
                    .CpuTime = CpuTime,
                    .DiskBytes = DiskBytes,
                    .CycleTime = Record.CycleTime,
                    .WorkingSetKilobytes = WorkingSetKilobytes,
                    .PageFaults = Record.PageFaultCount,
                    .Measured = false,
                    .Metadata = ResolveOrDefer(Record),
                };
            else if (State.Metadata.Incomplete)
                State.Metadata = ResolveOrDefer(Record);
            // A process without threads, such as a process snapshot or one that is ending, cannot
            // end while a handle to it is open.
            if (Record.NumberOfThreads == 0) State.Metadata.Handle.reset();
            State.Generation = Generation_;
            const auto CpuDelta = State.Measured ? std::max<std::int64_t>(0, CpuTime - State.CpuTime) : 0;
            const auto DiskDelta = State.Measured && DiskBytes > State.DiskBytes ? DiskBytes - State.DiskBytes : 0;
            const auto CycleDelta = Record.CycleTime - std::exchange(State.CycleTime, Record.CycleTime);
            const auto WorkingSetDelta =
                WorkingSetKilobytes - std::exchange(State.WorkingSetKilobytes, WorkingSetKilobytes);
            const auto PageFaultDelta = static_cast<std::int64_t>(Record.PageFaultCount) -
                                        std::exchange(State.PageFaults, Record.PageFaultCount);
            State.CpuTime = CpuTime;
            State.DiskBytes = DiskBytes;
            State.Measured = true;
            DeltaSum += CpuDelta;
            // The application lists Memory Compression neither on the Processes page nor on
            // Details. Its working set is the compressed memory of the Memory page.
            if (Extension.IsMemoryCompression())
                CompressedBytes_ = Record.WorkingSetSize;
            else
                Pending.push_back({&Record, &State, CpuDelta, DiskDelta, CycleDelta, WorkingSetDelta, PageFaultDelta});
        }
        if (Record.NextEntryOffset == 0) break;
        Offset += Record.NextEntryOffset;
    }
    std::erase_if(States_, [this](const auto& Entry) { return Entry.second.Generation != Generation_; });
    TrimVersionTexts();
    // The names of new apps are known now, and the cache would only hold memory until the
    // next app starts.
    StartMenu_.Reset();

    const auto& Request = Inputs.Request;
    const bool ReadsDetails =
        Request.GuiObjects || Request.UacVirtualization || Request.DpiAwareness || Request.EnterpriseContext;
    const bool InformationProtection = Request.EnterpriseContext && InformationProtectionEnforced();
    // The standard measure: the process's processor time over the time of all logical processors
    // since the previous collection.
    const double ProcessorTime = Inputs.ElapsedSeconds * TimeUnitsPerSecond * ProcessorCount_;
    const auto CpuShare = [&](std::int64_t Delta) {
        return ProcessorTime > 0 ? static_cast<float>(std::min(1.0, static_cast<double>(Delta) / ProcessorTime)) : 0.0f;
    };
    // Store each process's fraction here. The sample merge scales it by the
    // system utility once, as late as possible before publication.
    const auto UtilityShare = [&](std::int64_t Delta) {
        return DeltaSum > 0 ? std::min(1.0f, static_cast<float>(Delta) / static_cast<float>(DeltaSum))
                            : 0.0f;
    };
    Rows.reserve(Pending.size() + 1);
    for (const auto& [Record, State, CpuDelta, DiskDelta, CycleDelta, WorkingSetDelta, PageFaultDelta] : Pending) {
        const auto& Metadata = State->Metadata;
        const auto ProcessId = static_cast<std::uint32_t>(State->Key);
        if (ReadsDetails) ReadDetails(*State, ProcessId, Record->SessionId, Request, InformationProtection);
        const auto [WindowsBegin, WindowsEnd] = WindowsOf(ProcessId);
        const auto Hung = std::any_of(WindowsBegin, WindowsEnd, [](const TWindow& Window) {
            return IsHungAppWindow(Window.Handle) != FALSE;
        });
        const bool ShellApp = std::ranges::binary_search(ShellApps_, ProcessId);
        Rows.push_back(TProcessRow{
            .Key = State->Key,
            .ProcessId = ProcessId,
            .ParentProcessId =
                static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(Record->InheritedFromUniqueProcessId)),
            .SessionId = Record->SessionId,
            .CreateTime = Record->CreateTime.QuadPart,
            .Group = GroupOf(*Record, Metadata, static_cast<std::size_t>(WindowsEnd - WindowsBegin), ShellApp),
            .Text = Metadata.Text,
            .App = Metadata.App,
            .Cpu = CpuShare(CpuDelta),
            .CpuUtility = UtilityShare(CpuDelta),
            .PrivateBytes = Record->PrivatePageCount,
            .WorkingSet = Record->WorkingSetSize,
            .PrivateWorkingSet = static_cast<std::uint64_t>(Record->WorkingSetPrivateSize.QuadPart),
            .DiskBytesPerSecond =
                Inputs.ElapsedSeconds > 0 ? static_cast<float>(static_cast<double>(DiskDelta) / Inputs.ElapsedSeconds)
                                          : 0.0f,
            .NetworkBytesPerSecond = 0,
            .CpuSeconds = static_cast<double>(Record->KernelTime.QuadPart + Record->UserTime.QuadPart) /
                          TimeUnitsPerSecond,
            .Status = Suspended(*Record) ? TProcessStatus::Suspended
                      : Hung             ? TProcessStatus::NotResponding
                                         : TProcessStatus::Running,
            .Priority = PriorityOf(Record->BasePriority),
            .AffinityMask = 0,
            .ThreadCount = Record->NumberOfThreads,
            .HandleCount = Record->HandleCount,
            .PeakWorkingSet = Record->PeakWorkingSetSize,
            .PagedPool = Record->QuotaPagedPoolUsage,
            .NonPagedPool = Record->QuotaNonPagedPoolUsage,
            .PageFaults = Record->PageFaultCount,
            .IoReads = static_cast<std::uint64_t>(Record->ReadOperationCount.QuadPart),
            .IoWrites = static_cast<std::uint64_t>(Record->WriteOperationCount.QuadPart),
            .IoOther = static_cast<std::uint64_t>(Record->OtherOperationCount.QuadPart),
            .IoReadBytes = static_cast<std::uint64_t>(Record->ReadTransferCount.QuadPart),
            .IoWriteBytes = static_cast<std::uint64_t>(Record->WriteTransferCount.QuadPart),
            .IoOtherBytes = static_cast<std::uint64_t>(Record->OtherTransferCount.QuadPart),
            .Machine = Metadata.Machine,
            .HybridImage = Metadata.HybridImage,
            .Elevated = Metadata.Elevated,
            .Isolation = Metadata.Isolation,
            .WorkingSetDeltaKilobytes = WorkingSetDelta,
            .PageFaultDelta = PageFaultDelta,
            .CyclePercent = CycleShare(CycleDelta),
            .JobObjectId = Metadata.JobObjectId,
            .OperatingSystemContext = Metadata.OperatingSystemContext,
            .DataExecutionPrevention = Metadata.DataExecutionPrevention,
            .StackProtection = Metadata.StackProtection,
            .ExtendedFlowGuard = Metadata.ExtendedFlowGuard,
            .UserObjects = State->UserObjects,
            .GdiObjects = State->GdiObjects,
            .UacVirtualization = State->UacVirtualization,
            .DpiAwareness = State->DpiAwareness,
            .EnterpriseContext = State->EnterpriseContext,
            .StopsSystem = Metadata.StopsSystem,
            .Kernel = Metadata.Kernel,
            .Explorer = Metadata.Explorer,
            .Groupable = Metadata.Groupable,
            .Immersive = Metadata.Immersive,
            .EfficiencyMode = Metadata.Handle && EfficiencyModeOf(Metadata.Handle.get()),
        });
    }
    const auto Interrupts = InterruptCycles();
    Rows.push_back(TProcessRow{
        .Key = SystemInterruptsKey,
        .ProcessId = SystemInterruptsId,
        .Group = TProcessGroup::Windows,
        .Text = InterruptsText_,
        .Cpu = CpuShare(InterruptDelta),
        .CpuUtility = UtilityShare(InterruptDelta),
        .CpuSeconds = static_cast<double>(Inputs.InterruptTime) / TimeUnitsPerSecond,
        .Status = TProcessStatus::Running,
        .Priority = TPriorityClass::Normal,
        .CyclePercent = CycleShare(Interrupts - std::exchange(InterruptCycles_, Interrupts)),
        .Kernel = true,
    });

    auto& WindowRows = Result.Windows;
    for (const auto& Window : Windows_) {
        const auto State = States_.find(Window.ProcessId);
        if (State == States_.end()) continue;
        int Length = InternalGetWindowText(Window.Handle, Text_.data(), static_cast<int>(Text_.size()));
        if (Length == 0) Length = GetClassNameW(Window.Handle, Text_.data(), static_cast<int>(Text_.size()));
        WindowRows.push_back(TWindowRow{WindowKeyFlag | reinterpret_cast<std::uintptr_t>(Window.Handle),
                                        State->second.Key, Text_.substr(0, static_cast<std::size_t>(Length)),
                                        reinterpret_cast<std::uintptr_t>(Window.Handle)});
    }
    return true;
}

std::optional<TProcessIdentity> TProcessCollector::Identity(std::uint64_t Key) const
{
    const auto ProcessId = static_cast<std::uint32_t>(Key);
    const auto State = States_.find(ProcessId);
    if (State == States_.end() || State->second.Key != Key) return std::nullopt;
    return TProcessIdentity{ProcessId, State->second.CreateTime};
}

std::vector<HWND> TProcessCollector::WindowsOf(std::uint32_t ProcessId) const
{
    const auto [Begin, End] = std::ranges::equal_range(Windows_, ProcessId, {}, &TWindow::ProcessId);
    std::vector<HWND> Handles;
    for (auto Window = Begin; Window != End; ++Window) Handles.push_back(Window->Handle);
    return Handles;
}

std::vector<TProcessIdentity> TProcessCollector::TreeOf(const TProcessIdentity& Root)
{
    struct TNode {
        TProcessIdentity Identity;
        std::uint32_t ParentProcessId;
    };
    const auto* Buffer = Snapshot_.TryRead();
    if (!Buffer) throw std::bad_alloc();
    std::vector<TNode> Nodes;
    for (std::size_t Offset = 0;;) {
        const auto& Record = *reinterpret_cast<const Nt::TProcessInformation*>(Buffer + Offset);
        Nodes.push_back({{static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(Record.UniqueProcessId)),
                          Record.CreateTime.QuadPart},
                         static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(Record.InheritedFromUniqueProcessId))});
        if (Record.NextEntryOffset == 0) break;
        Offset += Record.NextEntryOffset;
    }
    std::vector<TProcessIdentity> Tree;
    const auto Visit = [&](const auto& Self, const TProcessIdentity& Parent) -> void {
        for (const auto& Node : Nodes)
            if (Node.ParentProcessId == Parent.ProcessId && Node.Identity.ProcessId != Parent.ProcessId &&
                Node.Identity.CreateTime > Parent.CreateTime)
                Self(Self, Node.Identity);
        Tree.push_back(Parent);
    };
    Visit(Visit, Root);
    return Tree;
}

// Task Mambler and Explorer with windows are apps, critical system processes are Windows
// processes, and other processes are apps when they have an app window or the Shell has shown
// their packaged app's window.
TProcessGroup TProcessCollector::GroupOf(const Nt::TProcessInformation& Process, const TMetadata& Metadata,
                                         std::size_t WindowCount, bool ShellApp) const
{
    if (reinterpret_cast<std::uintptr_t>(Process.UniqueProcessId) == GetCurrentProcessId()) return TProcessGroup::App;
    if (Metadata.Explorer) return WindowCount > 0 ? TProcessGroup::App : TProcessGroup::Windows;
    if (ShellApp) return TProcessGroup::App;
    if (Metadata.Critical) return TProcessGroup::Windows;
    return WindowCount > 0 ? TProcessGroup::App : TProcessGroup::Background;
}

// Resolves a process, or takes only what the snapshot tells about it when Windows lacks the
// memory for more. The next collection resolves such a process again.
TProcessCollector::TMetadata TProcessCollector::ResolveOrDefer(const Nt::TProcessInformation& Process)
{
    TMetadata Metadata{};
    if (TryWithResources([&] { Metadata = Resolve(Process); })) return Metadata;
    const auto ProcessId = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(Process.UniqueProcessId));
    const std::wstring ImageName(ViewOf(Process.ImageName));
    Metadata.Text = std::make_shared<const TProcessText>(
        TProcessText{.Name = ImageName, .ImageName = ImageName, .Description = ImageName});
    Metadata.Kernel = ProcessId == SystemProcessId || Nt::ExtensionOf(Process).Classification() != 0;
    Metadata.StopsSystem = BreaksOnTermination(ProcessId);
    Metadata.Critical = Metadata.Kernel || Metadata.StopsSystem;
    Metadata.Groupable = Metadata.Kernel;
    Metadata.Incomplete = true;
    return Metadata;
}

TProcessCollector::TMetadata TProcessCollector::Resolve(const Nt::TProcessInformation& Process)
{
    const auto ProcessId = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(Process.UniqueProcessId));
    const auto ImageName = ViewOf(Process.ImageName);
    // Reading the compatibility context and hybrid image requires memory access.
    // Keep the available query rights when those reads are unavailable.
    TUniqueHandle Handle(
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, ProcessId));
    const bool MemoryReadable = Handle != nullptr;
    if (!Handle) Handle.reset(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION, FALSE, ProcessId));
    if (!Handle) Handle.reset(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId));
    if (!Handle) ThrowIfShortage(GetLastError(), "OpenProcess");
    TMetadata Metadata{};
    TProcessText Text{.ImageName = std::wstring(ImageName)};
    // The handle that stays open reads the values of every collection, which need the query
    // rights alone. Only the reads here need memory access.
    const auto Finish = [&] {
        Metadata.Text = std::make_shared<const TProcessText>(std::move(Text));
        Metadata.Handle = MemoryReadable ? QueryHandleOf(Handle.get()) : std::move(Handle);
        return std::move(Metadata);
    };
    Metadata.JobObjectId = ProcessId == SystemProcessId ? 0 : Nt::ExtensionOf(Process).JobObjectId;
    if (Handle) {
        Metadata.DataExecutionPrevention = DataExecutionPreventionOf(Handle.get());
        Metadata.StackProtection = StackProtectionOf(Handle.get());
        Metadata.ExtendedFlowGuard = ExtendedFlowGuardOf(Handle.get());
        Metadata.Isolation = IsolationOf(Handle.get());
    }
    if (MemoryReadable) Metadata.OperatingSystemContext = OperatingSystemContextOf(Handle.get());
    // The kernel's own processes keep their kernel names, run as SYSTEM and show the
    // kernel's file. Only the System process has the kernel's description, the others
    // are described by their names.
    if (ProcessId == SystemProcessId || Nt::ExtensionOf(Process).Classification() != 0) {
        Text.Name = ImageName;
        Text.Description = ProcessId == SystemProcessId ? VersionTextOf(KernelPath_).Description : Text.Name;
        Text.ImagePath = KernelPath_;
        Text.UserName = L"SYSTEM";
        Metadata.Critical = true;
        Metadata.Groupable = true;
        Metadata.Kernel = true;
        return Finish();
    }
    Text.ImagePath = ImagePathOf(Handle.get(), ProcessId);
    // The process's UI context: 1 for an immersive app, 2 for the immersive shell, else 0.
    DWORD UiContext = 0;
    if (Handle) {
        Text.CommandLine = CommandLineOf(Handle.get());
        Text.UserName = AccountOf(Handle.get());
        Metadata.Machine = MachineOf(Handle.get());
        Metadata.HybridImage =
            NativeArm64_ && MemoryReadable &&
            (Metadata.Machine == IMAGE_FILE_MACHINE_AMD64 || Metadata.Machine == IMAGE_FILE_MACHINE_I386) &&
            HybridImageOf(Handle.get(), Metadata.Machine);
        Metadata.Elevated = ElevatedOf(Handle.get());
        Metadata.App = AppOf(Handle.get());
        TProcessUIContextInformation Context{};
        if (GetProcessUIContextInformation_(Handle.get(), &Context)) UiContext = Context.Context;
        Metadata.Immersive = UiContext == 1 || UiContext == 2;
    }
    if (!Text.ImagePath.empty()) {
        const auto& Version = VersionTextOf(Text.ImagePath);
        Text.Name = Version.Description;
        Text.Description = Version.Description;
        Text.Publisher = Version.Company;
    }
    // Without a path, which only a process that has just ended lacks, the kernel's image
    // name stands in for the file.
    if (Text.Name.empty())
        Text.Name = DesktopNameOf(Text.ImagePath.empty() ? std::wstring(ImageName) : Text.ImagePath);
    // The application marks the names of 32-bit processes on 64-bit Windows.
    const std::wstring_view WowMark =
        Metadata.Machine == IMAGE_FILE_MACHINE_I386 || Metadata.Machine == IMAGE_FILE_MACHINE_ARMNT ? UiText(IDS_32_BIT_MARK) : L"";
    Text.Name += WowMark;
    // The application names the processes of an immersive app after the app's Start menu entry,
    // with the 32-bit mark, or after the image name without its extension when the Start menu
    // does not know the app, and takes their publisher from that entry. A background broker joins
    // the app's name and its own and keeps the publisher of its file.
    if (UiContext == 1) {
        const bool Listed = Metadata.App && !Metadata.App->Name.empty();
        auto AppName = Listed ? Metadata.App->Name + std::wstring(WowMark)
                              : std::wstring(ImageName.substr(0, ImageName.rfind(L'.')));
        if (std::ranges::any_of(BrokerPaths_, [&](const std::wstring& Path) { return EqualText(Path, Text.ImagePath); })) {
            Text.Name = AppName + L' ' + Text.Name;
        } else {
            Text.Name = std::move(AppName);
            Text.Publisher = Metadata.App ? Metadata.App->Publisher : std::wstring{};
        }
    }
    // The Details page describes a file without a description by its image name.
    if (Text.Description.empty()) Text.Description = ImageName;
    Metadata.Explorer = EqualText(Text.ImagePath, ExplorerPath_);
    Metadata.Groupable = !Metadata.Explorer && !EqualText(Text.ImagePath, ErrorReportingPath_);
    Metadata.StopsSystem = BreaksOnTermination(ProcessId);
    Metadata.Critical = Metadata.StopsSystem || std::ranges::any_of(CriticalPaths_, [&](const std::wstring& Path) {
                            return EqualText(Path, Text.ImagePath);
                        });
    return Finish();
}

TOperatingSystemContext TProcessCollector::OperatingSystemContextOf(HANDLE Process) const
{
    void* Data = nullptr;
    auto Context = TOperatingSystemContext::None;
    if (ReadAppCompatData_(Process, &Data, 0) == ERROR_SUCCESS) {
        GUID Id{};
        std::memcpy(&Id, static_cast<const std::byte*>(Data) + CompatibilityContextOffset, sizeof(Id));
        const auto Known = std::ranges::find(CompatibilityContexts, Id, &std::pair<GUID, TOperatingSystemContext>::first);
        if (Known != CompatibilityContexts.end()) Context = Known->second;
    }
    if (Data) FreeAppCompatData_(Data);
    return Context;
}

// Reads the values that the visible columns ask for with a handle for limited queries: the window
// manager and GDI object counts, the token's UAC virtualization, the DPI awareness of processes
// in Task Mambler's own session and the Windows Information Protection context. A value that
// cannot be read keeps the one read before.
void TProcessCollector::ReadDetails(TState& State, std::uint32_t ProcessId, std::uint32_t SessionId,
                                    const TProcessDetailRequest& Request, bool InformationProtection)
{
    const auto& Process = State.Metadata.Handle;
    if (!Process) return;
    if (Request.GuiObjects) {
        State.UserObjects = GetGuiResources(Process.get(), GR_USEROBJECTS);
        State.GdiObjects = GetGuiResources(Process.get(), GR_GDIOBJECTS);
    }
    if (Request.UacVirtualization) State.UacVirtualization = UacVirtualizationOf(Process.get(), State.UacVirtualization);
    if (Request.DpiAwareness && SessionId == OwnSessionId_) State.DpiAwareness = DpiAwarenessOf(Process.get());
    if (Request.EnterpriseContext && ProcessId != SystemProcessId) {
        if (!InformationProtection)
            State.EnterpriseContext = L"N/A";
        else if (auto Context = EnterpriseContextOf(ProcessId))
            State.EnterpriseContext = std::move(*Context);
    }
}

// Whether Windows Information Protection is enforced at any level, as its cached policy
// state tells. Loads its functions on the first call. Without them, as on systems without
// Windows Information Protection, it is not enforced.
bool TProcessCollector::InformationProtectionEnforced()
{
    if (!std::exchange(InformationProtectionLoaded_, true)) {
        InformationProtection_.reset(
            LoadLibraryExW(L"ext-ms-win-edputil-policy-l1-1-0.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
        if (InformationProtection_) {
            GetEdpContext_ =
                reinterpret_cast<TGetEdpContext>(GetProcAddress(InformationProtection_.get(), "EdpGetContextForProcess"));
            FreeEdpContext_ = reinterpret_cast<TFreeMemory>(GetProcAddress(InformationProtection_.get(), "EdpFreeContext"));
        }
    }
    if (!GetEdpContext_ || !FreeEdpContext_) return false;
    ULONG ChangeStamp = 0, Level = 0, Size = sizeof(Level);
    return QueryWnfStateData_(&EnforcementLevelState, nullptr, nullptr, &ChangeStamp, &Level, &Size) >= 0 &&
           Size == sizeof(Level) && ChangeStamp != 0 && Level != 0 && Level < 4;
}

// The text of the Enterprise context column: Exempt, Personal, or the enterprise IDs the
// process may access followed by how it handles enterprise data. Nothing when the context
// cannot be read.
std::optional<std::wstring> TProcessCollector::EnterpriseContextOf(std::uint32_t ProcessId) const
{
    void* Data = nullptr;
    if (FAILED(GetEdpContext_(ProcessId, &Data))) return std::nullopt;
    const auto& Context = *static_cast<const TEdpContext*>(Data);
    std::wstring Text;
    if (Context.States & EdpExempt) {
        Text = UiText(IDS_EXEMPT);
    } else if (Context.States == 0 || (Context.States & EdpDenied)) {
        Text = UiText(IDS_PERSONAL);
    } else {
        for (UINT Index = 0; Index < Context.EnterpriseIdCount; ++Index) {
            if (Index > 0) Text += L", ";
            Text += Context.EnterpriseIds[Index];
        }
        Text += L" (";
        std::wstring_view Separator;
        for (const auto& [State, Name] : {std::pair{EdpEnlightened, UiText(IDS_ENLIGHTENED)}, std::pair{EdpUnenlightened, UiText(IDS_UNENLIGHTENED)},
                                          std::pair{EdpPermissive, UiText(IDS_PERMISSIVE)}, std::pair{EdpCopyExempt, UiText(IDS_FILE_COPY_EXEMPT)}})
            if (Context.States & State) {
                Text += std::exchange(Separator, L", ");
                Text += Name;
            }
        Text += L")";
    }
    FreeEdpContext_(Data);
    return Text;
}

// The path of the process's image file. Without access to the process, the system's record
// of the process ID gives the native path.
std::wstring TProcessCollector::ImagePathOf(HANDLE Process, std::uint32_t ProcessId)
{
    auto Length = static_cast<DWORD>(Text_.size());
    if (Process && QueryFullProcessImageNameW(Process, 0, Text_.data(), &Length)) return Text_.substr(0, Length);
    Nt::TProcessIdInformation Information{reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(ProcessId)),
                                          {0, static_cast<USHORT>((Text_.size() - 1) * sizeof(wchar_t) & 0xFFFE),
                                           Text_.data()}};
    const auto Status =
        NtQuerySystemInformation(Nt::SystemProcessIdInformationClass, &Information, sizeof(Information), nullptr);
    if (Status < 0) {
        ThrowIfShortage(RtlNtStatusToDosError(Status), "SystemProcessIdInformation");
        return {};
    }
    return DosPath(ViewOf(Information.ImageName));
}

// Replaces the native device of a path with its drive letter. The device list is read again
// when no device matches, since drives come and go.
std::wstring TProcessCollector::DosPath(std::wstring_view NativePath)
{
    for (const bool Reread : {false, true}) {
        if (Reread || Devices_.empty()) {
            Devices_.clear();
            std::array<wchar_t, MAX_PATH> Target{};
            for (wchar_t Letter = L'A'; Letter <= L'Z'; ++Letter) {
                const std::array Drive{Letter, L':', L'\0'};
                if (QueryDosDeviceW(Drive.data(), Target.data(), static_cast<DWORD>(Target.size())))
                    Devices_.emplace_back(Target.data(), Drive.data());
            }
        }
        for (const auto& [Device, Drive] : Devices_)
            if (NativePath.size() > Device.size() && NativePath[Device.size()] == L'\\' &&
                EqualText(NativePath.substr(0, Device.size()), Device))
                return Drive + std::wstring(NativePath.substr(Device.size()));
    }
    return std::wstring(NativePath);
}

// The file description and company of a file in the user's language, read once per file.
const TVersionText& TProcessCollector::VersionTextOf(const std::wstring& Path)
{
    const auto Known = VersionTexts_.find(Path);
    if (Known != VersionTexts_.end()) return Known->second;
    return VersionTexts_.emplace(Path, ReadVersionText(Path)).first->second;
}

// Forgets the texts of files that no process runs from any more once they outnumber the running
// processes, so programs started from changing folders do not add up. Until then a program that
// starts again does not need its file read again.
void TProcessCollector::TrimVersionTexts()
{
    constexpr std::size_t KeptUnused = 128;
    if (VersionTexts_.size() <= 2 * States_.size() + KeptUnused) return;
    std::unordered_set<std::wstring_view> Used{KernelPath_};
    for (const auto& [ProcessId, State] : States_) Used.insert(State.Metadata.Text->ImagePath);
    std::erase_if(VersionTexts_, [&](const auto& Entry) { return !Used.contains(Entry.first); });
}

// The packaged app of a process, resolved once per app and shared by its processes. Null
// for processes of no package.
std::shared_ptr<const TPackagedApp> TProcessCollector::AppOf(HANDLE Process)
{
    std::array<wchar_t, APPLICATION_USER_MODEL_ID_MAX_LENGTH> AppId{};
    auto Length = static_cast<UINT32>(AppId.size());
    if (const auto Status = GetApplicationUserModelId(Process, &Length, AppId.data()); Status != ERROR_SUCCESS) {
        ThrowIfShortage(Status, "GetApplicationUserModelId");
        return nullptr;
    }
    auto& App = Apps_[AppId.data()];
    if (!App) App = std::make_shared<const TPackagedApp>(ResolveApp(Process, AppId.data()));
    return App;
}

// Reads the app's tile from the Start menu cache: the long display name, else the item's display
// name, and the small logo. An app the Start menu does not know, such as the runtime broker of a
// packaged app, has neither name nor logo.
TPackagedApp TProcessCollector::ResolveApp(HANDLE Process, std::wstring UserModelId)
{
    TPackagedApp App{std::move(UserModelId)};
    App.PackageName = App.UserModelId;
    std::array<wchar_t, PACKAGE_FULL_NAME_MAX_LENGTH + 1> FullName{};
    auto FullNameLength = static_cast<UINT32>(FullName.size());
    if (GetPackageFullName(Process, &FullNameLength, FullName.data()) != ERROR_SUCCESS) return App;
    const auto Listed = ApplicationIds(FullName.data());
    if (std::ranges::any_of(Listed, [&](const std::wstring& Id) { return EqualText(Id, App.UserModelId); })) {
        const std::wstring_view AppId(App.UserModelId);
        App.GroupKey = Listed.size() == 1 ? AppId.substr(0, AppId.find(L'!')) : AppId;
    }
    if (!StartMenu_) {
        const auto Created = CoCreateInstance(StartMenuCacheClass, nullptr,
                                              CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER, IID_PPV_ARGS(&StartMenu_));
        ThrowIfShortage(Created, "CoCreateInstance");
        if (FAILED(Created)) return App;
    }
    Microsoft::WRL::ComPtr<IPropertyStore> Store;
    const auto Found = StartMenu_->GetItem(0, App.UserModelId.c_str(), IID_PPV_ARGS(&Store));
    ThrowIfShortage(Found, "IStartMenuAppItems::GetItem");
    if (FAILED(Found)) return App;
    auto Tile = ReadAppTile(*Store.Get(), FullName.data());
    App.Name = std::move(Tile.Name);
    App.Logo = std::move(Tile.Logo);
    App.PackageName = PackageNameOf(*Store.Get(), App.UserModelId);
    App.Publisher = TextProperty(*Store.Get(), SoftwarePublisher).value_or(std::wstring{});
    return App;
}

// The Details page's Package name: the display name of the app container that the package
// of the app's Start menu entry runs in, else the application user model ID.
std::wstring TProcessCollector::PackageNameOf(IPropertyStore& Store, const std::wstring& UserModelId) const
{
    const auto FullName = TextProperty(Store, PackageFullNameKey);
    if (!FullName) return UserModelId;
    return PackageDisplayName(FullName->c_str()).value_or(UserModelId);
}

// The account name of the process's user, looked up once per account.
std::wstring TProcessCollector::AccountOf(HANDLE Process)
{
    HANDLE TokenHandle = nullptr;
    if (!OpenProcessToken(Process, TOKEN_QUERY, &TokenHandle)) {
        ThrowIfShortage(GetLastError(), "OpenProcessToken");
        return {};
    }
    const TUniqueHandle Token(TokenHandle);
    alignas(TOKEN_USER) std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> User{};
    DWORD Length = 0;
    if (!GetTokenInformation(Token.get(), TokenUser, User.data(), static_cast<DWORD>(User.size()), &Length)) return {};
    const auto Sid = reinterpret_cast<const TOKEN_USER*>(User.data())->User.Sid;
    wchar_t* SidText = nullptr;
    if (!ConvertSidToStringSidW(Sid, &SidText)) {
        ThrowIfShortage(GetLastError(), "ConvertSidToStringSid");
        return {};
    }
    std::wstring Key(SidText);
    LocalFree(SidText);
    const auto Known = Accounts_.find(Key);
    if (Known != Accounts_.end()) return Known->second;
    std::array<wchar_t, 256> Name{}, Domain{};
    auto NameLength = static_cast<DWORD>(Name.size()), DomainLength = static_cast<DWORD>(Domain.size());
    SID_NAME_USE Use{};
    std::wstring Account;
    if (LookupAccountSidW(nullptr, Sid, Name.data(), &NameLength, Domain.data(), &DomainLength, &Use))
        Account = Name.data();
    else
        ThrowIfShortage(GetLastError(), "LookupAccountSid");
    return Accounts_.emplace(std::move(Key), std::move(Account)).first->second;
}

} // namespace TaskMambler
