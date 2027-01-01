#pragma once
#include "model/snapshot.hpp"
#include "model/ui_text.hpp"
#include "model/task_actions.hpp"
#include <dcl/component.hpp>
#include <windows.h>
#include <span>
#include <string>
#include <string_view>

namespace TaskMambler {

// The title of Task Mambler's message boxes and task dialogs.
inline const std::wstring_view AppTitle = UiText(IDS_TASK_MAMBLER);

// Ends the given snapshot processes. A process that ended already counts as ended. A
// failure is reported in a message box owned by the window Owner.
void EndTasks(HWND Owner, ITaskActions& Actions, const TSnapshot& Snapshot, std::span<const std::size_t> Processes);

// The confirmation of a command: a task dialog with an instruction, an optional content text, one
// action button and Cancel, which Decline can name differently. Returns whether the user chose the
// action.
bool ConfirmCommand(HWND Owner, const wchar_t* Instruction, const wchar_t* Content, const wchar_t* Action,
                    const wchar_t* Decline = nullptr);

// The confirmation of ending a process that Windows cannot run without: the Shut down button is
// available once the user checked that unsaved data is abandoned.
bool ConfirmEndingSystemProcess(HWND Owner, std::wstring_view ProcessName);

// The report of a failed command, for example "Unable to change priority", with the reason below.
// Does nothing for a completed command.
void ReportFailure(HWND Owner, std::wstring_view Instruction, TActionResult Result);

// The words of Search online for a process.
std::wstring SearchWords(const TProcessRow& Process);

// Whether Efficiency mode applies to the process. The application refuses it for the processes
// Windows needs, so the kernel's processes, the processes whose end stops Windows and Task
// Mambler itself are left out.
bool EfficiencyModeAvailable(const TProcessRow& Process);

// Turns Efficiency mode on or off for the process, the opposite of its current state. Before
// turning it on, asks when Confirm is set. A failure is reported in a message box owned by Owner.
// Returns whether the action ran.
bool ToggleEfficiencyMode(HWND Owner, ITaskActions& Actions, const TProcessRow& Process, bool Confirm);

} // namespace TaskMambler
