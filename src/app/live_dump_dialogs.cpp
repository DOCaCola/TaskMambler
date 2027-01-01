#include "app/live_dump_dialogs.hpp"
#include "LiveDumpMessageForm.hpp"
#include "LiveDumpProgressForm.hpp"
#include "LiveDumpResultForm.hpp"
#include "LiveDumpRetryForm.hpp"
#include "app/dialog_layout.hpp"
#include "app/shell_commands.hpp"
#include "model/ui_text.hpp"
#include <commctrl.h>
#include <string>
#include <string_view>
#include <thread>

namespace TaskMambler {
namespace {

// The Capture kernel memory dump dialog while the dump is captured. Cancel closes it and stops
// the capture.
class TLiveDumpProgressForm final : public Dcl::TForm {
public:
    explicit TLiveDumpProgressForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_LiveDumpProgressForm::Fields FormFields;

    void Finish() { FinishModal(Dcl::TModalResult::Accepted); }
};

// The report of a written dump with the file's path.
class TLiveDumpResultForm final : public Dcl::TForm {
public:
    explicit TLiveDumpResultForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_LiveDumpResultForm::Fields FormFields;

    void Handle_OpenLocationClicked(Dcl::TComponent&)
    {
        ShellCommands::OpenFileLocation(std::wstring(FormFields.Field_PathEdit.Get()->GetText()));
        FinishModal(Dcl::TModalResult::Accepted);
    }
};

// The report of a failed capture with its reason, OK and Retry.
class TLiveDumpRetryForm final : public Dcl::TForm {
public:
    explicit TLiveDumpRetryForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_LiveDumpRetryForm::Fields FormFields;
};

// The report that the dump could not run or was canceled, with the reason.
class TLiveDumpMessageForm final : public Dcl::TForm {
public:
    explicit TLiveDumpMessageForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_LiveDumpMessageForm::Fields FormFields;
};

// The NTSTATUS values the application reports with their own reasons.
constexpr std::int32_t StatusCancelled = static_cast<std::int32_t>(0xC0000120);
constexpr std::int32_t StatusRequestAborted = static_cast<std::int32_t>(0xC0000240);
// The captures the application runs at most when the user chooses Retry after each failure.
constexpr int MaximumAttempts = 5;
// The application refuses a request that comes within two seconds of the last accepted one.
constexpr ULONGLONG RequestInterval = 2000;
// GetTickCount64 at the last accepted request. UI thread only.
ULONGLONG LastRequest = 0;

// The error message for a dump that could not start, titled Live kernel dump process.
void ShowError(HWND Owner, std::wstring_view Instruction, const std::wstring& Content)
{
    const std::wstring Heading(Instruction);
    TASKDIALOGCONFIG Config{};
    Config.cbSize = sizeof(Config);
    Config.hwndParent = Owner;
    Config.dwCommonButtons = TDCBF_OK_BUTTON;
    Config.pszWindowTitle = UiText(IDS_LIVE_KERNEL_DUMP_PROCESS).data();
    Config.pszMainIcon = TD_ERROR_ICON;
    Config.pszMainInstruction = Heading.c_str();
    Config.pszContent = Content.c_str();
    TaskDialogIndirect(&Config, nullptr, nullptr, nullptr);
}

// The system's text for an HRESULT.
std::wstring SystemMessage(std::int32_t Error)
{
    wchar_t* Text = nullptr;
    const auto Length =
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, static_cast<DWORD>(Error), 0, reinterpret_cast<wchar_t*>(&Text), 0, nullptr);
    std::wstring Message(Text, Length);
    LocalFree(Text);
    return Message;
}

// Show the error message with the reason below it.
void ShowMessage(Dcl::TForm& Owner, std::wstring_view Message, std::wstring_view Reason)
{
    const auto Adapter = DclForm_LiveDumpMessageForm::MakeAdapter<TLiveDumpMessageForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_LiveDumpMessageForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TLiveDumpMessageForm&>(Loaded.GetRoot());
    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);
    Form.FormFields.Field_MessageLabel.Get()->SetCaption(Message);
    Form.FormFields.Field_ReasonEdit.Get()->SetText(Reason);
    Form.ShowModal(Owner);
}

// Reports a failed capture. Returns whether the user chose Retry.
bool AskRetry(Dcl::TForm& Owner, std::wstring_view Reason)
{
    const auto Adapter = DclForm_LiveDumpRetryForm::MakeAdapter<TLiveDumpRetryForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_LiveDumpRetryForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TLiveDumpRetryForm&>(Loaded.GetRoot());
    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);
    Form.FormFields.Field_ReasonEdit.Get()->SetText(Reason);
    return Form.ShowModal(Owner) == Dcl::TModalResult::Retry;
}

void ReportFile(Dcl::TForm& Owner, const std::wstring& Path)
{
    const auto Adapter = DclForm_LiveDumpResultForm::MakeAdapter<TLiveDumpResultForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_LiveDumpResultForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TLiveDumpResultForm&>(Loaded.GetRoot());
    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);
    Form.FormFields.Field_PathEdit.Get()->SetText(Path);
    Form.ShowModal(Owner);
}

// Captures the dump on a worker thread while the progress dialog shows and returns the capture's
// NTSTATUS. Cancel signals the kernel to stop and the owner waits for the capture to end. The
// worker's request to close the dialog is dropped when the dialog closed before, since the form
// is gone by then.
std::int32_t CaptureWithProgress(Dcl::TForm& Owner, ILiveKernelDump& Dump, TLiveDumpKind Kind,
                                 const TLiveDumpSettings& Settings)
{
    const auto Adapter = DclForm_LiveDumpProgressForm::MakeAdapter<TLiveDumpProgressForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_LiveDumpProgressForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TLiveDumpProgressForm&>(Loaded.GetRoot());
    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);
    std::int32_t Status = 0;
    // The worker hands the form's reference to the dispatcher, which runs the callback on the
    // UI thread only while the form exists.
    std::jthread Worker([&Dump, &Status, &Form, Kind, Settings, Dispatcher = Form.GetContext().GetDispatcher(),
                         Progress = Dcl::TComponentRef<Dcl::TComponent>(Form)] {
        Status = Dump.Capture(Kind, Settings);
        Dispatcher.Queue(Progress, [&Form] { Form.Finish(); });
    });
    if (Form.ShowModal(Owner) != Dcl::TModalResult::Accepted) Dump.Cancel();
    Worker.join();
    return Status;
}

// Captures until a dump is written, the user gives up or the attempts run out, reporting each
// outcome. Returns whether the file holds a dump.
bool CaptureAndReport(Dcl::TForm& Owner, ILiveKernelDump& Dump, TLiveDumpKind Kind, const TLiveDumpSettings& Settings)
{
    for (int Attempt = 1;; ++Attempt) {
        const auto Status = CaptureWithProgress(Owner, Dump, Kind, Settings);
        if (Status >= 0) {
            ReportFile(Owner, Dump.Path());
            return true;
        }
        if (Status == StatusCancelled) {
            ShowMessage(Owner, UiText(IDS_LIVE_DUMP_CANCELED), UiText(IDS_DUMP_TIMED_OUT_OR_CANCELED));
            return false;
        }
        // Display the NTSTATUS as a signed decimal number.
        const auto Reason = Status == StatusRequestAborted ? std::wstring(UiText(IDS_DUMP_CANCELED_FOR_MEMORY))
                                                           : FormatUiText(IDS_DUMP_ERROR_CODE, Status);
        if (!AskRetry(Owner, Reason)) return false;
        if (Attempt == MaximumAttempts) {
            ShowMessage(Owner, UiText(IDS_LIVE_DUMP_COULD_NOT_RUN), UiText(IDS_LIVE_DUMP_FAILED_AFTER_ATTEMPTS));
            return false;
        }
    }
}

} // namespace

bool OffersLiveKernelDump(const TProcessRow& Process)
{
    return Process.ProcessId == 4;
}

void CreateLiveKernelDump(Dcl::TForm& Owner, ITaskActions& Actions, TLiveDumpKind Kind,
                          const TLiveDumpSettings& Settings)
{
    if (!Actions.Administrator()) {
        ShowError(Owner.GetHandle(), UiText(IDS_ACCESS_DENIED), std::wstring(UiText(IDS_LIVE_DUMP_NEEDS_ADMINISTRATOR)));
        return;
    }
    if (!Actions.EnableDebugPrivilege()) {
        ShowMessage(Owner, UiText(IDS_LIVE_DUMP_COULD_NOT_RUN), UiText(IDS_DEBUG_PRIVILEGE_UNAVAILABLE));
        return;
    }
    const auto Now = GetTickCount64();
    if (Now - LastRequest < RequestInterval) {
        ShowMessage(Owner, UiText(IDS_LIVE_DUMP_COULD_NOT_RUN), UiText(IDS_LIVE_DUMP_TOO_SOON));
        return;
    }
    LastRequest = Now;
    std::int32_t Error = 0;
    const auto Dump = Actions.CreateLiveKernelDump(Error);
    if (!Dump) {
        ShowError(Owner.GetHandle(), UiText(IDS_ACTION_FAILED), SystemMessage(Error));
        return;
    }
    if (!CaptureAndReport(Owner, *Dump, Kind, Settings)) Dump->Discard();
}

} // namespace TaskMambler
