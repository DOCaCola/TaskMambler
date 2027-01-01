#include "model/text.hpp"
#include <Windows.h>

namespace TaskMambler {

std::wstring WidenUtf8(std::string_view Text)
{
    const int Length = MultiByteToWideChar(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), nullptr, 0);
    std::wstring Result(static_cast<std::size_t>(Length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), Result.data(), Length);
    return Result;
}

} // namespace TaskMambler
