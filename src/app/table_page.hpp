#pragma once
#include "app/page_views.hpp"
#include "model/ui_text.hpp"
#include "controls/painting.hpp"
#include "controls/resource_table.hpp"
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace TaskMambler {

// How the cells of a page's column look.
struct TColumnSpec {
    std::wstring_view Caption;
    TCellAlignment Alignment;
    bool Heat;
    // Numeric columns sort in descending order on their first click.
    bool Numeric;
    // The description of the column, shown as the header's tooltip.
    std::wstring_view Description = {};
    // The column's cells can have a mark.
    bool Marked = false;
    // The narrowest the column gets by dragging or fitting its divider.
    int MinWidth = MinimumColumnWidth;
};

// The application keeps the utilization columns of Processes and Users, whose headers show a
// total, at least 73 px wide.
constexpr int UtilizationColumnMinWidth = 73;

// The descriptions of the resource columns of Processes and Users.
inline const std::wstring_view CpuColumnDescription = UiText(IDS_ABOUT_CPU);
inline const std::wstring_view MemoryColumnDescription = UiText(IDS_ABOUT_MEMORY);
inline const std::wstring_view DiskColumnDescription = UiText(IDS_ABOUT_DISK);
inline const std::wstring_view NetworkColumnDescription = UiText(IDS_ABOUT_NETWORK_USE);
inline const std::wstring_view GpuColumnDescription = UiText(IDS_ABOUT_GPU);

// The table columns of a page's settings. The first column of the enumeration holds the
// tree and cannot be hidden.
template <class TColumn, std::size_t Count>
std::vector<TTableColumn> MakeColumns(const TTableSettings<TColumn>& Settings,
                                      const std::array<TColumnSpec, Count>& Specs)
{
    std::vector<TTableColumn> Columns;
    for (const auto& Layout : Settings.Columns) {
        const auto& Spec = Specs[static_cast<std::size_t>(Layout.Column)];
        const bool First = Layout.Column == TColumn{};
        Columns.push_back({static_cast<std::uint32_t>(Layout.Column), Spec.Caption, Layout.Width, Layout.Visible,
                           Spec.Alignment, Spec.Heat, First, !First, Spec.Numeric, Spec.Description,
                           Spec.Marked, Spec.MinWidth});
    }
    return Columns;
}

// Stores the table's column layout and sort order in the page's settings.
template <class TColumn>
void StoreTableLayout(TTableSettings<TColumn>& Settings, const TResourceTable& Table)
{
    const auto& Columns = Table.Columns();
    for (std::size_t Index = 0; Index < Columns.size(); ++Index)
        Settings.Columns[Index] = {static_cast<TColumn>(Columns[Index].Id), Columns[Index].Width,
                                   Columns[Index].Visible};
    Settings.SortColumn = static_cast<TColumn>(Table.SortColumn());
    Settings.SortDescending = Table.SortDescending();
}

// A page that shows one TResourceTable below the 8 px gap and closes it with a line in the shadow
// color. Copy copies the visible column headers and the selected row's cells, each line separated
// by tabs.
class TTablePage : public Dcl::TPanel, public TPageView, protected IRowProvider {
public:
    bool CanCopy() const override { return Table_.Selected().has_value(); }
    std::wstring CopyText() const override;
    // Table pages have no trend graphs.
    void SetGraphRendering(Dcl::TTrendRendering) override {}
    // The application focuses the page's grid.
    void FocusView() override { ::SetFocus(Table_.GetHandle()); }
    // The table asks for its rows' icons while it paints them.
    void IconsChanged() override { Table_.CellsChanged(); }

protected:
    // Kind is one of the tree kinds.
    TTablePage(Dcl::TConstructionKey Key, IPageHost& Host, TTableKind Kind, std::vector<TTableColumn> Columns,
               std::uint32_t SortColumn, bool SortDescending);

    // Takes the page color of the color mode in effect.
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;

    // The user sorted the table or changed its columns. The page stores the layout in its
    // settings and, after sorting, orders its rows again.
    virtual void LayoutChanged(bool Sorted) = 0;

    IPageHost& Host_;
    TPaintStyle Style_;
    TResourceTable& Table_;

private:
    void TableSelected(Dcl::TComponent& Sender);
    void TableSorted(Dcl::TComponent& Sender);
    void TableColumnsChanged(Dcl::TComponent& Sender);
};

} // namespace TaskMambler
