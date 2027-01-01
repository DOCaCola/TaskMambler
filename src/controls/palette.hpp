#pragma once
#include <dcl/color.hpp>
#include <dcl/windows_color_mode.hpp>
#include <windows.h>
#include <array>
#include <cstddef>

namespace TaskMambler {

enum class TResourceKind { Cpu, Memory, Disk, Network, Gpu };

// The colors of one resource's trend graphs.
struct TChartColors {
    Dcl::TRgbColor Background, Frame, Grid, Line, Fill;
    // The opacity of the area under the line in percent.
    int FillOpacity;
    // The line of the second series, such as kernel time, and the area under it with its
    // opacity in percent, which only the CPU graphs fill.
    Dcl::TRgbColor SecondLine, SecondFill;
    int SecondFillOpacity;
    // The scale reference line of disk transfer and network graphs and its label.
    Dcl::TRgbColor ReferenceLine, ReferenceText;
};

// The colors of the memory composition bar.
struct TCompositionColors {
    Dcl::TRgbColor Frame, Separator, InUse, Modified;
    // Standby and free memory.
    Dcl::TRgbColor Available;
};

// The colors of the Performance page.
struct TPalette {
    std::array<TChartColors, 5> Charts;
    TCompositionColors Composition;
    Dcl::TRgbColor Background;
    // The line of the divider between the resource list and the details.
    Dcl::TRgbColor Divider;

    const TChartColors& Chart(TResourceKind Kind) const { return Charts[static_cast<std::size_t>(Kind)]; }
};

constexpr COLORREF ToColorRef(Dcl::TRgbColor Color)
{
    return RGB(Color.Red, Color.Green, Color.Blue);
}

// A system color (COLOR_WINDOW and so on) as an RGB value.
inline Dcl::TRgbColor SystemColor(int Index)
{
    const auto Color = Dcl::SystemColor(Index);
    return {GetRValue(Color), GetGValue(Color), GetBValue(Color)};
}

// The background and text of the pages: the window colors, or in dark mode the grid colors,
// #191919 and white, which are darker than DCL's dark window color. PageBackground and PageText
// name the window colors as system colors outside dark mode, so DCL controls follow changes of
// the system colors.
COLORREF PageColor();
COLORREF PageTextColor();
Dcl::TColorValue PageBackground();
Dcl::TColorValue PageText();
// The dark mode draws the Performance sidebar's mini graphs on #292929.
inline constexpr Dcl::TRgbColor DarkMiniGraphBackground{0x29, 0x29, 0x29};

// The colors in effect, read on first use and again after ForgetPalette. Outside high contrast
// they are the chart colors of the installed theme's ChartView class and the memory composition
// colors of its TaskManager class, on a white page. In high contrast they are the system colors
// the AeroLite theme gives the same parts: window backgrounds, window text lines and frames,
// highlight grid lines and gray text second lines. A theme without these classes is an error.
const TPalette& ActivePalette();
// Forgets the colors after the theme or the system colors changed. TPaintStyle::Reset calls it.
void ForgetPalette() noexcept;

} // namespace TaskMambler
