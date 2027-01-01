#pragma once
#include "model/string_ids.h"
#include <format>
#include <iterator>
#include <string>
#include <string_view>

namespace TaskMambler {

// A text of Task Mambler's string table (resources/strings.rc) in the user's UI language. The
// table is built with null characters after the texts, so data() can go to Windows functions.
std::wstring_view UiText(unsigned Id);

// A text of the string table used as a format pattern, for example "CPU {}".
template <class... TArguments>
std::wstring FormatUiText(unsigned Id, const TArguments&... Arguments)
{
    return std::vformat(UiText(Id), std::make_wformat_args(Arguments...));
}

// Appends a text of the string table used as a format pattern to Text.
template <class... TArguments>
void AppendFormattedUiText(std::wstring& Text, unsigned Id, const TArguments&... Arguments)
{
    std::vformat_to(std::back_inserter(Text), UiText(Id), std::make_wformat_args(Arguments...));
}

} // namespace TaskMambler
