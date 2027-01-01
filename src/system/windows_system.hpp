#pragma once
#include "model/snapshot.hpp"
#include "model/task_actions.hpp"
#include "system/app_history_collector.hpp"
#include "system/hardware_worker.hpp"
#include "system/inventory_collector.hpp"
#include "system/network_monitor.hpp"
#include "system/process_collector.hpp"
#include "system/srum.hpp"
#include "system/system_collector.hpp"
#include <mutex>
#include <optional>

namespace TaskMambler {

// Checks the running process, including when a sample supplies the task actions.
bool RunsAsAdministrator();

// Recovery does not build the main system source or support ending critical processes.
TActionResult EndRecoveryProcess(const TProcessIdentity& Identity);

// The running Windows system as the source of snapshots and the target of the task
// actions. Next() runs on the snapshot thread and the actions on the UI thread. A mutex
// keeps the actions from reading the process states while a snapshot changes them. The
// two workers each release their own SRUM subscriptions before leaving COM.
class TWindowsSystem final : public ISnapshotSource, public ITaskActions {
public:
    // ShowSoftwareGpus also lists the GPU adapters that are not hardware.
    TWindowsSystem(bool ShowSoftwareGpus, bool Measure);

    std::shared_ptr<const TSnapshot> Next(const TSnapshotRequest& Request) override;
    void EndCollection() override;

    bool Administrator() const override { return Administrator_; }
    std::uint32_t OwnSessionId() const override { return OwnSessionId_; }
    bool CanSwitchUsers() const override { return CanSwitchUsers_; }
    TActionResult EndTask(std::uint64_t Key) override;
    TActionResult RestartExplorer(std::uint64_t ProcessKey) override;
    TActionResult EndProcess(std::uint64_t ProcessKey) override;
    TActionResult EndProcessTree(std::uint64_t ProcessKey) override;
    TActionResult SetPriority(std::uint64_t ProcessKey, TPriorityClass Value) override;
    TActionResult SetEfficiencyMode(std::uint64_t ProcessKey, bool Enabled) override;
    TActionResult GetAffinity(std::uint64_t ProcessKey, std::uint64_t& Mask) override;
    TActionResult SetAffinity(std::uint64_t ProcessKey, std::uint64_t Mask) override;
    TActionResult WriteDumpFile(std::uint64_t ProcessKey, const std::wstring& Path) override;
    bool DebuggerInstalled() override;
    TActionResult AttachDebugger(std::uint64_t ProcessKey) override;
    TUacVirtualization GetUacVirtualization(std::uint64_t ProcessKey) override;
    TActionResult SetUacVirtualization(std::uint64_t ProcessKey, bool Enabled) override;
    TActionResult ReadWaitChains(std::uint64_t ProcessKey, std::vector<TWaitChain>& Chains) override;
    bool LiveKernelDumpsDisabled() override;
    bool EnableDebugPrivilege() override;
    std::unique_ptr<ILiveKernelDump> CreateLiveKernelDump(std::int32_t& Error) override;
    TActionResult ControlService(std::wstring_view Name, TServiceCommand Command) override;
    TActionResult SetStartupEnabled(std::wstring_view EntryId, bool Enabled) override;
    void StartAppHistory(std::optional<std::uint64_t> StoredBegin) override;
    std::uint64_t DeleteAppHistory() override;
    TActionResult DisconnectSession(std::uint32_t SessionId) override;
    TActionResult SignOutSession(std::uint32_t SessionId) override;
    TActionResult ConnectSession(std::uint32_t SessionId, std::wstring_view Password) override;
    TActionResult SwitchToSession(std::uint32_t SessionId) override;
    TActionResult SendSessionMessage(std::uint32_t SessionId, std::wstring_view Title,
                                     std::wstring_view Message) override;

private:
    const Srum::TLibrary& SrumLibrary();
    // Reads the processes, their windows, the services, the startup entries and the users.
    void CollectProcesses(TSnapshot& Snapshot, const TProcessDetailRequest& Details, TProcessCollection& Collected);
    // Gives a new snapshot the processes and rows of the previous one, which stay when they are
    // not read again.
    void StartFromPrevious(TSnapshot& Snapshot);
    // Completes a snapshot that does not read the processes.
    void RepeatProcesses(TSnapshot& Snapshot);
    void NameServiceHosts(const std::vector<TServiceRow>& Services, std::vector<TProcessRow>& Processes);

    TRefreshTrace Trace_;
    const bool Measure_;
    std::mutex Mutex_;
    const bool Administrator_;
    const std::uint32_t OwnSessionId_;
    const bool CanSwitchUsers_;
    TSystemCollector System_;
    TProcessCollector Processes_;
    const bool ShowSoftwareGpus_;
    TNetworkMonitor Network_;
    std::optional<THardwareCollector> Hardware_;
    std::optional<THardwareWorker> HardwareWorker_;
    std::uint64_t LastHardwareSequence_ = 0;
    TServiceCollector Services_;
    TStartupCollector Startup_;
    TUserCollector Users_;
    // The begin StartAppHistory requested. The next snapshot starts the collection.
    std::optional<std::uint64_t> AppHistoryRequest_;
    std::uint64_t Sequence_ = 0;
    // The performance counter at the previous snapshot that read the processes, zero before
    // the first.
    std::int64_t PreviousProcessTime_ = 0;
    std::int64_t CounterFrequency_ = 0;
    // The latest snapshot, whose processes a snapshot that does not read them repeats.
    // Released by EndCollection on the snapshot thread.
    std::shared_ptr<const TSnapshot> Previous_;
    // Used on the snapshot thread only. The library outlives its subscriptions.
    std::optional<Srum::TLibrary> Srum_;
    std::optional<TAppHistoryCollector> AppHistory_;
    std::vector<std::uint32_t> RunningProcessIds_;
    // Whether a postmortem debugger is set, read at the first question. UI thread only.
    std::optional<bool> DebuggerInstalled_;
    // The priority classes that Efficiency mode replaced, by process key. Guarded by Mutex_
    // like the process collection, which forgets the processes that ended.
    std::unordered_map<std::uint64_t, DWORD> EfficiencyPriorities_;
    // A service host's texts with the name of its services, by process key, and what they were
    // made from: the process's own texts and the service description or group.
    struct TNamedHost {
        std::shared_ptr<const TProcessText> Base, Text;
        std::wstring Source;
    };
    std::unordered_map<std::uint64_t, TNamedHost> NamedHosts_;
};

} // namespace TaskMambler
