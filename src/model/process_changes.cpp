#include "model/process_changes.hpp"
#include <algorithm>

namespace TaskMambler {

void TProcessChanges::Observe(TSharedRows<TProcessRow> Rows, std::span<const TIndex> Previous,
                              std::span<const TIndex> Current, TClock::time_point Now, bool Resuming)
{
    constexpr auto Duration = std::chrono::seconds(5);
    constexpr std::size_t MaxExited = 64;
    const auto PreviousRows = std::exchange(LastRows_, std::move(Rows));
    const auto PreviousTime = std::exchange(LastObserved_, Now);
    if (!PreviousRows) return;

    // After a long gap in process collection, changes may predate the entire highlight
    // window. Use the resumed inventory as the baseline for the next comparison.
    if (Resuming && Now - PreviousTime > Duration) {
        Started_.clear();
        Exited_.clear();
        return;
    }

    std::erase_if(Started_, [&](const auto& Entry) { return Now - Entry.second > Duration; });
    while (!Exited_.empty() && Now - Exited_.front().Observed > Duration) Exited_.pop_front();

    while (!Previous.empty() || !Current.empty()) {
        if (Previous.empty() || (!Current.empty() && Current.front().first < Previous.front().first)) {
            const auto Key = Current.front().first;
            // A missing sample followed by the same identity is a return, not a launch.
            if (!std::erase_if(Exited_, [Key](const TExit& Exit) { return Exit.Process->Key == Key; }))
                Started_.emplace(Key, Now);
            Current = Current.subspan(1);
        } else if (Current.empty() || Previous.front().first < Current.front().first) {
            const auto& Row = (*PreviousRows)[Previous.front().second];
            Started_.erase(Row.Key);
            auto Retained = std::make_shared<TProcessRow>(Row);
            Retained->Status = TProcessStatus::Exited;
            if (Exited_.size() == MaxExited) Exited_.pop_front();
            Exited_.push_back({Now, std::move(Retained)});
            Previous = Previous.subspan(1);
        } else {
            Previous = Previous.subspan(1);
            Current = Current.subspan(1);
        }
    }
}

} // namespace TaskMambler
