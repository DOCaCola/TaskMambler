// Writes the UI Automation tree of a process's main window as text for tools/check_uia_trees.py.
// The native UIA client applies the system's proxies as screen readers see them. Each element
// shows its control type, name, help text and patterns. Bounds, values and states are left out,
// so the text depends on the window's content only. The title bar and the menu bar come from
// Windows' nonclient proxy, which names them in the system's language, so they are left out too.
// After the tree it presses Tab, Shift+Tab and Ctrl+Tab in a fixed sequence and writes the
// element that has the keyboard focus after each key, which is what a screen reader announces.
// The program runs on a desktop of its own, so neither the pointer nor other windows change what
// the proxies report, for example the help text of the list item under the pointer. The readout
// runs in a second instance of this tool on that desktop, because UI Automation starts threads
// and windows of its own, which only reach the program from the same desktop. Usage:
// uia_tree_dump.exe MAXIMUM-CHILDREN SETTLE-MILLISECONDS COMMAND-LINE Prints the tree and waits
// for the program to end.
#include <UIAutomation.h>
#include <windows.h>
#include <array>
#include <cstdio>
#include <cwchar>
#include <fcntl.h>
#include <format>
#include <io.h>
#include <string>
#include <utility>

namespace {

constexpr std::array<const wchar_t*, 41> ControlTypeNames{
    L"Button", L"Calendar", L"CheckBox", L"ComboBox", L"Edit", L"Hyperlink", L"Image", L"ListItem", L"List",
    L"Menu", L"MenuBar", L"MenuItem", L"ProgressBar", L"RadioButton", L"ScrollBar", L"Slider", L"Spinner",
    L"StatusBar", L"Tab", L"TabItem", L"Text", L"ToolBar", L"ToolTip", L"Tree", L"TreeItem", L"Custom",
    L"Group", L"Thumb", L"DataGrid", L"DataItem", L"Document", L"SplitButton", L"Window", L"Pane", L"Header",
    L"HeaderItem", L"Table", L"TitleBar", L"Separator", L"SemanticZoom", L"AppBar"};

constexpr std::array<std::pair<PATTERNID, const wchar_t*>, 17> Patterns{{
    {UIA_InvokePatternId, L"Invoke"},
    {UIA_SelectionPatternId, L"Selection"},
    {UIA_ValuePatternId, L"Value"},
    {UIA_RangeValuePatternId, L"RangeValue"},
    {UIA_ScrollPatternId, L"Scroll"},
    {UIA_ExpandCollapsePatternId, L"ExpandCollapse"},
    {UIA_GridPatternId, L"Grid"},
    {UIA_GridItemPatternId, L"GridItem"},
    {UIA_WindowPatternId, L"Window"},
    {UIA_SelectionItemPatternId, L"SelectionItem"},
    {UIA_TablePatternId, L"Table"},
    {UIA_TableItemPatternId, L"TableItem"},
    {UIA_TextPatternId, L"Text"},
    {UIA_TogglePatternId, L"Toggle"},
    {UIA_TransformPatternId, L"Transform"},
    {UIA_ScrollItemPatternId, L"ScrollItem"},
    {UIA_ItemContainerPatternId, L"ItemContainer"},
}};

IUIAutomationTreeWalker* Walker = nullptr;
IUIAutomation* Automation = nullptr;
int MaximumChildren = 0;

struct TKey {
    const wchar_t* Name;
    BYTE Key;
    BYTE Modifier;
};

// Around the page and back to the tab strip in both directions, then on to the next page.
constexpr std::array<TKey, 11> Keys{{
    {L"Tab", VK_TAB, 0},
    {L"Tab", VK_TAB, 0},
    {L"Tab", VK_TAB, 0},
    {L"Tab", VK_TAB, 0},
    {L"Tab", VK_TAB, 0},
    {L"Shift+Tab", VK_TAB, VK_SHIFT},
    {L"Shift+Tab", VK_TAB, VK_SHIFT},
    {L"Shift+Tab", VK_TAB, VK_SHIFT},
    {L"Shift+Tab", VK_TAB, VK_SHIFT},
    {L"Shift+Tab", VK_TAB, VK_SHIFT},
    {L"Ctrl+Tab", VK_TAB, VK_CONTROL},
}};
constexpr DWORD KeyPause = 100;
constexpr int MaximumReadings = 30;

struct TFind {
    DWORD Process;
    HWND Window;
};

BOOL CALLBACK FindMainWindow(HWND Window, LPARAM Parameter)
{
    auto& Find = *reinterpret_cast<TFind*>(Parameter);
    DWORD Process = 0;
    GetWindowThreadProcessId(Window, &Process);
    if (Process != Find.Process || !IsWindowVisible(Window) || GetWindow(Window, GW_OWNER) ||
        (GetWindowLongW(Window, GWL_STYLE) & WS_CAPTION) != WS_CAPTION)
        return TRUE;
    Find.Window = Window;
    return FALSE;
}

// Starts a process on the desktop with the given standard handles, which it inherits.
PROCESS_INFORMATION Start(std::wstring CommandLine, wchar_t* DesktopName, HANDLE Output, HANDLE Errors)
{
    SetHandleInformation(Output, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    SetHandleInformation(Errors, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    STARTUPINFOW Startup{sizeof Startup};
    Startup.lpDesktop = DesktopName;
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdOutput = Output;
    Startup.hStdError = Errors;
    PROCESS_INFORMATION Process{};
    if (!CreateProcessW(nullptr, CommandLine.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &Startup, &Process))
        std::fwprintf(stderr, L"%s could not be started (error %lu).\n", CommandLine.c_str(), GetLastError());
    return Process;
}

DWORD Finish(const PROCESS_INFORMATION& Process)
{
    WaitForSingleObject(Process.hProcess, INFINITE);
    DWORD ExitCode = 0;
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return ExitCode;
}

std::wstring Text(BSTR Value)
{
    std::wstring Result = Value ? Value : L"";
    SysFreeString(Value);
    return Result;
}

// Control type, name, help text and patterns of the element.
std::wstring Describe(IUIAutomationElement* Element, CONTROLTYPEID Type)
{
    BSTR Name = nullptr, Help = nullptr;
    Element->get_CurrentName(&Name);
    Element->get_CurrentHelpText(&Help);
    const auto Index = static_cast<std::size_t>(Type - UIA_ButtonControlTypeId);
    std::wstring Line = Index < ControlTypeNames.size() ? ControlTypeNames[Index] : std::to_wstring(Type).c_str();
    Line += L" '" + Text(Name) + L"'";
    if (const auto HelpText = Text(Help); !HelpText.empty()) Line += L" help='" + HelpText + L"'";
    for (const auto& [Id, PatternName] : Patterns) {
        IUnknown* Pattern = nullptr;
        if (SUCCEEDED(Element->GetCurrentPattern(Id, &Pattern)) && Pattern) {
            Line += L" +";
            Line += PatternName;
            Pattern->Release();
        }
    }
    return Line;
}

void Dump(IUIAutomationElement* Element, int Depth)
{
    CONTROLTYPEID Type = 0;
    Element->get_CurrentControlType(&Type);
    if (Type == UIA_TitleBarControlTypeId || Type == UIA_MenuBarControlTypeId) return;
    std::wprintf(L"%*s%s\n", Depth * 2, L"", Describe(Element, Type).c_str());
    IUIAutomationElement* Child = nullptr;
    Walker->GetFirstChildElement(Element, &Child);
    int Count = 0;
    for (; Child && Count < MaximumChildren; ++Count) {
        Dump(Child, Depth + 1);
        IUIAutomationElement* Next = nullptr;
        Walker->GetNextSiblingElement(Child, &Next);
        Child->Release();
        Child = Next;
    }
    if (!Child) return;
    Child->Release();
    std::wprintf(L"%*s...\n", (Depth + 1) * 2, L"");
}

HWND FocusWindow(DWORD Thread)
{
    GUITHREADINFO Info{sizeof Info};
    GetGUIThreadInfo(Thread, &Info);
    return Info.hwndFocus ? Info.hwndFocus : Info.hwndActive;
}

// Posts the key to the focused window as the keyboard would. The input state is shared with
// the program's thread, so it sees the modifier.
void Press(DWORD Thread, const TKey& Key)
{
    BYTE State[256]{};
    GetKeyboardState(State);
    State[Key.Key] = 0x80;
    if (Key.Modifier) State[Key.Modifier] = 0x80;
    SetKeyboardState(State);
    PostMessageW(FocusWindow(Thread), WM_KEYDOWN, Key.Key, 1);
    Sleep(KeyPause);
    State[Key.Key] = 0;
    if (Key.Modifier) State[Key.Modifier] = 0;
    SetKeyboardState(State);
    PostMessageW(FocusWindow(Thread), WM_KEYUP, Key.Key, 0xC0000001);
}

// The private desktop never receives input, so UI Automation has no system focus there. The
// focused element is the descendant of the focused window that reports keyboard focus, or the
// window itself. The focus can move to another window while it is read, so a window that UI
// Automation cannot resolve gives a reading of its own, which the next reading replaces.
std::wstring FocusText(DWORD Thread)
{
    const auto Window = FocusWindow(Thread);
    IUIAutomationElement* Element = nullptr;
    if (const auto Result = Automation->ElementFromHandle(Window, &Element); FAILED(Result))
        return std::format(L"<window {} not available: 0x{:08X}>", static_cast<const void*>(Window),
                           static_cast<unsigned long>(Result));
    VARIANT True{};
    True.vt = VT_BOOL;
    True.boolVal = VARIANT_TRUE;
    IUIAutomationCondition* HasFocus = nullptr;
    Automation->CreatePropertyCondition(UIA_HasKeyboardFocusPropertyId, True, &HasFocus);
    IUIAutomationElement* Focused = nullptr;
    Element->FindFirst(TreeScope_Descendants, HasFocus, &Focused);
    HasFocus->Release();
    if (Focused) {
        Element->Release();
        Element = Focused;
    }
    CONTROLTYPEID Type = 0;
    Element->get_CurrentControlType(&Type);
    auto Text = Describe(Element, Type);
    Element->Release();
    return Text;
}

// A posted key takes effect whenever the program gets to it, so the focus counts once two
// readings a short time apart are the same.
void WriteFocus(const wchar_t* Step, DWORD Thread)
{
    auto Text = FocusText(Thread);
    for (int Reading = 0; Reading < MaximumReadings; ++Reading) {
        Sleep(KeyPause);
        auto Next = FocusText(Thread);
        if (Next == Text) break;
        Text = std::move(Next);
    }
    std::wprintf(L"%s: %s\n", Step, Text.c_str());
}

// The readout on the program's desktop: uia_tree_dump.exe --dump PROCESS-ID MAXIMUM-CHILDREN
int DumpProcess(DWORD ProcessId)
{
    TFind Find{ProcessId, nullptr};
    EnumWindows(FindMainWindow, reinterpret_cast<LPARAM>(&Find));
    if (!Find.Window) {
        std::fwprintf(stderr, L"The process has no visible main window.\n");
        return 3;
    }
    // Output in UTF-8 whatever the console's code page.
    _setmode(_fileno(stdout), _O_U8TEXT);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Automation));
    Automation->get_RawViewWalker(&Walker);
    IUIAutomationElement* Root = nullptr;
    Automation->ElementFromHandle(Find.Window, &Root);
    Dump(Root, 0);
    Root->Release();
    const DWORD Thread = GetWindowThreadProcessId(Find.Window, nullptr);
    AttachThreadInput(GetCurrentThreadId(), Thread, TRUE);
    SetActiveWindow(Find.Window);
    std::wprintf(L"\n");
    WriteFocus(L"Start", Thread);
    for (const auto& Key : Keys) {
        Press(Thread, Key);
        WriteFocus(Key.Name, Thread);
    }
    Walker->Release();
    Automation->Release();
    CoUninitialize();
    return 0;
}

} // namespace

int wmain(int Count, wchar_t** Arguments)
{
    if (Count == 4 && std::wcscmp(Arguments[1], L"--dump") == 0) {
        MaximumChildren = _wtoi(Arguments[3]);
        return DumpProcess(static_cast<DWORD>(_wtoi(Arguments[2])));
    }
    if (Count != 4) {
        std::fwprintf(stderr, L"Usage: uia_tree_dump.exe MAXIMUM-CHILDREN SETTLE-MILLISECONDS COMMAND-LINE\n");
        return 2;
    }
    wchar_t DesktopName[] = L"TaskMamblerUia";
    const HDESK Desktop = CreateDesktopW(DesktopName, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!Desktop) {
        std::fwprintf(stderr, L"The desktop could not be created (error %lu).\n", GetLastError());
        return 3;
    }
    // The program's own output is not part of the tree.
    SECURITY_ATTRIBUTES Inheritable{sizeof Inheritable, nullptr, TRUE};
    const HANDLE Discard = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &Inheritable,
                                       OPEN_EXISTING, 0, nullptr);
    const HANDLE Errors = GetStdHandle(STD_ERROR_HANDLE);
    const auto Program = Start(Arguments[3], DesktopName, Discard, Errors);
    if (!Program.hProcess) return 3;
    Sleep(static_cast<DWORD>(_wtoi(Arguments[2])));
    wchar_t Self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, Self, MAX_PATH);
    const auto DumpCommand =
        L"\"" + std::wstring(Self) + L"\" --dump " + std::to_wstring(Program.dwProcessId) + L" " + Arguments[1];
    const auto Reader = Start(DumpCommand, DesktopName, GetStdHandle(STD_OUTPUT_HANDLE), Errors);
    int Result = 0;
    if (!Reader.hProcess) {
        Result = 3;
    } else if (const auto ExitCode = Finish(Reader); ExitCode != 0) {
        std::fwprintf(stderr, L"The readout ended with %lu.\n", ExitCode);
        Result = 3;
    }
    if (const auto ExitCode = Finish(Program); ExitCode != 0) {
        std::fwprintf(stderr, L"The program ended with %lu.\n", ExitCode);
        Result = 4;
    }
    CloseHandle(Discard);
    CloseDesktop(Desktop);
    return Result;
}
