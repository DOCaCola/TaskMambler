// The start-to-first-paint floor of the machine for tools/check_budgets.py: a plain Win32
// window with Task Mambler's menu bar and tab strip and no other content, timed as
// TaskMambler.exe --measure times its first frame. Process creation, loading, injected
// hook DLLs and the first window of a process cost the same in both, so the budget is
// checked as a margin above this time.
#include <windows.h>
#include <commctrl.h>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

namespace {

std::uint64_t FileTimeValue(const FILETIME& Time)
{
    return (static_cast<std::uint64_t>(Time.dwHighDateTime) << 32) | Time.dwLowDateTime;
}

LRESULT CALLBACK WindowProcedure(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam)
{
    return DefWindowProcW(Window, Message, WParam, LParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE Instance, HINSTANCE, PWSTR, int ShowCommand)
{
    const INITCOMMONCONTROLSEX Controls{sizeof(Controls), ICC_TAB_CLASSES};
    InitCommonControlsEx(&Controls);
    WNDCLASSW Class{};
    Class.lpfnWndProc = WindowProcedure;
    Class.hInstance = Instance;
    Class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    Class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    Class.lpszClassName = L"TaskMamblerFirstPaintFloor";
    RegisterClassW(&Class);

    const HMENU Menu = CreateMenu();
    for (const wchar_t* Name : {L"&File", L"&Options", L"&View"}) {
        const HMENU Popup = CreatePopupMenu();
        AppendMenuW(Popup, MF_STRING, 1, L"Item");
        AppendMenuW(Menu, MF_POPUP, reinterpret_cast<UINT_PTR>(Popup), Name);
    }
    const HWND Window = CreateWindowExW(0, Class.lpszClassName, L"First paint floor", WS_OVERLAPPEDWINDOW,
                                        CW_USEDEFAULT, CW_USEDEFAULT, 660, 680, nullptr, Menu, Instance, nullptr);
    const HWND Tabs = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE, 0, 2, 640, 28, Window, nullptr,
                                      Instance, nullptr);
    SendMessageW(Tabs, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
    for (const wchar_t* Name : {L"Processes", L"Performance", L"App history", L"Startup", L"Users", L"Details",
                                L"Services"}) {
        TCITEMW Item{};
        Item.mask = TCIF_TEXT;
        Item.pszText = const_cast<wchar_t*>(Name);
        SendMessageW(Tabs, TCM_INSERTITEMW, TabCtrl_GetItemCount(Tabs), reinterpret_cast<LPARAM>(&Item));
    }
    ShowWindow(Window, ShowCommand);
    UpdateWindow(Window);

    FILETIME Creation{}, Exit{}, Kernel{}, User{}, Now{};
    GetProcessTimes(GetCurrentProcess(), &Creation, &Exit, &Kernel, &User);
    GetSystemTimePreciseAsFileTime(&Now);
    std::printf("first_paint ms=%.1f\n", static_cast<double>(FileTimeValue(Now) - FileTimeValue(Creation)) / 10000.0);
    return 0;
}
