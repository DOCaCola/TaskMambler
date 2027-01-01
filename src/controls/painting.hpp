#pragma once
#include <dcl/geometry.hpp>
#include <dcl/windows_color_mode.hpp>
#include <windows.h>
#include <uxtheme.h>
#include <array>
#include <optional>
#include <string_view>

namespace TaskMambler {

// The text styles of the pages. Each role names the theme font the application uses for the same
// element, so the sizes follow the installed theme.
enum class TFontRole {
    Body,          // item text and header labels, TEXTSTYLE body (Segoe UI 9 pt)
    HeaderTotal,   // the system totals above the header labels, TEXTSTYLE 1 (12 pt)
    ResourceTitle, // the resource name above a Performance graph (22 pt)
    ResourceName,  // the device name beside the title (12 pt)
    Heading,       // group rows and the names in the Performance list (12 pt)
    StatLabel,     // statistic labels and readings (9 pt)
    StatValue,     // static statistic values (9 pt)
    DynamicValue,  // statistic values that change with each refresh (16 pt)
    ChartCaption,  // the captions around a graph (8 pt)
    EngineTitle,   // the engine names of the GPU view, the message font at 111 % (10 pt)
    SortGlyph,     // the sort chevron of a column header, Segoe MDL2 Assets 6 pt extra bold
    CellMark,      // the marks at the right of table cells, Segoe Fluent Icons 12 pt
    DimmedBody,    // the values of dimmed process rows, Body at weight 300
};
inline constexpr std::size_t FontRoleCount = 13;

// Whether Windows has Segoe Fluent Icons, the icon font of Windows 11. Windows 10 has only its
// predecessor Segoe MDL2 Assets, which CellMark then uses.
bool FluentIcons();

// Colors of the installed theme's TaskManager class.
enum class TColorRole {
    HeatBorder,         // the right edge of heat cells
    HotHeatBorder,      // the same edge in the row under the pointer
    SelectedHeatBorder, // the same edge in a selected row
    ContendedBorder,    // both edges of the cells of the contended resource
    ResizerTop,         // the column separator of a header, a gradient from top to bottom
    ResizerBottom,
    HeaderLabel,
    HeaderTotal,
    Heading,
    ResourceTitle,
    ResourceName,
    StatLabel,
    StatValue,
    DynamicValue,
    ChartCaption,
};
inline constexpr std::size_t ColorRoleCount = 15;

// The heat palette has a group color at index 0 and eight levels from 1 to 8.
inline constexpr int HeatGroupIndex = 0, HeatLevelCount = 8;
// The palette index for a resource use in percent, from 1 for none to 8 above 99 percent.
int HeatLevel(float Percent);

// The dark mode has five heat levels after the group entry, drawn in the accent's dark shades
// with these opacities over the row. The group entry is transparent.
inline constexpr int DarkHeatLevelCount = 5;
inline constexpr std::array<BYTE, DarkHeatLevelCount + 1> DarkHeatAlpha{0, 43, 115, 186, 255, 255};

// The heat of a cell: Level in the heat palette of the TaskManager theme class and DarkLevel
// in dark mode, each HeatGroupIndex or a level.
struct THeat {
    int Level;
    int DarkLevel;
};
inline constexpr THeat GroupHeat{HeatGroupIndex, HeatGroupIndex};
// The heat of a resource use in percent. The dark levels end at 1, 40, 60, 80 and 100 percent,
// and the first at 2 percent in the Memory columns of Processes and Users.
THeat PercentHeat(float Percent, bool MemoryColumn = false);

// Whether high contrast is on. The state is read once and again after TPaintStyle::Reset,
// which the controls call when the system colors or the theme change.
bool HighContrast();

// A theme handle for a theme class list, opened on first use for the requested DPI. Dark mode
// opens the dark class list for that part, such as DarkMode::ChartView for ChartView. The handle
// is reopened when the DPI or the color mode changes. Close releases it, for example after a
// theme change. The handle belongs to no window, because Windows resolves a class list against a
// window's SetWindowTheme application name and finds no "App::Class" list for a window that DCL
// has themed.
class TThemeData {
public:
    TThemeData(const wchar_t* LightClassList, const wchar_t* DarkClassList)
        : LightClassList_(LightClassList), DarkClassList_(DarkClassList)
    {
    }
    TThemeData(const TThemeData&) = delete;
    TThemeData& operator=(const TThemeData&) = delete;
    ~TThemeData();

    HTHEME Get(Dcl::TDpi Dpi);
    void Close() noexcept;

private:
    const wchar_t* LightClassList_;
    const wchar_t* DarkClassList_;
    HTHEME Handle_ = nullptr;
    unsigned Dpi_ = 0;
    bool Dark_ = false;
};

// The fonts and colors of the installed theme's TaskManager and TEXTSTYLE classes for one
// DPI, shared by the controls of a page. Controls borrow a font only while they paint. A
// request for another DPI releases the fonts of the previous one, and Reset releases
// everything after a theme change and forgets the high contrast state. A theme without these
// classes is an error.
class TPaintStyle {
public:
    TPaintStyle() = default;
    TPaintStyle(const TPaintStyle&) = delete;
    TPaintStyle& operator=(const TPaintStyle&) = delete;
    ~TPaintStyle();

    HFONT Font(TFontRole Role, Dcl::TDpi Dpi);
    COLORREF Color(TColorRole Role, Dcl::TDpi Dpi);
    // A heat palette entry, HeatGroupIndex or a level from HeatLevel.
    COLORREF HeatColor(int Index, Dcl::TDpi Dpi);
    // The color of a dark heat level from 1 to 5: the accent's AccentDark2 shade, and
    // AccentDark1 for the highest level.
    COLORREF DarkHeatColor(int DarkLevel, Dcl::TDpi Dpi);
    // The TaskManager theme class, for its theme parts such as the contended column header.
    HTHEME TaskManagerTheme(Dcl::TDpi Dpi);
    void Reset() noexcept;

private:
    // The colors are read once per theme together with the theme handles.
    struct TColors {
        std::array<COLORREF, ColorRoleCount> Roles;
        std::array<COLORREF, HeatLevelCount + 1> Heat;
        COLORREF AccentDark1, AccentDark2;
    };
    HTHEME Required(TThemeData& Theme, Dcl::TDpi Dpi);
    const TColors& Colors(Dcl::TDpi Dpi);
    void ReleaseFonts() noexcept;

    TThemeData TextStyle_{L"TEXTSTYLE", L"DarkMode::TEXTSTYLE"};
    TThemeData TaskManager_{L"TaskManager", L"DarkMode::TaskManager"};
    unsigned FontDpi_ = 0;
    std::array<HFONT, FontRoleCount> Fonts_{};
    std::optional<TColors> Colors_;
};

// Converts a logical length to device pixels.
int ScaleLength(int Logical, Dcl::TDpi Dpi);
// The dark grid and Performance sidebar wash hovered and selected rows, entries and headers with
// #0FFFFFFF, which is #272727 over the page. Its dividers, header resizers and keyboard focus
// outlines are #16FFFFFF over what lies below.
inline constexpr COLORREF DarkWash = RGB(0x27, 0x27, 0x27), DarkDivider = RGB(0xFF, 0xFF, 0xFF);
inline constexpr BYTE DarkDividerAlpha = 22;
// A color drawn with an opacity from 0 to 255 over a solid color.
COLORREF ComposeColor(COLORREF Over, COLORREF Under, BYTE Alpha);
// The text color of the dimmed rows: COLOR_GRAYTEXT, or #CDCDCD in dark mode.
COLORREF DimmedTextColor();
// Fills a rectangle with the DC brush, so no brush object is created.
void FillSolid(HDC Dc, const RECT& Bounds, COLORREF Color);

// A rectangle as DCL's bounds, for example the area of a control hint.
inline Dcl::TPixelBounds PixelBounds(const RECT& Rect)
{
    return {Rect.left, Rect.top, Rect.right - Rect.left, Rect.bottom - Rect.top};
}
// Draws one line of text into Bounds. Format holds the DrawText alignment flags and
// DT_END_ELLIPSIS when text that does not fit ends in an ellipsis. Otherwise it is clipped.
void DrawLine(HDC Dc, RECT Bounds, std::wstring_view Text, HFONT Font, COLORREF Color, UINT Format);
// The width of one line of text in device pixels.
int MeasureLine(HDC Dc, std::wstring_view Text, HFONT Font);
// The height of one line of text in the font, its tmHeight.
int FontHeight(HFONT Font);
// The control draws text a sixth of its font's height in from each side of the text box, the
// overhang it leaves for glyphs that reach past their advance. This is 2 px for the 9 pt and 12
// pt fonts at 96 DPI.
int TextOverhang(HFONT Font);

} // namespace TaskMambler
