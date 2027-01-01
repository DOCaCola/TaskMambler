#include "app/dialog_layout.hpp"
#include <windows.h>
#include <variant>

namespace TaskMambler {
namespace {

// 50 × 50 dialog units are 75 × 81 px at 96 DPI in the templates' 8 pt fonts, whose dialog
// base units are 6 × 13.
constexpr int DialogLeft = 75, DialogTop = 81;

} // namespace

void PrepareDialog(Dcl::TForm& Owner, Dcl::TForm& Dialog, TDialogFont Font)
{
    const auto Dpi = static_cast<int>(GetDpiForWindow(Owner.GetHandle()));
    POINT Origin{MulDiv(DialogLeft, Dpi, USER_DEFAULT_SCREEN_DPI), MulDiv(DialogTop, Dpi, USER_DEFAULT_SCREEN_DPI)};
    ClientToScreen(Owner.GetHandle(), &Origin);
    auto Geometry = std::get<Dcl::TFormGeometry>(Dialog.GetGeometry());
    Geometry.DesktopPosition = {Origin.x, Origin.y};
    Dialog.SetGeometry(Geometry);
    Dialog.SetFont(Dcl::TExplicitFont{Font == TDialogFont::ShellDlg ? L"MS Shell Dlg" : L"MS Shell Dlg 2", 8 * 64, FW_NORMAL});
}

} // namespace TaskMambler
