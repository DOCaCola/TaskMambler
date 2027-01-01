#include "app/process_menu.hpp"
#include "model/ui_text.hpp"
#include "app/dump_dialogs.hpp"
#include "app/live_dump_dialogs.hpp"
#include "app/shell_commands.hpp"
#include "app/task_commands.hpp"
#include <string_view>

namespace TaskMambler {

TProcessMenu::TProcessMenu(Dcl::TConstructionKey Key, const TPageContext& Context)
    : TContextMenu(Key), Host_(Context.Host), Actions_(Context.Actions), Settings_(Context.Settings),
      ResourceValues_(Context.Settings.ResourceValues),
      ExpandItem_(AddItem(Dcl::TMenuItemKind::Command)), RestartItem_(AddItem(Dcl::TMenuItemKind::Command)),
      EndTaskItem_(AddItem(Dcl::TMenuItemKind::Command)), ResourceValuesItem_(AddItem(Dcl::TMenuItemKind::Submenu)),
      EfficiencyModeItem_(AddItem(Dcl::TMenuItemKind::Command)),
      DebugItem_(AddItem(Dcl::TMenuItemKind::Command)), DumpItem_(AddItem(Dcl::TMenuItemKind::Command)),
      LiveDumpItem_(AddItem(Dcl::TMenuItemKind::Submenu)), GoToDetailsItem_(AddItem(Dcl::TMenuItemKind::Command)),
      OpenLocationItem_(AddItem(Dcl::TMenuItemKind::Command)), SearchItem_(AddItem(Dcl::TMenuItemKind::Command)),
      PropertiesItem_(AddItem(Dcl::TMenuItemKind::Command))
{
    // Separators before Debug and Go to details.
    InsertItem(5, Dcl::TMenuItemKind::Separator);
    InsertItem(9, Dcl::TMenuItemKind::Separator);

    RestartItem_.SetCaption(UiText(IDS_RESTART));
    EndTaskItem_.SetCaption(UiText(IDS_END_TASK));
    ResourceValues_.Build<&TProcessMenu::ResourceValueClicked>(ResourceValuesItem_, UiText(IDS_DISK_MENU_K), *this);
    EfficiencyModeItem_.SetCaption(UiText(IDS_EFFICIENCY_MODE_MENU));
    EfficiencyModeItem_.GetOnClick().Bind<&TProcessMenu::EfficiencyModeClicked>(*this);
    DebugItem_.SetCaption(UiText(IDS_DEBUG));
    DebugItem_.GetOnClick().Bind<&TProcessMenu::DebugClicked>(*this);
    DumpItem_.SetCaption(UiText(IDS_CREATE_DUMP_FILE));
    DumpItem_.GetOnClick().Bind<&TProcessMenu::DumpClicked>(*this);
    LiveDumpItem_.SetCaption(UiText(IDS_CREATE_LIVE_KERNEL_DUMP_FILE));
    auto& FullItem = LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Command);
    FullItem.SetCaption(UiText(IDS_FULL_LIVE_KERNEL_DUMP));
    FullItem.GetOnClick().Bind<&TProcessMenu::FullLiveDumpClicked>(*this);
    auto& StacksItem = LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Command);
    StacksItem.SetCaption(UiText(IDS_KERNEL_STACKS_DUMP));
    StacksItem.GetOnClick().Bind<&TProcessMenu::KernelStacksDumpClicked>(*this);
    LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Separator);
    auto& SettingsItem = LiveDumpItem_.AddItem(Dcl::TMenuItemKind::Command);
    SettingsItem.SetCaption(UiText(IDS_CHANGE_MEMORY_DUMP_SETTINGS));
    SettingsItem.GetOnClick().Bind<&TProcessMenu::LiveDumpSettingsClicked>(*this);
    GoToDetailsItem_.SetCaption(UiText(IDS_GO_TO_DETAILS));
    GoToDetailsItem_.GetOnClick().Bind<&TProcessMenu::GoToDetailsClicked>(*this);
    OpenLocationItem_.SetCaption(UiText(IDS_OPEN_FILE_LOCATION));
    OpenLocationItem_.GetOnClick().Bind<&TProcessMenu::OpenLocationClicked>(*this);
    SearchItem_.SetCaption(UiText(IDS_SEARCH_ONLINE));
    SearchItem_.GetOnClick().Bind<&TProcessMenu::SearchClicked>(*this);
    PropertiesItem_.SetCaption(UiText(IDS_PROPERTIES));
    PropertiesItem_.GetOnClick().Bind<&TProcessMenu::PropertiesClicked>(*this);
}

// Process menu rules: Restart only for Explorer, no End task, dump or Go to details for the
// kernel's processes, and no file commands for an aggregate or a process without an image file.
void TProcessMenu::Prepare(const TProcessRow& Process, std::optional<bool> Expanded, bool Aggregate)
{
    Process_ = Process;
    ExpandItem_.SetVisible(Expanded.has_value());
    // The application makes a shown Expand or Collapse the default command.
    ExpandItem_.SetDefault(Expanded.has_value());
    if (Expanded) ExpandItem_.SetCaption(*Expanded ? UiText(IDS_COLLAPSE) : UiText(IDS_EXPAND));
    RestartItem_.SetVisible(Process.Explorer);
    EndTaskItem_.SetEnabled(!Process.Kernel);
    ResourceValues_.Show();
    const bool OneProcess = !Aggregate && !Process.Kernel;
    EfficiencyModeItem_.SetEnabled(!Aggregate && EfficiencyModeAvailable(Process));
    EfficiencyModeItem_.SetChecked(!Aggregate && Process.EfficiencyMode);
    DebugItem_.SetVisible(Actions_.DebuggerInstalled());
    DebugItem_.SetEnabled(OneProcess);
    DumpItem_.SetEnabled(OneProcess);
    const bool LiveDump = !Aggregate && OffersLiveKernelDump(Process);
    LiveDumpItem_.SetVisible(LiveDump);
    LiveDumpItem_.SetEnabled(LiveDump && !Actions_.LiveKernelDumpsDisabled());
    GoToDetailsItem_.SetEnabled(OneProcess);
    const bool HasFile = !Aggregate && !Process.Text->ImagePath.empty();
    OpenLocationItem_.SetEnabled(HasFile);
    PropertiesItem_.SetEnabled(HasFile);
}

void TProcessMenu::ResourceValueClicked(Dcl::TComponent& Sender)
{
    ResourceValues_.Choose(Sender);
    Host_.RefreshNow();
}

void TProcessMenu::DebugClicked(Dcl::TComponent&)
{
    ReportFailure(Host_.Form().GetHandle(), UiText(IDS_DEBUGGER_NOT_ATTACHED), Actions_.AttachDebugger(Process_.Key));
}

void TProcessMenu::EfficiencyModeClicked(Dcl::TComponent&)
{
    if (ToggleEfficiencyMode(Host_.Form().GetHandle(), Actions_, Process_, Settings_.ConfirmEfficiencyMode))
        Host_.RefreshNow();
}

void TProcessMenu::DumpClicked(Dcl::TComponent&)
{
    CreateDumpFile(Host_.Form(), Actions_, Process_);
}

void TProcessMenu::FullLiveDumpClicked(Dcl::TComponent&)
{
    CreateLiveKernelDump(Host_.Form(), Actions_, TLiveDumpKind::Full, Settings_.LiveDump);
}

void TProcessMenu::KernelStacksDumpClicked(Dcl::TComponent&)
{
    CreateLiveKernelDump(Host_.Form(), Actions_, TLiveDumpKind::KernelStacks, Settings_.LiveDump);
}

void TProcessMenu::LiveDumpSettingsClicked(Dcl::TComponent&)
{
    Host_.ShowOptions();
}

void TProcessMenu::GoToDetailsClicked(Dcl::TComponent&)
{
    Host_.GoToProcess(TPageId::Details, Process_.ProcessId);
}

void TProcessMenu::OpenLocationClicked(Dcl::TComponent&)
{
    ShellCommands::OpenFileLocation(Process_.Text->ImagePath);
}

void TProcessMenu::SearchClicked(Dcl::TComponent&)
{
    ShellCommands::SearchOnline(SearchWords(Process_));
}

void TProcessMenu::PropertiesClicked(Dcl::TComponent&)
{
    ShellCommands::ShowProperties(Host_.Form().GetHandle(), Process_.Text->ImagePath);
}

} // namespace TaskMambler
