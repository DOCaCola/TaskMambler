#include "system/refresh_trace.hpp"
#include <cstdio>
#include <format>
#include <iterator>

namespace TaskMambler {

void TRefreshTrace::Finish(bool Measure, const char* Worker, std::string_view Page, bool Minimized,
                           bool Paused, bool Held)
{
    Stage(nullptr);
    if (!Measure) return;
    auto Line = std::format("timing sequence={} worker={}", Current.Sequence, Worker);
    if (HardwareSequence_) {
        const std::chrono::duration<double, std::milli> Age = HardwareAge_;
        std::format_to(std::back_inserter(Line), " hardware_sequence={} age_ms={:.3f}", HardwareSequence_, Age.count());
    }
    if (!Page.empty())
        std::format_to(std::back_inserter(Line), " page={} minimized={} paused={} held={}", Page, Minimized, Paused, Held);
    for (auto Index = First_; Index < Next_; ++Index) {
        const auto& Entry = Recent[Index % Recent.size()];
        const std::chrono::duration<double, std::milli> Duration = Entry.Elapsed;
        std::format_to(std::back_inserter(Line), " {}_ms={:.3f}", Entry.Name, Duration.count());
    }
    std::fprintf(stdout, "%s\n", Line.c_str());
    std::fflush(stdout);
}

} // namespace TaskMambler
