#include "sample/sample_system.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <format>
#include <stdexcept>
#include <utility>

namespace TaskMambler {
namespace {

constexpr std::uint64_t Gibibyte = 1ull << 30;
constexpr std::uint64_t Mebibyte = 1ull << 20;
constexpr std::uint64_t TotalMemory = 16 * Gibibyte;
constexpr std::uint32_t SystemProcessId = 4;
constexpr std::uint32_t ActiveSession = 1, DisconnectedSession = 2;
constexpr std::wstring_view ActiveUser = L"Alex", DisconnectedUser = L"Sam";
constexpr std::wstring_view SamplePublisher = L"Task Mambler Sample Software";
constexpr std::wstring_view WindowsPublisher = L"Microsoft Corporation";

// Windows' own images lie in the system directory and the sample programs in a directory
// of their own. Images without a file name extension, such as Registry, have no file.
std::wstring SampleImagePath(std::wstring_view ImageName, std::wstring_view Publisher)
{
    if (!ImageName.ends_with(L".exe")) return {};
    if (Publisher == WindowsPublisher) return std::format(L"C:\\Windows\\System32\\{}", ImageName);
    return std::format(L"C:\\Program Files\\Sample\\{}", ImageName);
}

// The sample's processes use the 3D engine, number 0, of its one GPU. Use below 0.01 percentage
// points counts as none.
void SetSampleGpu(TProcessRow& Row, float Gpu)
{
    static const std::shared_ptr<const std::wstring> Engine = std::make_shared<const std::wstring>(L"GPU 0 - 3D");
    const bool UsesEngine = Gpu >= 0.0001f;
    Row.Gpu = UsesEngine ? Gpu : 0.0f;
    Row.GpuEngine = UsesEngine ? Engine : nullptr;
    Row.GpuEngineNumber = UsesEngine ? 0 : -1;
}

struct TCoreProcess {
    std::wstring_view Name, ImageName, UserName;
};
constexpr std::array CoreProcesses{
    TCoreProcess{L"Registry", L"Registry", L"SYSTEM"},
    TCoreProcess{L"Windows Session Manager", L"smss.exe", L"SYSTEM"},
    TCoreProcess{L"Client Server Runtime Process", L"csrss.exe", L"SYSTEM"},
    TCoreProcess{L"Windows Start-Up Application", L"wininit.exe", L"SYSTEM"},
    TCoreProcess{L"Windows Logon Application", L"winlogon.exe", L"SYSTEM"},
    TCoreProcess{L"Services and Controller app", L"services.exe", L"SYSTEM"},
    TCoreProcess{L"Local Security Authority Process", L"lsass.exe", L"SYSTEM"},
    TCoreProcess{L"Desktop Window Manager", L"dwm.exe", L"DWM-1"},
    TCoreProcess{L"Console Window Host", L"conhost.exe", L"Alex"},
};

constexpr auto ServiceHostGroups = std::to_array<std::wstring_view>({
    L"Local Service", L"Local System", L"Network Service", L"DCOM Server Process Launcher",
    L"Remote Procedure Call", L"Windows Event Log", L"Diagnostic Policy Service", L"Windows Audio",
    L"Windows Update", L"Connected Devices Platform Service", L"State Repository Service", L"Task Scheduler",
    L"Windows Push Notifications System Service", L"User Manager", L"Themes", L"Network List Service",
    L"Time Broker", L"Clipboard User Service", L"Workstation", L"Cryptographic Services"});
constexpr auto ServiceAccounts = std::to_array<std::wstring_view>({L"SYSTEM", L"LOCAL SERVICE", L"NETWORK SERVICE"});

constexpr auto BackgroundNames = std::to_array<std::wstring_view>({
    L"Runtime Broker", L"Search Indexer", L"Cloud Sync", L"Update Assistant",
    L"Settings Sync Host", L"Font Cache Host", L"Display Driver Helper", L"Bluetooth Support Agent",
    L"Touch Keyboard Host", L"Backup Agent", L"Clipboard Monitor", L"Network Indicator", L"Battery Monitor",
    L"Calendar Sync", L"Mail Sync", L"Photo Importer", L"Speech Runtime", L"Shell Experience Host",
    L"Start Menu Host", L"Widgets Host", L"Phone Companion Helper", L"Printer Monitor", L"Audio Helper",
    L"Licensing Service Helper"});

struct TServiceSpec {
    std::wstring_view Name, Description, Group;
};
constexpr std::array ServiceSpecs{
    TServiceSpec{L"AudioSrv", L"Windows Audio", L"LocalServiceNetworkRestricted"},
    TServiceSpec{L"BFE", L"Base Filtering Engine", L"LocalServiceNoNetworkFirewall"},
    TServiceSpec{L"BITS", L"Background Intelligent Transfer Service", L"netsvcs"},
    TServiceSpec{L"CryptSvc", L"Cryptographic Services", L"NetworkService"},
    TServiceSpec{L"DcomLaunch", L"DCOM Server Process Launcher", L"DcomLaunch"},
    TServiceSpec{L"Dhcp", L"DHCP Client", L"LocalServiceNetworkRestricted"},
    TServiceSpec{L"Dnscache", L"DNS Client", L"NetworkService"},
    TServiceSpec{L"EventLog", L"Windows Event Log", L"LocalServiceNetworkRestricted"},
    TServiceSpec{L"FontCache", L"Windows Font Cache Service", L"LocalService"},
    TServiceSpec{L"LanmanWorkstation", L"Workstation", L"NetworkService"},
    TServiceSpec{L"nsi", L"Network Store Interface Service", L"LocalService"},
    TServiceSpec{L"Power", L"Power", L"DcomLaunch"},
    TServiceSpec{L"ProfSvc", L"User Profile Service", L"netsvcs"},
    TServiceSpec{L"RpcSs", L"Remote Procedure Call (RPC)", L"rpcss"},
    TServiceSpec{L"Schedule", L"Task Scheduler", L"netsvcs"},
    TServiceSpec{L"Spooler", L"Print Spooler", L""},
    TServiceSpec{L"StateRepository", L"State Repository Service", L"appmodel"},
    TServiceSpec{L"Themes", L"Themes", L"netsvcs"},
    TServiceSpec{L"UserManager", L"User Manager", L"netsvcs"},
    TServiceSpec{L"W32Time", L"Windows Time", L"LocalService"},
    TServiceSpec{L"WSearch", L"Windows Search", L""},
    TServiceSpec{L"wuauserv", L"Windows Update", L"netsvcs"},
    TServiceSpec{L"WpnService", L"Windows Push Notifications System Service", L"netsvcs"},
    TServiceSpec{L"Wcmsvc", L"Windows Connection Manager", L"LocalServiceNetworkRestricted"},
};

struct TStartupSpec {
    std::wstring_view Name, Publisher;
    bool Enabled;
    TStartupImpact Impact;
};
constexpr std::array StartupSpecs{
    TStartupSpec{L"Cloud Sync", SamplePublisher, true, TStartupImpact::High},
    TStartupSpec{L"Chat", SamplePublisher, true, TStartupImpact::Medium},
    TStartupSpec{L"Audio Helper", SamplePublisher, true, TStartupImpact::Low},
    TStartupSpec{L"Update Assistant", SamplePublisher, true, TStartupImpact::Low},
    TStartupSpec{L"Backup Agent", SamplePublisher, false, TStartupImpact::None},
    TStartupSpec{L"Music Player", SamplePublisher, false, TStartupImpact::None},
    TStartupSpec{L"Phone Companion", SamplePublisher, true, TStartupImpact::Medium},
    TStartupSpec{L"Printer Monitor", SamplePublisher, true, TStartupImpact::NotMeasured},
    TStartupSpec{L"Security Notification Icon", WindowsPublisher, true, TStartupImpact::Low},
    TStartupSpec{L"Touch Keyboard", WindowsPublisher, false, TStartupImpact::None},
    TStartupSpec{L"Game Overlay", SamplePublisher, false, TStartupImpact::None},
    TStartupSpec{L"Display Driver Tray", SamplePublisher, true, TStartupImpact::Low},
};

constexpr auto HistoryOnlyApps = std::to_array<std::wstring_view>({
    L"Calculator", L"Camera", L"Maps", L"Weather", L"News", L"Alarms & Clock",
    L"Voice Recorder", L"Sticky Notes", L"Store", L"Video Editor", L"Sketch Pad", L"Podcasts"});

float Approach(float Current, float Target, float Rate)
{
    return Current + (Target - Current) * Rate;
}

} // namespace

TSampleSystem::TSampleSystem(const TSampleOptions& Options)
    : Random_(Options.Seed), LogicalProcessors_(Options.LogicalProcessors)
{
    if (Options.ProcessCount < MinimumProcessCount || Options.ProcessCount > MaximumProcessCount)
        throw std::out_of_range(std::format("The sample process count must be between {} and {}.",
                                            MinimumProcessCount, MaximumProcessCount));
    if (Options.LogicalProcessors == 0 || Options.LogicalProcessors > 64)
        throw std::out_of_range("The sample needs 1 to 64 logical processors.");
    Users_ = {{ActiveSession, std::wstring(ActiveUser), TSessionStatus::Active, L"", L"", L"", L"Console"},
              {DisconnectedSession, std::wstring(DisconnectedUser), TSessionStatus::Disconnected}};
    ProcessorBias_.assign(LogicalProcessors_, 1.0f);
    UsedProcessIds_.insert(SystemProcessId);
    PopulateProcesses(Options.ProcessCount);
    PopulateServices(Options.ServiceCount);
    PopulateStartupAndHistory();
}

double TSampleSystem::Uniform()
{
    return static_cast<double>(Random_() >> 11) * 0x1.0p-53;
}

double TSampleSystem::Range(double Minimum, double Maximum)
{
    return Minimum + (Maximum - Minimum) * Uniform();
}

bool TSampleSystem::Chance(double Probability)
{
    return Uniform() < Probability;
}

TSampleSystem::TActivity TSampleSystem::RandomActivity()
{
    const double Value = Uniform();
    if (Value < 0.70) return TActivity::Idle;
    if (Value < 0.95) return TActivity::Light;
    return TActivity::Busy;
}

std::uint32_t TSampleSystem::NewProcessId()
{
    for (;;) {
        const auto Candidate = static_cast<std::uint32_t>(Range(2, 12000)) * 4;
        if (UsedProcessIds_.insert(Candidate).second) return Candidate;
    }
}

TSampleSystem::TSampleProcess& TSampleSystem::AddProcess(const TProcessSpec& Spec, std::uint32_t ProcessId)
{
    const auto WorkingSet = static_cast<std::uint64_t>(std::exp(Range(std::log(0.5e6), std::log(150e6))));
    TSampleProcess Process{};
    Process.Row = TProcessRow{
        .Key = (static_cast<std::uint64_t>(NextStamp_++) << 32) | ProcessId,
        .ProcessId = ProcessId,
        .ParentProcessId = Spec.ParentProcessId,
        .SessionId = Spec.SessionId,
        .Group = Spec.Group,
        .Text = std::make_shared<const TProcessText>(TProcessText{
            .Name = std::wstring(Spec.Name),
            .ImageName = std::wstring(Spec.ImageName),
            .Publisher = std::wstring(Spec.Publisher),
            .UserName = std::wstring(Spec.UserName),
            .CommandLine = std::format(L"\"{}\"", SampleImagePath(Spec.ImageName, Spec.Publisher)),
            .ImagePath = SampleImagePath(Spec.ImageName, Spec.Publisher),
            .Description = std::wstring(Spec.Name),
        }),
        .Cpu = 0,
        .CpuUtility = 0,
        .PrivateBytes = WorkingSet * 5 / 4,
        .WorkingSet = WorkingSet,
        .PrivateWorkingSet = WorkingSet * 3 / 5,
        .DiskBytesPerSecond = 0,
        .NetworkBytesPerSecond = 0,
        .Gpu = 0,
        .CpuSeconds = 0,
        .Status = TProcessStatus::Running,
        .Priority = TPriorityClass::Normal,
        .AffinityMask = LogicalProcessors_ == 64 ? ~0ull : (1ull << LogicalProcessors_) - 1,
        .ThreadCount = static_cast<std::uint32_t>(Range(2, 60)),
        .HandleCount = static_cast<std::uint32_t>(Range(60, 1500)),
        .DataExecutionPrevention = true,
        .StackProtection = TStackProtection::Disabled,
        .ExtendedFlowGuard = TExtendedFlowGuard::Disabled,
        .UserObjects = Spec.Group == TProcessGroup::App ? static_cast<std::uint32_t>(Range(20, 400)) : 0,
        .GdiObjects = Spec.Group == TProcessGroup::App ? static_cast<std::uint32_t>(Range(10, 600)) : 0,
        .UacVirtualization = Spec.UserName == ActiveUser ? TUacVirtualization::Disabled : TUacVirtualization::NotAllowed,
        .DpiAwareness = Spec.Group == TProcessGroup::App          ? TDpiAwareness::PerMonitorV2
                        : Spec.Group == TProcessGroup::Background ? TDpiAwareness::System
                                                                  : TDpiAwareness::Unavailable,
        .EnterpriseContext = L"N/A",
        .DedicatedGpuMemory = Spec.UsesGpu ? static_cast<std::uint64_t>(Range(1e6, 200e6)) : 0,
        .SharedGpuMemory = Spec.UsesGpu ? static_cast<std::uint64_t>(Range(1e6, 60e6)) : 0,
    };
    Process.Activity = Spec.Activity;
    Process.UsesNetwork = Spec.UsesNetwork;
    Process.UsesGpu = Spec.UsesGpu;
    Process.CpuTarget = 0;
    // Processes start in the order they are added, so parents start before their children.
    Process.Row.CreateTime = static_cast<std::int64_t>(Process.Row.Key >> 32);
    Process.Row.Groupable = true;
    Process.Row.Isolation = TIsolation::None;
    return Processes_.emplace_back(std::move(Process));
}

std::uint32_t TSampleSystem::AddApp(std::wstring_view Name, std::wstring_view ImageName, std::uint32_t Children,
                                    std::initializer_list<std::wstring_view> WindowTitles)
{
    const auto ExplorerProcessId = Processes_.front().Row.ProcessId;
    auto& Main = AddProcess({Name, ImageName, SamplePublisher, ActiveUser, TProcessGroup::App, ExplorerProcessId,
                             ActiveSession, TActivity::Light, true, true},
                            NewProcessId());
    const auto MainProcessId = Main.Row.ProcessId;
    const auto MainKey = Main.Row.Key;
    for (const auto Title : WindowTitles)
        Windows_.push_back({(static_cast<std::uint64_t>(NextStamp_++) << 32) | MainProcessId, MainKey,
                            std::wstring(Title), 0});
    // The helper processes have no windows, so on their own they are background processes. They
    // run sandboxed in an AppContainer, as browser renderers do. The first one is an agentic
    // AppContainer, so the sample shows the Isolation icon.
    for (std::uint32_t Child = 0; Child < Children; ++Child)
        AddProcess({Name, ImageName, SamplePublisher, ActiveUser, TProcessGroup::Background, MainProcessId,
                    ActiveSession, RandomActivity(), true, Child == 0},
                   NewProcessId())
            .Row.Isolation = Child == 0 ? TIsolation::AgenticAppContainer : TIsolation::AppContainer;
    return 1 + Children;
}

// Explorer comes first so that apps and background processes can name it as their parent.
void TSampleSystem::PopulateProcesses(std::uint32_t ProcessCount)
{
    auto& Explorer = AddProcess({L"Windows Explorer", L"explorer.exe", WindowsPublisher, ActiveUser,
                                 TProcessGroup::App, 0, ActiveSession, TActivity::Light, true, true},
                                NewProcessId())
                         .Row;
    auto ExplorerText = *Explorer.Text;
    ExplorerText.ImagePath = L"C:\\Windows\\explorer.exe";
    ExplorerText.CommandLine = ExplorerText.ImagePath;
    Explorer.Text = std::make_shared<const TProcessText>(std::move(ExplorerText));
    Explorer.Explorer = true;
    Explorer.Groupable = false;
    Windows_.push_back({(static_cast<std::uint64_t>(NextStamp_++) << 32) | Explorer.ProcessId, Explorer.Key,
                        L"Documents", 0});
    const auto ExplorerProcessId = Explorer.ProcessId;
    std::uint32_t Count = 1;
    Count += AddApp(L"Web Browser", L"webbrowser.exe", 11, {L"Start page - Web Browser", L"Downloads - Web Browser"});
    Count += AddApp(L"Text Editor", L"texteditor.exe", 0, {L"notes.txt - Text Editor"});
    Count += AddApp(L"Mail Client", L"mailclient.exe", 2, {L"Inbox - Mail Client"});
    Count += AddApp(L"Code Editor", L"codeeditor.exe", 5, {L"main.cpp - Code Editor"});
    Count += AddApp(L"Music Player", L"musicplayer.exe", 1, {L"Music Player"});
    Count += AddApp(L"Terminal", L"terminal.exe", 1, {L"Terminal"});
    Count += AddApp(L"Image Viewer", L"imageviewer.exe", 0, {L"holiday.jpg - Image Viewer"});

    AddProcess({L"System", L"ntoskrnl.exe", WindowsPublisher, L"SYSTEM", TProcessGroup::Windows, 0, 0,
                TActivity::Light, false, false},
               SystemProcessId)
        .Row.Kernel = true;
    ++Count;
    for (const auto& Core : CoreProcesses) {
        const bool Desktop = Core.ImageName == L"dwm.exe";
        AddProcess({Core.Name, Core.ImageName, WindowsPublisher, Core.UserName, TProcessGroup::Windows,
                    SystemProcessId, Desktop ? ActiveSession : 0, Desktop ? TActivity::Busy : TActivity::Idle,
                    false, Desktop},
                   NewProcessId());
        ++Count;
    }

    const auto Remaining = ProcessCount - Count;
    const auto BackgroundCount = Remaining * 9 / 20;
    for (std::uint32_t Index = 0; Index < BackgroundCount; ++Index) {
        const auto Name = BackgroundNames[Index % BackgroundNames.size()];
        auto ImageName = std::wstring(Name);
        std::erase(ImageName, L' ');
        std::ranges::transform(ImageName, ImageName.begin(), [](wchar_t C) { return std::towlower(C); });
        ImageName += L".exe";
        const bool Disconnected = Index % 7 == 6;
        auto& Process = AddProcess({Name, ImageName, SamplePublisher, Disconnected ? DisconnectedUser : ActiveUser,
                                    TProcessGroup::Background, ExplorerProcessId,
                                    Disconnected ? DisconnectedSession : ActiveSession, RandomActivity(),
                                    Chance(0.3), false},
                                   NewProcessId());
        if (Index == 3) Process.Row.Status = TProcessStatus::Suspended;
    }
    const auto ServicesProcessId = std::ranges::find(Processes_, L"services.exe",
                                                     [](const TSampleProcess& P) { return std::wstring_view(P.Row.Text->ImageName); })
                                       ->Row.ProcessId;
    for (std::uint32_t Index = 0; Index < Remaining - BackgroundCount; ++Index) {
        const auto Group = ServiceHostGroups[Index % ServiceHostGroups.size()];
        auto& Host = AddProcess({L"", L"svchost.exe", WindowsPublisher, ServiceAccounts[Index % ServiceAccounts.size()],
                                 TProcessGroup::Windows, ServicesProcessId, 0, RandomActivity(), Chance(0.4), false},
                                NewProcessId());
        auto HostText = *Host.Row.Text;
        HostText.Name = std::format(L"Service Host: {}", Group);
        HostText.CommandLine = std::format(L"C:\\Windows\\system32\\svchost.exe -k {}", Index);
        Host.Row.Text = std::make_shared<const TProcessText>(std::move(HostText));
    }
}

void TSampleSystem::PopulateServices(std::uint32_t ServiceCount)
{
    for (std::uint32_t Index = 0; Index < ServiceCount; ++Index) {
        const auto& Spec = ServiceSpecs[Index % ServiceSpecs.size()];
        const auto Round = Index / ServiceSpecs.size();
        TServiceRow Service{
            .Name = Round == 0 ? std::wstring(Spec.Name) : std::format(L"{}_{}", Spec.Name, Round),
            .Description = Round == 0 ? std::wstring(Spec.Description) : std::format(L"{} {}", Spec.Description, Round),
            .Group = std::wstring(Spec.Group),
            .ProcessId = 0,
            .Status = Chance(0.6) ? TServiceStatus::Running : TServiceStatus::Stopped,
        };
        if (Service.Status == TServiceStatus::Running) Service.ProcessId = ServiceHostFor(Index);
        Services_.push_back(std::move(Service));
    }
}

void TSampleSystem::PopulateStartupAndHistory()
{
    for (std::size_t Index = 0; Index < StartupSpecs.size(); ++Index) {
        const auto& Spec = StartupSpecs[Index];
        Startup_.push_back({std::format(L"startup-{:02}", Index + 1), std::wstring(Spec.Name),
                            std::wstring(Spec.Publisher), Spec.Enabled, Spec.Impact});
    }
    const auto AddHistory = [&](const std::wstring& Name, double CpuSeconds, double Network, double Metered,
                                double TileUpdates) {
        const auto Bytes = [](double Value) { return static_cast<std::uint64_t>(Value); };
        const auto Total = Bytes(Network);
        AppHistory_.push_back({std::hash<std::wstring>{}(Name), Name, TAppHistoryKind::Program, {}, {}, false, CpuSeconds, Total,
                               std::min(Total, Bytes(Metered)), Total - std::min(Total, Bytes(Metered)),
                               Bytes(TileUpdates), Total - Total / 8, Total / 8});
    };
    for (const auto& Process : Processes_)
        if (Process.Row.Group == TProcessGroup::App && Process.Row.ParentProcessId == Processes_.front().Row.ProcessId)
            AddHistory(Process.Row.Text->Name, Range(60, 40000), Range(0, 4e9), 0, 0);
    for (const auto Name : HistoryOnlyApps)
        AddHistory(std::wstring(Name), Range(1, 900), Range(0, 2e8), Range(0, 2e7), Range(0, 5e6));
}

std::uint32_t TSampleSystem::ServiceHostFor(std::size_t ServiceIndex) const
{
    std::vector<std::uint32_t> Hosts;
    for (const auto& Process : Processes_)
        if (Process.Row.Text->ImageName == L"svchost.exe") Hosts.push_back(Process.Row.ProcessId);
    return Hosts.empty() ? 0 : Hosts[ServiceIndex % Hosts.size()];
}

void TSampleSystem::AdvanceProcess(TSampleProcess& Process)
{
    auto& Row = Process.Row;
    if (Row.Status == TProcessStatus::Suspended) {
        Row.Cpu = Row.CpuUtility = Row.DiskBytesPerSecond = Row.NetworkBytesPerSecond = 0;
        Row.CyclePercent = 0;
        Row.WorkingSetDeltaKilobytes = Row.PageFaultDelta = 0;
        SetSampleGpu(Row, 0);
        return;
    }
    // Shares of the whole machine. With the default 250 processes the total settles around 15 to 25 %.
    static constexpr std::array<std::pair<double, double>, 3> CpuRanges{
        std::pair{0.0, 0.0002}, std::pair{0.0002, 0.002}, std::pair{0.002, 0.015}};
    const auto [Low, High] = CpuRanges[static_cast<std::size_t>(Process.Activity)];
    if (Chance(0.05)) Process.CpuTarget = static_cast<float>(Range(Low, High));
    if (Chance(0.003)) Process.CpuTarget = static_cast<float>(std::min(0.6, High * Range(3, 6)));
    else if (Process.CpuTarget > High && Chance(0.2)) Process.CpuTarget = static_cast<float>(Range(Low, High));
    Row.Cpu = std::clamp(Approach(Row.Cpu, Process.CpuTarget, 0.35f) + static_cast<float>(Range(-0.1, 0.1) * Low),
                         0.0f, 1.0f);
    // The sample processors run 20 percent above their nominal frequency, which the utility
    // counts as more work.
    Row.CpuUtility = std::min(1.0f, Row.Cpu * 1.2f);
    // A sample covers one second.
    Row.CpuSeconds += Row.Cpu * LogicalProcessors_;
    Row.CyclePercent = Row.Cpu * 100;

    // Like real processes, idle ones keep their memory for many seconds and busy ones
    // change it most of the time.
    const double MemoryChance = Process.Activity == TActivity::Busy ? 0.6 : Process.Activity == TActivity::Light ? 0.25 : 0.05;
    const auto PreviousKilobytes = static_cast<std::int64_t>(Row.WorkingSet >> 10);
    Row.PageFaultDelta = 0;
    if (Chance(MemoryChance)) {
        Row.WorkingSet = static_cast<std::uint64_t>(static_cast<double>(Row.WorkingSet) * Range(0.995, 1.0052));
        Row.WorkingSet = std::clamp<std::uint64_t>(Row.WorkingSet, 256 * 1024, 2 * Gibibyte);
        Row.PrivateBytes = Row.WorkingSet * 5 / 4;
        Row.PrivateWorkingSet = Row.WorkingSet * 3 / 5;
        Row.PageFaultDelta = static_cast<std::int64_t>(Range(1, 400));
        Row.PageFaults += static_cast<std::uint32_t>(Row.PageFaultDelta);
    }
    Row.WorkingSetDeltaKilobytes = static_cast<std::int64_t>(Row.WorkingSet >> 10) - PreviousKilobytes;

    const double DiskChance = Process.Activity == TActivity::Busy ? 0.3 : Process.Activity == TActivity::Light ? 0.08 : 0.01;
    Row.DiskBytesPerSecond = Chance(DiskChance) ? static_cast<float>(Range(4e3, Process.Activity == TActivity::Busy ? 8e6 : 4e5))
                                                : Row.DiskBytesPerSecond * 0.4f;
    Row.NetworkBytesPerSecond = Process.UsesNetwork && Chance(0.25) ? static_cast<float>(Range(1e3, 2e6))
                                                                    : Row.NetworkBytesPerSecond * 0.5f;
    SetSampleGpu(Row, Process.UsesGpu ? std::clamp(Approach(Row.Gpu, Row.Cpu * 1.5f, 0.5f), 0.0f, 1.0f) : 0.0f);
}

void TSampleSystem::Advance()
{
    ++Sequence_;
    ++UpTimeSeconds_;
    for (auto& Process : Processes_) AdvanceProcess(Process);
    for (auto& Bias : ProcessorBias_) Bias = std::clamp(Approach(Bias, static_cast<float>(Range(0.4, 1.6)), 0.3f), 0.2f, 2.0f);
    for (auto& History : AppHistory_)
        for (const auto& Process : Processes_)
            if (Process.Row.Group == TProcessGroup::App && Process.Row.Text->Name == History.Name) {
                History.CpuSeconds += Process.Row.Cpu * LogicalProcessors_;
                const auto Bytes = static_cast<std::uint64_t>(Process.Row.NetworkBytesPerSecond);
                History.NetworkBytes += Bytes;
                History.NonMeteredNetworkBytes += Bytes;
                History.DownloadBytes += Bytes;
            }
}

TSystemSample TSampleSystem::SampleSystem() const
{
    TSystemSample System{};
    System.ProcessorName = L"Sample Processor @ 2.40GHz";
    System.ProcessorBaseGigahertz = 2.4f;
    System.ProcessorSockets = 1;
    System.ProcessorCores = (LogicalProcessors_ + 1) / 2;
    System.Virtualization = TVirtualization::Enabled;
    System.L1CacheBytes = System.ProcessorCores * 80ull * 1024;
    System.L2CacheBytes = System.ProcessorCores * 1280ull * 1024;
    System.L3CacheBytes = 12 * Mebibyte;
    float Cpu = 0, Disk = 0, Network = 0, Gpu = 0;
    std::uint64_t Private = 0;
    TProcessCounts Counts{static_cast<std::uint32_t>(Processes_.size()), 0, 0};
    for (const auto& Process : Processes_) {
        Cpu += Process.Row.Cpu;
        Disk += Process.Row.DiskBytesPerSecond;
        Network += Process.Row.NetworkBytesPerSecond;
        Gpu += Process.Row.Gpu;
        Private += Process.Row.PrivateBytes;
        Counts.Threads += Process.Row.ThreadCount;
        Counts.Handles += Process.Row.HandleCount;
    }
    System.ProcessCounts = Counts;
    System.Cpu = std::min(Cpu, 1.0f);
    System.CpuKernel = System.Cpu * 0.3f;
    System.CpuGigahertz = 2.4f + 1.6f * System.Cpu;
    for (const auto Bias : ProcessorBias_) {
        System.ProcessorLoads.push_back(std::min(System.Cpu * Bias, 1.0f));
        System.ProcessorKernelLoads.push_back(std::min(System.CpuKernel * Bias, 1.0f));
        System.ProcessorParked.push_back(Bias < 0.4f);
    }

    auto& Memory = System.Memory;
    Memory.Total = TotalMemory;
    Memory.InUse = std::min(Private * 9 / 10 + 1600 * Mebibyte, TotalMemory * 19 / 20);
    Memory.Modified = TotalMemory * 3 / 100;
    Memory.Standby = (TotalMemory - Memory.InUse - Memory.Modified) * 7 / 10;
    Memory.Free = TotalMemory - Memory.InUse - Memory.Modified - Memory.Standby;
    Memory.Compressed = 180 * Mebibyte + Memory.InUse / 40;
    Memory.Store = TCompressionStore{.DataBytes = Memory.Compressed * 14 / 5, .CompressedBytes = Memory.Compressed};
    Memory.Committed = Memory.InUse * 7 / 5;
    Memory.CommitLimit = TotalMemory + 2560 * Mebibyte;
    Memory.PagedPool = 480 * Mebibyte + Processes_.size() * 512 * 1024;
    Memory.NonPagedPool = 240 * Mebibyte + Processes_.size() * 256 * 1024;
    Memory.HardwareReserved = 118 * Mebibyte;
    static const auto Slots = std::make_shared<const std::vector<TMemorySlot>>(std::vector<TMemorySlot>{
        {8192 * Mebibyte, 3200}, {0, 0}, {8192 * Mebibyte, 3200}, {0, 0}});
    System.MemoryModules = {.SpeedMegatransfers = 3200, .FormFactor = L"DIMM", .Slots = Slots};

    const float SystemActive = std::min(Disk * 0.85f / 400e6f, 1.0f), DataActive = std::min(Disk * 0.15f / 80e6f, 1.0f);
    System.Disks = {
        {.Name = L"Disk 0 (C:)",
         .Model = L"Sample NVMe SSD 1 TB",
         .Type = L"SSD (NVMe)",
         .CapacityBytes = 1'000'204'886'016,
         .FormattedBytes = 999'556'919'296,
         .SystemDisk = true,
         .PageFile = true,
         .ActiveTime = SystemActive,
         .AverageResponseMilliseconds = 0.1f + 1.5f * SystemActive,
         .ReadBytesPerSecond = Disk * 0.6f,
         .WriteBytesPerSecond = Disk * 0.25f},
        {.Name = L"Disk 1 (D:)",
         .Model = L"Sample SATA HDD 2 TB",
         .Type = L"HDD (SATA)",
         .CapacityBytes = 2'000'398'934'016,
         .FormattedBytes = 2'000'396'742'656,
         .SystemDisk = false,
         .PageFile = false,
         .ActiveTime = DataActive,
         .AverageResponseMilliseconds = 4.0f + 10.0f * DataActive,
         .ReadBytesPerSecond = Disk * 0.1f,
         .WriteBytesPerSecond = Disk * 0.05f},
    };
    System.Adapters = {
        {.Name = L"Ethernet",
         .Description = L"Sample Gigabit Network Connection",
         .ConnectionName = L"Ethernet",
         .ConnectionType = L"Ethernet",
         .DnsName = L"home.arpa",
         .Ipv4Address = L"192.168.1.24",
         .Ipv6Address = L"fd00::1c4b:92ff:fe3a:5d10",
         .SendBitsPerSecond = Network * 0.7f * 0.3f * 8,
         .ReceiveBitsPerSecond = Network * 0.7f * 0.7f * 8,
         .LinkBitsPerSecond = 1e9f},
        {.Name = L"Wi-Fi",
         .Description = L"Sample Wireless Adapter",
         .ConnectionName = L"Wi-Fi",
         .ConnectionType = L"802.11ac",
         .Ssid = L"Sample Network",
         .Ipv4Address = L"192.168.1.37",
         .Ipv6Address = L"fe80::8c2e:41ff:fe90:2b6d%9",
         .SendBitsPerSecond = Network * 0.3f * 0.3f * 8,
         .ReceiveBitsPerSecond = Network * 0.3f * 0.7f * 8,
         .LinkBitsPerSecond = 300e6f},
    };
    const float GpuLoad = std::min(Gpu, 1.0f);
    static const TSharedRows<TGpuEngine> GpuEngines = std::make_shared<const std::vector<TGpuEngine>>(
        std::vector<TGpuEngine>{{0, L"3D"}, {4, L"Copy"}, {2, L"Video Encode"}, {1, L"Video Decode"}, {3, L"Compute_0"}});
    System.Gpus = {{.Name = L"GPU 0",
                    .Description = L"Sample Graphics Adapter",
                    .Utilization = GpuLoad,
                    .Engines = GpuEngines,
                    .EngineUtilization = {GpuLoad, 0.3f * GpuLoad, 0.0f, 0.1f * GpuLoad, 0.0f},
                    .DedicatedUsed = static_cast<std::uint64_t>((0.8 + 2.0 * GpuLoad) * Gibibyte),
                    .DedicatedTotal = 4 * Gibibyte,
                    .SharedUsed = static_cast<std::uint64_t>((0.2 + 0.3 * GpuLoad) * Gibibyte),
                    .SharedTotal = TotalMemory / 2,
                    .DriverVersion = L"31.0.101.5186",
                    .DriverDate = {2024, 1, 15},
                    .DirectXVersion = L"12 (FL 12.1)",
                    .PhysicalLocation = L"PCI bus 0, device 2, function 0",
                    .HardwareReserved = 128 * Mebibyte,
                    .Temperature = 45 + static_cast<int>(20 * GpuLoad)}};
    System.UpTimeSeconds = UpTimeSeconds_;
    System.LastBiosSeconds = 8.4f;
    System.NetworkSampled = true;
    return System;
}

// The sample's values cost nothing to make, so it fills all of them whatever is requested.
std::shared_ptr<const TSnapshot> TSampleSystem::Next(const TSnapshotRequest&)
{
    const std::lock_guard Lock(Mutex_);
    Advance();
    auto Snapshot = std::make_shared<TSnapshot>();
    Snapshot->Sequence = Sequence_;
    Snapshot->System = SampleSystem();
    Snapshot->ProcessesRead = true;
    std::vector<TProcessRow> Rows;
    Rows.reserve(Processes_.size());
    for (auto& Process : Processes_) {
        auto& Row = Rows.emplace_back(Process.Row);
        if (!std::exchange(Process.Reported, true)) {
            Row.Cpu = Row.CpuUtility = Row.DiskBytesPerSecond = Row.NetworkBytesPerSecond = 0;
            Row.CyclePercent = 0;
            Row.WorkingSetDeltaKilobytes = Row.PageFaultDelta = 0;
        }
    }
    Snapshot->Processes = std::make_shared<const std::vector<TProcessRow>>(std::move(Rows));
    Snapshot->Windows = std::make_shared<const std::vector<TWindowRow>>(Windows_);
    Snapshot->IdleProcess = TProcessRow{
        .Key = 0,
        .ProcessId = 0,
        .Group = TProcessGroup::Windows,
        .Text = std::make_shared<const TProcessText>(TProcessText{
            .Name = L"System Idle Process",
            .ImageName = L"System Idle Process",
            .UserName = L"SYSTEM",
            .Description = L"Percentage of time the processor is idle",
        }),
        .Cpu = 1.0f - Snapshot->System.Cpu,
        .CpuUtility = 1.0f - Snapshot->System.Cpu,
        .CpuSeconds = static_cast<double>(Sequence_) * LogicalProcessors_,
        .Status = TProcessStatus::Running,
        .Priority = TPriorityClass::Idle,
        .ThreadCount = LogicalProcessors_,
        .CyclePercent = (1.0f - Snapshot->System.Cpu) * 100,
    };
    SharedServices_ = ShareRows(SharedServices_, std::vector(Services_));
    SharedStartup_ = ShareRows(SharedStartup_, std::vector(Startup_));
    SharedUsers_ = ShareRows(SharedUsers_, std::vector(Users_));
    SharedAppHistory_ = ShareRows(SharedAppHistory_, std::vector(AppHistory_));
    Snapshot->Services = SharedServices_;
    Snapshot->Startup = SharedStartup_;
    Snapshot->Users = SharedUsers_;
    Snapshot->AppHistory = AppHistoryBegin_ ? SharedAppHistory_ : NoAppHistory_;
    Snapshot->AppHistoryBegin = AppHistoryBegin_;
    return Snapshot;
}

std::vector<TSampleSystem::TSampleProcess>::iterator TSampleSystem::FindProcess(std::uint64_t ProcessKey)
{
    return std::ranges::find(Processes_, ProcessKey, [](const TSampleProcess& P) { return P.Row.Key; });
}

void TSampleSystem::RemoveProcesses(const std::unordered_set<std::uint32_t>& ProcessIds)
{
    std::unordered_set<std::uint64_t> Keys;
    for (const auto& Process : Processes_)
        if (ProcessIds.contains(Process.Row.ProcessId)) Keys.insert(Process.Row.Key);
    std::erase_if(Processes_, [&](const TSampleProcess& P) { return Keys.contains(P.Row.Key); });
    std::erase_if(Windows_, [&](const TWindowRow& W) { return Keys.contains(W.ProcessKey); });
    for (auto& Service : Services_)
        if (ProcessIds.contains(Service.ProcessId)) {
            Service.Status = TServiceStatus::Stopped;
            Service.ProcessId = 0;
        }
    for (const auto ProcessId : ProcessIds) UsedProcessIds_.erase(ProcessId);
}

// A window's End task closes the window.
TActionResult TSampleSystem::EndTask(std::uint64_t Key)
{
    const std::lock_guard Lock(Mutex_);
    if (std::erase_if(Windows_, [Key](const TWindowRow& Window) { return Window.Key == Key; }) > 0)
        return TActionResult::Completed;
    const auto Process = FindProcess(Key);
    if (Process == Processes_.end()) return TActionResult::NotFound;
    RemoveProcesses({Process->Row.ProcessId});
    return TActionResult::Completed;
}

TActionResult TSampleSystem::EndProcessTree(std::uint64_t ProcessKey)
{
    const std::lock_guard Lock(Mutex_);
    const auto Process = FindProcess(ProcessKey);
    if (Process == Processes_.end()) return TActionResult::NotFound;
    std::unordered_set<std::uint32_t> Tree{Process->Row.ProcessId};
    for (bool Grew = true; Grew;) {
        Grew = false;
        for (const auto& Candidate : Processes_)
            if (Tree.contains(Candidate.Row.ParentProcessId) && Tree.insert(Candidate.Row.ProcessId).second) Grew = true;
    }
    RemoveProcesses(Tree);
    return TActionResult::Completed;
}

TActionResult TSampleSystem::SetPriority(std::uint64_t ProcessKey, TPriorityClass Value)
{
    const std::lock_guard Lock(Mutex_);
    const auto Process = FindProcess(ProcessKey);
    if (Process == Processes_.end()) return TActionResult::NotFound;
    Process->Row.Priority = Value;
    return TActionResult::Completed;
}

TActionResult TSampleSystem::SetEfficiencyMode(std::uint64_t ProcessKey, bool Enabled)
{
    const std::lock_guard Lock(Mutex_);
    const auto Process = FindProcess(ProcessKey);
    if (Process == Processes_.end()) return TActionResult::NotFound;
    Process->Row.EfficiencyMode = Enabled;
    Process->Row.Priority = Enabled ? TPriorityClass::Idle : TPriorityClass::Normal;
    return TActionResult::Completed;
}

TActionResult TSampleSystem::SetAffinity(std::uint64_t ProcessKey, std::uint64_t Mask)
{
    const std::lock_guard Lock(Mutex_);
    const auto Process = FindProcess(ProcessKey);
    if (Process == Processes_.end()) return TActionResult::NotFound;
    const auto AllProcessors = LogicalProcessors_ == 64 ? ~0ull : (1ull << LogicalProcessors_) - 1;
    if (Mask == 0 || (Mask & ~AllProcessors) != 0) return TActionResult::Failed;
    Process->Row.AffinityMask = Mask;
    return TActionResult::Completed;
}

TActionResult TSampleSystem::GetAffinity(std::uint64_t ProcessKey, std::uint64_t& Mask)
{
    const std::lock_guard Lock(Mutex_);
    const auto Process = FindProcess(ProcessKey);
    if (Process == Processes_.end()) return TActionResult::NotFound;
    Mask = Process->Row.AffinityMask;
    return TActionResult::Completed;
}

TUacVirtualization TSampleSystem::GetUacVirtualization(std::uint64_t ProcessKey)
{
    const std::lock_guard Lock(Mutex_);
    const auto Process = FindProcess(ProcessKey);
    if (Process == Processes_.end()) return TUacVirtualization::Unknown;
    return Process->Row.UacVirtualization;
}

TActionResult TSampleSystem::SetUacVirtualization(std::uint64_t ProcessKey, bool Enabled)
{
    const std::lock_guard Lock(Mutex_);
    const auto Process = FindProcess(ProcessKey);
    if (Process == Processes_.end()) return TActionResult::NotFound;
    if (Process->Row.UacVirtualization == TUacVirtualization::NotAllowed) return TActionResult::Denied;
    Process->Row.UacVirtualization = Enabled ? TUacVirtualization::Enabled : TUacVirtualization::Disabled;
    return TActionResult::Completed;
}

TActionResult TSampleSystem::ControlService(std::wstring_view Name, TServiceCommand Command)
{
    const std::lock_guard Lock(Mutex_);
    const auto Service = std::ranges::find(Services_, Name, [](const TServiceRow& S) { return std::wstring_view(S.Name); });
    if (Service == Services_.end()) return TActionResult::NotFound;
    if (Command == TServiceCommand::Stop) {
        Service->Status = TServiceStatus::Stopped;
        Service->ProcessId = 0;
        return TActionResult::Completed;
    }
    Service->Status = TServiceStatus::Running;
    Service->ProcessId = ServiceHostFor(static_cast<std::size_t>(Service - Services_.begin()));
    return TActionResult::Completed;
}

TActionResult TSampleSystem::SetStartupEnabled(std::wstring_view EntryId, bool Enabled)
{
    const std::lock_guard Lock(Mutex_);
    const auto Entry = std::ranges::find(Startup_, EntryId, [](const TStartupRow& S) { return std::wstring_view(S.EntryId); });
    if (Entry == Startup_.end()) return TActionResult::NotFound;
    Entry->Enabled = Enabled;
    return TActionResult::Completed;
}

namespace {

std::uint64_t SampleNow()
{
    FILETIME Now{};
    GetSystemTimeAsFileTime(&Now);
    return (static_cast<std::uint64_t>(Now.dwHighDateTime) << 32) | Now.dwLowDateTime;
}

} // namespace

// The sample's history begins 30 days ago unless a begin is stored.
void TSampleSystem::StartAppHistory(std::optional<std::uint64_t> StoredBegin)
{
    constexpr std::uint64_t ThirtyDays = 30ull * 86'400 * 10'000'000;
    const std::lock_guard Lock(Mutex_);
    if (AppHistoryBegin_ == 0) AppHistoryBegin_ = StoredBegin.value_or(SampleNow() - ThirtyDays);
}

std::uint64_t TSampleSystem::DeleteAppHistory()
{
    const std::lock_guard Lock(Mutex_);
    for (auto& History : AppHistory_)
        History = {History.Key, History.Name, History.Kind, History.Target, History.Logo, History.Hidden};
    AppHistoryBegin_ = SampleNow();
    return AppHistoryBegin_;
}

std::vector<TUserRow>::iterator TSampleSystem::FindSession(std::uint32_t SessionId)
{
    return std::ranges::find(Users_, SessionId, &TUserRow::SessionId);
}

std::uint32_t TSampleSystem::OwnSessionId() const
{
    return ActiveSession;
}

TActionResult TSampleSystem::DisconnectSession(std::uint32_t SessionId)
{
    const std::lock_guard Lock(Mutex_);
    const auto Session = FindSession(SessionId);
    if (Session == Users_.end()) return TActionResult::NotFound;
    Session->Status = TSessionStatus::Disconnected;
    return TActionResult::Completed;
}

// Signing out ends the session's processes with it.
TActionResult TSampleSystem::SignOutSession(std::uint32_t SessionId)
{
    const std::lock_guard Lock(Mutex_);
    const auto Session = FindSession(SessionId);
    if (Session == Users_.end()) return TActionResult::NotFound;
    Users_.erase(Session);
    std::unordered_set<std::uint32_t> Ended;
    for (const auto& Process : Processes_)
        if (Process.Row.SessionId == SessionId) Ended.insert(Process.Row.ProcessId);
    RemoveProcesses(Ended);
    return TActionResult::Completed;
}

// The sample's sessions take any password.
TActionResult TSampleSystem::ConnectSession(std::uint32_t SessionId, std::wstring_view)
{
    return SwitchToSession(SessionId);
}

// The sample shows its sessions as switched: the target becomes active and the others
// disconnected.
TActionResult TSampleSystem::SwitchToSession(std::uint32_t SessionId)
{
    const std::lock_guard Lock(Mutex_);
    if (FindSession(SessionId) == Users_.end()) return TActionResult::NotFound;
    for (auto& Session : Users_)
        Session.Status = Session.SessionId == SessionId ? TSessionStatus::Active : TSessionStatus::Disconnected;
    return TActionResult::Completed;
}

TActionResult TSampleSystem::SendSessionMessage(std::uint32_t SessionId, std::wstring_view, std::wstring_view)
{
    const std::lock_guard Lock(Mutex_);
    return FindSession(SessionId) == Users_.end() ? TActionResult::NotFound : TActionResult::Completed;
}

} // namespace TaskMambler
