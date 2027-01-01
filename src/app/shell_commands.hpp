#pragma once
#include <windows.h>
#include <string>
#include <string_view>

namespace TaskMambler {

// The commands of the row menus that hand a window or a file to Windows.
namespace ShellCommands {

// Activates a window and restores it when it is minimized, as Switch to does.
void SwitchTo(HWND Window);
// Restores a minimized window and brings it to the foreground, as Bring to front does.
void BringToFront(HWND Window);
void Minimize(HWND Window);
void Maximize(HWND Window);
// Shows the Shell's Run dialog as the Create new task dialog. With Ctrl held down, opens a
// command prompt instead.
void RunNewTask(HWND Owner);
// Opens the folder of a file in Explorer with the file selected.
void OpenFileLocation(const std::wstring& Path);
// Opens a web search for the given words in the default browser.
void SearchOnline(std::wstring_view Words);
// Opens a web page in the default browser.
void OpenWebPage(const std::wstring& Url);
// Shows the Shell's properties dialog of a file.
void ShowProperties(HWND Owner, const std::wstring& Path);
// Opens the Services console.
void OpenServices();
// Starts or activates a packaged app by its application user model ID, as App history's
// Switch to does. Returns whether Windows started it.
bool ActivateApp(const std::wstring& UserModelId);

} // namespace ShellCommands
} // namespace TaskMambler
