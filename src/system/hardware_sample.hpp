#pragma once
#include "model/snapshot.hpp"
#include <chrono>
#include <span>
#include <unordered_map>

namespace TaskMambler {

// The use a process makes of the GPUs or of the NPUs: the utilization of its busiest engine of
// the types the application counts, 0..1, and that engine's number and label for the engine
// column (TProcessRow::GpuEngine and NpuEngine). As on the Processes page, an engine counts from
// 0.01 percentage points on, so smaller use is zero.
struct TAdapterUse {
    float Utilization = 0;
    // The percent of the busiest engine, at least 0.01 when the process uses one.
    float EnginePercent = 0;
    // The busiest engine's number and label, -1 and null when no engine is used or its GPU
    // is not listed.
    std::int32_t EngineNumber = -1;
    std::shared_ptr<const std::wstring> Engine;
    // The memory of the process on all adapters of the kind in bytes, read only on request.
    std::uint64_t DedicatedMemory = 0, SharedMemory = 0;
};

// The GPU and the NPU use of a process.
struct TProcessGpu {
    TAdapterUse Gpu, Npu;
};

// A single immutable publication. Capture both clocks before querying Windows so
// a slow call cannot make old readings look new or attribute them to a reused PID.
struct THardwareSample {
    std::uint64_t Sequence = 0;
    std::chrono::steady_clock::time_point Started;
    std::int64_t CaptureTime = 0; // UTC FILETIME
    float Utility = 0, CpuGigahertz = 0;
    bool GpuMemory = false;
    std::vector<bool> ProcessorParked;
    std::vector<TDiskSample> Disks;
    std::vector<TAdapterSample> Adapters;
    std::vector<TGpuSample> Gpus;
    std::unordered_map<std::uint32_t, TProcessGpu> GpuByProcessId;
};

// Merge once, before the process rows become immutable. An empty span keeps
// minimized ticks from touching the process list.
void MergeHardware(TSystemSample& System, std::span<TProcessRow> Processes, TProcessRow* Idle,
                   const THardwareSample* Sample, const TSystemSample* Previous,
                   std::uint64_t& LastSequence,
                   std::chrono::steady_clock::time_point Now);

} // namespace TaskMambler
