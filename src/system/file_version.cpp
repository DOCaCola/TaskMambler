#include "system/file_version.hpp"
#include "system/resource_shortage.hpp"
#include <windows.h>
#include <format>
#include <vector>

namespace TaskMambler {
namespace {

// The application looks a text up in the string block of the file's first translation, then in
// the US English blocks for Unicode and for code page 1252.
std::wstring QueryVersionText(const void* Data, std::wstring_view Translation, const wchar_t* Field)
{
    wchar_t* Text = nullptr;
    UINT Length = 0;
    const auto Found = [&](std::wstring_view Block) {
        const auto Path = std::format(L"\\StringFileInfo\\{}\\{}", Block, Field);
        return VerQueryValueW(Data, Path.c_str(), reinterpret_cast<void**>(&Text), &Length) && Length > 0;
    };
    if (!Found(Translation) && !Found(L"040904B0") && !Found(L"040904E4")) return {};
    std::wstring Result(Text, wcsnlen(Text, Length));
    // The application trims spaces and tabs from both ends, so a text of only blanks counts as
    // missing.
    constexpr std::wstring_view Blanks = L" \t";
    Result.erase(Result.find_last_not_of(Blanks) + 1);
    Result.erase(0, Result.find_first_not_of(Blanks));
    return Result;
}

} // namespace

TVersionText ReadVersionText(const std::wstring& Path)
{
    TVersionText Text;
    DWORD Unused = 0;
    // The flags the application reads version resources with.
    constexpr DWORD Flags = FILE_VER_GET_LOCALISED | FILE_VER_GET_NEUTRAL;
    const auto Size = GetFileVersionInfoSizeExW(Flags, Path.c_str(), &Unused);
    if (Size == 0) {
        ThrowIfShortage(GetLastError(), "GetFileVersionInfoSizeEx");
        return Text;
    }
    std::vector<std::byte> Data(Size);
    if (!GetFileVersionInfoExW(Flags, Path.c_str(), 0, Size, Data.data())) {
        ThrowIfShortage(GetLastError(), "GetFileVersionInfoEx");
        return Text;
    }
    struct TTranslation {
        WORD Language, CodePage;
    };
    TTranslation* Translations = nullptr;
    UINT Length = 0;
    const auto Translation =
        VerQueryValueW(Data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&Translations), &Length) &&
                Length >= sizeof(TTranslation)
            ? std::format(L"{:04x}{:04x}", Translations->Language, Translations->CodePage)
            : std::wstring(L"040904b0");
    Text.Description = QueryVersionText(Data.data(), Translation, L"FileDescription");
    Text.Company = QueryVersionText(Data.data(), Translation, L"CompanyName");
    return Text;
}

} // namespace TaskMambler
