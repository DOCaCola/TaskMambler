// Tests of TResourceTable's selection. The selection follows its row key across snapshots, a
// selected row that is gone clears it, and group headers take no selection from the keyboard or
// the pointer. The table lives in a hidden form and gets its input as window messages. Prints
// each failed check and returns the number of failures.
#include "controls/resource_table.hpp"
#include <cstdio>
#include <source_location>
#include <string_view>
#include <vector>

namespace TaskMambler {
namespace {

int Failures = 0;

void Check(bool Condition, std::string_view What, std::source_location Where = std::source_location::current())
{
    if (Condition) return;
    ++Failures;
    std::printf("%s(%u): failed: %.*s\n", Where.file_name(), static_cast<unsigned>(Where.line()),
                static_cast<int>(What.size()), What.data());
}

struct TRow {
    TRowKind Kind;
    int Depth;
    std::uint64_t Key;
};

// One snapshot of rows, replaced as a whole between refreshes as the pages replace theirs.
class TRows final : public IRowProvider {
public:
    std::vector<TRow> Rows;
    TListIcon Icon;

    std::size_t RowCount() const override { return Rows.size(); }
    TRowKind RowKind(std::size_t Row) const override { return Rows[Row].Kind; }
    int Depth(std::size_t Row) const override { return Rows[Row].Depth; }
    bool Expandable(std::size_t) const override { return false; }
    bool Expanded(std::size_t) const override { return false; }
    std::uint64_t Key(std::size_t Row) const override { return Rows[Row].Key; }
    void FormatGroup(std::size_t Row, TShortText& Text) const override { Text.Format(L"Group {}", Rows[Row].Key); }
    void FormatCell(std::size_t Row, std::uint32_t, TCellText& Cell) const override
    {
        Cell.Icon = Icon;
        Cell.Text.Format(L"Row {}", Rows[Row].Key);
    }
    bool FormatTotal(std::uint32_t, TCellText&) const override { return false; }
    std::optional<std::uint32_t> ContendedColumn() const override { return std::nullopt; }
    void SetExpanded(std::size_t, bool) override {}
    Dcl::TContextMenu* RowMenu(std::size_t) override { return nullptr; }
};

constexpr auto Group = TRowKind::Group;
constexpr auto Item = TRowKind::Item;

// Two groups as on the Processes page. Row 1 is an app with two windows below it.
const std::vector<TRow> FirstSnapshot{
    {Group, 0, 1000}, {Item, 0, 1}, {Item, 1, 11}, {Item, 1, 12}, {Item, 0, 2},
    {Group, 0, 1001}, {Item, 0, 3}, {Item, 0, 4},
};

std::vector<TTableColumn> Columns()
{
    return {
        {1, L"Name", 200, true, TCellAlignment::Left, false, true, false, false, {}},
        {2, L"CPU", 80, true, TCellAlignment::Right, true, false, true, true, {}},
    };
}

class TTableTest {
public:
    TTableTest()
        : Form_(Dcl::MakeComponent<Dcl::TForm>(Dcl::TConstructionContext(Context_))),
          Table_(Form_->Create<TResourceTable>(Style_, Rows_, TTableKind::TotalsTree, Columns(), 2, true))
    {
        Rows_.Rows = FirstSnapshot;
        Table_.Parent = Form_.get();
        Table_.SetGeometry(Dcl::TChildGeometry{{0, 0}, 600, 440});
        Table_.GetOnSelect().BindRuntime(*Form_, [this](Dcl::TComponent&) { ++Selections_; });
        Form_->Realize();
        Table_.RowsChanged();
    }

    void Run()
    {
        TestKeyboard();
        TestPointer();
        TestSnapshots();
        TestRecycledIcon();
    }

private:
    std::optional<std::uint64_t> SelectedKey() const
    {
        const auto Row = Table_.Selected();
        return Row ? std::optional(Rows_.Rows[*Row].Key) : std::nullopt;
    }

    void Key(WPARAM Code) { SendMessageW(Table_.GetHandle(), WM_KEYDOWN, Code, 0); }

    // Presses and releases a button in the middle of the name cell of a row of the first
    // snapshot, whose rows are 38 (group), 28 (top-level) or 22 (child) pixels high at 96 DPI
    // below a 44 pixel header.
    void Click(std::size_t Row, UINT Down, UINT Up)
    {
        constexpr int Tops[] = {0, 38, 66, 88, 110, 138, 176, 204};
        constexpr int Heights[] = {38, 28, 22, 22, 28, 38, 28, 28};
        const auto Dpi = static_cast<int>(GetDpiForWindow(Table_.GetHandle()));
        const int X = MulDiv(150, Dpi, 96);
        const int Y = MulDiv(44 + Tops[Row] + Heights[Row] / 2, Dpi, 96);
        SendMessageW(Table_.GetHandle(), Down, 0, MAKELPARAM(X, Y));
        SendMessageW(Table_.GetHandle(), Up, 0, MAKELPARAM(X, Y));
    }

    void TestKeyboard()
    {
        Key(VK_HOME);
        Check(SelectedKey() == 1u, "Home selects the first process below the group header");
        Key(VK_UP);
        Check(SelectedKey() == 1u, "Up on the first process keeps it selected");
        Key(VK_END);
        Check(SelectedKey() == 4u, "End selects the last row");
        Key(VK_UP);
        Key(VK_UP);
        Check(SelectedKey() == 2u, "Up passes over a group header");
        Key(VK_DOWN);
        Check(SelectedKey() == 3u, "Down passes over a group header");
        Key(VK_PRIOR);
        Check(SelectedKey() == 1u, "Page Up stops at the first process");
    }

    void TestPointer()
    {
        Click(4, WM_LBUTTONDOWN, WM_LBUTTONUP);
        Check(SelectedKey() == 2u, "a click selects a process");
        Click(0, WM_LBUTTONDOWN, WM_LBUTTONUP);
        Check(SelectedKey() == 2u, "a click on a group header keeps the selection");
        Click(0, WM_LBUTTONDBLCLK, WM_LBUTTONUP);
        Check(SelectedKey() == 2u, "a double click on a group header keeps the selection");
        Click(5, WM_RBUTTONDOWN, WM_RBUTTONUP);
        Check(SelectedKey() == 2u, "a right click on a group header keeps the selection");
        Click(2, WM_LBUTTONDOWN, WM_LBUTTONUP);
        Check(SelectedKey() == 11u, "a click selects a child row");
    }

    void TestSnapshots()
    {
        // The selected window row stays selected when the rows are sorted again.
        Rows_.Rows = {{Group, 0, 1000}, {Item, 0, 2}, {Item, 0, 1}, {Item, 1, 12}, {Item, 1, 11},
                      {Group, 0, 1001}, {Item, 0, 4}, {Item, 0, 3}};
        Selections_ = 0;
        Table_.RowsChanged();
        Check(Table_.Selected() == 4u && SelectedKey() == 11u, "the selection follows its row after a sort");
        Check(Selections_ == 0, "a moved selection raises no OnSelect");

        // A key at another depth is another row, as a process that became a group's top-level row.
        Rows_.Rows = {{Group, 0, 1000}, {Item, 0, 11}, {Item, 0, 2}};
        Table_.RowsChanged();
        Check(!Table_.Selected(), "a selected row that moved to another depth is gone");
        Check(Selections_ == 1, "losing the selection raises OnSelect once");

        Key(VK_HOME);
        Check(SelectedKey() == 11u, "Home selects the first process of the new snapshot");
        Rows_.Rows = {{Group, 0, 1000}, {Item, 0, 2}};
        Selections_ = 0;
        Table_.RowsChanged();
        Check(!Table_.Selected() && Selections_ == 1, "an ended process clears the selection");
        Table_.RowsChanged();
        Check(Selections_ == 1, "a refresh without a selection raises no OnSelect");
    }

    void TestRecycledIcon()
    {
        const auto Images = ImageList_Create(16, 16, ILC_COLOR32, 1, 1);
        const auto Slot = ImageList_AddIcon(Images, LoadIconW(nullptr, IDI_APPLICATION));
        Rows_.Icon = {Images, Slot};
        Table_.CellsChanged();
        const auto Window = Table_.GetHandle();
        ValidateRect(Window, nullptr);
        Table_.CellsChanged();
        Check(!GetUpdateRect(Window, nullptr, FALSE), "an unchanged picture needs no repaint");

        ImageList_ReplaceIcon(Images, Slot, LoadIconW(nullptr, IDI_WARNING));
        ++Rows_.Icon.Generation;
        Table_.CellsChanged();
        Check(GetUpdateRect(Window, nullptr, FALSE), "a new picture at the same index repaints the cell");
        Rows_.Icon = {};
        ImageList_Destroy(Images);
    }

    Dcl::TUiContext Context_;
    Dcl::TApplication Application_{Context_};
    TPaintStyle Style_;
    TRows Rows_;
    Dcl::TComponentPtr<Dcl::TForm> Form_;
    TResourceTable& Table_;
    int Selections_ = 0;
};

} // namespace
} // namespace TaskMambler

int main()
{
    using namespace TaskMambler;
    TTableTest().Run();
    std::printf(Failures ? "%d checks failed\n" : "all checks passed\n", Failures);
    return Failures;
}
