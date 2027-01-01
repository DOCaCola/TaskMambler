#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace TaskMambler {

enum class TTaskManagerDefault { Windows, ThisCopy, Other, Unknown };

enum class TTaskManagerAction { MakeDefault, Restore };

constexpr std::optional<TTaskManagerAction> TaskManagerActionFor(TTaskManagerDefault Owner)
{
    if (Owner == TTaskManagerDefault::Windows) return TTaskManagerAction::MakeDefault;
    if (Owner == TTaskManagerDefault::ThisCopy) return TTaskManagerAction::Restore;
    return std::nullopt;
}

std::wstring CurrentExecutablePath();

// Only an exact path, optionally quoted, belongs to this copy. Never interpret
// another program's command line or expand it in the current user's environment.
TTaskManagerDefault TaskManagerOwner(std::wstring_view Command, std::wstring_view Executable);
TTaskManagerDefault ReadTaskManagerDefault();
// Rechecks ownership in the same transaction as the change. Returns a Win32 error.
unsigned long ChangeTaskManagerDefault(TTaskManagerAction Action);

} // namespace TaskMambler
