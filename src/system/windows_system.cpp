#include "system/windows_system.hpp"
#include "system/resource_shortage.hpp"
#include "system/standard_access.hpp"
#include "model/ui_text.hpp"
#include "system/live_kernel_dump.hpp"
#include <dbghelp.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <wct.h>
#include <wtsapi32.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <thread>

namespace TaskMambler {
namespace {

// Window keys have the top bit set and the window handle in the other bits.
constexpr std::uint64_t WindowKeyFlag = 1ull << 63;
// How long End task waits for a process's windows to close before it ends the process.
constexpr auto WindowCloseBudget = std::chrono::seconds(2);
// How long a window may take to answer the close request.
constexpr UINT CloseRequestTimeout = 250;
// How long Restart waits for Explorer to end before it starts Explorer again.
constexpr DWORD ShellExitWait = 100;

// The names of the svchost groups, by the group name after -k.
struct TServiceHostGroup {
    std::wstring_view Group, Title;
};
const std::array<TServiceHostGroup, 32> ServiceHostGroups{{
    {L"AxInstSvGroup", UiText(IDS_ACTIVEX_INSTALLER)},
    {L"BthSvcs", UiText(IDS_BLUETOOTH_SUPPORT)},
    {L"DcomLaunch", UiText(IDS_DCOM_SERVER_PROCESS_LAUNCHER)},
    {L"Defragsvc", UiText(IDS_DISK_DEFRAGMENTER)},
    {L"ImgSvc", UiText(IDS_WINDOWS_IMAGE_ACQUISITION_WIA)},
    {L"LocalService", UiText(IDS_LOCAL_SERVICE)},
    {L"LocalServiceAndNoImpersonation", UiText(IDS_LOCAL_SERVICE_NO_IMPERSONATION)},
    {L"LocalServiceNetworkRestricted", UiText(IDS_LOCAL_SERVICE_NETWORK_RESTRICTED)},
    {L"LocalServiceNoNetwork", UiText(IDS_LOCAL_SERVICE_NO_NETWORK)},
    {L"LocalServicePeernet", UiText(IDS_LOCAL_SERVICE_PEER_NETWORKING)},
    {L"LocalSystemNetworkRestricted", UiText(IDS_LOCAL_SYSTEM_NETWORK_RESTRICTED)},
    {L"Netsvcs", UiText(IDS_LOCAL_SYSTEM)},
    {L"NetworkService", UiText(IDS_NETWORK_SERVICE)},
    {L"NetworkServiceAndNoImpersonation", UiText(IDS_NETWORK_SERVICE_NO_IMPERSONATION)},
    {L"NetworkServiceNetworkRestricted", UiText(IDS_NETWORK_SERVICE_NETWORK_RESTRICTED)},
    {L"PeerDist", UiText(IDS_BRANCHCACHE)},
    {L"RegSvc", UiText(IDS_REMOTE_REGISTRY)},
    {L"Rpcss", UiText(IDS_REMOTE_PROCEDURE_CALL)},
    {L"SdrSvc", UiText(IDS_WINDOWS_BACKUP)},
    {L"SecSvcs", UiText(IDS_WINDOWS_DEFENDER)},
    {L"Swprv", UiText(IDS_MICROSOFT_SOFTWARE_SHADOW_COPY_PROVIDER)},
    {L"WbioSvcGroup", UiText(IDS_WINDOWS_BIOMETRIC)},
    {L"WcsSvc", UiText(IDS_WINDOWS_COLOR_SYSTEM)},
    {L"WersvcGroup", UiText(IDS_WINDOWS_ERROR_REPORTING)},
    {L"IcService", UiText(IDS_VIRTUAL_MACHINE_HEARTBEAT)},
    {L"AppHost", UiText(IDS_IIS_APPLICATION_HOST_HELPER_SERVICE)},
    {L"IIsSvcs", UiText(IDS_INTERNET_INFORMATION_SERVICE)},
    {L"srmsvcs", UiText(IDS_FILE_SERVER_RESOURCE_MANAGER)},
    {L"Print", UiText(IDS_PRINTER_SERVICES)},
    {L"GpSvcGroup", UiText(IDS_GROUP_POLICY)},
    {L"UnistackSvcGroup", UiText(IDS_UNISTACK_SERVICE_GROUP)},
    {L"utcsvc", UiText(IDS_UTCSVC)},
}};

bool EqualText(std::wstring_view A, std::wstring_view B)
{
    return CompareStringOrdinal(A.data(), static_cast<int>(A.size()), B.data(), static_cast<int>(B.size()), TRUE) ==
           CSTR_EQUAL;
}

TActionResult ResultOfError(DWORD Error)
{
    switch (Error) {
    case ERROR_ACCESS_DENIED:
        return TActionResult::Denied;
    case ERROR_INVALID_PARAMETER:
        return TActionResult::NotFound;
    default:
        return TActionResult::Failed;
    }
}

struct TOpenedProcess {
    TUniqueHandle Handle;
    TActionResult Result;
};

// One thread's lookup in an asynchronous Wait Chain Traversal session. Windows writes the
// nodes and the cycle flag before it calls WaitChainArrived.
struct TWaitLookup {
    struct TWaitSession* Session = nullptr;
    DWORD Count = WCT_MAX_NODE_COUNT;
    std::array<WAITCHAIN_NODE_INFO, WCT_MAX_NODE_COUNT> Nodes{};
    BOOL Cycle = FALSE;
};

struct TWaitSession {
    std::vector<TWaitLookup> Lookups;
    std::atomic<std::size_t> Pending;
    TUniqueHandle Done;
};

void FinishLookup(TWaitLookup& Lookup, DWORD Status)
{
    // The application keeps the nodes of a lookup that ended with ERROR_TOO_MANY_THREADS too.
    if (Status != ERROR_SUCCESS && Status != ERROR_TOO_MANY_THREADS) Lookup.Count = 0;
    auto& Session = *Lookup.Session;
    if (Session.Pending.fetch_sub(1) == 1) SetEvent(Session.Done.get());
}

void CALLBACK WaitChainArrived(HWCT, DWORD_PTR Context, DWORD Status, LPDWORD, PWAITCHAIN_NODE_INFO, LPBOOL)
{
    FinishLookup(*reinterpret_cast<TWaitLookup*>(Context), Status);
}

// Lets Wait Chain Traversal follow COM calls and activations, once per process, with ole32's
// exports that the SDK headers don't declare.
void FollowComWaits()
{
    [[maybe_unused]] static const bool Registered = [] {
        const auto Ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        RegisterWaitChainCOMCallback(
            reinterpret_cast<PCOGETCALLSTATE>(GetProcAddress(Ole, "CoGetCallState")),
            reinterpret_cast<PCOGETACTIVATIONSTATE>(GetProcAddress(Ole, "CoGetActivationState")));
        return true;
    }();
}

std::vector<DWORD> ThreadsOf(DWORD ProcessId)
{
    std::vector<DWORD> Threads;
    const auto Created = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (Created == INVALID_HANDLE_VALUE) return Threads;
    const TUniqueHandle Snapshot(Created);
    THREADENTRY32 Entry{.dwSize = sizeof(THREADENTRY32)};
    for (BOOL More = Thread32First(Snapshot.get(), &Entry); More; More = Thread32Next(Snapshot.get(), &Entry))
        if (Entry.th32OwnerProcessID == ProcessId) Threads.push_back(Entry.th32ThreadID);
    return Threads;
}

TWaitNode WaitNodeOf(const WAITCHAIN_NODE_INFO& Info)
{
    switch (Info.ObjectType) {
    case WctThreadType: return {TWaitNodeType::Thread, Info.ThreadObject.ProcessId, Info.ThreadObject.ThreadId};
    case WctSocketIoType:
    case WctSmbIoType: return {TWaitNodeType::NetworkIo, 0, 0};
    default: return {TWaitNodeType::Other, 0, 0};
    }
}

// Opens a process with the given access if it is still the process of the identity, which tells
// it apart from a later process with the same ID.
TOpenedProcess OpenIdentified(const TProcessIdentity& Identity, DWORD Access)
{
    TUniqueHandle Handle(OpenProcess(Access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Identity.ProcessId));
    if (!Handle) return {nullptr, ResultOfError(GetLastError())};
    FILETIME Created{}, Exited{}, Kernel{}, User{};
    if (!GetProcessTimes(Handle.get(), &Created, &Exited, &Kernel, &User) ||
        ((static_cast<std::int64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime) != Identity.CreateTime)
        return {nullptr, TActionResult::NotFound};
    return {std::move(Handle), TActionResult::Completed};
}

// The executable of the postmortem debugger in the AeDebug key: the Debugger command with its
// environment variables expanded, split by the Shell's command template rules, or for a network
// path at the first space outside quotes. Empty without a debugger.
std::wstring GlobalDebugger()
{
    std::array<wchar_t, MAX_PATH> Command{};
    DWORD Size = sizeof(Command);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\AeDebug", L"Debugger",
                     RRF_RT_REG_SZ, nullptr, Command.data(), &Size) != ERROR_SUCCESS)
        return {};
    std::array<wchar_t, 1024> Expanded{};
    if (ExpandEnvironmentStringsW(Command.data(), Expanded.data(), static_cast<DWORD>(Expanded.size())) == 0) return {};
    PWSTR Application = nullptr, Parameters = nullptr;
    if (!PathIsNetworkPathW(Expanded.data()) &&
        SUCCEEDED(SHEvaluateSystemCommandTemplate(Expanded.data(), &Application, nullptr, &Parameters))) {
        std::wstring Path(Application);
        CoTaskMemFree(Application);
        CoTaskMemFree(Parameters);
        return Path;
    }
    const std::wstring_view Text(Expanded.data());
    if (Text.starts_with(L'"')) return std::wstring(Text.substr(1, Text.find(L'"', 1) - 1));
    return std::wstring(Text.substr(0, Text.find(L' ')));
}

// Asks a responsive window to close.
void RequestClose(HWND Window)
{
    if (IsHungAppWindow(Window)) return;
    DWORD_PTR Result = 0;
    SendMessageTimeoutW(Window, WM_SYSCOMMAND, SC_CLOSE, 0, SMTO_BLOCK | SMTO_ABORTIFHUNG, CloseRequestTimeout,
                        &Result);
}

// Whether Winlogon starts the shell again after it ended (AutoRestartShell, on by default).
bool ShellRestartsItself()
{
    DWORD Value = 0;
    DWORD Size = sizeof(Value);
    return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                        L"AutoRestartShell", RRF_RT_REG_DWORD, nullptr, &Value, &Size) == ERROR_SUCCESS &&
           Value != 0;
}

// Starts the shell again when Winlogon does not. Runs on a thread pool thread, so a failure has
// nobody to report to.
void StartExplorer()
{
    std::array<wchar_t, MAX_PATH> Path{};
    ExpandEnvironmentStringsW(L"%windir%\\explorer.exe", Path.data(), static_cast<DWORD>(Path.size()));
    STARTUPINFOW Startup{.cb = sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION Started{};
    if (!CreateProcessW(Path.data(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &Startup, &Started))
        return;
    CloseHandle(Started.hThread);
    CloseHandle(Started.hProcess);
}

// Ends a process on a thread pool thread: asks its windows to close, waits up to two
// seconds for them to disappear and then terminates it with exit code 1. Restarting the
// shell uses exit code 0 and starts Explorer again when Windows does not, which needs a
// process handle with SYNCHRONIZE access.
void EndOnThreadPool(TUniqueHandle Process, std::vector<HWND> Windows, bool RestartShell)
{
    struct TWork {
        TUniqueHandle Process;
        std::vector<HWND> Windows;
        bool RestartShell;
    };
    auto Work = std::make_unique<TWork>(std::move(Process), std::move(Windows), RestartShell);
    const auto Run = [](PTP_CALLBACK_INSTANCE, void* Context) {
        const std::unique_ptr<TWork> Work(static_cast<TWork*>(Context));
        const auto Deadline = std::chrono::steady_clock::now() + WindowCloseBudget;
        for (const auto Window : Work->Windows) {
            RequestClose(Window);
            while (IsWindow(Window) && std::chrono::steady_clock::now() < Deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        TerminateProcess(Work->Process.get(), Work->RestartShell ? 0 : 1);
        if (Work->RestartShell && !ShellRestartsItself() &&
            WaitForSingleObject(Work->Process.get(), ShellExitWait) != WAIT_TIMEOUT)
            StartExplorer();
    };
    if (!TrySubmitThreadpoolCallback(Run, Work.get(), nullptr)) ThrowLastError("TrySubmitThreadpoolCallback");
    Work.release();
}

// Task Mambler ends itself by closing its windows, so it saves its settings.
void CloseOwnWindows(const std::vector<HWND>& Windows)
{
    for (const auto Window : Windows) PostMessageW(Window, WM_CLOSE, 0, 0);
}

DWORD PriorityClassOf(TPriorityClass Value)
{
    switch (Value) {
    case TPriorityClass::Idle:
        return IDLE_PRIORITY_CLASS;
    case TPriorityClass::BelowNormal:
        return BELOW_NORMAL_PRIORITY_CLASS;
    case TPriorityClass::Normal:
        return NORMAL_PRIORITY_CLASS;
    case TPriorityClass::AboveNormal:
        return ABOVE_NORMAL_PRIORITY_CLASS;
    case TPriorityClass::High:
        return HIGH_PRIORITY_CLASS;
    case TPriorityClass::Realtime:
        return REALTIME_PRIORITY_CLASS;
    }
    return NORMAL_PRIORITY_CLASS;
}

std::uint32_t CurrentSessionId()
{
    DWORD Session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &Session)) ThrowLastError("ProcessIdToSessionId");
    return Session;
}

bool RunsAsGuest()
{
    std::array<std::byte, SECURITY_MAX_SID_SIZE> Guests{};
    DWORD Size = static_cast<DWORD>(Guests.size());
    if (!CreateWellKnownSid(WinBuiltinGuestsSid, nullptr, Guests.data(), &Size)) ThrowLastError("CreateWellKnownSid");
    BOOL Member = FALSE;
    if (!CheckTokenMembership(nullptr, Guests.data(), &Member)) ThrowLastError("CheckTokenMembership");
    return Member != FALSE;
}

// The test for Switch user: Windows offers Fast User Switching, no policy hides it, and the user
// is local and no guest.
bool UserSwitchingAllowed()
{
    DWORD Hidden = 0;
    DWORD Size = sizeof(Hidden);
    const auto Policy = RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                                     L"HideFastUserSwitching", RRF_RT_REG_DWORD, nullptr, &Hidden, &Size);
    const bool PolicyHides = Policy == ERROR_SUCCESS && Hidden != 0;
    return IsOS(OS_FASTUSERSWITCHING) && !PolicyHides && !GetSystemMetrics(SM_REMOTESESSION) && !RunsAsGuest();
}

// The session functions of winsta.dll, which Windows exports without an import library.
class TWinStation {
public:
    TWinStation() : Module_(LoadLibraryExW(L"winsta.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
    {
        if (!Module_) ThrowLastError("winsta.dll");
    }

    // WinStationConnectW connects a session to the current one's terminal, given the
    // session user's password. ConnectAndLockDesktop locks the current session first.
    BOOL Connect(ULONG SessionId, PCWSTR Password) const
    {
        using TConnect = BOOLEAN(WINAPI*)(HANDLE, ULONG, ULONG, PCWSTR, BOOLEAN);
        return Function<TConnect>("WinStationConnectW")(nullptr, SessionId, CurrentLogonId, Password, TRUE);
    }

    BOOL ConnectAndLockDesktop(ULONG SessionId) const
    {
        using TConnectAndLock = BOOLEAN(WINAPI*)(HANDLE, ULONG);
        return Function<TConnectAndLock>("WinStationConnectAndLockDesktop")(nullptr, SessionId);
    }

private:
    static constexpr ULONG CurrentLogonId = static_cast<ULONG>(-1);

    template <class TFunction>
    TFunction Function(const char* Name) const
    {
        const auto Address = GetProcAddress(Module_.get(), Name);
        if (!Address) ThrowLastError(Name);
        return reinterpret_cast<TFunction>(Address);
    }

    struct TModuleDeleter {
        void operator()(HMODULE Module) const noexcept { FreeLibrary(Module); }
    };
    std::unique_ptr<std::remove_pointer_t<HMODULE>, TModuleDeleter> Module_;
};

TActionResult SessionResult(BOOL Succeeded)
{
    if (Succeeded) return TActionResult::Completed;
    const auto Error = GetLastError();
    return Error == ERROR_LOGON_FAILURE ? TActionResult::LogonFailed : ResultOfError(Error);
}

} // namespace

bool RunsAsAdministrator()
{
    std::array<std::byte, SECURITY_MAX_SID_SIZE> Administrators{};
    DWORD Size = static_cast<DWORD>(Administrators.size());
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Administrators.data(), &Size))
        ThrowLastError("CreateWellKnownSid");
    BOOL Member = FALSE;
    if (!CheckTokenMembership(nullptr, Administrators.data(), &Member)) ThrowLastError("CheckTokenMembership");
    return Member != FALSE;
}

TActionResult EndRecoveryProcess(const TProcessIdentity& Identity)
{
    if (Identity.ProcessId <= 4 || Identity.ProcessId == GetCurrentProcessId()) return TActionResult::Denied;
    const auto Opened = OpenIdentified(Identity, PROCESS_TERMINATE);
    if (!Opened.Handle) return Opened.Result;
    BOOL Critical;
    if (!IsProcessCritical(Opened.Handle.get(), &Critical)) return ResultOfError(GetLastError());
    if (Critical) return TActionResult::Denied;
    if (!TerminateProcess(Opened.Handle.get(), 1)) return ResultOfError(GetLastError());
    return TActionResult::Completed;
}

TWindowsSystem::TWindowsSystem(bool ShowSoftwareGpus, bool Measure)
    : Measure_(Measure), Administrator_(RunsAsAdministrator()), OwnSessionId_(CurrentSessionId()),
      CanSwitchUsers_(UserSwitchingAllowed()), Processes_(OwnSessionId_), ShowSoftwareGpus_(ShowSoftwareGpus)
{
    LARGE_INTEGER Frequency{};
    QueryPerformanceFrequency(&Frequency);
    CounterFrequency_ = Frequency.QuadPart;
}

std::shared_ptr<const TSnapshot> TWindowsSystem::Next(const TSnapshotRequest& Request)
{
    Trace_.Begin(++Sequence_, "request");
    if (!HardwareWorker_) {
        HardwareWorker_.emplace(
            Measure_,
            [this, Started = false](THardwareSample& Sample, const TSnapshotRequest& Options,
                                    TRefreshTrace& Trace) mutable {
                if (!Hardware_) Hardware_.emplace(ShowSoftwareGpus_);
                if (!Hardware_->TryCollect(Sample, Options, Trace)) return false;
                // Registration can block. Keep it off the snapshot path and out of
                // the first hardware sample, which a paused launch may use indefinitely.
                if (!Started && Options.Processes && Sample.Sequence > 1) {
                    Trace.Stage("subscribe");
                    Started = TryWithResources([this] { Network_.Start(Administrator_); });
                }
                return true;
            },
            [this] {
                Network_.Stop();
                Hardware_.reset();
            });
    }
    HardwareWorker_->Request(Sequence_, Request);
    auto Snapshot = std::make_shared<TSnapshot>();
    Snapshot->Sequence = Sequence_;
    auto& System = Snapshot->System;
    Trace_.Stage("cpu");
    System_.CollectProcessors(System);
    TProcessCollection Collected;
    Trace_.Stage("lock");
    std::unique_lock Lock(Mutex_);
    StartFromPrevious(*Snapshot);
    if (Request.Processes)
        CollectProcesses(*Snapshot, Request.ProcessDetails, Collected);
    else
        RepeatProcesses(*Snapshot);
    Trace_.Stage("memory");
    System_.CollectMemory(System, Processes_.CompressedBytes());
    Trace_.Stage("history");
    if (AppHistoryRequest_ && TryWithResources([&] {
            AppHistory_.emplace(SrumLibrary(), Administrator_, *AppHistoryRequest_,
                                static_cast<double>(System.ProcessorBaseGigahertz) * 1000);
        }))
        AppHistoryRequest_.reset();
    if (AppHistory_) TryWithResources([&] { Snapshot->AppHistory = AppHistory_->Collect(); });
    Snapshot->AppHistoryBegin = AppHistory_ ? AppHistory_->Begin() : 0;
    Lock.unlock();
    Trace_.Stage("merge");
    const auto Hardware = HardwareWorker_->Latest();
    const auto Now = TRefreshTrace::TClock::now();
    if (Hardware) Trace_.Hardware(Hardware->Sequence, Now - Hardware->Started);
    MergeHardware(System, Collected.Processes, Snapshot->ProcessesRead ? &Collected.IdleProcess : nullptr,
                  Hardware.get(), Previous_ ? &Previous_->System : nullptr, LastHardwareSequence_, Now);
    if (Snapshot->ProcessesRead) {
        Snapshot->Processes = std::make_shared<const std::vector<TProcessRow>>(std::move(Collected.Processes));
        Snapshot->IdleProcess = std::move(Collected.IdleProcess);
    }
    Previous_ = Snapshot;
    Trace_.Finish(Measure_, "snapshot");
    return Snapshot;
}

// The rates of the processes measure the time since the previous snapshot that read them, so
// after a time without, they are the averages over that time.
void TWindowsSystem::CollectProcesses(TSnapshot& Snapshot, const TProcessDetailRequest& Details,
                                      TProcessCollection& Collected)
{
    LARGE_INTEGER Now{};
    QueryPerformanceCounter(&Now);
    const double Elapsed = PreviousProcessTime_ == 0 ? 0.0
                                                     : static_cast<double>(Now.QuadPart - PreviousProcessTime_) /
                                                           static_cast<double>(CounterFrequency_);
    Trace_.Stage("processes");
    if (!Processes_.TryCollect({Elapsed, Snapshot.System.Cpu, System_.InterruptTime(), Details}, Collected)) {
        // A missed sample must not look like every process exited.
        Trace_.Stage("process_buffer_unavailable");
        RepeatProcesses(Snapshot);
        return;
    }
    PreviousProcessTime_ = Now.QuadPart;
    std::erase_if(EfficiencyPriorities_, [this](const auto& Entry) { return !Processes_.Identity(Entry.first); });

    RunningProcessIds_.clear();
    for (const auto& Process : Collected.Processes) RunningProcessIds_.push_back(Process.ProcessId);
    std::ranges::sort(RunningProcessIds_);
    Trace_.Stage("srum");
    Snapshot.System.NetworkSampled = Network_.Refresh(RunningProcessIds_);
    for (auto& Process : Collected.Processes) Process.NetworkBytesPerSecond = Network_.Rate(Process.ProcessId);

    // Rows that Windows lacks the memory to collect stay those of the previous snapshot.
    Trace_.Stage("services");
    TryWithResources([&] { Snapshot.Services = Services_.Collect(); });
    NameServiceHosts(*Snapshot.Services, Collected.Processes);
    Snapshot.ProcessesRead = true;
    Snapshot.Windows = std::make_shared<const std::vector<TWindowRow>>(std::move(Collected.Windows));
    Snapshot.System.ProcessCounts = Collected.Counts;
    Trace_.Stage("startup");
    TryWithResources([&] { Snapshot.Startup = Startup_.Collect(); });
    Trace_.Stage("users");
    TryWithResources([&] { Snapshot.Users = Users_.Collect(); });
}

void TWindowsSystem::StartFromPrevious(TSnapshot& Snapshot)
{
    Snapshot.ProcessesRead = false;
    if (Previous_) {
        Snapshot.Processes = Previous_->Processes;
        Snapshot.IdleProcess = Previous_->IdleProcess;
        Snapshot.Windows = Previous_->Windows;
        Snapshot.System.ProcessCounts = Previous_->System.ProcessCounts;
        Snapshot.Services = Previous_->Services;
        Snapshot.Startup = Previous_->Startup;
        Snapshot.Users = Previous_->Users;
        Snapshot.AppHistory = Previous_->AppHistory;
    } else {
        Snapshot.Processes = std::make_shared<const std::vector<TProcessRow>>();
        Snapshot.Windows = std::make_shared<const std::vector<TWindowRow>>();
        Snapshot.Services = std::make_shared<const std::vector<TServiceRow>>();
        Snapshot.Startup = std::make_shared<const std::vector<TStartupRow>>();
        Snapshot.Users = std::make_shared<const std::vector<TUserRow>>();
        Snapshot.AppHistory = std::make_shared<const std::vector<TAppHistoryRow>>();
    }
}

// The fast path for a minimized window keeps the network load of its notification icon current,
// so the network subscription is refreshed for the processes the latest collection found.
void TWindowsSystem::RepeatProcesses(TSnapshot& Snapshot)
{
    Trace_.Stage("srum");
    Snapshot.System.NetworkSampled = Network_.Refresh(RunningProcessIds_);
}

void TWindowsSystem::EndCollection()
{
    HardwareWorker_.reset();
    const std::lock_guard Lock(Mutex_);
    AppHistory_.reset();
    Previous_.reset();
}

const Srum::TLibrary& TWindowsSystem::SrumLibrary()
{
    if (!Srum_) Srum_.emplace();
    return *Srum_;
}

// The application names a service host after its first service when the host's command line
// contains -s, which marks a host of one service. Otherwise it names it after the svchost group
// of that service, with the bare group name for a group it has no title for. A name is formatted
// again only when the service's description or group or the process's own texts change.
void TWindowsSystem::NameServiceHosts(const std::vector<TServiceRow>& Services, std::vector<TProcessRow>& Processes)
{
    std::erase_if(NamedHosts_, [this](const auto& Entry) { return !Processes_.Identity(Entry.first); });
    for (auto& Process : Processes) {
        if (!EqualText(Process.Text->ImageName, L"svchost.exe")) continue;
        const auto Hosted = std::ranges::find(Services, Process.ProcessId, &TServiceRow::ProcessId);
        if (Hosted == Services.end()) continue;
        const bool SingleService = Process.Text->CommandLine.find(L"-s") != std::wstring::npos;
        if (!SingleService && Hosted->Group.empty()) continue;
        const auto& Source = SingleService ? Hosted->Description : Hosted->Group;
        auto& Named = NamedHosts_[Process.Key];
        if (Named.Base != Process.Text || Named.Source != Source) {
            auto Text = *Process.Text;
            if (SingleService) {
                Text.Name = FormatUiText(IDS_SERVICE_HOST, Source);
            } else {
                const auto Known = std::ranges::find_if(ServiceHostGroups, [&](const TServiceHostGroup& Entry) {
                    return EqualText(Entry.Group, Source);
                });
                Text.Name = Known == ServiceHostGroups.end() ? Source : FormatUiText(IDS_SERVICE_HOST, Known->Title);
            }
            Named = {Process.Text, std::make_shared<const TProcessText>(std::move(Text)), Source};
        }
        Process.Text = Named.Text;
    }
}

TActionResult TWindowsSystem::EndTask(std::uint64_t Key)
{
    if (Key & WindowKeyFlag) {
        const auto Window = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(Key & ~WindowKeyFlag));
        if (!IsWindow(Window)) return TActionResult::NotFound;
        const auto Run = [](PTP_CALLBACK_INSTANCE, void* Context) { RequestClose(static_cast<HWND>(Context)); };
        if (!TrySubmitThreadpoolCallback(Run, Window, nullptr)) ThrowLastError("TrySubmitThreadpoolCallback");
        return TActionResult::Completed;
    }
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(Key);
    if (!Identity) return TActionResult::NotFound;
    if (Identity->ProcessId == GetCurrentProcessId()) {
        CloseOwnWindows(Processes_.WindowsOf(Identity->ProcessId));
        return TActionResult::Completed;
    }
    auto Opened = OpenIdentified(*Identity, PROCESS_TERMINATE);
    if (!Opened.Handle) return Opened.Result;
    EndOnThreadPool(std::move(Opened.Handle), Processes_.WindowsOf(Identity->ProcessId), false);
    return TActionResult::Completed;
}

TActionResult TWindowsSystem::RestartExplorer(std::uint64_t ProcessKey)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    auto Opened = OpenIdentified(*Identity, PROCESS_TERMINATE | SYNCHRONIZE);
    if (!Opened.Handle) return Opened.Result;
    EndOnThreadPool(std::move(Opened.Handle), Processes_.WindowsOf(Identity->ProcessId), true);
    return TActionResult::Completed;
}

// Ends the descendants first and the process last, and stops at the first process that cannot be
// ended.
TActionResult TWindowsSystem::EndProcessTree(std::uint64_t ProcessKey)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    for (const auto& Member : Processes_.TreeOf(*Identity)) {
        if (Member.ProcessId == GetCurrentProcessId()) {
            CloseOwnWindows(Processes_.WindowsOf(Member.ProcessId));
            continue;
        }
        const auto Opened = OpenIdentified(Member, PROCESS_TERMINATE);
        if (Opened.Result == TActionResult::NotFound) continue;
        if (!Opened.Handle) return Opened.Result;
        if (!TerminateProcess(Opened.Handle.get(), 1)) return ResultOfError(GetLastError());
    }
    return TActionResult::Completed;
}

TActionResult TWindowsSystem::EndProcess(std::uint64_t ProcessKey)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    if (Identity->ProcessId == GetCurrentProcessId()) {
        CloseOwnWindows(Processes_.WindowsOf(Identity->ProcessId));
        return TActionResult::Completed;
    }
    const auto Opened = OpenIdentified(*Identity, PROCESS_TERMINATE);
    if (!Opened.Handle) return Opened.Result;
    if (!TerminateProcess(Opened.Handle.get(), 1)) return ResultOfError(GetLastError());
    return TActionResult::Completed;
}

TActionResult TWindowsSystem::SetPriority(std::uint64_t ProcessKey, TPriorityClass Value)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    const auto Opened = OpenIdentified(*Identity, PROCESS_SET_INFORMATION);
    if (!Opened.Handle) return Opened.Result;
    if (!SetPriorityClass(Opened.Handle.get(), PriorityClassOf(Value))) return ResultOfError(GetLastError());
    return TActionResult::Completed;
}

TActionResult TWindowsSystem::GetAffinity(std::uint64_t ProcessKey, std::uint64_t& Mask)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    const auto Opened = OpenIdentified(*Identity, PROCESS_QUERY_INFORMATION);
    if (!Opened.Handle) return Opened.Result;
    DWORD_PTR ProcessMask = 0, SystemMask = 0;
    if (!GetProcessAffinityMask(Opened.Handle.get(), &ProcessMask, &SystemMask)) return ResultOfError(GetLastError());
    Mask = ProcessMask;
    return TActionResult::Completed;
}

// The power throttling state {1, 1, 1} turns EcoQoS on and {1, 0, 0} returns the decision to
// Windows. The first priority class seen is kept, so turning the mode on twice does not lose it.
TActionResult TWindowsSystem::SetEfficiencyMode(std::uint64_t ProcessKey, bool Enabled)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    const auto Opened = OpenIdentified(*Identity, PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION);
    if (!Opened.Handle) return Opened.Result;
    const auto Process = Opened.Handle.get();
    const ULONG Throttled = Enabled ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    PROCESS_POWER_THROTTLING_STATE State{
        .Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION, .ControlMask = Throttled, .StateMask = Throttled};
    const auto Kept = EfficiencyPriorities_.find(ProcessKey);
    if (!Enabled) {
        if (!SetPriorityClass(Process, Kept == EfficiencyPriorities_.end() ? NORMAL_PRIORITY_CLASS : Kept->second))
            return ResultOfError(GetLastError());
        if (!SetProcessInformation(Process, ProcessPowerThrottling, &State, sizeof(State)))
            return ResultOfError(GetLastError());
        if (Kept != EfficiencyPriorities_.end()) EfficiencyPriorities_.erase(Kept);
        return TActionResult::Completed;
    }
    const auto Priority = Kept == EfficiencyPriorities_.end() ? GetPriorityClass(Process) : Kept->second;
    if (Priority == 0) return ResultOfError(GetLastError());
    if (!SetPriorityClass(Process, IDLE_PRIORITY_CLASS)) return ResultOfError(GetLastError());
    if (!SetProcessInformation(Process, ProcessPowerThrottling, &State, sizeof(State))) {
        const auto Error = GetLastError();
        SetPriorityClass(Process, Priority);
        return ResultOfError(Error);
    }
    EfficiencyPriorities_.try_emplace(ProcessKey, Priority);
    return TActionResult::Completed;
}

TActionResult TWindowsSystem::SetAffinity(std::uint64_t ProcessKey, std::uint64_t Mask)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    const auto Opened = OpenIdentified(*Identity, PROCESS_SET_INFORMATION);
    if (!Opened.Handle) return Opened.Result;
    if (!SetProcessAffinityMask(Opened.Handle.get(), static_cast<DWORD_PTR>(Mask))) return ResultOfError(GetLastError());
    return TActionResult::Completed;
}

bool TWindowsSystem::DebuggerInstalled()
{
    if (!DebuggerInstalled_) DebuggerInstalled_ = !GlobalDebugger().empty();
    return *DebuggerInstalled_;
}

// The application starts the debugger's executable with its own arguments and leaves the AeDebug
// argument template aside.
TActionResult TWindowsSystem::AttachDebugger(std::uint64_t ProcessKey)
{
    const auto Debugger = GlobalDebugger();
    if (Debugger.empty()) return TActionResult::Failed;
    std::uint32_t ProcessId = 0;
    {
        const std::lock_guard Lock(Mutex_);
        const auto Identity = Processes_.Identity(ProcessKey);
        if (!Identity) return TActionResult::NotFound;
        const auto Opened = OpenIdentified(*Identity, PROCESS_QUERY_LIMITED_INFORMATION);
        if (!Opened.Handle) return Opened.Result;
        ProcessId = Identity->ProcessId;
    }
    auto CommandLine = std::format(L"{} -p {}", Debugger, ProcessId);
    STARTUPINFOW Startup{.cb = sizeof(Startup)};
    PROCESS_INFORMATION Started{};
    if (!CreateProcessW(nullptr, CommandLine.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, nullptr,
                        &Startup, &Started))
        return TActionResult::Failed;
    CloseHandle(Started.hThread);
    CloseHandle(Started.hProcess);
    return TActionResult::Completed;
}

TUacVirtualization TWindowsSystem::GetUacVirtualization(std::uint64_t ProcessKey)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TUacVirtualization::Unknown;
    const auto Opened = OpenIdentified(*Identity, PROCESS_QUERY_LIMITED_INFORMATION);
    if (!Opened.Handle) return TUacVirtualization::Unknown;
    return UacVirtualizationOf(Opened.Handle.get(), TUacVirtualization::Unknown);
}

TActionResult TWindowsSystem::SetUacVirtualization(std::uint64_t ProcessKey, bool Enabled)
{
    const std::lock_guard Lock(Mutex_);
    const auto Identity = Processes_.Identity(ProcessKey);
    if (!Identity) return TActionResult::NotFound;
    const auto Opened = OpenIdentified(*Identity, PROCESS_QUERY_INFORMATION);
    if (!Opened.Handle) return Opened.Result;
    HANDLE TokenHandle = nullptr;
    if (!OpenProcessToken(Opened.Handle.get(), TOKEN_ADJUST_DEFAULT, &TokenHandle)) return ResultOfError(GetLastError());
    const TUniqueHandle Token(TokenHandle);
    DWORD Value = Enabled ? 1 : 0;
    if (!SetTokenInformation(Token.get(), TokenVirtualizationEnabled, &Value, sizeof(Value)))
        return ResultOfError(GetLastError());
    return TActionResult::Completed;
}

// The dump holds the full memory with handles, threads and unloaded modules, skips memory that
// cannot be read and adds an Intel Processor Trace when one runs.
TActionResult TWindowsSystem::WriteDumpFile(std::uint64_t ProcessKey, const std::wstring& Path)
{
    TOpenedProcess Opened;
    {
        const std::lock_guard Lock(Mutex_);
        const auto Identity = Processes_.Identity(ProcessKey);
        if (!Identity) return TActionResult::NotFound;
        Opened = OpenIdentified(*Identity, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE);
    }
    if (!Opened.Handle) return Opened.Result;
    HANDLE Created;
    {
        // The temporary folder belongs to the user, who must not gain a write from an elevated process.
        std::optional<TStandardUserAccess> Access;
        if (Administrator_) Access.emplace();
        Created = CreateFileW(Path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
        if (Created == INVALID_HANDLE_VALUE) return ResultOfError(GetLastError());
    }
    TUniqueHandle File(Created);
    constexpr auto Type = static_cast<MINIDUMP_TYPE>(MiniDumpWithFullMemory | MiniDumpWithHandleData |
                                                     MiniDumpWithUnloadedModules | MiniDumpWithFullMemoryInfo |
                                                     MiniDumpWithThreadInfo | MiniDumpIgnoreInaccessibleMemory |
                                                     MiniDumpWithIptTrace);
    if (MiniDumpWriteDump(Opened.Handle.get(), GetProcessId(Opened.Handle.get()), File.get(), Type, nullptr, nullptr,
                          nullptr))
        return TActionResult::Completed;
    // Opening the process already checked the access, so this is another failure. The
    // incomplete file goes.
    FILE_DISPOSITION_INFO Disposition{TRUE};
    SetFileInformationByHandle(File.get(), FileDispositionInfo, &Disposition, sizeof(Disposition));
    return TActionResult::Failed;
}

bool TWindowsSystem::LiveKernelDumpsDisabled()
{
    return LiveKernelDump::Disabled();
}

bool TWindowsSystem::EnableDebugPrivilege()
{
    return LiveKernelDump::EnableDebugPrivilege();
}

std::unique_ptr<ILiveKernelDump> TWindowsSystem::CreateLiveKernelDump(std::int32_t& Error)
{
    return LiveKernelDump::Create(Error);
}

TActionResult TWindowsSystem::ControlService(std::wstring_view Name, TServiceCommand Command)
{
    const std::lock_guard Lock(Mutex_);
    return Services_.Control(Name, Command);
}

// The lookup: one asynchronous session with a lookup per thread, following other processes, COM
// and network I/O. The process handle stays open, so its threads keep their process.
TActionResult TWindowsSystem::ReadWaitChains(std::uint64_t ProcessKey, std::vector<TWaitChain>& Chains)
{
    TOpenedProcess Opened;
    {
        const std::lock_guard Lock(Mutex_);
        const auto Identity = Processes_.Identity(ProcessKey);
        if (!Identity) return TActionResult::NotFound;
        Opened = OpenIdentified(*Identity, PROCESS_QUERY_LIMITED_INFORMATION);
    }
    if (!Opened.Handle) return Opened.Result;
    const auto Threads = ThreadsOf(GetProcessId(Opened.Handle.get()));
    if (Threads.empty()) return TActionResult::Failed;
    FollowComWaits();

    TWaitSession Session{std::vector<TWaitLookup>(Threads.size()), Threads.size(),
                         TUniqueHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr))};
    if (!Session.Done) return ResultOfError(GetLastError());
    const auto Wct = OpenThreadWaitChainSession(WCT_ASYNC_OPEN_FLAG, WaitChainArrived);
    if (!Wct) return ResultOfError(GetLastError());
    constexpr DWORD Flags = WCT_OUT_OF_PROC_FLAG | WCT_OUT_OF_PROC_COM_FLAG | WCT_NETWORK_IO_FLAG;
    for (std::size_t Index = 0; Index < Threads.size(); ++Index) {
        auto& Lookup = Session.Lookups[Index];
        Lookup.Session = &Session;
        if (!GetThreadWaitChain(Wct, reinterpret_cast<DWORD_PTR>(&Lookup), Flags, Threads[Index], &Lookup.Count,
                                Lookup.Nodes.data(), &Lookup.Cycle))
            if (const auto Error = GetLastError(); Error != ERROR_IO_PENDING) FinishLookup(Lookup, Error);
    }
    WaitForSingleObject(Session.Done.get(), INFINITE);
    CloseThreadWaitChainSession(Wct);

    for (const auto& Lookup : Session.Lookups) {
        auto& Chain = Chains.emplace_back();
        Chain.Cycle = Lookup.Cycle != FALSE;
        for (const auto& Info : std::span(Lookup.Nodes).first(Lookup.Count)) Chain.Nodes.push_back(WaitNodeOf(Info));
    }
    return TActionResult::Completed;
}

TActionResult TWindowsSystem::SetStartupEnabled(std::wstring_view EntryId, bool Enabled)
{
    const std::lock_guard Lock(Mutex_);
    return Startup_.SetEnabled(EntryId, Enabled);
}

void TWindowsSystem::StartAppHistory(std::optional<std::uint64_t> StoredBegin)
{
    const std::lock_guard Lock(Mutex_);
    if (!AppHistory_) AppHistoryRequest_ = AppHistoryBegin(StoredBegin);
}

std::uint64_t TWindowsSystem::DeleteAppHistory()
{
    const std::lock_guard Lock(Mutex_);
    if (AppHistory_) return AppHistory_->Clear();
    // The collection has not started yet and begins now instead.
    FILETIME Now{};
    GetSystemTimeAsFileTime(&Now);
    AppHistoryRequest_ = (static_cast<std::uint64_t>(Now.dwHighDateTime) << 32) | Now.dwLowDateTime;
    return *AppHistoryRequest_;
}

TActionResult TWindowsSystem::DisconnectSession(std::uint32_t SessionId)
{
    return SessionResult(WTSDisconnectSession(WTS_CURRENT_SERVER_HANDLE, SessionId, FALSE));
}

TActionResult TWindowsSystem::SignOutSession(std::uint32_t SessionId)
{
    return SessionResult(WTSLogoffSession(WTS_CURRENT_SERVER_HANDLE, SessionId, FALSE));
}

TActionResult TWindowsSystem::ConnectSession(std::uint32_t SessionId, std::wstring_view Password)
{
    const std::wstring Terminated(Password);
    return SessionResult(TWinStation().Connect(SessionId, Terminated.c_str()));
}

TActionResult TWindowsSystem::SwitchToSession(std::uint32_t SessionId)
{
    return SessionResult(TWinStation().ConnectAndLockDesktop(SessionId));
}

// An information message box on top, without waiting for an answer.
TActionResult TWindowsSystem::SendSessionMessage(std::uint32_t SessionId, std::wstring_view Title,
                                                 std::wstring_view Message)
{
    std::wstring TitleText(Title), MessageText(Message);
    DWORD Response = 0;
    return SessionResult(WTSSendMessageW(WTS_CURRENT_SERVER_HANDLE, SessionId, TitleText.data(),
                                         static_cast<DWORD>(TitleText.size() * sizeof(wchar_t)), MessageText.data(),
                                         static_cast<DWORD>(MessageText.size() * sizeof(wchar_t)),
                                         MB_TOPMOST | MB_ICONINFORMATION, 0, &Response, FALSE));
}

} // namespace TaskMambler
