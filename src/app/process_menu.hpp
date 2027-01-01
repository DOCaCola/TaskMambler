#pragma once
#include "app/page_views.hpp"
#include "app/resource_values_menu.hpp"
#include <dcl/windows_menus.hpp>
#include <optional>

namespace TaskMambler {

// The menu of a process row on the Processes page, without Provide feedback. The page handles
// Expand or Collapse, Restart and End task through the click events of their items. The menu runs
// the other commands itself.
class TProcessMenu final : public Dcl::TContextMenu {
public:
    TProcessMenu(Dcl::TConstructionKey Key, const TPageContext& Context);

    // Shows the items that apply to a row of the given process. Expanded holds the state of
    // an expandable row. An aggregate row stands for several processes, so the commands for
    // one process are unavailable on it.
    void Prepare(const TProcessRow& Process, std::optional<bool> Expanded, bool Aggregate);

    Dcl::TMenuItem& ExpandItem() noexcept { return ExpandItem_; }
    Dcl::TMenuItem& RestartItem() noexcept { return RestartItem_; }
    Dcl::TMenuItem& EndTaskItem() noexcept { return EndTaskItem_; }

private:
    void ResourceValueClicked(Dcl::TComponent& Sender);
    void EfficiencyModeClicked(Dcl::TComponent& Sender);
    void DebugClicked(Dcl::TComponent& Sender);
    void DumpClicked(Dcl::TComponent& Sender);
    void FullLiveDumpClicked(Dcl::TComponent& Sender);
    void KernelStacksDumpClicked(Dcl::TComponent& Sender);
    void LiveDumpSettingsClicked(Dcl::TComponent& Sender);
    void GoToDetailsClicked(Dcl::TComponent& Sender);
    void OpenLocationClicked(Dcl::TComponent& Sender);
    void SearchClicked(Dcl::TComponent& Sender);
    void PropertiesClicked(Dcl::TComponent& Sender);

    IPageHost& Host_;
    ITaskActions& Actions_;
    TSettings& Settings_;
    TResourceValuesItems ResourceValues_;
    // A copy of the prepared row's process, since snapshots replace the page's rows while
    // the menu is open.
    TProcessRow Process_{};
    // In menu order, which is their initialization order.
    Dcl::TMenuItem& ExpandItem_;
    Dcl::TMenuItem& RestartItem_;
    Dcl::TMenuItem& EndTaskItem_;
    Dcl::TMenuItem& ResourceValuesItem_;
    // Checked while the process runs in Efficiency mode. Unavailable on an aggregate row because
    // the mode applies to single processes.
    Dcl::TMenuItem& EfficiencyModeItem_;
    // Shown only when a postmortem debugger is set.
    Dcl::TMenuItem& DebugItem_;
    Dcl::TMenuItem& DumpItem_;
    // The live kernel memory dumps, shown for the System process only and unavailable when the
    // system turns full live kernel reports off.
    Dcl::TMenuItem& LiveDumpItem_;
    Dcl::TMenuItem& GoToDetailsItem_;
    Dcl::TMenuItem& OpenLocationItem_;
    Dcl::TMenuItem& SearchItem_;
    Dcl::TMenuItem& PropertiesItem_;
};

} // namespace TaskMambler
