#pragma once
#include "SelectColumnsForm.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

namespace TaskMambler {

// A column as Select columns lists it.
struct TColumnChoice {
    std::uint32_t Id;
    std::wstring_view Caption;
    // What the column shows. The dialog displays it while the column is selected.
    std::wstring_view About;
    // The column's index in the group captions. Ignored when the dialog has no groups.
    int Group;
};

// What Select columns offers and starts with.
struct TColumnSelection {
    // The columns the user can show, in catalogue order.
    std::span<const TColumnChoice> Columns;
    // The captions of the column groups in the order the dialog lists them. Without groups
    // the dialog lists the columns ungrouped.
    std::span<const std::wstring_view> Groups;
    // The shown columns in display order. The first one stays first.
    std::vector<std::uint32_t> Shown;
    // The shown columns Reset to defaults restores, in display order.
    std::vector<std::uint32_t> Defaults;
};

// Shows each change of the shown columns, in display order, while the dialog is open.
using TColumnPreview = std::function<void(std::span<const std::uint32_t>)>;

// Select columns with two lists: the hidden columns, grouped and searchable, and the shown
// columns in display order. Buttons and dragging show, hide and move them.
class TSelectColumnsForm final : public Dcl::TForm {
public:
    explicit TSelectColumnsForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_SelectColumnsForm::Fields FormFields;

    void Start(TColumnSelection Selection, TColumnPreview Preview);

private:
    const TColumnChoice& Choice(std::uint32_t Id) const;
    // Lists the hidden columns that match the search text and selects the column, when given.
    void FillAvailable(std::optional<std::uint32_t> Select);
    // Lists the shown columns and selects the column, when given.
    void FillShown(std::optional<std::uint32_t> Select);
    // Enables the buttons that apply to the selected columns.
    void UpdateButtons();
    // Displays what the list's selected column shows.
    void Describe(const Dcl::TListView& List);
    std::size_t AddPosition() const;
    void Add(std::uint32_t Id, std::size_t At);
    void Remove(std::uint32_t Id);
    void Move(int Step);
    void MoveTo(std::uint32_t Id, std::size_t Boundary);
    void SearchChanged(Dcl::TComponent& Sender);
    void AvailableSelected(Dcl::TComponent& Sender);
    void ShownSelected(Dcl::TComponent& Sender);
    void AvailableActivated(Dcl::TComponent& Sender);
    void ShownActivated(Dcl::TComponent& Sender);
    void ShownKeyDown(Dcl::TComponent& Sender, Dcl::TKeyEventArgs& Args);
    void AvailableDragOver(Dcl::TComponent& Sender, Dcl::TDragArgs& Over);
    void AvailableDrop(Dcl::TComponent& Sender, Dcl::TDragArgs& Drop);
    void ShownDragOver(Dcl::TComponent& Sender, Dcl::TDragArgs& Over);
    void ShownDrop(Dcl::TComponent& Sender, Dcl::TDragArgs& Drop);
    void AddClicked(Dcl::TComponent& Sender);
    void RemoveClicked(Dcl::TComponent& Sender);
    void UpClicked(Dcl::TComponent& Sender);
    void DownClicked(Dcl::TComponent& Sender);
    void ResetClicked(Dcl::TComponent& Sender);

    TColumnSelection Selection_;
    TColumnPreview Preview_;
    // The groups the user collapsed. Search results show every group expanded.
    std::set<int> Collapsed_;
    // Whether the available list shows search results.
    bool Filtered_ = false;
};

// Opens Select columns. Returns whether the user accepted the shown columns, which Preview
// has shown by then.
bool AskColumns(Dcl::TForm& Owner, TColumnSelection Selection, TColumnPreview Preview);

} // namespace TaskMambler
