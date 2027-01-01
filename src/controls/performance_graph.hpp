#pragma once
#include <dcl/windows_trend_graph.hpp>

namespace TaskMambler {

struct TTrendGrid {
    int Rows, SpacingSamples;
};

// The chart grid for a plot of the given device size: ten rows while the plot has room for six
// rows of 10 logical pixels and five below. Moving vertical lines are 3 samples apart when the
// plot has room for 30 steps of 20 logical pixels, 4 apart with room for 28 steps of 15, and 10
// apart otherwise. Fixed lines are one sample apart when samples are at least 8 logical pixels
// apart, and 10 otherwise.
TTrendGrid FitTrendGrid(int PlotWidth, int PlotHeight, int VisibleSamples, Dcl::TDpi Dpi, bool Moving);

// A large graph of the Performance page, which fits its grid rows and spacing to its size. The
// grid moves with the data.
class TPerformanceGraph final : public Dcl::TTrendGraph {
public:
    explicit TPerformanceGraph(Dcl::TConstructionKey Key) : TTrendGraph(Key) {}

protected:
    void Resize(Dcl::TPixelSize ClientSize) override;
};

} // namespace TaskMambler
