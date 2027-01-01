#pragma once
#include "controls/resource_table.hpp"
#include "model/monitor_model.hpp"
#include "model/settings.hpp"
#include "model/snapshot.hpp"
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace TaskMambler {

// The Details name hint uses the same snapshot as the row, including hidden fields.
std::wstring ProcessHint(const TProcessRow& Process, std::span<const TServiceRow> Services);

// The resource use of a process as the tables show it. CPU, GPU and the heat values are in
// percent.
struct TProcessUsage {
    float Cpu;                       // averaged
    std::uint64_t PrivateWorkingSet; // current
    float DiskBytesPerSecond;        // averaged
    float NetworkBytesPerSecond;     // current
    float Gpu;                       // current
    // The GPU engine column's text, null when blank. Points into the snapshot.
    const std::wstring* GpuEngine;
    float Npu;                       // current
    // The NPU engine column's text, null when blank.
    const std::wstring* NpuEngine;
    float MemoryHeat, DiskHeat, NetworkHeat;
    TPowerUsage Power, PowerTrend;
    // The status the Status column sorts by. An app row is Not responding or Running, based on
    // its root process.
    TProcessStatus Status;
    // Whether the process, or for an app row one of its processes, runs in Efficiency mode.
    bool EfficiencyMode;
};

// The use of the snapshot process with the given index.
TProcessUsage ProcessUsage(const TSnapshot& Snapshot, const TMonitorModel& Model, std::size_t Process);

// The GPU engine column's text of a resource use.
std::wstring_view GpuEngineText(const TProcessUsage& Usage);
std::wstring_view NpuEngineText(const TProcessUsage& Usage);

// The Isolation column text, blank for an ordinary process and for one whose token cannot be
// read.
std::wstring_view IsolationText(TIsolation Isolation);

// Whether the system has an NPU. Without one, the application hides the NPU columns from its
// column menus.
bool NpuPresent(const TSnapshot& Snapshot);

// The names of the service states.
std::wstring_view ServiceStatusText(TServiceStatus Status);

// The resources whose system totals the Processes and Users pages show above their columns.
enum class TResource { Cpu, Memory, Disk, Network, Gpu, Npu };

// The system totals in percent, before rounding: the model's averaged load and the busiest
// GPU's and NPU's current utilization.
struct TResourceTotals {
    float Cpu, Memory, Disk, Network, Gpu, Npu;
    bool HardwareAvailable = true;
    bool Available(TResource Resource) const
    {
        return HardwareAvailable || Resource == TResource::Cpu || Resource == TResource::Memory;
    }
    float Of(TResource Resource) const;
};

TResourceTotals MeasureTotals(const TSnapshot& Snapshot, const TMonitorModel& Model);

// One resource at most is contended: the first of CPU, memory, disk and network whose system
// total exceeds 95%. GPU and NPU never are.
std::optional<TResource> ContendedResource(const TResourceTotals& Totals);

// The resource values: zero as "0", other values with one decimal and at least 0.1, in the user's
// locale.
void FormatPercent(TShortText& Text, float Percent);
// The megabytes and megabits are binary.
void FormatMemory(TShortText& Text, std::uint64_t Bytes);
void FormatDiskRate(TShortText& Text, float BytesPerSecond);
void FormatNetworkRate(TShortText& Text, float BytesPerSecond);
// The Memory, Disk and Network cells of the Processes and Users pages: the value, or the
// percentage that the heat map shows when Resource values chooses percents.
void FormatMemoryUse(TShortText& Text, const TProcessUsage& Usage, const TResourceValues& Values);
void FormatDiskUse(TShortText& Text, const TProcessUsage& Usage, const TResourceValues& Values);
void FormatNetworkUse(TShortText& Text, const TProcessUsage& Usage, const TResourceValues& Values);
// A system total as a whole percentage, with halves rounded up.
void FormatTotalPercent(TCellText& Cell, float Percent);

template <class T>
int Compare(const T& A, const T& B)
{
    return (B < A) - (A < B);
}

// Ordinal comparison that ignores case.
int CompareText(std::wstring_view A, std::wstring_view B);
// The linguistic comparison of names and labels, with digits compared as numbers.
int CompareNatural(std::wstring_view A, std::wstring_view B);

} // namespace TaskMambler
