#pragma once
#include <dcl/windows_images.hpp>
#include <windows.h>
#include <vector>

namespace TaskMambler {

// A toolbar icon: a character of Segoe Fluent Icons, the icon font, and the character of Segoe
// MDL2 Assets that stands in on Windows 10.
struct TIconGlyph {
    wchar_t Fluent;
    wchar_t Legacy;
    bool operator==(const TIconGlyph&) const = default;
};

// The icons of the command bar. Where Segoe MDL2 Assets lacks the character, a similar one stands
// in.
namespace Glyphs {
inline constexpr TIconGlyph None{0, 0};
inline constexpr TIconGlyph FewerDetails{0xE70E, 0xE70E};
inline constexpr TIconGlyph MoreDetails{0xE70D, 0xE70D};
inline constexpr TIconGlyph RunNewTask{0xEFDA, 0xECC8};
inline constexpr TIconGlyph EndTask{0xE733, 0xF140};
inline constexpr TIconGlyph EndProcess{0xF140, 0xF140};
inline constexpr TIconGlyph Restart{0xE777, 0xE777};
inline constexpr TIconGlyph EfficiencyMode{0xF1E8, 0xEC0A};
inline constexpr TIconGlyph Copy{0xE8C8, 0xE8C8};
inline constexpr TIconGlyph ResourceMonitor{0xEC48, 0xEC48};
inline constexpr TIconGlyph OpenApp{0xE8A7, 0xE8A7};
inline constexpr TIconGlyph Enable{0xF78C, 0xF78C};
inline constexpr TIconGlyph Disable{0xE733, 0xF140};
inline constexpr TIconGlyph Properties{0xE679, 0xE946};
inline constexpr TIconGlyph OpenFileLocation{0xED25, 0xED25};
inline constexpr TIconGlyph SearchOnline{0xF78B, 0xF78B};
inline constexpr TIconGlyph SwitchUser{0xE748, 0xE748};
inline constexpr TIconGlyph SignOut{0xF3B1, 0xF3B1};
inline constexpr TIconGlyph Disconnect{0xF69B, 0xE8F8};
inline constexpr TIconGlyph ManageUserAccounts{0xE716, 0xE716};
inline constexpr TIconGlyph Start{0xE768, 0xE768};
inline constexpr TIconGlyph Stop{0xE71A, 0xE71A};
inline constexpr TIconGlyph OpenServices{0xE7C5, 0xE7C5};
inline constexpr TIconGlyph GoToDetails{0xE8FD, 0xE8FD};
inline constexpr TIconGlyph SeeMore{0xE712, 0xE712};
} // namespace Glyphs

// The icons of the toolbar's commands in an image list of the form. Each icon is its glyph in
// the toolbar's text color, drawn for every scale from 100 to 300 percent, so the toolbar
// shows it sharp at any DPI. An icon is drawn when first asked for and again in the colors in
// effect after Recolor.
class TCommandIcons {
public:
    explicit TCommandIcons(Dcl::TImageList& Images) : Images_(Images) {}

    Dcl::TImageList& Images() const noexcept { return Images_; }
    // The glyph's position in the image list.
    int Index(TIconGlyph Glyph);
    // Draws every icon again, after the color mode, the system colors or the theme changed.
    void Recolor();

private:
    Dcl::TImageAsset Draw(TIconGlyph Glyph) const;

    Dcl::TImageList& Images_;
    // The glyphs in image list order.
    std::vector<TIconGlyph> Glyphs_;
};

} // namespace TaskMambler
