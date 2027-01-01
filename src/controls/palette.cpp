#include "controls/palette.hpp"
#include "controls/painting.hpp"
#include <vssym32.h>
#include <optional>
#include <stdexcept>
#include <system_error>

namespace TaskMambler {
namespace {

constexpr Dcl::TRgbColor DarkPage{0x19, 0x19, 0x19}, DarkPageText{0xFF, 0xFF, 0xFF};

std::optional<TPalette> Cached;

// The chart types give each resource seven ChartView parts from its first one on: background,
// frame, grid, line, fill, second line and second fill. The GPU graphs use the CPU parts. The
// dark mode gives them their own parts from 43 on.
constexpr std::array<int, 5> FirstChartPart{1, 8, 15, 22, 1};
constexpr std::array<int, 5> DarkFirstChartPart{1, 8, 15, 22, 43};
// Each chart type's scale reference line takes the fill color of its first part and its
// label the text color of the next one.
constexpr std::array<int, 5> ReferencePart{35, 37, 39, 41, 35};
constexpr std::array<int, 5> DarkReferencePart{35, 37, 39, 41, 50};
// The memory composition bar's frame is the memory graph frame. Its separators and segments use
// TaskManager parts. In dark mode the application draws the frame in the separator color too.
constexpr int CompositionFramePart = 9;
constexpr int AvailablePart = 20, InUsePart = 21, ModifiedPart = 22, SeparatorPart = 23;

Dcl::TRgbColor ThemeColor(HTHEME Theme, int Part, int Property = TMT_FILLCOLOR)
{
    COLORREF Color{};
    const auto Result = GetThemeColor(Theme, Part, 0, Property, &Color);
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), "The theme lacks a Task Manager color");
    return {GetRValue(Color), GetGValue(Color), GetBValue(Color)};
}

// The theme's alpha level of a part (0 to 255) in percent.
int ThemeOpacity(HTHEME Theme, int Part)
{
    int Alpha = 0;
    const auto Result = GetThemeInt(Theme, Part, 0, TMT_ALPHALEVEL, &Alpha);
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), "The theme lacks a Task Manager alpha");
    return (Alpha * 100 + 127) / 255;
}

// The application draws frames, grids and lines opaque and only the fill with its alpha level.
TPalette ThemePalette(bool Dark)
{
    TThemeData ChartView{L"ChartView", L"DarkMode::ChartView"};
    TThemeData TaskManager{L"TaskManager", L"DarkMode::TaskManager"};
    const auto Charts = ChartView.Get(Dcl::TDpi{96});
    const auto Manager = TaskManager.Get(Dcl::TDpi{96});
    if (!Charts || !Manager) throw std::runtime_error("The theme has no ChartView or TaskManager class.");
    const auto& FirstParts = Dark ? DarkFirstChartPart : FirstChartPart;
    const auto& ReferenceParts = Dark ? DarkReferencePart : ReferencePart;
    TPalette Palette{};
    for (std::size_t Index = 0; Index < Palette.Charts.size(); ++Index) {
        const int First = FirstParts[Index];
        Palette.Charts[Index] = {ThemeColor(Charts, First),         ThemeColor(Charts, First + 1),
                                 ThemeColor(Charts, First + 2),     ThemeColor(Charts, First + 3),
                                 ThemeColor(Charts, First + 4),     ThemeOpacity(Charts, First + 4),
                                 ThemeColor(Charts, First + 5),     ThemeColor(Charts, First + 6),
                                 ThemeOpacity(Charts, First + 6),   ThemeColor(Charts, ReferenceParts[Index]),
                                 ThemeColor(Charts, ReferenceParts[Index] + 1, TMT_TEXTCOLOR)};
    }
    const auto CompositionFrame = Dark ? ThemeColor(Manager, SeparatorPart) : ThemeColor(Charts, CompositionFramePart);
    Palette.Composition = {CompositionFrame, ThemeColor(Manager, SeparatorPart),
                           ThemeColor(Manager, InUsePart), ThemeColor(Manager, ModifiedPart),
                           ThemeColor(Manager, AvailablePart)};
    Palette.Background = Dark ? DarkPage : Dcl::TRgbColor{0xFF, 0xFF, 0xFF};
    // Draw the divider in #D9D9D9 on light pages. Use the dark divider color of its other
    // separators.
    const auto DarkLine = ComposeColor(DarkDivider, ToColorRef(DarkPage), DarkDividerAlpha);
    Palette.Divider = Dark ? Dcl::TRgbColor{GetRValue(DarkLine), GetGValue(DarkLine), GetBValue(DarkLine)}
                           : Dcl::TRgbColor{0xD9, 0xD9, 0xD9};
    return Palette;
}

// AeroLite draws the reference lines of CPU, memory and GPU charts in the window text color
// and those of disk and network charts in the highlight color.
TPalette ContrastPalette()
{
    const auto Window = SystemColor(COLOR_WINDOW), WindowText = SystemColor(COLOR_WINDOWTEXT);
    const auto GrayText = SystemColor(COLOR_GRAYTEXT), Highlight = SystemColor(COLOR_HIGHLIGHT);
    TPalette Palette{};
    Palette.Charts.fill(
        {Window, WindowText, Highlight, WindowText, Window, 0, GrayText, Window, 0, WindowText, WindowText});
    Palette.Charts[static_cast<std::size_t>(TResourceKind::Disk)].ReferenceLine = Highlight;
    Palette.Charts[static_cast<std::size_t>(TResourceKind::Network)].ReferenceLine = Highlight;
    Palette.Composition = {WindowText, Highlight, WindowText, GrayText, Window};
    Palette.Background = Window;
    Palette.Divider = GrayText;
    return Palette;
}

} // namespace

COLORREF PageColor()
{
    return Dcl::IsDarkModeEnabled() ? ToColorRef(DarkPage) : Dcl::SystemColor(COLOR_WINDOW);
}

COLORREF PageTextColor()
{
    return Dcl::IsDarkModeEnabled() ? ToColorRef(DarkPageText) : Dcl::SystemColor(COLOR_WINDOWTEXT);
}

Dcl::TColorValue PageBackground()
{
    return Dcl::IsDarkModeEnabled() ? Dcl::TColorValue(DarkPage) : Dcl::TColorValue(Dcl::TSystemColor::Window);
}

Dcl::TColorValue PageText()
{
    return Dcl::IsDarkModeEnabled() ? Dcl::TColorValue(DarkPageText) : Dcl::TColorValue(Dcl::TSystemColor::WindowText);
}

const TPalette& ActivePalette()
{
    if (!Cached) Cached = HighContrast() ? ContrastPalette() : ThemePalette(Dcl::IsDarkModeEnabled());
    return *Cached;
}

void ForgetPalette() noexcept
{
    Cached.reset();
}

} // namespace TaskMambler
