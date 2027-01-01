#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace TaskMambler {

// A node of a thread's wait chain as Windows' Wait Chain Traversal reports it. Threads
// carry their process and thread ID. Socket and SMB I/O count as network I/O, every
// other object (locks, ALPC, COM, ...) is Other.
enum class TWaitNodeType { Thread, NetworkIo, Other };

struct TWaitNode {
    TWaitNodeType Type = TWaitNodeType::Other;
    std::uint32_t ProcessId = 0, ThreadId = 0;
};

// The chain of one thread of the analyzed process, starting at that thread.
struct TWaitChain {
    std::vector<TWaitNode> Nodes;
    bool Cycle = false;
};

// The verdict on the wait chains of a process, in its order of precedence: the chain with the
// highest verdict decides. Unknown means the chains could not be read.
enum class TWaitVerdict : std::uint32_t {
    Running = 0,
    WaitingForProcess = 0x1,
    ThreadsWaiting = 0x2,
    WaitingForProcessNetworkIo = 0x4,
    ThreadsWaitingNetworkIo = 0x8,
    WaitingForDeadlockedProcesses = 0x10,
    WaitingForDeadlockedProcess = 0x20,
    DeadlockedWithProcesses = 0x40,
    Deadlocked = 0x80,
    Unknown = 0x10000,
};

struct TWaitAnalysis {
    TWaitVerdict Verdict = TWaitVerdict::Running;
    // The process the analyzed one waits for, for the verdicts that name one.
    std::uint32_t OtherProcessId = 0;
};

// The analysis of the chains: chains of a single node are running threads, and among the others
// the first chain with the highest verdict wins.
TWaitAnalysis AnalyzeWaitChains(std::span<const TWaitChain> Chains);

// The index of the first node that the application draws in red, which is where the cycle of a
// deadlocked chain begins. The chain's size when no node is red.
std::size_t CycleStart(const TWaitChain& Chain);

} // namespace TaskMambler
