#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace TaskMambler {

// Page order matches the tab order of the main form.
enum class TPageId { Processes, Performance, AppHistory, Startup, Users, Details, Services };
inline constexpr std::size_t PageCount = 7;

enum class TUpdateSpeed { High, Normal, Low, Paused };

// The App theme: the Windows app color setting, or light or dark.
enum class TAppTheme { System, Light, Dark };

enum class TCpuGraphMode { Overall, LogicalProcessors };
// The GPU detail view shows four engines by default or one engine.
enum class TGpuGraphMode { MultipleEngines, SingleEngine };

struct TPerformanceSettings {
    TCpuGraphMode CpuGraph = TCpuGraphMode::Overall;
    bool ShowKernelTimes = false;
    TGpuGraphMode GpuGraph = TGpuGraphMode::MultipleEngines;
    // The resource list shows colored dots instead of mini graphs (Hide graphs). The application
    // also hides the graphs when it starts with more than 12 entries, until the user chooses Show
    // graphs once, which AutoHideOverridden records.
    bool HideGraphs = false;
    bool AutoHideOverridden = false;
    // The width of the resource list with its splitter in logical pixels, which the user changes
    // by dragging the splitter. The application starts with 218.
    int SidebarWidth = 218;
    bool operator==(const TPerformanceSettings&) const = default;
};

// The columns of the Processes page, in their default order.
enum class TProcessColumn {
    Name, Type, Status, Publisher, ProcessId, ProcessName, CommandLine,
    Cpu, Memory, Disk, Network, Gpu, GpuEngine, Npu, NpuEngine, PowerUsage, PowerUsageTrend, Isolation,
};
inline constexpr std::size_t ProcessColumnCount = 18;

// The columns of the App history, Startup and Users pages, in their default order.
enum class TAppHistoryColumn {
    Name, CpuTime, Network, MeteredNetwork, TileUpdates, NonMeteredNetwork, Downloads, Uploads,
};
inline constexpr std::size_t AppHistoryColumnCount = 8;
enum class TStartupColumn {
    Name, Publisher, Status, Impact, Type, DiskAtStartup, CpuAtStartup, RunningNow, DisabledTime, CommandLine,
};
inline constexpr std::size_t StartupColumnCount = 10;
enum class TUserColumn { User, Id, Session, ClientName, Status, Cpu, Memory, Disk, Network, Gpu, GpuEngine, Npu, NpuEngine };
inline constexpr std::size_t UserColumnCount = 13;
// The columns of the Details page in the order of the column catalogue, and those of the Services
// page.
enum class TDetailsColumn {
    Name, PackageName, ProcessId, Status, UserName, SessionId, JobObjectId, Cpu, CpuUtility, CpuTime, Cycle, WorkingSet,
    PeakWorkingSet, WorkingSetDelta, ActivePrivateWorkingSet, PrivateWorkingSet, SharedWorkingSet, CommitSize,
    PagedPool, NonPagedPool, PageFaults, PageFaultDelta, BasePriority, Handles, Threads, UserObjects, GdiObjects,
    IoReads, IoWrites, IoOther, IoReadBytes, IoWriteBytes, IoOtherBytes, ImagePath, CommandLine,
    OperatingSystemContext, Platform, Architecture, Elevated, UacVirtualization, Description,
    DataExecutionPrevention, EnterpriseContext, DpiAwareness, PowerThrottling, Gpu, GpuEngine, DedicatedGpuMemory,
    SharedGpuMemory, StackProtection, ExtendedFlowGuard, Isolation, Npu, NpuEngine, DedicatedNpuMemory, SharedNpuMemory,
};
inline constexpr std::size_t DetailsColumnCount = 56;
enum class TServiceColumn { Name, ProcessId, Description, Status, Group };
inline constexpr std::size_t ServiceColumnCount = 5;

template <class TColumn>
struct TColumnLayout {
    TColumn Column;
    int Width;
    bool Visible;
    bool operator==(const TColumnLayout&) const = default;
};

// The column layout and sort order of a table page. The first column of the enumeration
// holds the names and is always visible.
template <class TColumn>
struct TTableSettings {
    // Every column exactly once, in display order.
    std::vector<TColumnLayout<TColumn>> Columns;
    TColumn SortColumn{};
    bool SortDescending = false;
    bool operator==(const TTableSettings&) const = default;
};

// Every column of a page with the default width and visibility, in display order, sorted by name
// in ascending order.
TTableSettings<TProcessColumn> DefaultProcessesSettings();
TTableSettings<TAppHistoryColumn> DefaultAppHistorySettings();
TTableSettings<TStartupColumn> DefaultStartupSettings();
TTableSettings<TUserColumn> DefaultUsersSettings();
TTableSettings<TDetailsColumn> DefaultDetailsSettings();
TTableSettings<TServiceColumn> DefaultServicesSettings();

// The normal (restored) bounds of a window. Position is in desktop pixels and the
// client size in logical units, as DCL describes form geometry.
struct TWindowPlacement {
    int X = 0, Y = 0;
    int ClientWidth = 0, ClientHeight = 0;
    bool Maximized = false;
    bool operator==(const TWindowPlacement&) const = default;
};

// Whether the Memory, Disk and Network columns of the Processes and Users pages show
// percentages instead of values, as the Resource values menu of their processes chooses.
struct TResourceValues {
    bool MemoryPercents = false, DiskPercents = false, NetworkPercents = false;
    bool operator==(const TResourceValues&) const = default;
};

// The advanced live kernel dump options, which shape a full live kernel dump.
struct TLiveDumpSettings {
    // Cancels the dump when the system runs short of memory.
    bool AbortOnMemoryPressure = true;
    // Adds the Hyper-V pages that are likely useful for debugging (requires Hyper-V).
    bool HypervisorPages = false;
    // Adds the other Hyper-V pages too. Takes effect only with HypervisorPages.
    bool NonEssentialHypervisorPages = false;
    // Adds the user-mode pages.
    bool UserPages = false;
    bool operator==(const TLiveDumpSettings&) const = default;
};

struct TSettings {
    // The application opens in the compact view until the user asks for more details.
    bool CompactView = true;
    // Each layout keeps its own placement. The toggle keeps the window's top-left corner.
    std::optional<TWindowPlacement> CompactWindow;
    std::optional<TWindowPlacement> FullWindow;
    std::optional<TPageId> DefaultPage;
    TPageId LastPage = TPageId::Processes;
    TUpdateSpeed UpdateSpeed = TUpdateSpeed::Normal;
    TAppTheme AppTheme = TAppTheme::System;
    bool AlwaysOnTop = false;
    bool MinimizeOnUse = true;
    bool HideWhenMinimized = false;
    bool GroupByType = true;
    // Users page: the account name with its domain, as Show full account name in the Preferences dialog.
    bool ShowFullAccountName = false;
    // App history page: desktop processes too, as Options > Show history for all processes.
    bool ShowAllProcessHistory = false;
    // Details page: show CPU percentages with two decimals. On unless the user turns it off.
    bool ShowCpuFractions = true;
    bool HighlightNewProcesses = true;
    bool ShowExitedProcesses = true;
    // Asks before turning Efficiency mode on.
    bool ConfirmEfficiencyMode = true;
    TLiveDumpSettings LiveDump;
    // App history page: the UTC FILETIME of the last Delete usage history, which the history
    // begins at. Without it the history begins.
    std::optional<std::uint64_t> AppHistoryBegin;
    // Draws trend graphs antialiased. Off draws them aliased.
    bool SmoothGraphs = true;
    // The status bar at the bottom of the full view, with the process count, the CPU usage and
    // the physical memory use (View > Status bar).
    bool StatusBar = true;
    // Details and Services fit their columns to the list's width, until the user drags a column
    // divider.
    bool FitListColumns = true;
    TResourceValues ResourceValues;
    TPerformanceSettings Performance;
    TTableSettings<TProcessColumn> Processes = DefaultProcessesSettings();
    TTableSettings<TAppHistoryColumn> AppHistory = DefaultAppHistorySettings();
    TTableSettings<TStartupColumn> Startup = DefaultStartupSettings();
    TTableSettings<TUserColumn> Users = DefaultUsersSettings();
    TTableSettings<TDetailsColumn> Details = DefaultDetailsSettings();
    TTableSettings<TServiceColumn> Services = DefaultServicesSettings();
    bool operator==(const TSettings&) const = default;
};

struct TSettingsLoad {
    TSettings Settings;
    // Set when the file exists but cannot be used. The settings are then the defaults.
    std::optional<std::wstring> Problem;
};

// %LOCALAPPDATA%\TaskMambler\settings.json
std::filesystem::path DefaultSettingsPath();
TSettingsLoad LoadSettings(const std::filesystem::path& Path);
void SaveSettings(const std::filesystem::path& Path, const TSettings& Settings);

// Refresh interval in milliseconds. Paused has no interval.
std::optional<std::uint32_t> RefreshInterval(TUpdateSpeed Speed);

// Whether the Processes page shows its groups. Group by type takes effect only while the page is
// sorted by Name.
inline bool GroupingShown(const TSettings& Settings)
{
    return Settings.GroupByType && Settings.Processes.SortColumn == TProcessColumn::Name;
}

// View > Group by type. While sorting by another column hides the groups, the command shows them
// again by sorting by Name.
inline void ToggleGroupByType(TSettings& Settings)
{
    if (GroupingShown(Settings)) {
        Settings.GroupByType = false;
        return;
    }
    Settings.GroupByType = true;
    Settings.Processes.SortColumn = TProcessColumn::Name;
    Settings.Processes.SortDescending = false;
}

} // namespace TaskMambler
