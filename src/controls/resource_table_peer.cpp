#include "controls/resource_table_peer.hpp"
#include "model/ui_text.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace TaskMambler {

using Dcl::TAccessibleChangeKind;
using Dcl::TAccessibleOperation;
using Dcl::TAccessiblePartId;
using Dcl::TAccessiblePattern;
using Dcl::TAccessiblePatternSet;
using Dcl::TAccessibleReference;
using Dcl::TAccessibleRole;
using Dcl::TAccessibleSnapshot;

TResourceTablePeer::TResourceTablePeer(TResourceTable& Table)
    : TWinControlAccessiblePeer(Table,
                                Table.Kind_ == TTableKind::List ? TAccessibleRole::List : TAccessibleRole::Pane,
                                true, false),
      Table_(Table)
{
    if (Table_.Kind_ != TTableKind::List) {
        Grid_ = NewPartId();
        Parts_.emplace(Grid_, TPart{TPartKind::Grid, 0, {}});
        Header_ = NewPartId();
        Parts_.emplace(Header_, TPart{TPartKind::Header, 0, {}});
        for (std::size_t Column = 0; Column < Table_.Columns_.size(); ++Column) {
            HeaderItems_[Column] = NewPartId();
            Totals_[Column] = NewPartId();
            Parts_.emplace(HeaderItems_[Column], TPart{TPartKind::HeaderItem, Column, {}});
            Parts_.emplace(Totals_[Column], TPart{TPartKind::Total, Column, {}});
        }
    }
    Synchronize();
}

TResourceTablePeer::~TResourceTablePeer()
{
    Table_.Peer_ = nullptr;
}

void TResourceTablePeer::RowsChanged()
{
    Synchronize();
    Changed(TAccessibleChangeKind::Structure);
}

void TResourceTablePeer::Changed(TAccessibleChangeKind Kind)
{
    const Dcl::TAccessibleChange Change{0, Kind};
    PublishChanges(std::span(&Change, 1));
}

void TResourceTablePeer::Synchronize()
{
    ++Generation_;
    const auto& Provider = Table_.Provider_;
    const auto Count = Table_.RowCount();
    const auto Columns = Table_.Columns_.size();
    Order_.resize(Count);
    // The innermost row of each tree level above the current row.
    std::vector<TAccessiblePartId> Ancestors;
    TAccessiblePartId Group = Grid_;
    for (std::size_t Index = 0; Index < Count; ++Index) {
        const bool IsGroup = Provider.RowKind(Index) == TRowKind::Group;
        const TRowIdentity Identity{Provider.Key(Index), IsGroup ? -1 : Provider.Depth(Index)};
        auto [Entry, Added] = Rows_.try_emplace(Identity);
        auto& Parts = Entry->second;
        if (Added) {
            Parts.Row = NewPartId();
            Parts_.emplace(Parts.Row, TPart{TPartKind::Row, 0, Identity});
            for (std::size_t Column = 0; Column < Columns && !IsGroup; ++Column) {
                Parts.Cells[Column] = NewPartId();
                Parts_.emplace(Parts.Cells[Column], TPart{TPartKind::Cell, Column, Identity});
                if (!Table_.Columns_[Column].Marked) continue;
                Parts.Marks[Column] = NewPartId();
                Parts_.emplace(Parts.Marks[Column], TPart{TPartKind::Mark, Column, Identity});
            }
        }
        Parts.Index = Index;
        Parts.Generation = Generation_;
        if (IsGroup) {
            Parts.Parent = Grid_;
            Group = Parts.Row;
            Ancestors.clear();
        } else {
            const auto Depth = static_cast<std::size_t>(Identity.Depth);
            Ancestors.resize(Depth);
            Parts.Parent = Depth == 0 ? Group : Ancestors[Depth - 1];
            Ancestors.push_back(Parts.Row);
        }
        Order_[Index] = &Parts;
    }
    for (auto Entry = Rows_.begin(); Entry != Rows_.end();) {
        if (Entry->second.Generation == Generation_) {
            ++Entry;
            continue;
        }
        Parts_.erase(Entry->second.Row);
        if (Entry->first.Depth >= 0) {
            for (std::size_t Column = 0; Column < Columns; ++Column) {
                Parts_.erase(Entry->second.Cells[Column]);
                if (Table_.Columns_[Column].Marked) Parts_.erase(Entry->second.Marks[Column]);
            }
        }
        Entry = Rows_.erase(Entry);
    }
}

TAccessibleReference TResourceTablePeer::Reference(TAccessiblePartId Part) const
{
    return TAccessibleReference{Dcl::TComponentRef<Dcl::TComponent>(Table_), Part};
}

RECT TResourceTablePeer::CellBounds(std::size_t Row, std::size_t Column) const
{
    const auto RowBounds = Table_.RowBounds(Row);
    const auto Header = Table_.HeaderItemBounds(Column);
    return RECT{Header.left, RowBounds.top, Header.right, RowBounds.bottom};
}

Dcl::TAccessibleScroll TResourceTablePeer::ScrollState() const
{
    const auto Axis = [](int Content, int View, int Position, double& Percent, double& ViewSize, bool& Scrollable) {
        Scrollable = Content > View;
        Percent = Scrollable ? 100.0 * Position / (Content - View) : -1;
        ViewSize = Scrollable ? 100.0 * View / Content : 100;
    };
    const auto Viewport = Table_.RowsViewport();
    Dcl::TAccessibleScroll Scroll;
    Axis(Table_.ContentWidth(), Viewport.right - Viewport.left, Table_.ScrollX_, Scroll.HorizontalPercent,
         Scroll.HorizontalViewSize, Scroll.HorizontalScrollable);
    Axis(Table_.ContentHeight(), Viewport.bottom - Viewport.top, Table_.ScrollY_, Scroll.VerticalPercent,
         Scroll.VerticalViewSize, Scroll.VerticalScrollable);
    return Scroll;
}

int TResourceTablePeer::VisibleColumnIndex(std::size_t Column) const
{
    return static_cast<int>(std::count_if(Table_.Columns_.begin(), Table_.Columns_.begin() + Column,
                                          [](const TTableColumn& Value) { return Value.Visible; }));
}

const TCellMark* TResourceTablePeer::CellMark(std::size_t Row, std::size_t Column) const
{
    TCellText Cell;
    Table_.Provider_.FormatCell(Row, Table_.Columns_[Column].Id, Cell);
    return Cell.Mark;
}

std::wstring TResourceTablePeer::RowName(std::size_t Row) const
{
    const auto& Provider = Table_.Provider_;
    TShortText Name;
    const bool Named = Provider.FormatAccessibleName(Row, Name);
    if (Provider.RowKind(Row) == TRowKind::Group) {
        TShortText Caption;
        Provider.FormatGroup(Row, Caption);
        return std::wstring(Named ? Name.View() : Caption.View());
    }
    TCellText Cell;
    Provider.FormatCell(Row, Table_.TreeColumnId(), Cell);
    const auto Text = Named ? Name.View() : Cell.Text.View();
    const auto Type = Provider.RowTypeName(Row);
    return Type.empty() ? std::wstring(Text) : std::format(L"{}: {}", Type, Text);
}

std::wstring TResourceTablePeer::RowAutomationId(std::size_t Row) const
{
    const auto& Identity = Parts_.at(Order_[Row]->Row).Row;
    return std::format(L"{}:{}", Identity.Key, Identity.Depth);
}

bool TResourceTablePeer::RowFocused(std::size_t Row) const
{
    return Table_.Selected_ == Row && GetFocus() == Table_.GetHandle() && !Table_.HeaderKeyFocus_;
}

TAccessiblePatternSet TResourceTablePeer::RowPatterns(std::size_t Row) const
{
    const auto& Provider = Table_.Provider_;
    TAccessiblePatternSet Patterns{TAccessiblePattern::ScrollItem, TAccessiblePattern::VirtualizedItem};
    if (Provider.RowKind(Row) == TRowKind::Group) {
        Patterns.Add(TAccessiblePattern::Value);
        Patterns.Add(TAccessiblePattern::ItemContainer);
        return Patterns;
    }
    Patterns.Add(TAccessiblePattern::SelectionItem);
    if (Table_.Kind_ == TTableKind::List) return Patterns;
    Patterns.Add(TAccessiblePattern::ExpandCollapse);
    if (Provider.Expandable(Row)) Patterns.Add(TAccessiblePattern::ItemContainer);
    return Patterns;
}

TAccessibleSnapshot TResourceTablePeer::ReadRow(const TRowParts& Row) const
{
    const auto& Provider = Table_.Provider_;
    TAccessibleSnapshot Snapshot;
    SetBounds(Snapshot, Table_.RowBounds(Row.Index), Table_.RowsViewport());
    Snapshot.Name = RowName(Row.Index);
    Snapshot.AutomationId = RowAutomationId(Row.Index);
    if (Provider.RowKind(Row.Index) == TRowKind::Group) {
        TShortText Caption;
        Provider.FormatGroup(Row.Index, Caption);
        Snapshot.Role = TAccessibleRole::Group;
        Snapshot.Value = Caption.View();
        Snapshot.ReadOnly = true;
        return Snapshot;
    }
    Snapshot.Focusable = true;
    Snapshot.Selected = Table_.Selected_ == Row.Index;
    Snapshot.Focused = RowFocused(Row.Index);
    if (Table_.Kind_ == TTableKind::List) {
        Snapshot.Role = TAccessibleRole::ListItem;
        return Snapshot;
    }
    Snapshot.Role = TAccessibleRole::TreeItem;
    Snapshot.Expand = !Provider.Expandable(Row.Index) ? Dcl::TAccessibleExpandState::Leaf
                      : Provider.Expanded(Row.Index)  ? Dcl::TAccessibleExpandState::Expanded
                                                      : Dcl::TAccessibleExpandState::Collapsed;
    return Snapshot;
}

TAccessiblePatternSet TResourceTablePeer::GetPatterns(TAccessiblePartId Part) const
{
    if (Part == 0 && Grid_ != 0) return TWinControlAccessiblePeer::GetPatterns(0);
    if (Part == Grid_) {
        auto Patterns = TWinControlAccessiblePeer::GetPatterns(0);
        Patterns.Add(TAccessiblePattern::Selection);
        Patterns.Add(TAccessiblePattern::ItemContainer);
        Patterns.Add(TAccessiblePattern::Scroll);
        if (Grid_ != 0) {
            Patterns.Add(TAccessiblePattern::Grid);
            Patterns.Add(TAccessiblePattern::Table);
        }
        return Patterns;
    }
    const auto& Target = Parts_.at(Part);
    switch (Target.Kind) {
    case TPartKind::HeaderItem:
        return {TAccessiblePattern::Invoke};
    case TPartKind::Total:
        return {TAccessiblePattern::Value};
    case TPartKind::Row:
        return RowPatterns(Row(Target).Index);
    case TPartKind::Cell:
        return {TAccessiblePattern::Value, TAccessiblePattern::GridItem, TAccessiblePattern::TableItem,
                TAccessiblePattern::ScrollItem};
    case TPartKind::Grid:
    case TPartKind::Header:
    case TPartKind::Mark:
        break;
    }
    return {};
}

TAccessibleSnapshot TResourceTablePeer::ReadState(TAccessiblePartId Part) const
{
    if (Part == 0 && Grid_ != 0) {
        // The view pane holds the header and the data grid. The page names the table after the
        // pane, and the pane repeats its name as help text. The pane is a raw element.
        auto Snapshot = TWinControlAccessiblePeer::ReadState(0);
        Snapshot.HelpText = UiText(IDS_VIEW_2);
        Snapshot.View = Dcl::TAccessibleViewMembership::Raw;
        Snapshot.Focusable = false;
        Snapshot.Focused = false;
        return Snapshot;
    }
    if (Part == Grid_) {
        // The list itself, or the data grid below the header, named as the scroll viewer.
        auto Snapshot = TWinControlAccessiblePeer::ReadState(0);
        Snapshot.SelectionPolicy = {false, false};
        Snapshot.Scroll = ScrollState();
        if (Grid_ != 0) {
            const auto Client = Table_.ClientRect();
            const RECT Below{0, Table_.HeaderHeight(), Client.right, Client.bottom};
            Snapshot.Role = TAccessibleRole::DataGrid;
            Snapshot.Name = UiText(IDS_LIST_OF_ITEMS);
            Snapshot.Focusable = true;
            Snapshot.Focused = GetFocus() == Table_.GetHandle() && !Table_.Selected_ && !Table_.HeaderKeyFocus_;
            SetBounds(Snapshot, Below, Below);
            Snapshot.Grid = Dcl::TAccessibleGrid{static_cast<int>(Table_.RowCount()),
                                                 VisibleColumnIndex(Table_.Columns_.size())};
            Snapshot.TableOrder = Dcl::TAccessibleTableOrder::RowMajor;
            for (std::size_t Column = 0; Column < Table_.Columns_.size(); ++Column)
                if (Table_.Columns_[Column].Visible) Snapshot.ColumnHeaders.push_back(Reference(HeaderItems_[Column]));
        }
        return Snapshot;
    }
    const auto& Target = Parts_.at(Part);
    const auto& Columns = Table_.Columns_;
    const RECT HeaderClip{0, 0, Table_.RowsViewport().right, Table_.HeaderHeight()};
    TAccessibleSnapshot Snapshot;
    switch (Target.Kind) {
    case TPartKind::Grid:
        break;
    case TPartKind::Header:
        Snapshot.Role = TAccessibleRole::Header;
        // The application names its header bar and repeats the name as help text. Its header bar
        // is a control element that is not content.
        Snapshot.Name = UiText(IDS_COLUMN_HEADER);
        Snapshot.HelpText = UiText(IDS_COLUMN_HEADER);
        Snapshot.View = Dcl::TAccessibleViewMembership::Control;
        SetBounds(Snapshot, HeaderClip, HeaderClip);
        break;
    case TPartKind::HeaderItem: {
        const auto& Column = Columns[Target.Column];
        Snapshot.Role = TAccessibleRole::HeaderItem;
        Snapshot.Name = Column.Caption;
        if (Column.Id == Table_.SortColumn_)
            Snapshot.Name += Table_.SortDescending_ ? UiText(IDS_SORTED_DESCENDING) : UiText(IDS_SORTED_ASCENDING);
        Snapshot.HelpText = Column.Description;
        Snapshot.Focusable = true;
        Snapshot.Focused =
            Table_.HeaderKeyFocus_ && Table_.KeyColumn_ == Target.Column && GetFocus() == Table_.GetHandle();
        SetBounds(Snapshot, Table_.HeaderItemBounds(Target.Column), HeaderClip);
        break;
    }
    case TPartKind::Total: {
        TCellText Total;
        Table_.Provider_.FormatTotal(Columns[Target.Column].Id, Total);
        Snapshot.Role = TAccessibleRole::Edit;
        Snapshot.Name = Total.Text.View();
        Snapshot.Value = Total.Text.View();
        Snapshot.ReadOnly = true;
        SetBounds(Snapshot, Table_.HeaderItemBounds(Target.Column), HeaderClip);
        break;
    }
    case TPartKind::Row:
        return ReadRow(Row(Target));
    case TPartKind::Cell: {
        const auto& Parts = Row(Target);
        TCellText Cell;
        Table_.Provider_.FormatCell(Parts.Index, Columns[Target.Column].Id, Cell);
        Snapshot.Role = TAccessibleRole::Edit;
        Snapshot.Name = Columns[Target.Column].Caption;
        Snapshot.Value = Cell.Text.View();
        Snapshot.HelpText = Cell.Description;
        Snapshot.ReadOnly = true;
        Snapshot.GridItem = Dcl::TAccessibleGridItem{Reference(Grid_), static_cast<int>(Parts.Index),
                                                     VisibleColumnIndex(Target.Column)};
        Snapshot.ColumnHeaders = {Reference(HeaderItems_[Target.Column])};
        SetBounds(Snapshot, CellBounds(Parts.Index, Target.Column), Table_.RowsViewport());
        break;
    }
    case TPartKind::Mark: {
        const auto& Parts = Row(Target);
        const auto Mark = CellMark(Parts.Index, Target.Column);
        if (!Mark) break;
        Snapshot.Role = TAccessibleRole::Pane;
        Snapshot.Name = Mark->Name;
        Snapshot.HelpText = Mark->Description;
        const auto Cell = CellBounds(Parts.Index, Target.Column);
        const int ContentRight = Table_.SeparatedRight(Target.Column) ? Cell.right - 1 : Cell.right;
        SetBounds(Snapshot, Table_.MarkBounds(ContentRight, Table_.RowBounds(Parts.Index)), Table_.RowsViewport());
        break;
    }
    }
    return Snapshot;
}

std::vector<TAccessibleReference> TResourceTablePeer::Children(TAccessiblePartId Part) const
{
    std::vector<TAccessibleReference> Result;
    const auto& Columns = Table_.Columns_;
    if (Part == 0) {
        Result = TWinControlAccessiblePeer::Children(0);
        if (Grid_ != 0) {
            Result.push_back(Reference(Header_));
            Result.push_back(Reference(Grid_));
            return Result;
        }
    }
    if (Part == Grid_) {
        for (const auto Index : RealizedRows())
            if (Order_[Index]->Parent == Grid_) Result.push_back(Reference(Order_[Index]->Row));
        return Result;
    }
    const auto& Target = Parts_.at(Part);
    switch (Target.Kind) {
    case TPartKind::Grid:
        break;
    case TPartKind::Header:
        for (std::size_t Column = 0; Column < Columns.size(); ++Column)
            if (Columns[Column].Visible) Result.push_back(Reference(HeaderItems_[Column]));
        break;
    case TPartKind::HeaderItem: {
        TCellText Total;
        if (Table_.Provider_.FormatTotal(Columns[Target.Column].Id, Total))
            Result.push_back(Reference(Totals_[Target.Column]));
        break;
    }
    case TPartKind::Row: {
        const auto& Parts = Row(Target);
        const bool IsGroup = Target.Row.Depth < 0;
        if (!IsGroup && Table_.Kind_ != TTableKind::List) {
            for (std::size_t Column = 0; Column < Columns.size(); ++Column) {
                if (!Columns[Column].Visible) continue;
                Result.push_back(Reference(Parts.Cells[Column]));
                if (Columns[Column].Marked && CellMark(Parts.Index, Column))
                    Result.push_back(Reference(Parts.Marks[Column]));
            }
        }
        const auto Realized = RealizedRows();
        const auto End = SubtreeEnd(Parts.Index);
        for (auto Index = std::ranges::upper_bound(Realized, Parts.Index); Index != Realized.end() && *Index < End;
             ++Index)
            if (Order_[*Index]->Parent == Part) Result.push_back(Reference(Order_[*Index]->Row));
        break;
    }
    case TPartKind::Total:
    case TPartKind::Cell:
    case TPartKind::Mark:
        break;
    }
    return Result;
}

std::size_t TResourceTablePeer::SubtreeEnd(std::size_t Row) const
{
    const auto& Provider = Table_.Provider_;
    const bool IsGroup = Provider.RowKind(Row) == TRowKind::Group;
    const int Depth = IsGroup ? -1 : Provider.Depth(Row);
    auto End = Row + 1;
    while (End < Order_.size() && Provider.RowKind(End) != TRowKind::Group && Provider.Depth(End) > Depth) ++End;
    return End;
}

// The rows in the viewport and the selected row, each with the rows above it in the tree, so
// every realized row has a realized parent. The rows above the viewport that hold rows in it
// are the ancestors of its first row.
std::vector<std::size_t> TResourceTablePeer::RealizedRows() const
{
    std::vector<std::size_t> Result;
    const auto AddWithAncestors = [&](std::size_t Index) {
        const TRowParts* Parts = Order_[Index];
        Result.push_back(Parts->Index);
        while (Parts->Parent != Grid_) {
            Parts = &Row(Parts_.at(Parts->Parent));
            Result.push_back(Parts->Index);
        }
    };
    const auto Viewport = Table_.RowsViewport();
    const auto First = Table_.RowIndexAt(Viewport.top);
    const auto End = std::min(Table_.RowIndexAt(Viewport.bottom - 1) + 1, Order_.size());
    if (First < End) {
        AddWithAncestors(First);
        for (auto Index = First + 1; Index < End; ++Index) Result.push_back(Index);
    }
    if (Table_.Selected_) AddWithAncestors(*Table_.Selected_);
    std::ranges::sort(Result);
    Result.erase(std::ranges::unique(Result).begin(), Result.end());
    return Result;
}

std::optional<TAccessibleReference> TResourceTablePeer::Parent(TAccessiblePartId Part) const
{
    if (Part == 0) return TWinControlAccessiblePeer::Parent(0);
    const auto& Target = Parts_.at(Part);
    switch (Target.Kind) {
    case TPartKind::Grid:
    case TPartKind::Header:
        return Reference(0);
    case TPartKind::HeaderItem:
        return Reference(Header_);
    case TPartKind::Total:
        return Reference(HeaderItems_[Target.Column]);
    case TPartKind::Row:
        return Reference(Row(Target).Parent);
    case TPartKind::Cell:
    case TPartKind::Mark:
        return Reference(Row(Target).Row);
    }
    return std::nullopt;
}

std::vector<TAccessibleReference> TResourceTablePeer::Selection(TAccessiblePartId Part) const
{
    if (Part != Grid_ || !Table_.Selected_) return {};
    return {Reference(Order_[*Table_.Selected_]->Row)};
}

Dcl::TAccessibleLookup TResourceTablePeer::FocusedPart(TAccessiblePartId Part) const
{
    if (Part != 0) return {};
    if (GetFocus() != Table_.GetHandle()) return {true, std::nullopt};
    if (Table_.HeaderKeyFocus_) return {true, Reference(HeaderItems_[Table_.KeyColumn_])};
    if (Table_.Selected_) return {true, Reference(Order_[*Table_.Selected_]->Row)};
    // Without a selected row the data grid has the focus, or the list itself.
    return {true, Grid_ != 0 ? std::optional(Reference(Grid_)) : std::nullopt};
}

Dcl::TAccessibleLookup TResourceTablePeer::GridCell(TAccessiblePartId Part, int Row, int Column) const
{
    if (Part != Grid_ || Grid_ == 0) return {};
    if (Row < 0 || static_cast<std::size_t>(Row) >= Order_.size() ||
        Table_.Provider_.RowKind(static_cast<std::size_t>(Row)) == TRowKind::Group)
        return {true, std::nullopt};
    const auto& Columns = Table_.Columns_;
    for (std::size_t Index = 0, Visible = 0; Index < Columns.size(); ++Index) {
        if (!Columns[Index].Visible) continue;
        if (Visible++ == static_cast<std::size_t>(Column)) return {true, Reference(Order_[Row]->Cells[Index])};
    }
    return {true, std::nullopt};
}

// The rows of a container are the rows of its subtree whose parent it is.
Dcl::TAccessibleLookup TResourceTablePeer::FindItem(TAccessiblePartId Container,
                                                    std::optional<TAccessiblePartId> After,
                                                    const Dcl::TAccessibleItemQuery& Query) const
{
    std::size_t Begin = 0, End = Order_.size();
    if (Container != Grid_) {
        const auto Index = Row(Parts_.at(Container)).Index;
        Begin = Index + 1;
        End = SubtreeEnd(Index);
    }
    if (After) Begin = Row(Parts_.at(*After)).Index + 1;
    const auto Matches = [&](std::size_t Index) {
        switch (Query.Property) {
        case Dcl::TAccessibleItemProperty::Next: return true;
        case Dcl::TAccessibleItemProperty::Name: return RowName(Index) == Query.Text;
        case Dcl::TAccessibleItemProperty::AutomationId: return RowAutomationId(Index) == Query.Text;
        case Dcl::TAccessibleItemProperty::IsSelected: return (Table_.Selected_ == Index) == Query.Flag;
        case Dcl::TAccessibleItemProperty::HasKeyboardFocus: return RowFocused(Index) == Query.Flag;
        }
        return false;
    };
    for (auto Index = Begin; Index < End; ++Index)
        if (Order_[Index]->Parent == Container && Matches(Index)) return {true, Reference(Order_[Index]->Row)};
    return {true, std::nullopt};
}

void TResourceTablePeer::Execute(const Dcl::TAccessibleRequest& Request)
{
    if (Request.Part == Grid_ && Request.Operation == TAccessibleOperation::Scroll) {
        const auto Step = [](Dcl::TAccessibleScrollAmount Amount, const Dcl::TScrollBar& Bar) {
            switch (Amount) {
            case Dcl::TAccessibleScrollAmount::LargeDecrement: return -Bar.GetLargeChange();
            case Dcl::TAccessibleScrollAmount::SmallDecrement: return -Bar.GetSmallChange();
            case Dcl::TAccessibleScrollAmount::SmallIncrement: return Bar.GetSmallChange();
            case Dcl::TAccessibleScrollAmount::LargeIncrement: return Bar.GetLargeChange();
            default: return 0;
            }
        };
        const auto& Amount = std::get<Dcl::TAccessibleScrollRequest>(Request.Argument);
        Table_.ScrollTo(Table_.ScrollX_ + Step(Amount.Horizontal, Table_.HorizontalBar_),
                        Table_.ScrollY_ + Step(Amount.Vertical, Table_.VerticalBar_));
        return;
    }
    if (Request.Part == Grid_ && Request.Operation == TAccessibleOperation::SetScrollPercent) {
        const auto& Percent = std::get<Dcl::TAccessibleScrollPercent>(Request.Argument);
        const auto Viewport = Table_.RowsViewport();
        const auto Position = [](double Value, int Content, int View, int Current) {
            return Value < 0 ? Current : static_cast<int>(std::lround(Value * (Content - View) / 100));
        };
        Table_.ScrollTo(
            Position(Percent.Horizontal, Table_.ContentWidth(), Viewport.right - Viewport.left, Table_.ScrollX_),
            Position(Percent.Vertical, Table_.ContentHeight(), Viewport.bottom - Viewport.top, Table_.ScrollY_));
        return;
    }
    if (Request.Part == 0 || Request.Part == Grid_) {
        // The data grid passes its other requests, such as taking the focus, to the window.
        auto WindowRequest = Request;
        WindowRequest.Part = 0;
        TWinControlAccessiblePeer::Execute(WindowRequest);
        return;
    }
    const auto& Target = Parts_.at(Request.Part);
    if (Target.Kind == TPartKind::HeaderItem && Request.Operation == TAccessibleOperation::Invoke) {
        Table_.SortBy(Target.Column);
        return;
    }
    if (Target.Kind == TPartKind::Cell && Request.Operation == TAccessibleOperation::ScrollIntoView) {
        Table_.EnsureVisible(Row(Target).Index);
        Table_.EnsureColumnVisible(Target.Column);
        return;
    }
    if (Target.Kind != TPartKind::Row) return;
    const auto Index = Row(Target).Index;
    switch (Request.Operation) {
    case TAccessibleOperation::Select:
    case TAccessibleOperation::AddToSelection:
        Table_.SelectByUser(Index);
        break;
    case TAccessibleOperation::Expand:
    case TAccessibleOperation::Collapse:
        if (Table_.Provider_.Expandable(Index))
            Table_.SetExpanded(Index, Request.Operation == TAccessibleOperation::Expand);
        break;
    case TAccessibleOperation::ScrollIntoView:
    case TAccessibleOperation::Realize:
        Table_.EnsureVisible(Index);
        break;
    default:
        break;
    }
}

} // namespace TaskMambler
