#include "app/command_line.hpp"
#include "app/com_apartment.hpp"
#include "app/main_form.hpp"
#include "app/measurement.hpp"
#include "app/options_form.hpp"
#include "app/recovery_form.hpp"
#include "app/single_instance.hpp"
#include "app/task_commands.hpp"
#include "model/monitor_model.hpp"
#include "model/settings.hpp"
#include "model/text.hpp"
#include "sample/sample_system.hpp"
#include "system/administrator_start.hpp"
#include "system/recovery_source.hpp"
#include "system/standard_access.hpp"
#include "system/windows_system.hpp"
#include <shlwapi.h>
#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>

namespace TaskMambler {
namespace {

// Measurement runs are unattended, so they report to standard error instead of a message box.
void ReportProblem(std::wstring_view Message, bool Unattended)
{
    if (Unattended)
        std::fwprintf(stderr, L"%.*s\n", static_cast<int>(Message.size()), Message.data());
    else
        MessageBoxW(nullptr, std::wstring(Message).c_str(), L"Task Mambler", MB_OK | MB_ICONWARNING);
}

// Hands this start to the scheduled task. Returns whether the start is over, because the
// elevated window opened or the user chose not to go on without administrator rights.
bool StartAsAdministrator(TSingleInstance& Instance, TLaunchMode Mode, const TAdministratorLaunch& Launch)
{
    const TComApartment Apartment;
    Instance.HandOver();
    const auto Result = RunAdministratorStart(AdministratorLaunchPage(Mode), AdministratorLaunchChord(Launch),
                                              [&] { return Instance.OpenedElsewhere(); });
    if (SUCCEEDED(Result)) {
        // Task Scheduler started the window, so only this process can bring it to the front.
        Instance.ActivateRunning();
        return true;
    }
    if (!ConfirmCommand(nullptr, UiText(IDS_ADMIN_START_FAILED).data(),
                        FormatUiText(IDS_ADMIN_START_FAILED_TEXT, static_cast<unsigned>(Result)).c_str(),
                        UiText(IDS_CONTINUE_STANDARD).data()))
        return true;
    // The elevated window can still have opened while the question was shown.
    return Instance.ActivateRunning();
}

int Run(const TCommandLine& CommandLine, int ShowCommand)
{
    std::optional<TMeasurement> Measurement;
    if (CommandLine.Measure) Measurement.emplace(stdout);

    // Recovery needs no Shell lookup or settings file. An explicit path still
    // separates test instances from the user's session.
    auto SettingsPath = CommandLine.SettingsPath.value_or(std::filesystem::path{});
    if (SettingsPath.empty() && !IsRecovery(CommandLine.Mode)) SettingsPath = DefaultSettingsPath();
    // Measurement runs are tests and run beside the user's instance.
    std::optional<TSingleInstance> Instance;
    if (!CommandLine.Measure) {
        Instance.emplace(SettingsPath, CommandLine.Mode);
        if (Instance->ActivateRunning()) return 0;
    }
    if (IsRecovery(CommandLine.Mode))
        return RunRecovery(CommandLine.Mode, Instance ? &*Instance : nullptr, Measurement ? &*Measurement : nullptr,
                           CommandLine.MeasureSeconds);

    // The startup chords. Ctrl+Alt+Shift starts with the default settings, which replace the
    // stored ones on exit. Otherwise Ctrl+Alt+G, or Ctrl+Alt+7 on the number pad, also lists the
    // GPU adapters that are not hardware.
    const auto Held = [](int Key) { return GetKeyState(Key) < 0; };
    TAdministratorLaunch Launch;
    if (CommandLine.AdministratorLaunch) {
        Launch = *CommandLine.AdministratorLaunch;
    } else {
        Launch.ResetSettings = Held(VK_SHIFT) && Held(VK_MENU) && Held(VK_CONTROL);
        Launch.ShowSoftwareGpus =
            !Launch.ResetSettings && (Held('G') || Held(VK_NUMPAD7)) && Held(VK_MENU) && Held(VK_CONTROL);
    }
    if (CommandLine.FollowsAdministratorStart() && AdministratorStartRegistered() && !RunsAsAdministrator() &&
        StartAsAdministrator(*Instance, CommandLine.Mode, Launch))
        return 0;

    // Nobody approves the single start by the scheduled task, so it must not lend its rights to
    // whoever redirects the settings folder.
    const bool LimitSettings = CommandLine.AdministratorLaunch && RunsAsAdministrator();
    const auto Load = [&] {
        std::optional<TStandardUserAccess> Access;
        if (LimitSettings) Access.emplace();
        return LoadSettings(SettingsPath);
    };
    const auto Loaded = Launch.ResetSettings ? TSettingsLoad{} : Load();
    if (Loaded.Problem)
        ReportProblem(std::format(L"The settings in {} could not be read and are reset to the defaults.\n\n{}",
                                  SettingsPath.wstring(), *Loaded.Problem),
                      CommandLine.Measure);

    // The system outlives the form, whose snapshot thread uses it.
    std::optional<TSampleSystem> Sample;
    std::optional<TWindowsSystem> Windows;
    if (CommandLine.UseSample)
        Sample.emplace(CommandLine.Sample);
    else
        Windows.emplace(Launch.ShowSoftwareGpus, CommandLine.Measure);
    ISnapshotSource& Source = Sample ? static_cast<ISnapshotSource&>(*Sample) : *Windows;
    ITaskActions& Actions = Sample ? static_cast<ITaskActions&>(*Sample) : *Windows;
    TMonitorModel Model;
    TComApartment Apartment;
    Dcl::TUiContext Context;
    Dcl::TApplication Application(Context);
    // The tooltips keep the tooltip control's default delays, which follow the double-click time:
    // a tip shows after it and hides ten times as long after showing. The control shows the next
    // element's tip 20 ms after the previous one hid.
    const auto DoubleClickTime = static_cast<int>(GetDoubleClickTime());
    Application.SetHintPause(DoubleClickTime);
    Application.SetHintHidePause(10 * DoubleClickTime);
    Application.SetHintShortPause(20);
    const auto Adapter = DclForm_MainForm::MakeAdapter<TMainForm>();
    Dcl::TCompiledFormLoadOptions Options;
    Options.RuntimeAdapter = &Adapter;
    auto Form = DclForm_MainForm::Load(Context, Options);
    auto& MainForm = dynamic_cast<TMainForm&>(Form.GetRoot());

    // The sample always models an ordinary user, even when Task Mambler itself is elevated.
    const bool Administrator = Windows ? Windows->Administrator() : RunsAsAdministrator();
    std::optional<TRelaunch> Relaunch;
    if (!Administrator) {
        // Name the settings file so an administrator account other than the user's keeps the user's settings.
        const auto Arguments = !CommandLine.AdministratorLaunch            ? PathGetArgsW(GetCommandLineW())
                               : CommandLine.Mode == TLaunchMode::Startup ? L"/Startup"
                                                                          : L"";
        Relaunch.emplace(SettingsPath, Arguments,
                         CommandLine.FollowsAdministratorStart() ? std::optional<std::wstring>(Arguments) : std::nullopt,
                         Instance ? &*Instance : nullptr);
        if (!CommandLine.SettingsPath)
            Relaunch->Parameters = std::format(L"--settings \"{}\" {}", SettingsPath.wstring(), Relaunch->Parameters);
    }
    MainForm.Start(Loaded.Settings, Source, Actions, Model, Application, Measurement ? &*Measurement : nullptr,
                   std::move(Relaunch), CommandLine.Mode == TLaunchMode::Startup);
    MainForm.Present(ShowCommand, CommandLine.TaskManagerLaunch || CommandLine.AdministratorLaunch ||
                                      CommandLine.Mode == TLaunchMode::Startup);
    if (Instance) Instance->Publish(MainForm.GetHandle());
    // Present painted the window.
    if (Measurement) Measurement->LogFirstPaint();
    if (CommandLine.MeasureTrend) Measurement->LogTrendRepaint(GraphRendering(Loaded.Settings));
    if (CommandLine.MeasureSeconds) MainForm.CloseAfter(*CommandLine.MeasureSeconds * 1000);

    const auto Result = Application.Run(MainForm);
    if (const auto Error = Application.GetLastException()) std::rethrow_exception(Error);
    std::optional<TStandardUserAccess> Access;
    if (LimitSettings) Access.emplace();
    SaveSettings(SettingsPath, MainForm.CurrentSettings());
    return Result;
}

} // namespace
} // namespace TaskMambler

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int ShowCommand)
{
    using namespace TaskMambler;
    TCommandLine CommandLine;
    try {
        CommandLine = ParseCommandLine(GetCommandLineW());
        if (CommandLine.TaskManagerAction) return ConfirmTaskManagerChange(*CommandLine.TaskManagerAction);
        if (CommandLine.ChangeAdministratorStart)
            return ConfirmAdministratorStartChange(*CommandLine.ChangeAdministratorStart);
        // Choose the instance before a second launch can wake the full window.
        if (CommandLine.CheckLowMemory() && LowMemoryAtStartup()) CommandLine.Mode = TLaunchMode::LowMemory;
        return Run(CommandLine, ShowCommand);
    } catch (const TUsageError& Error) {
        ReportProblem(std::format(L"{}\n\n{}", Error.Message, Usage), false);
        return 2;
    } catch (const std::exception& Error) {
        ReportProblem(std::format(L"Task Mambler stopped: {}", WidenUtf8(Error.what())), CommandLine.Measure);
        return 1;
    }
}
