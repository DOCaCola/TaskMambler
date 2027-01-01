#include "controls/segment_bar.hpp"
#include "controls/accessibility.hpp"
#include "controls/painting.hpp"
#include "controls/palette.hpp"
#include <algorithm>

namespace TaskMambler {

TSegmentBar::TSegmentBar(Dcl::TConstructionKey Key) : TCustomControl(Key, Dcl::TCustomPaintStyle::Opaque)
{
    SetShowHint(true);
}

void TSegmentBar::SetLineColors(Dcl::TRgbColor Frame, Dcl::TRgbColor Separator)
{
    Frame_ = Frame;
    Separator_ = Separator;
    Invalidate();
}

void TSegmentBar::SegmentsChanged()
{
    Invalidate();
    RefreshHint();
    if (Peer_) Peer_->Update(SegmentCount);
}

std::array<int, TSegmentBar::SegmentCount> TSegmentBar::SegmentEdges(int Width) const
{
    double Total = 0;
    for (const auto& Segment : Segments_) Total += Segment.Value;
    std::array<int, SegmentCount> Edges{};
    double Sum = 0;
    for (std::size_t Index = 0; Index < SegmentCount; ++Index) {
        Sum += Segments_[Index].Value;
        Edges[Index] = Total > 0 ? static_cast<int>(Width * Sum / Total + 0.5) : Width;
    }
    return Edges;
}

RECT TSegmentBar::SegmentBounds(std::size_t Index) const
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    const auto Edges = SegmentEdges(Client.right - 2);
    const int Left = Index == 0 ? 0 : Edges[Index - 1];
    return RECT{1 + Left, 1, 1 + Edges[Index], Client.bottom - 1};
}

void TSegmentBar::Paint(HDC Dc, const RECT&)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    const auto FrameColor = ToColorRef(Frame_);
    FillSolid(Dc, Client, FrameColor);
    const RECT Inner{1, 1, Client.right - 1, Client.bottom - 1};
    const auto Edges = SegmentEdges(Inner.right - Inner.left);
    int Left = Inner.left;
    for (std::size_t Index = 0; Index < SegmentCount; ++Index) {
        const int Right = Inner.left + Edges[Index];
        FillSolid(Dc, RECT{Left, Inner.top, Right, Inner.bottom}, ToColorRef(Segments_[Index].Fill));
        // A one pixel line separates a segment from the next one.
        if (Index + 1 < SegmentCount && Right > Left && Right < Inner.right)
            FillSolid(Dc, RECT{Right - 1, Inner.top, Right, Inner.bottom}, ToColorRef(Separator_));
        Left = Right;
    }
}

std::optional<Dcl::TControlHint> TSegmentBar::GetHintAt(Dcl::TPixelPoint ClientPoint) const
{
    for (std::size_t Index = 0; Index < SegmentCount; ++Index) {
        const auto Bounds = SegmentBounds(Index);
        if (ClientPoint.X >= Bounds.left && ClientPoint.X < Bounds.right && ClientPoint.Y >= Bounds.top &&
            ClientPoint.Y < Bounds.bottom)
            return Dcl::TControlHint{Segments_[Index].Hint, PixelBounds(Bounds), std::nullopt,
                                     static_cast<std::int64_t>(Index)};
    }
    return std::nullopt;
}

void TSegmentBar::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TCustomControl::PresentationChanged(Change);
    Invalidate();
}

std::unique_ptr<Dcl::TAccessiblePeer> TSegmentBar::CreateAccessibilityPeer()
{
    return std::make_unique<TPartListPeer>(
        *this, Peer_, SegmentCount, [this](std::size_t Index, Dcl::TAccessibleSnapshot& Snapshot) {
            Snapshot.Role = Dcl::TAccessibleRole::Image;
            Snapshot.Name = Segments_[Index].Name;
            Snapshot.HelpText = Segments_[Index].Hint;
            return SegmentBounds(Index);
        },
        [](std::size_t) { return Dcl::TAccessiblePatternSet{}; });
}

} // namespace TaskMambler
