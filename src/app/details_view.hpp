#pragma once
#include "app/list_page.hpp"
#include "app/process_icons.hpp"
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace TaskMambler {

// The Details page: one row per process with the column catalogue, the System Idle Process
// included. The row menu and the toolbar's End task act on the selected processes.
class TDetailsView final : public TListPage, public IProcessPage, public ISearchPage {
public:
    TDetailsView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    std::vector<TPageCommand> Commands() const override;
    void RunCommand(std::size_t Index) override;
    void SelectProcess(std::uint32_t ProcessId) override;
    void SetSearch(const TSearchQuery& Query) override;

private:
    struct TRow {
        const TProcessRow* Process;
        TRowAppearance Appearance;
    };
    const TRow& RowAt(int Row) const { return Rows_[static_cast<std::size_t>(Row)]; }
    TRowAppearance RowAppearance(int Row) const override { return RowAt(Row).Appearance; }
    int RowCount() const override { return static_cast<int>(Rows_.size()); }
    std::uint64_t RowKey(int Row) const override { return RowAt(Row).Process->Key; }
    std::wstring NameHint(int Row) const override;
    void FormatCell(int Row, std::uint32_t Column, std::wstring& Text) const override;
    // Formats the process's cell of the column into an empty Text.
    void FormatProcessCell(const TProcessRow& Process, std::uint32_t Column, std::wstring& Text) const;
    TListIcon RowIcon(int Row) const override { return Icons_.FileIcon(RowAt(Row).Process->Text->ImagePath); }
    void Sort() override;
    void StoreLayout() override;
    void DeletePressed() override { EndProcesses(Selection()); }
    bool FollowsFocusedRow() const override { return true; }
    // Sorted by name, ID or description, the rows before the followed process change only
    // when processes start or end, so it stays where it shows.
    bool KeepsFollowedRowInPlace() const override;

    // Whether the search shows the process: its names, description, publisher or ID match.
    bool Matches(const TProcessRow& Process) const;
    void RebuildRows(const TSelectionKeys& Keep);
    bool ColumnAvailable(std::uint32_t Column) const override;
    // Appends a number with the user's digit grouping.
    void AppendNumber(std::wstring& Text, std::uint64_t Value) const;
    // Appends the process's CPU usage as Options > Show fractional CPU usage shows it.
    void AppendCpuFraction(std::wstring& Text, const TProcessRow& Process) const;
    // Appends the decimal digits of a whole number, with a leading minus sign when it is
    // negative, in the user's number format.
    void AppendDigits(std::wstring& Text, const std::wstring& Digits) const;
    // In display order. Capture keys before a modal dialog can replace the rows.
    struct TSelection {
        std::vector<const TProcessRow*> Processes;
        bool Multiple() const { return Processes.size() > 1; }
        const TProcessRow* Single() const { return Processes.size() == 1 ? Processes.front() : nullptr; }
        bool CanEnd() const;
        bool CanActOnAll() const;
        bool CanSetPriority() const;
        bool CanToggleEfficiency() const;
        std::vector<std::uint64_t> Keys() const;
    };
    TSelection Selection() const;
    // A refresh may reorder the selected rows or remove an exited process.
    TSelection RemainingMenuSelection() const;
    // Changes to process settings require the entire original selection to be live.
    TSelection LiveMenuSelection() const;
    const TProcessRow* LiveMenuProcess() const;
    void EndProcesses(TSelection Selected);
    void EndProcessTree();
    void ChangePriority(TPriorityClass Priority);
    void SetAffinity();

    void MenuOpening(Dcl::TComponent& Sender);
    void MenuClosed(Dcl::TComponent& Sender, Dcl::TPopupCloseReason Reason);
    void EndTaskClicked(Dcl::TComponent& Sender);
    void EndTreeClicked(Dcl::TComponent& Sender);
    void EfficiencyModeClicked(Dcl::TComponent& Sender);
    void PriorityClicked(Dcl::TComponent& Sender);
    void AffinityClicked(Dcl::TComponent& Sender);
    void WaitChainClicked(Dcl::TComponent& Sender);
    void DebugClicked(Dcl::TComponent& Sender);
    void UacVirtualizationClicked(Dcl::TComponent& Sender);
    void DumpClicked(Dcl::TComponent& Sender);
    void FullLiveDumpClicked(Dcl::TComponent& Sender);
    void KernelStacksDumpClicked(Dcl::TComponent& Sender);
    void LiveDumpSettingsClicked(Dcl::TComponent& Sender);
    void OpenLocationClicked(Dcl::TComponent& Sender);
    void SearchClicked(Dcl::TComponent& Sender);
    void PropertiesClicked(Dcl::TComponent& Sender);
    void GoToServicesClicked(Dcl::TComponent& Sender);
    // Copy one value per selected row, in display order.
    void CopyCurrentClicked(Dcl::TComponent& Sender);
    void CopyColumnClicked(Dcl::TComponent& Sender);
    void CopySelectedClicked(Dcl::TComponent& Sender);
    void CopyAllClicked(Dcl::TComponent& Sender);
    void CopyColumn(std::uint32_t Column) const;
    // Names the current column at the top of the Copy submenu and lists the shown columns
    // below it in display order, with the file path below Name.
    void UpdateCopyMenu();

    const TProcessChanges& Changes_;
    ITaskActions& Actions_;
    TSettings& Settings_;
    TProcessIcons& Icons_;
    std::shared_ptr<const TSnapshot> Snapshot_;
    // Whether the CPU column's fitting width is the one for fractions, which Apply keeps in
    // step with the setting.
    bool CpuFractions_ = false;
    // The live rows belong to Snapshot_. Keep the last samples of exits independently,
    // including while this page is hidden or the view is held with Ctrl.
    std::vector<std::shared_ptr<const TProcessRow>> Exited_;
    std::vector<TRow> Rows_;
    TSearchQuery Search_;
    // The user's number format without decimals, and the strings it points to.
    std::wstring DecimalSeparator_, ThousandSeparator_;
    NUMBERFMTW NumberFormat_{};

    // The rows as the list showed them when the row menu opened, in display order, the
    // selection and the current column. The Copy items copy them even when a refresh
    // replaces the rows while the menu is open or an exited row expires.
    struct TMenuRows {
        std::shared_ptr<const TSnapshot> Snapshot;
        std::vector<std::shared_ptr<const TProcessRow>> Exited;
        std::vector<TRow> Rows;
        TSelection Selected;
        std::uint32_t Column = 0;
    };
    TMenuRows MenuRows_;
    bool MenuOpen_ = false;

    Dcl::TContextMenu& Menu_;
    Dcl::TMenuItem& EndTaskItem_;
    Dcl::TMenuItem& EndTreeItem_;
    // Checked while the process runs in Efficiency mode.
    Dcl::TMenuItem& EfficiencyModeItem_;
    Dcl::TMenuItem& PrioritySeparator_;
    Dcl::TMenuItem& PriorityItem_;
    // Realtime, High, Above normal, Normal, Below normal and Low.
    std::array<Dcl::TMenuItem*, 6> PriorityItems_{};
    Dcl::TMenuItem& AffinityItem_;
    Dcl::TMenuItem& BeforeCopy_;
    Dcl::TMenuItem& CopyItem_;
    Dcl::TMenuItem& CopyCurrentItem_;
    Dcl::TMenuItem& CopySelectedItem_;
    Dcl::TMenuItem& CopyAllItem_;
    Dcl::TMenuItem& CopySeparator_;
    // An item per column, indexed by TDetailsColumn and visible while its column shows.
    std::array<Dcl::TMenuItem*, DetailsColumnCount> CopyColumnItems_{};
    Dcl::TMenuItem& AfterCopy_;
    Dcl::TMenuItem& WaitChainItem_;
    // Shown only when a postmortem debugger is set.
    Dcl::TMenuItem& DebugItem_;
    Dcl::TMenuItem& UacVirtualizationItem_;
    // Hidden for System, which shows the live kernel memory dumps instead.
    Dcl::TMenuItem& DumpItem_;
    Dcl::TMenuItem& LiveDumpItem_;
    Dcl::TMenuItem& FileSeparator_;
    Dcl::TMenuItem& OpenLocationItem_;
    Dcl::TMenuItem& SearchItem_;
    Dcl::TMenuItem& PropertiesItem_;
    Dcl::TMenuItem& GoToServicesItem_;
};

} // namespace TaskMambler
