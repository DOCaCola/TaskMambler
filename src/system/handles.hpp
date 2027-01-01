#pragma once
#include <windows.h>
#include <winsvc.h>
#include <memory>
#include <system_error>
#include <type_traits>

namespace TaskMambler {

struct THandleCloser {
    void operator()(HANDLE Handle) const noexcept { CloseHandle(Handle); }
};
// A kernel object handle. Functions that return INVALID_HANDLE_VALUE on failure are
// converted by the caller before taking ownership.
using TUniqueHandle = std::unique_ptr<std::remove_pointer_t<HANDLE>, THandleCloser>;

struct TRegistryKeyCloser {
    void operator()(HKEY Key) const noexcept { RegCloseKey(Key); }
};
using TRegistryKey = std::unique_ptr<std::remove_pointer_t<HKEY>, TRegistryKeyCloser>;

struct TServiceHandleCloser {
    void operator()(SC_HANDLE Handle) const noexcept { CloseServiceHandle(Handle); }
};
using TServiceHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, TServiceHandleCloser>;

struct TChangeNotificationCloser {
    void operator()(HANDLE Handle) const noexcept { FindCloseChangeNotification(Handle); }
};
// A directory change notification of FindFirstChangeNotification.
using TChangeNotification = std::unique_ptr<std::remove_pointer_t<HANDLE>, TChangeNotificationCloser>;

struct TModuleFreer {
    void operator()(HMODULE Module) const noexcept { FreeLibrary(Module); }
};
// A module loaded with LoadLibrary.
using TModule = std::unique_ptr<std::remove_pointer_t<HMODULE>, TModuleFreer>;

[[noreturn]] inline void ThrowLastError(const char* Operation)
{
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), Operation);
}

// Opens a file or device for queries only. Returns null when it cannot be opened.
inline TUniqueHandle OpenDevice(const wchar_t* Path)
{
    const auto Handle = CreateFileW(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    return TUniqueHandle(Handle == INVALID_HANDLE_VALUE ? nullptr : Handle);
}

} // namespace TaskMambler
