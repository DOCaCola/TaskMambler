#pragma once
#include <windows.h>
#include <string_view>

namespace TaskMambler {

// Replaces the clipboard content with Unicode text.
void CopyToClipboard(HWND Owner, std::wstring_view Text);

} // namespace TaskMambler
