#include "app/task_commands.hpp"
#include "model/ui_text.hpp"
#include <commctrl.h>
#include <format>

namespace TaskMambler {

void EndTasks(HWND Owner, ITaskActions& Actions, const TSnapshot& Snapshot, std::span<const std::size_t> Processes)
{
    auto Result = TActionResult::Completed;
    for (const auto Process : Processes) {
        const auto Outcome = Actions.EndTask((*Snapshot.Processes)[Process].Key);
        if (Result == TActionResult::Completed && Outcome != TActionResult::NotFound) Result = Outcome;
    }
    if (Result != TActionResult::Completed)
        MessageBoxW(GetAncestor(Owner, GA_ROOT),
                    Result == TActionResult::Denied ? UiText(IDS_ACCESS_IS_DENIED_THE_TASK_WAS_NOT_ENDED).data()
                                                    : UiText(IDS_THE_TASK_COULD_NOT_BE_ENDED).data(),
                    UiText(IDS_TASK_MAMBLER).data(), MB_OK | MB_ICONWARNING);
}

bool ConfirmCommand(HWND Owner, const wchar_t* Instruction, const wchar_t* Content, const wchar_t* Action,
                    const wchar_t* Decline)
{
    constexpr int ActionId = 1;
    const TASKDIALOG_BUTTON Buttons[]{{ActionId, Action}, {IDCANCEL, Decline}};
    TASKDIALOGCONFIG Config{};
    Config.cbSize = sizeof(Config);
    Config.hwndParent = GetAncestor(Owner, GA_ROOT);
    Config.dwCommonButtons = Decline ? 0 : TDCBF_CANCEL_BUTTON;
    Config.pszWindowTitle = AppTitle.data();
    Config.pszMainInstruction = Instruction;
    Config.pszContent = Content;
    Config.cButtons = Decline ? 2 : 1;
    Config.pButtons = Buttons;
    int Chosen = 0;
    return SUCCEEDED(TaskDialogIndirect(&Config, &Chosen, nullptr, nullptr)) && Chosen == ActionId;
}

bool ConfirmEndingSystemProcess(HWND Owner, std::wstring_view ProcessName)
{
    constexpr int ActionId = 1;
    const TASKDIALOG_BUTTON Button{ActionId, UiText(IDS_SHUT_DOWN).data()};
    const auto Instruction = FormatUiText(IDS_CONFIRM_END_SYSTEM_PROCESS, ProcessName);
    TASKDIALOGCONFIG Config{};
    Config.cbSize = sizeof(Config);
    Config.hwndParent = GetAncestor(Owner, GA_ROOT);
    Config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    Config.pszWindowTitle = AppTitle.data();
    Config.pszMainInstruction = Instruction.c_str();
    Config.pszContent = UiText(IDS_END_SYSTEM_PROCESS_WARNING).data();
    Config.pszVerificationText = UiText(IDS_ACCEPT_LOSS_AND_SHUT_DOWN).data();
    Config.cButtons = 1;
    Config.pButtons = &Button;
    Config.pfCallback = [](HWND Dialog, UINT Notification, WPARAM WParam, LPARAM, LONG_PTR) -> HRESULT {
        if (Notification == TDN_CREATED) SendMessageW(Dialog, TDM_ENABLE_BUTTON, ActionId, FALSE);
        if (Notification == TDN_VERIFICATION_CLICKED) SendMessageW(Dialog, TDM_ENABLE_BUTTON, ActionId, WParam);
        return S_OK;
    };
    int Chosen = 0;
    return SUCCEEDED(TaskDialogIndirect(&Config, &Chosen, nullptr, nullptr)) && Chosen == ActionId;
}

// The reasons are the texts.
void ReportFailure(HWND Owner, std::wstring_view Instruction, TActionResult Result)
{
    const wchar_t* Reason = nullptr;
    switch (Result) {
    case TActionResult::Completed: return;
    case TActionResult::Denied: Reason = UiText(IDS_ACCESS_IS_DENIED).data(); break;
    case TActionResult::NotFound: Reason = UiText(IDS_NOT_POSSIBLE_FOR_THIS_PROCESS).data(); break;
    case TActionResult::Failed:
    case TActionResult::LogonFailed: Reason = UiText(IDS_ACTION_FAILED).data(); break;
    }
    const std::wstring Heading(Instruction);
    TASKDIALOGCONFIG Config{};
    Config.cbSize = sizeof(Config);
    Config.hwndParent = GetAncestor(Owner, GA_ROOT);
    Config.dwCommonButtons = TDCBF_OK_BUTTON;
    Config.pszWindowTitle = AppTitle.data();
    Config.pszMainIcon = TD_ERROR_ICON;
    Config.pszMainInstruction = Heading.c_str();
    Config.pszContent = Reason;
    TaskDialogIndirect(&Config, nullptr, nullptr, nullptr);
}

std::wstring SearchWords(const TProcessRow& Process)
{
    return Process.Text->ImageName + L' ' + Process.Text->Name;
}

bool EfficiencyModeAvailable(const TProcessRow& Process)
{
    return !Process.Kernel && !Process.StopsSystem && Process.ProcessId != GetCurrentProcessId();
}

bool ToggleEfficiencyMode(HWND Owner, ITaskActions& Actions, const TProcessRow& Process, bool Confirm)
{
    const auto Key = Process.Key;
    const bool Enable = !Process.EfficiencyMode;
    if (Enable && Confirm &&
        !ConfirmCommand(Owner, FormatUiText(IDS_CONFIRM_EFFICIENCY_MODE, Process.Text->Name).c_str(),
                        UiText(IDS_EFFICIENCY_MODE_WARNING).data(), UiText(IDS_TURN_ON_EFFICIENCY_MODE).data()))
        return false;
    ReportFailure(Owner, Enable ? UiText(IDS_EFFICIENCY_MODE_NOT_TURNED_ON) : UiText(IDS_EFFICIENCY_MODE_NOT_TURNED_OFF),
                  Actions.SetEfficiencyMode(Key, Enable));
    return true;
}

} // namespace TaskMambler
