#pragma once
#include <dcl/windows.hpp>

namespace TaskMambler {

// Dialog fonts: "MS Shell Dlg" 8 pt, which the font mapper resolves through FontSubstitutes
// (Microsoft Sans Serif), or for a template with DS_SHELLFONT "MS Shell Dlg 2" 8 pt (Tahoma).
enum class TDialogFont { ShellDlg, ShellDlg2 };

// Lays the dialog out as the templates do: 50 × 50 dialog units from the owner's client area, in
// the template's font.
void PrepareDialog(Dcl::TForm& Owner, Dcl::TForm& Dialog, TDialogFont Font);

} // namespace TaskMambler
