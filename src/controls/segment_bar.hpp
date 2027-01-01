#pragma once
#include <dcl/color.hpp>
#include <dcl/windows_custom.hpp>
#include <array>
#include <optional>
#include <string>

namespace TaskMambler {

class TPartListPeer;

// Shows the memory composition (in use, modified, standby, free) as a horizontal bar. Each
// segment shows its hint as a tooltip. Accessibility presents the segments as images with their
// names and hints.
class TSegmentBar final : public Dcl::TCustomControl {
public:
    static constexpr std::size_t SegmentCount = 4;

    struct TSegment {
        double Value = 0;
        Dcl::TRgbColor Fill;
        std::wstring_view Name;
        // The page formats into the string in place, which keeps its buffer across refreshes.
        std::wstring Hint;
    };

    explicit TSegmentBar(Dcl::TConstructionKey Key);

    TSegment& Segment(std::size_t Index) { return Segments_.at(Index); }
    // The 1 px frame around the bar and the 1 px line between segments.
    void SetLineColors(Dcl::TRgbColor Frame, Dcl::TRgbColor Separator);
    // Repaints after the page changed segments and updates the tooltip under the pointer.
    void SegmentsChanged();

protected:
    void Paint(HDC Dc, const RECT& UpdateRect) override;
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;
    // The hint of the segment under the pointer.
    std::optional<Dcl::TControlHint> GetHintAt(Dcl::TPixelPoint ClientPoint) const override;
    std::unique_ptr<Dcl::TAccessiblePeer> CreateAccessibilityPeer() override;

private:
    // The right edge of each segment in device pixels for the given client width.
    std::array<int, SegmentCount> SegmentEdges(int Width) const;
    // The client bounds of a segment.
    RECT SegmentBounds(std::size_t Index) const;

    Dcl::TRgbColor Frame_, Separator_;
    std::array<TSegment, SegmentCount> Segments_{};
    TPartListPeer* Peer_ = nullptr;
};

} // namespace TaskMambler
