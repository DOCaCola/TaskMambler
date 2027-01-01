#include "controls/command_icons.hpp"
#include "controls/bitmap_surface.hpp"
#include "controls/painting.hpp"
#include <dcl/windows_color_mode.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>

namespace TaskMambler {
namespace {

// The icon sizes in pixels for the scales from 100 to 300 percent in steps of 25. The image
// list's nominal size is the first.
constexpr std::array IconSizes{16, 20, 24, 28, 32, 36, 40, 44, 48};

// The glyph at one size as top-down BGRA rows with straight alpha: the toolbar's text color
// in every pixel and the glyph's coverage as the alpha. GDI's grayscale antialiasing gives
// light text heavier edges than dark text, whatever the background. So the glyph is drawn in
// the text color itself, over black for a light color and over white for a dark one, and the
// green channel's distance from the background gives the coverage.
Dcl::TImageEntry DrawGlyph(wchar_t Glyph, int Size, COLORREF Color)
{
    LOGFONTW Description{};
    Description.lfHeight = -Size;
    Description.lfCharSet = DEFAULT_CHARSET;
    Description.lfQuality = ANTIALIASED_QUALITY;
    wcscpy_s(Description.lfFaceName, FluentIcons() ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    // The font must outlive the DC that selects it.
    TGdiObject<HFONT> Font(CreateFontIndirectW(&Description));
    if (!Font) throw std::runtime_error("Cannot create the command icon font.");
    TBitmapSurface Surface(nullptr, Size);
    const auto Dc = Surface.Dc();
    if (!SelectObject(Dc, Font.get())) throw std::runtime_error("Cannot select the command icon font.");
    RECT Bounds{0, 0, Size, Size};
    const int Ink = GetGValue(Color);
    const int Background = Ink >= 0x80 ? 0x00 : 0xFF;
    FillRect(Dc, &Bounds, static_cast<HBRUSH>(GetStockObject(Background ? WHITE_BRUSH : BLACK_BRUSH)));
    SetTextColor(Dc, Color);
    SetBkMode(Dc, TRANSPARENT);
    DrawTextW(Dc, &Glyph, 1, &Bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    const auto Pixels = reinterpret_cast<const std::uint8_t*>(Surface.Pixels());
    std::vector<std::byte> Image(static_cast<std::size_t>(Size) * Size * 4);
    for (std::size_t Pixel = 0; Pixel < Image.size(); Pixel += 4) {
        const int Coverage = 255 * std::abs(Pixels[Pixel + 1] - Background) / std::abs(Ink - Background);
        Image[Pixel] = static_cast<std::byte>(GetBValue(Color));
        Image[Pixel + 1] = static_cast<std::byte>(GetGValue(Color));
        Image[Pixel + 2] = static_cast<std::byte>(GetRValue(Color));
        Image[Pixel + 3] = static_cast<std::byte>(std::min(Coverage, 255));
    }
    return Dcl::TImageEntry(Dcl::TBitmapImageView{Size, Size, Dcl::TBitmapAlphaMode::Straight, Image, std::nullopt});
}

} // namespace

Dcl::TImageAsset TCommandIcons::Draw(TIconGlyph Glyph) const
{
    const auto Color = Dcl::SystemColor(COLOR_BTNTEXT);
    const auto Character = FluentIcons() ? Glyph.Fluent : Glyph.Legacy;
    std::vector<Dcl::TImageEntry> Variants;
    for (const int Size : IconSizes) Variants.push_back(DrawGlyph(Character, Size, Color));
    return Dcl::TImageAsset(Variants);
}

int TCommandIcons::Index(TIconGlyph Glyph)
{
    const auto Known = std::ranges::find(Glyphs_, Glyph);
    if (Known != Glyphs_.end()) return static_cast<int>(Known - Glyphs_.begin());
    // Once the image is installed, publishing its matching glyph must not allocate.
    if (Glyphs_.size() == Glyphs_.capacity()) Glyphs_.reserve(2 * Glyphs_.size() + 1);
    const auto Index = Images_.AddAsset(Draw(Glyph));
    Glyphs_.push_back(Glyph);
    return Index;
}

void TCommandIcons::Recolor()
{
    for (std::size_t Index = 0; Index < Glyphs_.size(); ++Index) Images_.ReplaceAsset(Index, Draw(Glyphs_[Index]));
}

} // namespace TaskMambler
