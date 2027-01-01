#include "controls/resource_table.hpp"
#include "controls/resource_table_peer.hpp"
#include "controls/palette.hpp"
#include <vssym32.h>
#include <algorithm>
#include <array>
#include <functional>
#include <stdexcept>
#include <system_error>

namespace TaskMambler {
namespace {

// Metrics in logical units, taken from the Processes layout. The header cells are followed by a
// one-pixel divider in the shadow color. A header with totals is taller than one with only
// labels.
constexpr int TotalsHeaderCells = 43, CaptionsHeaderCells = 29, HeaderDivider = 1;
constexpr int GroupHeight = 38, TopItemHeight = 28, ChildItemHeight = 22;
// The text padding of a cell. The text lies a further TextOverhang in from the sides.
constexpr int CellLeft = 4, CellTop = 2, CellRight = 4, CellBottom = 3;
// The tree column holds the expander of a top-level row, then an icon block and the text.
// Each tree level moves the icon block and the text right by one icon width.
constexpr int GlyphLeft = 4, GlyphTop = 5, GlyphSize = 16;
constexpr int IconLeft = 28, IconSize = 16;
// A cell's mark lies in a box at the right of the cell. The box is 32 px wide and keeps 8 px free
// at its right. The text of a marked cell is as wide as the cell less 48 px, or the whole cell
// when that leaves nothing.
constexpr int MarkWidth = 32, MarkPadding = 8, MarkedTextReserve = 48;
// A list has no expanders, so its icons start near the left edge.
constexpr int ListIconLeft = 7;
// The empty text of a list, centered below the top edge.
constexpr int EmptyTextTop = 10;
// The caption of a group row.
constexpr int GroupLeft = 8, GroupTop = 10, GroupBottom = 7;
// A header cell: the left padding with and without a total, the resizer at the right edge
// with its separator line, the total band at the top and the label line, which ends a
// fixed distance above the divider in both header styles. The texts lie a further
// TextOverhang in, as in the cells.
constexpr int TotalLeft = 7, PlainLeft = 4, Resizer = 5, ResizerTop = 2;
constexpr int TotalBottom = 21, LabelHeight = 15, LabelBottomGap = 4;
// The sort chevron, at the top of its box: in a slot left of the total, or centered above a
// plain label.
constexpr int SortSlot = 17, SortSlotRight = 4, SortTop = 5, PlainSortTop = 2, PlainSortRight = 6;
constexpr wchar_t SortUpGlyph = L'\xE70E', SortDownGlyph = L'\xE70D';
// The opacity of heat fills over the row state.
constexpr BYTE NormalHeatAlpha = 255, HotHeatAlpha = 105, SelectedHeatAlpha = 64;
// The TaskManager theme part of a contended column header, in states 1 (normal) and 2 (hot).
constexpr int ContendedHeaderPart = 43;
// Half the width of the zone around a column's right edge where dragging resizes the column.
constexpr int EdgeGrip = 4;
constexpr int MaximumColumnWidth = 2000;
constexpr int HorizontalLine = 20;
// Typing after this pause in milliseconds starts a new search, and the typed text holds at most
// MaximumTyped characters, as in the type-ahead search.
constexpr std::uint64_t TypingPause = 2000;
constexpr std::size_t MaximumTyped = 255;

UINT TextAlignment(TCellAlignment Alignment)
{
    return Alignment == TCellAlignment::Right ? DT_RIGHT : DT_LEFT;
}

// A digest of what a cell draws. A refresh repaints a cell when its digest changes.
std::uint64_t CellDigest(const TCellText& Cell)
{
    std::uint64_t Digest = std::hash<std::wstring_view>{}(Cell.Text.View());
    const auto Mix = [&Digest](std::uint64_t Value) { Digest = (Digest ^ Value) * 0x100000001B3; };
    Mix(Cell.Heat ? static_cast<std::uint32_t>(Cell.Heat->Level) : 0xFFFF'FFFF);
    Mix(Cell.Heat ? static_cast<std::uint32_t>(Cell.Heat->DarkLevel) : 0xFFFF'FFFF);
    Mix(reinterpret_cast<std::uintptr_t>(Cell.Icon.List));
    Mix(static_cast<std::uint32_t>(Cell.Icon.Index));
    Mix(Cell.Icon.Generation);
    Mix(reinterpret_cast<std::uintptr_t>(Cell.Mark));
    Mix(Cell.Dimmed);
    return Digest;
}

// Whether the DC paints through a region of several rectangles, as after a refresh that
// invalidated single cells.
bool HasComplexClip(HDC Dc)
{
    const auto Region = CreateRectRgn(0, 0, 0, 0);
    RECT Box{};
    const bool Complex = GetClipRgn(Dc, Region) == 1 && GetRgnBox(Region, &Box) == COMPLEXREGION;
    DeleteObject(Region);
    return Complex;
}

// The scroll bars are as thick as the system's scroll bars, whose scroll viewer takes the
// SM_CXVSCROLL and SM_CYHSCROLL metrics for the window's DPI. The metrics at 96 DPI are the
// logical thickness.
int VerticalBarWidth()
{
    return GetSystemMetricsForDpi(SM_CXVSCROLL, USER_DEFAULT_SCREEN_DPI);
}

int HorizontalBarHeight()
{
    return GetSystemMetricsForDpi(SM_CYHSCROLL, USER_DEFAULT_SCREEN_DPI);
}

// Draws one line of text with the font, color and background mode of the DC, vertically
// centered in Bounds. Text that fits takes one measurement and one ExtTextOutW. Only text
// that is too wide goes through DrawTextW, which cuts it with an ellipsis.
void DrawCellText(HDC Dc, const RECT& Bounds, std::wstring_view Text, UINT Alignment)
{
    if (Text.empty() || Bounds.right <= Bounds.left) return;
    const auto Length = static_cast<int>(Text.size());
    SIZE Extent{};
    GetTextExtentPoint32W(Dc, Text.data(), Length, &Extent);
    if (Extent.cx > Bounds.right - Bounds.left) {
        RECT Area = Bounds;
        DrawTextW(Dc, Text.data(), Length, &Area, Alignment | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        return;
    }
    const int X = Alignment == DT_RIGHT ? Bounds.right - Extent.cx : Bounds.left;
    const int Y = (Bounds.top + Bounds.bottom - Extent.cy) / 2;
    ExtTextOutW(Dc, X, Y, ETO_CLIPPED, &Bounds, Text.data(), static_cast<UINT>(Length), nullptr);
}

// A one-pixel line from Bounds.top to Bounds.bottom that changes from Top to Bottom.
void DrawGradientLine(HDC Dc, const RECT& Bounds, COLORREF Top, COLORREF Bottom)
{
    const auto Channel = [](BYTE Value) { return static_cast<COLOR16>(Value << 8); };
    std::array<TRIVERTEX, 2> Vertices{{
        {Bounds.left, Bounds.top, Channel(GetRValue(Top)), Channel(GetGValue(Top)), Channel(GetBValue(Top)), 0},
        {Bounds.right, Bounds.bottom, Channel(GetRValue(Bottom)), Channel(GetGValue(Bottom)),
         Channel(GetBValue(Bottom)), 0},
    }};
    GRADIENT_RECT Rectangle{0, 1};
    GradientFill(Dc, Vertices.data(), static_cast<ULONG>(Vertices.size()), &Rectangle, 1, GRADIENT_FILL_RECT_V);
}

} // namespace

TResourceTable::TResourceTable(Dcl::TConstructionKey Key, TPaintStyle& Style, IRowProvider& Provider, TTableKind Kind,
                               std::vector<TTableColumn> Columns, std::uint32_t SortColumn, bool SortDescending)
    : TCustomControl(Key, Dcl::TCustomPaintStyle::Opaque), Style_(Style), Provider_(Provider), Kind_(Kind), Columns_(std::move(Columns)),
      SortColumn_(SortColumn), SortDescending_(SortDescending), ColumnMenu_(Create<Dcl::TContextMenu>()),
      VerticalBar_(Create<Dcl::TScrollBar>()), HorizontalBar_(Create<Dcl::TScrollBar>()), OnSelect_(*this),
      OnSort_(*this), OnColumnsChange_(*this), OnDelete_(*this), OnActivate_(*this)
{
    if (Columns_.size() > MaximumColumns) throw std::invalid_argument("A resource table has at most 24 columns.");
    if (std::ranges::count_if(Columns_, &TTableColumn::Tree) != 1 || !Columns_.front().Tree)
        throw std::invalid_argument("A resource table needs exactly one tree column, its first.");
    if (Kind_ == TTableKind::List && Columns_.size() != 1)
        throw std::invalid_argument("A list has exactly one column.");
    for (std::size_t Index = 0; Index < Columns_.size(); ++Index) {
        const auto& Column = Columns_[Index];
        if (!Column.CanHide) continue;
        auto& Item = ColumnMenu_.AddItem(Dcl::TMenuItemKind::Command);
        Item.SetCaption(Column.Caption);
        Item.SetChecked(Column.Visible);
        Item.GetOnClick().Bind<&TResourceTable::ColumnMenuClicked>(*this);
        ColumnItems_.emplace_back(&Item, Column.Id);
    }
    VerticalBar_.SetKind(Dcl::TScrollBarKind::Vertical);
    VerticalBar_.SetAlign(Dcl::TAlign::Right);
    VerticalBar_.SetMargins(Dcl::TInsets{0, Kind_ == TTableKind::List ? 0 : HeaderCells() + HeaderDivider, 0, 0});
    HorizontalBar_.SetAlign(Dcl::TAlign::Bottom);
    HorizontalBar_.SetMargins(Dcl::TInsets{});
    SetTabStop(true);
    // The column headers, cell marks and some cells explain themselves in tooltips.
    SetShowHint(true);
    // The rows keep the focus while the user scrolls. A scroll bar that is a tab stop would take
    // the focus when it is clicked.
    for (auto* Bar : {&VerticalBar_, &HorizontalBar_}) {
        Bar->SetAlignWithMargins(true);
        Bar->SetTabStop(false);
        Bar->SetVisible(false);
        Bar->SetParent(this);
        Bar->GetOnScroll().Bind<&TResourceTable::BarScrolled>(*this);
    }
    SizeScrollBars();
}

void TResourceTable::SetSort(std::uint32_t Column, bool Descending)
{
    if (Column == SortColumn_ && Descending == SortDescending_) return;
    SortColumn_ = Column;
    SortDescending_ = Descending;
    if (HandleAllocated()) InvalidateHeader();
    Announce(Dcl::TAccessibleChangeKind::Structure);
}

void TResourceTable::SetEmptyText(std::wstring_view Text)
{
    EmptyText_ = Text;
    if (HandleAllocated()) Invalidate();
}

void TResourceTable::UseRowMenu(std::optional<std::size_t> Row)
{
    auto* Menu = Row ? Provider_.RowMenu(*Row) : nullptr;
    SetContextMenu(Menu ? Dcl::TComponentRef<Dcl::TContextMenu>(*Menu) : Dcl::TComponentRef<Dcl::TContextMenu>{});
}

void TResourceTable::RowsChanged()
{
    const auto Count = Provider_.RowCount();
    RowTops_.resize(Count + 1);
    int Top = 0;
    for (std::size_t Row = 0; Row < Count; ++Row) {
        RowTops_[Row] = Top;
        Top += RowHeight(Row);
    }
    RowTops_[Count] = Top;

    std::optional<std::size_t> Found;
    if (Selected_)
        for (std::size_t Row = 0; Row < Count && !Found; ++Row)
            if (Provider_.Key(Row) == SelectedKey_ && Provider_.Depth(Row) == SelectedDepth_) Found = Row;
    const bool Lost = Selected_ && !Found;
    Selected_ = Found;
    UpdateScrollBars();
    if (HotRow_) {
        // Rows that move under a resting pointer change the hot row, whose rows are elements of
        // their own. The digests repaint the rows whose state changed.
        POINT Pointer{};
        GetCursorPos(&Pointer);
        ScreenToClient(GetHandle(), &Pointer);
        const Dcl::TPixelPoint Point{Pointer.x, Pointer.y};
        HotRow_ = HotRowAt(Point);
        HotGlyph_ = HotRow_ && OnGlyph(*HotRow_, Point);
    }
    InvalidateChanges();
    RefreshHint();
    if (Peer_) Peer_->RowsChanged();
    if (Lost) OnSelect_.Invoke();
}

void TResourceTable::CellsChanged()
{
    InvalidateChanges();
    RefreshHint();
    if (Peer_) Peer_->RowsChanged();
}

TCellText TResourceTable::CellContent(std::size_t Row, const TTableColumn& Column) const
{
    TCellText Cell;
    if (Provider_.RowKind(Row) == TRowKind::Item)
        Provider_.FormatCell(Row, Column.Id, Cell);
    else if (Column.Tree)
        Provider_.FormatGroup(Row, Cell.Text);
    else if (Column.Heat)
        Cell.Heat = GroupHeat;
    return Cell;
}

std::uint64_t TResourceTable::RowDigest(std::size_t Row, const std::optional<TRowRange>& Selection) const
{
    const bool Selected = Selection && Selection->Contains(Row);
    const unsigned State = (Provider_.RowKind(Row) == TRowKind::Group ? 1u : 0u) |
                           (Provider_.Expandable(Row) ? 2u : 0u) | (Provider_.Expanded(Row) ? 4u : 0u) |
                           (Selected ? 8u : 0u) | (Selected && Row == Selection->First ? 16u : 0u) |
                           (Selected && Row == Selection->Last ? 32u : 0u) | (HotRow_ == Row ? 64u : 0u) |
                           (HotRow_ == Row && HotGlyph_ ? 128u : 0u);
    return (Provider_.Key(Row) * 0x100000001B3 ^ static_cast<std::uint64_t>(Provider_.Depth(Row))) * 0x100000001B3 ^
           State;
}

// Each InvalidateRect costs 15 to 35 µs on a loaded machine, so the changed areas are
// collected in one region and invalidated at once.
void TResourceTable::InvalidateChanges()
{
    if (!HandleAllocated()) {
        Shown_.clear();
        ShownHeader_.reset();
        return;
    }
    const auto Viewport = RowsViewport();
    const auto Changed = CreateRectRgn(0, 0, 0, 0);
    const auto Part = CreateRectRgn(0, 0, 0, 0);
    const auto Add = [&](const RECT& Bounds, const RECT& Limit) {
        RECT Visible{};
        if (!IntersectRect(&Visible, &Bounds, &Limit)) return;
        SetRectRgn(Part, Visible.left, Visible.top, Visible.right, Visible.bottom);
        CombineRgn(Changed, Changed, Part, RGN_OR);
    };

    std::array<TColumnSpan, MaximumColumns> Spans{};
    std::size_t SpanCount = 0;
    int Left = -ScrollX_;
    // Where the columns lie and which one is contended decide how every cell looks.
    auto Layout = static_cast<std::uint64_t>(Provider_.ContendedColumn().value_or(0xFFFF'FFFF));
    for (std::size_t Index = 0; Index < Columns_.size(); ++Index) {
        if (!Columns_[Index].Visible) continue;
        const int Right = Left + ColumnWidth(Columns_[Index]);
        Spans[SpanCount++] = {Index, Left, Right};
        Layout = ((Layout ^ Columns_[Index].Id) * 0x100000001B3 ^ static_cast<std::uint32_t>(Right)) * 0x100000001B3;
        Left = Right;
    }
    if (Layout != ShownLayout_) Add(Viewport, Viewport);
    ShownLayout_ = Layout;

    // The totals and the contended column of the header.
    if (Kind_ == TTableKind::TotalsTree) {
        auto Digest = static_cast<std::uint64_t>(Provider_.ContendedColumn().value_or(0xFFFF'FFFF));
        for (std::size_t Index = 0; Index < SpanCount; ++Index) {
            TCellText Total;
            Provider_.FormatTotal(Columns_[Spans[Index].Column].Id, Total);
            Digest = (Digest ^ CellDigest(Total)) * 0x100000001B3;
        }
        if (Digest != ShownHeader_) Add(RECT{0, 0, ClientRect().right, HeaderHeight()}, ClientRect());
        ShownHeader_ = Digest;
    }

    // The empty text lies across the viewport, where rows replace it.
    if (RowCount() == 0 || ShowsEmptyText_) Add(Viewport, Viewport);
    ShowsEmptyText_ = RowCount() == 0;

    // A row that moved, became another row or changed its state is repainted whole, and
    // where it was. Otherwise its changed cells are.
    const auto Selection = SelectedRange();
    std::vector<TShownRow> Showing;
    for (auto Row = RowIndexAt(Viewport.top); Row < RowCount(); ++Row) {
        TShownRow Shown{RowBounds(Row), RowDigest(Row, Selection), {}};
        if (Shown.Bounds.top >= Viewport.bottom) break;
        for (std::size_t Index = 0; Index < SpanCount; ++Index)
            Shown.Cells[Index] = CellDigest(CellContent(Row, Columns_[Spans[Index].Column]));
        const auto Slot = Showing.size();
        if (Slot >= Shown_.size() || !EqualRect(&Shown.Bounds, &Shown_[Slot].Bounds) || Shown.Row != Shown_[Slot].Row) {
            if (Slot < Shown_.size()) Add(Shown_[Slot].Bounds, Viewport);
            Add(Shown.Bounds, Viewport);
        } else {
            for (std::size_t Index = 0; Index < SpanCount; ++Index)
                if (Shown.Cells[Index] != Shown_[Slot].Cells[Index])
                    Add(RECT{Spans[Index].Left, Shown.Bounds.top, Spans[Index].Right, Shown.Bounds.bottom}, Viewport);
        }
        Showing.push_back(Shown);
    }
    for (auto Slot = Showing.size(); Slot < Shown_.size(); ++Slot) Add(Shown_[Slot].Bounds, Viewport);
    Shown_ = std::move(Showing);

    RECT Box{};
    if (GetRgnBox(Changed, &Box) != NULLREGION) InvalidateRgn(GetHandle(), Changed, FALSE);
    DeleteObject(Part);
    DeleteObject(Changed);
}

int TResourceTable::RowHeight(std::size_t Row) const
{
    if (Provider_.RowKind(Row) == TRowKind::Group) return GroupHeight;
    return Provider_.Depth(Row) == 0 ? TopItemHeight : ChildItemHeight;
}

RECT TResourceTable::ClientRect() const
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    return Client;
}

int TResourceTable::HeaderCells() const
{
    return Kind_ == TTableKind::TotalsTree ? TotalsHeaderCells : CaptionsHeaderCells;
}

int TResourceTable::HeaderHeight() const
{
    return Kind_ == TTableKind::List ? 0 : Scale(HeaderCells() + HeaderDivider);
}

RECT TResourceTable::RowsViewport() const
{
    auto Viewport = ClientRect();
    Viewport.top = HeaderHeight();
    if (VerticalBar_.GetVisible()) Viewport.right -= Scale(VerticalBarWidth());
    if (HorizontalBar_.GetVisible()) Viewport.bottom -= Scale(HorizontalBarHeight());
    return Viewport;
}

void TResourceTable::SizeScrollBars()
{
    VerticalBar_.SetGeometry(Dcl::TChildGeometry{{0, 0}, VerticalBarWidth(), 100});
    HorizontalBar_.SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, HorizontalBarHeight()});
}

int TResourceTable::ContentWidth() const
{
    if (Kind_ == TTableKind::List) {
        const auto Client = ClientRect();
        return static_cast<int>(Client.right) - (VerticalBar_.GetVisible() ? Scale(VerticalBarWidth()) : 0);
    }
    int Width = 0;
    for (const auto& Column : Columns_)
        if (Column.Visible) Width += Scale(Column.Width);
    return Width;
}

int TResourceTable::ColumnWidth(const TTableColumn& Column) const
{
    return Kind_ == TTableKind::List ? ContentWidth() : Scale(Column.Width);
}

int TResourceTable::ContentHeight() const
{
    return Scale(RowTops_.back());
}

int TResourceTable::RowTop(std::size_t Row) const
{
    return Scale(RowTops_[Row]);
}

std::size_t TResourceTable::RowIndexAt(int ClientY) const
{
    const int Y = ClientY - HeaderHeight() + ScrollY_;
    const auto Dpi = this->Dpi();
    const auto Bottom = std::upper_bound(RowTops_.begin() + 1, RowTops_.end(), Y,
                                         [Dpi](int Value, int Top) { return Value < ScaleLength(Top, Dpi); });
    return static_cast<std::size_t>(Bottom - (RowTops_.begin() + 1));
}

std::optional<std::size_t> TResourceTable::RowAt(Dcl::TPixelPoint Point) const
{
    const auto Viewport = RowsViewport();
    if (Point.Y < Viewport.top || Point.Y >= Viewport.bottom || Point.X >= Viewport.right ||
        Point.X >= RowsWidth() - ScrollX_)
        return std::nullopt;
    const auto Row = RowIndexAt(Point.Y);
    if (Row >= RowCount()) return std::nullopt;
    return Row;
}

std::optional<std::size_t> TResourceTable::HotRowAt(Dcl::TPixelPoint Point) const
{
    const auto Row = RowAt(Point);
    if (Row && Provider_.RowKind(*Row) == TRowKind::Group) return std::nullopt;
    return Row;
}

// The tables with totals end their rows at the last column, while the rows of its tables with
// captions reach across the viewport when the columns are narrower.
int TResourceTable::RowsWidth() const
{
    if (Kind_ != TTableKind::CaptionsTree) return ContentWidth();
    return std::max(ContentWidth(), static_cast<int>(RowsViewport().right));
}

RECT TResourceTable::RowBounds(std::size_t Row) const
{
    const int Origin = HeaderHeight() - ScrollY_;
    return RECT{-ScrollX_, Origin + RowTop(Row), RowsWidth() - ScrollX_, Origin + RowTop(Row + 1)};
}

RECT TResourceTable::HeaderItemBounds(std::size_t Column) const
{
    int Left = -ScrollX_;
    for (std::size_t Index = 0; Index < Column; ++Index)
        if (Columns_[Index].Visible) Left += ColumnWidth(Columns_[Index]);
    return RECT{Left, 0, Left + ColumnWidth(Columns_[Column]), HeaderHeight()};
}

std::optional<TResourceTable::THeaderHit> TResourceTable::HeaderAt(Dcl::TPixelPoint Point) const
{
    if (Point.Y < 0 || Point.Y >= HeaderHeight()) return std::nullopt;
    const int Grip = Scale(EdgeGrip);
    int Left = -ScrollX_;
    for (std::size_t Index = 0; Index < Columns_.size(); ++Index) {
        if (!Columns_[Index].Visible) continue;
        const int Right = Left + Scale(Columns_[Index].Width);
        if (Point.X >= Right - Grip && Point.X < Right + Grip) return THeaderHit{Index, true};
        if (Point.X >= Left && Point.X < Right) return THeaderHit{Index, false};
        Left = Right;
    }
    return std::nullopt;
}

std::optional<TResourceTable::TColumnSpan> TResourceTable::ColumnAt(int ClientX) const
{
    int Left = -ScrollX_;
    for (std::size_t Index = 0; Index < Columns_.size(); ++Index) {
        if (!Columns_[Index].Visible) continue;
        const int Right = Left + ColumnWidth(Columns_[Index]);
        if (ClientX >= Left && ClientX < Right) return TColumnSpan{Index, Left, Right};
        Left = Right;
    }
    return std::nullopt;
}

std::vector<std::size_t> TResourceTable::HeaderOrder() const
{
    std::vector<std::size_t> Order;
    for (std::size_t Index = 0; Index < Columns_.size(); ++Index)
        if (Columns_[Index].Visible && (!Dragged_ || Index != Dragged_->Column)) Order.push_back(Index);
    if (!Dragged_) return Order;
    // The application gives the dragged column the place of the column under the pointer in the
    // header without it, and no place before the first column.
    std::size_t Position = 1;
    int Right = -ScrollX_ + Scale(Columns_[Order.front()].Width);
    while (Position < Order.size()) {
        Right += Scale(Columns_[Order[Position]].Width);
        if (Dragged_->PointerX < Right) break;
        ++Position;
    }
    Order.insert(Order.begin() + static_cast<std::ptrdiff_t>(Position), Dragged_->Column);
    return Order;
}

RECT TResourceTable::DraggedHeaderBounds() const
{
    const int Width = Scale(Columns_[Dragged_->Column].Width);
    const int Minimum = -ScrollX_ + Scale(Columns_.front().Width);
    const int Maximum = -ScrollX_ + ContentWidth() - Width;
    const int Left = std::clamp(Dragged_->PointerX - Dragged_->GrabOffset, Minimum, Maximum);
    return RECT{Left, 0, Left + Width, Scale(HeaderCells())};
}

std::optional<Dcl::TControlHint> TResourceTable::GetHintAt(Dcl::TPixelPoint ClientPoint) const
{
    // A pressed header shows no tooltips until the button is released.
    if (PressedColumn_ || ResizedColumn_) return std::nullopt;
    const auto Span = ColumnAt(ClientPoint.X);
    if (!Span) return std::nullopt;
    const auto& Column = Columns_[Span->Column];
    if (ClientPoint.Y < HeaderHeight()) {
        if (Column.Description.empty()) return std::nullopt;
        return Dcl::TControlHint{std::wstring(Column.Description),
                                 PixelBounds(RECT{Span->Left, 0, Span->Right, HeaderHeight()}), std::nullopt,
                                 static_cast<std::int64_t>(Column.Id)};
    }
    const auto Row = RowAt(ClientPoint);
    if (!Row || Provider_.RowKind(*Row) == TRowKind::Group) return std::nullopt;
    // The key names the row, column and part under the pointer. A row that sorts under a resting
    // pointer is another target, whose rows are elements of their own, and its tip hides and
    // shows again.
    const auto TargetKey = [&](std::uint64_t Part) {
        const std::uint64_t RowKey = Provider_.Key(*Row) * 0x100000001B3 ^ static_cast<std::uint64_t>(Provider_.Depth(*Row));
        return static_cast<std::int64_t>((RowKey * 0x100000001B3 ^ Column.Id) * 0x100000001B3 ^ Part);
    };
    TCellText Text;
    Provider_.FormatCell(*Row, Column.Id, Text);
    const auto Bounds = RowBounds(*Row);
    if (Text.Mark && !Text.Mark->Description.empty()) {
        const auto Mark = MarkBounds(SeparatedRight(Span->Column) ? Span->Right - 1 : Span->Right, Bounds);
        if (ClientPoint.X >= Mark.left && ClientPoint.X < Mark.right)
            return Dcl::TControlHint{std::wstring(Text.Mark->Description), PixelBounds(Mark), std::nullopt, TargetKey(1)};
    }
    if (Text.Description.empty()) return std::nullopt;
    return Dcl::TControlHint{std::wstring(Text.Description),
                             PixelBounds(RECT{Span->Left, Bounds.top, Span->Right, Bounds.bottom}), std::nullopt,
                             TargetKey(0)};
}

int TResourceTable::TreeColumnLeft() const
{
    int Left = 0;
    for (const auto& Column : Columns_) {
        if (Column.Tree) break;
        if (Column.Visible) Left += Scale(Column.Width);
    }
    return Left;
}

std::uint32_t TResourceTable::TreeColumnId() const
{
    return std::ranges::find_if(Columns_, &TTableColumn::Tree)->Id;
}

RECT TResourceTable::GlyphBounds(int ColumnLeft, const RECT& RowBounds) const
{
    const int Left = ColumnLeft + Scale(GlyphLeft), Top = RowBounds.top + Scale(GlyphTop);
    return RECT{Left, Top, Left + Scale(GlyphSize), Top + Scale(GlyphSize)};
}

RECT TResourceTable::MarkBounds(int ContentRight, const RECT& RowBounds) const
{
    return RECT{ContentRight - Scale(MarkWidth), RowBounds.top, ContentRight, RowBounds.bottom};
}

bool TResourceTable::SeparatedRight(std::size_t Column) const
{
    if (Columns_[Column].Heat) return true;
    const auto Next = std::find_if(Columns_.begin() + static_cast<std::ptrdiff_t>(Column) + 1, Columns_.end(),
                                   [](const TTableColumn& Value) { return Value.Visible; });
    return Next != Columns_.end() && Next->Heat;
}

bool TResourceTable::OnGlyph(std::size_t Row, Dcl::TPixelPoint Point) const
{
    if (Provider_.RowKind(Row) == TRowKind::Group || !Provider_.Expandable(Row)) return false;
    const auto Glyph = GlyphBounds(TreeColumnLeft() - ScrollX_, RowBounds(Row));
    return Point.X >= Glyph.left && Point.X < Glyph.right;
}

std::optional<TResourceTable::TRowRange> TResourceTable::SelectedRange() const
{
    if (!Selected_) return std::nullopt;
    TRowRange Range{*Selected_, *Selected_};
    if (Provider_.RowKind(Range.First) == TRowKind::Item && Provider_.Depth(Range.First) == 0 &&
        Provider_.Expanded(Range.First))
        while (Range.Last + 1 < RowCount() && Provider_.Depth(Range.Last + 1) > 0) ++Range.Last;
    return Range;
}

void TResourceTable::SelectByUser(std::size_t Row)
{
    // Selecting with the pointer, the keyboard or UI Automation ends a type-ahead search.
    Typed_.clear();
    TypedTime_ = 0;
    SelectRow(Row);
}

void TResourceTable::SelectRow(std::size_t Row)
{
    EnsureVisible(Row);
    if (Selected_ == Row) return;
    InvalidateSelection();
    Selected_ = Row;
    SelectedKey_ = Provider_.Key(Row);
    SelectedDepth_ = Provider_.Depth(Row);
    InvalidateSelection();
    Announce(Dcl::TAccessibleChangeKind::Selection);
    OnSelect_.Invoke();
}

// Group headers take no selection. A move that lands on one goes on to the next item row in the
// direction of the move, or else to the nearest item row before it.
void TResourceTable::MoveSelection(std::ptrdiff_t Rows)
{
    const auto Count = static_cast<std::ptrdiff_t>(RowCount());
    if (Count == 0) return;
    const auto From = Selected_ ? static_cast<std::ptrdiff_t>(*Selected_) : (Rows > 0 ? -1 : Count);
    const auto Target = std::clamp<std::ptrdiff_t>(From + Rows, 0, Count - 1);
    const std::ptrdiff_t Step = Rows > 0 ? 1 : -1;
    for (const auto Direction : {Step, -Step})
        for (auto Row = Target; Row >= 0 && Row < Count; Row += Direction)
            if (Provider_.RowKind(static_cast<std::size_t>(Row)) == TRowKind::Item) {
                SelectByUser(static_cast<std::size_t>(Row));
                return;
            }
}

void TResourceTable::SelectParent(std::size_t Row)
{
    const int Depth = Provider_.Depth(Row);
    for (auto Candidate = Row; Candidate-- > 0;)
        if (Provider_.RowKind(Candidate) == TRowKind::Item && Provider_.Depth(Candidate) < Depth) {
            SelectByUser(Candidate);
            return;
        }
}

void TResourceTable::SetExpanded(std::size_t Row, bool Expanded)
{
    Provider_.SetExpanded(Row, Expanded);
    RowsChanged();
}

// The application measures the item rows that are shown, including those scrolled out of view and
// the children of expanded rows. Group captions and the header take no part, so the column's
// minimum is the floor. Each row's text is measured with the layout of PaintRow: its insets, the
// tree column's icon and indentation, the reserve for a mark and the separator pixel.
void TResourceTable::FitColumn(std::size_t Index)
{
    const auto Dpi = this->Dpi();
    const auto Scale = [Dpi](int Logical) { return ScaleLength(Logical, Dpi); };
    const auto& Column = Columns_[Index];
    const auto Dc = GetDC(GetHandle());
    const auto Following = std::ranges::find(Columns_.begin() + static_cast<std::ptrdiff_t>(Index) + 1,
                                             Columns_.end(), true, &TTableColumn::Visible);
    const bool Separator =
        Dcl::IsDarkModeEnabled() || Column.Heat || (Following != Columns_.end() && Following->Heat);
    const int CellInsets = 2 * TextOverhang(Style_.Font(TFontRole::Body, Dpi)) + Scale(CellRight) + (Separator ? 1 : 0);
    const int TreeIconLeft = Kind_ == TTableKind::List ? ListIconLeft : IconLeft;
    int Width = Scale(Column.MinWidth);
    for (std::size_t Row = 0; Row < RowCount(); ++Row) {
        if (Provider_.RowKind(Row) == TRowKind::Group) continue;
        const auto Text = CellContent(Row, Column);
        const int Left = Column.Tree ? Scale(TreeIconLeft + Provider_.Depth(Row) * IconSize + IconSize + CellLeft)
                                     : Scale(CellLeft);
        const auto TextFont = Style_.Font(Text.Dimmed ? TFontRole::DimmedBody : TFontRole::Body, Dpi);
        Width = std::max(Width, Left + MeasureLine(Dc, Text.Text.View(), TextFont) + CellInsets +
                                    (Text.Mark ? Scale(MarkedTextReserve) : 0));
    }
    ReleaseDC(GetHandle(), Dc);

    // Rounded up, so the column is not narrower in device pixels than its content.
    const int Logical = (Width * 96 + static_cast<int>(Dpi.Value) - 1) / static_cast<int>(Dpi.Value);
    Columns_[Index].Width = std::clamp(Logical, Column.MinWidth, MaximumColumnWidth);
    UpdateScrollBars();
    Invalidate();
    Announce(Dcl::TAccessibleChangeKind::Structure);
    OnColumnsChange_.Invoke();
}

void TResourceTable::SortBy(std::size_t Index)
{
    const auto& Column = Columns_[Index];
    if (Column.Id == SortColumn_) {
        SortDescending_ = !SortDescending_;
    } else {
        SortColumn_ = Column.Id;
        SortDescending_ = Column.DescendingFirst;
    }
    InvalidateHeader();
    Announce(Dcl::TAccessibleChangeKind::Structure);
    OnSort_.Invoke();
}

// Selects the next item row whose tree column text starts with the typed characters. The
// type-ahead search: the search looks for the typed text after the selected row, then typing one
// letter twice moves on to the next row with that letter, and finally the search starts over from
// the first row.
void TResourceTable::JumpToTyped(wchar_t Character)
{
    const auto Now = GetTickCount64();
    if (TypedTime_ != 0 && Now - TypedTime_ >= TypingPause) Typed_.clear();
    if (Typed_.size() == MaximumTyped) return;
    Typed_ += Character;
    auto Found = FindTyped(Selected_);
    if (!Found && Typed_.size() == 2 && Typed_[0] == Typed_[1]) {
        Typed_.pop_back();
        Found = FindTyped(Selected_);
    }
    if (!Found) Found = FindTyped(std::nullopt);
    if (Found) SelectRow(*Found);
    TypedTime_ = Now;
}

std::optional<std::size_t> TResourceTable::FindTyped(std::optional<std::size_t> After) const
{
    const auto Column = TreeColumnId();
    const auto Length = static_cast<int>(Typed_.size());
    bool Passed = !After;
    for (std::size_t Row = 0; Row < RowCount(); ++Row) {
        if (Provider_.RowKind(Row) == TRowKind::Group || Provider_.Depth(Row) > 0) continue;
        if (!Passed) {
            if (Row != *After) continue;
            Passed = true;
            // A longer text stays on the row the shorter one found while the row still matches.
            if (Typed_.size() == 1) continue;
        }
        TCellText Cell;
        Provider_.FormatCell(Row, Column, Cell);
        const auto Text = Cell.Text.View();
        if (Text.size() >= Typed_.size() &&
            CompareStringOrdinal(Text.data(), Length, Typed_.data(), Length, TRUE) == CSTR_EQUAL)
            return Row;
    }
    return std::nullopt;
}

void TResourceTable::EnsureVisible(std::size_t Row)
{
    if (!HandleAllocated()) return;
    const int Top = RowTop(Row), Bottom = RowTop(Row + 1);
    const auto Viewport = RowsViewport();
    const int Height = static_cast<int>(Viewport.bottom - Viewport.top);
    if (Top < ScrollY_)
        ScrollTo(ScrollX_, Top);
    else if (Bottom > ScrollY_ + Height)
        ScrollTo(ScrollX_, Bottom - Height);
}

void TResourceTable::EnsureColumnVisible(std::size_t Column)
{
    const auto Item = HeaderItemBounds(Column);
    const auto Viewport = RowsViewport();
    if (Item.left < Viewport.left)
        ScrollTo(ScrollX_ + Item.left - Viewport.left, ScrollY_);
    else if (Item.right > Viewport.right)
        ScrollTo(ScrollX_ + Item.right - Viewport.right, ScrollY_);
}

void TResourceTable::SetHeaderKeyFocus(bool Header)
{
    HeaderKeyFocus_ = Header;
    if (Header) {
        // A hidden column gives its place to the first header.
        if (!Columns_[KeyColumn_].Visible) KeyColumn_ = HeaderOrder().front();
        EnsureColumnVisible(KeyColumn_);
    }
    InvalidateHeader();
    InvalidateSelection();
    Announce(Dcl::TAccessibleChangeKind::Selection);
}

void TResourceTable::FocusHeaderColumn(std::size_t Column)
{
    KeyColumn_ = Column;
    EnsureColumnVisible(Column);
    InvalidateHeader();
    Announce(Dcl::TAccessibleChangeKind::Selection);
}

// The header items take Left and Right through adjacent column navigation, and Space and Enter
// click them, which sorts by their column.
bool TResourceTable::HeaderKey(UINT Key)
{
    const auto Order = HeaderOrder();
    const auto Position = static_cast<std::size_t>(std::ranges::find(Order, KeyColumn_) - Order.begin());
    switch (Key) {
    case VK_LEFT:
        if (Position > 0) FocusHeaderColumn(Order[Position - 1]);
        return true;
    case VK_RIGHT:
        if (Position + 1 < Order.size()) FocusHeaderColumn(Order[Position + 1]);
        return true;
    case VK_SPACE:
    case VK_RETURN:
        SortBy(KeyColumn_);
        return true;
    }
    return false;
}

void TResourceTable::ScrollTo(int X, int Y)
{
    const auto Viewport = RowsViewport();
    X = std::clamp(X, 0, std::max(0, ContentWidth() - static_cast<int>(Viewport.right - Viewport.left)));
    Y = std::clamp(Y, 0, std::max(0, ContentHeight() - static_cast<int>(Viewport.bottom - Viewport.top)));
    HorizontalBar_.SetPosition(X);
    VerticalBar_.SetPosition(Y);
    Scrolled(X, Y);
}

void TResourceTable::Scrolled(int X, int Y)
{
    if (X == ScrollX_ && Y == ScrollY_) return;
    // Vertical scrolling changes the rows accessibility clients see as elements.
    const bool RowsMoved = Y != ScrollY_;
    ScrollX_ = X;
    ScrollY_ = Y;
    Invalidate();
    RefreshHint();
    Announce(RowsMoved ? Dcl::TAccessibleChangeKind::Structure : Dcl::TAccessibleChangeKind::Properties);
}

// A scroll bar appears only while the rows or columns exceed the viewport. Each bar takes
// room from the viewport, so the vertical bar is decided again after the horizontal one:
// a horizontal bar can make the rows exceed the viewport, and the horizontal bar already
// accounts for a vertical bar that was needed before.
void TResourceTable::UpdateScrollBars()
{
    if (!HandleAllocated()) return;
    const auto Client = ClientRect();
    const int VerticalWidth = Scale(VerticalBarWidth()), HorizontalHeight = Scale(HorizontalBarHeight());
    const int Width = static_cast<int>(Client.right), Height = static_cast<int>(Client.bottom) - HeaderHeight();
    const int ContentWidth = this->ContentWidth(), ContentHeight = this->ContentHeight();
    // A page is at least one pixel, also in a window too small to show any row.
    const auto Page = [](int Length) { return std::max(1, Length); };
    bool Vertical = ContentHeight > Page(Height);
    // A list's column always fits its width.
    const bool Horizontal =
        Kind_ != TTableKind::List && ContentWidth > Page(Width - (Vertical ? VerticalWidth : 0));
    Vertical = ContentHeight > Page(Height - (Horizontal ? HorizontalHeight : 0));
    HorizontalBar_.SetMargins(Dcl::TInsets{0, 0, Vertical ? VerticalBarWidth() : 0, 0});

    // Returns the bar's position after it was clamped to the new range. The page must fit
    // the bar's range at every step, so a page larger than the current range is set after
    // the new range and a smaller one before it.
    const auto SetBar = [](Dcl::TScrollBar& Bar, bool Shown, int Content, int Page, int Line, int Position) {
        Bar.SetVisible(Shown);
        if (!Shown) return 0;
        Position = std::clamp(Position, 0, Content - Page);
        Bar.SetSmallChange(Line);
        Bar.SetLargeChange(Page);
        if (Page > Bar.GetMax() - Bar.GetMin() + 1) {
            Bar.SetRange(0, Content - 1, Position);
            Bar.SetPageSize(Page);
        } else {
            Bar.SetPageSize(Page);
            Bar.SetRange(0, Content - 1, Position);
        }
        return Position;
    };
    const int X = SetBar(HorizontalBar_, Horizontal, ContentWidth, Page(Width - (Vertical ? VerticalWidth : 0)),
                         Scale(HorizontalLine), ScrollX_);
    const int Y = SetBar(VerticalBar_, Vertical, ContentHeight, Page(Height - (Horizontal ? HorizontalHeight : 0)),
                         Scale(TopItemHeight), ScrollY_);
    Scrolled(X, Y);
}

void TResourceTable::BarScrolled(Dcl::TComponent& Sender, Dcl::TScrollBarScrollArgs& Args)
{
    if (&Sender == &VerticalBar_)
        Scrolled(ScrollX_, Args.Position);
    else
        Scrolled(Args.Position, ScrollY_);
}

void TResourceTable::InvalidateRow(std::optional<std::size_t> Row)
{
    if (!Row || !HandleAllocated()) return;
    const auto Bounds = RowBounds(*Row);
    InvalidateRect(GetHandle(), &Bounds, FALSE);
}

void TResourceTable::InvalidateSelection()
{
    const auto Range = SelectedRange();
    if (!Range || !HandleAllocated()) return;
    const auto First = RowBounds(Range->First);
    const RECT Bounds{First.left, First.top, First.right, RowBounds(Range->Last).bottom};
    InvalidateRect(GetHandle(), &Bounds, FALSE);
}

void TResourceTable::InvalidateHeader()
{
    const RECT Bounds{0, 0, ClientRect().right, HeaderHeight()};
    InvalidateRect(GetHandle(), &Bounds, FALSE);
}

void TResourceTable::Announce(Dcl::TAccessibleChangeKind Kind)
{
    if (Peer_) Peer_->Changed(Kind);
}

void TResourceTable::TrackLeave()
{
    if (TrackingLeave_) return;
    TRACKMOUSEEVENT Track{sizeof(Track), TME_LEAVE, GetHandle(), 0};
    TrackingLeave_ = TrackMouseEvent(&Track) != FALSE;
}

// Ends a header click, column resize or column drag. A resize keeps the width reached so
// far, a drag leaves the column where it was.
void TResourceTable::EndHeaderInteraction()
{
    const bool Resized = ResizedColumn_.has_value();
    ResizedColumn_.reset();
    PressedColumn_.reset();
    Dragged_.reset();
    InvalidateHeader();
    if (GetCapture() == GetHandle()) ReleaseCapture();
    if (!Resized) return;
    Announce(Dcl::TAccessibleChangeKind::Structure);
    OnColumnsChange_.Invoke();
}

void TResourceTable::DropColumn()
{
    const auto Order = HeaderOrder();
    const auto Column = Dragged_->Column;
    const auto Position = static_cast<std::size_t>(std::ranges::find(Order, Column) - Order.begin());
    // The column goes before the shown column that follows its place, or behind all columns.
    const auto Following =
        Position + 1 < Order.size() ? std::optional(Columns_[Order[Position + 1]].Id) : std::nullopt;
    std::vector<std::uint32_t> Before;
    for (const auto& Each : Columns_) Before.push_back(Each.Id);
    const auto Moved = Columns_[Column];
    Columns_.erase(Columns_.begin() + static_cast<std::ptrdiff_t>(Column));
    Columns_.insert(Following ? std::ranges::find(Columns_, *Following, &TTableColumn::Id) : Columns_.end(), Moved);
    EndHeaderInteraction();
    HotColumn_.reset();
    if (std::ranges::equal(Before, Columns_, {}, {}, &TTableColumn::Id)) return;
    Invalidate();
    Announce(Dcl::TAccessibleChangeKind::Structure);
    OnColumnsChange_.Invoke();
}

Dcl::TMenuItem& TResourceTable::ColumnItem(std::uint32_t Column) const
{
    return *std::ranges::find(ColumnItems_, Column, &std::pair<Dcl::TMenuItem*, std::uint32_t>::second)->first;
}

void TResourceTable::ColumnMenuClicked(Dcl::TComponent& Sender)
{
    for (const auto& [Item, Id] : ColumnItems_) {
        if (Item != &Sender) continue;
        auto& Column = *std::ranges::find(Columns_, Id, &TTableColumn::Id);
        Column.Visible = !Column.Visible;
        Item->SetChecked(Column.Visible);
    }
    HotColumn_.reset();
    UpdateScrollBars();
    Invalidate();
    Announce(Dcl::TAccessibleChangeKind::Structure);
    OnColumnsChange_.Invoke();
}

bool TResourceTable::Input(const Dcl::TCustomInput& Value)
{
    using Kind = Dcl::TCustomInputKind;
    const auto Point = Value.ClientPosition;
    switch (Value.Kind) {
    case Kind::PointerDown: {
        SetFocus(GetHandle());
        const bool InHeader = Point.Y < HeaderHeight();
        if (!InHeader && HeaderKeyFocus_) SetHeaderKeyFocus(false);
        if (Value.Button == Dcl::TPointerButton::Right) {
            // The context menu opens after the button is released, with the menu chosen here.
            if (InHeader) {
                SetContextMenu(Dcl::TComponentRef<Dcl::TContextMenu>(ColumnMenu_));
                break;
            }
            const auto Row = RowAt(Point);
            if (Row && Provider_.RowKind(*Row) == TRowKind::Item) SelectByUser(*Row);
            UseRowMenu(Row);
            break;
        }
        if (Value.Button != Dcl::TPointerButton::Left) break;
        if (InHeader) {
            const auto Hit = HeaderAt(Point);
            if (!Hit) return true;
            if (Hit->Edge && Value.DoubleClick) {
                FitColumn(Hit->Column);
                return true;
            }
            if (Hit->Edge) {
                ResizedColumn_ = Hit->Column;
                ResizeStartX_ = Point.X;
                ResizeStartWidth_ = Columns_[Hit->Column].Width;
            } else {
                PressedColumn_ = Hit->Column;
                PressPoint_ = Point;
                InvalidateHeader();
            }
            SetCapture(GetHandle());
            RefreshHint();
            return true;
        }
        const auto Row = RowAt(Point);
        if (!Row || Provider_.RowKind(*Row) == TRowKind::Group) return true;
        SelectByUser(*Row);
        if (Kind_ == TTableKind::List) {
            if (Value.DoubleClick) OnActivate_.Invoke();
        } else if (OnGlyph(*Row, Point)) {
            SetExpanded(*Row, !Provider_.Expanded(*Row));
        } else if (Value.DoubleClick) {
            if (Provider_.Expandable(*Row))
                SetExpanded(*Row, !Provider_.Expanded(*Row));
            else
                OnActivate_.Invoke();
        }
        return true;
    }
    case Kind::PointerMove: {
        if (ResizedColumn_) {
            const int Width =
                ResizeStartWidth_ + MulDiv(Point.X - ResizeStartX_, 96, static_cast<int>(Dpi().Value));
            Columns_[*ResizedColumn_].Width =
                std::clamp(Width, Columns_[*ResizedColumn_].MinWidth, MaximumColumnWidth);
            UpdateScrollBars();
            Invalidate();
            return true;
        }
        if (Dragged_) {
            Dragged_->PointerX = Point.X;
            InvalidateHeader();
            return true;
        }
        // A press on any header but the first one's turns into a drag once the pointer leaves
        // the system's drag rectangle, which ends the click.
        if (PressedColumn_ && *PressedColumn_ != 0 &&
            (std::abs(Point.X - PressPoint_.X) > GetSystemMetricsForDpi(SM_CXDRAG, Dpi().Value) / 2 ||
             std::abs(Point.Y - PressPoint_.Y) > GetSystemMetricsForDpi(SM_CYDRAG, Dpi().Value) / 2)) {
            Dragged_ = TColumnDrag{*PressedColumn_, PressPoint_.X - ColumnAt(PressPoint_.X)->Left, Point.X};
            HotColumn_.reset();
            InvalidateHeader();
            return true;
        }
        const auto Hit = HeaderAt(Point);
        OnColumnEdge_ = Hit && Hit->Edge;
        const auto HotColumn = Hit && !Hit->Edge ? std::optional(Hit->Column) : std::nullopt;
        if (HotColumn != HotColumn_) {
            HotColumn_ = HotColumn;
            InvalidateHeader();
        }
        const auto Row = HotRowAt(Point);
        const bool Glyph = Row && OnGlyph(*Row, Point);
        if (Row != HotRow_ || Glyph != HotGlyph_) {
            InvalidateRow(HotRow_);
            HotRow_ = Row;
            HotGlyph_ = Glyph;
            InvalidateRow(HotRow_);
        }
        TrackLeave();
        break;
    }
    case Kind::PointerUp: {
        if (Value.Button != Dcl::TPointerButton::Left || (!ResizedColumn_ && !PressedColumn_)) break;
        if (Dragged_) {
            DropColumn();
            return true;
        }
        // The application sorts by a pressed header wherever the button is released.
        const auto Pressed = PressedColumn_;
        EndHeaderInteraction();
        if (Pressed) SortBy(*Pressed);
        return true;
    }
    case Kind::Wheel: {
        UINT Lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &Lines, 0);
        const auto Viewport = RowsViewport();
        const int Distance = Lines == WHEEL_PAGESCROLL ? static_cast<int>(Viewport.bottom - Viewport.top)
                                                       : static_cast<int>(Lines) * Scale(TopItemHeight);
        ScrollTo(ScrollX_, ScrollY_ - MulDiv(Value.WheelDelta, Distance, WHEEL_DELTA));
        return true;
    }
    case Kind::KeyDown: {
        if (Value.Key == VK_TAB) {
            // The dialog code asks for Tab only while it moves between the rows and the header.
            SetHeaderKeyFocus(GetKeyState(VK_SHIFT) >= 0);
            return true;
        }
        // A context menu from the keyboard belongs to the focused header or the selected row.
        if (HeaderKeyFocus_) {
            SetContextMenu(Dcl::TComponentRef<Dcl::TContextMenu>(ColumnMenu_));
            if (HeaderKey(Value.Key)) return true;
            break;
        }
        UseRowMenu(Selected_);
        const auto Viewport = RowsViewport();
        const auto Page = static_cast<std::ptrdiff_t>(
            std::max(1, static_cast<int>(Viewport.bottom - Viewport.top) / Scale(TopItemHeight)));
        switch (Value.Key) {
        case VK_UP: MoveSelection(-1); return true;
        case VK_DOWN: MoveSelection(1); return true;
        case VK_PRIOR: MoveSelection(-Page); return true;
        case VK_NEXT: MoveSelection(Page); return true;
        case VK_HOME: MoveSelection(-static_cast<std::ptrdiff_t>(RowCount())); return true;
        case VK_END: MoveSelection(static_cast<std::ptrdiff_t>(RowCount())); return true;
        case VK_LEFT:
            if (!Selected_) return true;
            if (Provider_.Expandable(*Selected_) && Provider_.Expanded(*Selected_))
                SetExpanded(*Selected_, false);
            else
                SelectParent(*Selected_);
            return true;
        case VK_RIGHT:
            if (!Selected_ || !Provider_.Expandable(*Selected_)) return true;
            if (Provider_.Expanded(*Selected_))
                MoveSelection(1);
            else
                SetExpanded(*Selected_, true);
            return true;
        case VK_DELETE:
            if (Selected_) OnDelete_.Invoke();
            return true;
        case VK_RETURN:
            if (Selected_ && Provider_.RowKind(*Selected_) == TRowKind::Item) OnActivate_.Invoke();
            return true;
        }
        break;
    }
    case Kind::Character:
        if (Value.Key < L' ' || HeaderKeyFocus_) break;
        JumpToTyped(static_cast<wchar_t>(Value.Key));
        return true;
    default:
        break;
    }
    return TCustomControl::Input(Value);
}

bool TResourceTable::NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result)
{
    switch (Message) {
    case WM_MOUSELEAVE:
        TrackingLeave_ = false;
        OnColumnEdge_ = false;
        InvalidateRow(HotRow_);
        HotRow_.reset();
        HotGlyph_ = false;
        if (HotColumn_) {
            HotColumn_.reset();
            InvalidateHeader();
        }
        break;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(LParam) != GetHandle() && (ResizedColumn_ || PressedColumn_))
            EndHeaderInteraction();
        break;
    case WM_SETFOCUS:
        // Tab enters at the rows and Shift+Tab at the column headers, as the views take the focus
        // from the controls before and after them.
        SetHeaderKeyFocus(Kind_ != TTableKind::List && GetKeyState(VK_TAB) < 0 && GetKeyState(VK_SHIFT) < 0);
        break;
    case WM_KILLFOCUS:
        InvalidateHeader();
        InvalidateSelection();
        Announce(Dcl::TAccessibleChangeKind::Selection);
        break;
    case WM_GETDLGCODE:
        // Enter belongs to the selected row, so the form must not take it as its default command.
        if (LParam && reinterpret_cast<const MSG*>(LParam)->wParam == VK_RETURN) {
            Result = GetDialogCode() | DLGC_WANTMESSAGE;
            return true;
        }
        break;
    }
    return TCustomControl::NativeMessage(Message, WParam, LParam, Result);
}

void TResourceTable::Resize(Dcl::TPixelSize ClientSize)
{
    TCustomControl::Resize(ClientSize);
    UpdateScrollBars();
    // The viewport's height decides which rows accessibility clients see as elements.
    Announce(Dcl::TAccessibleChangeKind::Structure);
}

void TResourceTable::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TCustomControl::PresentationChanged(Change);
    ListTheme_.Close();
    TreeTheme_.Close();
    ItemsTheme_.Close();
    Style_.Reset();
    // A changed system setting can change the scroll bar metrics.
    SizeScrollBars();
    UpdateScrollBars();
    Invalidate();
}

UINT TResourceTable::GetDialogCode() const
{
    const bool Backward = GetKeyState(VK_SHIFT) < 0;
    const bool TabStaysInside = Kind_ != TTableKind::List && Backward == HeaderKeyFocus_;
    return TCustomControl::GetDialogCode() | DLGC_WANTARROWS | DLGC_WANTCHARS | (TabStaysInside ? DLGC_WANTTAB : 0);
}

HCURSOR TResourceTable::GetClientCursor() const
{
    if (ResizedColumn_ || OnColumnEdge_) return LoadCursorW(nullptr, IDC_SIZEWE);
    return TCustomControl::GetClientCursor();
}

std::unique_ptr<Dcl::TAccessiblePeer> TResourceTable::CreateAccessibilityPeer()
{
    auto Peer = std::make_unique<TResourceTablePeer>(*this);
    Peer_ = Peer.get();
    return Peer;
}

COLORREF TResourceTable::SelectedTextColor(Dcl::TDpi Dpi)
{
    // The application keeps the page's text color in selected rows in dark mode.
    if (Dcl::IsDarkModeEnabled()) return PageTextColor();
    COLORREF Color{};
    const auto Result =
        GetThemeColor(ItemsTheme_.Get(Dpi), LVP_LISTITEM, LISS_SELECTED, TMT_TEXTCOLOR, &Color);
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), "GetThemeColor");
    return Color;
}

void TResourceTable::Blend(HDC Dc, const RECT& Bounds, COLORREF Color, BYTE Alpha)
{
    if (Alpha == 255) {
        FillSolid(Dc, Bounds, Color);
        return;
    }
    if (!BlendSurface_) BlendSurface_.emplace(nullptr, 1);
    *BlendSurface_->Pixels() = static_cast<std::uint32_t>(GetRValue(Color)) << 16 |
                               static_cast<std::uint32_t>(GetGValue(Color)) << 8 | GetBValue(Color);
    const BLENDFUNCTION Function{AC_SRC_OVER, 0, Alpha, 0};
    AlphaBlend(Dc, Bounds.left, Bounds.top, Bounds.right - Bounds.left, Bounds.bottom - Bounds.top,
               BlendSurface_->Dc(), 0, 0, 1, 1, Function);
}

void TResourceTable::Paint(HDC Dc, const RECT& UpdateRect)
{
    const auto Client = ClientRect();
    const auto Dpi = this->Dpi();
    const int Header = HeaderHeight();
    // The area below the header includes the corner between the scroll bars.
    const RECT Below{0, Header, Client.right, Client.bottom};
    const auto Viewport = RowsViewport();
    RECT Area{};
    if (IntersectRect(&Area, &Below, &UpdateRect)) FillSolid(Dc, Area, PageColor());
    if (IntersectRect(&Area, &Viewport, &UpdateRect)) {
        const bool Focused = GetFocus() == GetHandle() && !HeaderKeyFocus_;
        const auto Selection = SelectedRange();
        // A refresh invalidates the cells that changed, and the cells outside them stay.
        const bool Clipped = HasComplexClip(Dc);
        // Rows that scroll under the header or past the viewport must not draw there.
        const int Saved = SaveDC(Dc);
        IntersectClipRect(Dc, Area.left, Area.top, Area.right, Area.bottom);
        SelectObject(Dc, Style_.Font(TFontRole::Body, Dpi));
        SetBkMode(Dc, TRANSPARENT);
        for (auto Row = RowIndexAt(Area.top); Row < RowCount(); ++Row) {
            const auto Bounds = RowBounds(Row);
            if (Bounds.top >= Area.bottom) break;
            if (Clipped && !RectVisible(Dc, &Bounds)) continue;
            PaintRow(Dc, Row, Bounds, Area, Clipped, Dpi, Focused, Selection);
        }
        RestoreDC(Dc, Saved);
    }
    if (RowCount() == 0 && !EmptyText_.empty() && IntersectRect(&Area, &Viewport, &UpdateRect)) {
        const auto Previous = SelectObject(Dc, Style_.Font(TFontRole::Body, Dpi));
        SetBkMode(Dc, TRANSPARENT);
        ::SetTextColor(Dc, PageTextColor());
        RECT Bounds{Viewport.left, Viewport.top + Scale(EmptyTextTop), Viewport.right, Viewport.bottom};
        DrawTextW(Dc, EmptyText_.data(), static_cast<int>(EmptyText_.size()), &Bounds,
                  DT_CENTER | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(Dc, Previous);
    }
    if (UpdateRect.top < Header) PaintHeader(Dc, Client, Dpi);
}

void TResourceTable::PaintHeader(HDC Dc, const RECT& Client, Dcl::TDpi Dpi)
{
    const int Height = ScaleLength(HeaderCells(), Dpi);
    const bool Dark = Dcl::IsDarkModeEnabled();
    FillSolid(Dc, RECT{0, 0, Client.right, HeaderHeight()}, PageColor());
    const RECT Line{0, Height, Client.right, HeaderHeight()};
    if (Dark)
        Blend(Dc, Line, DarkDivider, DarkDividerAlpha);
    else
        FillSolid(Dc, Line, Dcl::SystemColor(COLOR_3DSHADOW));
    const auto Previous = SelectObject(Dc, Style_.Font(TFontRole::Body, Dpi));
    SetBkMode(Dc, TRANSPARENT);
    // The application draws the dragged header's hot background under the other headers and its
    // content over them.
    RECT Dragged{};
    if (Dragged_) {
        Dragged = DraggedHeaderBounds();
        const bool Contended = Provider_.ContendedColumn() == Columns_[Dragged_->Column].Id;
        if (Contended) {
            DrawThemeBackground(Style_.TaskManagerTheme(Dpi), Dc, ContendedHeaderPart, 2, &Dragged, nullptr);
        } else if (Dark) {
            FillSolid(Dc, Dragged, DarkWash);
        } else {
            DrawThemeBackground(ListTheme_.Get(Dpi), Dc, LVP_LISTITEM, LISS_HOT, &Dragged, nullptr);
        }
    }
    int Left = -ScrollX_;
    const bool KeyFocused = HeaderKeyFocus_ && GetFocus() == GetHandle();
    for (const auto Index : HeaderOrder()) {
        const RECT Item{Left, 0, Left + ScaleLength(Columns_[Index].Width, Dpi), Height};
        Left = Item.right;
        if ((Dragged_ && Index == Dragged_->Column) || Item.right <= 0 || Item.left >= Client.right) continue;
        PaintHeaderItem(Dc, Index, Item, Dpi, HotColumn_ == Index || (KeyFocused && KeyColumn_ == Index), false);
    }
    if (Dragged_) PaintHeaderItem(Dc, Dragged_->Column, Dragged, Dpi, true, true);
    SelectObject(Dc, Previous);
}

void TResourceTable::PaintHeaderItem(HDC Dc, std::size_t Index, const RECT& Item, Dcl::TDpi Dpi, bool Hot, bool Dragged)
{
    const auto Scale = [Dpi](int Logical) { return ScaleLength(Logical, Dpi); };
    const int Height = Scale(HeaderCells());
    const auto LabelFont = Style_.Font(TFontRole::Body, Dpi);
    const auto TotalFont = Style_.Font(TFontRole::HeaderTotal, Dpi);
    const int TotalOverhang = TextOverhang(TotalFont), LabelOverhang = TextOverhang(LabelFont);
    const int LabelBottom = HeaderCells() - LabelBottomGap, LabelTop = LabelBottom - LabelHeight;
    const auto& Column = Columns_[Index];
    auto TotalColor = Style_.Color(TColorRole::HeaderTotal, Dpi);
    auto LabelColor = Style_.Color(TColorRole::HeaderLabel, Dpi);
    const RECT ResizerLine{Item.right - 1, Scale(ResizerTop), Item.right, Height};
    const bool Contended = Provider_.ContendedColumn() == Column.Id;
    if (Contended) {
        // The contended resource's header has no separator and uses the text color of
        // selected items. Its theme part is a translucent warm fill with an opaque border, so
        // in dark mode it tints the dark page.
        if (!Dragged)
            DrawThemeBackground(Style_.TaskManagerTheme(Dpi), Dc, ContendedHeaderPart, Hot ? 2 : 1, &Item, nullptr);
        TotalColor = LabelColor = SelectedTextColor(Dpi);
    } else if (Dcl::IsDarkModeEnabled()) {
        // The application keeps every resizer line in dark mode.
        if (Hot && !Dragged) FillSolid(Dc, Item, DarkWash);
        if (!Dragged) Blend(Dc, ResizerLine, DarkDivider, DarkDividerAlpha);
    } else if (!Dragged) {
        if (Hot) DrawThemeBackground(ListTheme_.Get(Dpi), Dc, LVP_LISTITEM, LISS_HOT, &Item, nullptr);
        DrawGradientLine(Dc, ResizerLine, Style_.Color(TColorRole::ResizerTop, Dpi),
                         Style_.Color(TColorRole::ResizerBottom, Dpi));
    }
    TCellText Total;
    const bool HasTotal = Provider_.FormatTotal(Column.Id, Total);
    const int ContentLeft = Item.left + Scale(HasTotal ? TotalLeft : PlainLeft);
    const int ContentRight = Item.right - Scale(Resizer);
    if (HasTotal) {
        SelectObject(Dc, TotalFont);
        ::SetTextColor(Dc, TotalColor);
        DrawCellText(Dc, RECT{ContentLeft + TotalOverhang, 0, ContentRight - TotalOverhang, Scale(TotalBottom)},
                     Total.Text.View(), DT_RIGHT);
        SelectObject(Dc, LabelFont);
    }
    ::SetTextColor(Dc, LabelColor);
    // The caption is aligned as the column's cells, with or without a total.
    DrawCellText(Dc,
                 RECT{ContentLeft + LabelOverhang, Scale(LabelTop), ContentRight - LabelOverhang, Scale(LabelBottom)},
                 Column.Caption, TextAlignment(Column.Alignment));
    if (Column.Id != SortColumn_) return;
    const wchar_t Glyph = SortDescending_ ? SortDownGlyph : SortUpGlyph;
    const RECT Box = HasTotal
                         ? RECT{ContentLeft, Scale(SortTop), ContentLeft + Scale(SortSlot - SortSlotRight), Height}
                         : RECT{ContentLeft, Scale(PlainSortTop), ContentRight - Scale(PlainSortRight), Height};
    // The application centers the chevron on the box's middle pixel with TA_CENTER. DT_CENTER
    // would place it one pixel further right in a box of odd width.
    SelectObject(Dc, Style_.Font(TFontRole::SortGlyph, Dpi));
    const UINT PreviousAlign = SetTextAlign(Dc, TA_CENTER | TA_TOP | TA_NOUPDATECP);
    ExtTextOutW(Dc, (Box.left + Box.right) / 2, Box.top, ETO_CLIPPED, &Box, &Glyph, 1, nullptr);
    SetTextAlign(Dc, PreviousAlign);
    SelectObject(Dc, LabelFont);
}

// Paints with the body font and transparent text background that Paint selected.
void TResourceTable::PaintRow(HDC Dc, std::size_t Row, const RECT& Bounds, const RECT& Area, bool Clipped,
                              Dcl::TDpi Dpi, bool Focused, const std::optional<TRowRange>& Selection)
{
    const auto Scale = [Dpi](int Logical) { return ScaleLength(Logical, Dpi); };
    const bool Selected = Selection && Selection->Contains(Row), Hot = HotRow_ == Row;
    const bool Group = Provider_.RowKind(Row) == TRowKind::Group;
    const auto ListTheme = ListTheme_.Get(Dpi);
    const bool Dark = Dcl::IsDarkModeEnabled();
    // Dark rows lie on one solid color, so their heat fills and dividers are composed over it
    // and filled solid.
    const COLORREF DarkRowColor = Selected || Hot ? DarkWash : PageColor();
    if (Dark) {
        if (Selected || Hot) FillSolid(Dc, Bounds, DarkRowColor);
    } else if (Selected) {
        // The rows of a selection share one rectangle, which each row draws its part of.
        const RECT Block{Bounds.left, RowBounds(Selection->First).top, Bounds.right, RowBounds(Selection->Last).bottom};
        DrawThemeBackground(ListTheme, Dc, LVP_LISTITEM, Focused ? LISS_SELECTED : LISS_SELECTEDNOTFOCUS, &Block,
                            &Bounds);
    } else if (Hot) {
        DrawThemeBackground(ListTheme, Dc, LVP_LISTITEM, LISS_HOT, &Bounds, nullptr);
    }
    // Heat fills lie over the row state, translucent in hot and selected rows. The application
    // leaves them out of data rows in high contrast and keeps the group rows' strip. The dark
    // heat has one opacity per level in every row state and leaves group rows clear.
    const bool ShowHeat = Group || !HighContrast();
    const BYTE HeatAlpha = Selected ? SelectedHeatAlpha : Hot ? HotHeatAlpha : NormalHeatAlpha;
    const auto Border = Style_.Color(Selected ? TColorRole::SelectedHeatBorder
                                     : Hot    ? TColorRole::HotHeatBorder
                                              : TColorRole::HeatBorder,
                                     Dpi);
    const auto Contended = Provider_.ContendedColumn();
    const int Overhang = TextOverhang(Style_.Font(TFontRole::Body, Dpi));
    const COLORREF RowTextColor = Selected ? SelectedTextColor(Dpi) : PageTextColor();

    std::array<const TTableColumn*, MaximumColumns> Shown{};
    std::size_t ShownCount = 0;
    for (const auto& Column : Columns_)
        if (Column.Visible) Shown[ShownCount++] = &Column;
    int Left = -ScrollX_;
    for (std::size_t Index = 0; Index < ShownCount; ++Index) {
        const auto& Column = *Shown[Index];
        const RECT Cell{Left, Bounds.top, Left + ColumnWidth(Column), Bounds.bottom};
        Left = Cell.right;
        if (Cell.right <= Area.left || Cell.left >= Area.right || (Clipped && !RectVisible(Dc, &Cell))) continue;
        const auto Text = CellContent(Row, Column);
        // Heat cells and the cell before a block of heat cells keep their right pixel for a
        // separator. The dark grid instead composes the same divider over the right pixel of
        // every cell. The contended resource's cells have a colored edge on both sides in both
        // modes, which continues the border of its header.
        const RECT Edge{Cell.right - 1, Cell.top, Cell.right, Cell.bottom};
        const bool RightSeparator = Dark || Column.Heat || (Index + 1 < ShownCount && Shown[Index + 1]->Heat);
        if (Dark) {
            COLORREF CellColor = DarkRowColor;
            if (Column.Heat && Text.Heat && Text.Heat->DarkLevel != HeatGroupIndex) {
                CellColor = ComposeColor(Style_.DarkHeatColor(Text.Heat->DarkLevel, Dpi), DarkRowColor,
                                         DarkHeatAlpha[Text.Heat->DarkLevel]);
                FillSolid(Dc, RECT{Cell.left, Cell.top, Edge.left, Cell.bottom}, CellColor);
            }
            FillSolid(Dc, Edge, ComposeColor(DarkDivider, CellColor, DarkDividerAlpha));
        } else {
            if (Column.Heat && Text.Heat && ShowHeat)
                Blend(Dc, RECT{Cell.left, Cell.top, Edge.left, Cell.bottom}, Style_.HeatColor(Text.Heat->Level, Dpi),
                      HeatAlpha);
            if (RightSeparator) FillSolid(Dc, Edge, Border);
        }
        if (Contended == Column.Id) {
            const auto Color = Style_.Color(TColorRole::ContendedBorder, Dpi);
            FillSolid(Dc, RECT{Cell.left, Cell.top, Cell.left + 1, Cell.bottom}, Color);
            FillSolid(Dc, Edge, Color);
        }

        if (Group) {
            if (!Column.Tree) continue;
            const auto Body = SelectObject(Dc, Style_.Font(TFontRole::Heading, Dpi));
            ::SetTextColor(Dc, Style_.Color(TColorRole::Heading, Dpi));
            DrawCellText(Dc,
                         RECT{Cell.left + Scale(GroupLeft), Cell.top + Scale(GroupTop),
                              Cell.right - Scale(CellRight) - Overhang, Cell.bottom - Scale(GroupBottom)},
                         Text.Text.View(), DT_LEFT);
            SelectObject(Dc, Body);
            continue;
        }
        const int ContentRight = RightSeparator ? Edge.left : Cell.right;
        const auto Mark = Text.Mark ? std::optional(MarkBounds(ContentRight, Bounds)) : std::nullopt;
        const int MarkedTextRight = ContentRight - Scale(MarkedTextReserve);
        const int TextRight = Mark && MarkedTextRight > Cell.left ? MarkedTextRight : ContentRight;
        RECT TextBounds{Cell.left + Scale(CellLeft) + Overhang, Cell.top + Scale(CellTop),
                        TextRight - Scale(CellRight) - Overhang, Cell.bottom - Scale(CellBottom)};
        if (Column.Tree) {
            if (Provider_.Expandable(Row)) {
                const auto Glyph = GlyphBounds(Cell.left, Bounds);
                DrawThemeBackground(TreeTheme_.Get(Dpi), Dc, Hot && HotGlyph_ ? TVP_HOTGLYPH : TVP_GLYPH,
                                    Provider_.Expanded(Row) ? GLPS_OPENED : GLPS_CLOSED, &Glyph, nullptr);
            }
            const int IndentedIconLeft =
                (Kind_ == TTableKind::List ? ListIconLeft : IconLeft) + Provider_.Depth(Row) * IconSize;
            if (Text.Icon.List) {
                // The icon is centered in its block and clipped to the cell.
                int IconWidth = 0, IconHeight = 0;
                ImageList_GetIconSize(Text.Icon.List, &IconWidth, &IconHeight);
                const int Block = Scale(IconSize);
                const auto Saved = SaveDC(Dc);
                IntersectClipRect(Dc, Cell.left, Cell.top, RightSeparator ? Edge.left : Cell.right, Cell.bottom);
                ImageList_Draw(Text.Icon.List, Text.Icon.Index, Dc, Cell.left + Scale(IndentedIconLeft) + (Block - IconWidth) / 2,
                               Cell.top + (Cell.bottom - Cell.top - IconHeight) / 2, ILD_TRANSPARENT);
                RestoreDC(Dc, Saved);
            }
            TextBounds.left = Cell.left + Scale(IndentedIconLeft + IconSize + CellLeft) + Overhang;
        }
        SelectObject(Dc, Style_.Font(Text.Dimmed ? TFontRole::DimmedBody : TFontRole::Body, Dpi));
        ::SetTextColor(Dc, Text.Dimmed && !HighContrast() ? DimmedTextColor() : RowTextColor);
        DrawCellText(Dc, TextBounds, Text.Text.View(), TextAlignment(Column.Alignment));
        if (Mark) {
            // The application aligns the glyph to the middle right of its box, before the
            // padding.
            RECT Box{Mark->left, Mark->top, Mark->right - Scale(MarkPadding), Mark->bottom};
            const wchar_t Glyph = FluentIcons() ? Text.Mark->Glyph : Text.Mark->LegacyGlyph;
            const auto Body = SelectObject(Dc, Style_.Font(TFontRole::CellMark, Dpi));
            const bool Highlighted = Text.Mark->HighlightWhenSelected && Selected && HighContrast();
            const auto MarkColor = Dcl::IsDarkModeEnabled() ? Text.Mark->DarkColor : Text.Mark->Color;
            const auto RowColor = ::SetTextColor(Dc, Highlighted ? Dcl::SystemColor(COLOR_HIGHLIGHTTEXT) : MarkColor);
            DrawTextW(Dc, &Glyph, 1, &Box, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            ::SetTextColor(Dc, RowColor);
            SelectObject(Dc, Body);
        }
    }
}

} // namespace TaskMambler
