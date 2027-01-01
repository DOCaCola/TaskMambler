#pragma once
#include "WaitChainForm.hpp"
#include "model/snapshot.hpp"
#include "model/task_actions.hpp"
#include <memory>
#include <utility>
#include <vector>

namespace TaskMambler {

// The Analyze wait chain dialog: a verdict on what the process waits for, the wait chains of its
// waiting threads as a tree, and End process for the checked processes.
class TWaitChainForm final : public Dcl::TForm {
public:
    explicit TWaitChainForm(Dcl::TConstructionKey Key) : TForm(Key) {}
    DclForm_WaitChainForm::Fields FormFields;

    // Binds the controls to the process and starts reading its wait chains.
    void Start(ITaskActions& Actions, std::shared_ptr<const TSnapshot> Snapshot, const TProcessRow& Process);
    // Whether End process ended processes.
    bool Ended() const { return Ended_; }

private:
    // Shows the chains the lookup read, or closes the dialog when they could not be read.
    void ShowChains(TActionResult Result, const std::vector<TWaitChain>& Chains);
    void AddChain(const TWaitChain& Chain);
    std::wstring ProcessName(std::uint32_t ProcessId) const;
    std::wstring Verdict(const TWaitAnalysis& Analysis) const;
    // The processes of the checked nodes in the order of the tree, each once.
    std::vector<std::uint32_t> CheckedProcesses() const;

    void ChainChecked(Dcl::TComponent& Sender, const Dcl::TTreeCheckChange& Change);
    void EndClicked(Dcl::TComponent& Sender);
    void LinkClicked(Dcl::TComponent& Sender, const std::wstring& Link, Dcl::TSysLinkType Type);

    ITaskActions* Actions_ = nullptr;
    std::shared_ptr<const TSnapshot> Snapshot_;
    const TProcessRow* Process_ = nullptr;
    // The tree's nodes with the process each stands for.
    std::vector<std::pair<Dcl::TTreeNode*, std::uint32_t>> Nodes_;
    bool Ended_ = false;
};

// Shows the dialog for the process over Owner, placed as the dialog resource places it. Returns
// whether processes were ended.
bool AnalyzeWaitChain(Dcl::TForm& Owner, ITaskActions& Actions, std::shared_ptr<const TSnapshot> Snapshot,
                      const TProcessRow& Process);

} // namespace TaskMambler
