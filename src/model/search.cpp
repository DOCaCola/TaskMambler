#include "model/search.hpp"
#include "model/snapshot.hpp"
#include <windows.h>
#include <limits>

namespace TaskMambler {

TSearchQuery::TSearchQuery(std::wstring Text) : Text_(std::move(Text))
{
    if (Text_.empty() || Text_.size() > 10) return;
    std::uint64_t Value = 0;
    for (const auto Character : Text_) {
        if (Character < L'0' || Character > L'9') return;
        Value = Value * 10 + static_cast<std::uint64_t>(Character - L'0');
    }
    if (Value <= std::numeric_limits<std::uint32_t>::max()) ProcessId_ = static_cast<std::uint32_t>(Value);
}

bool TSearchQuery::MatchesText(std::wstring_view Text) const
{
    return Text_.empty() || FindStringOrdinal(FIND_FROMSTART, Text.data(), static_cast<int>(Text.size()),
                                              Text_.data(), static_cast<int>(Text_.size()), TRUE) >= 0;
}

bool TSearchQuery::MatchesProcess(const TProcessRow& Process) const
{
    return MatchesText(Process.Text->Name) || MatchesText(Process.Text->ImageName) || MatchesText(Process.Text->Publisher) ||
           MatchesProcessId(Process.ProcessId);
}

} // namespace TaskMambler
