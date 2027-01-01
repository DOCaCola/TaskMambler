#include "app/list_page.hpp"
#include "controls/palette.hpp"
#include "controls/painting.hpp"
#include "model/ui_text.hpp"
#include "app/select_columns_form.hpp"
#include <algorithm>
#include <functional>
#include <iterator>
#include <stdexcept>

namespace TaskMambler {
namespace {

// The Name column holds the rows' keys and cannot be hidden.
constexpr std::uint32_t NameColumn = 0;

Dcl::TPanel& AddLine(Dcl::TPanel& Page, Dcl::TAlign Align)
{
    auto& Line = Page.Create<Dcl::TPanel>();
    Line.SetBevelOuter(Dcl::TPanelBevel::None);
    Line.SetShowCaption(false);
    Line.SetBackgroundColor(Dcl::TSystemColor::Shadow);
    Line.SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, 1});
    Line.SetAlign(Align);
    Line.SetParent(&Page);
    return Line;
}

} // namespace

void TFittingGrid::Resize(Dcl::TPixelSize ClientSize)
{
    TDataGrid::Resize(ClientSize);
    Page_.FitColumns();
}

std::optional<Dcl::TControlHint> TFittingGrid::NameHintAt(Dcl::TPixelPoint Point) const
{
    const auto Cell = CellAt(Point);
    if (!Cell || Cell->Col != 0 || Cell->Row < 0) return {};
    auto Text = Page_.NameHint(Cell->Row);
    if (Text.empty()) return {};
    // DCL treats a literal pipe as the boundary between the short and long hint.
    std::ranges::replace(Text, L'|', L'\u2223');
    return Dcl::TControlHint{std::move(Text), PixelBounds(CellRect(*Cell)), std::nullopt,
                             static_cast<std::int64_t>(Page_.RowKey(Cell->Row)), 600};
}

std::optional<Dcl::TControlHint> TFittingGrid::GetHintAt(Dcl::TPixelPoint Point) const
{
    if (auto Tip = NameHintAt(Point)) return Tip;
    return TDataGrid::GetHintAt(Point);
}

bool TFittingGrid::NativeMessage(UINT Message, WPARAM WParam, LPARAM LParam, LRESULT& Result)
{
    // The grid opens its own label tip on hover. Don't put it on top of a process hint.
    if (Message == WM_MOUSEHOVER && NameHintAt({static_cast<short>(LOWORD(LParam)), static_cast<short>(HIWORD(LParam))}))
        return false;
    return TDataGrid::NativeMessage(Message, WParam, LParam, Result);
}

// A click on a row selects it again for following, also when it stayed selected and the
// grid raised no selection change.
bool TFittingGrid::Input(const Dcl::TCustomInput& Value)
{
    const bool Handled = TDataGrid::Input(Value);
    const int Focused = GetFocusedRow();
    if (Value.Kind == Dcl::TCustomInputKind::PointerDown && Focused >= GetTopRow()) {
        const auto Row = CellRect({GetLeftCol(), Focused});
        if (Value.ClientPosition.Y >= Row.top && Value.ClientPosition.Y < Row.bottom) Page_.TrackUserSelection();
    }
    return Handled;
}

// The page's rows as the grid's source. The row keys are the rows' identities.
class TListRowSource final : public Dcl::TDataGridSource {
public:
    explicit TListRowSource(TListPage& Page) : Page_(Page) {}
    int GetRowCount() const override { return Page_.RowCount(); }
    std::uint64_t GetRowId(int Row) const override { return Page_.RowKey(Row); }
    void GetValue(int Row, int Field, Dcl::TDataGridValue& Value) const override { Page_.CellValue(Row, Field, Value); }

private:
    TListPage& Page_;
};

TListPage::TListPage(Dcl::TConstructionKey Key, IPageHost& Host, std::wstring_view Name,
                     std::span<const TListColumnSpec> Specs, std::span<const std::wstring_view> ColumnGroups,
                     TListLayout Layout, const TListLayout& Defaults, bool& FitColumns)
    : TPanel(Key), Host_(Host), Specs_(Specs.begin(), Specs.end()), ColumnGroups_(ColumnGroups.begin(), ColumnGroups.end()),
      Layout_(std::move(Layout)), FitEnabled_(FitColumns),
      Grid_(Create<TFittingGrid>(*this)), Source_(std::make_shared<TListRowSource>(*this)),
      HeaderMenu_(Create<Dcl::TContextMenu>()), HideColumnItem_(HeaderMenu_.AddItem(Dcl::TMenuItemKind::Command))
{
    for (const auto& Column : Defaults.Columns)
        if (Column.Visible) DefaultColumns_.push_back(Column.Column);
    SetBevelOuter(Dcl::TPanelBevel::None);
    SetShowCaption(false);
    SetPadding({0, 7, 0, 0});
    ApplyPageColors();
    // The view panes are raw UI Automation elements, so screen readers pass them.
    SetAccessibleView(Dcl::TAccessibleViewMembership::Raw);
    AddLine(*this, Dcl::TAlign::Top);
    AddLine(*this, Dcl::TAlign::Bottom);

    Grid_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(Name)});
    Grid_.SetRowSelect(true);
    Grid_.SetMultiSelect(true);
    Grid_.SetSmoothScroll(Dcl::TDataGridScrollMode::Horizontal);
    // The Name column stays first and in view while the other columns scroll sideways.
    Grid_.SetLockFrozenColumns(true);
    Grid_.SetLabelTips(true);
    // Shows the columns' descriptions on their headings, wrapped at the 200 pixels.
    Grid_.SetShowHint(true);
    Grid_.SetHeaderHintWidth(200);
    // Tab moves from the rows to the column headers and on.
    Grid_.SetHeaderTabStop(true);
    ShowColumns();
    Grid_.SetAlign(Dcl::TAlign::Client);
    Grid_.SetParent(this);
    Grid_.GetOnKeyDown().Bind<&TListPage::KeyDown>(*this);
    Grid_.GetOnColumnClick().Bind<&TListPage::ColumnClicked>(*this);
    Grid_.GetOnColumnRightClick().Bind<&TListPage::ColumnRightClicked>(*this);
    Grid_.GetOnColumnMoved().Bind<&TListPage::ColumnMoved>(*this);
    Grid_.GetOnColumnResized().Bind<&TListPage::ColumnResized>(*this);
    Grid_.GetOnSelectionChange().Bind<&TListPage::SelectionChanged>(*this);
    Grid_.GetOnScroll().Bind<&TListPage::Scrolled>(*this);

    HideColumnItem_.SetCaption(UiText(IDS_HIDE_COLUMN));
    HideColumnItem_.GetOnClick().Bind<&TListPage::HideColumnClicked>(*this);
    auto& SelectItem = HeaderMenu_.AddItem(Dcl::TMenuItemKind::Command);
    SelectItem.SetCaption(UiText(IDS_SELECT_COLUMNS_MENU));
    SelectItem.GetOnClick().Bind<&TListPage::SelectColumnsClicked>(*this);
}

void TListPage::ShowColumns()
{
    std::vector<std::uint32_t> Shown;
    std::vector<Dcl::TDataGridColumn> Columns;
    for (const auto& Column : Layout_.Columns) {
        if (!Column.Visible) continue;
        const auto& Spec = Specs_[Column.Column];
        // The grid keeps a column at least one pixel wide.
        Columns.push_back({.Caption = std::wstring(Spec.Caption), .Width = std::max(Column.Width, 1), .MinWidth = 1,
                           .Alignment = Spec.Alignment, .Frozen = Column.Column == NameColumn,
                           .Field = static_cast<int>(Column.Column),
                           .ImageField = Column.Column == NameColumn ? ImageField() : -1,
                           .Hint = std::wstring(Spec.Hint)});
        Shown.push_back(Column.Column);
    }
    // The displayed cells are stored by column index, which then names other columns.
    if (Shown != Shown_) Displayed_.clear();
    Shown_ = std::move(Shown);
    Grid_.SetColumns(Dcl::TDataGridColumns(std::span<const Dcl::TDataGridColumn>(Columns)));
    const auto Index = [&](std::uint32_t Id) {
        return static_cast<int>(std::ranges::find(Shown_, Id) - Shown_.begin());
    };
    Grid_.SetSortIndicator(Index(Layout_.SortColumn),
                           Layout_.SortDescending ? Dcl::TListSortIndicator::Descending : Dcl::TListSortIndicator::Ascending);
    // Typing finds a row by its Name.
    Grid_.SetSearchColumn(Index(NameColumn));
}

// Columns the hardware lacks are not offered and keep their visibility, after the others.
void TListPage::ShowColumnsInOrder(std::span<const std::uint32_t> Order)
{
    std::vector<TColumnLayout<std::uint32_t>> Columns;
    for (const auto Id : Order) {
        auto Column = *std::ranges::find(Layout_.Columns, Id, &TColumnLayout<std::uint32_t>::Column);
        Column.Visible = true;
        Columns.push_back(Column);
    }
    for (auto Column : Layout_.Columns) {
        if (std::ranges::find(Order, Column.Column) != Order.end()) continue;
        Column.Visible = Column.Visible && !ColumnAvailable(Column.Column);
        Columns.push_back(Column);
    }
    Layout_.Columns = std::move(Columns);
    ShowColumns();
    FitColumns();
}

// The column width budget is the list's outer width less room for a vertical scroll bar, whether
// the list shows one or not, so a scroll bar that comes or goes changes no width. Without a fill
// column the first flexible column in display order fills. The flexible columns shrink together
// from FlexibleWidth to half of it before the fill columns go below that width, and the
// shrinkable column gives way last. Fixed columns keep their width even when the columns then
// exceed the page. The page fits in logical pixels, the grid's unit for column widths.
void TListPage::FitColumns()
{
    if (!FitEnabled_) return;
    const auto Handle = Grid_.GetHandle();
    const auto Dpi = GetDpiForWindow(Handle);
    RECT Bounds{};
    GetWindowRect(Handle, &Bounds);
    const int Available = MulDiv(Bounds.right - Bounds.left - GetSystemMetricsForDpi(SM_CXVSCROLL, Dpi), 96, static_cast<int>(Dpi));

    std::vector<int> FitWidths;
    int FlexibleCount = 0, FillCount = 0, Fixed = 0, Remaining = Available;
    for (const auto Id : Shown_) {
        const int Width = Specs_[Id].FitWidth;
        FitWidths.push_back(Width);
        if (Width == FlexibleWidth)
            ++FlexibleCount;
        else if (Width == FillWidth)
            ++FillCount;
        else {
            Remaining -= Width;
            if (Width != ShrinkableWidth) Fixed += Width;
        }
    }
    if (FillCount == 0 && FlexibleCount > 0) {
        *std::ranges::find(FitWidths, FlexibleWidth) = FillWidth;
        --FlexibleCount;
        FillCount = 1;
    }
    constexpr int Minimum = FlexibleWidth / 2;
    int Flexible = FlexibleWidth, Fill = Minimum;
    if (FillCount > 0) {
        const auto FillFor = [&](int FlexibleShare) {
            return static_cast<int>(static_cast<float>(Remaining - FlexibleShare * FlexibleCount) /
                                    static_cast<float>(FillCount));
        };
        Fill = FillFor(Flexible);
        while (Fill < Flexible && Flexible > Minimum) Fill = FillFor(--Flexible);
        Fill = std::max(Fill, Minimum);
    }
    const int Others = Fixed + Flexible * FlexibleCount + Fill * FillCount;
    constexpr int ShrinkableFloor = ShrinkableWidth - ShrinkableWidth / 4;
    int Shrinkable = ShrinkableWidth;
    while (Shrinkable + Others > Available && Shrinkable > ShrinkableFloor) --Shrinkable;

    bool Changed = false;
    for (std::size_t Index = 0; Index < FitWidths.size(); ++Index) {
        int Width = FitWidths[Index];
        switch (Width) {
        case FillWidth: Width = Fill; break;
        case FlexibleWidth: Width = Flexible; break;
        case ShrinkableWidth: Width = Shrinkable; break;
        default: break;
        }
        auto& Column = *std::ranges::find(Layout_.Columns, Shown_[Index], &TColumnLayout<std::uint32_t>::Column);
        Changed = Changed || Column.Width != Width;
        Column.Width = Width;
    }
    if (!Changed) return;
    ShowColumns();
    StoreLayout();
}

void TListPage::SetFitWidth(std::uint32_t Column, int Width)
{
    Specs_[Column].FitWidth = Width;
    FitColumns();
}

TListPage::TSelectionKeys TListPage::SelectionKeys() const
{
    TSelectionKeys Keys;
    for (const auto Row : Grid_.GetSelectedRows()) Keys.Selected.push_back(RowKey(Row));
    std::ranges::sort(Keys.Selected);
    const auto Focused = Grid_.GetFocusedRow();
    if (Focused >= 0) Keys.Focused = RowKey(Focused);
    return Keys;
}

void TListPage::RowsChanged(const TSelectionKeys& Keep)
{
    Sort();
    const int Count = RowCount();
    std::vector<std::uint64_t> Order(static_cast<std::size_t>(Count));
    for (int Row = 0; Row < Count; ++Row) Order[static_cast<std::size_t>(Row)] = RowKey(Row);
    std::vector<int> Selected;
    int NewFocus = -1;
    if (!Keep.Selected.empty() || Keep.Focused) {
        for (int Row = 0; Row < Count; ++Row) {
            const auto Key = Order[static_cast<std::size_t>(Row)];
            if (std::ranges::binary_search(Keep.Selected, Key)) Selected.push_back(Row);
            if (Keep.Focused == Key) NewFocus = Row;
        }
    }
    // The followed row's distance from the top of the view, read while the grid still shows
    // the previous rows.
    std::optional<int> Offset;
    if (NewFocus >= 0 && Keep.Focused == Followed_ && KeepsFollowedRowInPlace()) {
        const int OldRow = static_cast<int>(std::ranges::find(Order_, *Keep.Focused) - Order_.begin());
        if (OldRow < static_cast<int>(Order_.size()) && !RowOutOfView(OldRow)) Offset = OldRow - Grid_.GetTopRow();
    }
    const bool Reveal =
        !Offset && NewFocus >= 0 && Keep.Focused == Followed_ && PassedEarlierRow(*Keep.Focused, NewFocus, Order);
    Order_ = std::move(Order);
    // Compare the old view with the final one. Scrolling after the refresh would first
    // invalidate every line when a process entered or left above the view.
    if (Offset)
        Grid_.RefreshSource(std::max(NewFocus - *Offset, 0));
    else
        Grid_.SetSource(Source_);
    Grid_.SetSelectedRows(Selected);
    if (NewFocus >= 0) Grid_.SetFocusedRow(NewFocus);
    // As LVM_ENSUREVISIBLE in a report list, which leaves the horizontal position alone.
    if (Reveal) Grid_.EnsureRowVisible(NewFocus);
    RedrawChangedRows();
    Grid_.RefreshHint();
    UpdateRowMenu();
    if (Selected.size() != Keep.Selected.size()) Host_.PageStateChanged();
}

// Track whether a row passed a surviving predecessor during a sort. Rows that only move because
// others pass them or come and go keep the view where it is.
bool TListPage::PassedEarlierRow(std::uint64_t Key, int NewRow, std::span<const std::uint64_t> Order) const
{
    const auto Old = std::ranges::find(Order_, Key);
    std::unordered_map<std::uint64_t, int> NewRows;
    for (int Row = 0; Row < static_cast<int>(Order.size()); ++Row) NewRows.emplace(Order[static_cast<std::size_t>(Row)], Row);
    return std::any_of(Order_.begin(), Old, [&](std::uint64_t Earlier) {
        const auto Found = NewRows.find(Earlier);
        return Found != NewRows.end() && Found->second > NewRow;
    });
}

void TListPage::RedrawChangedRows()
{
    RECT Client{};
    GetClientRect(Grid_.GetHandle(), &Client);
    const int Top = Grid_.GetTopRow();
    // The row at the bottom edge, which may be partly visible, or none below the last row.
    const auto Bottom = Grid_.CellAt({0, Client.bottom - 1});
    const int End = Bottom ? Bottom->Row + 1 : RowCount();
    ChangedCells_.clear();
    for (int Row = Top; Row < End; ++Row) UpdateDisplayedRow(Row);
    std::erase_if(Displayed_, [&](const auto& Entry) {
        const int Row = Entry.second.Row;
        return Row < Top || Row >= End || Order_[static_cast<std::size_t>(Row)] != Entry.first;
    });
    if (!ChangedCells_.empty()) Grid_.UpdateCellValues(ChangedCells_);
}

// An unstyled grid can skip painting rows that kept their screen position when their
// indices changed. Keep that optimization when there are no marks to draw.
void TListPage::SetRowStyling(bool Active)
{
    auto& Event = Grid_.GetOnCellStyle();
    if (Active == (Event.GetBindingKind() != Dcl::TEventBindingKind::Empty)) return;
    if (Active)
        Event.Bind<&TListPage::StyleCell>(*this);
    else
        Event.Clear();
}

void TListPage::StyleCell(Dcl::TComponent&, Dcl::TDataGridCellStyle& Style)
{
    if (Style.SourceRow < 0 || Style.Selected) return;
    const auto Appearance = RowAppearance(Style.SourceRow);
    if (Appearance == TRowAppearance::Normal) return;
    if (HighContrast()) {
        Style.Bold = Appearance == TRowAppearance::New;
        Style.Italic = Appearance == TRowAppearance::Exited;
    } else if (Appearance == TRowAppearance::Exited) {
        const bool Dark = Dcl::IsDarkModeEnabled();
        Style.Background = Dark ? RGB(94, 38, 38) : RGB(255, 211, 211);
        Style.TextColor = Dark ? RGB(192, 192, 192) : RGB(92, 92, 92);
    } else {
        Style.Background = Dcl::IsDarkModeEnabled() ? RGB(30, 78, 45) : RGB(201, 244, 207);
    }
}

void TListPage::UpdateDisplayedRow(int Row)
{
    // A row that came into view since the last refresh is repainted whole. The grid painted
    // it then with the data of that refresh.
    const auto [Entry, Inserted] = Displayed_.try_emplace(Order_[static_cast<std::size_t>(Row)]);
    auto& Displayed = Entry->second;
    Displayed.Row = Row;
    const auto Appearance = RowAppearance(Row);
    const bool RepaintRow = Inserted || Displayed.Appearance != Appearance;
    Displayed.Appearance = Appearance;
    const auto Image = RowIcon(Row);
    const bool ImageChanged = Displayed.Image != Image;
    Displayed.Image = Image;
    Displayed.Cells.resize(Shown_.size());
    for (std::size_t Index = 0; Index < Shown_.size(); ++Index) {
        Cell_.clear();
        FormatCell(Row, Shown_[Index], Cell_);
        const auto Hash = std::hash<std::wstring>{}(Cell_);
        const bool Changed = Displayed.Cells[Index] != Hash || (ImageChanged && Shown_[Index] == NameColumn);
        Displayed.Cells[Index] = Hash;
        if (Changed && !RepaintRow) ChangedCells_.push_back({static_cast<int>(Index), Row});
    }
    if (RepaintRow) Grid_.InvalidateRow(Row);
}

void TListPage::SetRowMenu(Dcl::TContextMenu& Menu)
{
    RowMenu_ = &Menu;
    UpdateRowMenu();
}

// A right click selects the row under the pointer before the grid asks for its menu, so
// the menu follows the selection that it acts on.
void TListPage::UpdateRowMenu()
{
    if (!RowMenu_) return;
    Grid_.SetContextMenu(RowMenuAvailable() ? Dcl::TComponentRef<Dcl::TContextMenu>(*RowMenu_)
                                          : Dcl::TComponentRef<Dcl::TContextMenu>{});
}

void TListPage::SelectKeys(std::span<const std::uint64_t> Keys)
{
    std::vector<int> Rows;
    for (int Row = 0; Row < RowCount(); ++Row)
        if (std::ranges::find(Keys, RowKey(Row)) != Keys.end()) Rows.push_back(Row);
    Grid_.SetSelectedRows(Rows);
    // Focusing a row shows it.
    if (!Rows.empty()) Grid_.SetFocusedRow(Rows.front());
    ::SetFocus(Grid_.GetHandle());
    TrackUserSelection();
    Host_.PageStateChanged();
}

void TListPage::CellValue(int Row, int Field, Dcl::TDataGridValue& Value)
{
    if (Field == ImageField()) {
        Value.Integer = RowIcon(Row).Index;
        return;
    }
    Cell_.clear();
    FormatCell(Row, static_cast<std::uint32_t>(Field), Cell_);
    Value.Text = Cell_;
}

void TListPage::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TPanel::PresentationChanged(Change);
    ApplyPageColors();
}

// The application sets the list's background and text colors itself.
void TListPage::ApplyPageColors()
{
    SetBackgroundColor(PageBackground());
    Grid_.SetBackgroundColor(PageBackground());
    Grid_.SetTextColor(PageText());
}

std::wstring TListPage::CopyText() const
{
    return TableText(Grid_.GetSelectedRows(),
                     [this](int Row, std::uint32_t Column, std::wstring& Text) { FormatCell(Row, Column, Text); });
}

void TListPage::SetAllExpanded(bool)
{
    throw std::logic_error("List pages have no expandable rows.");
}

void TListPage::KeyDown(Dcl::TComponent&, Dcl::TKeyEventArgs& Args)
{
    if (Args.Key != VK_DELETE || Args.Shift != Dcl::TShiftState{}) return;
    DeletePressed();
    Args.Key = 0;
}

void TListPage::ColumnClicked(Dcl::TComponent&, int Column, bool& Handled)
{
    Handled = true;
    const auto Id = Shown_[static_cast<std::size_t>(Column)];
    if (Id == Layout_.SortColumn)
        Layout_.SortDescending = !Layout_.SortDescending;
    else
        Layout_ = {std::move(Layout_.Columns), Id, Specs_[Id].Numeric};
    const auto Keep = SelectionKeys();
    ShowColumns();
    StoreLayout();
    RowsChanged(Keep);
}

void TListPage::ColumnRightClicked(Dcl::TComponent&, int Column, Dcl::TPixelPoint ScreenPoint)
{
    MenuColumn_ = Column;
    HideColumnItem_.SetEnabled(Shown_[static_cast<std::size_t>(Column)] != NameColumn);
    HeaderMenu_.Popup(Host_.Form(), ScreenPoint);
}

// The layout lists the shown columns in the grid's new order, each at the place of a shown
// column, so hidden columns keep their places.
void TListPage::ColumnMoved(Dcl::TComponent&, const Dcl::TGridMovedArgs& Args)
{
    auto Reordered = Shown_;
    const auto Moved = Reordered[static_cast<std::size_t>(Args.From)];
    Reordered.erase(Reordered.begin() + Args.From);
    Reordered.insert(Reordered.begin() + Args.To, Moved);
    std::vector<TColumnLayout<std::uint32_t>> ShownLayouts;
    for (const auto Id : Reordered)
        ShownLayouts.push_back(*std::ranges::find(Layout_.Columns, Id, &TColumnLayout<std::uint32_t>::Column));
    std::size_t Next = 0;
    for (auto& Column : Layout_.Columns)
        if (Column.Visible) Column = ShownLayouts[Next++];
    ShowColumns();
    StoreLayout();
    FitColumns();
}

// The application turns fitting off when the user finishes dragging a divider.
void TListPage::ColumnResized(Dcl::TComponent&, int Column, int Width)
{
    FitEnabled_ = false;
    const auto Id = Shown_[static_cast<std::size_t>(Column)];
    std::ranges::find(Layout_.Columns, Id, &TColumnLayout<std::uint32_t>::Column)->Width = Width;
    StoreLayout();
}

void TListPage::SelectionChanged(Dcl::TComponent&)
{
    TrackUserSelection();
    UpdateRowMenu();
    Host_.PageStateChanged();
}

void TListPage::TrackUserSelection()
{
    if (!FollowsFocusedRow()) return;
    const int Focused = Grid_.GetFocusedRow();
    const auto Selected = Grid_.GetSelectedRows();
    if (Focused >= 0 && std::ranges::find(Selected, Focused) != Selected.end())
        Followed_ = RowKey(Focused);
    else
        Followed_.reset();
}

// Scrolling the followed row out of view ends the following.
void TListPage::Scrolled(Dcl::TComponent&, Dcl::TDataGridScrollMode Axes)
{
    if (Axes == Dcl::TDataGridScrollMode::Horizontal) return;
    Grid_.RefreshHint();
    if (!Followed_) return;
    const auto Followed = std::ranges::find(Order_, *Followed_);
    if (Followed == Order_.end() || RowOutOfView(static_cast<int>(Followed - Order_.begin()))) Followed_.reset();
}

bool TListPage::RowOutOfView(int Row) const
{
    if (Row < Grid_.GetTopRow()) return true;
    RECT Client{};
    GetClientRect(Grid_.GetHandle(), &Client);
    return Grid_.CellRect({Grid_.GetLeftCol(), Row}).top >= Client.bottom;
}

void TListPage::HideColumnClicked(Dcl::TComponent&)
{
    const auto Id = Shown_[static_cast<std::size_t>(MenuColumn_)];
    std::ranges::find(Layout_.Columns, Id, &TColumnLayout<std::uint32_t>::Column)->Visible = false;
    ShowColumns();
    StoreLayout();
    FitColumns();
}

// Select columns offers the columns the hardware has, describes each by its heading's hint
// and shows every change at once. Cancel restores the layout the page had before.
void TListPage::SelectColumnsClicked(Dcl::TComponent&)
{
    const auto Available = [this](std::uint32_t Id) { return ColumnAvailable(Id); };
    std::vector<TColumnChoice> Columns;
    for (std::uint32_t Id = 0; Id < Specs_.size(); ++Id) {
        if (!Available(Id)) continue;
        const auto& Spec = Specs_[Id];
        Columns.push_back({Id, Spec.Caption, Spec.Hint.empty() ? Spec.About : Spec.Hint, Spec.Group});
    }
    TColumnSelection Selection{Columns, ColumnGroups_, {}, {}};
    std::ranges::copy_if(Shown_, std::back_inserter(Selection.Shown), Available);
    std::ranges::copy_if(DefaultColumns_, std::back_inserter(Selection.Defaults), Available);

    const auto Before = Layout_;
    const bool Accepted = AskColumns(Host_.Form(), std::move(Selection),
                                     [this](std::span<const std::uint32_t> Order) { ShowColumnsInOrder(Order); });
    if (!Accepted) {
        Layout_ = Before;
        ShowColumns();
    }
    StoreLayout();
}

} // namespace TaskMambler
