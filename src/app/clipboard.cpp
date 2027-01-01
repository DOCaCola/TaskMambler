#include "app/clipboard.hpp"
#include <cstring>
#include <system_error>

namespace TaskMambler {
namespace {

[[noreturn]] void ThrowLastError(const char* Operation)
{
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), Operation);
}

} // namespace

void CopyToClipboard(HWND Owner, std::wstring_view Text)
{
    const auto Bytes = (Text.size() + 1) * sizeof(wchar_t);
    const HGLOBAL Memory = GlobalAlloc(GMEM_MOVEABLE, Bytes);
    if (!Memory) ThrowLastError("GlobalAlloc");
    auto* Target = static_cast<wchar_t*>(GlobalLock(Memory));
    std::memcpy(Target, Text.data(), Text.size() * sizeof(wchar_t));
    Target[Text.size()] = L'\0';
    GlobalUnlock(Memory);
    if (!OpenClipboard(Owner)) {
        GlobalFree(Memory);
        ThrowLastError("OpenClipboard");
    }
    EmptyClipboard();
    const bool Stored = SetClipboardData(CF_UNICODETEXT, Memory) != nullptr;
    const auto Error = GetLastError();
    CloseClipboard();
    if (!Stored) {
        GlobalFree(Memory);
        throw std::system_error(static_cast<int>(Error), std::system_category(), "SetClipboardData");
    }
}

} // namespace TaskMambler
