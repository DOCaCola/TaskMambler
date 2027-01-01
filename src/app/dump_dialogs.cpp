#include "app/dump_dialogs.hpp"
#include "app/dialog_layout.hpp"
#include "app/shell_commands.hpp"
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <system_error>

namespace TaskMambler {
namespace {

// The application writes a dump to the temporary folder, named after the image without its
// extension, and numbers the names of further dumps of the same image.
std::filesystem::path DumpPath(const TProcessRow& Process)
{
    std::array<wchar_t, MAX_PATH + 1> Folder{};
    GetTempPathW(static_cast<DWORD>(Folder.size()), Folder.data());
    const auto Stem = std::filesystem::path(Process.Text->ImageName).stem().wstring();
    auto Path = std::filesystem::path(Folder.data()) / (Stem + L".DMP");
    for (int Number = 2; std::filesystem::exists(Path); ++Number)
        Path = std::filesystem::path(Folder.data()) / std::format(L"{} ({}).DMP", Stem, Number);
    return Path;
}

// Writes the dump on the thread pool and hands the result to the UI thread. Cancel closes the
// dialog while the dump goes on, and the finished file is then deleted. Cancelled is only read
// and written on the UI thread, which also decides whether the dialog is still waiting.
void StartDump(TDumpProgressForm& Form, ITaskActions& Actions, std::uint64_t Key, const std::wstring& Path,
               std::shared_ptr<const bool> Cancelled)
{
    struct TWork {
        ITaskActions& Actions;
        std::uint64_t Key;
        std::wstring Path;
        std::shared_ptr<const bool> Cancelled;
        Dcl::TUiDispatcher Dispatcher;
        Dcl::TComponentRef<TDumpProgressForm> Form;
    };
    auto Work = std::make_unique<TWork>(TWork{Actions, Key, Path, std::move(Cancelled), Form.GetContext().GetDispatcher(),
                                              Dcl::TComponentRef<TDumpProgressForm>(Form)});
    const auto Run = [](PTP_CALLBACK_INSTANCE, void* Context) {
        std::unique_ptr<TWork> Work(static_cast<TWork*>(Context));
        const auto Result = Work->Actions.WriteDumpFile(Work->Key, Work->Path);
        Work->Dispatcher.Queue([Form = Work->Form, Cancelled = Work->Cancelled, Path = Work->Path, Result] {
            if (*Cancelled)
                DeleteFileW(Path.c_str());
            else
                Form.Get()->Finish(Result);
        });
    };
    if (!TrySubmitThreadpoolCallback(Run, Work.get(), nullptr))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "TrySubmitThreadpoolCallback");
    Work.release();
}

void ReportDump(Dcl::TForm& Owner, const std::wstring& Path)
{
    const auto Adapter = DclForm_DumpResultForm::MakeAdapter<TDumpResultForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_DumpResultForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TDumpResultForm&>(Loaded.GetRoot());
    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);
    Form.FormFields.Field_PathEdit.Get()->SetText(Path);
    Form.ShowModal(Owner);
}

} // namespace

void TDumpResultForm::Handle_OpenLocationClicked(Dcl::TComponent&)
{
    ShellCommands::OpenFileLocation(std::wstring(FormFields.Field_PathEdit.Get()->GetText()));
    FinishModal(Dcl::TModalResult::Accepted);
}

void CreateDumpFile(Dcl::TForm& Owner, ITaskActions& Actions, const TProcessRow& Process)
{
    const auto Path = DumpPath(Process).wstring();
    const auto Adapter = DclForm_DumpProgressForm::MakeAdapter<TDumpProgressForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_DumpProgressForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TDumpProgressForm&>(Loaded.GetRoot());
    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);
    const auto Cancelled = std::make_shared<bool>(false);
    StartDump(Form, Actions, Process.Key, Path, Cancelled);
    if (Form.ShowModal(Owner) != Dcl::TModalResult::Accepted) {
        *Cancelled = true;
        return;
    }
    if (Form.Result() == TActionResult::Completed) ReportDump(Owner, Path);
}

} // namespace TaskMambler
