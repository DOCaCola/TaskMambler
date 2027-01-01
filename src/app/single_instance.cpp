#include "app/single_instance.hpp"
#include "app/command_line.hpp"
#include <sddl.h>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <system_error>

namespace TaskMambler {
namespace {

// The application waits up to ten seconds for a starting instance and for its answer.
constexpr DWORD StartWait = 10000;

// Starts with and without administrator rights share these objects, also when another account
// approved the elevation. The names are local to the session, so its interactive users and
// administrators get access, at the integrity level of ordinary programs.
constexpr auto SharedSecurity = L"D:(A;;GA;;;IU)(A;;GA;;;BA)(A;;GA;;;SY)S:(ML;;NW;;;ME)";

// A stable 64-bit FNV-1a hash of the settings path, case-insensitive like the file system.
std::uint64_t PathHash(const std::filesystem::path& Path)
{
    std::wstring Text = std::filesystem::weakly_canonical(std::filesystem::absolute(Path)).wstring();
    CharUpperBuffW(Text.data(), static_cast<DWORD>(Text.size()));
    std::uint64_t Hash = 14695981039346656037ull;
    for (const wchar_t Character : Text) {
        Hash ^= static_cast<std::uint16_t>(Character);
        Hash *= 1099511628211ull;
    }
    return Hash;
}

std::uint64_t* MapWindow(HANDLE Mapping)
{
    const auto View = static_cast<std::uint64_t*>(MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0));
    if (!View) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "MapViewOfFile");
    return View;
}

HWND ReadWindow(HANDLE Mapping)
{
    const auto View = MapWindow(Mapping);
    const auto Window = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(*View));
    UnmapViewOfFile(View);
    return Window;
}

} // namespace

TSingleInstance::TSingleInstance(const std::filesystem::path& SettingsPath, TLaunchMode Mode) : Mode_(Mode)
{
    // A recovery start must not wake the full collectors. Both recovery modes share one grid.
    auto Name = std::format(L"Local\\TaskMambler.{:016x}", SettingsPath.empty() ? 0 : PathHash(SettingsPath));
    if (IsRecovery(Mode)) Name += L".Recovery";
    PSECURITY_DESCRIPTOR Descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(SharedSecurity, SDDL_REVISION_1, &Descriptor, nullptr))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "SharedSecurity");
    const std::unique_ptr<void, decltype(&LocalFree)> Security(Descriptor, LocalFree);
    SECURITY_ATTRIBUTES Attributes{sizeof(Attributes), Descriptor, FALSE};
    Mutex_ = CreateMutexW(&Attributes, TRUE, (Name + L".Start").c_str());
    if (!Mutex_) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateMutexW");
    Owned_ = GetLastError() != ERROR_ALREADY_EXISTS;
    // The first instance writes its window handle here once the window is shown.
    Window_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &Attributes, PAGE_READWRITE, 0, sizeof(std::uint64_t),
                                 (Name + L".Window").c_str());
    if (!Window_)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateFileMappingW");
}

TSingleInstance::~TSingleInstance()
{
    // Withdraws the published window unless a later instance replaced it.
    if (Published_) {
        if (const auto View = static_cast<std::uint64_t*>(MapViewOfFile(Window_, FILE_MAP_WRITE, 0, 0, 0))) {
            if (*View == reinterpret_cast<std::uintptr_t>(Published_)) *View = 0;
            UnmapViewOfFile(View);
        }
    }
    if (Owned_) ReleaseMutex(Mutex_);
    CloseHandle(Window_);
    CloseHandle(Mutex_);
}

bool TSingleInstance::ActivateRunning()
{
    if (Owned_) return false;
    const auto Waited = WaitForSingleObject(Mutex_, StartWait);
    Owned_ = Waited == WAIT_OBJECT_0 || Waited == WAIT_ABANDONED;
    const auto Window = ReadWindow(Window_);
    Unresponsive_ = Window;
    DWORD ProcessId = 0;
    if (!Window || !GetWindowThreadProcessId(Window, &ProcessId)) return false;
    AllowSetForegroundWindow(ProcessId);
    // A window that does not answer leaves this start to run on.
    DWORD_PTR Result = 0;
    if (!SendMessageTimeoutW(Window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, StartWait, &Result)) return false;
    return PostMessageW(Window, ActivateMessage(), static_cast<WPARAM>(Mode_), 0) != FALSE;
}

void TSingleInstance::HandOver()
{
    ReleaseMutex(Mutex_);
    Owned_ = false;
}

bool TSingleInstance::OpenedElsewhere() const
{
    const auto Window = ReadWindow(Window_);
    return Window && Window != Unresponsive_ && IsWindow(Window);
}

void TSingleInstance::Publish(HWND Window)
{
    // Windows otherwise keeps the message of a start without administrator rights from an
    // elevated window. The message can only show the window and choose a page.
    if (!ChangeWindowMessageFilterEx(Window, ActivateMessage(), MSGFLT_ALLOW, nullptr))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "ChangeWindowMessageFilterEx");
    const auto View = MapWindow(Window_);
    *View = reinterpret_cast<std::uintptr_t>(Window);
    UnmapViewOfFile(View);
    Published_ = Window;
    if (Owned_) ReleaseMutex(Mutex_);
    Owned_ = false;
}

void TSingleInstance::Withdraw()
{
    // A later instance may have replaced the window already.
    const auto View = MapWindow(Window_);
    if (*View == reinterpret_cast<std::uintptr_t>(Published_)) *View = 0;
    UnmapViewOfFile(View);
    Published_ = nullptr;
}

UINT TSingleInstance::ActivateMessage()
{
    static const UINT Message = RegisterWindowMessageW(L"TaskMambler.Activate");
    return Message;
}

} // namespace TaskMambler
