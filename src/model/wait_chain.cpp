#include "model/wait_chain.hpp"
#include <algorithm>
#include <ranges>

namespace TaskMambler {
namespace {

bool IsThread(const TWaitNode& Node)
{
    return Node.Type == TWaitNodeType::Thread;
}

// The last thread of a chain. A chain ends in a thread or in the object its last thread
// waits for.
const TWaitNode& LastThread(const TWaitChain& Chain)
{
    return IsThread(Chain.Nodes.back()) ? Chain.Nodes.back() : Chain.Nodes[Chain.Nodes.size() - 2];
}

TWaitAnalysis AnalyzeChain(const TWaitChain& Chain)
{
    const auto RootProcess = Chain.Nodes.front().ProcessId;
    const auto& Last = LastThread(Chain);
    if (!Chain.Cycle) {
        const bool NetworkIo = Chain.Nodes.back().Type == TWaitNodeType::NetworkIo;
        if (Last.ProcessId == RootProcess)
            return {NetworkIo ? TWaitVerdict::ThreadsWaitingNetworkIo : TWaitVerdict::ThreadsWaiting, 0};
        return {NetworkIo ? TWaitVerdict::WaitingForProcessNetworkIo : TWaitVerdict::WaitingForProcess, Last.ProcessId};
    }
    const auto Start = CycleStart(Chain);
    if (Start == Chain.Nodes.size()) return {TWaitVerdict::Unknown, 0};
    const auto FirstProcess = Chain.Nodes[Start].ProcessId;
    bool InRoot = false, Multiple = false;
    for (const auto& Node : Chain.Nodes | std::views::drop(Start) | std::views::filter(IsThread)) {
        InRoot = InRoot || Node.ProcessId == RootProcess;
        Multiple = Multiple || Node.ProcessId != FirstProcess;
    }
    if (InRoot) return {Multiple ? TWaitVerdict::DeadlockedWithProcesses : TWaitVerdict::Deadlocked, 0};
    return {Multiple ? TWaitVerdict::WaitingForDeadlockedProcesses : TWaitVerdict::WaitingForDeadlockedProcess,
            FirstProcess};
}

} // namespace

std::size_t CycleStart(const TWaitChain& Chain)
{
    if (!Chain.Cycle) return Chain.Nodes.size();
    const auto CycleThread = LastThread(Chain).ThreadId;
    const auto Found = std::ranges::find_if(
        Chain.Nodes, [&](const TWaitNode& Node) { return IsThread(Node) && Node.ThreadId == CycleThread; });
    return static_cast<std::size_t>(Found - Chain.Nodes.begin());
}

TWaitAnalysis AnalyzeWaitChains(std::span<const TWaitChain> Chains)
{
    TWaitAnalysis Result;
    for (const auto& Chain : Chains) {
        if (Chain.Nodes.size() < 2) continue;
        const auto Analysis = AnalyzeChain(Chain);
        if (Analysis.Verdict > Result.Verdict) Result = Analysis;
    }
    return Result;
}

} // namespace TaskMambler
