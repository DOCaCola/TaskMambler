#include "app/main_form.hpp"
#include "model/ui_text.hpp"
#include "app/clipboard.hpp"
#include "app/command_line.hpp"
#include "app/compact_view.hpp"
#include "app/options_form.hpp"
#include "app/performance_view.hpp"
#include "app/resource_ids.h"
#include "app/shell_commands.hpp"
#include "app/single_instance.hpp"
#include "app/usage.hpp"
#include "controls/palette.hpp"
#include "system/task_manager.hpp"
#include <dcl/windows_application_events.hpp>
#include <dcl/windows_images.hpp>
#include <dcl/windows_timer.hpp>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <system_error>

namespace TaskMambler {
namespace {

constexpr std::array<std::string_view, PageCount> PageNames{
    "processes", "performance", "app_history", "startup", "users", "details", "services"};

// The default outer window sizes at 96 DPI.
constexpr Dcl::TLogicalSize CompactWindowSize{379, 372}, FullWindowSize{680, 600};

constexpr std::array AllPages{TPageId::Processes, TPageId::Performance, TPageId::AppHistory, TPageId::Startup,
                              TPageId::Users,     TPageId::Details,     TPageId::Services};
constexpr std::array AllSpeeds{TUpdateSpeed::High, TUpdateSpeed::Normal, TUpdateSpeed::Low, TUpdateSpeed::Paused};

bool IsOnSomeMonitor(const TWindowPlacement& Placement)
{
    const POINT Corner{Placement.X, Placement.Y};
    return MonitorFromPoint(Corner, MONITOR_DEFAULTTONULL) != nullptr;
}

// The client size of an overlapped window with the given outer size at 96 DPI.
Dcl::TLogicalSize ClientSizeOf(Dcl::TLogicalSize WindowSize, bool Menu)
{
    RECT Frame{};
    AdjustWindowRectExForDpi(&Frame, WS_OVERLAPPEDWINDOW, Menu, 0, USER_DEFAULT_SCREEN_DPI);
    return {WindowSize.Width - (Frame.right - Frame.left), WindowSize.Height - (Frame.bottom - Frame.top)};
}

// The application moves its automatic graph scales one tier per refresh at the High and Normal
// update speeds, and at once at Low and while paused.
bool GradualScale(TUpdateSpeed Speed)
{
    return Speed == TUpdateSpeed::High || Speed == TUpdateSpeed::Normal;
}

// The processes are read while the window is not minimized. As in the fast path for a minimized
// window, the snapshots then read only the system figures, which the notification icon and the
// Performance page's graphs keep recording. The process values that cost a query of every process
// are read while the Details page shows a column of them, and the GPUs' DirectX versions while
// the Performance page is shown.
TSnapshotRequest SnapshotRequestFor(const TSettings& Settings, TPageId Page, bool Minimized)
{
    if (Minimized) return {};
    if (Settings.CompactView) return {.Processes = true};
    if (Page == TPageId::Performance) return {.Processes = true, .DirectXVersions = true};
    if (Page != TPageId::Details) return {.Processes = true};
    const auto Visible = [&](TDetailsColumn Column) {
        return std::ranges::any_of(Settings.Details.Columns, [&](const TColumnLayout<TDetailsColumn>& Layout) {
            return Layout.Column == Column && Layout.Visible;
        });
    };
    using enum TDetailsColumn;
    return {.Processes = true, .ProcessDetails = TProcessDetailRequest{
        .GuiObjects = Visible(UserObjects) || Visible(GdiObjects),
        .UacVirtualization = Visible(UacVirtualization),
        .DpiAwareness = Visible(DpiAwareness),
        .EnterpriseContext = Visible(EnterpriseContext),
        .GpuMemory = Visible(DedicatedGpuMemory) || Visible(SharedGpuMemory) || Visible(DedicatedNpuMemory) ||
                     Visible(SharedNpuMemory),
    }};
}

// The search box keeps its text editor in a child window and passes the focus on to it.
bool HasFocusWithin(HWND Window)
{
    const HWND Focus = GetFocus();
    return Focus == Window || IsChild(Window, Focus);
}

} // namespace

TMainForm::TMainForm(Dcl::TConstructionKey Key)
    : TForm(Key),
      // Icons arrive only after a page applied a snapshot, so the current page exists then.
      Icons_(GetContext().GetDispatcher(), Dcl::TComponentRef<Dcl::TComponent>(*this),
             [this] { CurrentView().IconsChanged(); })
{
}

void TMainForm::Start(const TSettings& Settings, ISnapshotSource& Source, ITaskActions& Actions,
                      TMonitorModel& Model, Dcl::TApplication& Application, TMeasurement* Measurement,
                      std::optional<TRelaunch> Relaunch, bool ShowStartup)
{
    Settings_ = Settings;
    if (ShowStartup) Settings_.CompactView = false;
    Source_ = &Source;
    Actions_ = &Actions;
    Model_ = &Model;
    Application_ = &Application;
    ApplyAppTheme();
    ApplyPageColors();
    Measurement_ = Measurement;
    Relaunch_ = std::move(Relaunch);
    auto& Restart = MenuItem("FileMenu.RestartAsAdministratorItem");
    Restart.SetVisible(Relaunch_.has_value());
    if (Relaunch_) {
        // Leave the Shell image list to the process icon worker.
        const auto Size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
        HICON ShieldIcon;
        const auto Result = LoadIconWithScaleDown(nullptr, IDI_SHIELD, Size, Size, &ShieldIcon);
        if (FAILED(Result)) throw std::system_error(Result, std::system_category(), "LoadIconWithScaleDown");
        const TIcon Shield(ShieldIcon);
        auto& Icons = Create<Dcl::TImageList>(Dcl::TPixelSize{Size, Size});
        FormFields.Field_MainMenu.Get()->SetImages(Dcl::TComponentRef<Dcl::TImageList>(Icons));
        Restart.SetImageIndex(Icons.AddIcon(Shield.get()));
    }
    // Without a saved position Windows places the window.
    const auto& Saved = Settings_.CompactView ? Settings_.CompactWindow : Settings_.FullWindow;
    auto Position = std::get<Dcl::TFormGeometry>(GetGeometry()).DesktopPosition;
    if (Saved && IsOnSomeMonitor(*Saved)) {
        SetPlacement(Dcl::TFormPlacement::Manual);
        Position = {Saved->X, Saved->Y};
        if (Saved->Maximized) SetWindowState(Dcl::TWindowState::Maximized);
    }
    SetGeometry(Dcl::TFormGeometry{Position, LayoutClientSize(Settings_.CompactView)});
    UpdateMenuChecks();
    ApplyUpdateSpeed();
    CommandBar_ = &Create<TCommandBar>(
        *this, Action("RunNewTaskAction"),
        [this] { SetCompact(!Settings_.CompactView); },
        [this](std::size_t Index) { CurrentView().RunCommand(Index); });
    CommandBar_->SetParent(FormFields.Field_CommandHost.Get());
    // The toolbar takes the keyboard focus before the search box, from left to right.
    FormFields.Field_CommandHost.Get()->SetTabOrder(0);
    // Fewer details in the status bar's first panel, at the bottom-left position. It runs after
    // its click has returned, since it hides the status bar.
    auto& StatusBar = *FormFields.Field_StatusBar.Get();
    LayoutBar_ = &Create<Dcl::TToolBar>();
    LayoutBar_->SetAlign(Dcl::TAlign::None);
    // The Fewer details link is a tab stop.
    LayoutBar_->SetTabStop(true);
    // A toolbar is as high as its configured height or its button row, whichever is
    // higher. The status bar grows to fit it, so the configured height stays below the row's.
    LayoutBar_->SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, 0});
    LayoutBar_->SetShowCaptions(true);
    LayoutBar_->SetImages(Dcl::TComponentRef<Dcl::TImageList>(CommandBar_->Icons().Images()));
    auto& LayoutButton = LayoutBar_->AddItem(Dcl::TToolBarButtonStyle::Push);
    LayoutButton.SetLocalPresentation(Dcl::TToolBarButtonStyle::Push, UiText(IDS_FEWER_DETAILS),
                                      UiText(IDS_HINT_FEWER_DETAILS), CommandBar_->Icons().Index(Glyphs::FewerDetails),
                                      true, false);
    LayoutButton.GetOnClick().BindRuntime(*this, [this](Dcl::TComponent&) {
        GetContext().GetDispatcher().Queue(Dcl::TComponentRef<Dcl::TComponent>(*this), [this] { SetCompact(true); });
    });
    LayoutBar_->SetParent(&StatusBar);
    auto LayoutPanel = StatusBar.GetPanel(0);
    LayoutPanel.Control = Dcl::TComponentRef<Dcl::TWinControl>(*LayoutBar_);
    StatusBar.SetPanel(0, LayoutPanel);
    // The name of its tab strip.
    FormFields.Field_Tabs.Get()->SetAccessibleName(Dcl::TExplicitAccessibleText{std::wstring(UiText(IDS_TAB_CONTROL))});
    auto& Events = Create<Dcl::TApplicationEvents>();
    Events.GetOnMessage().Bind<&TMainForm::MessageArrived>(*this);
    Events.GetOnIdle().Bind<&TMainForm::Idle>(*this);
    Events.GetOnHint().Bind<&TMainForm::HintChanged>(*this);
    GetOnMenuStart().Bind<&TMainForm::MenuStarted>(*this);
    GetOnMenuComplete().Bind<&TMainForm::MenuCompleted>(*this);
    ApplyLayout();
    if (!Settings_.CompactView)
        ShowPage(ShowStartup ? TPageId::Startup : Settings_.DefaultPage.value_or(Settings_.LastPage));
}

void TMainForm::Present(int ShowCommand, bool EnsureVisible)
{
    ApplyAlwaysOnTop();
    Show(GetWindowState() == Dcl::TWindowState::Maximized ? SW_SHOWMAXIMIZED : ShowCommand);
    // Windows can override the first ShowWindow with the caller's STARTUPINFO.
    if (EnsureVisible && (IsIconic(GetHandle()) || !IsWindowVisible(GetHandle()))) Show(SW_RESTORE);
    // The application starts with the keyboard focus in the page's grid or list. The Performance
    // page has neither and leaves the focus on the window, where DCL would otherwise give it to
    // the form's first tab stop.
    if (Settings_.CompactView)
        Compact_->FocusView();
    else if (ActivePage_ == TPageId::Performance)
        ::SetFocus(GetHandle());
    else
        ActiveView().FocusView();
    // The window paints its pages before the first snapshot is taken, and they show its data when
    // it arrives.
    UpdateWindow(GetHandle());
    UpdateSnapshotRequest();
    Worker_.emplace(*Source_, GetContext().GetDispatcher(), Dcl::TComponentRef<Dcl::TComponent>(*this),
                    SnapshotRequest_, [this](const TCollectedSnapshot& Collected) { Receive(Collected); });
}

void TMainForm::CloseAfter(std::uint32_t Milliseconds)
{
    auto& Timer = Create<Dcl::TTimer>();
    Timer.SetInterval(Milliseconds);
    Timer.GetOnTimer().Bind<&TMainForm::CloseTimerElapsed>(*this);
}

void TMainForm::CloseTimerElapsed(Dcl::TComponent&)
{
    Close();
}

TWindowPlacement TMainForm::CurrentPlacement() const
{
    const auto Geometry = FullLayout_ ? FullLayout_->Geometry : std::get<Dcl::TFormGeometry>(GetGeometry());
    const bool Maximized = FullLayout_ ? FullLayout_->Maximized : Maximized_;
    return TWindowPlacement{Geometry.DesktopPosition.X, Geometry.DesktopPosition.Y, Geometry.ClientSize.Width,
                            Geometry.ClientSize.Height, Maximized};
}

TSettings TMainForm::CurrentSettings() const
{
    auto Settings = Settings_;
    (Settings.CompactView ? Settings.CompactWindow : Settings.FullWindow) = CurrentPlacement();
    return Settings;
}

Dcl::TLogicalSize TMainForm::LayoutClientSize(bool Compact) const
{
    const auto& Saved = Compact ? Settings_.CompactWindow : Settings_.FullWindow;
    if (Saved) return {Saved->ClientWidth, Saved->ClientHeight};
    return ClientSizeOf(Compact ? CompactWindowSize : FullWindowSize, !Compact);
}

TPageContext TMainForm::PageContext()
{
    return TPageContext{*Model_,
                        *this,
                        Settings_,
                        *Actions_,
                        GraphRendering(Settings_),
                        Action("CopyAction"),
                        Action("RunNewTaskAction"),
                        Action("AlwaysOnTopAction"),
                        Icons_};
}

// The compact layout has no menu and no tabs. The toolbar stays, with the switch to the other
// layout and End task, and without Run new task and the search box. In the full layout the
// toolbar row is the top of the page area below the tab strip, and in the compact layout it is a
// bar of its own at the top of the window. Tab reaches it before the page.
void TMainForm::ApplyLayout()
{
    const bool Compact = Settings_.CompactView;
    auto& ToolBarArea = *FormFields.Field_ToolBarArea.Get();
    BeginLayoutUpdate();
    FormFields.Field_TabView.Get()->SetVisible(!Compact);
    FormFields.Field_SearchBox.Get()->SetVisible(!Compact);
    if (Compact)
        ToolBarArea.SetParent(this);
    else
        ToolBarArea.SetParent(FormFields.Field_PageArea.Get());
    ToolBarArea.SetTabOrder(0);
    if (Compact && !Compact_) {
        Compact_ = &Create<TCompactView>(PageContext());
        Compact_->SetAlign(Dcl::TAlign::Client);
        Compact_->SetParent(this);
    }
    if (Compact_) Compact_->SetVisible(Compact);
    ShowStatusBar();
    EndLayoutUpdate();
    SetMainMenu(Compact ? Dcl::TComponentRef<Dcl::TMainMenu>{} : FormFields.Field_MainMenu);
    if (Compact) {
        Compact_->Apply(Model_->LatestShared());
        UpdatePageState();
    }
}

// The layouts keep their own sizes. The window keeps its top-left corner, and More details always
// leads to the Processes page.
void TMainForm::SetCompact(bool Compact, TPageId FullPage)
{
    const bool Zoomed = GetWindowState() == Dcl::TWindowState::Maximized;
    if (Zoomed) SetWindowState(Dcl::TWindowState::Normal);
    auto Outgoing = CurrentPlacement();
    Outgoing.Maximized = Zoomed;
    (Settings_.CompactView ? Settings_.CompactWindow : Settings_.FullWindow) = Outgoing;
    Settings_.CompactView = Compact;
    const auto Position = std::get<Dcl::TFormGeometry>(GetGeometry()).DesktopPosition;
    ApplyLayout();
    SetGeometry(Dcl::TFormGeometry{Position, LayoutClientSize(Compact)});
    if (Compact)
        Compact_->FocusView();
    else {
        ShowPage(FullPage);
        ActiveView().FocusView();
    }
    const auto& Incoming = Compact ? Settings_.CompactWindow : Settings_.FullWindow;
    if (Incoming && Incoming->Maximized) SetWindowState(Dcl::TWindowState::Maximized);
    UpdateSnapshotRequest();
}

void TMainForm::EnterSummary(Dcl::TWinControl& Content, int ChildHeight)
{
    const bool Maximized = GetWindowState() == Dcl::TWindowState::Maximized;
    if (Maximized) SetWindowState(Dcl::TWindowState::Normal);
    RECT Window{}, Client{}, Pane{};
    GetWindowRect(GetHandle(), &Window);
    GetClientRect(GetHandle(), &Client);
    GetWindowRect(Content.GetHandle(), &Pane);
    const SIZE WindowSize{Window.right - Window.left, Window.bottom - Window.top};
    FullLayout_ = TFullLayout{std::get<Dcl::TFormGeometry>(GetGeometry()), Maximized, WindowSize};
    // The size of a summary view. Its 35 is in device pixels.
    constexpr int SummaryHeightAddition = 35;
    const int PaneHeight = Pane.bottom - Pane.top;
    const SIZE SummarySize{WindowSize.cx - Client.right + Pane.right - Pane.left,
                           ChildHeight <= PaneHeight ? ChildHeight + SummaryHeightAddition : PaneHeight};
    BeginLayoutUpdate();
    FormFields.Field_TabView.Get()->SetVisible(false);
    FormFields.Field_ToolBarArea.Get()->SetVisible(false);
    FormFields.Field_StatusBar.Get()->SetVisible(false);
    Content.SetAlign(Dcl::TAlign::Client);
    Content.SetParent(this);
    EndLayoutUpdate();
    SetMainMenu({});
    // The application also removes the title bar and keeps the sizing border.
    SetShowTitleBar(false);
    SetWindowPos(GetHandle(), nullptr, 0, 0, SummarySize.cx, SummarySize.cy,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void TMainForm::LeaveSummary()
{
    BeginLayoutUpdate();
    FormFields.Field_TabView.Get()->SetVisible(true);
    FormFields.Field_ToolBarArea.Get()->SetVisible(true);
    FormFields.Field_StatusBar.Get()->SetVisible(Settings_.StatusBar);
    EndLayoutUpdate();
    SetMainMenu(FormFields.Field_MainMenu);
    SetShowTitleBar(true);
    // A move of the summary window carries over to the full window.
    SetWindowPos(GetHandle(), nullptr, 0, 0, FullLayout_->WindowSize.cx, FullLayout_->WindowSize.cy,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (FullLayout_->Maximized) SetWindowState(Dcl::TWindowState::Maximized);
    FullLayout_.reset();
    UpdateStatusBar();
}

void TMainForm::PageStateChanged()
{
    UpdatePageState();
}

void TMainForm::RefreshNow()
{
    Refresh();
}

void TMainForm::SwitchedToWindow()
{
    if (Settings_.MinimizeOnUse) SetWindowState(Dcl::TWindowState::Minimized);
}

void TMainForm::GoToProcess(TPageId Page, std::uint32_t ProcessId)
{
    ShowPage(Page);
    dynamic_cast<IProcessPage&>(ActiveView()).SelectProcess(ProcessId);
    ActiveView().FocusView();
}

void TMainForm::Resize(Dcl::TPixelSize ClientSize)
{
    TForm::Resize(ClientSize);
    // The status bar's window, and with it the button's width, exists from the first resize.
    FitLayoutPanel();
    const auto State = GetWindowState();
    const bool Iconic = State == Dcl::TWindowState::Minimized;
    if (!Iconic) Maximized_ = State == Dcl::TWindowState::Maximized;
    if (Iconic == Iconic_) return;
    Iconic_ = Iconic;
    // The application hides its minimized window when asked to, after the minimize completed.
    if (Iconic && Settings_.HideWhenMinimized)
        GetContext().GetDispatcher().Queue(Dcl::TComponentRef<Dcl::TComponent>(*this), [this] {
            if (GetWindowState() == Dcl::TWindowState::Minimized) SetVisible(false);
        });
    UpdateSnapshotRequest();
}

Dcl::TPage& TMainForm::Sheet(TPageId Page) const
{
    // The notebook owns its pages.
    constexpr std::array<std::string_view, PageCount> Sheets{"ProcessesPage", "PerformancePage", "AppHistoryPage",
                                                             "StartupPage",   "UsersPage",       "DetailsPage",
                                                             "ServicesPage"};
    return *Dcl::GetFormComponent<Dcl::TPage>(*FormFields.Field_Pages.Get(), Sheets[static_cast<std::size_t>(Page)])
                .Get();
}

Dcl::TAction& TMainForm::Action(std::string_view Name) const
{
    return *Dcl::GetFormComponent<Dcl::TAction>(*FormFields.Field_Actions.Get(), Name).Get();
}

Dcl::TMenuItem& TMainForm::MenuItem(std::string_view Path) const
{
    return *Dcl::GetFormComponent<Dcl::TMenuItem>(*FormFields.Field_MainMenu.Get(), Path).Get();
}

Dcl::TMenuItem& TMainForm::UpdateSpeedItem(TUpdateSpeed Speed) const
{
    constexpr std::array<std::string_view, 4> Items{
        "ViewMenu.UpdateSpeedMenu.SpeedHighItem", "ViewMenu.UpdateSpeedMenu.SpeedNormalItem",
        "ViewMenu.UpdateSpeedMenu.SpeedLowItem", "ViewMenu.UpdateSpeedMenu.SpeedPausedItem"};
    return MenuItem(Items[static_cast<std::size_t>(Speed)]);
}

void TMainForm::UpdateToolbar()
{
    const bool Compact = Settings_.CompactView;
    // The status bar holds Fewer details while it is on in the full layout.
    std::optional<TPageCommand> Layout;
    if (Compact)
        Layout = TPageCommand{UiText(IDS_MORE_DETAILS), UiText(IDS_HINT_MORE_DETAILS), Glyphs::MoreDetails, true};
    else if (!Settings_.StatusBar)
        Layout = TPageCommand{UiText(IDS_FEWER_DETAILS), UiText(IDS_HINT_FEWER_DETAILS), Glyphs::FewerDetails, true};
    CommandBar_->SetContent({Layout, !Compact, CurrentView().Commands()});
}

void TMainForm::ShowPage(TPageId Page)
{
    ActivePage_ = Page;
    Settings_.LastPage = Page;
    // The view exists before its page is shown, so a page switch that moves the keyboard
    // focus into the page finds the view's controls on the first visit too.
    auto& View = Views_[static_cast<std::size_t>(Page)];
    if (!View) View = &CreatePageView(Page, Sheet(Page), PageContext());
    const auto Index = static_cast<int>(Page);
    FormFields.Field_Tabs.Get()->SetTabIndex(Index);
    FormFields.Field_Pages.Get()->SetPageIndex(Index);
    // The Performance page has no rows to filter, so the search box is unavailable there.
    FormFields.Field_SearchBox.Get()->SetEnabled(dynamic_cast<ISearchPage*>(View) != nullptr);
    ApplySearch();
    View->Apply(Model_->LatestShared());
    UpdatePageState();
    UpdateSnapshotRequest();
}

void TMainForm::ApplySearch()
{
    if (auto* Page = dynamic_cast<ISearchPage*>(&ActiveView())) Page->SetSearch(Search_);
}

bool TMainForm::UpdatesHeld() const
{
    const auto Foreground = GetForegroundWindow();
    return GetKeyState(VK_CONTROL) < 0 && (Foreground == GetHandle() || ::GetParent(Foreground) == GetHandle());
}

void TMainForm::DetailsColumnsChanged()
{
    UpdateSnapshotRequest();
}

// A request that newly reads the processes or changes the process values takes effect with a
// snapshot taken at once, so a restored window and newly shown columns fill without waiting for
// the next refresh. While updates are paused that waits for the next refresh the user asks for,
// unless no snapshot read the processes yet. The DirectX versions wait for the next refresh, so
// showing the Performance page adds no sample to its graphs.
void TMainForm::UpdateSnapshotRequest()
{
    const auto Request = SnapshotRequestFor(Settings_, ActivePage_, Iconic_);
    if (Request == SnapshotRequest_) return;
    const bool Fresh = (Request.Processes && !SnapshotRequest_.Processes) ||
                       Request.ProcessDetails != SnapshotRequest_.ProcessDetails;
    SnapshotRequest_ = Request;
    // Present starts the worker with the request of that moment.
    if (!Worker_) return;
    Worker_->SetRequest(Request);
    if (Fresh && (Settings_.UpdateSpeed != TUpdateSpeed::Paused || !Model_->Latest().ProcessesRead)) Refresh();
}

void TMainForm::ShowNeighborPage(int Offset)
{
    if (Settings_.CompactView || FullLayout_) return;
    const auto Count = static_cast<int>(PageCount);
    ShowPage(AllPages[static_cast<std::size_t>((static_cast<int>(ActivePage_) + Offset + Count) % Count)]);
    // The application moves the keyboard focus to the tab strip when Ctrl+Tab or
    // Ctrl+PageUp/PageDown switch the page.
    ::SetFocus(FormFields.Field_Tabs.Get()->GetHandle());
}

TPageView& TMainForm::CurrentView() const
{
    if (Settings_.CompactView) return *Compact_;
    return ActiveView();
}

void TMainForm::UpdatePageState()
{
    const auto& View = CurrentView();
    Action("CopyAction").SetEnabled(View.CanCopy());
    UpdateToolbar();
    MenuItem("ViewMenu.ExpandAllItem").SetEnabled(View.HasExpandableRows());
    MenuItem("ViewMenu.CollapseAllItem").SetEnabled(View.HasExpandableRows());
    // Each of these options belongs to one page and is unavailable on the others.
    auto& GroupByType = MenuItem("ViewMenu.GroupByTypeItem");
    GroupByType.SetEnabled(ActivePage_ == TPageId::Processes);
    MenuItem("OptionsMenu.ShowAllHistoryItem").SetEnabled(ActivePage_ == TPageId::AppHistory);
    // Sorting the Processes page by a column other than Name hides its groups.
    GroupByType.SetChecked(GroupingShown(Settings_));
}

void TMainForm::Refresh()
{
    // Before the window first painted, the worker's first snapshot is still to come.
    if (Worker_) Worker_->Request();
}

void TMainForm::Receive(const TCollectedSnapshot& Collected)
{
    UiTrace_.Begin(Collected.Snapshot->Sequence, "queue", Collected.Completed);
    UiTrace_.Stage("model");
    if (Measurement_) Measurement_->BeginRefresh();
    auto Previous = Model_->LatestShared();
    Model_->Absorb(Collected.Snapshot, GradualScale(Settings_.UpdateSpeed), Collected.Completed);
    if (Tray_) UpdateTrayIcon();
    const bool Showing = IsWindowVisible(GetHandle()) && GetWindowState() != Dcl::TWindowState::Minimized;
    // The snapshots keep coming while Ctrl is held, and the view shows the latest when
    // the key is released.
    ViewBehind_ = Showing && UpdatesHeld();
    // A snapshot that was taken while the window was minimized has the processes of an older
    // one, and the snapshot that the restore requested follows it.
    const bool Applied = Showing && !ViewBehind_ && Collected.Snapshot->ProcessesRead;
    UiTrace_.Stage("apply");
    if (Applied) {
        CurrentView().Apply(Model_->LatestShared());
        // The snapshot may have changed what the selected rows' commands can do.
        UpdatePageState();
        UpdateStatusBar();
    }
    Worker_->Retire(std::move(Previous));
    const auto Page = Settings_.CompactView ? "compact" : PageNames[static_cast<std::size_t>(ActivePage_)];
    if (Measurement_) {
        UiTrace_.Stage("paint");
        // Paints the invalidated windows now, so the measured time includes painting.
        if (Applied) RedrawWindow(GetHandle(), nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
        UiTrace_.Stage("metrics");
        Measurement_->EndRefresh(Model_->Latest().Sequence, Page, Applied, Collected.CollectionCycles);
    }
    UiTrace_.Finish(Measurement_ != nullptr, "ui", Page, Iconic_, Settings_.UpdateSpeed == TUpdateSpeed::Paused,
                    ViewBehind_);
}

void TMainForm::Activate()
{
    if (GetWindowState() == Dcl::TWindowState::Minimized) Show(SW_RESTORE);
    SetForegroundWindow(GetHandle());
    SetWindowPos(GetHandle(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
}

// Notification icon and its menu.
void TMainForm::CreateTrayIcon()
{
    const auto Size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
    auto& Icons = Create<Dcl::TImageList>(Dcl::TPixelSize{Size, Size}, Dcl::TImageColorDepth::Color32,
                                          Dcl::TLogicalSize{16, 16});
    for (int Level = 0; Level < TRAY_ICON_COUNT; ++Level)
        Icons.AddIconResource(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_TRAY_FIRST + Level));
    auto& Menu = Create<Dcl::TContextMenu>();
    TrayRestoreItem_ = &Menu.AddItem(Dcl::TMenuItemKind::Command);
    TrayRestoreItem_->SetCaption(UiText(IDS_RESTORE));
    TrayRestoreItem_->SetDefault(true);
    TrayRestoreItem_->GetOnClick().Bind<&TMainForm::TrayRestoreClicked>(*this);
    auto& Close = Menu.AddItem(Dcl::TMenuItemKind::Command);
    Close.SetCaption(UiText(IDS_CLOSE));
    Close.GetOnClick().Bind<&TMainForm::TrayCloseClicked>(*this);
    Menu.AddItem(Dcl::TMenuItemKind::Separator);
    Menu.AddItem(Dcl::TMenuItemKind::Command)
        .SetAction(Dcl::TComponentRef<Dcl::TAction>(Action("AlwaysOnTopAction")));
    Menu.GetOnOpening().Bind<&TMainForm::TrayMenuOpening>(*this);
    Tray_ = &Create<Dcl::TTrayIcon>();
    Tray_->SetIcons(Dcl::TComponentRef<Dcl::TImageList>(Icons));
    Tray_->SetContextMenu(Dcl::TComponentRef<Dcl::TContextMenu>(Menu));
    Tray_->GetOnDblClick().Bind<&TMainForm::TrayDoubleClicked>(*this);
    UpdateTrayIcon();
    Tray_->SetVisible(true);
}

void TMainForm::UpdateTrayIcon()
{
    const auto& Load = Model_->SystemLoad();
    // The level is the CPU load in twelfths, the tooltip shows rounded totals.
    const auto Level = std::min(static_cast<int>(static_cast<double>(Load.Cpu) * TRAY_ICON_COUNT) / 100,
                                TRAY_ICON_COUNT - 1);
    const auto Totals = FormatUiText(IDS_TRAY_TIP, std::lround(Load.Cpu),
                                  std::lround(Load.Memory), std::lround(Load.Disk), std::lround(Load.Network));
    if (Tray_->GetIconIndex() != Level) Tray_->SetIconIndex(Level);
    if (Tray_->GetHint() != Totals) Tray_->SetHint(Totals);
}

// Restore is offered while the window is hidden.
void TMainForm::TrayMenuOpening(Dcl::TComponent&)
{
    TrayRestoreItem_->SetVisible(!IsWindowVisible(GetHandle()));
}

void TMainForm::TrayRestoreClicked(Dcl::TComponent&)
{
    Show(SW_RESTORE);
}

void TMainForm::TrayCloseClicked(Dcl::TComponent&)
{
    Close();
}

void TMainForm::TrayDoubleClicked(Dcl::TComponent&)
{
    Activate();
}

// The notification icon registers with Explorer, which takes several milliseconds, so it is
// created once the window has painted and the message queue is empty.
void TMainForm::Idle(Dcl::TComponent&, bool&)
{
    if (!Tray_) CreateTrayIcon();
}

void TMainForm::MessageArrived(Dcl::TComponent&, const MSG& Message, bool& Handled)
{
    TabStripKey_ = Message.message == WM_KEYDOWN && Message.hwnd == FormFields.Field_Tabs.Get()->GetHandle();
    if (ViewBehind_ && Message.message == WM_KEYUP && Message.wParam == VK_CONTROL) {
        ViewBehind_ = false;
        CurrentView().Apply(Model_->LatestShared());
        UpdatePageState();
        UpdateStatusBar();
    }
    if (Message.message != TSingleInstance::ActivateMessage() || Message.hwnd != GetHandle()) return;
    Activate();
    if (Message.wParam == static_cast<WPARAM>(TLaunchMode::Startup)) {
        if (Settings_.CompactView) {
            SetCompact(false, TPageId::Startup);
        } else {
            if (FullLayout_) dynamic_cast<TPerformanceView&>(ActiveView()).ExitSummary();
            ShowPage(TPageId::Startup);
            ActiveView().FocusView();
        }
    }
    Handled = true;
}

void TMainForm::ApplyUpdateSpeed()
{
    auto& Timer = *FormFields.Field_RefreshTimer.Get();
    const auto Interval = RefreshInterval(Settings_.UpdateSpeed);
    if (Interval) Timer.SetInterval(*Interval);
    Timer.SetEnabled(Interval.has_value());
}

void TMainForm::ApplyAlwaysOnTop()
{
    SetFormStyle(Settings_.AlwaysOnTop ? Dcl::TFormStyle::StayOnTop : Dcl::TFormStyle::Normal);
}

void TMainForm::ApplyAppTheme()
{
    constexpr std::array Modes{Dcl::TColorMode::System, Dcl::TColorMode::Light, Dcl::TColorMode::Dark};
    Application_->SetColorMode(Modes[static_cast<std::size_t>(Settings_.AppTheme)]);
    Icons_.UpdateColorMode();
}

void TMainForm::ApplyPageColors()
{
    const auto Background = PageBackground();
    SetBackgroundColor(Background);
    FormFields.Field_TabView.Get()->SetBackgroundColor(Background);
    FormFields.Field_ToolBarArea.Get()->SetBackgroundColor(Background);
    FormFields.Field_TabHost.Get()->SetBackgroundColor(Background);
    FormFields.Field_CommandHost.Get()->SetBackgroundColor(Background);
}

void TMainForm::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TForm::PresentationChanged(Change);
    if ((Change.Flags & (Dcl::TPresentationChangeFlags::Colors | Dcl::TPresentationChangeFlags::Theme)) !=
        Dcl::TPresentationChangeFlags::None) {
        ApplyPageColors();
        Icons_.UpdateColorMode();
    }
    if ((Change.Flags & (Dcl::TPresentationChangeFlags::Dpi | Dcl::TPresentationChangeFlags::Font)) !=
        Dcl::TPresentationChangeFlags::None)
        FitLayoutPanel();
}

void TMainForm::UpdateMenuChecks()
{
    Action("AlwaysOnTopAction").SetChecked(Settings_.AlwaysOnTop);
    MenuItem("OptionsMenu.MinimizeOnUseItem").SetChecked(Settings_.MinimizeOnUse);
    MenuItem("OptionsMenu.HideWhenMinimizedItem").SetChecked(Settings_.HideWhenMinimized);
    MenuItem("OptionsMenu.ShowAllHistoryItem").SetChecked(Settings_.ShowAllProcessHistory);
    MenuItem("ViewMenu.StatusBarItem").SetChecked(Settings_.StatusBar);
    for (const auto Speed : AllSpeeds) UpdateSpeedItem(Speed).SetChecked(Settings_.UpdateSpeed == Speed);
}

void TMainForm::ShowStatusBar()
{
    FormFields.Field_StatusBar.Get()->SetVisible(Settings_.StatusBar && !Settings_.CompactView && !FullLayout_);
    FitLayoutPanel();
    UpdateStatusBar();
}

// The first panel is as wide as the Fewer details button plus the pixel DCL keeps clear on each
// side of a bevelled panel. The bevel draws the divider before the CPU Usage panel. The button
// measures its caption once the status bar has its window, and again after the font or the DPI
// changed.
void TMainForm::FitLayoutPanel()
{
    constexpr int BevelInset = 1;
    const auto Button = LayoutBar_->GetItemRect(0);
    if (!Button) return;
    const Dcl::TDpi Dpi(GetDpiForWindow(LayoutBar_->GetHandle()));
    const int Width = Dcl::PixelsToLogical(
        Dcl::TPixelSize{Button->Left + Button->Width + 2 * BevelInset, Button->Height}, Dpi).Width;
    auto& StatusBar = *FormFields.Field_StatusBar.Get();
    if (StatusBar.GetPanel(0).Width != Width) StatusBar.SetPanelWidth(0, Width);
}

void TMainForm::UpdateStatusBar()
{
    auto& StatusBar = *FormFields.Field_StatusBar.Get();
    // The fields stay empty until the first snapshot arrives.
    if (!StatusBar.GetVisible() || !Model_->Sampled()) return;
    const auto& System = Model_->Latest().System;
    StatusBar.SetPanelText(1, FormatUiText(IDS_STATUS_CPU, System.Cpu * 100));
    // The physical memory in use as the Performance page's memory percentage counts it.
    StatusBar.SetPanelText(2, FormatUiText(IDS_STATUS_PHYSICAL_MEMORY,
                                           100.0 * static_cast<double>(UsedMemory(System.Memory)) /
                                               static_cast<double>(System.Memory.Total)));
    StatusBar.SetPanelText(3, System.ProcessCounts ? FormatUiText(IDS_STATUS_PROCESSES, System.ProcessCounts->Processes)
                                                  : L"");
}

// Esc closes the window and Shift+Esc minimizes it, including in summary views. In the search box
// Esc clears the search first. Ctrl+F moves the focus to the search box.
void TMainForm::Handle_FormKeyDown(Dcl::TComponent&, Dcl::TKeyEventArgs& Args)
{
    auto& SearchBox = *FormFields.Field_SearchBox.Get();
    const bool Control = Dcl::HasShiftState(Args.Shift, Dcl::TShiftState::Control);
    if (Args.Key == 'F' && Control && !Settings_.CompactView && !FullLayout_ && SearchBox.GetEnabled()) {
        ::SetFocus(SearchBox.GetHandle());
        SendMessageW(GetFocus(), EM_SETSEL, 0, -1);
        Args.Key = 0;
        return;
    }
    if (Args.Key != VK_ESCAPE) return;
    if (HasFocusWithin(SearchBox.GetHandle()) && !SearchBox.GetText().empty())
        SearchBox.SetText({});
    else if (Dcl::HasShiftState(Args.Shift, Dcl::TShiftState::Shift))
        SetWindowState(Dcl::TWindowState::Minimized);
    else
        Close();
    Args.Key = 0;
}

void TMainForm::Handle_SearchChanged(Dcl::TComponent&)
{
    Search_ = TSearchQuery(std::wstring(FormFields.Field_SearchBox.Get()->GetText()));
    ApplySearch();
}

void TMainForm::Handle_PageChanged(Dcl::TComponent&)
{
    // The tab strip takes the focus when a tab is chosen, before the page changes. It keeps it
    // when the user switches pages there with the keyboard, and otherwise the page moves it into
    // its grid or list.
    auto& Tabs = *FormFields.Field_Tabs.Get();
    ::SetFocus(Tabs.GetHandle());
    ShowPage(AllPages[static_cast<std::size_t>(Tabs.GetTabIndex())]);
    if (!TabStripKey_) ActiveView().FocusView();
}

void TMainForm::Handle_NextPageExecuted(Dcl::TComponent&)
{
    ShowNeighborPage(1);
}

void TMainForm::Handle_PreviousPageExecuted(Dcl::TComponent&)
{
    ShowNeighborPage(-1);
}

void TMainForm::Handle_RefreshTimerElapsed(Dcl::TComponent&)
{
    Refresh();
}

void TMainForm::Handle_RefreshNowExecuted(Dcl::TComponent&)
{
    Refresh();
}

void TMainForm::Handle_RefreshNowClicked(Dcl::TComponent&)
{
    Refresh();
}

void TMainForm::Handle_CopyExecuted(Dcl::TComponent&)
{
    // Ctrl+C in the search box copies its selected text.
    if (HasFocusWithin(FormFields.Field_SearchBox.Get()->GetHandle())) {
        SendMessageW(GetFocus(), WM_COPY, 0, 0);
        return;
    }
    CopyToClipboard(GetHandle(), CurrentView().CopyText());
}

void TMainForm::Handle_RunNewTaskExecuted(Dcl::TComponent&)
{
    ShellCommands::RunNewTask(GetHandle());
}

void TMainForm::Handle_RestartAsAdministratorClicked(Dcl::TComponent&)
{
    Restart(L"runas", Relaunch_->Parameters);
}

// Save settings and withdraw the current window so the elevated instance can take over. Close
// this instance once Windows starts the new one. When the user declines the elevation prompt or
// the start fails, this instance publishes its window again and runs on.
void TMainForm::Restart(const wchar_t* Verb, const std::wstring& Parameters)
{
    const auto Executable = CurrentExecutablePath();
    SaveSettings(Relaunch_->SettingsPath, CurrentSettings());
    if (Relaunch_->Instance) Relaunch_->Instance->Withdraw();
    SHELLEXECUTEINFOW Info{.cbSize = sizeof(Info),
                           .hwnd = GetHandle(),
                           .lpVerb = Verb,
                           .lpFile = Executable.c_str(),
                           .lpParameters = Parameters.c_str(),
                           .nShow = SW_SHOWNORMAL};
    if (ShellExecuteExW(&Info)) {
        Close();
        return;
    }
    const auto Error = GetLastError();
    if (Relaunch_->Instance) Relaunch_->Instance->Publish(GetHandle());
    if (Error != ERROR_CANCELLED)
        MessageBoxW(GetHandle(), FormatUiText(IDS_RESTART_ADMIN_FAILED, Error).c_str(),
                    UiText(IDS_TASK_MAMBLER).data(), MB_OK | MB_ICONWARNING);
}

void TMainForm::Handle_ExitClicked(Dcl::TComponent&)
{
    Close();
}

void TMainForm::Handle_AlwaysOnTopExecuted(Dcl::TComponent&)
{
    Settings_.AlwaysOnTop = !Settings_.AlwaysOnTop;
    ApplyAlwaysOnTop();
    UpdateMenuChecks();
}

void TMainForm::Handle_MinimizeOnUseClicked(Dcl::TComponent&)
{
    Settings_.MinimizeOnUse = !Settings_.MinimizeOnUse;
    UpdateMenuChecks();
}

void TMainForm::Handle_HideWhenMinimizedClicked(Dcl::TComponent&)
{
    Settings_.HideWhenMinimized = !Settings_.HideWhenMinimized;
    UpdateMenuChecks();
}

void TMainForm::Handle_ShowAllHistoryClicked(Dcl::TComponent&)
{
    Settings_.ShowAllProcessHistory = !Settings_.ShowAllProcessHistory;
    UpdateMenuChecks();
    ActiveView().Apply(Model_->LatestShared());
}

void TMainForm::Handle_OptionsClicked(Dcl::TComponent&)
{
    ShowOptions();
}

void TMainForm::ShowOptions()
{
    const bool CanRestart = Relaunch_ && Relaunch_->AdministratorStartParameters;
    // The ordinary start runs the scheduled task, so Windows does not ask again.
    if (EditOptions(*this, Settings_, [this] { ApplyOptions(); }, CanRestart))
        Restart(L"open", *Relaunch_->AdministratorStartParameters);
}

void TMainForm::ApplyOptions()
{
    ApplyAppTheme();
    ApplyAlwaysOnTop();
    ApplyUpdateSpeed();
    UpdateMenuChecks();
    for (auto* View : Views_)
        if (View) View->SetGraphRendering(GraphRendering(Settings_));
    ActiveView().Apply(Model_->LatestShared());
}

void TMainForm::Handle_UpdateSpeedClicked(Dcl::TComponent& Sender)
{
    for (const auto Speed : AllSpeeds)
        if (&UpdateSpeedItem(Speed) == &Sender) Settings_.UpdateSpeed = Speed;
    ApplyUpdateSpeed();
    UpdateMenuChecks();
}

void TMainForm::Handle_GroupByTypeClicked(Dcl::TComponent&)
{
    ToggleGroupByType(Settings_);
    UpdatePageState();
    ActiveView().Apply(Model_->LatestShared());
}

void TMainForm::MenuStarted(Dcl::TComponent&)
{
    MenuOpen_ = true;
}

void TMainForm::HintChanged(Dcl::TComponent&)
{
    if (!MenuOpen_) return;
    auto& StatusBar = *FormFields.Field_StatusBar.Get();
    const auto Description = Application_->GetHint();
    StatusBar.SetSimpleText(Description);
    StatusBar.SetSimplePanel(!Description.empty());
}

void TMainForm::MenuCompleted(Dcl::TComponent&)
{
    MenuOpen_ = false;
    FormFields.Field_StatusBar.Get()->SetSimplePanel(false);
}

void TMainForm::Handle_StatusBarClicked(Dcl::TComponent&)
{
    Settings_.StatusBar = !Settings_.StatusBar;
    UpdateMenuChecks();
    ShowStatusBar();
    UpdateToolbar();
}

void TMainForm::Handle_ExpandAllClicked(Dcl::TComponent&)
{
    ActiveView().SetAllExpanded(true);
}

void TMainForm::Handle_CollapseAllClicked(Dcl::TComponent&)
{
    ActiveView().SetAllExpanded(false);
}

} // namespace TaskMambler
