#include "controls/caption_bar.hpp"
#include "controls/accessibility.hpp"
#include "controls/palette.hpp"
#include <algorithm>
#include <utility>

namespace TaskMambler {

TCaptionBar::TCaptionBar(Dcl::TConstructionKey Key, TPaintStyle& Paint, const TCaptionStyle& Caption)
    : TCustomControl(Key, Dcl::TCustomPaintStyle::Opaque), Paint_(Paint), Caption_(Caption)
{
    if (Caption_.FitToLine) FitHeight();
}

void TCaptionBar::SetTexts(std::wstring_view Left, std::wstring_view Right)
{
    if (Left == Left_.View() && Right == Right_.View()) return;
    Left_.Assign(Left);
    Right_.Assign(Right);
    Invalidate();
    if (Peer_) Peer_->Update(TextCount());
}

void TCaptionBar::Paint(HDC Dc, const RECT&)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    FillSolid(Dc, Client, ToColorRef(ActivePalette().Background));
    const auto Dpi = GetWindowDpi().value();
    const UINT Vertical = Caption_.AlignBottom ? DT_BOTTOM : DT_TOP;
    const auto RightFont = Paint_.Font(Caption_.RightFont, Dpi);
    RECT Right = Client;
    Right.bottom -= ScaleLength(Caption_.RightBottomPadding, Dpi);
    DrawLine(Dc, Right, Right_.View(), RightFont, Paint_.Color(Caption_.RightColor, Dpi),
             DT_RIGHT | DT_END_ELLIPSIS | Vertical);
    SIZE RightSize{};
    const auto Previous = SelectObject(Dc, RightFont);
    GetTextExtentPoint32W(Dc, Right_.View().data(), static_cast<int>(Right_.View().size()), &RightSize);
    SelectObject(Dc, Previous);
    RECT Left = Client;
    const int Gap = Caption_.PackRight ? 0 : ScaleLength(12, Dpi);
    Left.right = std::max(Left.left, Client.right - RightSize.cx - Gap);
    DrawLine(Dc, Left, Left_.View(), Paint_.Font(Caption_.LeftFont, Dpi), Paint_.Color(Caption_.LeftColor, Dpi),
             (Caption_.PackRight ? DT_RIGHT : DT_LEFT) | DT_END_ELLIPSIS | Vertical);
}

void TCaptionBar::PresentationChanged(const Dcl::TPresentationChange& Change)
{
    TCustomControl::PresentationChanged(Change);
    Paint_.Reset();
    if (Caption_.FitToLine) FitHeight();
    Invalidate();
}

std::unique_ptr<Dcl::TAccessiblePeer> TCaptionBar::CreateAccessibilityPeer()
{
    return std::make_unique<TPartListPeer>(
        *this, Peer_, TextCount(), [this](std::size_t Index, Dcl::TAccessibleSnapshot& Snapshot) {
            const bool Left = Index == 0 && !Left_.View().empty();
            Snapshot.Role = Dcl::TAccessibleRole::Text;
            Snapshot.Name = Left ? Left_.View() : Right_.View();
            return TextBounds(Left);
        },
        [](std::size_t) { return Dcl::TAccessiblePatternSet{}; });
}

RECT TCaptionBar::TextBounds(bool Left)
{
    RECT Client{};
    GetClientRect(GetHandle(), &Client);
    const auto Dpi = GetWindowDpi().value();
    const auto Dc = GetDC(GetHandle());
    const auto RightFont = Paint_.Font(Caption_.RightFont, Dpi), LeftFont = Paint_.Font(Caption_.LeftFont, Dpi);
    const int RightWidth = MeasureLine(Dc, Right_.View(), RightFont);
    const int LeftWidth = MeasureLine(Dc, Left_.View(), LeftFont);
    const auto Previous = SelectObject(Dc, Left ? LeftFont : RightFont);
    TEXTMETRICW Metrics{};
    GetTextMetricsW(Dc, &Metrics);
    SelectObject(Dc, Previous);
    ReleaseDC(GetHandle(), Dc);

    RECT Bounds = Client;
    if (!Left) Bounds.bottom -= ScaleLength(Caption_.RightBottomPadding, Dpi);
    if (Caption_.AlignBottom)
        Bounds.top = Bounds.bottom - Metrics.tmHeight;
    else
        Bounds.bottom = Bounds.top + Metrics.tmHeight;
    if (!Left) {
        Bounds.left = Client.right - RightWidth;
    } else if (Caption_.PackRight) {
        Bounds.right = Client.right - RightWidth;
        Bounds.left = Bounds.right - LeftWidth;
    } else {
        Bounds.right = std::min(LeftWidth, static_cast<int>(Client.right) - RightWidth - ScaleLength(12, Dpi));
    }
    return Bounds;
}

void TCaptionBar::FitHeight()
{
    const auto Dpi = GetWindowDpi().value_or(Dcl::TDpi(USER_DEFAULT_SCREEN_DPI));
    const auto Dc = GetDC(nullptr);
    int PixelHeight = 0;
    for (const auto& [Role, BottomPadding] :
         {std::pair{Caption_.LeftFont, 0},
          std::pair{Caption_.RightFont, ScaleLength(Caption_.RightBottomPadding, Dpi)}}) {
        const auto Previous = SelectObject(Dc, Paint_.Font(Role, Dpi));
        TEXTMETRICW Metrics{};
        GetTextMetricsW(Dc, &Metrics);
        SelectObject(Dc, Previous);
        PixelHeight = std::max(PixelHeight, static_cast<int>(Metrics.tmHeight) + BottomPadding);
    }
    ReleaseDC(nullptr, Dc);
    const int DpiValue = static_cast<int>(Dpi.Value);
    const int Height = (PixelHeight * USER_DEFAULT_SCREEN_DPI + DpiValue - 1) / DpiValue;
    SetGeometry(Dcl::TChildGeometry{{0, 0}, 100, Height});
    SetMinHeight(Height);
}

} // namespace TaskMambler
