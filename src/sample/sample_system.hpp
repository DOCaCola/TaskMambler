#pragma once
#include "model/snapshot.hpp"
#include "model/task_actions.hpp"
#include <cstdint>
#include <mutex>
#include <random>
#include <unordered_set>
#include <vector>

namespace TaskMambler {

struct TSampleOptions {
    std::uint64_t Seed = 1;
    std::uint32_t ProcessCount = 250;
    std::uint32_t ServiceCount = 180;
    std::uint32_t LogicalProcessors = 8;
};

// A deterministic system that drives every page in phase 1. Each call of Next()
// advances the sample by one second of sample time, independent of the refresh
// interval, so a seed and a number of refreshes always produce the same data.
class TSampleSystem final : public ISnapshotSource, public ITaskActions {
public:
    static constexpr std::uint32_t MinimumProcessCount = 40;
    static constexpr std::uint32_t MaximumProcessCount = 5000;

    explicit TSampleSystem(const TSampleOptions& Options);

    std::shared_ptr<const TSnapshot> Next(const TSnapshotRequest& Request) override;

    // The sample runs as an ordinary user.
    bool Administrator() const override { return false; }
    std::uint32_t OwnSessionId() const override;
    bool CanSwitchUsers() const override { return true; }
    TActionResult EndTask(std::uint64_t Key) override;
    // The sample has no shell that could start again.
    TActionResult RestartExplorer(std::uint64_t ProcessKey) override { return EndTask(ProcessKey); }
    TActionResult EndProcess(std::uint64_t ProcessKey) override { return EndTask(ProcessKey); }
    TActionResult EndProcessTree(std::uint64_t ProcessKey) override;
    TActionResult SetPriority(std::uint64_t ProcessKey, TPriorityClass Value) override;
    TActionResult SetEfficiencyMode(std::uint64_t ProcessKey, bool Enabled) override;
    TActionResult GetAffinity(std::uint64_t ProcessKey, std::uint64_t& Mask) override;
    TActionResult SetAffinity(std::uint64_t ProcessKey, std::uint64_t Mask) override;
    // The sample's processes have no memory to write.
    TActionResult WriteDumpFile(std::uint64_t, const std::wstring&) override { return TActionResult::Failed; }
    // The sample system has no postmortem debugger.
    bool DebuggerInstalled() override { return false; }
    TActionResult AttachDebugger(std::uint64_t) override { return TActionResult::Failed; }
    TUacVirtualization GetUacVirtualization(std::uint64_t ProcessKey) override;
    TActionResult SetUacVirtualization(std::uint64_t ProcessKey, bool Enabled) override;
    // The sample processes' threads never wait for each other.
    TActionResult ReadWaitChains(std::uint64_t, std::vector<TWaitChain>&) override { return TActionResult::Completed; }
    // The sample system has no kernel to dump, so its debug privilege never comes on.
    bool LiveKernelDumpsDisabled() override { return false; }
    bool EnableDebugPrivilege() override { return false; }
    std::unique_ptr<ILiveKernelDump> CreateLiveKernelDump(std::int32_t& Error) override
    {
        Error = static_cast<std::int32_t>(0x80004001); // E_NOTIMPL
        return nullptr;
    }
    TActionResult ControlService(std::wstring_view Name, TServiceCommand Command) override;
    TActionResult SetStartupEnabled(std::wstring_view EntryId, bool Enabled) override;
    void EndCollection() override {}
    void StartAppHistory(std::optional<std::uint64_t> StoredBegin) override;
    std::uint64_t DeleteAppHistory() override;
    TActionResult DisconnectSession(std::uint32_t SessionId) override;
    TActionResult SignOutSession(std::uint32_t SessionId) override;
    TActionResult ConnectSession(std::uint32_t SessionId, std::wstring_view Password) override;
    TActionResult SwitchToSession(std::uint32_t SessionId) override;
    TActionResult SendSessionMessage(std::uint32_t SessionId, std::wstring_view Title,
                                     std::wstring_view Message) override;

private:
    enum class TActivity { Idle, Light, Busy };
    struct TSampleProcess {
        TProcessRow Row;
        TActivity Activity;
        bool UsesNetwork, UsesGpu;
        float CpuTarget;
        // Whether a snapshot has shown the process. The first one shows zero rates.
        bool Reported;
    };
    struct TProcessSpec {
        std::wstring_view Name, ImageName, Publisher, UserName;
        TProcessGroup Group;
        std::uint32_t ParentProcessId, SessionId;
        TActivity Activity;
        bool UsesNetwork, UsesGpu;
    };

    double Uniform();
    double Range(double Minimum, double Maximum);
    bool Chance(double Probability);
    TActivity RandomActivity();
    std::uint32_t NewProcessId();
    TSampleProcess& AddProcess(const TProcessSpec& Spec, std::uint32_t ProcessId);
    std::uint32_t AddApp(std::wstring_view Name, std::wstring_view ImageName, std::uint32_t Children,
                         std::initializer_list<std::wstring_view> WindowTitles);
    void PopulateProcesses(std::uint32_t ProcessCount);
    void PopulateServices(std::uint32_t ServiceCount);
    void PopulateStartupAndHistory();
    void AdvanceProcess(TSampleProcess& Process);
    void Advance();
    TSystemSample SampleSystem() const;
    std::vector<TSampleProcess>::iterator FindProcess(std::uint64_t ProcessKey);
    void RemoveProcesses(const std::unordered_set<std::uint32_t>& ProcessIds);
    std::uint32_t ServiceHostFor(std::size_t ServiceIndex) const;
    std::vector<TUserRow>::iterator FindSession(std::uint32_t SessionId);

    // Next() runs on the snapshot thread and the actions on the UI thread.
    std::mutex Mutex_;
    std::mt19937_64 Random_;
    std::uint32_t LogicalProcessors_;
    std::uint64_t Sequence_ = 0;
    std::uint32_t NextStamp_ = 1;
    std::uint64_t UpTimeSeconds_ = 3 * 86400 + 4 * 3600 + 17 * 60;
    std::unordered_set<std::uint32_t> UsedProcessIds_;
    std::vector<TSampleProcess> Processes_;
    std::vector<TWindowRow> Windows_;
    std::vector<TServiceRow> Services_;
    std::vector<TStartupRow> Startup_;
    std::vector<TUserRow> Users_;
    std::vector<TAppHistoryRow> AppHistory_;
    // The lists of the latest snapshot, shared with the next one while they stay the same.
    TSharedRows<TServiceRow> SharedServices_;
    TSharedRows<TStartupRow> SharedStartup_;
    TSharedRows<TUserRow> SharedUsers_;
    TSharedRows<TAppHistoryRow> SharedAppHistory_;
    TSharedRows<TAppHistoryRow> NoAppHistory_ = std::make_shared<const std::vector<TAppHistoryRow>>();
    // Zero until the App history page started the history.
    std::uint64_t AppHistoryBegin_ = 0;
    std::vector<float> ProcessorBias_;
};

} // namespace TaskMambler
