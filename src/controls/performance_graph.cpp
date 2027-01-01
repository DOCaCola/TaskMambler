#include "controls/performance_graph.hpp"
#include "controls/painting.hpp"
#include <algorithm>

namespace TaskMambler {

TTrendGrid FitTrendGrid(int PlotWidth, int PlotHeight, int VisibleSamples, Dcl::TDpi Dpi, bool Moving)
{
    const int Rows = PlotHeight / ScaleLength(10, Dpi) >= 6 ? 10 : 5;
    if (!Moving) {
        const int SampleWidth = PlotWidth / std::max(VisibleSamples - 1, 1);
        return {Rows, SampleWidth >= ScaleLength(8, Dpi) ? 1 : 10};
    }
    if (PlotWidth / ScaleLength(20, Dpi) >= 30) return {Rows, 3};
    if (PlotWidth / ScaleLength(15, Dpi) >= 28) return {Rows, 4};
    return {Rows, 10};
}

void TPerformanceGraph::Resize(Dcl::TPixelSize ClientSize)
{
    TTrendGraph::Resize(ClientSize);
    const auto Grid =
        FitTrendGrid(ClientSize.Width, ClientSize.Height, GetVisibleSamples(), GetWindowDpi().value(), true);
    SetGridRows(Grid.Rows);
    SetGridSpacingSamples(Grid.SpacingSamples);
}

} // namespace TaskMambler
