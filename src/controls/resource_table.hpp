#pragma once
#include "controls/bitmap_surface.hpp"
#include "controls/painting.hpp"
#include "model/format.hpp"
#include <dcl/accessibility.hpp>
#include <dcl/windows_custom.hpp>
#include <dcl/windows_menus.hpp>
#include <dcl/windows_scrolling.hpp>
#include <commctrl.h>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace TaskMambler {

enum class TRowKind { Group, Item };
enum class TCellAlignment { Left, Right };
// A tree table has a header with sortable, resizable columns and expandable rows. Its header
// shows each column's system total above the label, as on the Processes and Users pages, or only
// the labels, as on its Startup and App history pages. A list has one column as wide as the table
// and no header, as the compact view.
enum class TTableKind { TotalsTree, CaptionsTree, List };

class TResourceTablePeer;

// An icon of an image list, drawn at the list's size. A null list is no icon.
struct TListIcon {
    HIMAGELIST List = nullptr;
    int Index = -1;
    // A recycled slot can show a different picture at the same index.
    std::uint64_t Generation = 0;
    bool operator==(const TListIcon&) const = default;
};

// A symbol at the right of a cell, as the Efficiency mode leaf in the Status column.
// Accessibility clients see it as its own element after the cell, with its description, which is
// also its tooltip over the symbol's box. A mark without a description has no tooltip.
struct TCellMark {
    wchar_t Glyph;       // a character of Segoe Fluent Icons
    wchar_t LegacyGlyph; // the character of Segoe MDL2 Assets that stands in on Windows 10
    // The colors the application sets in its light and dark themes.
    COLORREF Color, DarkColor;
    std::wstring_view Name, Description;
    // Draws the mark in COLOR_HIGHLIGHTTEXT in a selected row in high contrast, as the Isolation
    // icon. Other marks keep their color in every row state.
    bool HighlightWhenSelected = false;
};

// The text of one cell, formatted by the row provider while the table paints.
struct TCellText {
    TShortText Text;
    // The heat of a heat column's cell.
    std::optional<THeat> Heat;
    // The icon of the tree column's cell. The row provider keeps its image list.
    TListIcon Icon;
    // The cell's mark, if any. The row provider keeps it.
    const TCellMark* Mark = nullptr;
    // The cell's explanation, its tooltip and its help text for accessibility clients, for
    // example on an unmeasured startup impact. Empty for none. The row provider keeps the text.
    std::wstring_view Description;
    // Draws the text in the dimmed style, the body font at weight 300 in COLOR_GRAYTEXT, or
    // #CDCDCD in dark mode, in every row state. High contrast keeps the row's text color.
    bool Dimmed = false;
};

// The rows of a TResourceTable. The table keeps no row data and asks the provider for
// the visible cells whenever it paints.
class IRowProvider {
public:
    virtual std::size_t RowCount() const = 0;
    virtual TRowKind RowKind(std::size_t Row) const = 0;
    // The tree level of an item row. Group rows and top-level items are at level 0.
    virtual int Depth(std::size_t Row) const = 0;
    virtual bool Expandable(std::size_t Row) const = 0;
    virtual bool Expanded(std::size_t Row) const = 0;
    // Identifies a row across refreshes together with its depth.
    virtual std::uint64_t Key(std::size_t Row) const = 0;
    // The caption of a group row, for example "Apps (8)".
    virtual void FormatGroup(std::size_t Row, TShortText& Text) const = 0;
    virtual void FormatCell(std::size_t Row, std::uint32_t Column, TCellText& Cell) const = 0;
    // The system total above the label of a column header, and whether the column has one.
    // A column with a total leaves the text empty while the total is unknown, before the
    // first snapshot, and keeps the header layout of a total.
    virtual bool FormatTotal(std::uint32_t Column, TCellText& Cell) const = 0;
    // The column of the resource whose system total shows contention, if any.
    virtual std::optional<std::uint32_t> ContendedColumn() const = 0;
    // Expands or collapses an expandable row. The provider updates its rows before it returns.
    virtual void SetExpanded(std::size_t Row, bool Expanded) = 0;
    // The context menu of a row, or none. The table selects the row before it asks.
    virtual Dcl::TContextMenu* RowMenu(std::size_t Row) = 0;
    // Accessible item type announced before the row's name, for example "Process". Empty names
    // only the row.
    virtual std::wstring_view RowTypeName(std::size_t) const { return {}; }
    // Writes the name of a row for accessibility clients where it differs from the row's text,
    // because the names omit the child count of its group and app rows. Returns false when the
    // row's caption or tree cell text names it.
    virtual bool FormatAccessibleName(std::size_t, TShortText&) const { return false; }

protected:
    ~IRowProvider() = default;
};

// The narrowest a column gets by dragging or fitting its divider, unless it asks for more.
constexpr int MinimumColumnWidth = 40;

struct TTableColumn {
    std::uint32_t Id;
    std::wstring_view Caption;
    int Width;
    bool Visible;
    TCellAlignment Alignment;
    bool Heat;            // fills the cells from the heat palette
    bool Tree;            // holds the expanders and the tree indentation
    bool CanHide;         // listed in the column menu of the header
    bool DescendingFirst; // the first click on the header sorts in descending order
    // What the column shows, the tooltip of its header and the header's help text for
    // accessibility clients. Empty for none.
    std::wstring_view Description;
    // The column's cells can have a mark (TCellText::Mark).
    bool Marked = false;
    // The narrowest the column gets by dragging or fitting its divider.
    int MinWidth = MinimumColumnWidth;
};

// A virtual table with a fixed two-line header, group rows, an expandable tree and heat map
// cells, drawn with the metrics and theme parts. Selection is a row key, so it follows its row
// across refreshes. In the List kind the table shows its one column without header across its
// whole width. The tree column comes first and stays there. Users move the other columns by
// dragging their headers.
class TResourceTable final : public Dcl::TCustomControl {
public:
    static constexpr std::size_t MaximumColumns = 24;

    TResourceTable(Dcl::TConstructionKey Key, TPaintStyle& Style, IRowProvider& Provider, TTableKind Kind,
                   std::vector<TTableColumn> Columns, std::uint32_t SortColumn, bool SortDescending);

    // The columns in display order with their current widths and visibility.
    const std::vector<TTableColumn>& Columns() const { return Columns_; }
    // The header's menu, which lists the columns that can be hidden, checked while they show.
    // Pages may add items of their own after them.
    Dcl::TContextMenu& ColumnMenu() noexcept { return ColumnMenu_; }
    // The column menu's item of a column that can be hidden. Pages hide the items of columns the
    // hardware lacks, such as NPU columns without an NPU.
    Dcl::TMenuItem& ColumnItem(std::uint32_t Column) const;
    std::uint32_t SortColumn() const { return SortColumn_; }
    bool SortDescending() const { return SortDescending_; }
    // Changes the sort indicator, for a sort order chosen outside the header.
    void SetSort(std::uint32_t Column, bool Descending);
    // The text the table shows while it has no rows.
    void SetEmptyText(std::wstring_view Text);

    // Reads the rows again after the provider changed them and maps the selection to its
    // row. It repaints the rows that moved or changed and the cells whose content changed.
    // A selected row that is gone clears the selection and raises OnSelect.
    void RowsChanged();
    // Repaints the cells whose content the provider changed while its rows stayed, as when
    // their icons arrive. A cell's icon must change its image list slot to look different.
    void CellsChanged();
    std::optional<std::size_t> Selected() const { return Selected_; }

    // Raised after the selection changed.
    Dcl::TEvent<>& GetOnSelect() noexcept { return OnSelect_; }
    // Raised after a header click changed the sort column or direction.
    Dcl::TEvent<>& GetOnSort() noexcept { return OnSort_; }
    // Raised after the user resized, moved, hid or showed a column.
    Dcl::TEvent<>& GetOnColumnsChange() noexcept { return OnColumnsChange_; }
    // Raised when the user presses Delete.
    Dcl::TEvent<>& GetOnDelete() noexcept { return OnDelete_; }
    // Raised when the user presses Enter on the selected row, or double-clicks a row of a list.
    Dcl::TEvent<>& GetOnActivate() noexcept { return OnActivate_; }

protected:
    ~TResourceTable() noexcept override = default;
    void Paint(HDC Dc, const RECT& UpdateRect) override;
    bool Input(const Dcl::TCustomInput& Value) override;
    bool NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result) override;
    void Resize(Dcl::TPixelSize ClientSize) override;
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;
    UINT GetDialogCode() const override;
    HCURSOR GetClientCursor() const override;
    // A column header's description, a cell's description or a cell mark's description.
    std::optional<Dcl::TControlHint> GetHintAt(Dcl::TPixelPoint ClientPoint) const override;
    std::unique_ptr<Dcl::TAccessiblePeer> CreateAccessibilityPeer() override;

private:
    friend class TResourceTablePeer;

    // A header position: the column under the pointer and whether it is on the column's
    // right edge, where dragging resizes the column.
    struct THeaderHit {
        std::size_t Column;
        bool Edge;
    };
    // The rows drawn as selected: the selected row, and with an expanded top-level row
    // its children too, which share one selection rectangle.
    struct TRowRange {
        std::size_t First, Last;
        bool Contains(std::size_t Row) const { return Row >= First && Row <= Last; }
    };
    // A visible column with its left and right client edges.
    struct TColumnSpan {
        std::size_t Column;
        int Left, Right;
    };
    // A visible row as the window shows it or will show it with its pending paint: where it
    // lies, a digest of the row and its state, and a digest of each visible column's cell.
    struct TShownRow {
        RECT Bounds;
        std::uint64_t Row;
        std::array<std::uint64_t, MaximumColumns> Cells;
    };
    // A header drag that moves a column: the column's position in Columns_, the pointer's
    // distance from the column's left edge when the drag began and the pointer's client x.
    struct TColumnDrag {
        std::size_t Column;
        int GrabOffset, PointerX;
    };

    Dcl::TDpi Dpi() const { return GetWindowDpi().value(); }
    int Scale(int Logical) const { return ScaleLength(Logical, Dpi()); }
    // The number of rows the table laid out in the last RowsChanged.
    std::size_t RowCount() const { return RowTops_.size() - 1; }
    int RowHeight(std::size_t Row) const;
    RECT ClientRect() const;
    // The height of the header cells without the divider below them, in logical units.
    int HeaderCells() const;
    int HeaderHeight() const;
    // The area that shows the rows: the client area below the header without the scroll bars.
    RECT RowsViewport() const;
    int ContentWidth() const;
    int ColumnWidth(const TTableColumn& Column) const;
    int ContentHeight() const;
    int RowTop(std::size_t Row) const;
    // The first row at or below a client y coordinate. RowCount when there is none.
    std::size_t RowIndexAt(int ClientY) const;
    std::optional<std::size_t> RowAt(Dcl::TPixelPoint Point) const;
    // The item row under a client point. Group headers take no hot state, as they take no
    // selection.
    std::optional<std::size_t> HotRowAt(Dcl::TPixelPoint Point) const;
    // A row from the left edge of the first column to the right edge of the last one.
    int RowsWidth() const;
    RECT RowBounds(std::size_t Row) const;
    // The header of a column, given by its position in Columns_, in client pixels.
    RECT HeaderItemBounds(std::size_t Column) const;
    std::optional<THeaderHit> HeaderAt(Dcl::TPixelPoint Point) const;
    // The visible column at a client x coordinate.
    std::optional<TColumnSpan> ColumnAt(int ClientX) const;
    // The visible columns in the order the header shows them. During a column drag the
    // dragged column is at the place where it would drop.
    std::vector<std::size_t> HeaderOrder() const;
    // The header of the dragged column, which follows the pointer.
    RECT DraggedHeaderBounds() const;
    int TreeColumnLeft() const;
    std::uint32_t TreeColumnId() const;
    // The expander of a top-level row, where ColumnLeft is the client x of the tree column.
    RECT GlyphBounds(int ColumnLeft, const RECT& RowBounds) const;
    // The box of a cell's mark at the right end of the cell's content, which ends at
    // ContentRight, as high as the row.
    RECT MarkBounds(int ContentRight, const RECT& RowBounds) const;
    // Whether a column's cells keep their right pixel for a separator: heat cells and the
    // cell before a block of heat cells. Column is the position in the table's columns.
    bool SeparatedRight(std::size_t Column) const;
    bool OnGlyph(std::size_t Row, Dcl::TPixelPoint Point) const;
    std::optional<TRowRange> SelectedRange() const;

    void SelectByUser(std::size_t Row);
    // Selects a row and scrolls it into view without ending a type-ahead search.
    void SelectRow(std::size_t Row);
    // Makes the provider's menu of the row the context menu, or none without a row.
    void UseRowMenu(std::optional<std::size_t> Row);
    void MoveSelection(std::ptrdiff_t Rows);
    void SelectParent(std::size_t Row);
    void SetExpanded(std::size_t Row, bool Expanded);
    void SortBy(std::size_t Column);
    // Sizes a column to the cells of the item rows the table shows, after a double click on the
    // column's divider.
    void FitColumn(std::size_t Column);
    // Searches the top-level item rows for the typed text.
    void JumpToTyped(wchar_t Character);
    // The first top-level item row after the given row whose name starts with the typed
    // text, or from the first row without one. The given row itself counts for longer text.
    std::optional<std::size_t> FindTyped(std::optional<std::size_t> After) const;
    void EnsureVisible(std::size_t Row);
    // Scrolls horizontally until the column's header lies in the viewport.
    void EnsureColumnVisible(std::size_t Column);
    // Moves the keyboard focus within the table between the rows and the header.
    void SetHeaderKeyFocus(bool Header);
    void FocusHeaderColumn(std::size_t Column);
    // Handles a key while the header has the keyboard focus. False for keys it leaves alone.
    bool HeaderKey(UINT Key);
    // Scrolls to a position, clamped to the content, and moves the scroll bars there.
    void ScrollTo(int X, int Y);
    // Shows the content from a position the scroll bars already have.
    void Scrolled(int X, int Y);
    // Sets the thickness of the scroll bars from the system metrics.
    void SizeScrollBars();
    void UpdateScrollBars();
    void BarScrolled(Dcl::TComponent& Sender, Dcl::TScrollBarScrollArgs& Args);
    void InvalidateRow(std::optional<std::size_t> Row);
    void InvalidateSelection();
    void InvalidateHeader();
    // What a cell shows. A group row's tree cell holds the group's caption.
    TCellText CellContent(std::size_t Row, const TTableColumn& Column) const;
    std::uint64_t RowDigest(std::size_t Row, const std::optional<TRowRange>& Selection) const;
    // Invalidates the header totals, rows and cells that differ from what the window shows,
    // and remembers what it will show.
    void InvalidateChanges();
    // Tells the accessibility peer, if there is one, what changed.
    void Announce(Dcl::TAccessibleChangeKind Kind);
    void TrackLeave();
    void EndHeaderInteraction();
    // Moves the dragged column to the place the header shows for it and ends the drag.
    void DropColumn();
    void ColumnMenuClicked(Dcl::TComponent& Sender);

    void PaintHeader(HDC Dc, const RECT& Client, Dcl::TDpi Dpi);
    // Paints the header of a column in Item. The dragged column's header has its background
    // painted already and no separator.
    void PaintHeaderItem(HDC Dc, std::size_t Index, const RECT& Item, Dcl::TDpi Dpi, bool Hot, bool Dragged);
    // Paints the cells of a row that lie in Area, with Clipped only those in the DC's clipping
    // region.
    void PaintRow(HDC Dc, std::size_t Row, const RECT& Bounds, const RECT& Area, bool Clipped, Dcl::TDpi Dpi,
                  bool Focused, const std::optional<TRowRange>& Selection);
    // Draws Color over Bounds with the given opacity from 0 to 255.
    void Blend(HDC Dc, const RECT& Bounds, COLORREF Color, BYTE Alpha);
    // The text color of selected rows and of the contended column's header.
    COLORREF SelectedTextColor(Dcl::TDpi Dpi);

    TPaintStyle& Style_;
    IRowProvider& Provider_;
    TTableKind Kind_;
    std::vector<TTableColumn> Columns_;
    std::uint32_t SortColumn_;
    bool SortDescending_;
    std::wstring EmptyText_;
    TThemeData ListTheme_{L"Explorer::ListView", L"DarkMode_Explorer::ListView"};
    TThemeData TreeTheme_{L"Explorer::TreeView", L"DarkMode_Explorer::TreeView"};
    // The application takes the text color of selected rows and the contended header from here.
    TThemeData ItemsTheme_{L"ItemsView::ListView", L"DarkMode_ItemsView::ListView"};
    // A one-pixel bitmap that Blend stretches over a cell.
    std::optional<TBitmapSurface> BlendSurface_;
    // The top of every row in logical units below the header, plus the end of the last row.
    std::vector<int> RowTops_{0};
    // The visible rows from the top of the viewport and the digest of the header's totals,
    // as the window shows them or will show them with its pending paint.
    std::vector<TShownRow> Shown_;
    std::optional<std::uint64_t> ShownHeader_;
    // A digest of the visible columns' positions and the contended column for Shown_.
    std::optional<std::uint64_t> ShownLayout_;
    // Set while the table has no rows and shows its empty text.
    bool ShowsEmptyText_ = false;
    std::optional<std::size_t> Selected_;
    // The Tab moves the keyboard focus from the rows to the column headers and Shift+Tab back.
    // While HeaderKeyFocus_ is set the header of KeyColumn_, a position in Columns_, has it and
    // shows its hot background, as the keyfocused style.
    bool HeaderKeyFocus_ = false;
    std::size_t KeyColumn_ = 0;
    std::uint64_t SelectedKey_ = 0;
    int SelectedDepth_ = 0;
    std::optional<std::size_t> HotRow_;
    bool HotGlyph_ = false;
    std::optional<std::size_t> HotColumn_, PressedColumn_, ResizedColumn_;
    bool OnColumnEdge_ = false;
    int ResizeStartX_ = 0, ResizeStartWidth_ = 0;
    // Where the pointer pressed the header of PressedColumn_.
    Dcl::TPixelPoint PressPoint_{};
    std::optional<TColumnDrag> Dragged_;
    bool TrackingLeave_ = false;
    int ScrollX_ = 0, ScrollY_ = 0; // device pixels
    std::wstring Typed_;
    // The tick count of the last typed character, 0 when no search is going on.
    std::uint64_t TypedTime_ = 0;
    Dcl::TContextMenu& ColumnMenu_;
    // The scroll bars lie beside the rows: the vertical bar below the header and the horizontal
    // bar under the rows, with a blank corner between them.
    Dcl::TScrollBar& VerticalBar_;
    Dcl::TScrollBar& HorizontalBar_;
    // The items of the column menu with the IDs of their columns.
    std::vector<std::pair<Dcl::TMenuItem*, std::uint32_t>> ColumnItems_;
    Dcl::TEvent<> OnSelect_, OnSort_, OnColumnsChange_, OnDelete_, OnActivate_;
    // The accessibility peer while UI Automation or Active Accessibility has one.
    TResourceTablePeer* Peer_ = nullptr;
};

} // namespace TaskMambler
