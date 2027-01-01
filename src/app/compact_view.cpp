#include "app/compact_view.hpp"
#include "controls/palette.hpp"
#include "model/ui_text.hpp"
#include "app/process_icons.hpp"
#include "app/shell_commands.hpp"
#include "app/task_commands.hpp"
#include "app/usage.hpp"
#include <algorithm>
#include <stdexcept>

namespace TaskMambler {
namespace {

constexpr std::uint32_t NameColumn = 0;

} // namespace

TCompactView::TCompactView(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TPanel(Key), Host_(Context.Host), Actions_(Context.Actions), Model_(Context.Model), Icons_(Context.Icons),
      Table_(Create<TResourceTable>(Style_, static_cast<IRowProvider&>(*this), TTableKind::List,
                                    std::vector<TTableColumn>{{NameColumn, UiText(IDS_NAME), 200, true, TCellAlignment::Left,
                                                               false, true, false, false}},
                                    NameColumn, false)),
      Menu_(Create<Dcl::TContextMenu>()), SwitchToItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      EndTaskItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      RunNewTaskItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      AlwaysOnTopItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      FileSeparator_(Menu_.AddItem(Dcl::TMenuItemKind::Separator)),
      LocationItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      SearchItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command)),
      PropertiesItem_(Menu_.AddItem(Dcl::TMenuItemKind::Command))
{
    SetBevelOuter(Dcl::TPanelBevel::None);
    SetShowCaption(false);
    SetBackgroundColor(PageBackground());
    Table_.SetEmptyText(UiText(IDS_NO_APPS_ARE_OPEN));
    Table_.SetAlign(Dcl::TAlign::Client);
    Table_.SetParent(this);
    Table_.GetOnSelect().Bind<&TCompactView::SelectionChanged>(*this);
    Table_.GetOnActivate().Bind<&TCompactView::Activated>(*this);
    Table_.GetOnDelete().Bind<&TCompactView::DeletePressed>(*this);

    // Commands available in compact view.
    SwitchToItem_.SetCaption(UiText(IDS_SWITCH_TO));
    SwitchToItem_.GetOnClick().Bind<&TCompactView::SwitchToClicked>(*this);
    EndTaskItem_.SetCaption(UiText(IDS_END_TASK));
    EndTaskItem_.GetOnClick().Bind<&TCompactView::EndTaskClicked>(*this);
    RunNewTaskItem_.SetAction(Dcl::TComponentRef<Dcl::TAction>(Context.RunNewTaskAction));
    AlwaysOnTopItem_.SetAction(Dcl::TComponentRef<Dcl::TAction>(Context.AlwaysOnTopAction));
    LocationItem_.SetCaption(UiText(IDS_OPEN_FILE_LOCATION));
    SearchItem_.SetCaption(UiText(IDS_SEARCH_ONLINE));
    PropertiesItem_.SetCaption(UiText(IDS_PROPERTIES));
    LocationItem_.GetOnClick().Bind<&TCompactView::OpenLocationClicked>(*this);
    SearchItem_.GetOnClick().Bind<&TCompactView::SearchClicked>(*this);
    PropertiesItem_.GetOnClick().Bind<&TCompactView::PropertiesClicked>(*this);
    Menu_.GetOnOpening().Bind<&TCompactView::MenuOpening>(*this);
}

void TCompactView::Apply(const std::shared_ptr<const TSnapshot>& Snapshot)
{
    Snapshot_ = Snapshot;
    Icons_.Update(TIconPage::Compact, *Snapshot_);
    Tree_ = Model_.ProcessTree();
    const auto& Entries = Tree_.Entries();
    const auto& Processes = *Snapshot_->Processes;
    Rows_.clear();
    for (std::size_t Entry = 0; Entry < Entries.size(); ++Entry)
        if (Entries[Entry].Group == TProcessGroup::App) Rows_.push_back(Entry);
    std::ranges::sort(Rows_, [&](std::size_t A, std::size_t B) {
        const auto& Captions = Model_.ProcessCaptions();
        const int Order = CompareText(EntryName(*Snapshot_, Captions, Entries[A]), EntryName(*Snapshot_, Captions, Entries[B]));
        return Order != 0 ? Order < 0 : Processes[Entries[A].Root].Key < Processes[Entries[B].Root].Key;
    });
    Table_.RowsChanged();
}

void TCompactView::FocusView()
{
    if (Table_.HandleAllocated()) SetFocus(Table_.GetHandle());
}

void TCompactView::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TPanel::PresentationChanged(Change);
    SetBackgroundColor(PageBackground());
}

std::wstring TCompactView::CopyText() const
{
    throw std::logic_error("The compact view has nothing to copy.");
}

void TCompactView::SetAllExpanded(bool)
{
    throw std::logic_error("The compact view has no expandable rows.");
}

void TCompactView::SetExpanded(std::size_t, bool)
{
    throw std::logic_error("The compact view has no expandable rows.");
}

std::uint64_t TCompactView::Key(std::size_t Row) const
{
    return RootOfRow(Row).Key;
}

void TCompactView::FormatGroup(std::size_t, TShortText&) const
{
    throw std::logic_error("The compact view has no group rows.");
}

void TCompactView::FormatCell(std::size_t Row, std::uint32_t, TCellText& Cell) const
{
    const auto& Entry = EntryOfRow(Row);
    Cell.Text.Assign(EntryName(*Snapshot_, Model_.ProcessCaptions(), Entry));
    Cell.Icon = Icons_.EntryIcon(RootOfRow(Row), Aggregated(*Snapshot_, Entry));
}

HWND TCompactView::SelectedWindow() const
{
    const auto Row = Table_.Selected();
    if (!Row) return nullptr;
    const auto Windows = Tree_.Windows(EntryOfRow(*Row));
    if (Windows.empty()) return nullptr;
    return reinterpret_cast<HWND>((*Snapshot_->Windows)[Windows.front()].Handle);
}

void TCompactView::SwitchToSelected()
{
    const auto Window = SelectedWindow();
    if (!Window) return;
    // The application minimizes itself with Options > Minimize on use before it switches.
    Host_.SwitchedToWindow();
    ShellCommands::SwitchTo(Window);
}

void TCompactView::EndTask()
{
    const auto Row = Table_.Selected().value();
    EndTasks(GetHandle(), Actions_, *Snapshot_, Tree_.Members(EntryOfRow(Row)));
    Host_.RefreshNow();
}

void TCompactView::SelectionChanged(Dcl::TComponent&)
{
    Host_.PageStateChanged();
}

void TCompactView::Activated(Dcl::TComponent&)
{
    SwitchToSelected();
}

void TCompactView::DeletePressed(Dcl::TComponent&)
{
    EndTask();
}

void TCompactView::MenuOpening(Dcl::TComponent&)
{
    const auto Row = Table_.Selected();
    const bool HasFile = Row && !RootOfRow(*Row).Text->ImagePath.empty();
    const bool CanSwitch = SelectedWindow() != nullptr;
    SwitchToItem_.SetEnabled(CanSwitch);
    // The application makes an enabled Switch to the default command.
    SwitchToItem_.SetDefault(CanSwitch);
    EndTaskItem_.SetEnabled(Row.has_value());
    LocationItem_.SetEnabled(HasFile);
    SearchItem_.SetEnabled(Row.has_value());
    PropertiesItem_.SetEnabled(HasFile);
}

void TCompactView::SwitchToClicked(Dcl::TComponent&)
{
    SwitchToSelected();
}

void TCompactView::EndTaskClicked(Dcl::TComponent&)
{
    EndTask();
}

void TCompactView::OpenLocationClicked(Dcl::TComponent&)
{
    ShellCommands::OpenFileLocation(RootOfRow(Table_.Selected().value()).Text->ImagePath);
}

void TCompactView::SearchClicked(Dcl::TComponent&)
{
    ShellCommands::SearchOnline(SearchWords(RootOfRow(Table_.Selected().value())));
}

void TCompactView::PropertiesClicked(Dcl::TComponent&)
{
    ShellCommands::ShowProperties(GetHandle(), RootOfRow(Table_.Selected().value()).Text->ImagePath);
}

} // namespace TaskMambler
