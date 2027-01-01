#include "system/hardware_sample.hpp"
#include <algorithm>

namespace TaskMambler {

void MergeHardware(TSystemSample& System, std::span<TProcessRow> Processes, TProcessRow* Idle,
                   const THardwareSample* Sample, const TSystemSample* Previous,
                   std::uint64_t& LastSequence,
                   std::chrono::steady_clock::time_point Now)
{
    // Allow one full Low-speed interval (4 seconds) plus scheduling slack.
    const bool Available = Sample && Now - Sample->Started <= std::chrono::seconds(5);
    System.HardwareAvailable = Available;
    System.HardwareSampled = Available && Sample->Sequence != LastSequence;
    if (Available) {
        LastSequence = Sample->Sequence;
        System.Disks = Sample->Disks;
        System.Adapters = Sample->Adapters;
        System.Gpus = Sample->Gpus;
        System.CpuGigahertz = Sample->CpuGigahertz;
        if (Sample->ProcessorParked.size() == System.ProcessorLoads.size())
            System.ProcessorParked = Sample->ProcessorParked;
    } else if (Previous) {
        // Keep the topology paired with the last graph samples. A late publication
        // may already describe different devices, for which there is no history.
        System.Disks = Previous->Disks;
        System.Adapters = Previous->Adapters;
        System.Gpus = Previous->Gpus;
    }
    System.ProcessorParked.resize(System.ProcessorLoads.size());

    const float Utility = Available ? Sample->Utility : 0;
    if (Idle) {
        Idle->UtilityAvailable = Available;
        Idle->CpuUtility = Available ? std::max(0.0f, 1.0f - Utility) : 0;
        Idle->AdapterAvailable = Available;
        Idle->AdapterMemoryAvailable = Available && Sample->GpuMemory;
    }
    for (auto& Process : Processes) {
        Process.UtilityAvailable = Available;
        Process.CpuUtility *= Utility;
        // PerfLib labels engines by PID only. A newer process cannot own the
        // counters of an earlier process that happened to have the same PID.
        Process.AdapterAvailable = Available && Process.CreateTime <= Sample->CaptureTime;
        Process.AdapterMemoryAvailable = Process.AdapterAvailable && Sample->GpuMemory;
        if (!Process.AdapterAvailable) continue;
        const auto Found = Sample->GpuByProcessId.find(Process.ProcessId);
        if (Found == Sample->GpuByProcessId.end()) continue;
        const auto& Use = Found->second;
        Process.Gpu = Use.Gpu.Utilization;
        Process.GpuEngine = Use.Gpu.Engine;
        Process.GpuEngineNumber = Use.Gpu.EngineNumber;
        Process.DedicatedGpuMemory = Use.Gpu.DedicatedMemory;
        Process.SharedGpuMemory = Use.Gpu.SharedMemory;
        Process.Npu = Use.Npu.Utilization;
        Process.NpuEngine = Use.Npu.Engine;
        Process.NpuEngineNumber = Use.Npu.EngineNumber;
        Process.DedicatedNpuMemory = Use.Npu.DedicatedMemory;
        Process.SharedNpuMemory = Use.Npu.SharedMemory;
    }
}

} // namespace TaskMambler
