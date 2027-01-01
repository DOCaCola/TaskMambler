#include "app/select_columns_form.hpp"
#include "app/dialog_layout.hpp"
#include "model/search.hpp"
#include "model/ui_text.hpp"
#include <algorithm>
#include <charconv>
#include <string>

namespace TaskMambler {
namespace {

std::string KeyOf(std::uint32_t Id)
{
    return std::to_string(Id);
}

std::optional<std::uint32_t> IdOf(std::string_view Key)
{
    if (Key.empty()) return std::nullopt;
    std::uint32_t Id = 0;
    std::from_chars(Key.data(), Key.data() + Key.size(), Id);
    return Id;
}

// One column as wide as the list, without a header.
const Dcl::TListColumnCollection& ListColumns()
{
    static const std::vector<Dcl::TListViewColumn> Columns{{L"", -1}};
    static const Dcl::TListColumnCollection Collection{std::span<const Dcl::TListViewColumn>(Columns)};
    return Collection;
}

void PrepareList(Dcl::TListView& List)
{
    List.SetStyle(Dcl::TListViewStyle::Report);
    List.SetShowColumnHeaders(false);
    List.SetHideSelection(false);
    // Columns move between the lists and within the shown list by dragging.
    List.SetItemDragMode(Dcl::TListItemDragMode::Automatic);
    List.SetAllowDrop(true);
}

// Disabling the focused button would leave the dialog without focus, so the focus moves to
// the list the button works on.
void Enable(Dcl::TButton& Button, bool Enabled, Dcl::TListView& List)
{
    if (!Enabled && GetFocus() == Button.GetHandle()) ::SetFocus(List.GetHandle());
    Button.SetEnabled(Enabled);
}

} // namespace

void TSelectColumnsForm::Start(TColumnSelection Selection, TColumnPreview Preview)
{
    Selection_ = std::move(Selection);
    Preview_ = std::move(Preview);
    auto& Fields = FormFields;
    PrepareList(*Fields.Field_AvailableList.Get());
    Fields.Field_AvailableList.Get()->SetDropMode(Dcl::TDropMode::Whole);
    PrepareList(*Fields.Field_ShownList.Get());
    Fields.Field_AboutTitle.Get()->SetFont(Dcl::TExplicitFont{L"MS Shell Dlg 2", 8 * 64, FW_BOLD});

    Fields.Field_SearchBox.Get()->GetOnChange().Bind<&TSelectColumnsForm::SearchChanged>(*this);
    Fields.Field_AvailableList.Get()->GetOnSelectionChange().Bind<&TSelectColumnsForm::AvailableSelected>(*this);
    Fields.Field_AvailableList.Get()->GetOnActivate().Bind<&TSelectColumnsForm::AvailableActivated>(*this);
    Fields.Field_AvailableList.Get()->GetOnDragOver().Bind<&TSelectColumnsForm::AvailableDragOver>(*this);
    Fields.Field_AvailableList.Get()->GetOnDragDrop().Bind<&TSelectColumnsForm::AvailableDrop>(*this);
    Fields.Field_ShownList.Get()->GetOnSelectionChange().Bind<&TSelectColumnsForm::ShownSelected>(*this);
    Fields.Field_ShownList.Get()->GetOnActivate().Bind<&TSelectColumnsForm::ShownActivated>(*this);
    Fields.Field_ShownList.Get()->GetOnKeyDown().Bind<&TSelectColumnsForm::ShownKeyDown>(*this);
    Fields.Field_ShownList.Get()->GetOnDragOver().Bind<&TSelectColumnsForm::ShownDragOver>(*this);
    Fields.Field_ShownList.Get()->GetOnDragDrop().Bind<&TSelectColumnsForm::ShownDrop>(*this);
    Fields.Field_AddButton.Get()->GetOnClick().Bind<&TSelectColumnsForm::AddClicked>(*this);
    Fields.Field_RemoveButton.Get()->GetOnClick().Bind<&TSelectColumnsForm::RemoveClicked>(*this);
    Fields.Field_UpButton.Get()->GetOnClick().Bind<&TSelectColumnsForm::UpClicked>(*this);
    Fields.Field_DownButton.Get()->GetOnClick().Bind<&TSelectColumnsForm::DownClicked>(*this);
    Fields.Field_ResetButton.Get()->GetOnClick().Bind<&TSelectColumnsForm::ResetClicked>(*this);

    FillAvailable(std::nullopt);
    FillShown(std::nullopt);
    UpdateButtons();
    Describe(*Fields.Field_ShownList.Get());
}

const TColumnChoice& TSelectColumnsForm::Choice(std::uint32_t Id) const
{
    return *std::ranges::find(Selection_.Columns, Id, &TColumnChoice::Id);
}

void TSelectColumnsForm::FillAvailable(std::optional<std::uint32_t> Select)
{
    auto& List = *FormFields.Field_AvailableList.Get();
    if (!Filtered_)
        for (const auto& Group : List.GetGroups().GetValues()) {
            const int Index = std::stoi(Group.Key);
            if (List.GetGroupCollapsed(Group.Key))
                Collapsed_.insert(Index);
            else
                Collapsed_.erase(Index);
        }
    const TSearchQuery Query(std::wstring(FormFields.Field_SearchBox.Get()->GetText()));
    Filtered_ = !Query.Empty();
    const auto Offered = [&](const TColumnChoice& Column) {
        return std::ranges::find(Selection_.Shown, Column.Id) == Selection_.Shown.end() &&
               (Query.MatchesText(Column.Caption) || Query.MatchesText(Column.About));
    };

    std::vector<Dcl::TListViewItem> Items;
    std::vector<Dcl::TListViewGroup> Groups;
    if (Selection_.Groups.empty()) {
        for (const auto& Column : Selection_.Columns)
            if (Offered(Column)) Items.push_back({.Key = KeyOf(Column.Id), .Text = std::wstring(Column.Caption)});
    } else {
        // The list shows the groups in the order they were added and the columns of a
        // group in catalogue order.
        for (int Group = 0; Group < static_cast<int>(Selection_.Groups.size()); ++Group) {
            const auto GroupKey = KeyOf(static_cast<std::uint32_t>(Group));
            const auto First = Items.size();
            for (const auto& Column : Selection_.Columns)
                if (Column.Group == Group && Offered(Column))
                    Items.push_back({.Key = KeyOf(Column.Id), .Text = std::wstring(Column.Caption), .GroupKey = GroupKey});
            const auto Count = Items.size() - First;
            if (Count == 0) continue;
            Groups.push_back({.Key = GroupKey,
                              .Text = FormatUiText(IDS_COLUMN_GROUP_COUNT, Selection_.Groups[Group], Count),
                              .Collapsed = !Filtered_ && Collapsed_.contains(Group)});
        }
    }
    List.SetData(ListColumns(), Dcl::TListItemCollection(std::span<const Dcl::TListViewItem>(Items)),
                 Dcl::TListGroupCollection(std::span<const Dcl::TListViewGroup>(Groups)));
    if (!Select || !List.FindItem(KeyOf(*Select))) return;
    List.SetSelectedKey(KeyOf(*Select));
    List.SetFocusedKey(KeyOf(*Select));
    List.EnsureVisible(KeyOf(*Select));
}

void TSelectColumnsForm::FillShown(std::optional<std::uint32_t> Select)
{
    auto& List = *FormFields.Field_ShownList.Get();
    std::vector<Dcl::TListViewItem> Items;
    for (const auto Id : Selection_.Shown)
        Items.push_back({.Key = KeyOf(Id), .Text = std::wstring(Choice(Id).Caption)});
    // The first column always stays first, so it can be neither selected nor removed.
    Items.front().Enabled = false;
    List.SetData(ListColumns(), Dcl::TListItemCollection(std::span<const Dcl::TListViewItem>(Items)), {});
    if (!Select) return;
    List.SetSelectedKey(KeyOf(*Select));
    List.SetFocusedKey(KeyOf(*Select));
    List.EnsureVisible(KeyOf(*Select));
}

void TSelectColumnsForm::UpdateButtons()
{
    auto& Fields = FormFields;
    auto& Available = *Fields.Field_AvailableList.Get();
    auto& Shown = *Fields.Field_ShownList.Get();
    const auto Selected = IdOf(Shown.GetSelectedKey());
    const auto Count = static_cast<std::ptrdiff_t>(Selection_.Shown.size());
    const auto Index = Selected ? std::ranges::find(Selection_.Shown, *Selected) - Selection_.Shown.begin() : -1;
    Enable(*Fields.Field_AddButton.Get(), !Available.GetSelectedKey().empty(), Available);
    Enable(*Fields.Field_RemoveButton.Get(), Index > 0, Shown);
    Enable(*Fields.Field_UpButton.Get(), Index > 1, Shown);
    Enable(*Fields.Field_DownButton.Get(), Index > 0 && Index + 1 < Count, Shown);
}

void TSelectColumnsForm::Describe(const Dcl::TListView& List)
{
    auto& Title = *FormFields.Field_AboutTitle.Get();
    auto& Text = *FormFields.Field_AboutText.Get();
    const auto Selected = IdOf(List.GetSelectedKey());
    if (!Selected) {
        Title.SetCaption({});
        Text.SetCaption(UiText(IDS_SELECT_A_COLUMN_TO_SEE_WHAT_IT_SHOWS));
        return;
    }
    const auto& Column = Choice(*Selected);
    Title.SetCaption(Column.Caption);
    Text.SetCaption(Column.About);
}

// The position of a column added with the Add button or by activation, which is below the
// selected shown column, or last.
std::size_t TSelectColumnsForm::AddPosition() const
{
    const auto& Shown = Selection_.Shown;
    const auto Selected = IdOf(FormFields.Field_ShownList.Get()->GetSelectedKey());
    return Selected ? std::ranges::find(Shown, *Selected) - Shown.begin() + 1 : Shown.size();
}

// The column goes to the position in the shown columns. The available list then selects
// the next column, so repeated adds walk down the list.
void TSelectColumnsForm::Add(std::uint32_t Id, std::size_t At)
{
    auto& Shown = Selection_.Shown;
    Shown.insert(Shown.begin() + At, Id);

    const auto Items = FormFields.Field_AvailableList.Get()->GetItems().GetValues();
    const auto Item = std::ranges::find(Items, KeyOf(Id), &Dcl::TListViewItem::Key) - Items.begin();
    std::optional<std::uint32_t> Next;
    if (Item + 1 < static_cast<std::ptrdiff_t>(Items.size()))
        Next = IdOf(Items[Item + 1].Key);
    else if (Item > 0)
        Next = IdOf(Items[Item - 1].Key);
    FillAvailable(Next);
    FillShown(Id);
    UpdateButtons();
    Describe(*FormFields.Field_ShownList.Get());
    Preview_(Shown);
}

// The shown list then selects the next column, or the previous one when the removed
// column was last, and the available list selects the removed one.
void TSelectColumnsForm::Remove(std::uint32_t Id)
{
    auto& Shown = Selection_.Shown;
    const auto At = Shown.erase(std::ranges::find(Shown, Id));
    std::optional<std::uint32_t> Next;
    if (At != Shown.end())
        Next = *At;
    else if (std::prev(At) != Shown.begin())
        Next = *std::prev(At);
    FillShown(Next);
    FillAvailable(Id);
    UpdateButtons();
    Describe(*FormFields.Field_ShownList.Get());
    Preview_(Shown);
}

void TSelectColumnsForm::Move(int Step)
{
    auto& Shown = Selection_.Shown;
    const auto Id = *IdOf(FormFields.Field_ShownList.Get()->GetSelectedKey());
    const auto At = std::ranges::find(Shown, Id);
    std::iter_swap(At, At + Step);
    FillShown(Id);
    UpdateButtons();
    Preview_(Shown);
}

// Moves a shown column to the boundary between two shown columns, counted before the
// column leaves its place.
void TSelectColumnsForm::MoveTo(std::uint32_t Id, std::size_t Boundary)
{
    auto& Shown = Selection_.Shown;
    const auto From = static_cast<std::size_t>(std::ranges::find(Shown, Id) - Shown.begin());
    const auto To = Boundary > From ? Boundary - 1 : Boundary;
    if (To == From) return;
    Shown.erase(Shown.begin() + From);
    Shown.insert(Shown.begin() + To, Id);
    FillShown(Id);
    UpdateButtons();
    Preview_(Shown);
}

void TSelectColumnsForm::SearchChanged(Dcl::TComponent&)
{
    FillAvailable(IdOf(FormFields.Field_AvailableList.Get()->GetSelectedKey()));
    UpdateButtons();
}

void TSelectColumnsForm::AvailableSelected(Dcl::TComponent&)
{
    UpdateButtons();
    Describe(*FormFields.Field_AvailableList.Get());
}

void TSelectColumnsForm::ShownSelected(Dcl::TComponent&)
{
    UpdateButtons();
    Describe(*FormFields.Field_ShownList.Get());
}

void TSelectColumnsForm::AvailableActivated(Dcl::TComponent&)
{
    Add(*IdOf(FormFields.Field_AvailableList.Get()->GetActivatedKey()), AddPosition());
}

void TSelectColumnsForm::ShownActivated(Dcl::TComponent&)
{
    Remove(*IdOf(FormFields.Field_ShownList.Get()->GetActivatedKey()));
}

// The available list keeps catalogue order, so it takes only shown columns, as a whole.
void TSelectColumnsForm::AvailableDragOver(Dcl::TComponent&, Dcl::TDragArgs& Over)
{
    const bool FromShown = Over.Source == FormFields.Field_ShownList.Get();
    Over.Effect = FromShown ? Dcl::TDragEffect::Move : Dcl::TDragEffect::None;
}

// Both lists select single rows, so a drag carries one column.
void TSelectColumnsForm::AvailableDrop(Dcl::TComponent&, Dcl::TDragArgs& Drop)
{
    Remove(*IdOf(Drop.Data.GetKeys().front()));
}

// Nothing goes above the first shown column, which always stays first.
void TSelectColumnsForm::ShownDragOver(Dcl::TComponent&, Dcl::TDragArgs& Over)
{
    const bool Local = Over.Source == FormFields.Field_AvailableList.Get() ||
                       Over.Source == FormFields.Field_ShownList.Get();
    Over.Effect = Local ? Dcl::TDragEffect::Move : Dcl::TDragEffect::None;
    if (Local && Over.DropPosition.Index == 0) Over.DropPosition.Index = 1;
}

void TSelectColumnsForm::ShownDrop(Dcl::TComponent&, Dcl::TDragArgs& Drop)
{
    const auto Id = *IdOf(Drop.Data.GetKeys().front());
    const auto At = static_cast<std::size_t>(Drop.DropPosition.Index);
    if (Drop.Source == FormFields.Field_ShownList.Get())
        MoveTo(Id, At);
    else
        Add(Id, At);
}

void TSelectColumnsForm::ShownKeyDown(Dcl::TComponent&, Dcl::TKeyEventArgs& Args)
{
    if (Args.Key != VK_DELETE || Args.Shift != Dcl::TShiftState{}) return;
    Args.Key = 0;
    if (FormFields.Field_RemoveButton.Get()->GetEnabled())
        Remove(*IdOf(FormFields.Field_ShownList.Get()->GetSelectedKey()));
}

void TSelectColumnsForm::AddClicked(Dcl::TComponent&)
{
    Add(*IdOf(FormFields.Field_AvailableList.Get()->GetSelectedKey()), AddPosition());
}

void TSelectColumnsForm::RemoveClicked(Dcl::TComponent&)
{
    Remove(*IdOf(FormFields.Field_ShownList.Get()->GetSelectedKey()));
}

void TSelectColumnsForm::UpClicked(Dcl::TComponent&)
{
    Move(-1);
}

void TSelectColumnsForm::DownClicked(Dcl::TComponent&)
{
    Move(1);
}

void TSelectColumnsForm::ResetClicked(Dcl::TComponent&)
{
    Selection_.Shown = Selection_.Defaults;
    FillShown(std::nullopt);
    FillAvailable(std::nullopt);
    UpdateButtons();
    Describe(*FormFields.Field_ShownList.Get());
    Preview_(Selection_.Shown);
}

bool AskColumns(Dcl::TForm& Owner, TColumnSelection Selection, TColumnPreview Preview)
{
    const auto Adapter = DclForm_SelectColumnsForm::MakeAdapter<TSelectColumnsForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_SelectColumnsForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TSelectColumnsForm&>(Loaded.GetRoot());
    PrepareDialog(Owner, Form, TDialogFont::ShellDlg2);
    Form.Start(std::move(Selection), std::move(Preview));
    return Form.ShowModal(Owner) == Dcl::TModalResult::Accepted;
}

} // namespace TaskMambler
