#include "app/table_page.hpp"
#include "controls/palette.hpp"
#include "model/ui_text.hpp"

namespace TaskMambler {

TTablePage::TTablePage(Dcl::TConstructionKey Key, IPageHost& Host, TTableKind Kind, std::vector<TTableColumn> Columns,
                       std::uint32_t SortColumn, bool SortDescending)
    : TPanel(Key), Host_(Host), Table_(Create<TResourceTable>(Style_, static_cast<IRowProvider&>(*this), Kind,
                                                              std::move(Columns), SortColumn, SortDescending))
{
    SetBevelOuter(Dcl::TPanelBevel::None);
    SetShowCaption(false);
    SetPadding({0, 8, 0, 0});
    SetBackgroundColor(PageBackground());
    // The view panes are raw UI Automation elements, so screen readers pass them.
    SetAccessibleView(Dcl::TAccessibleViewMembership::Raw);
    auto& BottomLine = Create<Dcl::TPanel>();
    BottomLine.SetBevelOuter(Dcl::TPanelBevel::None);
    BottomLine.SetShowCaption(false);
    BottomLine.SetBackgroundColor(Dcl::TSystemColor::Shadow);
    BottomLine.SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, 1});
    BottomLine.SetAlign(Dcl::TAlign::Bottom);
    BottomLine.SetParent(this);
    Table_.SetAlign(Dcl::TAlign::Client);
    Table_.SetParent(this);
    Table_.GetOnSelect().Bind<&TTablePage::TableSelected>(*this);
    Table_.GetOnSort().Bind<&TTablePage::TableSorted>(*this);
    Table_.GetOnColumnsChange().Bind<&TTablePage::TableColumnsChanged>(*this);
    // The table's window is the view pane, whose data grid is named by the table.
    Table_.SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_VIEW_2))});
}

void TTablePage::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TPanel::PresentationChanged(Change);
    SetBackgroundColor(PageBackground());
}

std::wstring TTablePage::CopyText() const
{
    const auto Row = Table_.Selected().value();
    if (RowKind(Row) == TRowKind::Group) {
        TShortText GroupCaption;
        FormatGroup(Row, GroupCaption);
        return std::wstring(GroupCaption.View());
    }
    std::wstring Header, Values;
    for (const auto& Column : Table_.Columns()) {
        if (!Column.Visible) continue;
        if (!Header.empty()) {
            Header += L'\t';
            Values += L'\t';
        }
        TCellText Cell;
        FormatCell(Row, Column.Id, Cell);
        Header += Column.Caption;
        Values += Cell.Text.View();
    }
    return Header + L"\r\n" + Values;
}

void TTablePage::TableSelected(Dcl::TComponent&)
{
    Host_.PageStateChanged();
}

void TTablePage::TableSorted(Dcl::TComponent&)
{
    LayoutChanged(true);
    Host_.PageStateChanged();
}

void TTablePage::TableColumnsChanged(Dcl::TComponent&)
{
    LayoutChanged(false);
}

} // namespace TaskMambler
