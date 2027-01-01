#include "app/details_view.hpp"
#include "model/ui_text.hpp"
#include "app/clipboard.hpp"
#include "app/dump_dialogs.hpp"
#include "app/live_dump_dialogs.hpp"
#include "app/select_items_form.hpp"
#include "app/shell_commands.hpp"
#include "app/task_commands.hpp"
#include "app/usage.hpp"
#include "app/wait_chain_form.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <stdexcept>

namespace TaskMambler {
namespace {

using enum Dcl::THeaderAlignment;

// The CPU column's fitting width: the for its whole percent, and room for "< 0.01" and "100.00"
// while the column shows fractions.
constexpr int CpuFitWidth = 40;
constexpr int FractionalCpuFitWidth = 50;

// The column groups of Select columns, in the order it lists them.
enum TColumnGroup {
    ProcessGroup, CpuGroup, MemoryGroup, DiskGroup, HandlesGroup, GpuGroup, NpuGroup, CompatibilityGroup, SecurityGroup
};
const std::array ColumnGroups{UiText(IDS_PROCESS), UiText(IDS_CPU), UiText(IDS_MEMORY), UiText(IDS_DISK_AND_I_O),
                              UiText(IDS_HANDLES_AND_OBJECTS), UiText(IDS_GPU), UiText(IDS_NPU),
                              UiText(IDS_COMPATIBILITY), UiText(IDS_SECURITY)};

// Indexed by TDetailsColumn. Identifiers and texts sort in ascending order on their first
// click, amounts in descending order.
const std::array<TListColumnSpec, DetailsColumnCount> ColumnSpecs{{
    {UiText(IDS_NAME), Left, false, 145, {}, ProcessGroup},
    {UiText(IDS_PACKAGE_NAME), Left, false, ShrinkableWidth, {}, ProcessGroup, UiText(IDS_ABOUT_PACKAGE_NAME)},
    {UiText(IDS_PID), Left, false, 50, UiText(IDS_TIP_PID), ProcessGroup},
    {UiText(IDS_STATUS), Left, false, FlexibleWidth, UiText(IDS_TIP_STATUS), ProcessGroup},
    {UiText(IDS_USER_NAME), Left, false, 80, {}, ProcessGroup, UiText(IDS_ABOUT_USER_NAME)},
    {UiText(IDS_SESSION_ID), Left, false, FlexibleWidth, {}, ProcessGroup, UiText(IDS_ABOUT_SESSION_ID)},
    {UiText(IDS_JOB_OBJECT_ID), Left, false, FlexibleWidth, UiText(IDS_TIP_JOB_OBJECT_ID), ProcessGroup},
    {UiText(IDS_CPU), Right, true, CpuFitWidth, UiText(IDS_ABOUT_CPU), CpuGroup},
    {UiText(IDS_CPU_UTILITY), Right, true, FlexibleWidth, UiText(IDS_TIP_CPU_UTILITY), CpuGroup},
    {UiText(IDS_CPU_TIME), Right, true, FlexibleWidth, UiText(IDS_TIP_CPU_TIME), CpuGroup},
    {UiText(IDS_CYCLE), Right, true, 60, UiText(IDS_TIP_CYCLE), CpuGroup},
    {UiText(IDS_WORKING_SET_MEMORY), Right, true, 80, UiText(IDS_TIP_WORKING_SET_MEMORY), MemoryGroup},
    {UiText(IDS_PEAK_WORKING_SET_MEMORY), Right, true, FlexibleWidth, UiText(IDS_TIP_PEAK_WORKING_SET_MEMORY), MemoryGroup},
    {UiText(IDS_WORKING_SET_DELTA_MEMORY), Right, true, 50, UiText(IDS_TIP_WORKING_SET_DELTA_MEMORY), MemoryGroup},
    {UiText(IDS_MEMORY_ACTIVE_PRIVATE_WORKING_SET), Right, true, 80, UiText(IDS_TIP_MEMORY_ACTIVE_PRIVATE_WORKING_SET), MemoryGroup},
    {UiText(IDS_MEMORY_PRIVATE_WORKING_SET), Right, true, 80, UiText(IDS_TIP_MEMORY_PRIVATE_WORKING_SET), MemoryGroup},
    {UiText(IDS_MEMORY_SHARED_WORKING_SET), Right, true, FlexibleWidth, UiText(IDS_TIP_MEMORY_SHARED_WORKING_SET), MemoryGroup},
    {UiText(IDS_COMMIT_SIZE), Right, true, FlexibleWidth, UiText(IDS_TIP_COMMIT_SIZE), MemoryGroup},
    {UiText(IDS_PAGED_POOL), Right, true, FlexibleWidth, UiText(IDS_TIP_PAGED_POOL), MemoryGroup},
    {UiText(IDS_NP_POOL), Right, true, FlexibleWidth, UiText(IDS_TIP_NP_POOL), MemoryGroup},
    {UiText(IDS_PAGE_FAULTS), Right, true, FlexibleWidth, UiText(IDS_TIP_PAGE_FAULTS), MemoryGroup},
    {UiText(IDS_PF_DELTA), Right, true, 40, UiText(IDS_TIP_PF_DELTA), MemoryGroup},
    {UiText(IDS_BASE_PRIORITY), Right, true, FlexibleWidth, UiText(IDS_TIP_BASE_PRIORITY), CpuGroup},
    {UiText(IDS_HANDLES), Right, true, 35, UiText(IDS_TIP_HANDLES), HandlesGroup},
    {UiText(IDS_THREADS), Right, true, 35, UiText(IDS_TIP_THREADS), HandlesGroup},
    {UiText(IDS_USER_OBJECTS), Right, true, 35, UiText(IDS_TIP_USER_OBJECTS), HandlesGroup},
    {UiText(IDS_GDI_OBJECTS), Right, true, 35, UiText(IDS_TIP_GDI_OBJECTS), HandlesGroup},
    {UiText(IDS_I_O_READS), Right, true, FlexibleWidth, UiText(IDS_TIP_I_O_READS), DiskGroup},
    {UiText(IDS_I_O_WRITES), Right, true, FlexibleWidth, UiText(IDS_TIP_I_O_WRITES), DiskGroup},
    {UiText(IDS_I_O_OTHER), Right, true, FlexibleWidth, UiText(IDS_TIP_I_O_OTHER), DiskGroup},
    {UiText(IDS_I_O_READ_BYTES), Right, true, 50, UiText(IDS_TIP_I_O_READ_BYTES), DiskGroup},
    {UiText(IDS_I_O_WRITE_BYTES), Right, true, 50, UiText(IDS_TIP_I_O_WRITE_BYTES), DiskGroup},
    {UiText(IDS_I_O_OTHER_BYTES), Right, true, 50, UiText(IDS_TIP_I_O_OTHER_BYTES), DiskGroup},
    {UiText(IDS_IMAGE_PATH_NAME), Left, false, FlexibleWidth, UiText(IDS_TIP_IMAGE_PATH_NAME), ProcessGroup},
    {UiText(IDS_COMMAND_LINE), Left, false, FlexibleWidth, UiText(IDS_TIP_COMMAND_LINE), ProcessGroup},
    {UiText(IDS_OPERATING_SYSTEM_CONTEXT), Left, false, FlexibleWidth, UiText(IDS_TIP_OPERATING_SYSTEM_CONTEXT), CompatibilityGroup},
    {UiText(IDS_PLATFORM), Left, false, 60, UiText(IDS_TIP_PLATFORM), CompatibilityGroup},
    {UiText(IDS_ARCHITECTURE), Left, false, 60, UiText(IDS_TIP_ARCHITECTURE), CompatibilityGroup},
    {UiText(IDS_ELEVATED), Left, false, FlexibleWidth, UiText(IDS_TIP_ELEVATED), SecurityGroup},
    {UiText(IDS_UAC_VIRTUALIZATION), Left, false, FlexibleWidth, UiText(IDS_TIP_UAC_VIRTUALIZATION), SecurityGroup},
    {UiText(IDS_DESCRIPTION), Left, false, FillWidth, {}, ProcessGroup, UiText(IDS_ABOUT_DESCRIPTION)},
    {UiText(IDS_DATA_EXECUTION_PREVENTION), Left, false, 50, UiText(IDS_TIP_DATA_EXECUTION_PREVENTION), SecurityGroup},
    {UiText(IDS_ENTERPRISE_CONTEXT), Left, false, 120, {}, SecurityGroup, UiText(IDS_ABOUT_ENTERPRISE_CONTEXT)},
    {UiText(IDS_DPI_AWARENESS), Left, false, FlexibleWidth, UiText(IDS_TIP_DPI_AWARENESS), CompatibilityGroup},
    {UiText(IDS_POWER_THROTTLING), Left, false, 50, {}, CpuGroup, UiText(IDS_ABOUT_POWER_THROTTLING)},
    {UiText(IDS_GPU), Right, true, 40, UiText(IDS_ABOUT_GPU), GpuGroup},
    {UiText(IDS_GPU_ENGINE), Left, false, 145, UiText(IDS_TIP_GPU_ENGINE), GpuGroup},
    {UiText(IDS_DEDICATED_GPU_MEMORY), Right, true, 80, UiText(IDS_TIP_DEDICATED_GPU_MEMORY), GpuGroup},
    {UiText(IDS_SHARED_GPU_MEMORY), Right, true, 80, UiText(IDS_TIP_SHARED_GPU_MEMORY), GpuGroup},
    {UiText(IDS_HARDWARE_ENFORCED_STACK_PROTECTION), Left, false, FlexibleWidth,
     UiText(IDS_TIP_HARDWARE_ENFORCED_STACK_PROTECTION), SecurityGroup},
    {UiText(IDS_EXTENDED_CONTROL_FLOW_GUARD), Left, false, FlexibleWidth, UiText(IDS_TIP_EXTENDED_CONTROL_FLOW_GUARD), SecurityGroup},
    {UiText(IDS_ISOLATION), Left, false, FlexibleWidth, UiText(IDS_TIP_ISOLATION), SecurityGroup},
    {UiText(IDS_NPU), Right, true, 40, UiText(IDS_ABOUT_NPU), NpuGroup},
    {UiText(IDS_NPU_ENGINE), Left, false, 145, UiText(IDS_TIP_NPU_ENGINE), NpuGroup},
    {UiText(IDS_DEDICATED_NPU_MEMORY), Right, true, 80, UiText(IDS_TIP_DEDICATED_NPU_MEMORY), NpuGroup},
    {UiText(IDS_SHARED_NPU_MEMORY), Right, true, 80, UiText(IDS_TIP_SHARED_NPU_MEMORY), NpuGroup},
}};

// The Set priority submenu order.
constexpr std::array PriorityOrder{TPriorityClass::Realtime,    TPriorityClass::High,
                                   TPriorityClass::AboveNormal, TPriorityClass::Normal,
                                   TPriorityClass::BelowNormal, TPriorityClass::Idle};
const std::array<std::wstring_view, PriorityOrder.size()> PriorityCaptions{
    UiText(IDS_REALTIME_MENU), UiText(IDS_HIGH_MENU), UiText(IDS_ABOVE_NORMAL_MENU), UiText(IDS_NORMAL_MENU), UiText(IDS_BELOW_NORMAL_MENU), UiText(IDS_LOW_MENU)};

// System interrupts stands for a process ID no process has. The PID column shows a dash.
constexpr std::uint32_t SystemInterruptsId = 1, SystemProcessId = 4;

std::wstring_view StatusText(TProcessStatus Status)
{
    switch (Status) {
    case TProcessStatus::Running: return UiText(IDS_RUNNING);
    case TProcessStatus::Exited: return UiText(IDS_EXITED);
    case TProcessStatus::Suspended: return UiText(IDS_SUSPENDED);
    case TProcessStatus::NotResponding: return UiText(IDS_NOT_RESPONDING);
    }
    throw std::invalid_argument("Unknown process status.");
}

std::wstring_view PriorityText(TPriorityClass Priority)
{
    switch (Priority) {
    case TPriorityClass::Idle: return UiText(IDS_LOW);
    case TPriorityClass::BelowNormal: return UiText(IDS_BELOW_NORMAL);
    case TPriorityClass::Normal: return UiText(IDS_NORMAL);
    case TPriorityClass::AboveNormal: return UiText(IDS_ABOVE_NORMAL);
    case TPriorityClass::High: return UiText(IDS_HIGH);
    case TPriorityClass::Realtime: return UiText(IDS_REALTIME);
    }
    throw std::invalid_argument("Unknown priority class.");
}

// The labels of the process machine types. On ARM64 Windows, an x64 or x86 process that runs a
// hybrid main image is ARM64 compatible. Unknown types show nothing.
std::wstring_view ArchitectureText(const TProcessRow& Process)
{
    switch (Process.Machine) {
    case IMAGE_FILE_MACHINE_I386: return Process.HybridImage ? UiText(IDS_ARM64_X86_COMPATIBLE) : L"x86";
    case IMAGE_FILE_MACHINE_AMD64: return Process.HybridImage ? UiText(IDS_ARM64_X64_COMPATIBLE) : L"x64";
    case IMAGE_FILE_MACHINE_ARMNT: return L"Arm";
    case IMAGE_FILE_MACHINE_ARM64: return L"Arm64";
    default: return L"";
    }
}

// A 32-bit process runs a 32-bit machine type.
std::wstring_view PlatformText(std::uint16_t Machine)
{
    switch (Machine) {
    case 0: return L"";
    case IMAGE_FILE_MACHINE_I386:
    case IMAGE_FILE_MACHINE_ARMNT: return UiText(IDS_32_BIT);
    default: return UiText(IDS_64_BIT);
    }
}

std::wstring_view ElevatedText(const std::optional<bool>& Elevated)
{
    if (!Elevated) return L"";
    return *Elevated ? UiText(IDS_YES) : UiText(IDS_NO);
}

std::wstring_view PackageNameText(const TProcessRow& Process)
{
    if (!Process.App) return L"";
    return Process.App->PackageName;
}

// The Details page counts a process's GPU use from 1 percentage point on, in the GPU and the GPU
// engine column alike.
float DetailsGpu(const TProcessRow& Process)
{
    return Process.Gpu >= 0.01f ? Process.Gpu : 0.0f;
}

std::wstring_view GpuEngineText(const TProcessRow& Process)
{
    if (!Process.GpuEngine || DetailsGpu(Process) == 0) return L"";
    return *Process.GpuEngine;
}

// The NPU columns share the GPU columns' pipeline and thresholds.
float DetailsNpu(const TProcessRow& Process)
{
    return Process.Npu >= 0.01f ? Process.Npu : 0.0f;
}

std::wstring_view NpuEngineText(const TProcessRow& Process)
{
    if (!Process.NpuEngine || DetailsNpu(Process) == 0) return L"";
    return *Process.NpuEngine;
}

std::wstring_view OperatingSystemContextText(TOperatingSystemContext Context)
{
    switch (Context) {
    case TOperatingSystemContext::None: return L"";
    case TOperatingSystemContext::WindowsXp: return UiText(IDS_WINDOWS_XP);
    case TOperatingSystemContext::WindowsVista: return UiText(IDS_WINDOWS_VISTA);
    case TOperatingSystemContext::Windows7: return UiText(IDS_WINDOWS_7);
    case TOperatingSystemContext::Windows8: return UiText(IDS_WINDOWS_8);
    case TOperatingSystemContext::Windows81: return UiText(IDS_WINDOWS_8_1);
    }
    throw std::invalid_argument("Unknown operating system context.");
}

std::wstring_view UacVirtualizationText(TUacVirtualization Virtualization)
{
    switch (Virtualization) {
    case TUacVirtualization::Unknown: return L"";
    case TUacVirtualization::Disabled: return UiText(IDS_DISABLED);
    case TUacVirtualization::Enabled: return UiText(IDS_ENABLED);
    case TUacVirtualization::NotAllowed: return UiText(IDS_NOT_ALLOWED);
    }
    throw std::invalid_argument("Unknown UAC virtualization state.");
}

std::wstring_view DataExecutionPreventionText(const std::optional<bool>& Enabled)
{
    if (!Enabled) return L"";
    return *Enabled ? UiText(IDS_ENABLED) : UiText(IDS_DISABLED);
}

std::wstring_view DpiAwarenessText(TDpiAwareness Awareness)
{
    switch (Awareness) {
    case TDpiAwareness::Unavailable: return UiText(IDS_UNAVAILABLE);
    case TDpiAwareness::Unaware: return UiText(IDS_UNAWARE);
    case TDpiAwareness::UnawareGdiScaled: return UiText(IDS_UNAWARE_GDI_SCALED);
    case TDpiAwareness::System: return UiText(IDS_SYSTEM);
    case TDpiAwareness::PerMonitor: return UiText(IDS_PER_MONITOR);
    case TDpiAwareness::PerMonitorV2: return UiText(IDS_PER_MONITOR_V2);
    }
    throw std::invalid_argument("Unknown DPI awareness.");
}

std::wstring_view StackProtectionText(TStackProtection Protection)
{
    switch (Protection) {
    case TStackProtection::Unknown: return L"";
    case TStackProtection::Disabled: return UiText(IDS_DISABLED);
    case TStackProtection::CompatibleModules: return UiText(IDS_COMPATIBLE_MODULES_ONLY);
    case TStackProtection::AllModules: return UiText(IDS_ALL_MODULES);
    case TStackProtection::CompatibleModulesAudit: return UiText(IDS_COMPATIBLE_MODULES_ONLY_AUDIT_MODE);
    case TStackProtection::AllModulesAudit: return UiText(IDS_ALL_MODULES_AUDIT_MODE);
    }
    throw std::invalid_argument("Unknown stack protection.");
}

std::wstring_view ExtendedFlowGuardText(TExtendedFlowGuard Guard)
{
    switch (Guard) {
    case TExtendedFlowGuard::Unknown: return L"";
    case TExtendedFlowGuard::Disabled: return UiText(IDS_DISABLED);
    case TExtendedFlowGuard::Enabled: return UiText(IDS_ENABLED);
    case TExtendedFlowGuard::EnabledAudit: return UiText(IDS_ENABLED_AUDIT_MODE);
    }
    throw std::invalid_argument("Unknown extended control flow guard state.");
}

// The Power throttling column shows whether the process runs in Efficiency mode.
std::wstring_view PowerThrottlingText(bool EfficiencyMode)
{
    return EfficiencyMode ? UiText(IDS_ENABLED) : UiText(IDS_DISABLED);
}

// The integer percent: two digits, at most 99, and a trailing space.
void AppendPercent(std::wstring& Text, float Share)
{
    std::format_to(std::back_inserter(Text), L"{:02.0f} ", std::min(99.0f, Share * 100));
}

// Hours, minutes and seconds, with the days counted in the hours.
void AppendElapsed(std::wstring& Text, double Seconds)
{
    const auto Whole = static_cast<std::uint64_t>(Seconds);
    std::format_to(std::back_inserter(Text), L"{}:{:02}:{:02}", Whole / 3600, Whole / 60 % 60, Whole % 60);
}

// The digit grouping of LOCALE_SGROUPING in NUMBERFMT's form: "3;0" is 3, "3;2;0" is 32
// and "3", which does not repeat, is 30.
UINT GroupingOf(std::wstring_view Pattern)
{
    std::wstring Digits;
    for (const auto Character : Pattern)
        if (Character != L';') Digits += Character;
    if (Pattern.ends_with(L";0"))
        Digits.pop_back();
    else
        Digits += L'0';
    return static_cast<UINT>(std::stoul(Digits));
}

std::wstring LocaleText(LCTYPE Type)
{
    std::array<wchar_t, 16> Buffer{};
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, Type, Buffer.data(), static_cast<int>(Buffer.size()));
    return Buffer.data();
}

UINT LocaleNumber(LCTYPE Type)
{
    DWORD Value = 0;
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, Type | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&Value),
                    sizeof(Value) / sizeof(wchar_t));
    return Value;
}

template <class T>
int CompareBy(const TProcessRow& A, const TProcessRow& B, T TProcessRow::* Field)
{
    return Compare(A.*Field, B.*Field);
}

// CpuFractions orders the CPU column by the exact usage, as its fractional display shows it,
// and processes without usage by their cycles, so the ones that ran come first.
int CompareColumn(TDetailsColumn Column, const TProcessRow& A, const TProcessRow& B, bool CpuFractions)
{
    using enum TDetailsColumn;
    switch (Column) {
    case Name: return CompareText(A.Text->ImageName, B.Text->ImageName);
    case PackageName: return CompareText(PackageNameText(A), PackageNameText(B));
    case ProcessId: return CompareBy(A, B, &TProcessRow::ProcessId);
    case Status: return CompareBy(A, B, &TProcessRow::Status);
    case UserName: return CompareText(A.Text->UserName, B.Text->UserName);
    case SessionId: return CompareBy(A, B, &TProcessRow::SessionId);
    case JobObjectId: return CompareBy(A, B, &TProcessRow::JobObjectId);
    case Cpu:
        if (!CpuFractions) return Compare(std::lround(A.Cpu * 100), std::lround(B.Cpu * 100));
        if (const auto Result = CompareBy(A, B, &TProcessRow::Cpu); Result != 0) return Result;
        return CompareBy(A, B, &TProcessRow::CyclePercent);
    case CpuUtility: return Compare(std::lround(A.CpuUtility * 100), std::lround(B.CpuUtility * 100));
    case CpuTime: return Compare(std::floor(A.CpuSeconds), std::floor(B.CpuSeconds));
    case Cycle: return Compare(std::lround(A.CyclePercent), std::lround(B.CyclePercent));
    case WorkingSet: return CompareBy(A, B, &TProcessRow::WorkingSet);
    case PeakWorkingSet: return CompareBy(A, B, &TProcessRow::PeakWorkingSet);
    case WorkingSetDelta: return CompareBy(A, B, &TProcessRow::WorkingSetDeltaKilobytes);
    case ActivePrivateWorkingSet:
    case PrivateWorkingSet: return CompareBy(A, B, &TProcessRow::PrivateWorkingSet);
    case SharedWorkingSet:
        return Compare(A.WorkingSet - std::min(A.WorkingSet, A.PrivateWorkingSet),
                       B.WorkingSet - std::min(B.WorkingSet, B.PrivateWorkingSet));
    case CommitSize: return CompareBy(A, B, &TProcessRow::PrivateBytes);
    case PagedPool: return CompareBy(A, B, &TProcessRow::PagedPool);
    case NonPagedPool: return CompareBy(A, B, &TProcessRow::NonPagedPool);
    case PageFaults: return CompareBy(A, B, &TProcessRow::PageFaults);
    case PageFaultDelta: return CompareBy(A, B, &TProcessRow::PageFaultDelta);
    case BasePriority: return CompareBy(A, B, &TProcessRow::Priority);
    case Handles: return CompareBy(A, B, &TProcessRow::HandleCount);
    case Threads: return CompareBy(A, B, &TProcessRow::ThreadCount);
    case UserObjects: return CompareBy(A, B, &TProcessRow::UserObjects);
    case GdiObjects: return CompareBy(A, B, &TProcessRow::GdiObjects);
    case IoReads: return CompareBy(A, B, &TProcessRow::IoReads);
    case IoWrites: return CompareBy(A, B, &TProcessRow::IoWrites);
    case IoOther: return CompareBy(A, B, &TProcessRow::IoOther);
    case IoReadBytes: return CompareBy(A, B, &TProcessRow::IoReadBytes);
    case IoWriteBytes: return CompareBy(A, B, &TProcessRow::IoWriteBytes);
    case IoOtherBytes: return CompareBy(A, B, &TProcessRow::IoOtherBytes);
    case ImagePath: return CompareText(A.Text->ImagePath, B.Text->ImagePath);
    case CommandLine: return CompareText(A.Text->CommandLine, B.Text->CommandLine);
    case OperatingSystemContext:
        return CompareText(OperatingSystemContextText(A.OperatingSystemContext),
                           OperatingSystemContextText(B.OperatingSystemContext));
    case Platform: return CompareText(PlatformText(A.Machine), PlatformText(B.Machine));
    case Architecture: return CompareText(ArchitectureText(A), ArchitectureText(B));
    case Elevated: return CompareText(ElevatedText(A.Elevated), ElevatedText(B.Elevated));
    case UacVirtualization:
        return CompareText(UacVirtualizationText(A.UacVirtualization), UacVirtualizationText(B.UacVirtualization));
    case Description: return CompareText(A.Text->Description, B.Text->Description);
    case DataExecutionPrevention:
        return CompareText(DataExecutionPreventionText(A.DataExecutionPrevention),
                           DataExecutionPreventionText(B.DataExecutionPrevention));
    case EnterpriseContext: return CompareText(A.EnterpriseContext, B.EnterpriseContext);
    case DpiAwareness: return CompareText(DpiAwarenessText(A.DpiAwareness), DpiAwarenessText(B.DpiAwareness));
    case PowerThrottling: return Compare(A.EfficiencyMode, B.EfficiencyMode);
    case Gpu: return Compare(std::lround(DetailsGpu(A) * 100), std::lround(DetailsGpu(B) * 100));
    case GpuEngine: return CompareText(GpuEngineText(A), GpuEngineText(B));
    case DedicatedGpuMemory: return CompareBy(A, B, &TProcessRow::DedicatedGpuMemory);
    case SharedGpuMemory: return CompareBy(A, B, &TProcessRow::SharedGpuMemory);
    case StackProtection:
        return CompareText(StackProtectionText(A.StackProtection), StackProtectionText(B.StackProtection));
    case ExtendedFlowGuard:
        return CompareText(ExtendedFlowGuardText(A.ExtendedFlowGuard), ExtendedFlowGuardText(B.ExtendedFlowGuard));
    case Isolation: return CompareText(IsolationText(A.Isolation), IsolationText(B.Isolation));
    case Npu: return Compare(std::lround(DetailsNpu(A) * 100), std::lround(DetailsNpu(B) * 100));
    case NpuEngine: return CompareText(NpuEngineText(A), NpuEngineText(B));
    case DedicatedNpuMemory: return CompareBy(A, B, &TProcessRow::DedicatedNpuMemory);
    case SharedNpuMemory: return CompareBy(A, B, &TProcessRow::SharedNpuMemory);
    }
    throw std::invalid_argument("Unknown Details column.");
}

// Do not open a separate error dialog for every inaccessible process.
template <class TAction>
void ApplyToProcesses(HWND Owner, std::span<const std::uint64_t> Keys, unsigned Error, TAction Action,
                      unsigned Summary = IDS_PROCESS_ACTION_FAILURES)
{
    std::size_t Failed = 0;
    for (const auto Key : Keys) {
        const auto Result = Action(Key);
        if (Result == TActionResult::Completed) continue;
        if (Keys.size() == 1) {
            ReportFailure(Owner, UiText(Error), Result);
            return;
        }
        ++Failed;
    }
    if (Failed)
        MessageBoxW(GetAncestor(Owner, GA_ROOT),
                    FormatUiText(Summary, Failed, Keys.size()).c_str(),
                    UiText(Error).data(), MB_OK | MB_ICONWARNING);
}

} // namespace

TDetailsView::TDetailsView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TListPage(Key, Context.Host, UiText(IDS_DETAILS), ColumnSpecs, ColumnGroups, ToListLayout(Context.Settings.Details),
                ToListLayout(DefaultDetailsSettings()), Context.Settings.FitListColumns),
      Changes_(Context.Model.ProcessChanges()), Actions_(Context.Actions), Settings_(Context.Settings), Icons_(Context.Icons),
      DecimalSeparator_(LocaleText(LOCALE_SDECIMAL)), ThousandSeparator_(LocaleText(LOCALE_STHOUSAND)),
      Menu_(Create<Dcl::TContextMenu>()), EndTaskItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      EndTreeItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      EfficiencyModeItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      PrioritySeparator_(Menu_.AddItem(Dcl::TMenuItemKind::Separator)),
      PriorityItem_(Menu_.AddItem(Dcl::TMenuItemKind::Submenu)),
      AffinityItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      BeforeCopy_(Menu_.AddItem(Dcl::TMenuItemKind::Separator)),
      CopyItem_(Menu_.AddItem(Dcl::TMenuItemKind::Submenu)),
      CopyCurrentItem_(CopyItem_.AddItem(Dcl::TMenuItemKind::Command)),
      CopySelectedItem_(CopyItem_.AddItem(Dcl::TMenuItemKind::Command)),
      CopyAllItem_(CopyItem_.AddItem(Dcl::TMenuItemKind::Command)),
      CopySeparator_(CopyItem_.AddItem(Dcl::TMenuItemKind::Separator)),
      AfterCopy_(Menu_.AddItem(Dcl::TMenuItemKind::Separator)),
      WaitChainItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      DebugItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      UacVirtualizationItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      DumpItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      LiveDumpItem_(Menu_.AddItem(Dcl::TMenuItemKind::Submenu)),
      FileSeparator_(Menu_.AddItem(Dcl::TMenuItemKind::Separator)),
      OpenLocationItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SearchItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      PropertiesItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      GoToServicesItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command))
{
    SetRowImages(Icons_.FileImages());
    NumberFormat_.Grouping = GroupingOf(LocaleText(LOCALE_SGROUPING));
    NumberFormat_.lpDecimalSep = DecimalSeparator_.data();
    NumberFormat_.lpThousandSep = ThousandSeparator_.data();
    NumberFormat_.NegativeOrder = LocaleNumber(LOCALE_INEGNUMBER);

    EndTaskItem_.SetCaption(UiText(IDS_END_TASK));
    EndTaskItem_.GetOnClick().Bind<&TDetailsView::EndTaskClicked>(*this);
    EndTreeItem_.SetCaption(UiText(IDS_END_PROCESS_TREE_MENU));
    EndTreeItem_.GetOnClick().Bind<&TDetailsView::EndTreeClicked>(*this);
    EfficiencyModeItem_.SetCaption(UiText(IDS_EFFICIENCY_MODE_MENU));
    EfficiencyModeItem_.GetOnClick().Bind<&TDetailsView::EfficiencyModeClicked>(*this);
    PriorityItem_.SetCaption(UiText(IDS_SET_PRIORITY));
    for (std::size_t Index = 0; Index < PriorityOrder.size(); ++Index) {
        auto& Item = PriorityItem_.AddItem(Dcl::TMenuItemKind::Command);
        Item.SetCaption(PriorityCaptions[Index]);
        Item.SetGroupIndex(1);
        Item.GetOnClick().Bind<&TDetailsView::PriorityClicked>(*this);
        PriorityItems_[Index] = &Item;
    }
    AffinityItem_.SetCaption(UiText(IDS_SET_AFFINITY));
    AffinityItem_.GetOnClick().Bind<&TDetailsView::AffinityClicked>(*this);
    WaitChainItem_.SetCaption(UiText(IDS_ANALYZE_WAIT_CHAIN));
    WaitChainItem_.GetOnClick().Bind<&TDetailsView::WaitChainClicked>(*this);
    DebugItem_.SetCaption(UiText(IDS_DEBUG));
    DebugItem_.GetOnClick().Bind<&TDetailsView::DebugClicked>(*this);
    UacVirtualizationItem_.SetCaption(UiText(IDS_UAC_VIRTUALIZATION_MENU));
    UacVirtualizationItem_.GetOnClick().Bind<&TDetailsView::UacVirtualizationClicked>(*this);
    DumpItem_.SetCaption(UiText(IDS_CREATE_DUMP_FILE_DETAILS_MENU));
    DumpItem_.GetOnClick().Bind<&TDetailsView::DumpClicked>(*this);
    LiveDumpItem_.SetCaption(UiText(IDS_CREATE_LIVE_KERNEL_DUMP_FILE));
    auto& FullItem = LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Command);
    FullItem.SetCaption(UiText(IDS_FULL_LIVE_KERNEL_DUMP));
    FullItem.GetOnClick().Bind<&TDetailsView::FullLiveDumpClicked>(*this);
    auto& StacksItem = LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Command);
    StacksItem.SetCaption(UiText(IDS_KERNEL_STACKS_DUMP));
    StacksItem.GetOnClick().Bind<&TDetailsView::KernelStacksDumpClicked>(*this);
    LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Separator);
    auto& SettingsItem = LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Command);
    SettingsItem.SetCaption(UiText(IDS_CHANGE_MEMORY_DUMP_SETTINGS));
    SettingsItem.GetOnClick().Bind<&TDetailsView::LiveDumpSettingsClicked>(*this);
    OpenLocationItem_.SetCaption(UiText(IDS_OPEN_FILE_LOCATION));
    OpenLocationItem_.GetOnClick().Bind<&TDetailsView::OpenLocationClicked>(*this);
    SearchItem_.SetCaption(UiText(IDS_SEARCH_ONLINE_DETAILS_MENU));
    SearchItem_.GetOnClick().Bind<&TDetailsView::SearchClicked>(*this);
    PropertiesItem_.SetCaption(UiText(IDS_PROPERTIES_DETAILS_MENU));
    PropertiesItem_.GetOnClick().Bind<&TDetailsView::PropertiesClicked>(*this);
    GoToServicesItem_.SetCaption(UiText(IDS_GO_TO_SERVICE_S));
    GoToServicesItem_.GetOnClick().Bind<&TDetailsView::GoToServicesClicked>(*this);
    CopyItem_.SetCaption(UiText(IDS_COPY));
    CopyCurrentItem_.SetDefault(true);
    CopyCurrentItem_.GetOnClick().Bind<&TDetailsView::CopyCurrentClicked>(*this);
    CopySelectedItem_.SetCaption(UiText(IDS_COPY_SELECTED_ROWS));
    CopySelectedItem_.GetOnClick().Bind<&TDetailsView::CopySelectedClicked>(*this);
    CopyAllItem_.SetCaption(UiText(IDS_COPY_ALL_ROWS));
    CopyAllItem_.GetOnClick().Bind<&TDetailsView::CopyAllClicked>(*this);
    for (std::size_t Column = 0; Column < DetailsColumnCount; ++Column) {
        auto& Item = CopyItem_.AddItem(Dcl::TMenuItemKind::Command);
        Item.SetCaption(ColumnSpecs[Column].Caption);
        Item.GetOnClick().Bind<&TDetailsView::CopyColumnClicked>(*this);
        CopyColumnItems_[Column] = &Item;
    }
    Menu_.GetOnOpening().Bind<&TDetailsView::MenuOpening>(*this);
    Menu_.GetOnClose().Bind<&TDetailsView::MenuClosed>(*this);
    SetRowMenu(Menu_);
}

void TDetailsView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    if (CpuFractions_ != Settings_.ShowCpuFractions) {
        CpuFractions_ = Settings_.ShowCpuFractions;
        SetFitWidth(static_cast<std::uint32_t>(TDetailsColumn::Cpu), CpuFractions_ ? FractionalCpuFitWidth : CpuFitWidth);
    }
    const auto Keep = SelectionKeys();
    if (!MenuOpen_) MenuRows_ = {};
    Snapshot_ = Snapshot;
    Exited_.clear();
    if (Settings_.ShowExitedProcesses)
        for (const auto& Exit : Changes_.Exited()) Exited_.push_back(Exit.Process);
    Icons_.UpdateImageFiles(*Snapshot_, Exited_);
    RebuildRows(Keep);
}

void TDetailsView::RebuildRows(const TSelectionKeys& Keep)
{
    Rows_.clear();
    bool Styled = false;
    if (Snapshot_->IdleProcess && Matches(*Snapshot_->IdleProcess))
        Rows_.push_back({&*Snapshot_->IdleProcess, TRowAppearance::Normal});
    for (const auto& Process : *Snapshot_->Processes) {
        if (!Matches(Process)) continue;
        const bool New = Settings_.HighlightNewProcesses && Changes_.IsNew(Process.Key);
        Rows_.push_back({&Process, New ? TRowAppearance::New : TRowAppearance::Normal});
        Styled |= New;
    }
    for (const auto& Process : Exited_) {
        if (!Matches(*Process)) continue;
        Rows_.push_back({Process.get(), TRowAppearance::Exited});
        Styled = true;
    }
    SetRowStyling(Styled);
    RowsChanged(Keep);
}

void TDetailsView::SetSearch(const TSearchQuery& Query)
{
    if (Query == Search_) return;
    Search_ = Query;
    if (Snapshot_) RebuildRows(SelectionKeys());
}

bool TDetailsView::Matches(const TProcessRow& Process) const
{
    return Search_.MatchesProcess(Process) || Search_.MatchesText(Process.Text->Description);
}

bool TDetailsView::ColumnAvailable(std::uint32_t Column) const
{
    using enum TDetailsColumn;
    switch (static_cast<TDetailsColumn>(Column)) {
    case Npu:
    case NpuEngine:
    case DedicatedNpuMemory:
    case SharedNpuMemory: return NpuPresent(*Snapshot_);
    default: return true;
    }
}

bool TDetailsView::KeepsFollowedRowInPlace() const
{
    using enum TDetailsColumn;
    switch (static_cast<TDetailsColumn>(Layout().SortColumn)) {
    case Name:
    case ProcessId:
    case Description: return true;
    default: return false;
    }
}

void TDetailsView::Sort()
{
    const auto& Order = Layout();
    const auto Column = static_cast<TDetailsColumn>(Order.SortColumn);
    std::ranges::stable_sort(Rows_, [&](const TProcessRow* A, const TProcessRow* B) {
        auto Result = CompareColumn(Column, *A, *B, Settings_.ShowCpuFractions);
        if (Result == 0) Result = Compare(A->ProcessId, B->ProcessId);
        return Order.SortDescending ? Result > 0 : Result < 0;
    }, &TRow::Process);
}

void TDetailsView::StoreLayout()
{
    Settings_.Details = FromListLayout<TDetailsColumn>(Layout());
    Host_.DetailsColumnsChanged();
}

void TDetailsView::AppendNumber(std::wstring& Text, std::uint64_t Value) const
{
    AppendDigits(Text, std::to_wstring(Value));
}

// Show fractional CPU usage with two decimals, "< 0.01" below 0.006 percent, also for a process
// whose usage rounds to nothing while its threads ran cycles, and nothing for a process that did
// not run.
void TDetailsView::AppendCpuFraction(std::wstring& Text, const TProcessRow& Process) const
{
    const float Percent = std::min(100.0f, Process.Cpu * 100);
    if (Percent == 0 && Process.CyclePercent == 0) return;
    if (Percent < 0.006f) {
        std::format_to(std::back_inserter(Text), L"< 0{}01", DecimalSeparator_);
        return;
    }
    const auto Digits = std::format(L"{:.2f}", Percent);
    const auto Point = Digits.find(L'.');
    Text.append(Digits, 0, Point);
    Text += DecimalSeparator_;
    Text.append(Digits, Point + 1);
}

void TDetailsView::AppendDigits(std::wstring& Text, const std::wstring& Digits) const
{
    std::array<wchar_t, 48> Grouped{};
    const int Length = GetNumberFormatEx(LOCALE_NAME_USER_DEFAULT, 0, Digits.c_str(), &NumberFormat_, Grouped.data(),
                                         static_cast<int>(Grouped.size()));
    Text.append(Grouped.data(), static_cast<std::size_t>(std::max(0, Length - 1)));
}

std::wstring TDetailsView::NameHint(int Row) const
{
    const auto& Process = *RowAt(Row).Process;
    // The current service list may already refer to a different process with this PID.
    if (Process.Status == TProcessStatus::Exited) return ProcessHint(Process, {});
    return ProcessHint(Process, *Snapshot_->Services);
}

void TDetailsView::FormatCell(int Row, std::uint32_t Column, std::wstring& Text) const
{
    FormatProcessCell(*RowAt(Row).Process, Column, Text);
}

void TDetailsView::FormatProcessCell(const TProcessRow& Process, std::uint32_t Column, std::wstring& Text) const
{
    using enum TDetailsColumn;
    const auto Id = static_cast<TDetailsColumn>(Column);
    if ((!Process.UtilityAvailable && Id == CpuUtility) ||
        (!Process.AdapterAvailable && (Id == Gpu || Id == GpuEngine || Id == Npu || Id == NpuEngine)) ||
        (!Process.AdapterMemoryAvailable && (Id == DedicatedGpuMemory || Id == SharedGpuMemory ||
                                             Id == DedicatedNpuMemory || Id == SharedNpuMemory))) {
        Text.clear();
        return;
    }
    const auto Kilobytes = [&](std::uint64_t Bytes) {
        AppendNumber(Text, Bytes / 1024);
        Text += L" K";
    };
    // A dash indicates no handles or threads, as the System interrupts row has.
    const auto CountOrDash = [&](std::uint32_t Count) {
        if (Count == 0)
            Text = L"-";
        else
            AppendNumber(Text, Count);
    };
    switch (static_cast<TDetailsColumn>(Column)) {
    case Name: Text = Process.Text->ImageName; break;
    case PackageName: Text = PackageNameText(Process); break;
    case ProcessId:
        if (Process.ProcessId == SystemInterruptsId)
            Text = L"-";
        else
            std::format_to(std::back_inserter(Text), L"{}", Process.ProcessId);
        break;
    case Status: Text = StatusText(Process.Status); break;
    case UserName: Text = Process.Text->UserName; break;
    case SessionId: AppendNumber(Text, Process.SessionId); break;
    case JobObjectId:
        if (Process.JobObjectId != 0) std::format_to(std::back_inserter(Text), L"{}", Process.JobObjectId);
        break;
    case Cpu:
        if (Settings_.ShowCpuFractions)
            AppendCpuFraction(Text, Process);
        else
            AppendPercent(Text, Process.Cpu);
        break;
    case CpuUtility: AppendPercent(Text, Process.CpuUtility); break;
    case CpuTime: AppendElapsed(Text, Process.CpuSeconds); break;
    case Cycle: AppendDigits(Text, std::format(L"{:.0f}", Process.CyclePercent)); break;
    case WorkingSet: Kilobytes(Process.WorkingSet); break;
    case PeakWorkingSet: Kilobytes(Process.PeakWorkingSet); break;
    case WorkingSetDelta:
        AppendDigits(Text, std::to_wstring(Process.WorkingSetDeltaKilobytes));
        Text += L" K";
        break;
    case ActivePrivateWorkingSet:
    case PrivateWorkingSet: Kilobytes(Process.PrivateWorkingSet); break;
    case SharedWorkingSet: Kilobytes(Process.WorkingSet - std::min(Process.WorkingSet, Process.PrivateWorkingSet)); break;
    case CommitSize: Kilobytes(Process.PrivateBytes); break;
    case PagedPool: Kilobytes(Process.PagedPool); break;
    case NonPagedPool: Kilobytes(Process.NonPagedPool); break;
    case PageFaults: AppendNumber(Text, Process.PageFaults); break;
    case PageFaultDelta: AppendDigits(Text, std::to_wstring(Process.PageFaultDelta)); break;
    case BasePriority: Text = PriorityText(Process.Priority); break;
    case Handles: CountOrDash(Process.HandleCount); break;
    case Threads: CountOrDash(Process.ThreadCount); break;
    case UserObjects: AppendNumber(Text, Process.UserObjects); break;
    case GdiObjects: AppendNumber(Text, Process.GdiObjects); break;
    case IoReads: AppendNumber(Text, Process.IoReads); break;
    case IoWrites: AppendNumber(Text, Process.IoWrites); break;
    case IoOther: AppendNumber(Text, Process.IoOther); break;
    case IoReadBytes: AppendNumber(Text, Process.IoReadBytes); break;
    case IoWriteBytes: AppendNumber(Text, Process.IoWriteBytes); break;
    case IoOtherBytes: AppendNumber(Text, Process.IoOtherBytes); break;
    case ImagePath: Text = Process.Text->ImagePath; break;
    case CommandLine: Text = Process.Text->CommandLine; break;
    case OperatingSystemContext: Text = OperatingSystemContextText(Process.OperatingSystemContext); break;
    case Platform: Text = PlatformText(Process.Machine); break;
    case Architecture: Text = ArchitectureText(Process); break;
    case Elevated: Text = ElevatedText(Process.Elevated); break;
    case UacVirtualization: Text = UacVirtualizationText(Process.UacVirtualization); break;
    case Description: Text = Process.Text->Description; break;
    case DataExecutionPrevention: Text = DataExecutionPreventionText(Process.DataExecutionPrevention); break;
    case EnterpriseContext: Text = Process.EnterpriseContext; break;
    case DpiAwareness: Text = DpiAwarenessText(Process.DpiAwareness); break;
    case PowerThrottling: Text = PowerThrottlingText(Process.EfficiencyMode); break;
    case Gpu: AppendPercent(Text, DetailsGpu(Process)); break;
    case GpuEngine: Text = GpuEngineText(Process); break;
    case DedicatedGpuMemory: Kilobytes(Process.DedicatedGpuMemory); break;
    case SharedGpuMemory: Kilobytes(Process.SharedGpuMemory); break;
    case StackProtection: Text = StackProtectionText(Process.StackProtection); break;
    case ExtendedFlowGuard: Text = ExtendedFlowGuardText(Process.ExtendedFlowGuard); break;
    case Isolation: Text = IsolationText(Process.Isolation); break;
    case Npu: AppendPercent(Text, DetailsNpu(Process)); break;
    case NpuEngine: Text = NpuEngineText(Process); break;
    case DedicatedNpuMemory: Kilobytes(Process.DedicatedNpuMemory); break;
    case SharedNpuMemory: Kilobytes(Process.SharedNpuMemory); break;
    }
}

std::vector<TPageCommand> TDetailsView::Commands() const
{
    const auto Selected = Selection();
    const auto* Process = Selected.Single();
    const bool HasFile = Process && Process->ProcessId != 0 && Process->ProcessId != SystemInterruptsId;
    return {
        Process && Process->Explorer && Selected.CanActOnAll()
            ? TPageCommand{UiText(IDS_RESTART_TASK), UiText(IDS_HINT_RESTART_TASK), Glyphs::Restart, true}
            : TPageCommand{UiText(IDS_END_TASK), UiText(Selected.Multiple() ? IDS_HINT_END_PROCESSES : IDS_HINT_END_TASK),
                           Glyphs::EndProcess, Selected.CanEnd()},
        {UiText(IDS_PROPERTIES), UiText(IDS_HINT_PROCESS_PROPERTIES), Glyphs::Properties, HasFile,
         TCommandPlacement::Menu},
    };
}

// End task, or Restart task for Explorer alone, then Properties.
void TDetailsView::RunCommand(std::size_t Index)
{
    auto Selected = Selection();
    const auto* Process = Selected.Single();
    if (Index == 1) {
        if (Process) ShellCommands::ShowProperties(OwnerWindow(), Process->Text->ImagePath);
    } else if (Process && Process->Explorer && Selected.CanActOnAll()) {
        ReportFailure(GetHandle(), UiText(IDS_PROCESS_NOT_ENDED), Actions_.RestartExplorer(Process->Key));
        Host_.RefreshNow();
    } else {
        EndProcesses(std::move(Selected));
    }
}

void TDetailsView::SelectProcess(std::uint32_t ProcessId)
{
    std::vector<std::uint64_t> Keys;
    for (const auto& Row : Rows_)
        if (Row.Process->ProcessId == ProcessId && Row.Process->Status != TProcessStatus::Exited)
            Keys.push_back(Row.Process->Key);
    SelectKeys(Keys);
}

TDetailsView::TSelection TDetailsView::Selection() const
{
    TSelection Selected;
    const auto Rows = SelectedRows();
    Selected.Processes.reserve(Rows.size());
    for (const auto Row : Rows) Selected.Processes.push_back(RowAt(Row).Process);
    return Selected;
}

bool TDetailsView::TSelection::CanEnd() const
{
    bool HasLiveProcess = false;
    for (const auto* Process : Processes) {
        if (Process->Status == TProcessStatus::Exited) continue;
        // A critical process requires its own shutdown warning. Never include it in a batch.
        if (Process->ProcessId == 0 || Process->ProcessId == SystemInterruptsId ||
            Process->ProcessId == SystemProcessId || (Multiple() && Process->StopsSystem))
            return false;
        HasLiveProcess = true;
    }
    return HasLiveProcess;
}

bool TDetailsView::TSelection::CanActOnAll() const
{
    return CanEnd() && std::ranges::none_of(Processes, [](const TProcessRow* Process) {
        return Process->Status == TProcessStatus::Exited;
    });
}

bool TDetailsView::TSelection::CanSetPriority() const
{
    return CanActOnAll() && std::ranges::none_of(Processes, [](const TProcessRow* Process) {
        return Process->Status == TProcessStatus::Suspended;
    });
}

bool TDetailsView::TSelection::CanToggleEfficiency() const
{
    return CanActOnAll() && std::ranges::all_of(Processes, [this](const TProcessRow* Process) {
        return EfficiencyModeAvailable(*Process) && Process->EfficiencyMode == Processes.front()->EfficiencyMode;
    });
}

std::vector<std::uint64_t> TDetailsView::TSelection::Keys() const
{
    std::vector<std::uint64_t> Keys;
    Keys.reserve(Processes.size());
    for (const auto* Process : Processes) Keys.push_back(Process->Key);
    return Keys;
}

TDetailsView::TSelection TDetailsView::RemainingMenuSelection() const
{
    auto Selected = Selection();
    auto Original = MenuRows_.Selected.Keys();
    std::ranges::sort(Original);
    for (const auto* Process : Selected.Processes)
        if (!std::ranges::binary_search(Original, Process->Key)) return {};
    return Selected;
}

TDetailsView::TSelection TDetailsView::LiveMenuSelection() const
{
    auto Selected = RemainingMenuSelection();
    if (!Selected.CanActOnAll() || Selected.Processes.size() != MenuRows_.Selected.Processes.size()) return {};
    return Selected;
}

const TProcessRow* TDetailsView::LiveMenuProcess() const
{
    return LiveMenuSelection().Single();
}

void TDetailsView::EndProcesses(TSelection Selected)
{
    if (!Selected.CanEnd()) return;
    std::erase_if(Selected.Processes, [](const TProcessRow* Process) {
        return Process->Status == TProcessStatus::Exited;
    });
    const auto Keys = Selected.Keys();
    if (const auto* Process = Selected.Single()) {
        const bool Confirmed =
            Process->StopsSystem
                ? ConfirmEndingSystemProcess(GetHandle(), Process->Text->ImageName)
                : ConfirmCommand(GetHandle(), FormatUiText(IDS_CONFIRM_END_PROCESS, Process->Text->ImageName).c_str(),
                                 UiText(IDS_END_PROCESS_WARNING).data(),
                                 UiText(IDS_END_PROCESS).data());
        if (!Confirmed) return;
    } else if (!ConfirmCommand(GetHandle(), FormatUiText(IDS_END_PROCESS_COUNT, Keys.size()).c_str(),
                               UiText(IDS_END_SELECTED_PROCESSES_WARNING).data(),
                               UiText(IDS_END_PROCESSES).data())) {
        return;
    }
    ApplyToProcesses(GetHandle(), Keys, IDS_PROCESS_NOT_ENDED, [this](auto Key) {
        const auto Result = Actions_.EndProcess(Key);
        return Result == TActionResult::NotFound ? TActionResult::Completed : Result;
    }, IDS_PROCESS_END_FAILURES);
    Host_.RefreshNow();
}

void TDetailsView::EndProcessTree()
{
    const auto* Process = LiveMenuProcess();
    if (!Process) return;
    const auto Key = Process->Key;
    if (!ConfirmCommand(GetHandle(), FormatUiText(IDS_CONFIRM_END_PROCESS_TREE, Process->Text->ImageName).c_str(),
                        UiText(IDS_END_PROCESS_TREE_WARNING).data(),
                        UiText(IDS_END_PROCESS_TREE).data()))
        return;
    const auto Result = Actions_.EndProcessTree(Key);
    if (Result != TActionResult::NotFound) ReportFailure(GetHandle(), UiText(IDS_PROCESS_TREE_NOT_ENDED), Result);
    Host_.RefreshNow();
}

void TDetailsView::ChangePriority(TPriorityClass Priority)
{
    const auto Selected = LiveMenuSelection();
    if (!Selected.CanSetPriority()) return;
    const auto Keys = Selected.Keys();
    const auto Prompt = Selected.Multiple()
        ? FormatUiText(IDS_CHANGE_PRIORITY_COUNT, Keys.size(), PriorityText(Priority))
        : FormatUiText(IDS_CONFIRM_CHANGE_PRIORITY, Selected.Single()->Text->ImageName);
    if (!ConfirmCommand(GetHandle(), Prompt.c_str(),
                        UiText(IDS_CHANGE_PRIORITY_WARNING).data(),
                        UiText(IDS_CHANGE_PRIORITY).data()))
        return;
    ApplyToProcesses(GetHandle(), Keys, IDS_PRIORITY_NOT_CHANGED,
                     [&](auto Key) { return Actions_.SetPriority(Key, Priority); });
    Host_.RefreshNow();
}

// When the masks differ, let the user choose a new mask explicitly.
void TDetailsView::SetAffinity()
{
    const auto Selected = LiveMenuSelection();
    const auto Keys = Selected.Keys();
    if (Keys.empty()) return;
    std::uint64_t Mask = 0;
    bool Mixed = false;
    for (const auto Key : Keys) {
        std::uint64_t Current = 0;
        if (const auto Result = Actions_.GetAffinity(Key, Current); Result != TActionResult::Completed) {
            ReportFailure(GetHandle(), UiText(IDS_AFFINITY_NOT_CHANGED), Result);
            return;
        }
        if (Key == Keys.front()) Mask = Current;
        else if (Current != Mask) Mixed = true;
    }
    if (Mixed) Mask = 0;
    const auto Count = Snapshot_->System.ProcessorLoads.size();
    const auto All = Count >= 64 ? ~0ull : (1ull << Count) - 1;
    std::vector<TSelectableItem> Items{{std::wstring(UiText(IDS_ALL_PROCESSORS)), (Mask & All) == All}};
    for (std::size_t Processor = 0; Processor < Count; ++Processor)
        Items.push_back({FormatUiText(IDS_CPU_NUMBER, Processor), (Mask >> Processor & 1) != 0});
    const auto Prompt = Selected.Multiple()
        ? FormatUiText(Mixed ? IDS_AFFINITY_MIXED : IDS_AFFINITY_COUNT, Keys.size())
        : FormatUiText(IDS_CHOOSE_AFFINITY, Selected.Single()->Text->ImageName);
    const auto Checked = AskSelection(Host_.Form(), UiText(IDS_PROCESSOR_AFFINITY), Prompt, Items,
                                      TSelectionRule::FirstSelectsAll);
    if (!Checked) return;
    std::uint64_t NewMask = 0;
    for (std::size_t Processor = 0; Processor < Count; ++Processor)
        if ((*Checked)[Processor + 1]) NewMask |= 1ull << Processor;
    ApplyToProcesses(GetHandle(), Keys, IDS_AFFINITY_NOT_CHANGED,
                     [&](auto Key) { return Actions_.SetAffinity(Key, NewMask); });
}

// The menu rules.
void TDetailsView::MenuOpening(Dcl::TComponent&)
{
    MenuOpen_ = true;
    MenuRows_ = {Snapshot_, Exited_, Rows_, Selection(), CurrentColumn()};
    const auto& Selected = MenuRows_.Selected;
    const auto* Process = Selected.Single();
    const bool Multiple = Selected.Multiple();
    const bool Actionable = Selected.CanActOnAll();
    const bool CanToggle = Selected.CanToggleEfficiency();
    const bool CanPrioritize = Selected.CanSetPriority();
    const bool CanEnd = Selected.CanEnd();

    EndTaskItem_.SetVisible(!Multiple || CanEnd);
    EndTaskItem_.SetEnabled(CanEnd);
    EndTreeItem_.SetVisible(!Multiple);
    EndTreeItem_.SetEnabled(Actionable);
    EfficiencyModeItem_.SetVisible(!Multiple || CanToggle);
    EfficiencyModeItem_.SetEnabled(CanToggle);
    EfficiencyModeItem_.SetChecked(!Selected.Processes.empty() && Selected.Processes.front()->EfficiencyMode);
    PrioritySeparator_.SetVisible(!Multiple || Actionable);
    PriorityItem_.SetVisible(!Multiple || CanPrioritize);
    PriorityItem_.SetEnabled(Actionable);
    for (std::size_t Index = 0; Index < PriorityOrder.size(); ++Index) {
        auto& Item = *PriorityItems_[Index];
        Item.SetEnabled(CanPrioritize);
        Item.SetChecked(!Selected.Processes.empty() && std::ranges::all_of(Selected.Processes,
            [Index](const TProcessRow* Row) { return Row->Priority == PriorityOrder[Index]; }));
    }
    AffinityItem_.SetVisible(!Multiple || Actionable);
    AffinityItem_.SetEnabled(Actionable);
    BeforeCopy_.SetVisible(!Multiple || CanEnd);
    UpdateCopyMenu();

    for (auto* Item : {&AfterCopy_, &WaitChainItem_, &UacVirtualizationItem_, &FileSeparator_, &OpenLocationItem_,
                       &SearchItem_, &PropertiesItem_, &GoToServicesItem_})
        Item->SetVisible(!Multiple);
    DebugItem_.SetVisible(!Multiple && Actions_.DebuggerInstalled());
    const bool SystemProcess = Process && OffersLiveKernelDump(*Process);
    DumpItem_.SetVisible(!Multiple && !SystemProcess);
    LiveDumpItem_.SetVisible(SystemProcess);
    if (Multiple) return;

    WaitChainItem_.SetEnabled(Actionable && !(Process->Status == TProcessStatus::Suspended && Process->Immersive));
    DebugItem_.SetEnabled(Actionable);
    const auto Virtualization =
        Actionable ? Actions_.GetUacVirtualization(Process->Key) : TUacVirtualization::Unknown;
    UacVirtualizationItem_.SetEnabled(Virtualization == TUacVirtualization::Enabled ||
                                      Virtualization == TUacVirtualization::Disabled);
    UacVirtualizationItem_.SetChecked(Virtualization == TUacVirtualization::Enabled);
    DumpItem_.SetEnabled(Actionable);
    LiveDumpItem_.SetEnabled(SystemProcess && !Actions_.LiveKernelDumpsDisabled());
    const bool HasFile = Process && Process->ProcessId != 0 && Process->ProcessId != SystemInterruptsId;
    OpenLocationItem_.SetEnabled(HasFile);
    SearchItem_.SetEnabled(Process != nullptr);
    PropertiesItem_.SetEnabled(HasFile);
    GoToServicesItem_.SetEnabled(Actionable);
}

void TDetailsView::UpdateCopyMenu()
{
    // The shown columns in display order, with the file path right below Name whether its
    // column shows or not.
    constexpr auto NameId = static_cast<std::uint32_t>(TDetailsColumn::Name);
    constexpr auto Path = static_cast<std::uint32_t>(TDetailsColumn::ImagePath);
    std::vector<std::uint32_t> Listed;
    for (const auto Column : ShownColumns()) {
        if (Column == Path) continue;
        Listed.push_back(Column);
        if (Column == NameId) Listed.push_back(Path);
    }
    CopySelectedItem_.SetVisible(MenuRows_.Selected.Multiple());
    // The hidden Selected rows item still occupies a position in the menu model.
    std::size_t Position = 4;
    for (const auto Column : Listed)
        CopyItem_.MoveItem(*CopyColumnItems_[Column], Position++);
    CopyAllItem_.SetEnabled(!Rows_.empty());
    std::wstring Text;
    for (std::uint32_t Column = 0; Column < DetailsColumnCount; ++Column) {
        auto& Item = *CopyColumnItems_[Column];
        const bool ColumnListed = std::ranges::find(Listed, Column) != Listed.end();
        Item.SetVisible(ColumnListed);
        if (!ColumnListed) continue;
        Item.SetEnabled(std::ranges::any_of(MenuRows_.Selected.Processes, [&](const TProcessRow* Process) {
            Text.clear();
            FormatProcessCell(*Process, Column, Text);
            return !Text.empty();
        }));
    }
    const auto& Current = *CopyColumnItems_[MenuRows_.Column];
    CopyCurrentItem_.SetCaption(Current.GetCaption());
    CopyCurrentItem_.SetEnabled(Current.GetEnabled());
}

// A command chosen from the menu runs after it closed, before the next refresh.
void TDetailsView::MenuClosed(Dcl::TComponent&, Dcl::TPopupCloseReason)
{
    MenuOpen_ = false;
}

void TDetailsView::EndTaskClicked(Dcl::TComponent&)
{
    EndProcesses(RemainingMenuSelection());
}

void TDetailsView::EndTreeClicked(Dcl::TComponent&)
{
    EndProcessTree();
}

void TDetailsView::EfficiencyModeClicked(Dcl::TComponent&)
{
    const auto Selected = LiveMenuSelection();
    if (!Selected.CanToggleEfficiency()) return;
    if (const auto* Process = Selected.Single()) {
        if (ToggleEfficiencyMode(GetHandle(), Actions_, *Process, Settings_.ConfirmEfficiencyMode)) Host_.RefreshNow();
        return;
    }
    const auto Keys = Selected.Keys();
    const bool Enable = !EfficiencyModeItem_.GetChecked();
    if (Enable && Settings_.ConfirmEfficiencyMode &&
        !ConfirmCommand(GetHandle(), FormatUiText(IDS_EFFICIENCY_COUNT, Keys.size()).c_str(),
                        UiText(IDS_EFFICIENCY_MODE_WARNING).data(), UiText(IDS_TURN_ON_EFFICIENCY_MODE).data()))
        return;
    const auto Error = Enable ? IDS_EFFICIENCY_MODE_NOT_TURNED_ON : IDS_EFFICIENCY_MODE_NOT_TURNED_OFF;
    ApplyToProcesses(GetHandle(), Keys, Error, [&](auto Key) { return Actions_.SetEfficiencyMode(Key, Enable); });
    Host_.RefreshNow();
}

void TDetailsView::PriorityClicked(Dcl::TComponent& Sender)
{
    const auto Index = static_cast<std::size_t>(std::ranges::find(PriorityItems_, &Sender) - PriorityItems_.begin());
    ChangePriority(PriorityOrder[Index]);
}

void TDetailsView::AffinityClicked(Dcl::TComponent&)
{
    SetAffinity();
}

void TDetailsView::WaitChainClicked(Dcl::TComponent&)
{
    const auto* Process = LiveMenuProcess();
    if (Process && AnalyzeWaitChain(Host_.Form(), Actions_, Snapshot_, *Process)) Host_.RefreshNow();
}

void TDetailsView::DebugClicked(Dcl::TComponent&)
{
    if (const auto* Process = LiveMenuProcess())
        ReportFailure(GetHandle(), UiText(IDS_DEBUGGER_NOT_ATTACHED), Actions_.AttachDebugger(Process->Key));
}

// After confirmation, toggle the state that the menu showed.
void TDetailsView::UacVirtualizationClicked(Dcl::TComponent&)
{
    const auto* Process = LiveMenuProcess();
    if (!Process) return;
    const auto Key = Process->Key;
    const bool Enable = !UacVirtualizationItem_.GetChecked();
    if (!ConfirmCommand(GetHandle(),
                        FormatUiText(IDS_CONFIRM_CHANGE_VIRTUALIZATION, Process->Text->ImageName).c_str(),
                        UiText(IDS_CHANGE_VIRTUALIZATION_WARNING).data(),
                        UiText(IDS_CHANGE_VIRTUALIZATION).data()))
        return;
    ReportFailure(GetHandle(), UiText(IDS_VIRTUALIZATION_NOT_CHANGED).data(), Actions_.SetUacVirtualization(Key, Enable));
    Host_.RefreshNow();
}

void TDetailsView::DumpClicked(Dcl::TComponent&)
{
    if (const auto* Process = LiveMenuProcess()) CreateDumpFile(Host_.Form(), Actions_, *Process);
}

void TDetailsView::FullLiveDumpClicked(Dcl::TComponent&)
{
    CreateLiveKernelDump(Host_.Form(), Actions_, TLiveDumpKind::Full, Settings_.LiveDump);
}

void TDetailsView::KernelStacksDumpClicked(Dcl::TComponent&)
{
    CreateLiveKernelDump(Host_.Form(), Actions_, TLiveDumpKind::KernelStacks, Settings_.LiveDump);
}

void TDetailsView::LiveDumpSettingsClicked(Dcl::TComponent&)
{
    Host_.ShowOptions();
}

void TDetailsView::OpenLocationClicked(Dcl::TComponent&)
{
    ShellCommands::OpenFileLocation(MenuRows_.Selected.Single()->Text->ImagePath);
}

void TDetailsView::SearchClicked(Dcl::TComponent&)
{
    ShellCommands::SearchOnline(SearchWords(*MenuRows_.Selected.Single()));
}

void TDetailsView::PropertiesClicked(Dcl::TComponent&)
{
    ShellCommands::ShowProperties(GetAncestor(GetHandle(), GA_ROOT), MenuRows_.Selected.Single()->Text->ImagePath);
}

void TDetailsView::GoToServicesClicked(Dcl::TComponent&)
{
    if (const auto* Process = LiveMenuProcess()) Host_.GoToProcess(TPageId::Services, Process->ProcessId);
}

void TDetailsView::CopyCurrentClicked(Dcl::TComponent&)
{
    CopyColumn(MenuRows_.Column);
}

void TDetailsView::CopyColumnClicked(Dcl::TComponent& Sender)
{
    CopyColumn(static_cast<std::uint32_t>(std::ranges::find(CopyColumnItems_, &Sender) - CopyColumnItems_.begin()));
}

void TDetailsView::CopyColumn(std::uint32_t Column) const
{
    std::wstring Text, Cell;
    const auto& Selected = MenuRows_.Selected.Processes;
    for (std::size_t Index = 0; Index < Selected.size(); ++Index) {
        if (Index) Text += L"\r\n";
        Cell.clear();
        FormatProcessCell(*Selected[Index], Column, Cell);
        Text += Cell;
    }
    CopyToClipboard(OwnerWindow(), Text);
}

void TDetailsView::CopySelectedClicked(Dcl::TComponent&)
{
    CopyToClipboard(OwnerWindow(),
                    TableText(MenuRows_.Selected.Processes,
                              [this](const TProcessRow* Process, std::uint32_t Column, std::wstring& Text) {
                                  FormatProcessCell(*Process, Column, Text);
                              }));
}

void TDetailsView::CopyAllClicked(Dcl::TComponent&)
{
    CopyToClipboard(OwnerWindow(),
                    TableText(MenuRows_.Rows, [this](const TRow& Row, std::uint32_t Column, std::wstring& Text) {
                        FormatProcessCell(*Row.Process, Column, Text);
                    }));
}

} // namespace TaskMambler
