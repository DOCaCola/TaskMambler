#pragma once
#include "model/snapshot.hpp"
#include <chrono>
#include <deque>
#include <span>
#include <unordered_map>
#include <utility>

namespace TaskMambler {

// Changes between full process samples. The indices are the model's existing sorted
// (process key, snapshot index) pairs. Searching and sorting a page never advance time.
class TProcessChanges {
public:
    using TClock = std::chrono::steady_clock;
    using TIndex = std::pair<std::uint64_t, std::size_t>;
    struct TExit {
        TClock::time_point Observed;
        std::shared_ptr<const TProcessRow> Process;
    };

    // Resuming means one or more snapshots skipped the process list.
    void Observe(TSharedRows<TProcessRow> Rows, std::span<const TIndex> Previous,
                 std::span<const TIndex> Current, TClock::time_point Now, bool Resuming);
    bool IsNew(std::uint64_t Key) const { return Started_.contains(Key); }
    const std::deque<TExit>& Exited() const { return Exited_; }

private:
    TSharedRows<TProcessRow> LastRows_;
    TClock::time_point LastObserved_{};
    std::unordered_map<std::uint64_t, TClock::time_point> Started_;
    std::deque<TExit> Exited_;
};

} // namespace TaskMambler
