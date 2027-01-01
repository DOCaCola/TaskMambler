#include "app/processes_view.hpp"
#include "model/ui_text.hpp"
#include "app/shell_commands.hpp"
#include "app/task_commands.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <span>
#include <stdexcept>

namespace TaskMambler {
namespace {

// The page's commands (TProcessesView::Commands) by their position.
enum class TCommand : std::size_t { EndTask, EfficiencyMode, GroupByType, ExpandAll, CollapseAll };

// Indexed by TProcessColumn.
const std::array<TColumnSpec, ProcessColumnCount> ColumnSpecs{{
    {UiText(IDS_NAME), TCellAlignment::Left, false, false},
    {UiText(IDS_TYPE), TCellAlignment::Left, false, false},
    {UiText(IDS_STATUS), TCellAlignment::Left, false, false, {}, true},
    {UiText(IDS_PUBLISHER), TCellAlignment::Left, false, false},
    {UiText(IDS_PID), TCellAlignment::Right, false, true},
    {UiText(IDS_PROCESS_NAME), TCellAlignment::Left, false, false},
    {UiText(IDS_COMMAND_LINE), TCellAlignment::Left, false, false},
    {UiText(IDS_CPU), TCellAlignment::Right, true, true, CpuColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_MEMORY), TCellAlignment::Right, true, true, MemoryColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_DISK), TCellAlignment::Right, true, true, DiskColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_NETWORK), TCellAlignment::Right, true, true, NetworkColumnDescription, false,
     UtilizationColumnMinWidth},
    {UiText(IDS_GPU), TCellAlignment::Right, true, true, GpuColumnDescription, false, UtilizationColumnMinWidth},
    {UiText(IDS_GPU_ENGINE), TCellAlignment::Left, false, false},
    {UiText(IDS_NPU), TCellAlignment::Right, true, true, UiText(IDS_ABOUT_NPU),
     false, UtilizationColumnMinWidth},
    {UiText(IDS_NPU_ENGINE), TCellAlignment::Left, false, false},
    {UiText(IDS_POWER_USAGE), TCellAlignment::Left, true, true, UiText(IDS_POWER_USAGE_DESCRIPTION)},
    {UiText(IDS_POWER_USAGE_TREND), TCellAlignment::Left, true, true,
     UiText(IDS_POWER_USAGE_TREND_DESCRIPTION)},
    {UiText(IDS_ISOLATION), TCellAlignment::Left, false, false, UiText(IDS_ISOLATION_DESCRIPTION), true},
}};

const std::array<std::wstring_view, 3> GroupCaptions{UiText(IDS_APPS), UiText(IDS_BACKGROUND_PROCESSES), UiText(IDS_WINDOWS_PROCESSES)};
const std::array<std::wstring_view, 3> TypeNames{UiText(IDS_APP), UiText(IDS_BACKGROUND_PROCESS), UiText(IDS_WINDOWS_PROCESS)};
const std::array<std::wstring_view, 5> PowerNames{UiText(IDS_VERY_LOW), UiText(IDS_LOW), UiText(IDS_MODERATE), UiText(IDS_HIGH), UiText(IDS_VERY_HIGH)};
// The heat palette index of each power usage category. In dark mode the categories are the five
// heat levels.
constexpr std::array<int, 5> PowerHeat{1, 2, 4, 7, 8};

THeat PowerUsageHeat(TPowerUsage Category)
{
    const auto Index = static_cast<std::size_t>(Category);
    return {PowerHeat[Index], static_cast<int>(Index) + 1};
}
// Service row keys have the second highest bit set, which process and window keys never
// have, and a hash of the service name in the lower bits.
constexpr std::uint64_t ServiceKeyFlag = 1ull << 62;

// The count the application shows after an entry's name: the services of a service host, else the
// processes of an aggregated entry, else the windows of the entry's only process.
std::size_t ChildCount(const TProcessTree::TEntry& Entry, bool Aggregate)
{
    if (Entry.ServiceCount > 0) return Entry.ServiceCount;
    return Aggregate ? Entry.MemberCount : Entry.WindowCount;
}

int CompareBy(TProcessColumn Column, const TProcessRow& A, const TProcessRow& B)
{
    switch (Column) {
    case TProcessColumn::Type: return Compare(A.Group, B.Group);
    case TProcessColumn::Publisher: return CompareText(A.Text->Publisher, B.Text->Publisher);
    case TProcessColumn::ProcessId: return Compare(A.ProcessId, B.ProcessId);
    case TProcessColumn::ProcessName: return CompareText(A.Text->ImageName, B.Text->ImageName);
    case TProcessColumn::CommandLine: return CompareText(A.Text->CommandLine, B.Text->CommandLine);
    case TProcessColumn::Isolation: return CompareText(IsolationText(A.Isolation), IsolationText(B.Isolation));
    default: break;
    }
    throw std::invalid_argument("The column has no text value.");
}

// Sort status in this order: Not responding, Running, Suspended.
int StatusStringId(TProcessStatus Status)
{
    switch (Status) {
    case TProcessStatus::NotResponding: return 32210;
    case TProcessStatus::Running: return 32211;
    case TProcessStatus::Suspended: return 32212;
    case TProcessStatus::Exited: break;
    }
    throw std::invalid_argument("Unknown process status.");
}

std::wstring_view StatusText(TProcessStatus Status)
{
    switch (Status) {
    case TProcessStatus::Running: return L"";
    case TProcessStatus::Suspended: return UiText(IDS_SUSPENDED);
    case TProcessStatus::NotResponding: return UiText(IDS_NOT_RESPONDING);
    case TProcessStatus::Exited: break;
    }
    throw std::invalid_argument("Unknown process status.");
}

// The marks at the right of the Status cell, with the colors its light and dark themes set. The
// pause marks an app of a package while some of its processes are suspended and a suspended
// immersive process. The leaf marks a process in Efficiency mode and a group with such a process.
// On Windows 10, Segoe MDL2 Assets has no circled pause and draws its plain one.
constexpr COLORREF PauseColor = RGB(0x00, 0x5D, 0x9D), LeafColor = RGB(0x0F, 0x7B, 0x0F);
constexpr COLORREF DarkPauseColor = RGB(0x00, 0xE1, 0xFC), DarkLeafColor = RGB(0x5F, 0xCB, 0x6C);
const TCellMark SuspendedAppMark{0xF2D9, 0xE769, PauseColor, DarkPauseColor, UiText(IDS_SUSPENDED),
                                 UiText(IDS_GROUP_SUSPENDED_HINT)};
const TCellMark SuspendedProcessMark{0xF2D9, 0xE769, PauseColor, DarkPauseColor, UiText(IDS_SUSPENDED),
                                     UiText(IDS_PROCESS_SUSPENDED_HINT)};
const TCellMark EfficiencyProcessMark{0xF1E8, 0xEC0A, LeafColor, DarkLeafColor, UiText(IDS_EFFICIENCY_MODE),
                                      UiText(IDS_PROCESS_EFFICIENCY_HINT)};
const TCellMark EfficiencyGroupMark{0xF1E8, 0xEC0A, LeafColor, DarkLeafColor, UiText(IDS_EFFICIENCY_MODE),
                                    UiText(IDS_GROUP_EFFICIENCY_HINT)};
// The Isolation icon of an agentic AppContainer, a cube in a dashed frame using the current theme
// colors. It has no tooltip. Windows 10's Segoe MDL2 Assets draws its plain cube.
const TCellMark AgenticAppContainerMark{
    0xF2AE, 0xF158, RGB(0xB1, 0x63, 0x00), RGB(0xFD, 0xB5, 0x62), UiText(IDS_APPCONTAINER), {}, true};

} // namespace

TProcessesView::TProcessesView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TTablePage(Key, Context.Host, TTableKind::TotalsTree, MakeColumns(Context.Settings.Processes, ColumnSpecs),
                 static_cast<std::uint32_t>(Context.Settings.Processes.SortColumn),
                 Context.Settings.Processes.SortDescending),
      Model_(Context.Model), Actions_(Context.Actions), Settings_(Context.Settings), Icons_(Context.Icons),
      ProcessMenu_(Create<TProcessMenu>(Context)), WindowMenu_(Create<Dcl::TContextMenu>()),
      SwitchToItem_(WindowMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      BringToFrontItem_(WindowMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      MinimizeItem_(WindowMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      MaximizeItem_(WindowMenu_.AddItem(Dcl::TMenuItemKind::Command)),
      EndWindowItem_(WindowMenu_.AddItem(Dcl::TMenuItemKind::Command)), ServiceMenu_(Create<Dcl::TContextMenu>()),
      ResourceValues_(Context.Settings.ResourceValues)
{
    Table_.GetOnDelete().Bind<&TProcessesView::DeletePressed>(*this);
    Table_.GetOnActivate().Bind<&TProcessesView::Activated>(*this);
    auto& ColumnMenu = Table_.ColumnMenu();
    ColumnMenu.AddItem(Dcl::TMenuItemKind::Separator);
    ResourceValues_.Build<&TProcessesView::ResourceValueClicked>(ColumnMenu.AddItem(Dcl::TMenuItemKind::Submenu),
                                                                 UiText(IDS_DISK_MENU_I), *this);
    ColumnMenu.GetOnOpening().Bind<&TProcessesView::ColumnMenuOpening>(*this);

    ProcessMenu_.ExpandItem().GetOnClick().Bind<&TProcessesView::ExpandClicked>(*this);
    ProcessMenu_.RestartItem().GetOnClick().Bind<&TProcessesView::RestartClicked>(*this);
    ProcessMenu_.EndTaskItem().GetOnClick().Bind<&TProcessesView::EndTaskClicked>(*this);

    SwitchToItem_.SetCaption(UiText(IDS_SWITCH_TO));
    SwitchToItem_.GetOnClick().Bind<&TProcessesView::SwitchToClicked>(*this);
    BringToFrontItem_.SetCaption(UiText(IDS_BRING_TO_FRONT));
    BringToFrontItem_.GetOnClick().Bind<&TProcessesView::BringToFrontClicked>(*this);
    MinimizeItem_.SetCaption(UiText(IDS_MINIMIZE));
    MinimizeItem_.GetOnClick().Bind<&TProcessesView::MinimizeClicked>(*this);
    MaximizeItem_.SetCaption(UiText(IDS_MAXIMIZE));
    MaximizeItem_.GetOnClick().Bind<&TProcessesView::MaximizeClicked>(*this);
    EndWindowItem_.SetCaption(UiText(IDS_END_TASK));
    EndWindowItem_.GetOnClick().Bind<&TProcessesView::EndWindowClicked>(*this);

    auto& StopItem = ServiceMenu_.AddItem(Dcl::TMenuItemKind::Command);
    StopItem.SetCaption(UiText(IDS_STOP));
    StopItem.GetOnClick().Bind<&TProcessesView::StopServiceClicked>(*this);
    auto& OpenServicesItem = ServiceMenu_.AddItem(Dcl::TMenuItemKind::Command);
    OpenServicesItem.SetCaption(UiText(IDS_OPEN_SERVICES_MENU));
    OpenServicesItem.GetOnClick().Bind<&TProcessesView::OpenServicesClicked>(*this);
    auto& SearchItem = ServiceMenu_.AddItem(Dcl::TMenuItemKind::Command);
    SearchItem.SetCaption(UiText(IDS_SEARCH_ONLINE));
    SearchItem.GetOnClick().Bind<&TProcessesView::SearchServiceClicked>(*this);
}

void TProcessesView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    Snapshot_ = Snapshot;
    // The sort order may have changed outside the table, through View > Group by type.
    Table_.SetSort(static_cast<std::uint32_t>(Settings_.Processes.SortColumn), Settings_.Processes.SortDescending);
    Icons_.Update(TIconPage::Processes, *Snapshot_);
    BuildEntries();
    if (Model_.Sampled()) Totals_ = MeasureTotals(*Snapshot_, Model_);
    BuildRows();
    Table_.RowsChanged();
}

void TProcessesView::SetSearch(const TSearchQuery& Query)
{
    if (Query == Search_) return;
    Search_ = Query;
    if (!Snapshot_) return;
    BuildRows();
    Table_.RowsChanged();
}

// Runs once per snapshot and reuses the buffers of the previous one.
void TProcessesView::BuildEntries()
{
    Tree_ = Model_.ProcessTree();
    EntryGpuEngines_ = Model_.EntryGpuEngines();
    EntryNpuEngines_ = Model_.EntryNpuEngines();
    SortMembers();
    const auto& Entries = Tree_.Entries();
    Usages_.clear();
    for (std::size_t Entry = 0; Entry < Entries.size(); ++Entry) Usages_.push_back(EntryUsage(Entry));

    // Forgets the expansion of rows that are gone or no longer expand.
    std::erase_if(Model_.ExpandedProcesses(), [this](std::uint64_t Key) {
        const auto Process = Tree_.FindProcessKey(Key);
        return !Process || Tree_.RootOf(*Process) != *Process ||
               !EntryExpandable(Tree_.Entries()[Tree_.EntryOf(*Process)]);
    });
}

TProcessesView::TUsage TProcessesView::ProcessUsage(std::size_t Index) const
{
    return TaskMambler::ProcessUsage(*Snapshot_, Model_, Index);
}

// An entry that is not aggregated shows its process. An aggregated entry sums the use of its
// processes, except that CPU leaves out suspended processes, GPU and NPU show the busiest
// process, their engines the labels the model keeps (TMonitorModel::EntryGpuEngines and
// EntryNpuEngines) and network the rate of the last member in the order of the process rows.
// Memory counts each process as its own row does. Power usage is scored from those totals.
TProcessesView::TUsage TProcessesView::EntryUsage(std::size_t EntryIndex) const
{
    const auto& Entry = Tree_.Entries()[EntryIndex];
    if (!Aggregated(*Snapshot_, Entry)) return ProcessUsage(Entry.Root);
    const auto& Processes = *Snapshot_->Processes;
    TUsage Usage{};
    if (Processes[Entry.Root].Status == TProcessStatus::NotResponding) Usage.Status = TProcessStatus::NotResponding;
    Usage.GpuEngine = EntryGpuEngines_[EntryIndex].get();
    Usage.NpuEngine = EntryNpuEngines_[EntryIndex].get();
    double CpuSeconds = 0;
    for (const auto Index : std::as_const(Tree_).Members(Entry)) {
        const auto& Process = Processes[Index];
        const auto Member = ProcessUsage(Index);
        if (Process.Status != TProcessStatus::Suspended) {
            Usage.Cpu += Member.Cpu;
            CpuSeconds += Process.CpuSeconds;
        }
        Usage.PrivateWorkingSet += Member.PrivateWorkingSet;
        Usage.DiskBytesPerSecond += Member.DiskBytesPerSecond;
        Usage.NetworkBytesPerSecond = Member.NetworkBytesPerSecond;
        Usage.Gpu = std::max(Usage.Gpu, Member.Gpu);
        Usage.Npu = std::max(Usage.Npu, Member.Npu);
        Usage.EfficiencyMode = Usage.EfficiencyMode || Member.EfficiencyMode;
        Usage.MemoryHeat += Member.MemoryHeat;
        Usage.DiskHeat += Member.DiskHeat;
        Usage.NetworkHeat += Member.NetworkHeat;
    }
    for (auto* Percent : {&Usage.Cpu, &Usage.MemoryHeat, &Usage.DiskHeat, &Usage.NetworkHeat})
        *Percent = std::min(*Percent, 100.0f);
    const auto& System = Snapshot_->System;
    Usage.Power = PowerCategory(PowerScore(Usage.Cpu, Usage.DiskHeat, Usage.Gpu, System.ProcessorLoads.size()));
    Usage.PowerTrend =
        PowerCategory(PowerTrendScore(Usage.Cpu, Usage.DiskHeat, Usage.Gpu, CpuSeconds, System.UpTimeSeconds));
    return Usage;
}

bool TProcessesView::EntryExpanded(const TEntry& Entry) const
{
    return EntryExpandable(Entry) &&
           std::ranges::binary_search(Model_.ExpandedProcesses(), (*Snapshot_->Processes)[Entry.Root].Key);
}

bool TProcessesView::Before(const TUsage& UsageA, const TProcessRow& A, std::wstring_view NameA, const TUsage& UsageB,
                            const TProcessRow& B, std::wstring_view NameB) const
{
    const auto Column = Settings_.Processes.SortColumn;
    int Order = 0;
    switch (Column) {
    case TProcessColumn::Name: Order = CompareText(NameA, NameB); break;
    case TProcessColumn::Cpu: Order = Compare(UsageA.Cpu, UsageB.Cpu); break;
    case TProcessColumn::Memory: Order = Compare(UsageA.PrivateWorkingSet, UsageB.PrivateWorkingSet); break;
    case TProcessColumn::Disk: Order = Compare(UsageA.DiskBytesPerSecond, UsageB.DiskBytesPerSecond); break;
    case TProcessColumn::Network: Order = Compare(UsageA.NetworkBytesPerSecond, UsageB.NetworkBytesPerSecond); break;
    case TProcessColumn::Status:
        Order = Compare(StatusStringId(UsageA.Status), StatusStringId(UsageB.Status));
        if (Order == 0) Order = Compare(UsageA.EfficiencyMode, UsageB.EfficiencyMode);
        break;
    case TProcessColumn::Gpu: Order = Compare(UsageA.Gpu, UsageB.Gpu); break;
    case TProcessColumn::GpuEngine: Order = CompareNatural(GpuEngineText(UsageA), GpuEngineText(UsageB)); break;
    case TProcessColumn::Npu: Order = Compare(UsageA.Npu, UsageB.Npu); break;
    case TProcessColumn::NpuEngine: Order = CompareNatural(NpuEngineText(UsageA), NpuEngineText(UsageB)); break;
    case TProcessColumn::PowerUsage: Order = Compare(UsageA.Power, UsageB.Power); break;
    case TProcessColumn::PowerUsageTrend: Order = Compare(UsageA.PowerTrend, UsageB.PowerTrend); break;
    default: Order = CompareBy(Column, A, B); break;
    }
    if (Settings_.Processes.SortDescending) Order = -Order;
    // Equal values keep a fixed order, so rows do not swap places between refreshes.
    if (Order == 0) Order = CompareText(NameA, NameB);
    if (Order == 0) Order = Compare(A.Key, B.Key);
    return Order < 0;
}

// Orders the entries the search shows and lays out the rows: group rows when grouping by
// type, entry rows, and the windows and processes of expanded entries. A group's count is
// the number of entries it shows.
void TProcessesView::BuildRows()
{
    const auto& Processes = *Snapshot_->Processes;
    const auto& Entries = Tree_.Entries();
    Order_.clear();
    GroupSizes_.fill(0);
    for (std::size_t Entry = 0; Entry < Entries.size(); ++Entry) {
        if (!EntryShown(Entry)) continue;
        Order_.push_back(Entry);
        ++GroupSizes_[static_cast<std::size_t>(Entries[Entry].Group)];
    }
    const auto& Captions = Model_.ProcessCaptions();
    std::ranges::sort(Order_, [&](std::size_t A, std::size_t B) {
        return Before(Usages_[A], Processes[Entries[A].Root], EntryName(*Snapshot_, Captions, Entries[A]), Usages_[B],
                      Processes[Entries[B].Root], EntryName(*Snapshot_, Captions, Entries[B]));
    });
    Rows_.clear();
    if (!GroupingShown(Settings_)) {
        for (const auto Entry : Order_) AddEntryRows(Entry);
        return;
    }
    for (std::size_t Group = 0; Group < GroupSizes_.size(); ++Group) {
        if (GroupSizes_[Group] == 0) continue;
        Rows_.push_back({TRowSource::Group, Group, 0});
        for (const auto Entry : Order_)
            if (static_cast<std::size_t>(Entries[Entry].Group) == Group) AddEntryRows(Entry);
    }
}

// An aggregated entry lists its processes and any other entry the windows of its process, each
// followed by the services they host.
void TProcessesView::AddEntryRows(std::size_t EntryIndex)
{
    Rows_.push_back({TRowSource::Entry, EntryIndex, EntryIndex});
    const auto& Entry = Tree_.Entries()[EntryIndex];
    if (!EntryExpanded(Entry)) return;
    const bool All = EntryMatches(Entry);
    if (Aggregated(*Snapshot_, Entry)) {
        for (const auto Process : std::as_const(Tree_).Members(Entry))
            if (All || ProcessMatches(Process)) Rows_.push_back({TRowSource::Process, Process, EntryIndex});
    } else if (All) {
        for (const auto Window : Tree_.Windows(Entry)) Rows_.push_back({TRowSource::Window, Window, EntryIndex});
    }
    for (const auto Service : std::as_const(Tree_).Services(Entry))
        if (All || ServiceMatches(Service)) Rows_.push_back({TRowSource::Service, Service, EntryIndex});
}

bool TProcessesView::EntryShown(std::size_t EntryIndex) const
{
    const auto& Entry = Tree_.Entries()[EntryIndex];
    return EntryMatches(Entry) ||
           std::ranges::any_of(Tree_.Members(Entry), [this](std::size_t Process) { return ProcessMatches(Process); }) ||
           std::ranges::any_of(Tree_.Services(Entry), [this](std::size_t Service) { return ServiceMatches(Service); });
}

// An entry that is not aggregated stands for its process, so the process's names count as
// the entry's.
bool TProcessesView::EntryMatches(const TEntry& Entry) const
{
    return Search_.MatchesText(EntryName(*Snapshot_, Model_.ProcessCaptions(), Entry)) ||
           (!Aggregated(*Snapshot_, Entry) && ProcessMatches(Entry.Root));
}

bool TProcessesView::ProcessMatches(std::size_t Index) const
{
    return Search_.MatchesProcess((*Snapshot_->Processes)[Index]);
}

bool TProcessesView::ServiceMatches(std::size_t Index) const
{
    const auto& Service = (*Snapshot_->Services)[Index];
    return Search_.MatchesText(Service.Name) || Search_.MatchesText(Service.Description);
}

// The application sorts the members of every app row on each update, and its network rate reads
// them in that order. Services keep the snapshot's order unless the page is sorted by name, which
// sorts them by their display names too.
void TProcessesView::SortMembers()
{
    const auto& Processes = *Snapshot_->Processes;
    const auto& Services = *Snapshot_->Services;
    const auto& Captions = Model_.ProcessCaptions();
    const bool ByName = Settings_.Processes.SortColumn == TProcessColumn::Name;
    const bool Descending = Settings_.Processes.SortDescending;
    for (const auto& Entry : Tree_.Entries()) {
        std::ranges::sort(Tree_.Members(Entry), [&](std::size_t A, std::size_t B) {
            return Before(ProcessUsage(A), Processes[A], MemberName(*Snapshot_, Captions, Entry, A), ProcessUsage(B),
                          Processes[B], MemberName(*Snapshot_, Captions, Entry, B));
        });
        if (!ByName) continue;
        std::ranges::stable_sort(Tree_.Services(Entry), [&](std::size_t A, std::size_t B) {
            const auto Order = CompareText(Services[A].Description, Services[B].Description);
            return Descending ? Order > 0 : Order < 0;
        });
    }
}

TRowKind TProcessesView::RowKind(std::size_t Row) const
{
    return Rows_[Row].Source == TRowSource::Group ? TRowKind::Group : TRowKind::Item;
}

// The application names app and process rows alike as processes.
std::wstring_view TProcessesView::RowTypeName(std::size_t Row) const
{
    switch (Rows_[Row].Source) {
    case TRowSource::Window:
        return UiText(IDS_WINDOW);
    case TRowSource::Service:
        return UiText(IDS_SERVICE);
    case TRowSource::Group:
    case TRowSource::Entry:
    case TRowSource::Process:
        break;
    }
    return UiText(IDS_PROCESS);
}

bool TProcessesView::FormatAccessibleName(std::size_t RowIndex, TShortText& Text) const
{
    const auto& Row = Rows_[RowIndex];
    switch (Row.Source) {
    case TRowSource::Group:
        Text.Assign(GroupCaptions[Row.Index]);
        return true;
    case TRowSource::Entry:
        Text.Assign(EntryName(*Snapshot_, Model_.ProcessCaptions(), Tree_.Entries()[Row.Entry]));
        return true;
    case TRowSource::Process:
    case TRowSource::Window:
    case TRowSource::Service:
        break;
    }
    return false;
}

int TProcessesView::Depth(std::size_t Row) const
{
    const auto Source = Rows_[Row].Source;
    return Source == TRowSource::Group || Source == TRowSource::Entry ? 0 : 1;
}

bool TProcessesView::Expandable(std::size_t Row) const
{
    return Rows_[Row].Source == TRowSource::Entry && EntryExpandable(Tree_.Entries()[Rows_[Row].Index]);
}

bool TProcessesView::Expanded(std::size_t Row) const
{
    return Rows_[Row].Source == TRowSource::Entry && EntryExpanded(Tree_.Entries()[Rows_[Row].Index]);
}

// Group rows use their group number plus one. Process and window keys are larger,
// because they hold a creation stamp from 1 in their upper half.
std::uint64_t TProcessesView::Key(std::size_t Row) const
{
    const auto& Item = Rows_[Row];
    switch (Item.Source) {
    case TRowSource::Group: return Item.Index + 1;
    case TRowSource::Entry: return (*Snapshot_->Processes)[Tree_.Entries()[Item.Index].Root].Key;
    case TRowSource::Process: return (*Snapshot_->Processes)[Item.Index].Key;
    case TRowSource::Window: return (*Snapshot_->Windows)[Item.Index].Key;
    case TRowSource::Service:
        return ServiceKeyFlag | (std::hash<std::wstring>{}((*Snapshot_->Services)[Item.Index].Name) & (ServiceKeyFlag - 1));
    }
    throw std::invalid_argument("Unknown row source.");
}

void TProcessesView::FormatGroup(std::size_t Row, TShortText& Text) const
{
    const auto Group = Rows_[Row].Index;
    Text.Format(L"{} ({})", GroupCaptions[Group], GroupSizes_[Group]);
}

void TProcessesView::FormatCell(std::size_t RowIndex, std::uint32_t ColumnId, TCellText& Cell) const
{
    const auto& Row = Rows_[RowIndex];
    const auto Column = static_cast<TProcessColumn>(ColumnId);
    if (Row.Source == TRowSource::Window) {
        // A window row shows its title and icon, and the heat of its entry without values.
        Cell.Heat = Heat(Column, Usages_[Row.Entry]);
        if (Column == TProcessColumn::Name) {
            const auto& Window = (*Snapshot_->Windows)[Row.Index];
            Cell.Text.Assign(Window.Title);
            Cell.Icon = Icons_.WindowIcon(Window);
        }
        return;
    }
    if (Row.Source == TRowSource::Service) {
        // A service row shows its display name, icon and state, and the heat of its entry without
        // values.
        Cell.Heat = Heat(Column, Usages_[Row.Entry]);
        const auto& Service = (*Snapshot_->Services)[Row.Index];
        if (Column == TProcessColumn::Name) {
            Cell.Text.Assign(Service.Description);
            Cell.Icon = Icons_.ServiceIcon();
        }
        if (Column == TProcessColumn::Status) Cell.Text.Assign(ServiceStatusText(Service.Status));
        return;
    }
    const bool IsEntry = Row.Source == TRowSource::Entry;
    const auto& Entry = Tree_.Entries()[Row.Entry];
    const auto& Process = (*Snapshot_->Processes)[IsEntry ? Entry.Root : Row.Index];
    const auto Usage = IsEntry ? Usages_[Row.Index] : ProcessUsage(Row.Index);
    const bool Aggregate = IsEntry && Aggregated(*Snapshot_, Entry);
    const auto Children = IsEntry ? ChildCount(Entry, Aggregate) : 0;
    Cell.Heat = Heat(Column, Usage);
    // In the status, Not responding hides the marks and Efficiency mode comes before the
    // suspended pause.
    const bool Efficient =
        !Aggregate && Process.Status != TProcessStatus::NotResponding && Process.EfficiencyMode;
    // The application dims every cell but the name of a process row in Efficiency mode, and below
    // an entry also of a suspended or not responding process. A group row of several processes
    // has no process of its own and keeps the normal style.
    if (Column != TProcessColumn::Name)
        Cell.Dimmed = !Aggregate && (Process.EfficiencyMode || (!IsEntry && Process.Status != TProcessStatus::Running));
    switch (Column) {
    case TProcessColumn::Name: {
        Cell.Icon = IsEntry ? Icons_.EntryIcon(Process, Aggregate) : Icons_.ProcessIcon(Process);
        if (Children > 1)
            Cell.Text.Format(L"{} ({})", EntryName(*Snapshot_, Model_.ProcessCaptions(), Entry), Children);
        else if (IsEntry)
            Cell.Text.Assign(EntryName(*Snapshot_, Model_.ProcessCaptions(), Entry));
        else
            Cell.Text.Assign(MemberName(*Snapshot_, Model_.ProcessCaptions(), Entry, Row.Index));
        break;
    }
    case TProcessColumn::Type:
        Cell.Text.Assign(TypeNames[static_cast<std::size_t>(IsEntry ? Entry.Group : Process.Group)]);
        break;
    case TProcessColumn::Status:
        // An app never shows Suspended in the application, which starts its status at running and
        // derives only Not responding. A group shows its marks without text.
        if (Aggregate) {
            if (Process.Status == TProcessStatus::NotResponding)
                Cell.Text.Assign(StatusText(Process.Status));
            else if (Usage.EfficiencyMode)
                Cell.Mark = &EfficiencyGroupMark;
            else if (Process.App && std::ranges::any_of(std::as_const(Tree_).Members(Entry), [&](std::size_t Member) {
                         return (*Snapshot_->Processes)[Member].Status == TProcessStatus::Suspended;
                     }))
                Cell.Mark = &SuspendedAppMark;
            break;
        }
        // A top-level row of one process keeps its status text and takes the group's
        // explanations, as the parent rows do.
        Cell.Text.Assign(StatusText(Process.Status));
        if (Efficient) {
            Cell.Text.Assign(UiText(IDS_EFFICIENCY_MODE));
            Cell.Mark = IsEntry ? &EfficiencyGroupMark : &EfficiencyProcessMark;
        } else if (Process.Immersive && Process.Status == TProcessStatus::Suspended) {
            Cell.Mark = IsEntry ? &SuspendedAppMark : &SuspendedProcessMark;
        }
        break;
    case TProcessColumn::Publisher: Cell.Text.Assign(Process.Text->Publisher); break;
    case TProcessColumn::ProcessId:
        if (!Aggregate) Cell.Text.Format(L"{}", Process.ProcessId);
        break;
    case TProcessColumn::ProcessName: Cell.Text.Assign(Process.Text->ImageName); break;
    case TProcessColumn::CommandLine: Cell.Text.Assign(Process.Text->CommandLine); break;
    case TProcessColumn::Cpu: FormatPercent(Cell.Text, Usage.Cpu); break;
    case TProcessColumn::Memory: FormatMemoryUse(Cell.Text, Usage, Settings_.ResourceValues); break;
    case TProcessColumn::Disk: FormatDiskUse(Cell.Text, Usage, Settings_.ResourceValues); break;
    case TProcessColumn::Network: FormatNetworkUse(Cell.Text, Usage, Settings_.ResourceValues); break;
    case TProcessColumn::Gpu:
        if (Snapshot_->System.HardwareAvailable) FormatPercent(Cell.Text, Usage.Gpu);
        break;
    case TProcessColumn::GpuEngine:
        if (Snapshot_->System.HardwareAvailable) Cell.Text.Assign(GpuEngineText(Usage));
        break;
    case TProcessColumn::Npu:
        if (Snapshot_->System.HardwareAvailable) FormatPercent(Cell.Text, Usage.Npu);
        break;
    case TProcessColumn::NpuEngine:
        if (Snapshot_->System.HardwareAvailable) Cell.Text.Assign(NpuEngineText(Usage));
        break;
    case TProcessColumn::PowerUsage: Cell.Text.Assign(PowerNames[static_cast<std::size_t>(Usage.Power)]); break;
    case TProcessColumn::PowerUsageTrend:
        Cell.Text.Assign(PowerNames[static_cast<std::size_t>(Usage.PowerTrend)]);
        break;
    case TProcessColumn::Isolation:
        // The application leaves the Isolation cell of a group of several processes empty and
        // marks every process row of an agentic AppContainer.
        if (Aggregate) break;
        Cell.Text.Assign(IsolationText(Process.Isolation));
        if (Process.Isolation == TIsolation::AgenticAppContainer) Cell.Mark = &AgenticAppContainerMark;
        break;
    }
}

// The heat inputs: CPU, GPU and NPU use their percentage, memory, disk and network the model's
// heat values. Power usage maps each category to a fixed palette index.
std::optional<THeat> TProcessesView::Heat(TProcessColumn Column, const TUsage& Usage) const
{
    switch (Column) {
    case TProcessColumn::Cpu: return PercentHeat(Usage.Cpu);
    case TProcessColumn::Memory: return PercentHeat(Usage.MemoryHeat, true);
    case TProcessColumn::Disk: return PercentHeat(Usage.DiskHeat);
    case TProcessColumn::Network: return PercentHeat(Usage.NetworkHeat);
    case TProcessColumn::Gpu: return PercentHeat(Usage.Gpu);
    case TProcessColumn::Npu: return PercentHeat(Usage.Npu);
    case TProcessColumn::PowerUsage: return PowerUsageHeat(Usage.Power);
    case TProcessColumn::PowerUsageTrend: return PowerUsageHeat(Usage.PowerTrend);
    default: return std::nullopt;
    }
}

bool TProcessesView::FormatTotal(std::uint32_t ColumnId, TCellText& Cell) const
{
    TResource Resource{};
    switch (static_cast<TProcessColumn>(ColumnId)) {
    case TProcessColumn::Cpu: Resource = TResource::Cpu; break;
    case TProcessColumn::Memory: Resource = TResource::Memory; break;
    case TProcessColumn::Disk: Resource = TResource::Disk; break;
    case TProcessColumn::Network: Resource = TResource::Network; break;
    case TProcessColumn::Gpu: Resource = TResource::Gpu; break;
    case TProcessColumn::Npu: Resource = TResource::Npu; break;
    default: return false;
    }
    if (Totals_ && Totals_->Available(Resource)) FormatTotalPercent(Cell, Totals_->Of(Resource));
    return true;
}

std::optional<std::uint32_t> TProcessesView::ContendedColumn() const
{
    if (!Totals_) return std::nullopt;
    const auto Resource = ContendedResource(*Totals_);
    if (!Resource) return std::nullopt;
    return static_cast<std::uint32_t>(TProcessColumn::Cpu) + static_cast<std::uint32_t>(*Resource);
}

void TProcessesView::SetExpanded(std::size_t Row, bool Expanded)
{
    auto& Keys = Model_.ExpandedProcesses();
    const auto Key = (*Snapshot_->Processes)[Tree_.Entries()[Rows_[Row].Index].Root].Key;
    const auto Position = std::ranges::lower_bound(Keys, Key);
    const bool Listed = Position != Keys.end() && *Position == Key;
    if (Expanded && !Listed) Keys.insert(Position, Key);
    if (!Expanded && Listed) Keys.erase(Position);
    BuildRows();
}

void TProcessesView::SetAllExpanded(bool Expanded)
{
    auto& Keys = Model_.ExpandedProcesses();
    Keys.clear();
    if (Expanded) {
        for (const auto& Entry : Tree_.Entries())
            if (EntryExpandable(Entry)) Keys.push_back((*Snapshot_->Processes)[Entry.Root].Key);
        std::ranges::sort(Keys);
    }
    BuildRows();
    Table_.RowsChanged();
}

std::vector<TPageCommand> TProcessesView::Commands() const
{
    const auto Selected = Table_.Selected();
    const auto* Process = SelectedProcess();
    // Efficiency mode is unavailable on a row that totals several processes.
    const bool Aggregate = Selected && Rows_[*Selected].Source == TRowSource::Entry &&
                           Aggregated(*Snapshot_, Tree_.Entries()[Rows_[*Selected].Index]);
    const bool Efficiency = Process && !Aggregate && EfficiencyModeAvailable(*Process);
    using enum TCommandPlacement;
    return {
        RestartsExplorer()
            ? TPageCommand{UiText(IDS_RESTART_TASK), UiText(IDS_HINT_RESTART_TASK), Glyphs::Restart, true}
            : TPageCommand{UiText(IDS_END_TASK), UiText(IDS_HINT_END_TASK), Glyphs::EndTask, CanEndTask()},
        {UiText(IDS_EFFICIENCY_MODE_COMMAND), UiText(IDS_HINT_EFFICIENCY_MODE), Glyphs::EfficiencyMode, Efficiency},
        {UiText(IDS_GROUP_BY_TYPE), UiText(IDS_HINT_GROUP_BY_TYPE), Glyphs::None, true, ViewMenu, false,
         GroupingShown(Settings_)},
        {UiText(IDS_EXPAND_ALL), UiText(IDS_HINT_EXPAND_ALL), Glyphs::None, true, ViewMenu},
        {UiText(IDS_COLLAPSE_ALL), UiText(IDS_HINT_COLLAPSE_ALL), Glyphs::None, true, ViewMenu},
    };
}

void TProcessesView::RunCommand(std::size_t Index)
{
    switch (static_cast<TCommand>(Index)) {
    case TCommand::EndTask:
        if (RestartsExplorer())
            RestartExplorer();
        else
            EndTask();
        break;
    case TCommand::EfficiencyMode:
        if (ToggleEfficiencyMode(Host_.Form().GetHandle(), Actions_, *SelectedProcess(), Settings_.ConfirmEfficiencyMode))
            Host_.RefreshNow();
        break;
    case TCommand::GroupByType:
        ToggleGroupByType(Settings_);
        Apply(Snapshot_);
        Host_.PageStateChanged();
        break;
    case TCommand::ExpandAll: SetAllExpanded(true); break;
    case TCommand::CollapseAll: SetAllExpanded(false); break;
    }
}

const TProcessRow* TProcessesView::SelectedProcess() const
{
    const auto Selected = Table_.Selected();
    if (!Selected) return nullptr;
    const auto& Row = Rows_[*Selected];
    switch (Row.Source) {
    case TRowSource::Entry: return &(*Snapshot_->Processes)[Tree_.Entries()[Row.Index].Root];
    case TRowSource::Process: return &(*Snapshot_->Processes)[Row.Index];
    default: return nullptr;
    }
}

bool TProcessesView::RestartsExplorer() const
{
    const auto* Process = SelectedProcess();
    return Process && Process->Explorer;
}

// Window rows and the processes of anything but the kernel can be ended.
bool TProcessesView::CanEndTask() const
{
    const auto Selected = Table_.Selected();
    if (!Selected) return false;
    if (Rows_[*Selected].Source == TRowSource::Window) return true;
    const auto* Process = SelectedProcess();
    return Process && !Process->Kernel;
}

// Ends the selected process, or every process of the selected entry, after confirming the end of
// a process Windows cannot run without. A window row asks only its window to close.
void TProcessesView::EndTask()
{
    const auto& Row = Rows_[Table_.Selected().value()];
    if (Row.Source == TRowSource::Window) {
        Actions_.EndTask((*Snapshot_->Windows)[Row.Index].Key);
        Host_.RefreshNow();
        return;
    }
    const std::array Single{Row.Index};
    const auto Processes = Row.Source == TRowSource::Process
                               ? std::span<const std::size_t>(Single)
                               : std::as_const(Tree_).Members(Tree_.Entries()[Row.Index]);
    const bool StopsSystem = std::ranges::any_of(
        Processes, [this](std::size_t Process) { return (*Snapshot_->Processes)[Process].StopsSystem; });
    if (StopsSystem && !ConfirmEndingSystemProcess(GetHandle(), SelectedProcess()->Text->Name)) return;
    EndTasks(GetHandle(), Actions_, *Snapshot_, Processes);
    Host_.RefreshNow();
}

// Restart ends the Explorer process of the selected row, which Windows then starts again.
void TProcessesView::RestartExplorer()
{
    ReportFailure(GetHandle(), UiText(IDS_PROCESS_NOT_ENDED), Actions_.RestartExplorer(SelectedProcess()->Key));
    Host_.RefreshNow();
}

// The application minimizes itself with Options > Minimize on use before it switches.
void TProcessesView::SwitchTo(HWND Window)
{
    Host_.SwitchedToWindow();
    ShellCommands::SwitchTo(Window);
}

// The menus pick the menu by the row: process rows get the process menu, window rows the window
// menu and service rows the service menu. Group rows have none.
Dcl::TContextMenu* TProcessesView::RowMenu(std::size_t RowIndex)
{
    const auto& Row = Rows_[RowIndex];
    switch (Row.Source) {
    case TRowSource::Group: return nullptr;
    case TRowSource::Entry: {
        const auto& Entry = Tree_.Entries()[Row.Index];
        ProcessMenu_.Prepare((*Snapshot_->Processes)[Entry.Root],
                             Expandable(RowIndex) ? std::optional(Expanded(RowIndex)) : std::nullopt,
                             Aggregated(*Snapshot_, Entry));
        return &ProcessMenu_;
    }
    case TRowSource::Process:
        ProcessMenu_.Prepare((*Snapshot_->Processes)[Row.Index], std::nullopt, false);
        return &ProcessMenu_;
    case TRowSource::Window: {
        MenuWindow_ = (*Snapshot_->Windows)[Row.Index];
        // Windows without a window handle, which only the sample has, cannot be switched to.
        const bool HasHandle = MenuWindow_.Handle != 0;
        for (auto* Item : {&SwitchToItem_, &BringToFrontItem_, &MinimizeItem_, &MaximizeItem_})
            Item->SetVisible(HasHandle);
        SwitchToItem_.SetDefault(HasHandle);
        return &WindowMenu_;
    }
    case TRowSource::Service:
        MenuService_ = (*Snapshot_->Services)[Row.Index];
        return &ServiceMenu_;
    }
    throw std::invalid_argument("Unknown row source.");
}

// Sorting by a column other than Name hides the groups, which View > Group by type shows.
// The base reports the page state change after sorting.
void TProcessesView::LayoutChanged(bool Sorted)
{
    StoreTableLayout(Settings_.Processes, Table_);
    if (!Sorted) return;
    SortMembers();
    BuildRows();
    Table_.RowsChanged();
}

void TProcessesView::DeletePressed(Dcl::TComponent&)
{
    if (CanEndTask()) EndTask();
}

// Enter and a double-click run the row's default command: Expand or Collapse, or Switch to
// for a window.
void TProcessesView::Activated(Dcl::TComponent&)
{
    const auto RowIndex = Table_.Selected().value();
    const auto& Row = Rows_[RowIndex];
    if (Expandable(RowIndex)) {
        SetExpanded(RowIndex, !Expanded(RowIndex));
        Table_.RowsChanged();
    } else if (Row.Source == TRowSource::Window && (*Snapshot_->Windows)[Row.Index].Handle != 0) {
        SwitchTo(reinterpret_cast<HWND>((*Snapshot_->Windows)[Row.Index].Handle));
    }
}

void TProcessesView::ExpandClicked(Dcl::TComponent&)
{
    const auto Row = Table_.Selected().value();
    SetExpanded(Row, !Expanded(Row));
    Table_.RowsChanged();
}

void TProcessesView::EndTaskClicked(Dcl::TComponent&)
{
    EndTask();
}

void TProcessesView::RestartClicked(Dcl::TComponent&)
{
    RestartExplorer();
}

void TProcessesView::SwitchToClicked(Dcl::TComponent&)
{
    SwitchTo(reinterpret_cast<HWND>(MenuWindow_.Handle));
}

void TProcessesView::BringToFrontClicked(Dcl::TComponent&)
{
    ShellCommands::BringToFront(reinterpret_cast<HWND>(MenuWindow_.Handle));
}

void TProcessesView::MinimizeClicked(Dcl::TComponent&)
{
    ShellCommands::Minimize(reinterpret_cast<HWND>(MenuWindow_.Handle));
}

void TProcessesView::MaximizeClicked(Dcl::TComponent&)
{
    ShellCommands::Maximize(reinterpret_cast<HWND>(MenuWindow_.Handle));
}

void TProcessesView::EndWindowClicked(Dcl::TComponent&)
{
    Actions_.EndTask(MenuWindow_.Key);
    Host_.RefreshNow();
}

// The application stops a running, starting or continuing service without asking.
void TProcessesView::StopServiceClicked(Dcl::TComponent&)
{
    const auto Status = MenuService_.Status;
    if (Status != TServiceStatus::Running && Status != TServiceStatus::Starting &&
        Status != TServiceStatus::Continuing)
        return;
    ReportFailure(GetHandle(), UiText(IDS_SERVICE_NOT_STOPPED), Actions_.ControlService(MenuService_.Name, TServiceCommand::Stop));
    Host_.RefreshNow();
}

void TProcessesView::OpenServicesClicked(Dcl::TComponent&)
{
    ShellCommands::OpenServices();
}

void TProcessesView::SearchServiceClicked(Dcl::TComponent&)
{
    ShellCommands::SearchOnline(MenuService_.Name + L' ' + MenuService_.Description);
}

void TProcessesView::ColumnMenuOpening(Dcl::TComponent&)
{
    ResourceValues_.Show();
    const bool Npu = NpuPresent(*Snapshot_);
    for (const auto Column : {TProcessColumn::Npu, TProcessColumn::NpuEngine})
        Table_.ColumnItem(static_cast<std::uint32_t>(Column)).SetVisible(Npu);
}

void TProcessesView::ResourceValueClicked(Dcl::TComponent& Sender)
{
    ResourceValues_.Choose(Sender);
    Host_.RefreshNow();
}

} // namespace TaskMambler
