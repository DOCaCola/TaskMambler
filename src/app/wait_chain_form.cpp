#include "app/wait_chain_form.hpp"
#include "model/ui_text.hpp"
#include "app/dialog_layout.hpp"
#include "app/shell_commands.hpp"
#include "app/task_commands.hpp"
#include <algorithm>
#include <format>
#include <stdexcept>
#include <system_error>

namespace TaskMambler {
namespace {

// The application draws the threads of a deadlock cycle in red.
constexpr Dcl::TRgbColor CycleColor{255, 0, 0};

std::wstring FormatVerdict(std::wstring_view Text, const std::wstring& Name)
{
    return std::vformat(Text, std::make_wformat_args(Name));
}

std::wstring FormatVerdict(std::wstring_view Text, const std::wstring& Name, const std::wstring& Other)
{
    return std::vformat(Text, std::make_wformat_args(Name, Other));
}

} // namespace

void TWaitChainForm::Start(ITaskActions& Actions, std::shared_ptr<const TSnapshot> Snapshot,
                           const TProcessRow& Process)
{
    Actions_ = &Actions;
    Snapshot_ = std::move(Snapshot);
    Process_ = &Process;
    FormFields.Field_ChainTree.Get()->GetOnCheckStateChanged().Bind<&TWaitChainForm::ChainChecked>(*this);
    FormFields.Field_EndButton.Get()->GetOnClick().Bind<&TWaitChainForm::EndClicked>(*this);
    FormFields.Field_MoreLink.Get()->GetOnLinkClick().Bind<&TWaitChainForm::LinkClicked>(*this);

    struct TWork {
        ITaskActions& Actions;
        std::uint64_t Key;
        Dcl::TUiDispatcher Dispatcher;
        Dcl::TComponentRef<TWaitChainForm> Form;
    };
    auto Work = std::make_unique<TWork>(
        TWork{Actions, Process.Key, GetContext().GetDispatcher(), Dcl::TComponentRef<TWaitChainForm>(*this)});
    const auto Run = [](PTP_CALLBACK_INSTANCE, void* Context) {
        std::unique_ptr<TWork> Work(static_cast<TWork*>(Context));
        std::vector<TWaitChain> Chains;
        const auto Result = Work->Actions.ReadWaitChains(Work->Key, Chains);
        Work->Dispatcher.Queue(Work->Form, [Form = Work->Form, Result, Chains = std::move(Chains)] {
            Form.Get()->ShowChains(Result, Chains);
        });
    };
    if (!TrySubmitThreadpoolCallback(Run, Work.get(), nullptr))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "TrySubmitThreadpoolCallback");
    Work.release();
}

void TWaitChainForm::ShowChains(TActionResult Result, const std::vector<TWaitChain>& Chains)
{
    const auto Analysis = AnalyzeWaitChains(Chains);
    if (Result != TActionResult::Completed || Analysis.Verdict == TWaitVerdict::Unknown) {
        FinishModal(Dcl::TModalResult::Cancelled);
        return;
    }
    auto& Tree = *FormFields.Field_ChainTree.Get();
    Tree.BeginUpdate();
    for (const auto& Chain : Chains)
        if (Chain.Nodes.size() > 1) AddChain(Chain);
    Tree.EndUpdate();
    FormFields.Field_StatusLabel.Get()->SetCaption(Verdict(Analysis));
    const bool Waiting = Analysis.Verdict != TWaitVerdict::Running;
    Tree.SetEnabled(Waiting);
    FormFields.Field_ExplanationLabel.Get()->SetEnabled(Waiting);
}

// Each thread of the chain is a child of the thread it waits for, beginning at the
// analyzed process's thread.
void TWaitChainForm::AddChain(const TWaitChain& Chain)
{
    auto& Tree = *FormFields.Field_ChainTree.Get();
    const auto Red = CycleStart(Chain);
    Dcl::TComponentRef<Dcl::TTreeNode> Waited;
    for (std::size_t Index = 0; Index < Chain.Nodes.size(); ++Index) {
        const auto& Node = Chain.Nodes[Index];
        if (Node.Type != TWaitNodeType::Thread) continue;
        const auto Thread = Node.ThreadId == 0 ? std::wstring(L"-") : std::to_wstring(Node.ThreadId);
        auto& Item = Tree.AddNode(Waited, FormatUiText(IDS_WAIT_CHAIN_THREAD, ProcessName(Node.ProcessId),
                                                      Node.ProcessId, Thread));
        if (Index >= Red) Item.SetTextColor(CycleColor);
        Item.MakeVisible();
        Nodes_.emplace_back(&Item, Node.ProcessId);
        Waited = Dcl::TComponentRef<Dcl::TTreeNode>(Item);
    }
}

std::wstring TWaitChainForm::ProcessName(std::uint32_t ProcessId) const
{
    const auto Found = std::ranges::find(*Snapshot_->Processes, ProcessId, &TProcessRow::ProcessId);
    return Found == Snapshot_->Processes->end() ? std::wstring(L"-") : Found->Text->ImageName;
}

std::wstring TWaitChainForm::Verdict(const TWaitAnalysis& Analysis) const
{
    using enum TWaitVerdict;
    const auto& Image = Process_->Text->ImageName;
    switch (Analysis.Verdict) {
    case Running:
        if (Process_->Status == TProcessStatus::NotResponding) return FormatVerdict(UiText(IDS_IS_NOT_RESPONDING), Image);
        if (Process_->Status == TProcessStatus::Suspended) return FormatVerdict(UiText(IDS_IS_SUSPENDED), Image);
        return FormatVerdict(UiText(IDS_IS_RUNNING_NORMALLY), Image);
    case WaitingForProcess:
        return FormatVerdict(UiText(IDS_WAITS_FOR_PROCESS), Image, ProcessName(Analysis.OtherProcessId));
    case ThreadsWaiting: return FormatVerdict(UiText(IDS_THREADS_WAIT), Image);
    case WaitingForProcessNetworkIo:
        return FormatVerdict(UiText(IDS_WAITS_FOR_NETWORK_OF_PROCESS), Image,
                             ProcessName(Analysis.OtherProcessId));
    case ThreadsWaitingNetworkIo:
        return FormatVerdict(UiText(IDS_THREADS_WAIT_FOR_NETWORK), Image);
    case WaitingForDeadlockedProcesses:
        return FormatVerdict(UiText(IDS_WAITS_FOR_DEADLOCKED_PROCESSES),
                             Image);
    case WaitingForDeadlockedProcess:
        return FormatVerdict(UiText(IDS_WAITS_FOR_DEADLOCKED_PROCESS),
                             Image, ProcessName(Analysis.OtherProcessId));
    case DeadlockedWithProcesses:
        return FormatVerdict(UiText(IDS_DEADLOCKED_WITH_PROCESSES),
                             Image);
    case Deadlocked:
        return FormatVerdict(UiText(IDS_DEADLOCKED),
                             Image);
    case Unknown: break;
    }
    throw std::invalid_argument("Unknown wait chain verdict.");
}

std::vector<std::uint32_t> TWaitChainForm::CheckedProcesses() const
{
    std::vector<std::uint32_t> Processes;
    for (const auto& [Node, ProcessId] : Nodes_)
        if (Node->GetChecked() && std::ranges::find(Processes, ProcessId) == Processes.end())
            Processes.push_back(ProcessId);
    return Processes;
}

void TWaitChainForm::ChainChecked(Dcl::TComponent&, const Dcl::TTreeCheckChange&)
{
    FormFields.Field_EndButton.Get()->SetEnabled(!CheckedProcesses().empty());
}

// The confirmation names a single process, asks about ending a process that Windows cannot run
// without on its own, and ends the processes at once.
void TWaitChainForm::EndClicked(Dcl::TComponent&)
{
    const auto Processes = CheckedProcesses();
    std::vector<const TProcessRow*> Rows;
    for (const auto ProcessId : Processes) {
        const auto Found = std::ranges::find(*Snapshot_->Processes, ProcessId, &TProcessRow::ProcessId);
        if (Found != Snapshot_->Processes->end()) Rows.push_back(&*Found);
    }
    const auto Critical = std::ranges::find_if(Rows, [](const TProcessRow* Row) { return Row->StopsSystem; });
    bool Confirmed = false;
    if (Critical != Rows.end())
        Confirmed = ConfirmEndingSystemProcess(GetHandle(), (*Critical)->Text->ImageName);
    else if (Processes.size() == 1)
        Confirmed = ConfirmCommand(GetHandle(), FormatUiText(IDS_CONFIRM_END_PROCESS, ProcessName(Processes.front())).c_str(),
                                   UiText(IDS_END_PROCESS_WARNING).data(),
                                   UiText(IDS_END_PROCESS).data());
    else
        Confirmed = ConfirmCommand(GetHandle(), UiText(IDS_CONFIRM_END_SELECTED_PROCESSES).data(),
                                   UiText(IDS_END_SELECTED_PROCESSES_WARNING).data(),
                                   UiText(IDS_END_PROCESS).data());
    if (!Confirmed) return;
    for (const auto* Row : Rows) {
        const auto Result = Actions_->EndProcess(Row->Key);
        if (Result != TActionResult::NotFound) ReportFailure(GetHandle(), UiText(IDS_PROCESS_NOT_ENDED), Result);
    }
    Ended_ = true;
    FinishModal(Dcl::TModalResult::Accepted);
}

void TWaitChainForm::LinkClicked(Dcl::TComponent&, const std::wstring& Link, Dcl::TSysLinkType)
{
    ShellCommands::OpenWebPage(Link);
}

bool AnalyzeWaitChain(Dcl::TForm& Owner, ITaskActions& Actions, std::shared_ptr<const TSnapshot> Snapshot,
                      const TProcessRow& Process)
{
    const auto Adapter = DclForm_WaitChainForm::MakeAdapter<TWaitChainForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Loaded = DclForm_WaitChainForm::Load(Owner.GetContext(), Options);
    auto& Form = dynamic_cast<TWaitChainForm&>(Loaded.GetRoot());

    PrepareDialog(Owner, Form, TDialogFont::ShellDlg);

    Form.Start(Actions, std::move(Snapshot), Process);
    Form.ShowModal(Owner);
    return Form.Ended();
}

} // namespace TaskMambler
