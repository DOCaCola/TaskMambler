#include "app/shell_commands.hpp"
#include "model/ui_text.hpp"
#include <ShlObj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <array>
#include <format>
#include <stdexcept>
#include <system_error>

namespace TaskMambler::ShellCommands {
namespace {

// Shell32's Run dialog, exported by ordinal 61.
using TRunFileDialog = void(WINAPI*)(HWND Owner, HICON Icon, PCWSTR Directory, PCWSTR Title, PCWSTR Prompt,
                                     UINT Flags);
constexpr WORD RunFileDialogOrdinal = 61;
// Offers "Create this task with administrative privileges" to administrators.
constexpr UINT RunFileDialogElevation = 0x40;

void ThrowIfFailed(HRESULT Result, const char* Operation)
{
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), Operation);
}

// Percent-encodes the UTF-8 form of a text for a URL query, with spaces as plus signs.
std::wstring EncodeQuery(std::wstring_view Text)
{
    const int Length = WideCharToMultiByte(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), nullptr, 0,
                                           nullptr, nullptr);
    std::string Utf8(static_cast<std::size_t>(Length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), Utf8.data(), Length, nullptr,
                        nullptr);
    std::wstring Encoded;
    for (const auto Byte : Utf8) {
        const auto Value = static_cast<unsigned char>(Byte);
        if ((Value >= '0' && Value <= '9') || (Value >= 'A' && Value <= 'Z') || (Value >= 'a' && Value <= 'z') ||
            Value == '-' || Value == '_' || Value == '.' || Value == '~')
            Encoded += static_cast<wchar_t>(Value);
        else if (Value == ' ')
            Encoded += L'+';
        else
            Encoded += std::format(L"%{:02X}", Value);
    }
    return Encoded;
}

} // namespace

void SwitchTo(HWND Window)
{
    SwitchToThisWindow(Window, TRUE);
}

void BringToFront(HWND Window)
{
    if (IsIconic(Window)) ShowWindowAsync(Window, SW_RESTORE);
    SetWindowPos(Window, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_ASYNCWINDOWPOS);
    DWORD ProcessId = 0;
    GetWindowThreadProcessId(Window, &ProcessId);
    AllowSetForegroundWindow(ProcessId);
    SetForegroundWindow(Window);
}

void Minimize(HWND Window)
{
    ShowWindowAsync(Window, SW_MINIMIZE);
}

void Maximize(HWND Window)
{
    ShowWindowAsync(Window, SW_MAXIMIZE);
}

void RunNewTask(HWND Owner)
{
    if (GetKeyState(VK_CONTROL) & 0x8000) {
        std::array<wchar_t, MAX_PATH> Shell{};
        ExpandEnvironmentStringsW(L"%SystemRoot%\\system32\\cmd.exe", Shell.data(), static_cast<DWORD>(Shell.size()));
        SHELLEXECUTEINFOW Info{sizeof(Info)};
        Info.hwnd = Owner;
        Info.lpFile = Shell.data();
        Info.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&Info)) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                                            "ShellExecuteExW(cmd.exe)");
        return;
    }
    const auto Shell32 = GetModuleHandleW(L"shell32.dll");
    const auto Dialog = reinterpret_cast<TRunFileDialog>(
        GetProcAddress(Shell32, MAKEINTRESOURCEA(RunFileDialogOrdinal)));
    if (!Dialog) throw std::runtime_error("The Shell's Run dialog is not available.");
    std::array<wchar_t, MAX_PATH> Directory{};
    GetCurrentDirectoryW(static_cast<DWORD>(Directory.size()), Directory.data());
    const auto Icon = reinterpret_cast<HICON>(SendMessageW(Owner, WM_GETICON, ICON_BIG, 0));
    Dialog(Owner, Icon, Directory.data(), UiText(IDS_CREATE_NEW_TASK).data(),
           UiText(IDS_RUN_TASK_PROMPT).data(),
           RunFileDialogElevation);
}

void OpenFileLocation(const std::wstring& Path)
{
    PIDLIST_ABSOLUTE Item = nullptr;
    ThrowIfFailed(SHParseDisplayName(Path.c_str(), nullptr, &Item, 0, nullptr), "SHParseDisplayName");
    const auto Result = SHOpenFolderAndSelectItems(Item, 0, nullptr, 0);
    CoTaskMemFree(Item);
    ThrowIfFailed(Result, "SHOpenFolderAndSelectItems");
}

void SearchOnline(std::wstring_view Words)
{
    OpenWebPage(L"https://www.bing.com/search?q=" + EncodeQuery(Words));
}

void OpenWebPage(const std::wstring& Url)
{
    ShellExecuteW(nullptr, L"open", Url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool ActivateApp(const std::wstring& UserModelId)
{
    Microsoft::WRL::ComPtr<IApplicationActivationManager> Manager;
    if (FAILED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&Manager))))
        return false;
    DWORD ProcessId = 0;
    return SUCCEEDED(Manager->ActivateApplication(UserModelId.c_str(), nullptr, AO_NONE, &ProcessId));
}

void ShowProperties(HWND Owner, const std::wstring& Path)
{
    if (!SHObjectProperties(Owner, SHOP_FILEPATH, Path.c_str(), nullptr))
        throw std::runtime_error("The properties of the file cannot be shown.");
}

void OpenServices()
{
    std::array<wchar_t, MAX_PATH> Path{};
    ExpandEnvironmentStringsW(L"%SystemRoot%\\System32\\services.msc", Path.data(), static_cast<DWORD>(Path.size()));
    ShellExecuteW(nullptr, L"open", Path.data(), nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace TaskMambler::ShellCommands
