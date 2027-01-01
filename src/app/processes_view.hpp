#pragma once
#include "app/page_views.hpp"
#include "app/process_icons.hpp"
#include "app/process_menu.hpp"
#include "app/resource_values_menu.hpp"
#include "app/table_page.hpp"
#include "app/usage.hpp"
#include <dcl/windows_menus.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace TaskMambler {

// The Processes page. Processes are grouped into apps, background processes and Windows
// processes. A process and its descendants that run the same image form one top-level row, which
// expands to its windows, to every process of the row when there are several, and to the services
// its processes host.
class TProcessesView final : public TTablePage, public ISearchPage {
public:
    TProcessesView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    void SetSearch(const TSearchQuery& Query) override;
    // End task for the selected row, which is Restart task for Explorer, and Efficiency mode on
    // the toolbar, and the View options in its See more menu.
    std::vector<TPageCommand> Commands() const override;
    void RunCommand(std::size_t Index) override;
    bool HasExpandableRows() const override { return true; }
    void SetAllExpanded(bool Expanded) override;

private:
    // The resource use of a process or of an entry's processes.
    using TUsage = TProcessUsage;
    using TEntry = TProcessTree::TEntry;
    enum class TRowSource { Group, Entry, Process, Window, Service };
    struct TRow {
        TRowSource Source;
        std::size_t Index; // the group, entry, snapshot process, snapshot window or snapshot service
        std::size_t Entry; // the entry of an entry, process, window or service row
    };

    std::size_t RowCount() const override { return Rows_.size(); }
    TRowKind RowKind(std::size_t Row) const override;
    int Depth(std::size_t Row) const override;
    bool Expandable(std::size_t Row) const override;
    bool Expanded(std::size_t Row) const override;
    std::uint64_t Key(std::size_t Row) const override;
    void FormatGroup(std::size_t Row, TShortText& Text) const override;
    void FormatCell(std::size_t Row, std::uint32_t Column, TCellText& Cell) const override;
    bool FormatTotal(std::uint32_t Column, TCellText& Cell) const override;
    std::optional<std::uint32_t> ContendedColumn() const override;
    void SetExpanded(std::size_t Row, bool Expanded) override;
    void LayoutChanged(bool Sorted) override;
    Dcl::TContextMenu* RowMenu(std::size_t Row) override;
    std::wstring_view RowTypeName(std::size_t Row) const override;
    bool FormatAccessibleName(std::size_t Row, TShortText& Text) const override;

    // Groups the snapshot's processes into entries and totals the use of each entry.
    void BuildEntries();
    // Orders the members and services of every entry as their rows, collapsed entries included.
    void SortMembers();
    TUsage ProcessUsage(std::size_t Process) const;
    TUsage EntryUsage(std::size_t Entry) const;
    void BuildRows();
    // Adds the rows of an entry that the search shows: all its rows when the entry itself
    // matches, otherwise the entry and the processes and services that match.
    void AddEntryRows(std::size_t Entry);
    // Whether the search shows the entry, because it or one of its processes or services matches.
    bool EntryShown(std::size_t Entry) const;
    bool EntryMatches(const TEntry& Entry) const;
    bool ProcessMatches(std::size_t Process) const;
    bool ServiceMatches(std::size_t Service) const;
    bool EntryExpandable(const TEntry& Entry) const
    {
        return Aggregated(*Snapshot_, Entry) || Entry.WindowCount > 0 || Entry.ServiceCount > 0;
    }
    bool EntryExpanded(const TEntry& Entry) const;
    // The heat palette index of a heat column for the given resource use.
    std::optional<THeat> Heat(TProcessColumn Column, const TUsage& Usage) const;
    // Whether process A comes before process B in the sort order of the page.
    // Whether a row sorts before another. Entries pass their entry names, process rows the
    // names of their processes.
    bool Before(const TUsage& UsageA, const TProcessRow& A, std::wstring_view NameA, const TUsage& UsageB,
                const TProcessRow& B, std::wstring_view NameB) const;
    // The process of the selected entry or process row, null for other rows.
    const TProcessRow* SelectedProcess() const;
    bool RestartsExplorer() const;
    bool CanEndTask() const;
    void EndTask();
    void RestartExplorer();
    // Activates a window as Switch to does.
    void SwitchTo(HWND Window);

    void DeletePressed(Dcl::TComponent& Sender);
    void Activated(Dcl::TComponent& Sender);
    void ExpandClicked(Dcl::TComponent& Sender);
    void RestartClicked(Dcl::TComponent& Sender);
    void EndTaskClicked(Dcl::TComponent& Sender);
    void SwitchToClicked(Dcl::TComponent& Sender);
    void BringToFrontClicked(Dcl::TComponent& Sender);
    void MinimizeClicked(Dcl::TComponent& Sender);
    void MaximizeClicked(Dcl::TComponent& Sender);
    void EndWindowClicked(Dcl::TComponent& Sender);
    void StopServiceClicked(Dcl::TComponent& Sender);
    void OpenServicesClicked(Dcl::TComponent& Sender);
    void SearchServiceClicked(Dcl::TComponent& Sender);
    void ColumnMenuOpening(Dcl::TComponent& Sender);
    void ResourceValueClicked(Dcl::TComponent& Sender);

    TMonitorModel& Model_;
    ITaskActions& Actions_;
    TSettings& Settings_;
    std::shared_ptr<const TSnapshot> Snapshot_;
    // The model's entries of the snapshot. They keep their members in the order of their
    // process rows.
    TProcessTree Tree_;
    // Per entry: its resource use.
    std::vector<TUsage> Usages_;
    // Per entry: the GPU and NPU engine labels that the model keeps for it, which its use
    // points to.
    std::vector<std::shared_ptr<const std::wstring>> EntryGpuEngines_, EntryNpuEngines_;
    std::array<std::size_t, 3> GroupSizes_{};
    TSearchQuery Search_;
    // None before the first snapshot.
    std::optional<TResourceTotals> Totals_;
    std::vector<std::size_t> Order_;
    std::vector<TRow> Rows_;
    TProcessIcons& Icons_;

    TProcessMenu& ProcessMenu_;
    // The menu of a window row. Items in menu order, which is their initialization order.
    Dcl::TContextMenu& WindowMenu_;
    Dcl::TMenuItem& SwitchToItem_;
    Dcl::TMenuItem& BringToFrontItem_;
    Dcl::TMenuItem& MinimizeItem_;
    Dcl::TMenuItem& MaximizeItem_;
    Dcl::TMenuItem& EndWindowItem_;
    // The menu of a service row.
    Dcl::TContextMenu& ServiceMenu_;
    // The Resource values submenu of the column header menu.
    TResourceValuesItems ResourceValues_;
    // Copies of the rows whose menu is open, since snapshots replace the rows meanwhile.
    TWindowRow MenuWindow_{};
    TServiceRow MenuService_{};
};

} // namespace TaskMambler
