#include "app/usage.hpp"
#include "model/ui_text.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace TaskMambler {
namespace {

constexpr double Mebibyte = 1 << 20;
// A system total above this percentage marks its resource as contended.
constexpr float ContentionPercent = 95;

// The resource values: zero without a decimal, other values with one, at least 0.1, so any use
// shows. Separator is the text between the number and its unit.
void FormatResource(TShortText& Text, double Value, std::wstring_view Separator, std::wstring_view Unit)
{
    if (Value <= 0)
        Text.Format(L"0{}{}", Separator, Unit);
    else
        Text.Format(L"{:.1Lf}{}{}", std::max(Value, 0.1), Separator, Unit);
}

} // namespace

std::wstring ProcessHint(const TProcessRow& Process, std::span<const TServiceRow> Services)
{
    const auto& Text = *Process.Text;
    std::wstring Hint = Text.ImageName;
    if (!Text.CommandLine.empty()) AppendFormattedUiText(Hint, IDS_PROCESS_HINT_COMMAND, Text.CommandLine);
    if (!Text.ImagePath.empty()) AppendFormattedUiText(Hint, IDS_PROCESS_HINT_PATH, Text.ImagePath);

    // Stopped services have PID zero, the same as the idle process.
    if (!Process.ProcessId) return Hint;
    bool First = true;
    for (const auto& Service : Services) {
        if (Service.ProcessId != Process.ProcessId) continue;
        if (First) Hint += UiText(IDS_PROCESS_HINT_SERVICES);
        First = false;
        Hint += L"\n    ";
        Hint += Service.Name;
        if (!Service.Description.empty() && Service.Description != Service.Name)
            Hint += std::format(L" ({})", Service.Description);
    }
    return Hint;
}

std::wstring_view ServiceStatusText(TServiceStatus Status)
{
    switch (Status) {
    case TServiceStatus::Stopped: return UiText(IDS_STOPPED);
    case TServiceStatus::Starting: return UiText(IDS_STARTING);
    case TServiceStatus::Stopping: return UiText(IDS_STOPPING);
    case TServiceStatus::Running: return UiText(IDS_RUNNING);
    case TServiceStatus::Continuing: return UiText(IDS_CONTINUING);
    case TServiceStatus::Pausing: return UiText(IDS_PAUSING);
    case TServiceStatus::Paused: return UiText(IDS_PAUSED);
    }
    throw std::invalid_argument("Unknown service status.");
}

TProcessUsage ProcessUsage(const TSnapshot& Snapshot, const TMonitorModel& Model, std::size_t Index)
{
    const auto& Process = (*Snapshot.Processes)[Index];
    const auto& Load = Model.ProcessLoads()[Index];
    // The application counts a suspended immersive process as using no memory, as its Memory
    // column's tooltip says.
    const bool MemoryCounted = !(Process.Immersive && Process.Status == TProcessStatus::Suspended);
    return TProcessUsage{Load.Cpu,
                         MemoryCounted ? Process.PrivateWorkingSet : 0,
                         Load.DiskBytesPerSecond,
                         Process.NetworkBytesPerSecond,
                         Process.Gpu * 100,
                         Process.GpuEngine.get(),
                         Process.Npu * 100,
                         Process.NpuEngine.get(),
                         MemoryCounted ? Load.MemoryHeat : 0.0f,
                         Load.DiskHeat,
                         Load.NetworkHeat,
                         Load.Power,
                         Load.PowerTrend,
                         Process.Status,
                         Process.EfficiencyMode};
}

std::wstring_view GpuEngineText(const TProcessUsage& Usage)
{
    return Usage.GpuEngine ? std::wstring_view(*Usage.GpuEngine) : std::wstring_view();
}

std::wstring_view NpuEngineText(const TProcessUsage& Usage)
{
    return Usage.NpuEngine ? std::wstring_view(*Usage.NpuEngine) : std::wstring_view();
}

std::wstring_view IsolationText(TIsolation Isolation)
{
    switch (Isolation) {
    case TIsolation::Unknown:
    case TIsolation::None: return L"";
    case TIsolation::Silo: return UiText(IDS_SILO);
    case TIsolation::AppContainer:
    case TIsolation::AgenticAppContainer: return UiText(IDS_APPCONTAINER);
    }
    throw std::invalid_argument("Unknown isolation.");
}

bool NpuPresent(const TSnapshot& Snapshot)
{
    return std::ranges::any_of(Snapshot.System.Gpus, &TGpuSample::Npu);
}

float TResourceTotals::Of(TResource Resource) const
{
    switch (Resource) {
    case TResource::Cpu: return Cpu;
    case TResource::Memory: return Memory;
    case TResource::Disk: return Disk;
    case TResource::Network: return Network;
    case TResource::Gpu: return Gpu;
    case TResource::Npu: return Npu;
    }
    throw std::invalid_argument("Unknown resource.");
}

TResourceTotals MeasureTotals(const TSnapshot& Snapshot, const TMonitorModel& Model)
{
    const auto& Load = Model.SystemLoad();
    TResourceTotals Totals{Load.Cpu, Load.Memory, Load.Disk, Load.Network, 0, 0, Snapshot.System.HardwareAvailable};
    for (const auto& Gpu : Snapshot.System.Gpus) {
        auto& Total = Gpu.Npu ? Totals.Npu : Totals.Gpu;
        Total = std::max(Total, Gpu.Utilization * 100);
    }
    return Totals;
}

std::optional<TResource> ContendedResource(const TResourceTotals& Totals)
{
    for (const auto Resource : {TResource::Cpu, TResource::Memory, TResource::Disk, TResource::Network})
        if (Totals.Available(Resource) && Totals.Of(Resource) > ContentionPercent) return Resource;
    return std::nullopt;
}

void FormatPercent(TShortText& Text, float Percent)
{
    FormatResource(Text, Percent, L"", L"%");
}

void FormatMemory(TShortText& Text, std::uint64_t Bytes)
{
    FormatResource(Text, static_cast<double>(Bytes) / Mebibyte, L" ", UiText(IDS_MB));
}

void FormatDiskRate(TShortText& Text, float BytesPerSecond)
{
    FormatResource(Text, BytesPerSecond / Mebibyte, L" ", UiText(IDS_MB_S));
}

void FormatNetworkRate(TShortText& Text, float BytesPerSecond)
{
    FormatResource(Text, BytesPerSecond * 8 / Mebibyte, L" ", UiText(IDS_MBPS));
}

void FormatMemoryUse(TShortText& Text, const TProcessUsage& Usage, const TResourceValues& Values)
{
    if (Values.MemoryPercents)
        FormatPercent(Text, Usage.MemoryHeat);
    else
        FormatMemory(Text, Usage.PrivateWorkingSet);
}

void FormatDiskUse(TShortText& Text, const TProcessUsage& Usage, const TResourceValues& Values)
{
    if (Values.DiskPercents)
        FormatPercent(Text, Usage.DiskHeat);
    else
        FormatDiskRate(Text, Usage.DiskBytesPerSecond);
}

void FormatNetworkUse(TShortText& Text, const TProcessUsage& Usage, const TResourceValues& Values)
{
    if (Values.NetworkPercents)
        FormatPercent(Text, Usage.NetworkHeat);
    else
        FormatNetworkRate(Text, Usage.NetworkBytesPerSecond);
}

void FormatTotalPercent(TCellText& Cell, float Percent)
{
    Cell.Text.Format(L"{}%", static_cast<int>(std::floor(std::clamp(Percent, 0.0f, 100.0f) + 0.5f)));
}

int CompareText(std::wstring_view A, std::wstring_view B)
{
    return CompareStringOrdinal(A.data(), static_cast<int>(A.size()), B.data(), static_cast<int>(B.size()), TRUE) -
           CSTR_EQUAL;
}

int CompareNatural(std::wstring_view A, std::wstring_view B)
{
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, SORT_DIGITSASNUMBERS, A.data(), static_cast<int>(A.size()),
                           B.data(), static_cast<int>(B.size()), nullptr, nullptr, 0) -
           CSTR_EQUAL;
}

} // namespace TaskMambler
