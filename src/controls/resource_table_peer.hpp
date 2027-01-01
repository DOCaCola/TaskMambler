#pragma once
#include "controls/accessibility.hpp"
#include "controls/resource_table.hpp"
#include <dcl/accessibility.hpp>
#include <dcl/windows_accessibility.hpp>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace TaskMambler {

// The UI Automation tree of a TResourceTable, shaped as the process view: the table is a data
// grid whose header holds one header item per visible column, with the column's system total as
// its child. Group rows hold their top-level rows, which hold their cells and then their child
// rows. Rows are tree items named with their type, as "Process: Name", and cells read-only edits
// named after their column. A cell's mark follows the cell as a pane with the mark's name and its
// description as help text. The peer assigns part identifiers to rows as they appear and drops
// them with their rows, so a row keeps its element across refreshes. The rows are virtualized as
// in WPF's and WinUI's lists. Clients see as children only the rows in the viewport and the
// selected row, each with the rows above it in the tree. The data grid, groups and expandable
// rows search all of their rows, and a row from a search, the selection or a grid cell lookup is
// scrolled into view when a client realizes it.
class TResourceTablePeer final : public Dcl::TWinControlAccessiblePeer {
public:
    explicit TResourceTablePeer(TResourceTable& Table);
    ~TResourceTablePeer() override;

    // Follows the table's rows after RowsChanged and announces the new structure.
    void RowsChanged();
    // Announces a changed selection, focus or scroll position.
    void Changed(Dcl::TAccessibleChangeKind Kind);

    Dcl::TAccessiblePatternSet GetPatterns(Dcl::TAccessiblePartId Part) const override;
    Dcl::TAccessibleSnapshot ReadState(Dcl::TAccessiblePartId Part) const override;
    std::vector<Dcl::TAccessibleReference> Children(Dcl::TAccessiblePartId Part) const override;
    std::optional<Dcl::TAccessibleReference> Parent(Dcl::TAccessiblePartId Part) const override;
    std::vector<Dcl::TAccessibleReference> Selection(Dcl::TAccessiblePartId Part) const override;
    void Execute(const Dcl::TAccessibleRequest& Request) override;
    // The focused column header or the selected row while the table has the keyboard focus.
    Dcl::TAccessibleLookup FocusedPart(Dcl::TAccessiblePartId Part) const override;
    // The cell at a row index and a visible column index, none for group rows.
    Dcl::TAccessibleLookup GridCell(Dcl::TAccessiblePartId Part, int Row, int Column) const override;
    // The next row of a container, after a row or from its first row, that matches a query.
    Dcl::TAccessibleLookup FindItem(Dcl::TAccessiblePartId Container, std::optional<Dcl::TAccessiblePartId> After,
                                    const Dcl::TAccessibleItemQuery& Query) const override;

private:
    struct TRowIdentity {
        std::uint64_t Key;
        int Depth;
        bool operator==(const TRowIdentity&) const = default;
    };
    struct TRowIdentityHash {
        std::size_t operator()(const TRowIdentity& Row) const noexcept
        {
            return std::hash<std::uint64_t>{}(Row.Key * 31 + static_cast<std::uint64_t>(Row.Depth));
        }
    };
    struct TRowParts {
        Dcl::TAccessiblePartId Row;
        // By the column's position in the table's columns.
        std::array<Dcl::TAccessiblePartId, TResourceTable::MaximumColumns> Cells;
        // The marks of the cells of marked columns, by the column's position.
        std::array<Dcl::TAccessiblePartId, TResourceTable::MaximumColumns> Marks;
        std::size_t Index;            // the row's current index in the table
        Dcl::TAccessiblePartId Parent; // the group row or top-level row it belongs to, 0 for the table
        std::uint64_t Generation;     // the last RowsChanged that saw the row
    };
    enum class TPartKind { Grid, Header, HeaderItem, Total, Row, Cell, Mark };
    struct TPart {
        TPartKind Kind;
        std::size_t Column; // the position in the table's columns of header items, totals, cells and marks
        TRowIdentity Row;   // of rows and cells
    };

    // Assigns parts to the table's rows and forgets the parts of rows that are gone.
    void Synchronize();
    Dcl::TAccessibleReference Reference(Dcl::TAccessiblePartId Part) const;
    const TRowParts& Row(const TPart& Part) const { return Rows_.at(Part.Row); }
    void SetBounds(Dcl::TAccessibleSnapshot& Snapshot, const RECT& Bounds, const RECT& Clip) const
    {
        SetClientBounds(Snapshot, Table_.GetHandle(), Bounds, Clip);
    }
    RECT CellBounds(std::size_t Row, std::size_t Column) const;
    // The scroll position and view size of the rows as the Scroll pattern reports them.
    Dcl::TAccessibleScroll ScrollState() const;
    // The column's position among the visible columns.
    int VisibleColumnIndex(std::size_t Column) const;
    // The mark of an item row's cell, null when the cell has none.
    const TCellMark* CellMark(std::size_t Row, std::size_t Column) const;
    std::wstring RowName(std::size_t Row) const;
    // The row's identity, which stays with the row across refreshes and scrolling.
    std::wstring RowAutomationId(std::size_t Row) const;
    bool RowFocused(std::size_t Row) const;
    Dcl::TAccessiblePatternSet RowPatterns(std::size_t Row) const;
    Dcl::TAccessibleSnapshot ReadRow(const TRowParts& Row) const;
    // The index after the last row below a row in the tree, the rows of a group for a group.
    std::size_t SubtreeEnd(std::size_t Row) const;
    // The indexes of the rows clients see as elements, in the table's order.
    std::vector<std::size_t> RealizedRows() const;

    TResourceTable& Table_;
    // The data grid that holds the rows below the view pane. A list holds its rows itself and has
    // none (0).
    Dcl::TAccessiblePartId Grid_ = 0;
    Dcl::TAccessiblePartId Header_ = 0;
    std::array<Dcl::TAccessiblePartId, TResourceTable::MaximumColumns> HeaderItems_{}, Totals_{};
    std::unordered_map<TRowIdentity, TRowParts, TRowIdentityHash> Rows_;
    // The parts of the table's rows in their order, pointing into Rows_.
    std::vector<const TRowParts*> Order_;
    std::unordered_map<Dcl::TAccessiblePartId, TPart> Parts_;
    std::uint64_t Generation_ = 0;
};

} // namespace TaskMambler
