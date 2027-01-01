#include "model/ui_text.hpp"
#include <windows.h>
#include <array>

namespace TaskMambler {
namespace {

using TTextTable = std::array<std::wstring_view, IDS_LAST - IDS_FIRST + 1>;

// Reads the whole table on first use, so a text costs an index afterwards. LoadStringW
// with a zero buffer size points into the executable's image. The length that rc /n
// stores counts the null character, which the view leaves out.
const TTextTable& Table()
{
    static const TTextTable Texts = [] {
        TTextTable Loaded;
        const auto Module = GetModuleHandleW(nullptr);
        for (unsigned Id = IDS_FIRST; Id <= IDS_LAST; ++Id) {
            const wchar_t* Text = nullptr;
            const auto Length = LoadStringW(Module, Id, reinterpret_cast<LPWSTR>(&Text), 0);
            Loaded[Id - IDS_FIRST] = std::wstring_view(Text, static_cast<std::size_t>(Length) - 1);
        }
        return Loaded;
    }();
    return Texts;
}

} // namespace

std::wstring_view UiText(unsigned Id)
{
    return Table()[Id - IDS_FIRST];
}

} // namespace TaskMambler
