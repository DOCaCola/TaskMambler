#include "model/monitor_model.hpp"
#include "model/ui_text.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <format>
#include <numeric>

namespace TaskMambler {
namespace {

// The application writes the first slot of its rolling averages on the first three refreshes and
// advances the slot from the end of the third on.
constexpr std::size_t WarmupRefreshes = 3;
// The application looks for a better fitting scale tier every fifth refresh.
constexpr int ScaleFitRefreshes = 5;
// The web browsers whose processes the application never names after their window, which shows
// the current page.
constexpr std::array<std::wstring_view, 13> BrowserImages{
    L"msedge.exe",   L"MicrosoftEdge.exe", L"MicrosoftEdgeCP.exe", L"chrome.exe", L"firefox.exe",
    L"opera.exe",    L"iexplore.exe",      L"vivaldi.exe",         L"brave.exe",  L"tor.exe",
    L"maxthon.exe",  L"epic.exe",          L"palemoon.exe"};

bool IsBrowser(std::wstring_view ImageName)
{
    return std::ranges::any_of(BrowserImages, [&](std::wstring_view Browser) {
        return std::ranges::equal(ImageName, Browser,
                                  [](wchar_t A, wchar_t B) { return std::towlower(A) == std::towlower(B); });
    });
}

// Keeps one history per device. A device that is new or that changed its position
// starts with an empty history.
template <class TDevice, class TValues>
void RecordDevices(std::vector<TDeviceHistory>& Histories, const std::vector<TDevice>& Devices,
                   std::size_t SeriesCount, TValues Values)
{
    Histories.resize(Devices.size());
    for (std::size_t Index = 0; Index < Devices.size(); ++Index) {
        auto& Entry = Histories[Index];
        if (!Entry.History || Entry.Name != Devices[Index].Name) {
            Entry.Name = Devices[Index].Name;
            Entry.History = std::make_shared<Dcl::TTrendHistory>(SeriesCount, TMonitorModel::HistoryCapacity);
        }
        const auto Samples = Values(Devices[Index]);
        Entry.History->Push(Samples);
    }
}

// The best fitting tier: for every nonzero sample of each series the lowest tier that holds it,
// and the highest of those. A sample above the last tier counts for none.
std::size_t FitTier(const Dcl::TTrendHistory& History, std::span<const TScaleTier> Tiers)
{
    std::size_t Fit = 0;
    for (std::size_t Series = 0; Series < History.SeriesCount(); ++Series)
        for (std::size_t Index = 0; Index < History.Count(); ++Index) {
            const float Sample = History.Sample(Series, Index);
            if (!(Sample > 0)) continue;
            const auto Tier = std::find_if(Tiers.begin(), Tiers.end(),
                                           [Sample](const TScaleTier& Row) { return Sample <= Row.Limit; });
            if (Tier != Tiers.end()) Fit = std::max(Fit, static_cast<std::size_t>(Tier - Tiers.begin()));
        }
    return Fit;
}

void UpdateScales(std::vector<TDeviceHistory>& Histories, std::span<const TScaleTier> Tiers, bool Gradual)
{
    for (auto& Entry : Histories) {
        auto& Scale = Entry.Scale;
        if (Scale.RefreshesToFit == 0) {
            Scale.Target = FitTier(*Entry.History, Tiers);
            Scale.RefreshesToFit = ScaleFitRefreshes;
        }
        --Scale.RefreshesToFit;
        if (!Gradual)
            Scale.Current = Scale.Target;
        else if (Scale.Current < Scale.Target)
            ++Scale.Current;
        else if (Scale.Current > Scale.Target)
            --Scale.Current;
    }
}

// The mean active time of all disks in percent, as the disk load sample.
float DiskLoad(const TSystemSample& System)
{
    if (System.Disks.empty()) return 0;
    const auto Sum = std::accumulate(System.Disks.begin(), System.Disks.end(), 0.0f,
                                     [](float Total, const TDiskSample& Disk) { return Total + Disk.ActiveTime; });
    return 100 * Sum / static_cast<float>(System.Disks.size());
}

// The traffic of all adapters in percent of their combined link speed, as the network load
// sample.
float NetworkLoad(const TSystemSample& System)
{
    float Traffic = 0, Bandwidth = 0;
    for (const auto& Adapter : System.Adapters) {
        Traffic += Adapter.SendBitsPerSecond + Adapter.ReceiveBitsPerSecond;
        Bandwidth += Adapter.LinkBitsPerSecond;
    }
    return Bandwidth > 0 ? std::clamp(100 * Traffic / Bandwidth, 0.0f, 100.0f) : 0;
}

// A value's part of a sum as a fraction, at most one and zero for an empty sum.
float Share(double Value, double Sum)
{
    return Sum > 0 ? static_cast<float>(std::min(1.0, Value / Sum)) : 0;
}

} // namespace

constexpr double Kibibyte = 1024, Mebibyte = Kibibyte * 1024, Gibibyte = Mebibyte * 1024;

// The disk transfer scale table, with its English captions and labels.
const std::array<TScaleTier, 10> DiskTransferTiers{{
    {100 * Kibibyte, UiText(IDS_100_KB_S), L"", 100},
    {500 * Kibibyte, UiText(IDS_500_KB_S), UiText(IDS_450_KB_S), 90},
    {Mebibyte, UiText(IDS_1_MB_S), UiText(IDS_800_KB_S), 80},
    {10 * Mebibyte, UiText(IDS_10_MB_S), UiText(IDS_7_MB_S), 70},
    {100 * Mebibyte, UiText(IDS_100_MB_S), UiText(IDS_60_MB_S), 60},
    {250 * Mebibyte, UiText(IDS_250_MB_S), UiText(IDS_125_MB_S), 50},
    {500 * Mebibyte, UiText(IDS_500_MB_S), UiText(IDS_200_MB_S), 40},
    {Gibibyte, UiText(IDS_1_GB_S), UiText(IDS_300_MB_S), 30},
    {10 * Gibibyte, UiText(IDS_10_GB_S), UiText(IDS_2_GB_S), 20},
    {100 * Gibibyte, UiText(IDS_100_GB_S), UiText(IDS_10_GB_S), 10},
}};

// The network throughput scale table, with its English captions and labels.
const std::array<TScaleTier, 13> NetworkTiers{{
    {100e3, UiText(IDS_100_KBPS), L"", 100},
    {500e3, UiText(IDS_500_KBPS), UiText(IDS_450_KBPS), 90},
    {1e6, UiText(IDS_1_MBPS), UiText(IDS_800_KBPS), 80},
    {5e6, UiText(IDS_5_MBPS), UiText(IDS_3_6_MBPS), 75},
    {11e6, UiText(IDS_11_MBPS), UiText(IDS_7_7_MBPS), 70},
    {26e6, UiText(IDS_26_MBPS), UiText(IDS_17_MBPS), 65},
    {54e6, UiText(IDS_54_MBPS), UiText(IDS_32_MBPS), 60},
    {100e6, UiText(IDS_100_MBPS), UiText(IDS_50_MBPS), 50},
    {250e6, UiText(IDS_250_MBPS), UiText(IDS_113_MBPS), 45},
    {500e6, UiText(IDS_500_MBPS), UiText(IDS_200_MBPS), 40},
    {1e9, UiText(IDS_1_GBPS), UiText(IDS_300_MBPS), 30},
    {10e9, UiText(IDS_10_GBPS), UiText(IDS_2_GBPS), 20},
    {100e9, UiText(IDS_100_GBPS), UiText(IDS_10_GBPS), 10},
}};

float PowerScore(float Cpu, float DiskHeat, float Gpu, std::size_t LogicalProcessors)
{
    return std::clamp(Cpu * static_cast<float>(LogicalProcessors) + 0.1f * DiskHeat + 0.1f * Gpu, 0.0f, 100.0f);
}

float PowerTrendScore(float Cpu, float DiskHeat, float Gpu, double CpuSeconds, std::uint64_t UpTimeSeconds)
{
    const auto CpuTimeRatio = std::floor(CpuSeconds / static_cast<double>(UpTimeSeconds));
    return std::clamp(Cpu + 0.1f * DiskHeat + 0.1f * Gpu + static_cast<float>(CpuTimeRatio), 0.0f, 100.0f);
}

// A score on a category's lower bound belongs to that category.
TPowerUsage PowerCategory(float Score)
{
    if (Score < 10) return TPowerUsage::VeryLow;
    if (Score < 30) return TPowerUsage::Low;
    if (Score < 60) return TPowerUsage::Moderate;
    if (Score < 90) return TPowerUsage::High;
    return TPowerUsage::VeryHigh;
}

TMonitorModel::TMonitorModel()
    : Latest_(std::make_shared<const TSnapshot>(TSnapshot{
          .Sequence = 0,
          .System = {},
          .ProcessesRead = false,
          .Processes = std::make_shared<const std::vector<TProcessRow>>(),
          .IdleProcess = std::nullopt,
          .Windows = std::make_shared<const std::vector<TWindowRow>>(),
          .Services = std::make_shared<const std::vector<TServiceRow>>(),
          .Startup = std::make_shared<const std::vector<TStartupRow>>(),
          .Users = std::make_shared<const std::vector<TUserRow>>(),
          .AppHistory = std::make_shared<const std::vector<TAppHistoryRow>>(),
          .AppHistoryBegin = 0,
      })),
      Cpu_(std::make_shared<Dcl::TTrendHistory>(2, HistoryCapacity)),
      Memory_(std::make_shared<Dcl::TTrendHistory>(1, HistoryCapacity))
{
}

void TMonitorModel::Absorb(std::shared_ptr<const TSnapshot> Snapshot, bool GradualScale,
                           TProcessChanges::TClock::time_point Completed)
{
    const bool ResumingProcesses = !Latest_->ProcessesRead;
    Latest_ = std::move(Snapshot);
    const auto& System = Latest_->System;
    const std::array CpuSample{System.Cpu * 100, System.CpuKernel * 100};
    Cpu_->Push(CpuSample);
    const auto MemoryPercent =
        static_cast<float>(static_cast<double>(UsedMemory(System.Memory)) * 100 / static_cast<double>(System.Memory.Total));
    const std::array MemorySample{MemoryPercent};
    Memory_->Push(MemorySample);
    const bool NetworkSampled = System.NetworkSampled;
    Load_ = TSystemLoad{CpuLoad_.Push(ShortWindow_, System.Cpu * 100), MemoryLoad_.Push(ShortWindow_, MemoryPercent),
                        System.HardwareSampled ? DiskLoad_.Push(DiskWindow_, DiskLoad(System)) : Load_.Disk,
                        System.HardwareSampled ? NetworkLoad_.Push(AdapterWindow_, NetworkLoad(System)) : Load_.Network};
    if (Latest_->ProcessesRead) {
        AverageProcesses(MemoryPercent);
        NameProcessesAfterWindows();
        Changes_.Observe(Latest_->Processes, PreviousProcessesByKey_, ProcessesByKey_, Completed, ResumingProcesses);
        ProcessTree_.Build(*Latest_);
        KeepEngines(GpuEngines_, &TProcessRow::Gpu, &TProcessRow::GpuEngineNumber, &TProcessRow::GpuEngine);
        KeepEngines(NpuEngines_, &TProcessRow::Npu, &TProcessRow::NpuEngineNumber, &TProcessRow::NpuEngine);
    }
    if (++Refreshes_ >= WarmupRefreshes) {
        ShortWindow_.Advance();
        LongWindow_.Advance();
        if (NetworkSampled) NetworkWindow_.Advance();
        if (System.HardwareSampled) {
            DiskWindow_.Advance();
            AdapterWindow_.Advance();
        }
    }

    if (Processors_.size() != System.ProcessorLoads.size()) {
        Processors_.clear();
        for (std::size_t Index = 0; Index < System.ProcessorLoads.size(); ++Index)
            Processors_.push_back(std::make_shared<Dcl::TTrendHistory>(2, HistoryCapacity));
    }
    for (std::size_t Index = 0; Index < Processors_.size(); ++Index) {
        const std::array ProcessorSample{System.ProcessorLoads[Index] * 100, System.ProcessorKernelLoads[Index] * 100};
        Processors_[Index]->Push(ProcessorSample);
    }

    if (!System.HardwareSampled) return;
    RecordDevices(Disks_, System.Disks, 1, [](const TDiskSample& Disk) { return std::array{Disk.ActiveTime * 100}; });
    RecordDevices(DiskTransfers_, System.Disks, 2, [](const TDiskSample& Disk) {
        return std::array{Disk.ReadBytesPerSecond, Disk.WriteBytesPerSecond};
    });
    RecordDevices(Adapters_, System.Adapters, 2, [](const TAdapterSample& Adapter) {
        return std::array{Adapter.ReceiveBitsPerSecond, Adapter.SendBitsPerSecond};
    });
    RecordGpus(System.Gpus);
    UpdateScales(DiskTransfers_, DiskTransferTiers, GradualScale);
    UpdateScales(Adapters_, NetworkTiers, GradualScale);
}

void TKeptGpuEngine::Update(const TProcessRow* Busiest, std::int32_t TProcessRow::*EngineNumber,
                            std::shared_ptr<const std::wstring> TProcessRow::*EngineLabel)
{
    if (Busiest)
        *this = {Busiest->*EngineNumber, Busiest->*EngineLabel};
    else if (Number != 0)
        *this = {0, nullptr};
}

// An aggregated entry takes the engine of its first busiest process, with no label when that
// engine's GPU is not listed. A session takes the engine of its busiest process that names one.
// The NPU engines follow the same rules.
void TMonitorModel::KeepEngines(TKeptEngines& Kept, float TProcessRow::*Use, std::int32_t TProcessRow::*EngineNumber,
                                std::shared_ptr<const std::wstring> TProcessRow::*EngineLabel)
{
    const auto& Processes = *Latest_->Processes;
    const auto& Entries = ProcessTree_.Entries();
    std::erase_if(Kept.Apps, [this, &Entries](const auto& Item) {
        const auto Process = ProcessTree_.FindProcessKey(Item.first);
        if (!Process) return true;
        const auto& Entry = Entries[ProcessTree_.EntryOf(*Process)];
        return Entry.Root != *Process || !Aggregated(*Latest_, Entry);
    });
    Kept.Entries.assign(Entries.size(), nullptr);
    for (std::size_t Index = 0; Index < Entries.size(); ++Index) {
        const auto& Entry = Entries[Index];
        if (!Aggregated(*Latest_, Entry)) continue;
        const TProcessRow* Busiest = nullptr;
        for (const auto Member : ProcessTree_.Members(Entry))
            if (Processes[Member].*Use > (Busiest ? Busiest->*Use : 0.0f)) Busiest = &Processes[Member];
        auto& App = Kept.Apps[Processes[Entry.Root].Key];
        App.Update(Busiest, EngineNumber, EngineLabel);
        Kept.Entries[Index] = App.Label;
    }

    const auto& Users = *Latest_->Users;
    std::erase_if(Kept.Sessions, [&Users](const auto& Item) {
        return std::ranges::find(Users, Item.first, &TUserRow::SessionId) == Users.end();
    });
    for (const auto& User : Users) {
        const TProcessRow* Busiest = nullptr;
        for (const auto& Process : Processes)
            if (Process.ProcessId != 0 && Process.SessionId == User.SessionId && Process.*EngineLabel &&
                Process.*Use > (Busiest ? Busiest->*Use : 0.0f))
                Busiest = &Process;
        Kept.Sessions[User.SessionId].Update(Busiest, EngineNumber, EngineLabel);
    }
}

// Keeps the histories of each GPU by its adapter, so a GPU keeps them when its number changes and
// the adapter that replaces it after a device restart starts new ones. When the engine list
// changed, engines that stay keep their histories and new ones start empty.
void TMonitorModel::RecordGpus(const std::vector<TGpuSample>& Gpus)
{
    const auto NewHistory = [] { return std::make_shared<Dcl::TTrendHistory>(1, HistoryCapacity); };
    const auto Push = [](Dcl::TTrendHistory& History, float Percent) { History.Push(std::array{Percent}); };
    const auto MemoryPercent = [](std::uint64_t Used, std::uint64_t Total) {
        return Total == 0 ? 0.0f : std::min(100.0f, static_cast<float>(100.0 * static_cast<double>(Used) / static_cast<double>(Total)));
    };
    std::vector<TGpuHistory> Histories;
    for (const auto& Gpu : Gpus) {
        const auto Kept = std::ranges::find(Gpus_, Gpu.Identity, &TGpuHistory::Identity);
        auto& Entry = Histories.emplace_back(Kept != Gpus_.end() ? std::move(*Kept)
                                                                 : TGpuHistory{Gpu.Identity, NewHistory(), NewHistory(),
                                                                               NewHistory(), nullptr, {}});
        Push(*Entry.Utilization, Gpu.Utilization * 100);
        Push(*Entry.DedicatedMemory, MemoryPercent(Gpu.DedicatedUsed, Gpu.DedicatedTotal));
        Push(*Entry.SharedMemory, MemoryPercent(Gpu.SharedUsed, Gpu.SharedTotal));
        if (Entry.EngineList != Gpu.Engines) {
            const auto Previous = [&](std::uint32_t Number) {
                if (Entry.EngineList)
                    for (std::size_t Old = 0; Old < Entry.EngineList->size(); ++Old)
                        if ((*Entry.EngineList)[Old].Number == Number) return Entry.Engines[Old];
                return NewHistory();
            };
            std::vector<std::shared_ptr<Dcl::TTrendHistory>> Engines;
            for (const auto& Engine : *Gpu.Engines) Engines.push_back(Previous(Engine.Number));
            Entry.EngineList = Gpu.Engines;
            Entry.Engines = std::move(Engines);
        }
        for (std::size_t Engine = 0; Engine < Entry.Engines.size(); ++Engine)
            Push(*Entry.Engines[Engine], Gpu.EngineUtilization[Engine] * 100);
    }
    Gpus_ = std::move(Histories);
}

// The process heat inputs: memory is the process's share of all private working sets scaled by
// the current memory load, network its share of all traffic scaled by the averaged network load,
// both averaged afterwards. Network keeps its average while the source delivers no new network
// data. Disk averages the share of all transfers first and scales it by the averaged disk load.
// Processes that are gone lose their averages. A suspended process uses no power and keeps its
// last trend.
void TMonitorModel::AverageProcesses(float MemoryPercent)
{
    const auto& System = Latest_->System;
    const auto& Processes = *Latest_->Processes;
    double PrivateWorkingSetSum = 0, DiskSum = 0, NetworkSum = 0;
    for (const auto& Process : Processes) {
        PrivateWorkingSetSum += static_cast<double>(Process.PrivateWorkingSet);
        DiskSum += Process.DiskBytesPerSecond;
        NetworkSum += Process.NetworkBytesPerSecond;
    }
    decltype(ProcessAverages_) Averages;
    ProcessLoads_.clear();
    for (const auto& Process : Processes) {
        if (auto Previous = ProcessAverages_.extract(Process.Key)) Averages.insert(std::move(Previous));
        auto& Average = Averages[Process.Key];
        const float MemorySample =
            Share(static_cast<double>(Process.PrivateWorkingSet), PrivateWorkingSetSum) * MemoryPercent;
        const float NetworkSample = Share(Process.NetworkBytesPerSecond, NetworkSum) * Load_.Network;
        auto& Load = ProcessLoads_.emplace_back(TProcessLoad{
            .Cpu = std::min(100.0f, Average.Cpu.Push(ShortWindow_, Process.Cpu * 100)),
            .MemoryHeat = Average.Memory.Push(ShortWindow_, MemorySample),
            .DiskHeat = Average.DiskShare.Push(LongWindow_, Share(Process.DiskBytesPerSecond, DiskSum)) * Load_.Disk,
            .NetworkHeat = System.NetworkSampled ? Average.Network.Push(NetworkWindow_, NetworkSample)
                                                 : Average.Network.Average(NetworkWindow_),
            .DiskBytesPerSecond = Average.DiskBytes.Push(LongWindow_, Process.DiskBytesPerSecond),
            .Power = TPowerUsage::VeryLow,
            .PowerTrend = TPowerUsage::VeryLow,
        });
        const bool Suspended = Process.Status == TProcessStatus::Suspended;
        const float Gpu = Process.Gpu * 100;
        if (!Suspended)
            Average.TrendScore =
                PowerTrendScore(Load.Cpu, Load.DiskHeat, Gpu, Process.CpuSeconds, System.UpTimeSeconds);
        Load.Power = Suspended ? TPowerUsage::VeryLow
                               : PowerCategory(PowerScore(Load.Cpu, Load.DiskHeat, Gpu, System.ProcessorLoads.size()));
        Load.PowerTrend = PowerCategory(Average.TrendScore);
    }
    ProcessAverages_ = std::move(Averages);
}

// The application renames a process of an app tree after its window when the process has exactly
// one window and that window's caption is new to it. The process must have been in the previous
// snapshot, so the windows of the first snapshot and the windows a process has when it first
// appears name nothing. Web browsers, Explorer and Windows Error Reporting keep their names. The
// caption takes the mark of 32-bit processes and stays when the window closes or the process gets
// more windows.
void TMonitorModel::NameProcessesAfterWindows()
{
    const auto& Processes = *Latest_->Processes;
    const auto& Windows = *Latest_->Windows;
    constexpr auto KeyOf = &std::pair<std::uint64_t, std::size_t>::first;
    std::swap(PreviousProcessesByKey_, ProcessesByKey_);
    ProcessesByKey_.clear();
    for (std::size_t Index = 0; Index < Processes.size(); ++Index) ProcessesByKey_.emplace_back(Processes[Index].Key, Index);
    std::ranges::sort(ProcessesByKey_);
    const auto ProcessIndex = [this, KeyOf](std::uint64_t Key) {
        return std::ranges::lower_bound(ProcessesByKey_, Key, {}, KeyOf)->second;
    };
    WindowsByProcess_.clear();
    for (std::size_t Index = 0; Index < Windows.size(); ++Index) WindowsByProcess_.emplace_back(Windows[Index].ProcessKey, Index);
    std::ranges::sort(WindowsByProcess_);

    NextWindowCaptions_.clear();
    for (std::size_t Index = 0; Index < WindowsByProcess_.size(); ++Index) {
        const auto& Window = Windows[WindowsByProcess_[Index].second];
        const auto Hash = std::hash<std::wstring>{}(Window.Title);
        NextWindowCaptions_.emplace(Window.Key, Hash);
        const bool SharesProcess = (Index > 0 && WindowsByProcess_[Index - 1].first == Window.ProcessKey) ||
                                   (Index + 1 < WindowsByProcess_.size() && WindowsByProcess_[Index + 1].first == Window.ProcessKey);
        const auto Previous = WindowCaptions_.find(Window.Key);
        if (SharesProcess || (Previous != WindowCaptions_.end() && Previous->second == Hash) ||
            !std::ranges::binary_search(PreviousProcessesByKey_, Window.ProcessKey, {}, KeyOf))
            continue;
        const auto& Process = Processes[ProcessIndex(Window.ProcessKey)];
        if (!Process.Groupable || IsBrowser(Process.Text->ImageName)) continue;
        Captions_[Process.Key] = Is32Bit(Process) ? FormatUiText(IDS_NAME_32_BIT, Window.Title) : Window.Title;
    }
    std::swap(WindowCaptions_, NextWindowCaptions_);

    std::erase_if(Captions_, [this, KeyOf](const auto& Caption) {
        return !std::ranges::binary_search(ProcessesByKey_, Caption.first, {}, KeyOf);
    });
    ProcessCaptions_.assign(Processes.size(), {});
    for (const auto& [Key, Caption] : Captions_) ProcessCaptions_[ProcessIndex(Key)] = Caption;
}

} // namespace TaskMambler
