#pragma once
#include "MainForm.hpp"
#include "app/command_bar.hpp"
#include "app/measurement.hpp"
#include "app/page_views.hpp"
#include "app/process_icons.hpp"
#include "app/snapshot_worker.hpp"
#include "model/monitor_model.hpp"
#include "model/settings.hpp"
#include "system/refresh_trace.hpp"
#include <dcl/windows_tray_icon.hpp>
#include <array>
#include <filesystem>
#include <optional>

namespace TaskMambler {

class TCompactView;
class TSingleInstance;

// What relaunching Task Mambler as administrator needs: the settings file and the arguments
// that the new instance starts with, and this start's single instance, which measurement
// runs lack. AdministratorStartParameters are the arguments of an ordinary start that follows
// Always start as administrator. Runs that do not follow the option have none.
struct TRelaunch {
    std::filesystem::path SettingsPath;
    std::wstring Parameters;
    std::optional<std::wstring> AdministratorStartParameters;
    TSingleInstance* Instance;
};

class TMainForm final : public Dcl::TForm, public IPageHost {
public:
    explicit TMainForm(Dcl::TConstructionKey Key);
    DclForm_MainForm::Fields FormFields;

    // Connects the loaded form to the application state, takes the first snapshot
    // and shows the compact view or the start page. The form must not be shown yet.
    void Start(const TSettings& Settings, ISnapshotSource& Source, ITaskActions& Actions, TMonitorModel& Model,
               Dcl::TApplication& Application, TMeasurement* Measurement,
               std::optional<TRelaunch> Relaunch, bool ShowStartup);
    // Shows the window with the saved placement.
    void Present(int ShowCommand, bool EnsureVisible);
    // Closes the form after the given time. Used for fixed measurement runs.
    void CloseAfter(std::uint32_t Milliseconds);
    // The settings as changed by the user, including the window placement.
    TSettings CurrentSettings() const;

    void EnterSummary(Dcl::TWinControl& Content, int ChildHeight) override;
    void LeaveSummary() override;
    void PageStateChanged() override;
    void RefreshNow() override;
    void SwitchedToWindow() override;
    Dcl::TForm& Form() override { return *this; }
    void GoToProcess(TPageId Page, std::uint32_t ProcessId) override;
    void DetailsColumnsChanged() override;
    void ShowOptions() override;

protected:
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;

public:
    void Handle_FormKeyDown(Dcl::TComponent& Sender, Dcl::TKeyEventArgs& Args);
    void Handle_PageChanged(Dcl::TComponent& Sender);
    void Handle_SearchChanged(Dcl::TComponent& Sender);
    void Handle_NextPageExecuted(Dcl::TComponent& Sender);
    void Handle_PreviousPageExecuted(Dcl::TComponent& Sender);
    void Handle_RefreshTimerElapsed(Dcl::TComponent& Sender);
    void Handle_RefreshNowExecuted(Dcl::TComponent& Sender);
    void Handle_RefreshNowClicked(Dcl::TComponent& Sender);
    void Handle_CopyExecuted(Dcl::TComponent& Sender);
    void Handle_RunNewTaskExecuted(Dcl::TComponent& Sender);
    void Handle_RestartAsAdministratorClicked(Dcl::TComponent& Sender);
    void Handle_ExitClicked(Dcl::TComponent& Sender);
    void Handle_AlwaysOnTopExecuted(Dcl::TComponent& Sender);
    void Handle_MinimizeOnUseClicked(Dcl::TComponent& Sender);
    void Handle_HideWhenMinimizedClicked(Dcl::TComponent& Sender);
    void Handle_ShowAllHistoryClicked(Dcl::TComponent& Sender);
    void Handle_OptionsClicked(Dcl::TComponent& Sender);
    void Handle_UpdateSpeedClicked(Dcl::TComponent& Sender);
    void Handle_GroupByTypeClicked(Dcl::TComponent& Sender);
    void Handle_StatusBarClicked(Dcl::TComponent& Sender);
    void Handle_ExpandAllClicked(Dcl::TComponent& Sender);
    void Handle_CollapseAllClicked(Dcl::TComponent& Sender);

protected:
    void Resize(Dcl::TPixelSize ClientSize) override;

private:
    // The full layout's placement and window size while a summary view replaces it.
    struct TFullLayout {
        Dcl::TFormGeometry Geometry;
        bool Maximized;
        SIZE WindowSize;
    };

    Dcl::TPage& Sheet(TPageId Page) const;
    // An action of the form's action list and an item of its main menu, by ownership path.
    Dcl::TAction& Action(std::string_view Name) const;
    Dcl::TMenuItem& MenuItem(std::string_view Path) const;
    Dcl::TMenuItem& UpdateSpeedItem(TUpdateSpeed Speed) const;
    TPageContext PageContext();
    // The client size of a layout: its saved size, or the default window size.
    Dcl::TLogicalSize LayoutClientSize(bool Compact) const;
    // The active layout's normal placement, also while the graph summary view replaces it.
    TWindowPlacement CurrentPlacement() const;
    // Shows the compact view or the menu, tabs and pages, as the settings choose.
    void ApplyLayout();
    void SetCompact(bool Compact, TPageId FullPage = TPageId::Processes);
    // Shows Fewer details or More details, Run new task and the current view's commands in
    // the toolbar.
    void UpdateToolbar();
    void ShowPage(TPageId Page);
    // Hands the search to the active page when it filters its rows.
    void ApplySearch();
    // Whether the user holds Ctrl in the window, which freezes the shown rows: the Ctrl key is
    // down and the window or a window it owns is in the foreground.
    bool UpdatesHeld() const;
    // Shows the page Offset tabs away from the active one, wrapping around at the ends.
    void ShowNeighborPage(int Offset);
    // Asks the snapshot thread for the next snapshot.
    void Refresh();
    // Hands the snapshot thread what the shown page and columns need when that changed.
    void UpdateSnapshotRequest();
    // Shows a snapshot that the snapshot thread delivered.
    void Receive(const TCollectedSnapshot& Collected);
    // Brings the window to the front, restoring it when minimized or hidden. The application does
    // this for a double click on its notification icon and for a second start.
    void Activate();
    void CreateTrayIcon();
    // Shows the CPU load in the notification icon and the system totals in its tooltip.
    void UpdateTrayIcon();
    void TrayMenuOpening(Dcl::TComponent& Sender);
    void TrayRestoreClicked(Dcl::TComponent& Sender);
    void TrayCloseClicked(Dcl::TComponent& Sender);
    void TrayDoubleClicked(Dcl::TComponent& Sender);
    void Idle(Dcl::TComponent& Sender, bool& Done);
    void MessageArrived(Dcl::TComponent& Sender, const MSG& Message, bool& Handled);
    TPageView& ActiveView() const { return *Views_[static_cast<std::size_t>(ActivePage_)]; }
    // The compact view or the active page.
    TPageView& CurrentView() const;
    void UpdatePageState();
    void ApplyUpdateSpeed();
    void ApplyAlwaysOnTop();
    // Sets the application's color mode to the app theme. DCL repaints the open windows.
    void ApplyAppTheme();
    // Brings the window and the views in line with the settings the Preferences dialog wrote.
    void ApplyOptions();
    // Hands over to a new instance that starts with the verb and arguments.
    void Restart(const wchar_t* Verb, const std::wstring& Parameters);
    // Gives the form and its panels the page background, which is darker than DCL's window
    // color in dark mode.
    void ApplyPageColors();
    void UpdateMenuChecks();
    // Shows the status bar in the full view while the setting asks for it.
    void ShowStatusBar();
    // Sizes the status bar's first panel to the Fewer details button it holds.
    void FitLayoutPanel();
    // Shows CPU usage, physical memory use and process count from the latest snapshot.
    void UpdateStatusBar();
    // While a menu is open, the status bar shows the highlighted command's description in one
    // field without borders and shows its fields again for an item without one, such as a
    // separator.
    void MenuStarted(Dcl::TComponent& Sender);
    void HintChanged(Dcl::TComponent& Sender);
    void MenuCompleted(Dcl::TComponent& Sender);
    void CloseTimerElapsed(Dcl::TComponent& Sender);

    TSettings Settings_;
    // Set by Start. The snapshot thread collects from it.
    ISnapshotSource* Source_ = nullptr;
    ITaskActions* Actions_ = nullptr;
    TMonitorModel* Model_ = nullptr;
    Dcl::TApplication* Application_ = nullptr;
    // Whether a menu is open. The application's hint also follows the control under the
    // pointer, which the status bar does not show.
    bool MenuOpen_ = false;
    TRefreshTrace UiTrace_;
    TMeasurement* Measurement_ = nullptr;
    std::optional<TRelaunch> Relaunch_;
    TProcessIcons Icons_;
    // Created by Start.
    TCommandBar* CommandBar_ = nullptr;
    // Fewer details in the status bar's first panel. Created by Start.
    Dcl::TToolBar* LayoutBar_ = nullptr;
    // Created when the compact view is first shown. A component of the form.
    TCompactView* Compact_ = nullptr;
    // Views are components owned by their pages.
    std::array<TPageView*, PageCount> Views_{};
    TPageId ActivePage_ = TPageId::Processes;
    bool Maximized_ = false;
    bool Iconic_ = false;
    // Whether the message being dispatched is a key press in the tab strip, so a page
    // change comes from keyboard navigation there.
    bool TabStripKey_ = false;
    // Created on the first idle turn after the window painted.
    Dcl::TTrayIcon* Tray_ = nullptr;
    Dcl::TMenuItem* TrayRestoreItem_ = nullptr;
    std::optional<TFullLayout> FullLayout_;
    // What the snapshots read beyond what every page needs.
    TSnapshotRequest SnapshotRequest_;
    // Created by Present once the window painted. Destroyed first, which stops the snapshot
    // thread.
    std::optional<TSnapshotWorker> Worker_;
    // The text of the search box, which every page that filters its rows applies.
    TSearchQuery Search_;
    // Whether a snapshot arrived while Ctrl was held, so the view shows an older one.
    bool ViewBehind_ = false;
};

} // namespace TaskMambler
