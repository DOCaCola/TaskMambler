#include "app/options_form.hpp"
#include "app/com_apartment.hpp"
#include "app/command_line.hpp"
#include "app/dialog_layout.hpp"
#include "app/task_commands.hpp"
#include "model/ui_text.hpp"
#include "system/windows_system.hpp"
#include <dcl/forms.hpp>
#include <dcl/windows_buttons.hpp>
#include <dcl/windows_widgets.hpp>
#include <shellapi.h>
#include <array>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace TaskMambler {
namespace {

// The default start page choices: the last opened page, then the pages in tab order.
constexpr std::array<unsigned, PageCount + 1> PageChoices{
    IDS_PAGE_LAST_OPENED, IDS_PROCESSES, IDS_PAGE_PERFORMANCE, IDS_PAGE_APP_HISTORY,
    IDS_PAGE_STARTUP,     IDS_PAGE_USERS, IDS_DETAILS,          IDS_SERVICES};
// The update speeds in the order of TUpdateSpeed.
constexpr std::array<unsigned, 4> SpeedChoices{IDS_HIGH, IDS_NORMAL, IDS_LOW, IDS_PAUSED};
// The app themes in the order of TAppTheme.
constexpr std::array<unsigned, 3> ThemeChoices{IDS_APP_THEME_SYSTEM, IDS_APP_THEME_LIGHT, IDS_APP_THEME_DARK};

TOptions OptionsOf(const TSettings& Settings)
{
    return {Settings.AppTheme,              Settings.DefaultPage,           Settings.UpdateSpeed,
            Settings.AlwaysOnTop,
            Settings.MinimizeOnUse,         Settings.HideWhenMinimized,     Settings.ShowFullAccountName,
            Settings.ShowAllProcessHistory, Settings.ConfirmEfficiencyMode, Settings.SmoothGraphs,
            Settings.ShowCpuFractions,      Settings.HighlightNewProcesses, Settings.ShowExitedProcesses,
            Settings.LiveDump};
}

void ReportDefaultError(HWND Owner, TTaskManagerAction Action, DWORD Error)
{
    const auto Failure = Action == TTaskManagerAction::MakeDefault ? IDS_MAKE_DEFAULT_FAILED
                                                                 : IDS_RESTORE_TASK_MANAGER_FAILED;
    const auto Message = Error == ERROR_REVISION_MISMATCH ? std::wstring(UiText(IDS_DEFAULT_CHANGED))
                                                          : FormatUiText(Failure, Error);
    MessageBoxW(Owner, Message.c_str(), AppTitle.data(), MB_OK | MB_ICONWARNING);
}

void ReportAdministratorStartError(HWND Owner, HRESULT Error)
{
    const auto Message = Error == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)
                             ? std::wstring(UiText(IDS_ADMIN_START_CHANGED))
                             : FormatUiText(IDS_ADMIN_START_CHANGE_FAILED, static_cast<unsigned>(Error));
    MessageBoxW(Owner, Message.c_str(), AppTitle.data(), MB_OK | MB_ICONWARNING);
}

// Starts a maintenance process with administrator rights and hands out its handle. Returns a Win32 error.
DWORD StartMaintenance(HWND Owner, const wchar_t* Switch, TUniqueHandle& Process)
{
    const auto Executable = CurrentExecutablePath();
    SHELLEXECUTEINFOW Info{.cbSize = sizeof(Info),
                           .fMask = SEE_MASK_NOCLOSEPROCESS,
                           .hwnd = Owner,
                           .lpVerb = L"runas",
                           .lpFile = Executable.c_str(),
                           .lpParameters = Switch,
                           .nShow = SW_SHOWNORMAL};
    if (!ShellExecuteExW(&Info)) return GetLastError();
    Process.reset(Info.hProcess);
    return ERROR_SUCCESS;
}

void FillCombo(Dcl::TComboBox& Combo, std::span<const unsigned> Choices)
{
    std::vector<std::wstring_view> Labels;
    for (const auto Id : Choices) Labels.push_back(UiText(Id));
    Combo.SetItems(Labels);
}

} // namespace

void TOptionsForm::Start(TSettings& Settings, std::function<void()> Applied, bool CanRestart)
{
    Settings_ = &Settings;
    Applied_ = std::move(Applied);
    CanRestart_ = CanRestart;
    auto& Pages = *FormFields.Field_Pages.Get();
    Controls_ = {
        Dcl::GetFormComponent<Dcl::TComboBox>(Pages, "DisplayPage.AppearanceGroup.AppThemeCombo"),
        Dcl::GetFormComponent<Dcl::TComboBox>(Pages, "GeneralPage.StartGroup.DefaultPageCombo"),
        Dcl::GetFormComponent<Dcl::TComboBox>(Pages, "GeneralPage.StartGroup.UpdateSpeedCombo"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "GeneralPage.WindowGroup.AlwaysOnTopBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "GeneralPage.WindowGroup.MinimizeOnUseBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "GeneralPage.WindowGroup.HideWhenMinimizedBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "DisplayPage.ListsGroup.FullAccountNameBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "DisplayPage.ListsGroup.AllProcessHistoryBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "GeneralPage.ConfirmGroup.ConfirmEfficiencyBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "DisplayPage.AppearanceGroup.SmoothGraphsBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "DisplayPage.ListsGroup.CpuFractionsBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "DisplayPage.ListsGroup.NewProcessesBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "DisplayPage.ListsGroup.ExitedProcessesBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "AdvancedPage.LiveDumpGroup.AbortDumpBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "AdvancedPage.LiveDumpGroup.HypervisorPagesBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "AdvancedPage.LiveDumpGroup.NonEssentialPagesBox"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "AdvancedPage.LiveDumpGroup.UserPagesBox"),
        Dcl::GetFormComponent<Dcl::TLabel>(Pages, "AdvancedPage.DefaultGroup.DefaultStatus"),
        Dcl::GetFormComponent<Dcl::TLabel>(Pages, "AdvancedPage.DefaultGroup.DefaultDescription"),
        Dcl::GetFormComponent<Dcl::TButton>(Pages, "AdvancedPage.DefaultGroup.ChangeDefaultButton"),
        Dcl::GetFormComponent<Dcl::TCheckBox>(Pages, "AdvancedPage.AdministratorGroup.AdministratorStartBox"),
        Dcl::GetFormComponent<Dcl::TLabel>(Pages, "AdvancedPage.AdministratorGroup.AdministratorStartStatus"),
    };
    FillCombo(*Controls_.AppThemeCombo.Get(), ThemeChoices);
    FillCombo(*Controls_.DefaultPageCombo.Get(), PageChoices);
    FillCombo(*Controls_.UpdateSpeedCombo.Get(), SpeedChoices);
    Display(OptionsOf(Settings));
}

void TOptionsForm::Handle_RefreshRegistrations(Dcl::TComponent&)
{
    RefreshDefault();
    RefreshAdministratorStart();
}

TAdministratorStart TOptionsForm::RefreshAdministratorStart()
{
    using enum TAdministratorStart;
    const auto State = ReadAdministratorStart();
    unsigned Status = IDS_ADMIN_START_UNKNOWN;
    bool Available = true;
    switch (State) {
    case Off:
        Status = IDS_ADMIN_START_OFF;
        switch (AdministratorStartLimit()) {
        case TAdministratorStartLimit::None: break;
        case TAdministratorStartLimit::UnprotectedCopy: Status = IDS_ADMIN_START_UNPROTECTED; break;
        case TAdministratorStartLimit::Account: Status = IDS_ADMIN_START_ACCOUNT; break;
        }
        Available = Status == IDS_ADMIN_START_OFF;
        break;
    case On: Status = IDS_ADMIN_START_ON; break;
    case Broken: Status = IDS_ADMIN_START_BROKEN; break;
    case Foreign: Status = IDS_ADMIN_START_FOREIGN; Available = false; break;
    case Unknown: Available = false; break;
    }
    AdministratorStart_ = State == On || State == Broken;
    auto& Box = *Controls_.AdministratorStartBox.Get();
    Box.SetChecked(AdministratorStart_);
    Box.SetEnabled(Available && !ChangingAdministratorStart_);
    // The setting only affects later starts, so the rights of this window can differ from it.
    Controls_.AdministratorStartStatus.Get()->SetCaption(
        std::format(L"{}\n{}", UiText(Status), UiText(RunsAsAdministrator() ? IDS_WINDOW_ELEVATED : IDS_WINDOW_STANDARD)));
    return State;
}

// The box shows the scheduled task. A click asks for the change, and the box follows once the
// change is made.
void TOptionsForm::Handle_AdministratorStartChanged(Dcl::TComponent&)
{
    const bool Enable = Controls_.AdministratorStartBox.Get()->GetChecked();
    if (Enable == AdministratorStart_) return;
    TUniqueHandle Process;
    const auto Error = StartMaintenance(
        GetHandle(), Enable ? EnableAdministratorStartSwitch : DisableAdministratorStartSwitch, Process);
    if (Error == ERROR_SUCCESS)
        AwaitAdministratorStartChange(std::move(Process), Enable);
    else if (Error != ERROR_CANCELLED)
        ReportAdministratorStartError(GetHandle(), HRESULT_FROM_WIN32(Error));
    RefreshAdministratorStart();
}

void TOptionsForm::AwaitAdministratorStartChange(TUniqueHandle Process, bool Enable)
{
    struct TWork {
        TUniqueHandle Process;
        bool Enable;
        Dcl::TUiDispatcher Dispatcher;
        Dcl::TComponentRef<TOptionsForm> Form;
    };
    auto Work = std::make_unique<TWork>(TWork{std::move(Process), Enable, GetContext().GetDispatcher(),
                                              Dcl::TComponentRef<TOptionsForm>(*this)});
    const auto Run = [](PTP_CALLBACK_INSTANCE Instance, void* Context) {
        std::unique_ptr<TWork> Work(static_cast<TWork*>(Context));
        // The process waits for the user's answer.
        CallbackMayRunLong(Instance);
        WaitForSingleObject(Work->Process.get(), INFINITE);
        Work->Dispatcher.Queue(Work->Form, [Form = Work->Form, Enable = Work->Enable] {
            Form.Get()->AdministratorStartChangeEnded(Enable);
        });
    };
    if (!TrySubmitThreadpoolCallback(Run, Work.get(), nullptr)) ThrowLastError("TrySubmitThreadpoolCallback");
    Work.release();
    ChangingAdministratorStart_ = true;
}

void TOptionsForm::AdministratorStartChangeEnded(bool Enable)
{
    ChangingAdministratorStart_ = false;
    if (RefreshAdministratorStart() != TAdministratorStart::On || !Enable) return;
    if (!CanRestart_) {
        MessageBoxW(GetHandle(), UiText(IDS_ADMIN_START_ENABLED).data(), AppTitle.data(), MB_OK | MB_ICONINFORMATION);
        return;
    }
    RestartChosen_ = ConfirmCommand(GetHandle(), UiText(IDS_CONFIRM_RESTART_ADMIN).data(),
                                    UiText(IDS_RESTART_ADMIN_SCOPE).data(), UiText(IDS_RESTART_NOW).data(),
                                    UiText(IDS_LATER).data());
    // Restarting closes the dialog like OK, so its other choices are kept.
    if (RestartChosen_) FinishModal(Dcl::TModalResult::Accepted);
}

int ConfirmAdministratorStartChange(bool Enable)
{
    const TComApartment Apartment;
    const auto Scope = Enable ? FormatUiText(IDS_ENABLE_ADMIN_START_SCOPE, CurrentExecutablePath())
                              : std::wstring(UiText(IDS_DISABLE_ADMIN_START_SCOPE));
    if (!ConfirmCommand(nullptr, UiText(Enable ? IDS_CONFIRM_ENABLE_ADMIN_START : IDS_CONFIRM_DISABLE_ADMIN_START).data(),
                        Scope.c_str(), UiText(Enable ? IDS_TURN_ON : IDS_TURN_OFF).data()))
        return 0;
    if (const auto Error = ChangeAdministratorStart(Enable); FAILED(Error)) {
        ReportAdministratorStartError(nullptr, Error);
        return 1;
    }
    // Preferences reports that the option is on, together with the offer to restart.
    if (!Enable)
        MessageBoxW(nullptr, UiText(IDS_ADMIN_START_DISABLED).data(), AppTitle.data(), MB_OK | MB_ICONINFORMATION);
    return 0;
}

void TOptionsForm::RefreshDefault()
{
    const auto Default = ReadTaskManagerDefault();
    unsigned Text = IDS_DEFAULT_UNKNOWN;
    unsigned Description = IDS_DEFAULT_DESCRIPTION;
    switch (Default) {
    case TTaskManagerDefault::Windows: Text = IDS_DEFAULT_WINDOWS; break;
    case TTaskManagerDefault::ThisCopy: Text = IDS_DEFAULT_THIS_COPY; break;
    case TTaskManagerDefault::Other:
        Text = IDS_DEFAULT_OTHER;
        Description = IDS_DEFAULT_OTHER_DESCRIPTION;
        break;
    case TTaskManagerDefault::Unknown:
        Description = IDS_DEFAULT_UNKNOWN_DESCRIPTION;
        break;
    }
    Controls_.DefaultStatus.Get()->SetCaption(UiText(Text));
    Controls_.DefaultDescription.Get()->SetCaption(UiText(Description));
    DefaultAction_ = TaskManagerActionFor(Default);
    auto& Button = *Controls_.ChangeDefaultButton.Get();
    Button.SetCaption(UiText(DefaultAction_ == TTaskManagerAction::Restore ? IDS_RESTORE_DEFAULT : IDS_MAKE_DEFAULT));
    Button.SetEnabled(DefaultAction_.has_value());
}

void TOptionsForm::Handle_DefaultClicked(Dcl::TComponent&)
{
    const auto Action = *DefaultAction_;
    TUniqueHandle Process;
    const auto Error = StartMaintenance(GetHandle(), Action == TTaskManagerAction::MakeDefault
                                                         ? MakeDefaultTaskManagerSwitch
                                                         : RestoreTaskManagerSwitch, Process);
    if (Error != ERROR_SUCCESS && Error != ERROR_CANCELLED) ReportDefaultError(GetHandle(), Action, Error);
}

int ConfirmTaskManagerChange(TTaskManagerAction Action)
{
    if (TaskManagerActionFor(ReadTaskManagerDefault()) != Action) {
        ReportDefaultError(nullptr, Action, ERROR_REVISION_MISMATCH);
        return 1;
    }
    const bool Install = Action == TTaskManagerAction::MakeDefault;
    const auto Scope = Install ? FormatUiText(IDS_MAKE_DEFAULT_SCOPE, CurrentExecutablePath())
                               : std::wstring(UiText(IDS_RESTORE_TASK_MANAGER_SCOPE));
    if (!ConfirmCommand(nullptr, UiText(Install ? IDS_CONFIRM_MAKE_DEFAULT : IDS_CONFIRM_RESTORE_TASK_MANAGER).data(),
                        Scope.c_str(), UiText(Install ? IDS_MAKE_DEFAULT_ACTION : IDS_RESTORE).data()))
        return 0;
    if (const auto Error = ChangeTaskManagerDefault(Action)) {
        ReportDefaultError(nullptr, Action, Error);
        return 1;
    }
    MessageBoxW(nullptr, UiText(Install ? IDS_DEFAULT_SET : IDS_DEFAULT_RESTORED).data(),
                AppTitle.data(), MB_OK | MB_ICONINFORMATION);
    return 0;
}

void TOptionsForm::Apply()
{
    const auto Options = Chosen();
    if (Options == OptionsOf(*Settings_)) return;
    auto& Settings = *Settings_;
    Settings.AppTheme = Options.AppTheme;
    Settings.DefaultPage = Options.DefaultPage;
    Settings.UpdateSpeed = Options.UpdateSpeed;
    Settings.AlwaysOnTop = Options.AlwaysOnTop;
    Settings.MinimizeOnUse = Options.MinimizeOnUse;
    Settings.HideWhenMinimized = Options.HideWhenMinimized;
    Settings.ShowFullAccountName = Options.ShowFullAccountName;
    Settings.ShowAllProcessHistory = Options.ShowAllProcessHistory;
    Settings.ConfirmEfficiencyMode = Options.ConfirmEfficiencyMode;
    Settings.SmoothGraphs = Options.SmoothGraphs;
    Settings.ShowCpuFractions = Options.ShowCpuFractions;
    Settings.HighlightNewProcesses = Options.HighlightNewProcesses;
    Settings.ShowExitedProcesses = Options.ShowExitedProcesses;
    Settings.LiveDump = Options.LiveDump;
    Applied_();
    UpdateStates();
}

void TOptionsForm::Display(const TOptions& Options)
{
    Controls_.AppThemeCombo.Get()->SetSelectedIndex(static_cast<std::size_t>(Options.AppTheme));
    Controls_.DefaultPageCombo.Get()->SetSelectedIndex(
        Options.DefaultPage ? static_cast<std::size_t>(*Options.DefaultPage) + 1 : 0);
    Controls_.UpdateSpeedCombo.Get()->SetSelectedIndex(static_cast<std::size_t>(Options.UpdateSpeed));
    Controls_.AlwaysOnTopBox.Get()->SetChecked(Options.AlwaysOnTop);
    Controls_.MinimizeOnUseBox.Get()->SetChecked(Options.MinimizeOnUse);
    Controls_.HideWhenMinimizedBox.Get()->SetChecked(Options.HideWhenMinimized);
    Controls_.FullAccountNameBox.Get()->SetChecked(Options.ShowFullAccountName);
    Controls_.AllProcessHistoryBox.Get()->SetChecked(Options.ShowAllProcessHistory);
    Controls_.ConfirmEfficiencyBox.Get()->SetChecked(Options.ConfirmEfficiencyMode);
    Controls_.SmoothGraphsBox.Get()->SetChecked(Options.SmoothGraphs);
    Controls_.CpuFractionsBox.Get()->SetChecked(Options.ShowCpuFractions);
    Controls_.NewProcessesBox.Get()->SetChecked(Options.HighlightNewProcesses);
    Controls_.ExitedProcessesBox.Get()->SetChecked(Options.ShowExitedProcesses);
    Controls_.AbortDumpBox.Get()->SetChecked(Options.LiveDump.AbortOnMemoryPressure);
    Controls_.HypervisorPagesBox.Get()->SetChecked(Options.LiveDump.HypervisorPages);
    Controls_.NonEssentialPagesBox.Get()->SetChecked(Options.LiveDump.NonEssentialHypervisorPages);
    Controls_.UserPagesBox.Get()->SetChecked(Options.LiveDump.UserPages);
    UpdateStates();
}

TOptions TOptionsForm::Chosen() const
{
    const auto Page = *Controls_.DefaultPageCombo.Get()->GetSelectedIndex();
    return {
        static_cast<TAppTheme>(*Controls_.AppThemeCombo.Get()->GetSelectedIndex()),
        Page == 0 ? std::nullopt : std::optional(static_cast<TPageId>(Page - 1)),
        static_cast<TUpdateSpeed>(*Controls_.UpdateSpeedCombo.Get()->GetSelectedIndex()),
        Controls_.AlwaysOnTopBox.Get()->GetChecked(),
        Controls_.MinimizeOnUseBox.Get()->GetChecked(),
        Controls_.HideWhenMinimizedBox.Get()->GetChecked(),
        Controls_.FullAccountNameBox.Get()->GetChecked(),
        Controls_.AllProcessHistoryBox.Get()->GetChecked(),
        Controls_.ConfirmEfficiencyBox.Get()->GetChecked(),
        Controls_.SmoothGraphsBox.Get()->GetChecked(),
        Controls_.CpuFractionsBox.Get()->GetChecked(),
        Controls_.NewProcessesBox.Get()->GetChecked(),
        Controls_.ExitedProcessesBox.Get()->GetChecked(),
        {Controls_.AbortDumpBox.Get()->GetChecked(), Controls_.HypervisorPagesBox.Get()->GetChecked(),
         Controls_.NonEssentialPagesBox.Get()->GetChecked(), Controls_.UserPagesBox.Get()->GetChecked()},
    };
}

// A choice in a list only becomes the combo's selection when the application commits it.
void TOptionsForm::Handle_ChoiceChanged(Dcl::TComponent& Sender)
{
    auto& Combo = dynamic_cast<Dcl::TComboBox&>(Sender);
    Combo.SetSelectedIndex(Combo.GetCurrentIndex());
    UpdateStates();
}

void TOptionsForm::Handle_OptionChanged(Dcl::TComponent&)
{
    UpdateStates();
}

void TOptionsForm::Handle_ResetClicked(Dcl::TComponent&)
{
    Display(OptionsOf(TSettings{}));
    // The button becomes unavailable, so the focus moves on to OK.
    ::SetFocus(FormFields.Field_OkButton.Get()->GetHandle());
}

void TOptionsForm::Handle_ApplyClicked(Dcl::TComponent&)
{
    Apply();
    // The button becomes unavailable, so the focus moves on to OK.
    ::SetFocus(FormFields.Field_OkButton.Get()->GetHandle());
}

// Ctrl+Tab and Ctrl+PageDown move to the next tab, and with Shift or Ctrl+PageUp to the
// previous one, from any control of the dialog, as in Windows property sheets.
void TOptionsForm::Handle_FormKeyDown(Dcl::TComponent&, Dcl::TKeyEventArgs& Args)
{
    if (!Dcl::HasShiftState(Args.Shift, Dcl::TShiftState::Control)) return;
    const bool Shift = Dcl::HasShiftState(Args.Shift, Dcl::TShiftState::Shift);
    if (Args.Key == VK_TAB)
        FormFields.Field_Pages.Get()->SelectNextPage(!Shift);
    else if (Args.Key == VK_NEXT || Args.Key == VK_PRIOR)
        FormFields.Field_Pages.Get()->SelectNextPage(Args.Key == VK_NEXT);
    else
        return;
    Args.Key = 0;
}

void TOptionsForm::UpdateStates()
{
    const auto Options = Chosen();
    Controls_.NonEssentialPagesBox.Get()->SetEnabled(Options.LiveDump.HypervisorPages);
    FormFields.Field_ResetButton.Get()->SetEnabled(Options != OptionsOf(TSettings{}));
    FormFields.Field_ApplyButton.Get()->SetEnabled(Options != OptionsOf(*Settings_));
}

bool EditOptions(Dcl::TForm& Owner, TSettings& Settings, std::function<void()> Applied, bool CanRestart)
{
    const auto Adapter = DclForm_OptionsForm::MakeAdapter<TOptionsForm>();
    Dcl::TCompiledFormLoadOptions LoadOptions;
    LoadOptions.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_OptionsForm::Load(Owner.GetContext(), LoadOptions);
    auto& Form = dynamic_cast<TOptionsForm&>(Loaded.GetRoot());

    PrepareDialog(Owner, Form, TDialogFont::ShellDlg2);
    Form.Start(Settings, std::move(Applied), CanRestart);
    if (Form.ShowModal(Owner) == Dcl::TModalResult::Accepted) Form.Apply();
    return Form.RestartChosen();
}

} // namespace TaskMambler

