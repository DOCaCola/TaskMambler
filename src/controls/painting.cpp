#include "controls/painting.hpp"
#include "controls/palette.hpp"
#include <roapi.h>
#include <vssym32.h>
#include <windows.ui.viewmanagement.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <cstdlib>
#include <stdexcept>
#include <system_error>

namespace TaskMambler {
namespace {

enum class TThemeClass { TextStyle, TaskManager };

struct TThemeEntry {
    TThemeClass Class;
    int Part, State, Property;
};

// Indexed by TFontRole, without EngineTitle, SortGlyph, CellMark and DimmedBody, which are no
// theme fonts of their own.
constexpr std::array<TThemeEntry, FontRoleCount - 4> FontEntries{{
    {TThemeClass::TextStyle, 4, 0, TMT_FONT},
    {TThemeClass::TextStyle, 1, 0, TMT_FONT},
    {TThemeClass::TaskManager, 14, 0, TMT_FONT},
    {TThemeClass::TaskManager, 15, 0, TMT_FONT},
    {TThemeClass::TaskManager, 16, 0, TMT_FONT},
    {TThemeClass::TaskManager, 17, 0, TMT_FONT},
    {TThemeClass::TaskManager, 18, 0, TMT_FONT},
    {TThemeClass::TaskManager, 19, 0, TMT_FONT},
    {TThemeClass::TaskManager, 44, 0, TMT_FONT},
}};

// Indexed by TColorRole. All are TaskManager parts.
constexpr std::array<TThemeEntry, ColorRoleCount> ColorEntries{{
    {TThemeClass::TaskManager, 2, 0, TMT_FILLCOLOR},
    {TThemeClass::TaskManager, 46, 0, TMT_FILLCOLOR},
    {TThemeClass::TaskManager, 45, 0, TMT_FILLCOLOR},
    {TThemeClass::TaskManager, 12, 1, TMT_FILLCOLOR},
    {TThemeClass::TaskManager, 42, 0, TMT_FILLCOLOR},
    {TThemeClass::TaskManager, 41, 0, TMT_FILLCOLOR},
    {TThemeClass::TaskManager, 24, 1, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 18, 0, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 16, 0, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 14, 0, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 15, 0, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 17, 0, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 18, 0, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 19, 0, TMT_TEXTCOLOR},
    {TThemeClass::TaskManager, 44, 0, TMT_TEXTCOLOR},
}};

// The heat palette is TaskManager parts 3 to 11 in state 1, the group color first.
constexpr int FirstHeatPart = 3;
// The upper bounds in percent of heat levels 1 to 7. Larger values are level 8.
constexpr std::array<float, HeatLevelCount - 1> HeatBounds{0, 9, 19, 39, 59, 79, 99};
// The upper bounds in percent of dark heat levels 1 to 4. Larger values are level 5.
constexpr std::array<float, DarkHeatLevelCount - 1> DarkHeatBounds{1, 40, 60, 80};
constexpr float MemoryFirstDarkBound = 2;

// The dark colors of the roles. The heat edges and the resizer are #16FFFFFF over the page, which
// is 2D2D2D. The table composes its dividers over the cells itself. The application marks no
// contended cells in dark mode. Task Mambler edges them in the border color of the contended
// header, TaskManager part 43, which the dark class draws as the light one. That is the light
// class's part 12. The dark class's part 12 is a blue that matches no header.
constexpr COLORREF DarkEdge = RGB(0x2D, 0x2D, 0x2D), DarkPrimary = RGB(0xFF, 0xFF, 0xFF),
                   DarkSecondary = RGB(0xCD, 0xCD, 0xCD), DarkContended = RGB(0xFC, 0x68, 0x2A);
constexpr std::array<COLORREF, ColorRoleCount> DarkRoleColors{
    DarkEdge,      DarkEdge,    DarkEdge,    DarkContended, DarkEdge,  DarkEdge,      DarkSecondary, DarkPrimary,
    DarkPrimary,   DarkPrimary, DarkPrimary, DarkSecondary, DarkPrimary, DarkPrimary, DarkSecondary};

constexpr int SortGlyphPoints = 6, CellMarkPoints = 12;

// The cached high contrast state of the UI thread.
std::optional<bool> HighContrastState;

void CheckTheme(HRESULT Result)
{
    if (FAILED(Result))
        throw std::system_error(Result, std::system_category(), "The theme's TaskManager class lacks a value");
}

void CheckAccent(HRESULT Result)
{
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), "The accent colors cannot be read");
}

COLORREF ToColorRef(ABI::Windows::UI::Color Color)
{
    return RGB(Color.R, Color.G, Color.B);
}

} // namespace

bool FluentIcons()
{
    static const bool Installed = [] {
        LOGFONTW Query{};
        Query.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(Query.lfFaceName, L"Segoe Fluent Icons");
        bool Found = false;
        const auto Screen = GetDC(nullptr);
        EnumFontFamiliesExW(
            Screen, &Query,
            [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM Found) {
                *reinterpret_cast<bool*>(Found) = true;
                return 0;
            },
            reinterpret_cast<LPARAM>(&Found), 0);
        ReleaseDC(nullptr, Screen);
        return Found;
    }();
    return Installed;
}

int HeatLevel(float Percent)
{
    for (std::size_t Index = 0; Index < HeatBounds.size(); ++Index)
        if (Percent <= HeatBounds[Index]) return static_cast<int>(Index) + 1;
    return HeatLevelCount;
}

THeat PercentHeat(float Percent, bool MemoryColumn)
{
    int DarkLevel = DarkHeatLevelCount;
    for (std::size_t Index = DarkHeatBounds.size(); Index-- > 0;) {
        const float Bound = Index == 0 && MemoryColumn ? MemoryFirstDarkBound : DarkHeatBounds[Index];
        if (Percent <= Bound) DarkLevel = static_cast<int>(Index) + 1;
    }
    return {HeatLevel(Percent), DarkLevel};
}

bool HighContrast()
{
    if (!HighContrastState) {
        HIGHCONTRASTW Contrast{sizeof(Contrast)};
        HighContrastState = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Contrast), &Contrast, 0) &&
                            (Contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }
    return *HighContrastState;
}

TThemeData::~TThemeData()
{
    Close();
}

HTHEME TThemeData::Get(Dcl::TDpi Dpi)
{
    const bool Dark = Dcl::IsDarkModeEnabled();
    if (Handle_ && Dpi.Value == Dpi_ && Dark == Dark_) return Handle_;
    Close();
    Handle_ = OpenThemeDataForDpi(nullptr, Dark ? DarkClassList_ : LightClassList_, Dpi.Value);
    Dpi_ = Dpi.Value;
    Dark_ = Dark;
    return Handle_;
}

void TThemeData::Close() noexcept
{
    if (Handle_) CloseThemeData(Handle_);
    Handle_ = nullptr;
}

TPaintStyle::~TPaintStyle()
{
    ReleaseFonts();
}

HTHEME TPaintStyle::Required(TThemeData& Theme, Dcl::TDpi Dpi)
{
    const auto Handle = Theme.Get(Dpi);
    if (!Handle) throw std::runtime_error("The theme has no TaskManager or TEXTSTYLE class.");
    return Handle;
}

HTHEME TPaintStyle::TaskManagerTheme(Dcl::TDpi Dpi)
{
    return Required(TaskManager_, Dpi);
}

HFONT TPaintStyle::Font(TFontRole Role, Dcl::TDpi Dpi)
{
    if (Dpi.Value != FontDpi_) {
        ReleaseFonts();
        FontDpi_ = Dpi.Value;
    }
    auto& Font = Fonts_[static_cast<std::size_t>(Role)];
    if (Font) return Font;

    LOGFONTW Description{};
    if (Role == TFontRole::SortGlyph || Role == TFontRole::CellMark) {
        const bool Sort = Role == TFontRole::SortGlyph;
        Description.lfHeight = -MulDiv(Sort ? SortGlyphPoints : CellMarkPoints, static_cast<int>(Dpi.Value), 72);
        Description.lfWeight = Sort ? FW_EXTRABOLD : FW_NORMAL;
        Description.lfCharSet = DEFAULT_CHARSET;
        Description.lfQuality = CLEARTYPE_QUALITY;
        wcscpy_s(Description.lfFaceName, !Sort && FluentIcons() ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    } else if (Role == TFontRole::EngineTitle) {
        // Page text uses the message font at 111%.
        NONCLIENTMETRICSW Metrics{sizeof(Metrics)};
        if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0, Dpi.Value))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "SystemParametersInfoForDpi");
        Description = Metrics.lfMessageFont;
        Description.lfHeight = MulDiv(Description.lfHeight, 111, 100);
    } else {
        // Theme handles opened for a DPI return their fonts scaled to that DPI. The renderer
        // converts a theme font into whole points with integer division and scales those back, so
        // the 16 pt statistic font (-21 px at 96 DPI) draws at 15 pt. The application dims rows
        // with the body font at weight 300.
        const bool Dimmed = Role == TFontRole::DimmedBody;
        const auto& Entry = FontEntries[static_cast<std::size_t>(Dimmed ? TFontRole::Body : Role)];
        auto& Theme = Entry.Class == TThemeClass::TextStyle ? TextStyle_ : TaskManager_;
        CheckTheme(GetThemeFont(Required(Theme, Dpi), nullptr, Entry.Part, Entry.State, Entry.Property, &Description));
        const int Points = -72 * Description.lfHeight / static_cast<int>(Dpi.Value);
        Description.lfHeight = -MulDiv(Points, static_cast<int>(Dpi.Value), 72);
        if (Dimmed) Description.lfWeight = FW_LIGHT;
    }
    Font = CreateFontIndirectW(&Description);
    if (!Font) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateFontIndirectW");
    return Font;
}

const TPaintStyle::TColors& TPaintStyle::Colors(Dcl::TDpi Dpi)
{
    if (Colors_) return *Colors_;
    TColors Colors{};
    if (!Dcl::IsDarkModeEnabled()) {
        const auto Theme = TaskManagerTheme(Dpi);
        for (std::size_t Index = 0; Index < ColorEntries.size(); ++Index) {
            const auto& Entry = ColorEntries[Index];
            CheckTheme(GetThemeColor(Theme, Entry.Part, Entry.State, Entry.Property, &Colors.Roles[Index]));
        }
        for (int Index = 0; Index <= HeatLevelCount; ++Index)
            CheckTheme(GetThemeColor(Theme, FirstHeatPart + Index, 1, TMT_FILLCOLOR, &Colors.Heat[Index]));
    } else {
        Colors.Roles = DarkRoleColors;
        // Use the two dark accent shades from Windows color settings for the heat map.
        using namespace ABI::Windows::UI::ViewManagement;
        Microsoft::WRL::ComPtr<IInspectable> Instance;
        CheckAccent(RoActivateInstance(
            Microsoft::WRL::Wrappers::HStringReference(RuntimeClass_Windows_UI_ViewManagement_UISettings).Get(),
            &Instance));
        Microsoft::WRL::ComPtr<IUISettings3> Settings;
        CheckAccent(Instance.As(&Settings));
        ABI::Windows::UI::Color Accent{};
        CheckAccent(Settings->GetColorValue(UIColorType_AccentDark1, &Accent));
        Colors.AccentDark1 = ToColorRef(Accent);
        CheckAccent(Settings->GetColorValue(UIColorType_AccentDark2, &Accent));
        Colors.AccentDark2 = ToColorRef(Accent);
    }
    return Colors_.emplace(Colors);
}

COLORREF TPaintStyle::Color(TColorRole Role, Dcl::TDpi Dpi)
{
    return Colors(Dpi).Roles[static_cast<std::size_t>(Role)];
}

COLORREF TPaintStyle::HeatColor(int Index, Dcl::TDpi Dpi)
{
    return Colors(Dpi).Heat.at(static_cast<std::size_t>(Index));
}

COLORREF TPaintStyle::DarkHeatColor(int DarkLevel, Dcl::TDpi Dpi)
{
    const auto& Values = Colors(Dpi);
    return DarkLevel == DarkHeatLevelCount ? Values.AccentDark1 : Values.AccentDark2;
}

void TPaintStyle::Reset() noexcept
{
    ReleaseFonts();
    FontDpi_ = 0;
    Colors_.reset();
    TextStyle_.Close();
    TaskManager_.Close();
    HighContrastState.reset();
    ForgetPalette();
}

void TPaintStyle::ReleaseFonts() noexcept
{
    for (auto& Font : Fonts_) {
        if (Font) DeleteObject(Font);
        Font = nullptr;
    }
}

int ScaleLength(int Logical, Dcl::TDpi Dpi)
{
    return MulDiv(Logical, static_cast<int>(Dpi.Value), 96);
}

COLORREF DimmedTextColor()
{
    return Dcl::IsDarkModeEnabled() ? RGB(0xCD, 0xCD, 0xCD) : Dcl::SystemColor(COLOR_GRAYTEXT);
}

COLORREF ComposeColor(COLORREF Over, COLORREF Under, BYTE Alpha)
{
    const auto Channel = [Alpha](BYTE Top, BYTE Bottom) {
        return static_cast<BYTE>((Top * Alpha + Bottom * (255 - Alpha) + 127) / 255);
    };
    return RGB(Channel(GetRValue(Over), GetRValue(Under)), Channel(GetGValue(Over), GetGValue(Under)),
               Channel(GetBValue(Over), GetBValue(Under)));
}

void FillSolid(HDC Dc, const RECT& Bounds, COLORREF Color)
{
    SetDCBrushColor(Dc, Color);
    FillRect(Dc, &Bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void DrawLine(HDC Dc, RECT Bounds, std::wstring_view Text, HFONT Font, COLORREF Color, UINT Format)
{
    const auto Previous = SelectObject(Dc, Font);
    SetTextColor(Dc, Color);
    SetBkMode(Dc, TRANSPARENT);
    DrawTextW(Dc, Text.data(), static_cast<int>(Text.size()), &Bounds,
              Format | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(Dc, Previous);
}

int MeasureLine(HDC Dc, std::wstring_view Text, HFONT Font)
{
    const auto Previous = SelectObject(Dc, Font);
    SIZE Extent{};
    GetTextExtentPoint32W(Dc, Text.data(), static_cast<int>(Text.size()), &Extent);
    SelectObject(Dc, Previous);
    return Extent.cx;
}

int FontHeight(HFONT Font)
{
    const auto Dc = GetDC(nullptr);
    const auto Previous = SelectObject(Dc, Font);
    TEXTMETRICW Metrics{};
    GetTextMetricsW(Dc, &Metrics);
    SelectObject(Dc, Previous);
    ReleaseDC(nullptr, Dc);
    return Metrics.tmHeight;
}

int TextOverhang(HFONT Font)
{
    LOGFONTW Description{};
    if (GetObjectW(Font, sizeof(Description), &Description) == 0)
        throw std::runtime_error("The font cannot be described.");
    return std::abs(static_cast<int>(Description.lfHeight)) / 6;
}

} // namespace TaskMambler
