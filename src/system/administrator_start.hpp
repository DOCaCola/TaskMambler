#pragma once
#include <windows.h>
#include <functional>
#include <string>

namespace TaskMambler {

// Always start as administrator uses an on-demand scheduled task of the user's account, which an
// administrator approves once. The task holds the authority. A value under HKEY_LOCAL_MACHINE,
// written before the task and removed after it, tells an ordinary start without asking Task
// Scheduler that the option is on, and tells the uninstaller which tasks to check.
enum class TAdministratorStart {
    Off,
    On,
    Broken,  // belongs to this copy but is incomplete or was changed
    Foreign, // the task belongs to another copy or program
    Unknown, // the task cannot be read
};

// Why the option cannot be turned on here.
enum class TAdministratorStartLimit { None, UnprotectedCopy, Account };

// The arguments of the task's action. Task Scheduler fills in the two words of a start.
inline constexpr auto AdministratorStartSwitch = L"--administrator-start";
inline constexpr auto AdministratorStartArguments = L"--administrator-start $(Arg0) $(Arg1)";

// The security identifier of this process's account as text.
std::wstring CurrentAccountId();
// Whether this copy is registered for the account. Reads one registry value.
bool AdministratorStartRegistered();
// The functions below need a COM apartment.
TAdministratorStart ReadAdministratorStart();
TAdministratorStartLimit AdministratorStartLimit();
// Needs administrator rights. Checks the current state again before it changes anything.
HRESULT ChangeAdministratorStart(bool Enable);
// Runs the task in this session and waits until Opened reports the window.
HRESULT RunAdministratorStart(const std::wstring& Page, const std::wstring& Chord,
                              const std::function<bool()>& Opened);

} // namespace TaskMambler
