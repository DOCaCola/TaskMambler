#include "app/select_items_form.hpp"
#include "app/dialog_layout.hpp"
#include <algorithm>
#include <format>

namespace TaskMambler {

void TSelectItemsForm::ItemChecked(Dcl::TComponent&, int Row, bool Checked)
{
    if (Syncing_) return;
    Syncing_ = true;
    auto& List = *FormFields.Field_Choices.Get();
    const int Count = List.GetItemCount();
    if (Row == 0)
        for (int Index = 1; Index < Count; ++Index) List.SetItemChecked(Index, Checked);
    else if (!Checked)
        List.SetItemChecked(0, false);
    Syncing_ = false;
    bool Any = false;
    for (int Index = 0; Index < Count; ++Index) Any = Any || List.GetItemChecked(Index);
    FormFields.Field_OkButton.Get()->SetEnabled(Any);
}

std::optional<std::vector<bool>> AskSelection(Dcl::TForm& Owner, std::wstring_view Title, std::wstring_view Prompt,
                                              std::span<const TSelectableItem> Items, TSelectionRule Rule)
{
    const auto Adapter = DclForm_SelectItemsForm::MakeAdapter<TSelectItemsForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_SelectItemsForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TSelectItemsForm&>(Loaded.GetRoot());

    PrepareDialog(Owner, Form, TDialogFont::ShellDlg2);
    Form.SetCaption(Title);
    Form.FormFields.Field_Prompt.Get()->SetCaption(Prompt);

    // One column as wide as the list without its vertical scroll bar, and no header.
    auto& List = *Form.FormFields.Field_Choices.Get();
    List.SetStyle(Dcl::TListViewStyle::Report);
    List.SetShowColumnHeaders(false);
    List.SetCheckBoxes(true);
    const std::vector<Dcl::TListViewColumn> Columns{{L"", 260}};
    std::vector<Dcl::TListViewItem> Rows;
    for (std::size_t Index = 0; Index < Items.size(); ++Index)
        Rows.push_back({std::format("{}", Index), Items[Index].Label});
    List.SetData(Dcl::TListColumnCollection(Columns), Dcl::TListItemCollection(Rows), {});
    for (std::size_t Index = 0; Index < Items.size(); ++Index)
        List.SetItemChecked(static_cast<int>(Index), Items[Index].Checked);
    if (Rule == TSelectionRule::FirstSelectsAll) {
        Form.FormFields.Field_OkButton.Get()->SetEnabled(std::ranges::any_of(Items, &TSelectableItem::Checked));
        List.GetOnItemChecked().Bind<&TSelectItemsForm::ItemChecked>(Form);
    }

    if (Form.ShowModal(Owner) != Dcl::TModalResult::Accepted) return std::nullopt;
    std::vector<bool> Checked;
    for (std::size_t Index = 0; Index < Items.size(); ++Index) Checked.push_back(List.GetItemChecked(static_cast<int>(Index)));
    return Checked;
}

} // namespace TaskMambler
