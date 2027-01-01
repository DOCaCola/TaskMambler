#include "model/settings.hpp"
#include "model/text.hpp"
#include <nlohmann_json/json.hpp>
#include <ShlObj.h>
#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace TaskMambler {
namespace {

constexpr std::string_view SettingsFormat = "TaskMambler.Settings";
// Version 3 added the column layouts of the App history, Startup and Users pages, version 4
// the begin of the usage history, version 5 the layouts of the Details and Services pages
// and version 6 the resource values, version 8 the resource list width and version 9 the GPU
// graph mode, version 10 the resource list's graph choice, version 11 the GPU engine
// columns of the Processes and Users pages and version 12 the rest of the Details page's
// column catalogue. Version 13 dropped the "96" suffix from the keys of logical widths and
// sizes. Version 14 added the Efficiency mode confirmation and the live kernel dump
// options, version 15 the NPU and isolation columns of Processes, Users and Details and
// the Details page's CPU utility, version 16 the status bar, version 17 the app theme and
// version 18 the fractional CPU option and version 19 the Details process change options.
// Older files are read with the defaults of what they lack.
constexpr int SettingsFormatVersion = 19;

// The keys of the values in logical units, which carried a "96" suffix before version 13.
struct TLogicalKeys {
    const char* Width;
    const char* ClientWidth;
    const char* ClientHeight;
};
constexpr TLogicalKeys LogicalKeys{"width", "clientWidth", "clientHeight"};
constexpr TLogicalKeys SuffixedLogicalKeys{"width96", "clientWidth96", "clientHeight96"};

constexpr std::array<std::string_view, PageCount> PageNames{
    "processes", "performance", "appHistory", "startup", "users", "details", "services"};
constexpr std::array<std::string_view, 4> SpeedNames{"high", "normal", "low", "paused"};
constexpr std::array<std::string_view, 3> ThemeNames{"system", "light", "dark"};
constexpr std::array<std::string_view, 2> CpuGraphNames{"overall", "logicalProcessors"};
constexpr std::array<std::string_view, 2> GpuGraphNames{"multipleEngines", "singleEngine"};
constexpr std::array<std::string_view, ProcessColumnCount> ProcessColumnNames{
    "name",   "type",      "status",     "publisher", "processId",       "processName",
    "commandLine", "cpu",  "memory",     "disk",      "network",         "gpu",
    "gpuEngine", "npu",    "npuEngine",  "powerUsage", "powerUsageTrend", "isolation"};
constexpr std::array<std::string_view, AppHistoryColumnCount> AppHistoryColumnNames{
    "name", "cpuTime", "network", "meteredNetwork", "tileUpdates", "nonMeteredNetwork", "downloads", "uploads"};
constexpr std::array<std::string_view, StartupColumnCount> StartupColumnNames{
    "name",         "publisher",    "status",     "impact",       "type",
    "diskAtStartup", "cpuAtStartup", "runningNow", "disabledTime", "commandLine"};
constexpr std::array<std::string_view, UserColumnCount> UserColumnNames{
    "user", "id", "session", "clientName", "status", "cpu", "memory", "disk", "network", "gpu", "gpuEngine",
    "npu",  "npuEngine"};
constexpr std::array<std::string_view, DetailsColumnCount> DetailsColumnNames{
    "name",           "packageName",       "processId",        "status",
    "userName",       "sessionId",         "jobObjectId",      "cpu",              "cpuUtility",
    "cpuTime",        "cycle",             "workingSet",       "peakWorkingSet",
    "workingSetDelta", "activePrivateWorkingSet", "privateWorkingSet", "sharedWorkingSet",
    "commitSize",     "pagedPool",         "nonPagedPool",     "pageFaults",
    "pageFaultDelta", "basePriority",      "handles",          "threads",
    "userObjects",    "gdiObjects",        "ioReads",          "ioWrites",
    "ioOther",        "ioReadBytes",       "ioWriteBytes",     "ioOtherBytes",
    "imagePath",      "commandLine",       "operatingSystemContext", "platform",
    "architecture",   "elevated",          "uacVirtualization", "description",
    "dataExecutionPrevention", "enterpriseContext", "dpiAwareness", "powerThrottling",
    "gpu",            "gpuEngine",         "dedicatedGpuMemory", "sharedGpuMemory",
    "stackProtection", "extendedFlowGuard", "isolation",       "npu",
    "npuEngine",      "dedicatedNpuMemory", "sharedNpuMemory"};
constexpr std::array<std::string_view, ServiceColumnCount> ServiceColumnNames{"name", "processId", "description",
                                                                             "status", "group"};

template <class TEnum, std::size_t Count>
TEnum ParseName(const nlohmann::json& Value, const std::array<std::string_view, Count>& Names)
{
    const auto Text = Value.get<std::string>();
    for (std::size_t Index = 0; Index < Count; ++Index)
        if (Names[Index] == Text) return static_cast<TEnum>(Index);
    throw std::invalid_argument(std::format("Unknown value \"{}\".", Text));
}

template <class TEnum, std::size_t Count>
std::string_view NameOf(TEnum Value, const std::array<std::string_view, Count>& Names)
{
    return Names.at(static_cast<std::size_t>(Value));
}

// A file of an older version may lack the columns added since. These join with their default
// layout after the column that precedes them by default. Every table keeps its name column
// first. Without NameFirst the file may have it elsewhere, as Details and Services allowed
// before version 18, and it moves to the front.
template <class TColumn, std::size_t Count>
TTableSettings<TColumn> ParseTable(const nlohmann::json& Value, const std::array<std::string_view, Count>& Names,
                                   const TTableSettings<TColumn>& Defaults, bool MayLackColumns, bool NameFirst,
                                   const TLogicalKeys& Keys)
{
    TTableSettings<TColumn> Table;
    std::array<bool, Count> Listed{};
    for (const auto& Entry : Value.at("columns")) {
        const auto Column = ParseName<TColumn>(Entry.at("id"), Names);
        auto& Seen = Listed[static_cast<std::size_t>(Column)];
        if (Seen) throw std::invalid_argument(std::format("The column \"{}\" is listed twice.", NameOf(Column, Names)));
        Seen = true;
        const auto Width = Entry.at(Keys.Width).get<int>();
        if (Width <= 0) throw std::invalid_argument("A column width must be positive.");
        const auto Visible = Entry.at("visible").get<bool>();
        if (Column == TColumn{} && !Visible) throw std::invalid_argument("The name column must be visible.");
        Table.Columns.push_back({Column, Width, Visible});
    }
    if (Table.Columns.size() != Count && !MayLackColumns)
        throw std::invalid_argument("A column list must name every column.");
    if (NameFirst && (Table.Columns.empty() || Table.Columns.front().Column != TColumn{}))
        throw std::invalid_argument("The name column must come first.");
    for (auto Layout = Defaults.Columns.begin(); Layout != Defaults.Columns.end(); ++Layout) {
        if (Listed[static_cast<std::size_t>(Layout->Column)]) continue;
        auto Position = Table.Columns.begin();
        if (Layout != Defaults.Columns.begin())
            Position = std::next(std::ranges::find(Table.Columns, std::prev(Layout)->Column, &TColumnLayout<TColumn>::Column));
        Table.Columns.insert(Position, *Layout);
    }
    if (!NameFirst) {
        const auto Name = std::ranges::find(Table.Columns, TColumn{}, &TColumnLayout<TColumn>::Column);
        std::rotate(Table.Columns.begin(), Name, std::next(Name));
    }
    Table.SortColumn = ParseName<TColumn>(Value.at("sortColumn"), Names);
    Table.SortDescending = Value.at("sortDescending").get<bool>();
    return Table;
}

template <class TColumn, std::size_t Count>
nlohmann::json WriteTable(const TTableSettings<TColumn>& Table, const std::array<std::string_view, Count>& Names)
{
    auto Columns = nlohmann::json::array();
    for (const auto& Layout : Table.Columns)
        Columns.push_back(
            {{"id", NameOf(Layout.Column, Names)}, {LogicalKeys.Width, Layout.Width}, {"visible", Layout.Visible}});
    return {{"columns", std::move(Columns)},
            {"sortColumn", NameOf(Table.SortColumn, Names)},
            {"sortDescending", Table.SortDescending}};
}

std::optional<TWindowPlacement> ParsePlacement(const nlohmann::json& Window, const TLogicalKeys& Keys)
{
    if (Window.is_null()) return std::nullopt;
    return TWindowPlacement{Window.at("x").get<int>(), Window.at("y").get<int>(), Window.at(Keys.ClientWidth).get<int>(),
                            Window.at(Keys.ClientHeight).get<int>(), Window.at("maximized").get<bool>()};
}

nlohmann::json WritePlacement(const std::optional<TWindowPlacement>& Window)
{
    if (!Window) return nullptr;
    return {{"x", Window->X},
            {"y", Window->Y},
            {LogicalKeys.ClientWidth, Window->ClientWidth},
            {LogicalKeys.ClientHeight, Window->ClientHeight},
            {"maximized", Window->Maximized}};
}

TSettings ParseSettings(const nlohmann::json& Document)
{
    const auto Version = Document.at("formatVersion").get<int>();
    if (Document.at("format").get<std::string>() != SettingsFormat || Version < 2 || Version > SettingsFormatVersion)
        throw std::invalid_argument("The file has a different format or version.");
    const auto& Keys = Version < 13 ? SuffixedLogicalKeys : LogicalKeys;
    TSettings Settings;
    Settings.CompactView = Document.at("compactView").get<bool>();
    Settings.CompactWindow = ParsePlacement(Document.at("compactWindow"), Keys);
    Settings.FullWindow = ParsePlacement(Document.at("fullWindow"), Keys);
    if (const auto& Page = Document.at("defaultPage"); !Page.is_null())
        Settings.DefaultPage = ParseName<TPageId>(Page, PageNames);
    Settings.LastPage = ParseName<TPageId>(Document.at("lastPage"), PageNames);
    Settings.UpdateSpeed = ParseName<TUpdateSpeed>(Document.at("updateSpeed"), SpeedNames);
    Settings.AlwaysOnTop = Document.at("alwaysOnTop").get<bool>();
    Settings.MinimizeOnUse = Document.at("minimizeOnUse").get<bool>();
    Settings.HideWhenMinimized = Document.at("hideWhenMinimized").get<bool>();
    Settings.GroupByType = Document.at("groupByType").get<bool>();
    Settings.ShowFullAccountName = Document.at("showFullAccountName").get<bool>();
    Settings.ShowAllProcessHistory = Document.at("showAllProcessHistory").get<bool>();
    Settings.SmoothGraphs = Document.at("smoothGraphs").get<bool>();
    const auto& Performance = Document.at("performance");
    Settings.Performance.CpuGraph = ParseName<TCpuGraphMode>(Performance.at("cpuGraph"), CpuGraphNames);
    Settings.Performance.ShowKernelTimes = Performance.at("showKernelTimes").get<bool>();
    if (Version >= 8) Settings.Performance.SidebarWidth = Performance.at("sidebarWidth").get<int>();
    if (Version >= 9) Settings.Performance.GpuGraph = ParseName<TGpuGraphMode>(Performance.at("gpuGraph"), GpuGraphNames);
    if (Version >= 10) {
        Settings.Performance.HideGraphs = Performance.at("hideGraphs").get<bool>();
        Settings.Performance.AutoHideOverridden = Performance.at("autoHideOverridden").get<bool>();
    }
    // Version 11 added the GPU engine columns of Processes and Users, version 12 Details
    // columns and version 15 the NPU, isolation and CPU utility columns.
    const bool LacksColumns = Version < 15;
    Settings.Processes =
        ParseTable(Document.at("processes"), ProcessColumnNames, DefaultProcessesSettings(), LacksColumns, true, Keys);
    if (Version >= 3) {
        Settings.AppHistory =
            ParseTable(Document.at("appHistory"), AppHistoryColumnNames, DefaultAppHistorySettings(), false, true, Keys);
        Settings.Startup =
            ParseTable(Document.at("startup"), StartupColumnNames, DefaultStartupSettings(), false, true, Keys);
        Settings.Users =
            ParseTable(Document.at("users"), UserColumnNames, DefaultUsersSettings(), LacksColumns, true, Keys);
    }
    if (Version >= 4)
        if (const auto& Begin = Document.at("appHistoryBegin"); !Begin.is_null())
            Settings.AppHistoryBegin = Begin.get<std::uint64_t>();
    if (Version >= 5) {
        // Details and Services have kept their name column first since version 18.
        const bool NameFirst = Version >= 18;
        Settings.Details =
            ParseTable(Document.at("details"), DetailsColumnNames, DefaultDetailsSettings(), LacksColumns, NameFirst, Keys);
        Settings.Services =
            ParseTable(Document.at("services"), ServiceColumnNames, DefaultServicesSettings(), false, NameFirst, Keys);
    }
    if (Version >= 6) {
        const auto& Values = Document.at("resourceValues");
        Settings.ResourceValues = {Values.at("memoryPercents").get<bool>(), Values.at("diskPercents").get<bool>(),
                                   Values.at("networkPercents").get<bool>()};
    }
    if (Version >= 7) Settings.FitListColumns = Document.at("fitListColumns").get<bool>();
    if (Version >= 14) {
        Settings.ConfirmEfficiencyMode = Document.at("confirmEfficiencyMode").get<bool>();
        const auto& LiveDump = Document.at("liveKernelDump");
        Settings.LiveDump = {LiveDump.at("abortOnMemoryPressure").get<bool>(), LiveDump.at("hypervisorPages").get<bool>(),
                             LiveDump.at("nonEssentialHypervisorPages").get<bool>(), LiveDump.at("userPages").get<bool>()};
    }
    if (Version >= 16) Settings.StatusBar = Document.at("statusBar").get<bool>();
    if (Version >= 17) Settings.AppTheme = ParseName<TAppTheme>(Document.at("appTheme"), ThemeNames);
    if (Version >= 18) Settings.ShowCpuFractions = Document.at("showCpuFractions").get<bool>();
    if (Version >= 19) {
        Settings.HighlightNewProcesses = Document.at("highlightNewProcesses").get<bool>();
        Settings.ShowExitedProcesses = Document.at("showExitedProcesses").get<bool>();
    }
    return Settings;
}

nlohmann::json WriteSettings(const TSettings& Settings)
{
    nlohmann::json Document = nlohmann::json::object();
    Document["format"] = SettingsFormat;
    Document["formatVersion"] = SettingsFormatVersion;
    Document["compactView"] = Settings.CompactView;
    Document["compactWindow"] = WritePlacement(Settings.CompactWindow);
    Document["fullWindow"] = WritePlacement(Settings.FullWindow);
    Document["defaultPage"] = nullptr;
    if (Settings.DefaultPage) Document["defaultPage"] = NameOf(*Settings.DefaultPage, PageNames);
    Document["lastPage"] = NameOf(Settings.LastPage, PageNames);
    Document["updateSpeed"] = NameOf(Settings.UpdateSpeed, SpeedNames);
    Document["appTheme"] = NameOf(Settings.AppTheme, ThemeNames);
    Document["alwaysOnTop"] = Settings.AlwaysOnTop;
    Document["minimizeOnUse"] = Settings.MinimizeOnUse;
    Document["hideWhenMinimized"] = Settings.HideWhenMinimized;
    Document["groupByType"] = Settings.GroupByType;
    Document["showFullAccountName"] = Settings.ShowFullAccountName;
    Document["showAllProcessHistory"] = Settings.ShowAllProcessHistory;
    Document["showCpuFractions"] = Settings.ShowCpuFractions;
    Document["highlightNewProcesses"] = Settings.HighlightNewProcesses;
    Document["showExitedProcesses"] = Settings.ShowExitedProcesses;
    Document["confirmEfficiencyMode"] = Settings.ConfirmEfficiencyMode;
    Document["liveKernelDump"] = {{"abortOnMemoryPressure", Settings.LiveDump.AbortOnMemoryPressure},
                                  {"hypervisorPages", Settings.LiveDump.HypervisorPages},
                                  {"nonEssentialHypervisorPages", Settings.LiveDump.NonEssentialHypervisorPages},
                                  {"userPages", Settings.LiveDump.UserPages}};
    Document["smoothGraphs"] = Settings.SmoothGraphs;
    Document["statusBar"] = Settings.StatusBar;
    Document["fitListColumns"] = Settings.FitListColumns;
    Document["resourceValues"] = {{"memoryPercents", Settings.ResourceValues.MemoryPercents},
                                  {"diskPercents", Settings.ResourceValues.DiskPercents},
                                  {"networkPercents", Settings.ResourceValues.NetworkPercents}};
    Document["performance"] = {{"cpuGraph", NameOf(Settings.Performance.CpuGraph, CpuGraphNames)},
                               {"showKernelTimes", Settings.Performance.ShowKernelTimes},
                               {"gpuGraph", NameOf(Settings.Performance.GpuGraph, GpuGraphNames)},
                               {"sidebarWidth", Settings.Performance.SidebarWidth},
                               {"hideGraphs", Settings.Performance.HideGraphs},
                               {"autoHideOverridden", Settings.Performance.AutoHideOverridden}};
    Document["processes"] = WriteTable(Settings.Processes, ProcessColumnNames);
    Document["appHistory"] = WriteTable(Settings.AppHistory, AppHistoryColumnNames);
    Document["startup"] = WriteTable(Settings.Startup, StartupColumnNames);
    Document["users"] = WriteTable(Settings.Users, UserColumnNames);
    Document["details"] = WriteTable(Settings.Details, DetailsColumnNames);
    Document["services"] = WriteTable(Settings.Services, ServiceColumnNames);
    Document["appHistoryBegin"] = nullptr;
    if (Settings.AppHistoryBegin) Document["appHistoryBegin"] = *Settings.AppHistoryBegin;
    return Document;
}

} // namespace

// The factory layout.
TTableSettings<TProcessColumn> DefaultProcessesSettings()
{
    using enum TProcessColumn;
    return {{{Name, 234, true},
             {Type, 150, false},
             {Status, 120, true},
             {Publisher, 150, false},
             {ProcessId, 50, false},
             {ProcessName, 200, false},
             {CommandLine, 260, false},
             {Cpu, 73, true},
             {Memory, 73, true},
             {Disk, 73, true},
             {Network, 73, true},
             {Gpu, 73, true},
             {GpuEngine, 200, true},
             {Npu, 73, false},
             {NpuEngine, 200, false},
             {PowerUsage, 100, true},
             {PowerUsageTrend, 100, true},
             {Isolation, 120, false}},
            Name,
            false};
}

// The widths and visibility of the defaults.
TTableSettings<TAppHistoryColumn> DefaultAppHistorySettings()
{
    using enum TAppHistoryColumn;
    return {{{Name, 198, true},
             {CpuTime, 107, true},
             {Network, 107, true},
             {MeteredNetwork, 107, true},
             {TileUpdates, 107, true},
             {NonMeteredNetwork, 160, false},
             {Downloads, 125, false},
             {Uploads, 125, false}},
            Name,
            false};
}

TTableSettings<TStartupColumn> DefaultStartupSettings()
{
    using enum TStartupColumn;
    return {{{Name, 215, true},
             {Publisher, 150, true},
             {Status, 100, true},
             {Impact, 100, true},
             {Type, 100, false},
             {DiskAtStartup, 50, false},
             {CpuAtStartup, 50, false},
             {RunningNow, 70, false},
             {DisabledTime, 100, false},
             {CommandLine, 260, false}},
            Name,
            false};
}

TTableSettings<TUserColumn> DefaultUsersSettings()
{
    using enum TUserColumn;
    return {{{User, 215, true},
             {Id, 45, false},
             {Session, 100, false},
             {ClientName, 100, false},
             {Status, 100, true},
             {Cpu, 73, true},
             {Memory, 73, true},
             {Disk, 73, true},
             {Network, 73, true},
             {Gpu, 73, true},
             {GpuEngine, 100, false},
             {Npu, 73, false},
             {NpuEngine, 100, false}},
            User,
            false};
}

// The fitted widths at 96 DPI. Description takes the rest of the default window.
TTableSettings<TDetailsColumn> DefaultDetailsSettings()
{
    using enum TDetailsColumn;
    TTableSettings<TDetailsColumn> Table{{}, Name, false};
    constexpr std::array<std::pair<TDetailsColumn, int>, DetailsColumnCount> Widths{{
        {Name, 145},          {PackageName, 180},     {ProcessId, 50},      {Status, 100},
        {UserName, 80},       {SessionId, 100},       {JobObjectId, 100},   {Cpu, 40},  {CpuUtility, 100},
        {CpuTime, 100},       {Cycle, 60},            {WorkingSet, 80},     {PeakWorkingSet, 100},
        {WorkingSetDelta, 50}, {ActivePrivateWorkingSet, 80}, {PrivateWorkingSet, 80}, {SharedWorkingSet, 100},
        {CommitSize, 100},    {PagedPool, 100},       {NonPagedPool, 100},  {PageFaults, 100},
        {PageFaultDelta, 40}, {BasePriority, 100},    {Handles, 35},        {Threads, 35},
        {UserObjects, 35},    {GdiObjects, 35},       {IoReads, 100},       {IoWrites, 100},
        {IoOther, 100},       {IoReadBytes, 50},      {IoWriteBytes, 50},   {IoOtherBytes, 50},
        {ImagePath, 100},     {CommandLine, 100},     {OperatingSystemContext, 100}, {Platform, 60},
        {Architecture, 60},   {Elevated, 100},        {UacVirtualization, 100}, {Description, 379},
        {DataExecutionPrevention, 50}, {EnterpriseContext, 120}, {DpiAwareness, 100}, {PowerThrottling, 50},
        {Gpu, 40},            {GpuEngine, 145},       {DedicatedGpuMemory, 80}, {SharedGpuMemory, 80},
        {StackProtection, 100}, {ExtendedFlowGuard, 100}, {Isolation, 100}, {Npu, 40},
        {NpuEngine, 145},     {DedicatedNpuMemory, 80}, {SharedNpuMemory, 80},
    }};
    constexpr std::array DefaultColumns{Name, ProcessId, Status, UserName, Cpu, ActivePrivateWorkingSet,
                                        Architecture, Description};
    for (const auto& [Column, Width] : Widths)
        Table.Columns.push_back({Column, Width, std::ranges::find(DefaultColumns, Column) != DefaultColumns.end()});
    return Table;
}

TTableSettings<TServiceColumn> DefaultServicesSettings()
{
    using enum TServiceColumn;
    return {{{Name, 180, true}, {ProcessId, 50, true}, {Description, 217, true}, {Status, 100, true}, {Group, 100, true}},
            Name,
            false};
}

std::filesystem::path DefaultSettingsPath()
{
    PWSTR Folder = nullptr;
    const auto Result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &Folder);
    std::filesystem::path Path;
    if (SUCCEEDED(Result)) Path = Folder;
    CoTaskMemFree(Folder);
    if (FAILED(Result))
        throw std::system_error(Result, std::system_category(), "SHGetKnownFolderPath(FOLDERID_LocalAppData)");
    return Path / L"TaskMambler" / L"settings.json";
}

TSettingsLoad LoadSettings(const std::filesystem::path& Path)
{
    std::ifstream File(Path, std::ios::binary);
    if (!File) return {};
    try {
        return {ParseSettings(nlohmann::json::parse(File)), std::nullopt};
    } catch (const nlohmann::json::exception& Error) {
        return {TSettings{}, WidenUtf8(Error.what())};
    } catch (const std::invalid_argument& Error) {
        return {TSettings{}, WidenUtf8(Error.what())};
    }
}

void SaveSettings(const std::filesystem::path& Path, const TSettings& Settings)
{
    std::filesystem::create_directories(Path.parent_path());
    std::ofstream File(Path, std::ios::binary | std::ios::trunc);
    File << WriteSettings(Settings).dump(2) << '\n';
    if (!File) throw std::runtime_error("The settings file could not be written.");
}

std::optional<std::uint32_t> RefreshInterval(TUpdateSpeed Speed)
{
    switch (Speed) {
    case TUpdateSpeed::High: return 500;
    case TUpdateSpeed::Normal: return 1000;
    case TUpdateSpeed::Low: return 4000;
    case TUpdateSpeed::Paused: return std::nullopt;
    }
    throw std::invalid_argument("Unknown update speed.");
}

} // namespace TaskMambler
