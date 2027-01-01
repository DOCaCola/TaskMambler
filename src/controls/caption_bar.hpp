#pragma once
#include "controls/painting.hpp"
#include "model/format.hpp"
#include <dcl/windows_custom.hpp>

namespace TaskMambler {

class TPartListPeer;

struct TCaptionStyle {
    TFontRole LeftFont = TFontRole::ChartCaption, RightFont = TFontRole::ChartCaption;
    TColorRole LeftColor = TColorRole::ChartCaption, RightColor = TColorRole::ChartCaption;
    // Aligns both texts to the bottom edge instead of the top edge.
    bool AlignBottom = false;
    // Keeps the height at one line of the taller of the two fonts. Otherwise the page sets the
    // height.
    bool FitToLine = true;
    // Draws the left text directly before the right text at the right edge, as a label
    // and its value.
    bool PackRight = false;
    // Keeps the right text this far above the bottom edge (logical units). FitToLine includes it
    // in the right text's line.
    int RightBottomPadding = 0;
};

// One line with a text at the left and a text at the right edge, used for the title of a
// detail view and for the captions above and below a graph.
class TCaptionBar final : public Dcl::TCustomControl {
public:
    TCaptionBar(Dcl::TConstructionKey Key, TPaintStyle& Paint, const TCaptionStyle& Caption);

    // Repaints only when a text changed.
    void SetTexts(std::wstring_view Left, std::wstring_view Right);
    std::wstring_view LeftText() const { return Left_.View(); }
    std::wstring_view RightText() const { return Right_.View(); }

protected:
    void Paint(HDC Dc, const RECT& UpdateRect) override;
    void PresentationChanged(const Dcl::TPresentationChange& Change) override;
    // A pane with a text element for each non-empty text.
    std::unique_ptr<Dcl::TAccessiblePeer> CreateAccessibilityPeer() override;

private:
    // Sets the height to one line of the taller font, rounded up to whole logical units,
    // and makes it the minimum height, so containers that measure minimums keep the line.
    void FitHeight();
    std::size_t TextCount() const { return !Left_.View().empty() + !Right_.View().empty(); }
    // The client bounds of the left text (Left) or the right text as Paint draws them.
    RECT TextBounds(bool Left);

    TPaintStyle& Paint_;
    TCaptionStyle Caption_;
    TShortText Left_, Right_;
    TPartListPeer* Peer_ = nullptr;
};

} // namespace TaskMambler
