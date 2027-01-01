#pragma once
#include "model/monitor_model.hpp"
#include "model/search.hpp"
#include "model/settings.hpp"
#include "model/snapshot.hpp"
#include "model/task_actions.hpp"
#include "controls/command_icons.hpp"
#include <dcl/trend_history.hpp>
#include <dcl/windows_actions.hpp>
#include <dcl/windows_pages.hpp>
#include <memory>
#include <string>
#include <vector>

namespace TaskMambler {

class TProcessIcons;

// Services the main form offers to the page views.
class IPageHost {
public:
    // Enters one of the summary views: hides the menu, the toolbar and the tabs and shows
    // Content, a pane of the page, alone on the form. The window keeps the pane's width, and its
    // height becomes ChildHeight, the height of the pane's content in device pixels, plus 35, or
    // the pane's height when the content is higher. The full layout's placement is kept for
    // saving and for LeaveSummary.
    virtual void EnterSummary(Dcl::TWinControl& Content, int ChildHeight) = 0;
    // Shows the menu, the toolbar and the tabs again and gives the window its full
    // size at its current position. The page returns its content to its own place first.
    virtual void LeaveSummary() = 0;
    // The page's selection changed, so Copy, the page's commands or Expand all may have
    // become available or unavailable.
    virtual void PageStateChanged() = 0;
    // Takes the next snapshot at once, after an action changed the system.
    virtual void RefreshNow() = 0;
    // A command activated another app's window. Minimizes the form with Options > Minimize on use.
    virtual void SwitchedToWindow() = 0;
    // The main form, which owns the pages' dialogs.
    virtual Dcl::TForm& Form() = 0;
    // Shows the Details or the Services page with the rows of the given process selected,
    // as Go to details and Go to service(s) do.
    virtual void GoToProcess(TPageId Page, std::uint32_t ProcessId) = 0;
    // The Details page's column layout changed, which may show or hide columns whose
    // values the snapshots read only while they are shown.
    virtual void DetailsColumnsChanged() = 0;
    // Shows the Preferences dialog and applies the options the user confirms.
    virtual void ShowOptions() = 0;

protected:
    ~IPageHost() = default;
};

struct TPageContext {
    TMonitorModel& Model;
    IPageHost& Host;
    // The form's settings. Pages change their own part, for example column layouts.
    TSettings& Settings;
    ITaskActions& Actions;
    // The rendering of trend graphs when the view is created. SetGraphRendering changes it later.
    Dcl::TTrendRendering Rendering;
    // The form's Copy action (Ctrl+C) for the pages' context menus.
    Dcl::TAction& CopyAction;
    // The form's Run new task and Always on top actions, which context menus offer too.
    Dcl::TAction& RunNewTaskAction;
    Dcl::TAction& AlwaysOnTopAction;
    // The icons of processes and windows, shared by the views that show them.
    TProcessIcons& Icons;
};

inline Dcl::TTrendRendering GraphRendering(const TSettings& Settings)
{
    return Settings.SmoothGraphs ? Dcl::TTrendRendering::Antialiased : Dcl::TTrendRendering::Aliased;
}

// Where the toolbar shows a page command: a button of the bar, an item of its See more menu, or
// an item of that menu's View submenu. Buttons that do not fit the bar's width move to the See
// more menu.
enum class TCommandPlacement { Toolbar, Menu, ViewMenu };

// A command of the toolbar above the pages, for example End task.
struct TPageCommand {
    // The label with its access key.
    std::wstring_view Caption;
    // The tooltip, as short text and description separated by '|', which menu items show in
    // the status bar.
    std::wstring_view Hint;
    TIconGlyph Glyph;
    bool Enabled;
    TCommandPlacement Placement = TCommandPlacement::Toolbar;
    // Whether a separator precedes the command among the commands of its placement.
    bool SeparatorBefore = false;
    // Whether a menu item shows a check mark.
    bool Checked = false;
};

// The content of one page. A view is a component owned by its tab sheet. It is created
// when its page is first shown and applies snapshots only while its page is active.
class TPageView {
public:
    // The view may keep the snapshot until the next one arrives.
    virtual void Apply(const std::shared_ptr<const TSnapshot>& Snapshot) = 0;
    // Whether Copy (Ctrl+C) has something to copy on this page.
    virtual bool CanCopy() const = 0;
    virtual std::wstring CopyText() const = 0;
    // Redraws the page's trend graphs with the given rendering.
    virtual void SetGraphRendering(Dcl::TTrendRendering Rendering) = 0;
    // The page's commands in the toolbar from left to right, followed by the commands of
    // its See more menu from top to bottom. They may depend on the selection.
    virtual std::vector<TPageCommand> Commands() const = 0;
    // Runs the command at the given position of Commands.
    virtual void RunCommand(std::size_t Index) = 0;
    // Whether View > Expand all and Collapse all apply to this page.
    virtual bool HasExpandableRows() const = 0;
    virtual void SetAllExpanded(bool Expanded) = 0;
    // Moves the keyboard focus into the page when a page is shown other than by keyboard
    // navigation in the tab strip.
    virtual void FocusView() = 0;
    // The icon worker delivered icons that the page's rows may show. Pages without icons
    // ignore it.
    virtual void IconsChanged() {}

protected:
    ~TPageView() = default;
};

// A page that GoToProcess can select a process's rows on.
class IProcessPage {
public:
    // Selects and shows the rows of the process. Selects nothing for a process without rows.
    virtual void SelectProcess(std::uint32_t ProcessId) = 0;

protected:
    ~IProcessPage() = default;
};

// A page whose rows the search box filters. The query stays when the user switches pages.
class ISearchPage {
public:
    // Shows only the rows that match the query, at once and with every later snapshot. A row
    // with children shows when it or one of its children matches. A row that matches itself
    // shows all its children, another only the children that match.
    virtual void SetSearch(const TSearchQuery& Query) = 0;

protected:
    ~ISearchPage() = default;
};

TPageView& CreatePageView(TPageId Page, Dcl::TTabSheet& Sheet, const TPageContext& Context);

} // namespace TaskMambler
