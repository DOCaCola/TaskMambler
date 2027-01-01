#include "app/command_line.hpp"
#include <windows.h>
#include <shellapi.h>
#include <cerrno>
#include <cwchar>
#include <format>
#include <limits>
#include <memory>
#include <span>

namespace TaskMambler {

const std::wstring_view Usage =
    L"Options:\n"
    L"  --sample                     show generated sample data instead of this computer's\n"
    L"  --sample-seed <number>       seed of the sample data (default 1), implies --sample\n"
    L"  --sample-processes <number>  number of sample processes (default 250), implies --sample\n"
    L"  --measure                    log resource figures per refresh to standard output\n"
    L"  --measure-seconds <number>   measure, then close after the given time\n"
    L"  --measure-trend              measure, and time trend graph repaints after the first frame\n"
    L"  --settings <path>            read and write the settings in the given file\n"
    L"  /Startup                     show the Startup page in the new or running window\n"
    L"  -lm, --low-memory            show processes by private working set\n"
    L"  -mp, --memory-pressure       show processes by commit size";

namespace {

std::uint64_t ParseNumber(const std::wstring& Option, const wchar_t* Text,
                          std::uint64_t Maximum = std::numeric_limits<std::uint64_t>::max())
{
    if (!Text) throw TUsageError{std::format(L"{} needs a value.", Option)};
    const std::wstring_view Value(Text);
    if (Value.empty() || Value.find_first_not_of(L"0123456789") != Value.npos)
        throw TUsageError{std::format(L"{} needs an unsigned number.", Option)};
    errno = 0;
    const auto Number = std::wcstoull(Text, nullptr, 10);
    if (errno == ERANGE || Number > Maximum)
        throw TUsageError{std::format(L"{} is out of range.", Option)};
    return Number;
}

// A command prompt can pass the original command exactly as typed, without .exe.
bool IsTaskManagerCommand(const std::wstring& Option)
{
    if (Option.starts_with(L'-')) return false;
    const auto Name = std::filesystem::path(Option).filename();
    return _wcsicmp(Name.c_str(), L"taskmgr") == 0 || _wcsicmp(Name.c_str(), L"taskmgr.exe") == 0;
}

// Windows uses /0 through /11 to identify the launch source.
bool IsLaunchSource(std::wstring_view Option)
{
    return (Option.size() == 2 && Option.front() == L'/' && Option.back() >= L'0' && Option.back() <= L'9') ||
           Option == L"/10" || Option == L"/11";
}

constexpr auto NormalPage = L"normal";
constexpr auto StartupPage = L"startup";
constexpr auto NoChord = L"none";
constexpr auto ResetChord = L"reset-settings";
constexpr auto SoftwareGpusChord = L"software-gpus";

// Any program of the user can run the scheduled task with words of its choice. Only the words
// that Task Mambler hands over are accepted, and nothing may follow them.
void ParseAdministratorLaunch(std::span<wchar_t* const> Words, TCommandLine& Result)
{
    const TUsageError Invalid{L"The administrator start request is not valid."};
    if (Words.size() != 2) throw Invalid;
    const std::wstring_view Page(Words[0]), Chord(Words[1]);
    if (Page == StartupPage)
        Result.Mode = TLaunchMode::Startup;
    else if (Page != NormalPage)
        throw Invalid;
    auto& Launch = Result.AdministratorLaunch.emplace();
    Launch.ResetSettings = Chord == ResetChord;
    Launch.ShowSoftwareGpus = Chord == SoftwareGpusChord;
    if (!Launch.ResetSettings && !Launch.ShowSoftwareGpus && Chord != NoChord) throw Invalid;
}

} // namespace

std::wstring AdministratorLaunchPage(TLaunchMode Mode)
{
    return Mode == TLaunchMode::Startup ? StartupPage : NormalPage;
}

std::wstring AdministratorLaunchChord(const TAdministratorLaunch& Launch)
{
    return Launch.ResetSettings ? ResetChord : Launch.ShowSoftwareGpus ? SoftwareGpusChord : NoChord;
}

TCommandLine ParseCommandLine(const wchar_t* CommandLine)
{
    int Count = 0;
    const std::unique_ptr<wchar_t*, decltype(&LocalFree)> Arguments(
        CommandLineToArgvW(CommandLine, &Count), LocalFree);
    if (!Arguments) throw std::bad_alloc();
    const std::span Values(Arguments.get(), static_cast<std::size_t>(Count));
    TCommandLine Result;
    // An interactive maintenance request must stand alone. It can never be forwarded by a
    // redirected launch or combined with a settings path.
    if (Values.size() == 2) {
        const std::wstring_view Option(Values[1]);
        if (Option == MakeDefaultTaskManagerSwitch) Result.TaskManagerAction = TTaskManagerAction::MakeDefault;
        if (Option == RestoreTaskManagerSwitch) Result.TaskManagerAction = TTaskManagerAction::Restore;
        if (Option == EnableAdministratorStartSwitch) Result.ChangeAdministratorStart = true;
        if (Option == DisableAdministratorStartSwitch) Result.ChangeAdministratorStart = false;
        if (Result.TaskManagerAction || Result.ChangeAdministratorStart) return Result;
    }
    if (Values.size() > 1 && std::wstring_view(Values[1]) == AdministratorStartSwitch) {
        ParseAdministratorLaunch(Values.subspan(2), Result);
        return Result;
    }
    const auto Select = [&](TLaunchMode Mode) {
        if (Result.Mode != TLaunchMode::Normal && Result.Mode != Mode)
            throw TUsageError{L"Choose only one of Startup, low memory and memory pressure."};
        Result.Mode = Mode;
    };
    for (std::size_t Index = 1; Index < Values.size(); ++Index) {
        const std::wstring Option = Values[Index];
        const wchar_t* Next = Index + 1 < Values.size() ? Values[Index + 1] : nullptr;
        const auto Matches = [&](const wchar_t* Name) { return _wcsicmp(Option.c_str(), Name) == 0; };
        if (!Result.TaskManagerLaunch && IsTaskManagerCommand(Option)) {
            Result.TaskManagerLaunch = true;
        } else if (Matches(L"/Startup") || Matches(L"-startup") || Matches(L"--startup")) {
            Select(TLaunchMode::Startup);
        } else if (Matches(L"-lm") || Matches(L"--low-memory")) {
            Select(TLaunchMode::LowMemory);
        } else if (Matches(L"-mp") || Matches(L"--memory-pressure")) {
            Select(TLaunchMode::MemoryPressure);
        } else if (IsLaunchSource(Option) || Matches(L"-d") || Matches(L"/d") || Matches(L"--disable-xaml")) {
            // Launch sources need no action. Task Mambler already uses the classic interface.
            continue;
        } else if (Result.TaskManagerLaunch) {
            // Keep forwarded arguments out of Task Mambler's settings and measurement options.
            throw TUsageError{std::format(L"Unknown Task Manager option {}.", Option)};
        } else if (Option == L"--sample") {
            Result.UseSample = true;
        } else if (Option == L"--sample-seed") {
            Result.UseSample = true;
            Result.Sample.Seed = ParseNumber(Option, Next);
            ++Index;
        } else if (Option == L"--sample-processes") {
            Result.UseSample = true;
            Result.Sample.ProcessCount = static_cast<std::uint32_t>(ParseNumber(Option, Next, UINT32_MAX));
            ++Index;
        } else if (Option == L"--measure") {
            Result.Measure = true;
        } else if (Option == L"--measure-seconds") {
            Result.Measure = true;
            Result.MeasureSeconds = static_cast<std::uint32_t>(ParseNumber(Option, Next, USER_TIMER_MAXIMUM / 1000));
            if (!*Result.MeasureSeconds) throw TUsageError{L"Measurement time must be positive."};
            ++Index;
        } else if (Option == L"--measure-trend") {
            Result.Measure = true;
            Result.MeasureTrend = true;
        } else if (Option == L"--settings") {
            if (!Next || !*Next) throw TUsageError{std::format(L"{} needs a value.", Option)};
            Result.SettingsPath = Next;
            ++Index;
        } else {
            throw TUsageError{std::format(L"Unknown option {}.", Option)};
        }
    }
    if (IsRecovery(Result.Mode) && (Result.UseSample || Result.MeasureTrend))
        throw TUsageError{L"Recovery requires live process data and has no trend graphs."};
    return Result;
}

} // namespace TaskMambler
