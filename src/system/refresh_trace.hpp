#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <string_view>

namespace TaskMambler {

// One writer per trace. Inspect Current and the recent stages in a dump even when
// a query hasn't returned. Ordinary refreshes neither allocate nor write to disk.
class TRefreshTrace {
public:
    using TClock = std::chrono::steady_clock;

    void Begin(std::uint64_t Sequence, const char* Stage, TClock::time_point Start = TClock::now())
    {
        Current = {Sequence, Stage, Start};
        First_ = Next_;
        HardwareSequence_ = 0;
    }

    void Stage(const char* Name)
    {
        const auto Now = TClock::now();
        Current.Elapsed = Now - Current.Start;
        Recent[Next_++ % Recent.size()] = Current;
        if (Current.Elapsed >= std::chrono::seconds(1)) LastSlow = Current;
        Current = {Current.Sequence, Name, Now};
    }

    void Hardware(std::uint64_t Sequence, TClock::duration Age)
    {
        HardwareSequence_ = Sequence;
        HardwareAge_ = Age;
    }

    void Finish(bool Measure, const char* Worker, std::string_view Page = {}, bool Minimized = false,
                bool Paused = false, bool Held = false);

private:
    struct TEntry {
        std::uint64_t Sequence;
        const char* Name;
        TClock::time_point Start;
        TClock::duration Elapsed{};
    };

    TEntry Current{}, LastSlow{};
    std::uint64_t HardwareSequence_ = 0;
    TClock::duration HardwareAge_{};
    std::array<TEntry, 128> Recent{};
    std::size_t First_ = 0, Next_ = 0;
};

} // namespace TaskMambler
