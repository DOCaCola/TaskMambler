#pragma once
#include "app/page_views.hpp"
#include "controls/resource_table.hpp"
#include <dcl/windows_data_grid.hpp>
#include <dcl/windows_menus.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace TaskMambler {

class TListPage;
class TListRowSource;

// The page's grid, which fits the page's columns when its size changes, takes the page's
// colors and reports Delete to the page.
class TFittingGrid final : public Dcl::TDataGrid {
public:
    TFittingGrid(Dcl::TConstructionKey Key, TListPage& Page) : TDataGrid(Key), Page_(Page) {}
    using TControl::RefreshHint;
    using TControl::SetBackgroundColor;
    using TControl::SetTextColor;
    using TWinControl::GetOnKeyDown;
    std::optional<Dcl::TControlHint> GetHintAt(Dcl::TPixelPoint Point) const override;

protected:
    void Resize(Dcl::TPixelSize ClientSize) override;
    bool Input(const Dcl::TCustomInput& Value) override;
    bool NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result) override;

private:
    std::optional<Dcl::TControlHint> NameHintAt(Dcl::TPixelPoint Point) const;
    TListPage& Page_;
};

// How the column fitter sizes a column of a list page, by the column's fitting width in logical
// pixels. The special widths below have their own rules. Any other width is fixed.

// The column takes the width left over by the other columns, at least half of
// FlexibleWidth.
constexpr int FillWidth = 0;
// The column is FlexibleWidth wide while the list has room and gives up to half of it
// before the fill columns shrink below it.
constexpr int FlexibleWidth = 100;
// The column is ShrinkableWidth wide and gives up to a quarter of it when the other
// columns leave too little room.
constexpr int ShrinkableWidth = 180;

// How the cells of a list page's column look.
struct TListColumnSpec {
    std::wstring_view Caption;
    Dcl::THeaderAlignment Alignment;
    // Numeric columns sort in descending order on their first click.
    bool Numeric;
    // The column's width for the column fitter, as described at FillWidth.
    int FitWidth;
    // The description of the column, shown when the pointer rests on its heading.
    std::wstring_view Hint = {};
    // The column's index in the page's column groups, which Select columns lists.
    int Group = 0;
    // What Select columns says about a column whose heading has no hint.
    std::wstring_view About = {};
};

// A list page's column layout and sort order with the columns' catalogue IDs.
struct TListLayout {
    std::vector<TColumnLayout<std::uint32_t>> Columns;
    std::uint32_t SortColumn;
    bool SortDescending;
};

template <class TColumn>
TListLayout ToListLayout(const TTableSettings<TColumn>& Settings)
{
    TListLayout Layout{{}, static_cast<std::uint32_t>(Settings.SortColumn), Settings.SortDescending};
    for (const auto& Column : Settings.Columns)
        Layout.Columns.push_back({static_cast<std::uint32_t>(Column.Column), Column.Width, Column.Visible});
    return Layout;
}

template <class TColumn>
TTableSettings<TColumn> FromListLayout(const TListLayout& Layout)
{
    TTableSettings<TColumn> Settings{{}, static_cast<TColumn>(Layout.SortColumn), Layout.SortDescending};
    for (const auto& Column : Layout.Columns)
        Settings.Columns.push_back({static_cast<TColumn>(Column.Column), Column.Width, Column.Visible});
    return Settings;
}

// A page with a virtual data grid in the place of the list view on its Details and Services
// pages: 7 px below the tabs, framed by a line in the shadow color above and below, with small
// icons in the Name cells, label tips and a sortable header whose columns the user can resize,
// reorder, hide and select. The Name column stays first and in view when the list scrolls
// sideways. The page keeps the selected and focused rows by key when the rows change. Copy copies
// the visible column headers and the selected rows' cells, separated by tabs. While FitColumns is
// set, the page fits its columns to the list's width when the list changes size, the user
// reorders columns or hides and shows them. The user turns fitting off for both pages by
// finishing a drag of a column divider.
class TListPage : public Dcl::TPanel, public TPageView {
public:
    bool CanCopy() const override { return !Grid_.GetSelectedRows().empty(); }
    std::wstring CopyText() const override;
    void SetGraphRendering(Dcl::TTrendRendering) override {}
    bool HasExpandableRows() const override { return false; }
    void SetAllExpanded(bool Expanded) override;
    // The application focuses the page's list.
    void FocusView() override { ::SetFocus(Grid_.GetHandle()); }
    void IconsChanged() override { RedrawChangedRows(); }

protected:
    // Name is the page name, which the list carries as its accessible name as the do. Select
    // columns lists the columns in the groups, by their captions, and resets them to the visible
    // columns of Defaults.
    TListPage(Dcl::TConstructionKey Key, IPageHost& Host, std::wstring_view Name, std::span<const TListColumnSpec> Specs,
              std::span<const std::wstring_view> ColumnGroups, TListLayout Layout, const TListLayout& Defaults,
              bool& FitColumns);

    // Takes the page colors of the color mode in effect for the page and its list.
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;

    virtual int RowCount() const = 0;
    virtual std::uint64_t RowKey(int Row) const = 0;
    // Empty keeps the grid's normal clipped-label tip.
    virtual std::wstring NameHint(int) const { return {}; }
    enum class TRowAppearance { Normal, New, Exited };
    virtual TRowAppearance RowAppearance(int) const { return TRowAppearance::Normal; }
    void SetRowStyling(bool Active);
    // Text is empty when called and keeps its buffer between calls.
    virtual void FormatCell(int Row, std::uint32_t Column, std::wstring& Text) const = 0;
    // The grid borrows one image list for the page's lifetime. Reading a Name cell
    // returns an index without copying the icon or changing the list during paint.
    void SetRowImages(HIMAGELIST Images) { Grid_.SetNativeImages(Images); }
    virtual TListIcon RowIcon(int Row) const = 0;
    // Orders the rows by Layout().
    virtual void Sort() = 0;
    // The user changed the layout. The page stores it in its settings.
    virtual void StoreLayout() = 0;
    // The user pressed Delete in the list. Does nothing unless the page overrides it.
    virtual void DeletePressed() {}
    // Whether the row menu opens for the current selection. Always unless the page overrides it.
    virtual bool RowMenuAvailable() const { return true; }
    // Whether Select columns lists the column. The application leaves out columns the hardware
    // lacks.
    virtual bool ColumnAvailable(std::uint32_t) const { return true; }
    // Whether a refresh or sort brings the row the user selected into view when it moved ahead of
    // a row that preceded it, as the Details list does. No unless the page overrides it.
    virtual bool FollowsFocusedRow() const { return false; }
    // Whether the followed row keeps its place in the view while the rows before it come,
    // go or change places, as long as it shows. No unless the page overrides it.
    virtual bool KeepsFollowedRowInPlace() const { return false; }

    // The keys of the selected and focused rows.
    struct TSelectionKeys {
        std::vector<std::uint64_t> Selected; // Sorted by key for refresh lookups.
        std::optional<std::uint64_t> Focused;
    };
    // Reads the keys while the page still holds the rows the list shows, that is before the
    // page replaces them.
    TSelectionKeys SelectionKeys() const;
    // Orders the rows again and shows them, selecting and focusing the rows with the keys.
    void RowsChanged(const TSelectionKeys& Keep);
    // Selects the rows with the given keys, focuses the first of them and shows it.
    void SelectKeys(std::span<const std::uint64_t> Keys);
    std::vector<int> SelectedRows() const { return Grid_.GetSelectedRows(); }
    const TListLayout& Layout() const { return Layout_; }
    // Gives the column another fitting width and fits the columns again while fitting is on.
    void SetFitWidth(std::uint32_t Column, int Width);
    // The menu of the rows, which opens when RowMenuAvailable allows it.
    void SetRowMenu(Dcl::TContextMenu& Menu);
    HWND OwnerWindow() const { return GetAncestor(GetHandle(), GA_ROOT); }
    // The catalogue IDs of the shown columns, in display order.
    std::span<const std::uint32_t> ShownColumns() const { return Shown_; }
    // The catalogue ID of the column of the list's current cell, the one the user last
    // clicked or moved to with Left and Right.
    std::uint32_t CurrentColumn() const { return Shown_[static_cast<std::size_t>(Grid_.GetCurrentCell().Col)]; }
    // The captions of the shown columns and, below them, a line per row with the row's
    // cells, separated by tabs, as Copy copies them. Format(Row, Column, Text) formats a
    // cell into an empty Text.
    template <class TRows, class TFormat>
    std::wstring TableText(const TRows& Rows, TFormat Format) const
    {
        std::wstring Text;
        for (const auto Id : Shown_) {
            if (!Text.empty()) Text += L'\t';
            Text += Specs_[Id].Caption;
        }
        std::wstring Cell;
        for (const auto& Row : Rows) {
            Text += L"\r\n";
            for (std::size_t Index = 0; Index < Shown_.size(); ++Index) {
                if (Index > 0) Text += L'\t';
                Cell.clear();
                Format(Row, Shown_[Index], Cell);
                Text += Cell;
            }
        }
        return Text;
    }

    IPageHost& Host_;

private:
    friend class TFittingGrid;
    friend class TListRowSource;

    // What a visible row shows: a hash of each shown column's text, in display order, and
    // the image of the Name cell.
    struct TDisplayedRow {
        int Row = -1;
        std::vector<std::size_t> Cells;
        TListIcon Image;
        TRowAppearance Appearance = TRowAppearance::Normal;
    };

    // Gives the page and its grid the page colors.
    void ApplyPageColors();
    // Shows the visible columns of the layout with their widths and the sort indicator, and
    // searches typed text in the Name column.
    void ShowColumns();
    // Shows the columns in the order, hides the other columns Select columns offers and
    // fits the columns.
    void ShowColumnsInOrder(std::span<const std::uint32_t> Order);
    // Sets the widths of the shown columns from their fitting widths and the page's width
    // while fitting is on, and stores them in the layout.
    void FitColumns();
    // Repaints the visible cells whose text or image differs from what they show.
    void RedrawChangedRows();
    // The user selected rows. The list follows the focused row while it is selected.
    void TrackUserSelection();
    // Whether no part of the row shows between the header and the bottom of the list.
    bool RowOutOfView(int Row) const;
    // Whether a row that preceded the row with the key in Order_ follows it at NewRow of
    // Order.
    bool PassedEarlierRow(std::uint64_t Key, int NewRow, std::span<const std::uint64_t> Order) const;
    // Stores the row's current text and image as what it shows and repaints the cells that
    // show something else.
    void UpdateDisplayedRow(int Row);
    void StyleCell(Dcl::TComponent& Sender, Dcl::TDataGridCellStyle& Style);
    // Attaches the row menu to the list while RowMenuAvailable allows it.
    void UpdateRowMenu();
    // The source field of the Name cells' images. The columns' fields are their catalogue IDs.
    int ImageField() const { return static_cast<int>(Specs_.size()); }
    // A cell's text, or the image index of a row's Name cell for ImageField.
    void CellValue(int Row, int Field, Dcl::TDataGridValue& Value);
    void KeyDown(Dcl::TComponent& Sender, Dcl::TKeyEventArgs& Args);
    // Sorts the page's rows in place of the grid's own sorting.
    void ColumnClicked(Dcl::TComponent& Sender, int Column, bool& Handled);
    // Opens the column menu at the pointer, or below the focused header item for the keyboard.
    void ColumnRightClicked(Dcl::TComponent& Sender, int Column, Dcl::TPixelPoint ScreenPoint);
    void ColumnMoved(Dcl::TComponent& Sender, const Dcl::TGridMovedArgs& Args);
    void ColumnResized(Dcl::TComponent& Sender, int Column, int Width);
    void SelectionChanged(Dcl::TComponent& Sender);
    void Scrolled(Dcl::TComponent& Sender, Dcl::TDataGridScrollMode Axes);
    void HideColumnClicked(Dcl::TComponent& Sender);
    void SelectColumnsClicked(Dcl::TComponent& Sender);

    std::vector<TListColumnSpec> Specs_;
    std::vector<std::wstring_view> ColumnGroups_;
    TListLayout Layout_;
    // The columns Reset to defaults shows, in display order.
    std::vector<std::uint32_t> DefaultColumns_;
    // The settings' switch for fitting the columns, shared with the other list page.
    bool& FitEnabled_;
    // The catalogue IDs of the shown columns, in display order.
    std::vector<std::uint32_t> Shown_;
    // A row's key stays the same when its display index changes. Only RedrawChangedRows
    // updates the cache, since accessibility clients and tips also read cells without painting.
    std::unordered_map<std::uint64_t, TDisplayedRow> Displayed_;
    std::vector<Dcl::TGridCoord> ChangedCells_;
    // The keys of the rows the grid shows, in display order.
    std::vector<std::uint64_t> Order_;
    // The key of the row the list follows: the focused row while the user selected it, until
    // the user scrolls it out of view. Only selecting it again follows it again.
    std::optional<std::uint64_t> Followed_;
    TFittingGrid& Grid_;
    // The page's rows as the grid's source. The grid takes it when the page first has rows,
    // since it reads the row count from it at once.
    std::shared_ptr<TListRowSource> Source_;
    Dcl::TContextMenu* RowMenu_ = nullptr;
    Dcl::TContextMenu& HeaderMenu_;
    Dcl::TMenuItem& HideColumnItem_;
    // The column the header menu opened on.
    int MenuColumn_ = 0;
    mutable std::wstring Cell_;
};

} // namespace TaskMambler
