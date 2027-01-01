// Unit tests of the model: number formats, process grouping, heat levels, natural name order and
// settings round trips. Prints each failed check and returns the number of failures.
#include "app/command_line.hpp"
#include "app/usage.hpp"
#include "controls/painting.hpp"
#include "model/format.hpp"
#include "model/process_tree.hpp"
#include "model/settings.hpp"
#include "model/wait_chain.hpp"
#include "system/hardware_worker.hpp"
#include "system/resource_shortage.hpp"
#include "system/task_manager.hpp"
#include <future>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <source_location>
#include <string_view>

namespace TaskMambler {
namespace {

int Failures = 0;

void Check(bool Condition, std::string_view What, std::source_location Where = std::source_location::current())
{
    if (Condition) return;
    ++Failures;
    std::printf("%s(%u): failed: %.*s\n", Where.file_name(), static_cast<unsigned>(Where.line()),
                static_cast<int>(What.size()), What.data());
}

void TestCommandLine()
{
    using enum TLaunchMode;
    Check(ParseCommandLine(L"tm").Mode == Normal, "normal launch");
    const auto Bare = ParseCommandLine(L"tm taskmgr");
    Check(Bare.TaskManagerLaunch && Bare.Mode == Normal, "extensionless Task Manager command");
    const auto PathLaunch = ParseCommandLine(LR"(tm "C:\Windows\System32\TASKMGR" /7 /Startup)");
    Check(PathLaunch.TaskManagerLaunch && PathLaunch.Mode == Startup, "extensionless Task Manager path with switches");
    Check(ParseCommandLine(L"tm").CheckLowMemory() && ParseCommandLine(L"tm taskmgr.exe /2").CheckLowMemory() &&
              ParseCommandLine(L"tm /Startup").CheckLowMemory() && ParseCommandLine(L"tm --measure").CheckLowMemory(),
          "live launches check remaining commit before choosing the window");
    Check(!ParseCommandLine(L"tm --sample").CheckLowMemory() &&
              !ParseCommandLine(L"tm --sample-seed 123").CheckLowMemory() &&
              !ParseCommandLine(L"tm --measure-trend").CheckLowMemory() &&
              !ParseCommandLine(L"tm -lm").CheckLowMemory() && !ParseCommandLine(L"tm -mp").CheckLowMemory(),
          "sample, trend benchmark and explicit recovery launches keep their requested mode");
    for (int Source = 0; Source <= 11; ++Source) {
        const auto Line = L"tm /" + std::to_wstring(Source);
        Check(ParseCommandLine(Line.c_str()).Mode == Normal, "launch sources do not choose a page");
    }
    const auto StartupRequest = ParseCommandLine(
        LR"(tm --settings "D:\Test User\settings.json" "C:\Windows\System32\TASKMGR.EXE" /7 /Startup)");
    Check(StartupRequest.TaskManagerLaunch && StartupRequest.Mode == Startup &&
              StartupRequest.SettingsPath == LR"(D:\Test User\settings.json)",
          "forwarded Startup launch with a settings path supplied by Task Mambler");
    Check(ParseCommandLine(L"tm /8 -startup").Mode == Startup &&
              ParseCommandLine(L"tm --STARTUP").Mode == Startup, "Startup aliases");
    Check(ParseCommandLine(L"tm /d -d --disable-xaml").Mode == Normal, "classic launch");
    Check(ParseCommandLine(L"tm taskmgr.exe /2 -LM").Mode == LowMemory &&
              ParseCommandLine(L"tm --low-memory").Mode == LowMemory, "low memory aliases");
    Check(ParseCommandLine(L"tm -mp").Mode == MemoryPressure &&
              ParseCommandLine(L"tm taskmgr.exe --memory-pressure").Mode == MemoryPressure, "pressure aliases");
    const auto Timed = ParseCommandLine(L"tm --measure-seconds 4 taskmgr.exe -lm");
    Check(Timed.Mode == LowMemory && Timed.Measure && Timed.MeasureSeconds == 4, "timed recovery");
    const auto Sample = ParseCommandLine(L"tm --sample-seed 18446744073709551615 --sample-processes 500 --measure-trend");
    Check(Sample.UseSample && Sample.Sample.Seed == UINT64_MAX && Sample.Sample.ProcessCount == 500 &&
              Sample.Measure && Sample.MeasureTrend, "sample and measurement options");
    const auto Install = ParseCommandLine(L"tm --make-default-task-manager");
    Check(Install.TaskManagerAction == TTaskManagerAction::MakeDefault && !Install.CheckLowMemory(),
          "make default bypasses ordinary startup");
    const auto Restore = ParseCommandLine(L"tm --restore-windows-task-manager");
    Check(Restore.TaskManagerAction == TTaskManagerAction::Restore && !Restore.CheckLowMemory(),
          "restoration bypasses ordinary startup");
    const auto Enable = ParseCommandLine(L"tm --enable-administrator-start");
    const auto Disable = ParseCommandLine(L"tm --disable-administrator-start");
    Check(Enable.ChangeAdministratorStart == true && Disable.ChangeAdministratorStart == false &&
              !Enable.CheckLowMemory() && !Disable.CheckLowMemory(),
          "administrator start changes bypass ordinary startup");
    for (const auto Mode : {Normal, Startup}) {
        for (const auto& Launch : {TAdministratorLaunch{}, TAdministratorLaunch{.ResetSettings = true},
                                   TAdministratorLaunch{.ShowSoftwareGpus = true}}) {
            const auto Line = std::wstring(L"tm --administrator-start ") + AdministratorLaunchPage(Mode) + L' ' +
                              AdministratorLaunchChord(Launch);
            const auto Parsed = ParseCommandLine(Line.c_str());
            Check(Parsed.Mode == Mode && Parsed.AdministratorLaunch &&
                      Parsed.AdministratorLaunch->ResetSettings == Launch.ResetSettings &&
                      Parsed.AdministratorLaunch->ShowSoftwareGpus == Launch.ShowSoftwareGpus &&
                      !Parsed.CheckLowMemory() && !Parsed.FollowsAdministratorStart(),
                  "administrator launch keeps the page and the startup chord");
        }
    }
    Check(ParseCommandLine(L"tm").FollowsAdministratorStart() &&
              ParseCommandLine(L"tm taskmgr.exe /2").FollowsAdministratorStart() &&
              ParseCommandLine(L"tm /Startup").FollowsAdministratorStart(),
          "ordinary and Task Manager launches follow the administrator start");
    Check(!ParseCommandLine(L"tm --sample").FollowsAdministratorStart() &&
              !ParseCommandLine(L"tm --measure").FollowsAdministratorStart() &&
              !ParseCommandLine(L"tm --settings other.json").FollowsAdministratorStart() &&
              !ParseCommandLine(L"tm -lm").FollowsAdministratorStart() &&
              !ParseCommandLine(L"tm -mp").FollowsAdministratorStart(),
          "tests, recovery and separate settings keep their rights");
    for (const auto* Line : {L"tm /12", L"tm /02", L"tm other.exe", L"tm taskmgr.exe taskmgr.exe",
                            L"tm taskmgr.com", L"tm taskmgr.exe.exe", L"tm taskmgr taskmgr.exe",
                            L"tm taskmgr --settings bad", L"tm taskmgr --measure", L"tm taskmgr --sample",
                            L"tm taskmgr.exe --make-default-task-manager", L"tm /2 --make-default-task-manager",
                            L"tm --make-default-task-manager /Startup", L"tm --sample --make-default-task-manager",
                            L"tm --make-default-task-manager --restore-windows-task-manager",
                            L"tm --make-default-task-manager --settings bad",
                            L"tm taskmgr.exe --restore-windows-task-manager", L"tm /2 --restore-windows-task-manager",
                            L"tm --restore-windows-task-manager /Startup", L"tm --sample --restore-windows-task-manager",
                            L"tm taskmgr.exe --settings bad", L"tm taskmgr.exe --sample", L"tm taskmgr.exe --measure",
                            L"tm --administrator-start", L"tm --administrator-start normal",
                            L"tm --administrator-start other none", L"tm --administrator-start normal other",
                            L"tm --administrator-start normal none --settings bad",
                            LR"(tm --administrator-start normal none" --settings bad)",
                            L"tm /2 --administrator-start normal none",
                            L"tm taskmgr.exe --administrator-start normal none",
                            L"tm --settings bad --administrator-start normal none",
                            L"tm --enable-administrator-start --settings bad",
                            L"tm taskmgr.exe --enable-administrator-start",
                            L"tm --sample --disable-administrator-start",
                            L"tm -lm /Startup", L"tm -lm -mp", L"tm --sample -lm", L"tm -mp --measure-trend",
                            L"tm --settings", L"tm --sample-processes 4294967297", L"tm --sample-seed -1",
                            L"tm --sample-seed 18446744073709551616", L"tm --measure-seconds 5000000",
                            L"tm --measure-seconds 0", L"tm --measure-seconds 3s", L"tm --measure-seconds"}) {
        try {
            ParseCommandLine(Line);
            Check(false, "invalid, conflicting or unsafe forwarded option accepted");
        } catch (const TUsageError&) {
        }
    }
}

void TestTaskManagerDefault()
{
    using enum TTaskManagerDefault;
    constexpr auto Path = LR"(C:\Program Files\Task Mambler\TaskMambler.exe)";
    Check(TaskManagerActionFor(Windows) == TTaskManagerAction::MakeDefault, "can replace Windows");
    Check(TaskManagerActionFor(ThisCopy) == TTaskManagerAction::Restore, "can restore Windows");
    Check(!TaskManagerActionFor(Other) && !TaskManagerActionFor(Unknown), "leave other registrations alone");
    Check(TaskManagerOwner(L"", Path) == Windows, "empty registration");
    Check(TaskManagerOwner(Path, Path) == ThisCopy, "exact unquoted path");
    Check(TaskManagerOwner(LR"("c:\Program Files\Task Mambler\TASKMAMBLER.exe")", Path) == ThisCopy,
          "quoted path ignores case");
    Check(TaskManagerOwner(LR"(D:\Portable\TaskMambler.exe)", Path) == Other, "different copy");
    Check(TaskManagerOwner(LR"("C:\Program Files\Task Mambler\TaskMambler.exe" /2)", Path) == Other,
          "extra arguments are not owned");
    Check(TaskManagerOwner(std::wstring(Path) + L".old", Path) == Other, "suffix is not owned");
    Check(TaskManagerOwner(std::wstring(Path) + L'\0' + L"extra", Path) == Unknown, "embedded null");
    Check(TaskManagerOwner(std::wstring(L"\"") + Path, Path) == Other, "missing closing quote");
}

void TestFormats()
{
    // The application rounds to tenths first, then half up to the shown decimals.
    Check(RoundForDisplay(366.46, 0) == 367, "366.46 rounds to 367 without decimals");
    Check(RoundForDisplay(366.44, 1) == 366.4, "366.44 rounds to 366.4");
    const auto Gigabytes = ScaleBytes(1.5 * 1024 * 1024 * 1024);
    Check(Gigabytes.Value == 1.5 && Gigabytes.Unit == L"GB", "1.5 GiB scales to 1.5 GB");
    Check(ScaleBitRate(250e6).Unit == L"Mbps", "250 million bits per second are Mbps");
    Check(ByteRateScale(999'999).Name == L"KB/s" && ByteRateScale(1'000'000).Name == L"MB/s",
          "rate units step above 999,999");
    Check(RateDecimals(0.04) == 0 && RateDecimals(0.05) == 1 && RateDecimals(99.9) == 1 && RateDecimals(100) == 0,
          "rates show one decimal from 0.05 to below 100");
    Check(SizeDecimals(0.1, {1, L"MB"}) == 0 && SizeDecimals(0.2, {1, L"MB"}) == 1 &&
              SizeDecimals(0.05, {1, L"GB"}) == 1,
          "sizes in MB show a decimal only above 0.1");
    TShortText Text;
    FormatUpTime(Text, 3 * 86400 + 4 * 3600 + 17 * 60 + 9);
    Check(Text.View() == L"3:04:17:09", "up time as days:hours:minutes:seconds");
    TCellText Cell;
    FormatTotalPercent(Cell, 32.5f);
    Check(Cell.Text.View() == L"33%", "system totals round halves up");
    FormatTotalPercent(Cell, 104);
    Check(Cell.Text.View() == L"100%", "system totals stop at 100%");
}

void TestHeatLevels()
{
    Check(HeatLevel(0) == 1, "no use is the lightest level");
    Check(HeatLevel(0.1f) == 2 && HeatLevel(9) == 2, "up to 9% is the second level");
    Check(HeatLevel(9.1f) == 3 && HeatLevel(19) == 3, "up to 19% is the third level");
    Check(HeatLevel(99) == HeatLevelCount - 1 && HeatLevel(100) == HeatLevelCount, "above 99% is the darkest level");
}

void TestNaturalOrder()
{
    Check(CompareNatural(L"svchost 2", L"svchost 10") < 0, "digits compare as numbers");
    Check(CompareNatural(L"Alpha", L"beta") < 0, "case does not decide the order");
    Check(CompareNatural(L"Same", L"Same") == 0, "equal names compare equal");
}

TProcessRow Process(std::uint32_t Id, std::uint32_t Parent, std::int64_t Started, TProcessGroup Group)
{
    TProcessRow Row{};
    Row.Key = Id;
    Row.ProcessId = Id;
    Row.ParentProcessId = Parent;
    Row.CreateTime = Started;
    Row.Group = Group;
    Row.Groupable = true;
    return Row;
}

void TestProcessChanges()
{
    using namespace std::chrono_literals;
    TProcessChanges Changes;
    std::vector<TProcessChanges::TIndex> Previous;
    const auto Sample = [&](std::chrono::milliseconds Time, std::vector<TProcessRow> Rows, bool Resuming = false) {
        std::vector<TProcessChanges::TIndex> Current;
        for (std::size_t Index = 0; Index < Rows.size(); ++Index) Current.emplace_back(Rows[Index].Key, Index);
        std::ranges::sort(Current);
        Changes.Observe(std::make_shared<const std::vector<TProcessRow>>(std::move(Rows)), Previous, Current,
                        TProcessChanges::TClock::time_point{} + Time, Resuming);
        Previous = std::move(Current);
    };

    auto Old = Process(10, 0, 100, TProcessGroup::Background);
    auto Other = Process(20, 0, 100, TProcessGroup::Background);
    Sample(0s, {Old, Other});
    Check(!Changes.IsNew(10) && Changes.Exited().empty(), "first inventory is unmarked");
    Old.WorkingSet = 123456;
    Sample(1s, {Other, Old});
    Check(!Changes.IsNew(10) && Changes.Exited().empty(), "sample order does not cause changes");
    auto Reused = Process(10, 0, 200, TProcessGroup::Background);
    Reused.Key = 30;
    Sample(2s, {Reused, Other});
    Check(Changes.IsNew(30) && Changes.Exited().size() == 1, "PID reuse shows both identities");
    const auto Saved = Changes.Exited().front().Process;
    Check(Saved->Key == 10 && Saved->Status == TProcessStatus::Exited && Saved->WorkingSet == 123456,
          "exit keeps the final live values");
    Sample(7s, {Reused, Other});
    Check(Changes.IsNew(30) && Changes.Exited().size() == 1, "through five seconds both marks remain");
    Sample(7001ms, {Reused, Other});
    Check(!Changes.IsNew(30) && Changes.Exited().empty() && Saved->WorkingSet == 123456,
          "the next sample drops both marks while a menu can still hold the row");
    Sample(8s, {Other});
    Sample(9s, {Other, Reused});
    Check(Changes.Exited().empty() && !Changes.IsNew(30), "a returning key cannot also be an exit");

    std::vector<TProcessRow> Burst;
    for (unsigned Id = 100; Id < 170; ++Id) Burst.push_back(Process(Id, 0, 1, TProcessGroup::Background));
    Sample(10s, Burst);
    Sample(11s, {});
    Check(!Changes.IsNew(169) && Changes.Exited().size() == 64 && Changes.Exited().front().Process->Key == 106 &&
              Changes.Exited().back().Process->Key == 169,
          "a burst retains only the last 64 exits and clears new marks");

    Sample(12s, {Old, Other});
    Sample(17s, {Other, Reused}, true);
    Check(Changes.IsNew(30) && Changes.Exited().size() == 1 && Changes.Exited().front().Process->Key == 10,
          "resuming within five seconds still highlights changes");
    Sample(617s, {Old, Other}, true);
    Check(!Changes.IsNew(10) && !Changes.IsNew(30) && Changes.Exited().empty(),
          "a long interruption clears old highlights and establishes a fresh inventory");
    Sample(618s, {Other, Reused});
    Check(Changes.IsNew(30) && Changes.Exited().size() == 1 && Changes.Exited().front().Process->Key == 10,
          "the next sample compares against the resumed inventory");
    Sample(630s, {Old, Other});
    Check(Changes.IsNew(10) && Changes.Exited().size() == 1 && Changes.Exited().front().Process->Key == 30,
          "manual refreshes still compare full inventories while paused");
}

void TestProcessHint()
{
    const TServiceRow Services[]{
        {.Name = L"Stopped", .ProcessId = 0},
        {.Name = L"One", .Description = L"First service", .ProcessId = 42},
        {.Name = L"Other", .ProcessId = 43},
        {.Name = L"Two", .Description = L"Two", .ProcessId = 42},
    };
    TProcessRow Row{};
    Row.Text = std::make_shared<TProcessText>(TProcessText{.ImageName = L"Idle"});
    Check(ProcessHint(Row, Services) == L"Idle", "idle has no stopped services or empty sections");
    Row.ProcessId = 42;
    Row.Text = std::make_shared<TProcessText>(TProcessText{
        .ImageName = L"host.exe", .CommandLine = L"host.exe -k test", .ImagePath = L"C:\\host.exe"});
    Check(ProcessHint(Row, Services) == L"host.exe\nCommand line:\n    host.exe -k test\nPath:\n    C:\\host.exe"
                                       L"\nServices:\n    One (First service)\n    Two",
          "name hint includes the command, path and only the process's own services");
    Row.ProcessId = 44;
    Row.Text = std::make_shared<TProcessText>(TProcessText{.ImageName = L"task.exe", .ImagePath = L"C:\\task.exe"});
    Check(ProcessHint(Row, Services) == L"task.exe\nPath:\n    C:\\task.exe", "path remains without command line access");
}

void TestProcessTree()
{
    using enum TProcessGroup;
    TSnapshot Snapshot{};
    Snapshot.Services = std::make_shared<const std::vector<TServiceRow>>();
    Snapshot.Windows = std::make_shared<const std::vector<TWindowRow>>();
    auto Explorer = Process(100, 4, 1, Windows);
    Explorer.Groupable = false;
    Explorer.Explorer = true;
    Snapshot.ProcessesRead = true;
    Snapshot.Processes = std::make_shared<const std::vector<TProcessRow>>(std::vector<TProcessRow>{
        Explorer,
        Process(200, 100, 2, App),        // a browser started from Explorer
        Process(201, 200, 3, Background), // its renderer
        Process(202, 201, 4, Background), // a helper of the renderer
        Process(300, 200, 5, App),        // another app that the browser started
        Process(400, 4, 6, Background),   // an unrelated service host
        Process(500, 200, 1, Background), // names the browser's ID but started before it
    });
    TProcessTree Tree;
    Tree.Build(Snapshot);
    const auto& Entries = Tree.Entries();
    Check(Entries.size() == 5, "five entries: browser, other app, Explorer, service host, older process");
    for (const auto& Entry : Entries) {
        const auto Root = (*Snapshot.Processes)[Entry.Root].ProcessId;
        if (Root == 200) {
            Check(Entry.MemberCount == 3 && Entry.Group == App, "the browser takes in its descendants");
        } else {
            Check(Entry.MemberCount == 1, "other entries hold their own process");
        }
    }
}

void TestSettings()
{
    const auto Folder = std::filesystem::temp_directory_path() / L"TaskMamblerModelTests";
    std::filesystem::create_directories(Folder);
    const auto Path = Folder / L"settings.json";

    TSettings Settings;
    Settings.CompactView = false;
    Settings.FullWindow = TWindowPlacement{-1200, 40, 900, 700, true};
    Settings.DefaultPage = TPageId::Details;
    Settings.UpdateSpeed = TUpdateSpeed::Low;
    Settings.AlwaysOnTop = true;
    Settings.HideWhenMinimized = true;
    Settings.HighlightNewProcesses = false;
    Settings.ShowExitedProcesses = false;
    Settings.AppHistoryBegin = 133'000'000'000'000'000ull;
    Settings.ResourceValues.DiskPercents = true;
    std::swap(Settings.Processes.Columns[2], Settings.Processes.Columns[3]);
    Settings.Processes.Columns[4].Visible = false;
    Settings.Processes.SortColumn = TProcessColumn::Cpu;
    Settings.Processes.SortDescending = true;
    Settings.Details.Columns[1].Width = 123;
    SaveSettings(Path, Settings);
    const auto Loaded = LoadSettings(Path);
    Check(!Loaded.Problem && Loaded.Settings == Settings, "saved settings load unchanged");

    std::ofstream(Path, std::ios::trunc) << "{ not json";
    const auto Broken = LoadSettings(Path);
    Check(Broken.Problem.has_value() && Broken.Settings == TSettings{}, "an unreadable file gives the defaults");

    std::filesystem::remove(Path);
    const auto Missing = LoadSettings(Path);
    Check(!Missing.Problem && Missing.Settings == TSettings{}, "a missing file gives the defaults");
    std::filesystem::remove_all(Folder);
}

void TestResourceShortage()
{
    const auto Shortage = [](int Code) {
        return IsResourceShortage(std::error_code(Code, std::system_category()));
    };
    Check(Shortage(ERROR_NOT_ENOUGH_MEMORY) && Shortage(ERROR_OUTOFMEMORY) && Shortage(ERROR_NO_SYSTEM_RESOURCES) &&
              Shortage(ERROR_COMMITMENT_LIMIT) && Shortage(E_OUTOFMEMORY),
          "exhausted memory and system resources are shortages");
    Check(IsResourceShortage(std::make_error_code(std::errc::resource_unavailable_try_again)),
          "a thread that cannot start is a shortage");
    Check(!Shortage(ERROR_SUCCESS) && !Shortage(ERROR_ACCESS_DENIED) && !Shortage(ERROR_FILE_NOT_FOUND) &&
              !Shortage(E_ACCESSDENIED),
          "refused access and missing objects are no shortages");

    Check(TryWithResources([] {}), "a completed operation is reported");
    Check(!TryWithResources([] { throw std::bad_alloc(); }), "a failed allocation ends the operation");
    Check(!TryWithResources([] { ThrowIfShortage(ERROR_OUTOFMEMORY, "test"); }), "a failed call ends the operation");
    bool Raised = false;
    try {
        TryWithResources([] { throw std::system_error(ERROR_ACCESS_DENIED, std::system_category(), "test"); });
    } catch (const std::system_error&) {
        Raised = true;
    }
    Check(Raised, "other errors pass through");
}

void TestHardwareWorker()
{
    using namespace std::chrono_literals;
    std::promise<void> Started, Release, Next, Retried, Resume;
    auto Gate = Release.get_future();
    std::vector<std::uint64_t> Requests;
    bool Finished = false;
    bool SlowReadTimedOut = false;
    {
        THardwareWorker Worker(false, [&](THardwareSample& Sample, const TSnapshotRequest&, TRefreshTrace&) {
            Requests.push_back(Sample.Sequence);
            if (Sample.Sequence == 1) {
                Started.set_value();
                SlowReadTimedOut = Gate.wait_for(5s) != std::future_status::ready;
            } else if (Sample.Sequence == 3) {
                Next.set_value();
                return false;
            } else if (Sample.Sequence == 4) {
                Retried.set_value();
                Resume.get_future().wait_for(5s);
            }
            return true;
        }, [&] { Finished = true; });
        Worker.Request(1, {});
        Check(Started.get_future().wait_for(5s) == std::future_status::ready, "hardware worker starts");
        Check(!Worker.Latest(), "the first process snapshot can proceed without hardware");
        Worker.Request(2, {});
        Worker.Request(3, {});
        Release.set_value();
        Check(Next.get_future().wait_for(5s) == std::future_status::ready, "hardware recovers after a delay");
        Worker.Request(4, {});
        Check(Retried.get_future().wait_for(5s) == std::future_status::ready, "worker retries a missed reading");
        const auto Sample = Worker.Latest();
        Resume.set_value();
        Check(Sample && Sample->Sequence == 1 && Sample->CaptureTime > 0,
              "a missed reading preserves the last completed sample and its timestamp");
    }
    Check(!SlowReadTimedOut && Requests == std::vector<std::uint64_t>{1, 3, 4},
          "publication stays accessible during a blocked read and only the latest pending tick runs");
    Check(Finished, "shutdown releases resources on the worker");

    std::promise<void> Recovered;
    {
        THardwareWorker Short(false, [&](THardwareSample& Sample, const TSnapshotRequest&, TRefreshTrace&) {
            if (Sample.Sequence == 1) {
                Short.Request(2, {});
                throw std::system_error(ERROR_OUTOFMEMORY, std::system_category(), "hardware test");
            }
            if (Sample.Sequence == 2) {
                Short.Request(3, {});
                throw std::bad_alloc();
            }
            Recovered.set_value();
            return true;
        }, [] {});
        Short.Request(1, {});
        Check(Recovered.get_future().wait_for(5s) == std::future_status::ready,
              "the worker keeps sampling after resource shortages");
        Check(!Short.Latest() || Short.Latest()->Sequence == 3, "samples ended by a shortage are not published");
    }

    std::promise<void> Stopped;
    THardwareWorker Failed(false, [](THardwareSample&, const TSnapshotRequest&, TRefreshTrace&) -> bool {
        throw std::runtime_error("hardware test");
    }, [&] { Stopped.set_value(); });
    Failed.Request(1, {});
    Check(Stopped.get_future().wait_for(5s) == std::future_status::ready, "cleanup also runs after a failed read");
    bool Reported = false;
    try {
        Failed.Latest();
    } catch (const std::runtime_error&) {
        Reported = true;
    }
    Check(Reported, "hardware collection errors reach the snapshot worker");
}

void TestHardwareMerge()
{
    using namespace std::chrono_literals;
    const auto Now = std::chrono::steady_clock::now();
    std::uint64_t Last = 0;
    TSystemSample First{};
    TProcessRow Idle{};
    MergeHardware(First, {}, &Idle, nullptr, nullptr, Last, Now);
    Check(!First.HardwareAvailable && !First.HardwareSampled && !Idle.UtilityAvailable, "no invented first reading");

    THardwareSample Sample{};
    Sample.Sequence = 3;
    Sample.CaptureTime = 500;
    Sample.Started = Now - 4s;
    Sample.Disks.resize(1);
    Sample.Utility = 0.5f;
    Sample.GpuByProcessId[7].Gpu.Utilization = 0.25f;
    Sample.GpuByProcessId[8].Gpu.Utilization = 0.75f;
    TProcessRow Rows[2]{};
    Rows[0].ProcessId = 7;
    Rows[0].CreateTime = 400;
    Rows[0].CpuUtility = 0.25f;
    Rows[1].ProcessId = 8;
    Rows[1].CreateTime = 501;
    TSystemSample Current{};
    MergeHardware(Current, Rows, &Idle, &Sample, &First, Last, Now);
    Check(Current.HardwareSampled && Rows[0].Gpu == 0.25f && !Rows[0].AdapterMemoryAvailable &&
          Rows[0].CpuUtility == 0.125f && Idle.CpuUtility == 0.5f, "a Low-speed reading is usable");
    Check(!Rows[1].AdapterAvailable && Rows[1].Gpu == 0, "a reused PID cannot inherit GPU readings");
    TSystemSample Repeated{};
    MergeHardware(Repeated, {}, nullptr, &Sample, &Current, Last, Now);
    Check(Repeated.HardwareAvailable && !Repeated.HardwareSampled, "a repeated sample does not advance device graphs");
    Sample.Sequence++;
    Sample.Disks.resize(2);
    TSystemSample Stale{};
    TProcessRow NewRows[1]{};
    MergeHardware(Stale, NewRows, nullptr, &Sample, &Repeated, Last, Now + 2s);
    Check(!Stale.HardwareAvailable && !Stale.HardwareSampled && Stale.Disks.size() == 1 &&
          !NewRows[0].UtilityAvailable && !NewRows[0].AdapterAvailable, "late readings preserve the last device layout");
    Sample.Started = Now + 2s;
    Sample.Sequence++;
    Sample.GpuMemory = true;
    TSystemSample Restored{};
    MergeHardware(Restored, NewRows, nullptr, &Sample, &Stale, Last, Now + 2s);
    Check(Restored.HardwareSampled && Restored.Disks.size() == 2 && NewRows[0].AdapterMemoryAvailable,
          "fresh readings resume with the new devices");
}

void TestWaitChains()
{
    using enum TWaitNodeType;
    using enum TWaitVerdict;
    const auto Waiter = [](std::uint32_t ProcessId, std::uint32_t ThreadId) {
        return TWaitNode{Thread, ProcessId, ThreadId};
    };
    const TWaitNode Lock{Other, 0, 0}, Socket{NetworkIo, 0, 0};
    const auto Verdict = [](std::initializer_list<TWaitChain> Chains) {
        return AnalyzeWaitChains(std::vector<TWaitChain>(Chains));
    };

    Check(Verdict({{{Waiter(10, 1)}}, {}}).Verdict == Running, "single threads are running");
    Check(Verdict({{{Waiter(10, 1), Lock, Waiter(10, 2)}}}).Verdict == ThreadsWaiting,
          "a wait inside the process is a waiting thread");
    Check(Verdict({{{Waiter(10, 1), Socket}}}).Verdict == ThreadsWaitingNetworkIo,
          "a socket wait is network I/O");
    const auto ForProcess = Verdict({{{Waiter(10, 1), Lock, Waiter(20, 5), Lock}}});
    Check(ForProcess.Verdict == WaitingForProcess && ForProcess.OtherProcessId == 20,
          "a wait for another process names it");
    const auto ForNetwork = Verdict({{{Waiter(10, 1), Lock, Waiter(20, 5), Socket}}});
    Check(ForNetwork.Verdict == WaitingForProcessNetworkIo && ForNetwork.OtherProcessId == 20,
          "another process's network I/O names it");

    const TWaitChain OwnCycle{{Waiter(10, 1), Lock, Waiter(10, 2), Lock, Waiter(10, 1)}, true};
    Check(Verdict({OwnCycle}).Verdict == Deadlocked, "a cycle in the process is a deadlock");
    Check(CycleStart(OwnCycle) == 0, "the cycle begins at the first thread it returns to");
    const TWaitChain SharedCycle{{Waiter(10, 1), Lock, Waiter(20, 2), Lock, Waiter(10, 1)}, true};
    Check(Verdict({SharedCycle}).Verdict == DeadlockedWithProcesses, "a cycle with other processes");
    const TWaitChain ForeignCycle{{Waiter(10, 1), Lock, Waiter(20, 2), Lock, Waiter(20, 3), Lock, Waiter(20, 2)}, true};
    const auto Foreign = Verdict({ForeignCycle});
    Check(Foreign.Verdict == WaitingForDeadlockedProcess && Foreign.OtherProcessId == 20,
          "a wait for a deadlocked process names it");
    Check(CycleStart(ForeignCycle) == 2, "the threads before the cycle stay black");
    const TWaitChain ForeignCycles{{Waiter(10, 1), Lock, Waiter(20, 2), Lock, Waiter(30, 3), Lock, Waiter(20, 2)}, true};
    Check(Verdict({ForeignCycles}).Verdict == WaitingForDeadlockedProcesses, "a wait for several deadlocked processes");

    const auto First = Verdict({{{Waiter(10, 1), Lock, Waiter(20, 5)}}, {{Waiter(10, 2), Lock, Waiter(30, 6)}}});
    Check(First.OtherProcessId == 20, "the first chain wins a tie");
    Check(Verdict({{{Waiter(10, 1), Lock, Waiter(20, 5)}}, OwnCycle}).Verdict == Deadlocked,
          "the highest verdict wins");
}

} // namespace
} // namespace TaskMambler

int main()
{
    using namespace TaskMambler;
    TestCommandLine();
    TestTaskManagerDefault();
    TestFormats();
    TestHeatLevels();
    TestNaturalOrder();
    TestProcessChanges();
    TestProcessHint();
    TestProcessTree();
    TestSettings();
    TestWaitChains();
    TestResourceShortage();
    TestHardwareWorker();
    TestHardwareMerge();
    std::printf(Failures ? "%d checks failed\n" : "all checks passed\n", Failures);
    return Failures;
}
