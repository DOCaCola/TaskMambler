#pragma once
#include <dcl/windows_trend_graph.hpp>
#include <memory>
#include <vector>

namespace TaskMambler {

class TPartListPeer;

// One trend graph per logical processor in a grid inside one window. One batch of a retained
// trend image paints every cell. The grid uses the column count whose cells come closest to the
// aspect ratio of the whole control, which takes the place of the large graph. Each cell fits its
// chart grid to its size.
class TProcessorGraphs final : public Dcl::TCustomControl {
public:
    explicit TProcessorGraphs(Dcl::TConstructionKey Key);

    void SetHistories(std::vector<std::shared_ptr<const Dcl::TTrendHistory>> Histories);
    void SetStyle(const Dcl::TTrendStyle& Style);
    // Repaints after the histories received a sample.
    void HistoriesChanged();
    // Which processors are parked, in the order of the histories. A parked processor's tooltip
    // says so.
    void SetParked(std::vector<bool> Parked);

protected:
    void Paint(HDC Dc, const RECT& UpdateRect) override;
    // The image is drawn again when the graphs show.
    void ReleaseHiddenPaintResources() noexcept override { Image_.Reset(); }
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;
    // The processor's name, "CPU n" or "CPU n - Parked", over its cell.
    std::optional<Dcl::TControlHint> GetHintAt(Dcl::TPixelPoint ClientPoint) const override;
    // A pane with a chart pane per processor named "CPU n", valued with its latest use and
    // with the cell's tooltip as help text.
    std::unique_ptr<Dcl::TAccessiblePeer> CreateAccessibilityPeer() override;

private:
    // The client bounds of a cell.
    RECT CellBounds(std::size_t Cell, const RECT& Client, Dcl::TDpi Dpi) const;
    // The tooltip of a processor chart.
    std::wstring CellHint(std::size_t Cell) const;

    Dcl::TTrendImage Image_;
    // The cell bounds and background color the image's gaps were last cleared for.
    std::vector<RECT> ImageCells_;
    COLORREF ImageBackground_ = 0;
    Dcl::TTrendStyle Style_;
    std::vector<std::shared_ptr<const Dcl::TTrendHistory>> Histories_;
    std::vector<bool> Parked_;
    TPartListPeer* Peer_ = nullptr;
};

} // namespace TaskMambler
