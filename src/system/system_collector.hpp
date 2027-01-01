#pragma once
#include "model/snapshot.hpp"
#include "system/device_collector.hpp"
#include "system/hardware_sample.hpp"
#include "system/nt.hpp"
#include "system/perf_query.hpp"
#include "system/refresh_trace.hpp"
#include <windows.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace TaskMambler {

// The process worker owns native processor times, interrupt accounting, memory
// and static system information. None of these requires a PerfLib query.
class TSystemCollector {
public:
    TSystemCollector();
    void CollectProcessors(TSystemSample& System);
    void CollectMemory(TSystemSample& System, std::uint64_t CompressedBytes);
    std::uint64_t InterruptTime() const { return InterruptTime_; }

private:
    // The memory lists of the latest successful query, in bytes.
    struct TMemoryLists {
        std::uint64_t Modified, Standby, Free;
    };

    void ReadStaticProcessor();
    void ReadStaticMemory();
    void ReadFirmwareTime();
    void ReadProcessorTimes();

    // The figures that are read once.
    TSystemSample Static_{};
    std::uint64_t InstalledMemory_ = 0;
    std::uint32_t PageSize_ = 0;
    std::uint64_t InterruptTime_ = 0;
    TMemoryLists Lists_{};
    // The idle, kernel and user times of every logical processor in the order of their group
    // and number, of the latest and the previous collection, and where each group starts.
    std::vector<Nt::TProcessorPerformance> ProcessorTimes_, PreviousProcessorTimes_;
    std::vector<std::size_t> GroupStarts_;
};

// A GPU adapter or one of its engines as the GPU counter sets name their instances, for example
// luid_0x00000000_0x00015052_phys_0_eng_3. Adapters have engine number zero.
struct TGpuEngineId {
    std::uint32_t LuidHigh, LuidLow, Physical, Engine;
    bool operator==(const TGpuEngineId&) const = default;
};

// Constructed and used exclusively on the hardware thread. No query or device
// handle is shared with the process collector.
class THardwareCollector {
public:
    explicit THardwareCollector(bool ShowSoftwareGpus);
    bool TryCollect(THardwareSample& Sample, const TSnapshotRequest& Request, TRefreshTrace& Trace);

private:
    struct TEngine {
        std::uint32_t Number;
        std::wstring Type;         // as the counters name it, such as VideoDecode
        // The GPU engine column's text for the engine, such as "GPU 0 - Video Decode".
        std::shared_ptr<const std::wstring> Label;
        std::uint64_t RunningTime; // the total of all processes, in 100 ns units
        float Percent;             // of the latest collection, the sum of all processes
    };
    struct TGpu {
        TGpuEngineId Adapter;
        // What DXCore and the device installation tell when the adapter appears.
        UINT VendorId = 0;
        // DXCore's IsHardware. The application does not list an adapter DXCore does not know.
        bool Hardware = false;
        // The adapter supports Direct3D 12 core compute without graphics.
        bool ComputeOnly = false;
        // DXCore classes the adapter as a neural processing unit or a compute accelerator, which
        // the application both names NPU n and counts as NPUs.
        bool Npu = false;
        // DXCore classes the adapter as a media accelerator and as none of the above.
        bool Media = false;
        // The DirectX version is probed on a later collection.
        bool DirectXPending = false;
        std::wstring Manufacturer;
        std::uint64_t DedicatedAdapterMemory = 0, DedicatedSystemMemory = 0;
        // The physical adapters of a linked adapter share a link group, -1 for none. The
        // number counts the shown adapters of the same kind before it in the list.
        std::int32_t LinkGroup = -1;
        std::int32_t Number = -1;
        // Use the same order as the engine list in the snapshot.
        std::vector<TEngine> Engines;
        TGpuSample Sample{};
    };
    struct TProcessor {
        std::uint32_t Group, Number;
        bool Parked;
    };
    void UpdateGpus();
    void AddGpus(std::span<const TGpuEngineId> Adapters);
    void ReadDirectXVersions();
    static void ProbeDirectX(std::span<TGpu* const> Gpus);
    void CollectCounters(THardwareSample& Sample);
    void CollectGpus(THardwareSample& Sample);
    void CollectProcessGpuMemory(THardwareSample& Sample);
    static void ReadGpuDevice(TGpu& Gpu);
    static std::uint64_t DedicatedMemory(const TGpu& Gpu);
    bool Shown(const TGpu& Gpu) const { return Gpu.Hardware || ShowSoftwareGpus_; }
    static void NameGpu(TGpu& Gpu);
    static void ListEngines(TGpu& Gpu);
    static int GpuTemperature(const TGpu& Gpu);

    TPerfQuery Query_;
    const bool ShowSoftwareGpus_;
    // The query of the GPU memory of the processes, which exists while it is requested.
    std::optional<TPerfQuery> ProcessMemoryQuery_;
    // The adapter list: the adapters with GPU Adapter Memory counters, each new one at the end.
    // The resource list shows them in this order.
    std::vector<std::unique_ptr<TGpu>> Gpus_;
    // Whether adapters came or left since the shown ones were last numbered.
    bool GpusChanged_ = false;
    // The next link group, which the application never reuses.
    std::int32_t LinkGroups_ = 0;
    std::size_t Collections_ = 0;
    std::vector<TProcessor> Processors_;
    TDiskCollector Disks_;
    TAdapterCollector Adapters_;
};

} // namespace TaskMambler
