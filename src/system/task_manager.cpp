#include "system/task_manager.hpp"
#include "system/handles.hpp"
#include <ktmw32.h>
#include <filesystem>

namespace TaskMambler {
namespace {

constexpr auto TaskManagerKey =
    LR"(SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\taskmgr.exe)";

TTaskManagerDefault ReadOwner(HKEY Key)
{
    using enum TTaskManagerDefault;
    DWORD Filter = 0;
    DWORD Size = sizeof(Filter);
    const auto FilterResult = RegGetValueW(Key, nullptr, L"UseFilter", RRF_RT_REG_DWORD, nullptr, &Filter, &Size);
    if (FilterResult != ERROR_FILE_NOT_FOUND &&
        (FilterResult != ERROR_SUCCESS || Size != sizeof(Filter) || Filter != 0))
        return Unknown;

    // Read the complete value, including any embedded nulls. A malformed value
    // must never be treated as an absent entry or as a matching path prefix.
    std::wstring Command(32768, L'\0');
    Size = static_cast<DWORD>(Command.size() * sizeof(wchar_t));
    DWORD Type = 0;
    const auto Result = RegQueryValueExW(Key, L"Debugger", nullptr, &Type,
                                         reinterpret_cast<BYTE*>(Command.data()), &Size);
    if (Result == ERROR_FILE_NOT_FOUND) return Windows;
    if (Result != ERROR_SUCCESS || Type != REG_SZ || Size % sizeof(wchar_t)) return Unknown;
    Command.resize(Size / sizeof(wchar_t));
    if (!Command.empty() && Command.back() == L'\0') Command.pop_back();
    return TaskManagerOwner(Command, CurrentExecutablePath());
}

} // namespace

std::wstring CurrentExecutablePath()
{
    std::wstring Path(MAX_PATH, L'\0');
    for (;;) {
        const auto Length = GetModuleFileNameW(nullptr, Path.data(), static_cast<DWORD>(Path.size()));
        if (!Length) ThrowLastError("GetModuleFileNameW");
        if (Length < Path.size()) {
            Path.resize(Length);
            return Path;
        }
        Path.resize(Path.size() * 2);
    }
}

TTaskManagerDefault TaskManagerOwner(std::wstring_view Command, std::wstring_view Executable)
{
    using enum TTaskManagerDefault;
    if (Command.empty()) return Windows;
    if (Command.find(L'\0') != Command.npos) return Unknown;
    if (Command.size() >= 2 && Command.front() == L'"' && Command.back() == L'"')
        Command = Command.substr(1, Command.size() - 2);
    if (Command.size() != Executable.size() || Command.empty()) return Other;
    const int Length = static_cast<int>(Command.size());
    return CompareStringOrdinal(Command.data(), Length, Executable.data(), Length, TRUE) == CSTR_EQUAL
               ? ThisCopy : Other;
}

TTaskManagerDefault ReadTaskManagerDefault()
{
    HKEY Key;
    const auto Result = RegOpenKeyExW(HKEY_LOCAL_MACHINE, TaskManagerKey, 0, KEY_QUERY_VALUE, &Key);
    if (Result == ERROR_FILE_NOT_FOUND) return TTaskManagerDefault::Windows;
    if (Result != ERROR_SUCCESS) return TTaskManagerDefault::Unknown;
    const TRegistryKey Opened(Key);
    return ReadOwner(Opened.get());
}

unsigned long ChangeTaskManagerDefault(TTaskManagerAction Action)
{
    const auto Transaction = CreateTransaction(nullptr, nullptr, 0, 0, 0, 0, nullptr);
    if (Transaction == INVALID_HANDLE_VALUE) return GetLastError();
    const TUniqueHandle Pending(Transaction);
    HKEY Key;
    constexpr auto Access = KEY_QUERY_VALUE | KEY_SET_VALUE;
    const bool Install = Action == TTaskManagerAction::MakeDefault;
    const auto Result = Install
        ? RegCreateKeyTransactedW(HKEY_LOCAL_MACHINE, TaskManagerKey, 0, nullptr, REG_OPTION_NON_VOLATILE, Access,
                                  nullptr, &Key, nullptr, Pending.get(), nullptr)
        : RegOpenKeyTransactedW(HKEY_LOCAL_MACHINE, TaskManagerKey, 0, Access, &Key, Pending.get(), nullptr);
    if (Result == ERROR_FILE_NOT_FOUND) return ERROR_REVISION_MISMATCH;
    if (Result != ERROR_SUCCESS) return Result;
    const TRegistryKey Opened(Key);
    if (TaskManagerActionFor(ReadOwner(Opened.get())) != Action) return ERROR_REVISION_MISMATCH;
    if (Install) {
        const auto Path = CurrentExecutablePath();
        // A copy renamed to taskmgr.exe would redirect its own launches.
        if (_wcsicmp(std::filesystem::path(Path).filename().c_str(), L"taskmgr.exe") == 0) return ERROR_INVALID_NAME;
        const auto Command = L'"' + Path + L'"';
        if (Command.size() >= 32768) return ERROR_FILENAME_EXCED_RANGE;
        const auto Size = static_cast<DWORD>((Command.size() + 1) * sizeof(wchar_t));
        if (const auto Error = RegSetValueExW(Opened.get(), L"Debugger", 0, REG_SZ,
                                             reinterpret_cast<const BYTE*>(Command.c_str()), Size))
            return Error;
    } else if (const auto Error = RegDeleteValueW(Opened.get(), L"Debugger")) {
        return Error;
    }
    return CommitTransaction(Pending.get()) ? ERROR_SUCCESS : GetLastError();
}

} // namespace TaskMambler
