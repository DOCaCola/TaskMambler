#pragma once
#include "app/page_views.hpp"
#include "model/ui_text.hpp"
#include "controls/painting.hpp"
#include "controls/resource_table.hpp"
#include <dcl/windows_menus.hpp>
#include <memory>
#include <vector>

namespace TaskMambler {

// The compact view: the running apps by name, without header, groups or resource columns. A row
// is an app entry of the Processes page. Enter and double-click switch to the app, Delete and the
// command button end it.
class TCompactView final : public Dcl::TPanel, public TPageView, private IRowProvider {
public:
    TCompactView(Dcl::TConstructionKey Key, const TPageContext& Context);

    void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) override;
    // The compact view has no Copy.
    bool CanCopy() const override { return false; }
    std::wstring CopyText() const override;
    void SetGraphRendering(Dcl::TTrendRendering) override {}
    // End task for the selected app.
    std::vector<TPageCommand> Commands() const override
    {
        return {{UiText(IDS_END_TASK), UiText(IDS_HINT_END_TASK), Glyphs::EndTask, Table_.Selected().has_value()}};
    }
    void RunCommand(std::size_t) override { EndTask(); }
    bool HasExpandableRows() const override { return false; }
    void SetAllExpanded(bool Expanded) override;
    // Moves the keyboard focus to the list when the view opens.
    void FocusView() override;
    // The table asks for its rows' icons while it paints them.
    void IconsChanged() override { Table_.CellsChanged(); }

protected:
    // Takes the page color of the color mode in effect.
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;

private:
    void EndTask();
    std::size_t RowCount() const override { return Rows_.size(); }
    TRowKind RowKind(std::size_t) const override { return TRowKind::Item; }
    int Depth(std::size_t) const override { return 0; }
    bool Expandable(std::size_t) const override { return false; }
    bool Expanded(std::size_t) const override { return false; }
    std::uint64_t Key(std::size_t Row) const override;
    void FormatGroup(std::size_t Row, TShortText& Text) const override;
    void FormatCell(std::size_t Row, std::uint32_t Column, TCellText& Cell) const override;
    bool FormatTotal(std::uint32_t, TCellText&) const override { return false; }
    std::optional<std::uint32_t> ContendedColumn() const override { return std::nullopt; }
    void SetExpanded(std::size_t Row, bool Expanded) override;
    Dcl::TContextMenu* RowMenu(std::size_t) override { return &Menu_; }

    const TProcessTree::TEntry& EntryOfRow(std::size_t Row) const { return Tree_.Entries()[Rows_[Row]]; }
    const TProcessRow& RootOfRow(std::size_t Row) const { return (*Snapshot_->Processes)[EntryOfRow(Row).Root]; }
    // The window that Switch to activates: the selected app's first window, if it has one
    // that Windows knows.
    HWND SelectedWindow() const;
    void SwitchToSelected();

    void SelectionChanged(Dcl::TComponent& Sender);
    void Activated(Dcl::TComponent& Sender);
    void DeletePressed(Dcl::TComponent& Sender);
    void MenuOpening(Dcl::TComponent& Sender);
    void SwitchToClicked(Dcl::TComponent& Sender);
    void EndTaskClicked(Dcl::TComponent& Sender);
    void OpenLocationClicked(Dcl::TComponent& Sender);
    void SearchClicked(Dcl::TComponent& Sender);
    void PropertiesClicked(Dcl::TComponent& Sender);

    IPageHost& Host_;
    ITaskActions& Actions_;
    const TMonitorModel& Model_;
    TProcessIcons& Icons_;
    TPaintStyle Style_;
    std::shared_ptr<const TSnapshot> Snapshot_;
    TProcessTree Tree_;
    // The entries of the shown apps, sorted by name.
    std::vector<std::size_t> Rows_;

    TResourceTable& Table_;
    Dcl::TContextMenu& Menu_;
    // In menu order, which is their initialization order.
    Dcl::TMenuItem& SwitchToItem_;
    Dcl::TMenuItem& EndTaskItem_;
    Dcl::TMenuItem& RunNewTaskItem_;
    Dcl::TMenuItem& AlwaysOnTopItem_;
    Dcl::TMenuItem& FileSeparator_;
    Dcl::TMenuItem& LocationItem_;
    Dcl::TMenuItem& SearchItem_;
    Dcl::TMenuItem& PropertiesItem_;
};

} // namespace TaskMambler
