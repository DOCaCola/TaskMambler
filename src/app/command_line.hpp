#pragma once
#include "sample/sample_system.hpp"
#include "system/administrator_start.hpp"
#include "system/task_manager.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace TaskMambler {

enum class TLaunchMode { Normal, Startup, LowMemory, MemoryPressure };

constexpr bool IsRecovery(TLaunchMode Mode)
{
    return Mode == TLaunchMode::LowMemory || Mode == TLaunchMode::MemoryPressure;
}

// A start by the scheduled task of Always start as administrator. The start that ran the task
// has already checked the memory and read the startup chords.
struct TAdministratorLaunch {
    bool ResetSettings = false;
    bool ShowSoftwareGpus = false;
};

struct TCommandLine {
    std::optional<TTaskManagerAction> TaskManagerAction;
    // Turns Always start as administrator on or off.
    std::optional<bool> ChangeAdministratorStart;
    std::optional<TAdministratorLaunch> AdministratorLaunch;
    TLaunchMode Mode = TLaunchMode::Normal;
    bool TaskManagerLaunch = false;
    bool UseSample = false;
    TSampleOptions Sample;
    bool Measure = false;
    std::optional<std::uint32_t> MeasureSeconds;
    bool MeasureTrend = false;
    std::optional<std::filesystem::path> SettingsPath;

    // Sample runs must never expose live processes. A trend benchmark needs the
    // normal window, and explicit recovery requests already chose their metric.
    bool CheckLowMemory() const
    {
        return !TaskManagerAction && !ChangeAdministratorStart && !AdministratorLaunch && !UseSample &&
               !MeasureTrend && !IsRecovery(Mode);
    }
    // Whether Always start as administrator applies. Tests, recovery and runs with their own
    // settings file keep the rights they were started with.
    bool FollowsAdministratorStart() const
    {
        return !AdministratorLaunch && !UseSample && !Measure && !SettingsPath && !IsRecovery(Mode);
    }
};

struct TUsageError {
    std::wstring Message;
};

// Includes argv[0]. A forwarded command line starts after our own options.
TCommandLine ParseCommandLine(const wchar_t* CommandLine);
extern const std::wstring_view Usage;
inline constexpr auto MakeDefaultTaskManagerSwitch = L"--make-default-task-manager";
inline constexpr auto RestoreTaskManagerSwitch = L"--restore-windows-task-manager";
inline constexpr auto EnableAdministratorStartSwitch = L"--enable-administrator-start";
inline constexpr auto DisableAdministratorStartSwitch = L"--disable-administrator-start";

// The two words that a start hands to the scheduled task.
std::wstring AdministratorLaunchPage(TLaunchMode Mode);
std::wstring AdministratorLaunchChord(const TAdministratorLaunch& Launch);

} // namespace TaskMambler
