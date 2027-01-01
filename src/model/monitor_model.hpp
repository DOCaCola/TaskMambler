#pragma once
#include "model/process_tree.hpp"
#include "model/process_changes.hpp"
#include "model/snapshot.hpp"
#include <dcl/trend_history.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace TaskMambler {

// One row of the automatic scale tables for disk transfer and network graphs. The reference line
// marks ReferencePercent of the scale with a label of its own, which the application does not
// compute from the position.
struct TScaleTier {
    double Limit;  // the scale maximum, in the history's unit
    std::wstring_view Caption;
    std::wstring_view ReferenceLabel;  // empty when the tier has no reference line
    int ReferencePercent;               // 100 when the tier has no reference line
};

// Disk limits are binary bytes per second, network limits decimal bits per second.
extern const std::array<TScaleTier, 10> DiskTransferTiers;
extern const std::array<TScaleTier, 13> NetworkTiers;

// The state of the automatic scale for one history. Every fifth refresh it takes the lowest tier
// that holds each nonzero sample of the history as the target, and the current tier moves toward
// the target.
struct TScaleState {
    std::size_t Current = 0, Target = 0;
    int RefreshesToFit = 0;
};

// A trend history for one device, identified by the device name in the snapshot.
struct TDeviceHistory {
    std::wstring Name;
    std::shared_ptr<Dcl::TTrendHistory> History;
    // The scale tier of disk transfer and network histories.
    TScaleState Scale;
};

// The trend histories of one GPU, identified by its adapter, all in percent: the utilization,
// each engine's utilization and the dedicated and shared memory in use of their size, which the
// application plots against the size.
struct TGpuHistory {
    TGpuIdentity Identity;
    std::shared_ptr<Dcl::TTrendHistory> Utilization, DedicatedMemory, SharedMemory;
    // The engine list of the latest snapshot and a history for each of its engines, in its
    // order. An engine keeps its history while it stays in the list.
    TSharedRows<TGpuEngine> EngineList;
    std::vector<std::shared_ptr<Dcl::TTrendHistory>> Engines;
};

// The system load in percent that the Processes page shows above its resource columns and tests
// for contention. CPU, memory and network are averages over the last three samples and disk over
// the last six, after a warm-up in which the first three samples replace each other.
struct TSystemLoad {
    float Cpu, Memory, Disk, Network;
};

// Rolling averages share a window when they have the same size and sampling cadence.
template <std::size_t Size>
struct TAverageWindow {
    std::size_t Slot = 0, Count = 1;

    void Advance()
    {
        Slot = (Slot + 1) % Size;
        Count = std::min(Count + 1, Size);
    }
};

// A rolling average over the slots of a shared window. The slots start at zero, so a process that
// appears after the window has filled is averaged with zeros at first.
template <std::size_t Size>
class TRollingAverage {
public:
    float Average(const TAverageWindow<Size>& Window) const
    {
        float Sum = 0;
        for (const auto Slot : Values_) Sum += Slot;
        return Sum / static_cast<float>(Window.Count);
    }

    float Push(const TAverageWindow<Size>& Window, float Value)
    {
        Values_[Window.Slot] = Value;
        return Average(Window);
    }

private:
    std::array<float, Size> Values_{};
};

// The averaged resource use of one process. CPU is in percent of all logical processors. The heat
// values are the process's part of the system load in percent: memory and network over three
// samples, disk over six.
struct TProcessLoad {
    float Cpu;
    float MemoryHeat, DiskHeat, NetworkHeat;
    float DiskBytesPerSecond; // over six samples
    TPowerUsage Power, PowerTrend;
};

// The power usage scores in percent, from the averaged CPU in percent of all logical processors,
// the averaged disk heat and the GPU utilization in percent. The trend weighs CPU as a share of
// all processors and adds how many times the CPU time exceeds the system's up time.
float PowerScore(float Cpu, float DiskHeat, float Gpu, std::size_t LogicalProcessors);
float PowerTrendScore(float Cpu, float DiskHeat, float Gpu, double CpuSeconds, std::uint64_t UpTimeSeconds);
TPowerUsage PowerCategory(float Score);

// The GPU engine label that the application keeps for a row that stands for several processes: an
// app on the Processes page and a session on the Users page. While one of its processes counts as
// using the GPU, the row takes over that process's engine number and label. Otherwise the
// application takes over engine 0 without a label, but only when the engine number it kept
// differs. So an idle row keeps the label of engine 0, usually 3D, and is blank after any other
// engine.
struct TKeptGpuEngine {
    std::int32_t Number = -1;
    std::shared_ptr<const std::wstring> Label;

    // Takes over the engine number and label of the busiest process, or engine 0 when none
    // uses the adapters.
    void Update(const TProcessRow* Busiest, std::int32_t TProcessRow::*EngineNumber,
                std::shared_ptr<const std::wstring> TProcessRow::*EngineLabel);
};

// The engine labels that the apps and the sessions keep for one kind of adapter, the GPUs or
// the NPUs.
struct TKeptEngines {
    // By the root key of the aggregated entries, and per entry of the process tree.
    std::unordered_map<std::uint64_t, TKeptGpuEngine> Apps;
    std::vector<std::shared_ptr<const std::wstring>> Entries;
    // By session ID.
    std::unordered_map<std::uint32_t, TKeptGpuEngine> Sessions;
};

// Owns everything that outlives one snapshot. Histories keep recording while the window is
// hidden, so graphs are complete when it returns. The process entries, averages and the GPU
// engines that apps and sessions keep follow every snapshot that read the processes, whichever
// page shows. They stay as they are while the snapshots do not read the processes.
class TMonitorModel {
public:
    static constexpr std::size_t HistoryCapacity = 60;

    // Starts with an empty snapshot, which the window shows until the first one arrives.
    TMonitorModel();

    // GradualScale moves automatic scales by one tier per refresh at the High and Normal update
    // speeds. Otherwise they take their target tier at once.
    void Absorb(std::shared_ptr<const TSnapshot> Snapshot, bool GradualScale,
                TProcessChanges::TClock::time_point Completed);
    const TSnapshot& Latest() const { return *Latest_; }
    // Whether a snapshot arrived. The empty snapshot before it has no system sample.
    bool Sampled() const { return Latest_->Sequence != 0; }
    // The latest snapshot for views that keep referring to it until the next one arrives.
    const std::shared_ptr<const TSnapshot>& LatestShared() const { return Latest_; }

    // Keys of the expanded app rows on the Processes page, sorted. The page removes the
    // keys of rows that are gone.
    std::vector<std::uint64_t>& ExpandedProcesses() { return ExpandedProcesses_; }
    const TProcessChanges& ProcessChanges() const { return Changes_; }
    const TSystemLoad& SystemLoad() const { return Load_; }
    // The averaged load of each process of the latest snapshot, in the snapshot's order.
    const std::vector<TProcessLoad>& ProcessLoads() const { return ProcessLoads_; }
    // The caption that names each process of the latest snapshot on the Processes page and in the
    // compact view, in the snapshot's order, empty for none. A process with exactly one window
    // takes the window's caption as its name when the caption changes, and keeps it until it
    // changes again.
    const std::vector<std::wstring_view>& ProcessCaptions() const { return ProcessCaptions_; }
    // The entries of the latest snapshot. Views copy them with the snapshot they show.
    const TProcessTree& ProcessTree() const { return ProcessTree_; }
    // Per entry of ProcessTree: the GPU engine label that an aggregated entry keeps for the
    // engine of its first busiest process, null for other entries and while blank.
    const std::vector<std::shared_ptr<const std::wstring>>& EntryGpuEngines() const { return GpuEngines_.Entries; }
    // The GPU engine label that a session of the latest snapshot's users keeps for the engine
    // of its process with the greatest GPU use that names one, null while blank.
    const std::shared_ptr<const std::wstring>& SessionGpuEngine(std::uint32_t SessionId) const
    {
        return GpuEngines_.Sessions.at(SessionId).Label;
    }
    // The same NPU engine labels.
    const std::vector<std::shared_ptr<const std::wstring>>& EntryNpuEngines() const { return NpuEngines_.Entries; }
    const std::shared_ptr<const std::wstring>& SessionNpuEngine(std::uint32_t SessionId) const
    {
        return NpuEngines_.Sessions.at(SessionId).Label;
    }

    // Series 0 is the total load and series 1 the kernel share, both in percent.
    const std::shared_ptr<Dcl::TTrendHistory>& CpuHistory() const { return Cpu_; }
    const std::vector<std::shared_ptr<Dcl::TTrendHistory>>& ProcessorHistories() const { return Processors_; }
    // Memory in use in percent of the total.
    const std::shared_ptr<Dcl::TTrendHistory>& MemoryHistory() const { return Memory_; }
    // Active time in percent.
    const std::vector<TDeviceHistory>& DiskHistories() const { return Disks_; }
    // Series 0 is read and series 1 write, in bytes per second.
    const std::vector<TDeviceHistory>& DiskTransferHistories() const { return DiskTransfers_; }
    // Series 0 is receive and series 1 send, in bits per second. The application draws receive as
    // the solid line with the area below it and send as the dotted line.
    const std::vector<TDeviceHistory>& AdapterHistories() const { return Adapters_; }
    const TScaleTier& DiskTransferTier(std::size_t Device) const
    {
        return DiskTransferTiers[DiskTransfers_[Device].Scale.Current];
    }
    const TScaleTier& AdapterTier(std::size_t Device) const { return NetworkTiers[Adapters_[Device].Scale.Current]; }
    const std::vector<TGpuHistory>& GpuHistories() const { return Gpus_; }

private:
    struct TProcessAverages {
        TRollingAverage<3> Cpu, Memory, Network;
        TRollingAverage<6> DiskShare, DiskBytes;
        // The last trend score, which a suspended process keeps.
        float TrendScore = 0;
    };

    void AverageProcesses(float MemoryPercent);
    void NameProcessesAfterWindows();
    void KeepEngines(TKeptEngines& Kept, float TProcessRow::*Use, std::int32_t TProcessRow::*EngineNumber,
                     std::shared_ptr<const std::wstring> TProcessRow::*EngineLabel);
    void RecordGpus(const std::vector<TGpuSample>& Gpus);

    std::shared_ptr<const TSnapshot> Latest_;
    std::shared_ptr<Dcl::TTrendHistory> Cpu_, Memory_;
    std::vector<std::shared_ptr<Dcl::TTrendHistory>> Processors_;
    std::vector<TDeviceHistory> Disks_, DiskTransfers_, Adapters_;
    std::vector<TGpuHistory> Gpus_;
    std::vector<std::uint64_t> ExpandedProcesses_;
    // CPU and memory share one window. Network has its own, which holds while the network source
    // delivers no new data.
    TAverageWindow<3> ShortWindow_, NetworkWindow_, AdapterWindow_;
    TAverageWindow<6> LongWindow_, DiskWindow_;
    std::size_t Refreshes_ = 0;
    TRollingAverage<3> CpuLoad_, MemoryLoad_, NetworkLoad_;
    TRollingAverage<6> DiskLoad_;
    TSystemLoad Load_{};
    // By process key.
    std::unordered_map<std::uint64_t, TProcessAverages> ProcessAverages_;
    std::vector<TProcessLoad> ProcessLoads_;
    // The processes of the latest and the previous snapshot and the windows of the latest,
    // sorted by process key, with their indices.
    std::vector<std::pair<std::uint64_t, std::size_t>> ProcessesByKey_, PreviousProcessesByKey_, WindowsByProcess_;
    // The hash of each window's caption by window key, in the latest and the next snapshot.
    std::unordered_map<std::uint64_t, std::size_t> WindowCaptions_, NextWindowCaptions_;
    // The captions that name processes, by process key.
    std::unordered_map<std::uint64_t, std::wstring> Captions_;
    std::vector<std::wstring_view> ProcessCaptions_;
    TProcessChanges Changes_;
    TProcessTree ProcessTree_;
    TKeptEngines GpuEngines_, NpuEngines_;
};

} // namespace TaskMambler
