#pragma once
#include "SelectItemsForm.hpp"
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TaskMambler {

// Select columns lets the user choose any columns. Set affinity's first item stands for
// all processors and needs one processor at least.
enum class TSelectionRule { Any, FirstSelectsAll };

class TSelectItemsForm final : public Dcl::TForm {
public:
    explicit TSelectItemsForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_SelectItemsForm::Fields FormFields;

    // Checking the first item checks every item, and unchecking any other item unchecks
    // the first. OK is available while an item is checked.
    void ItemChecked(Dcl::TComponent& Sender, int Row, bool Checked);

private:
    bool Syncing_ = false;
};

struct TSelectableItem {
    std::wstring Label;
    bool Checked;
};

// The selection dialog of Select columns and Set affinity: a prompt above a list of check boxes,
// with OK and Cancel. Returns the check states, or nothing when the user cancels.
std::optional<std::vector<bool>> AskSelection(Dcl::TForm& Owner, std::wstring_view Title, std::wstring_view Prompt,
                                              std::span<const TSelectableItem> Items, TSelectionRule Rule);

} // namespace TaskMambler
