#pragma once
#include <dcl/trend_history.hpp>
#include <cstdint>
#include <cstdio>
#include <string_view>

namespace TaskMambler {

// The --measure mode. Writes one line per event to the given stream, as
// space-separated key=value pairs.
class TMeasurement {
public:
    explicit TMeasurement(std::FILE* Output);

    // Time from process creation until now. Call right after the first frame was painted.
    // Calibrates the thread cycle counter afterwards, so calibration does not delay the
    // first frame. Refreshes are measured only after this call.
    void LogFirstPaint();
    // Times repaints of a 60-sample, two-series trend graph at 1000 x 400 device pixels.
    void LogTrendRepaint(Dcl::TTrendRendering Rendering);

    void BeginRefresh();
    // Logs the refresh with the cycles the snapshot's collection took on the snapshot thread.
    void EndRefresh(std::uint64_t Sequence, std::string_view Page, bool Applied, std::uint64_t CollectionCycles);

private:
    std::FILE* Output_;
    double CyclesPerMillisecond_ = 0;
    std::uint64_t RefreshStartCycles_ = 0;
};

} // namespace TaskMambler
