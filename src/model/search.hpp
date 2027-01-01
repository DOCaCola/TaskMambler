#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace TaskMambler {

struct TProcessRow;

// The text of the search box, as the pages match their rows against it. A text matches when it
// contains the query in any letter case, as the filter compares strings. A process ID matches
// only a query that is exactly that number. An empty query matches every text.
class TSearchQuery {
public:
    TSearchQuery() = default;
    explicit TSearchQuery(std::wstring Text);

    bool Empty() const { return Text_.empty(); }
    bool MatchesText(std::wstring_view Text) const;
    bool MatchesProcessId(std::uint32_t ProcessId) const { return ProcessId_ == ProcessId; }
    // Whether the process's name, image name, publisher or ID matches.
    bool MatchesProcess(const TProcessRow& Process) const;
    bool operator==(const TSearchQuery& Other) const { return Text_ == Other.Text_; }

private:
    std::wstring Text_;
    // The query as a process ID, when it is a decimal number that fits one.
    std::optional<std::uint32_t> ProcessId_;
};

} // namespace TaskMambler
