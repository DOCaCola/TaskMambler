// Starts a program on a desktop of its own, captures the client area of its main window and
// writes it as a 32-bit bitmap for tools/check_screenshots.py. No pointer, other window or user
// input reaches the private desktop, so the capture shows the window's content only. Prints the
// window's DPI and waits for the program to end. Usage: desktop_capture.exe OUTPUT.bmp
// SETTLE-MILLISECONDS COMMAND-LINE
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace {

constexpr int MaximumAttempts = 25;
constexpr DWORD AttemptPause = 200;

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

struct TPicture {
    LONG Width = 0, Height = 0;
    std::vector<std::uint32_t> Pixels; // bottom-up rows

    bool operator==(const TPicture&) const = default;
};

TPicture Capture(HWND Window)
{
    RECT Client{};
    GetClientRect(Window, &Client);
    TPicture Picture{Client.right, Client.bottom};
    BITMAPINFOHEADER Header{sizeof(BITMAPINFOHEADER), Picture.Width, Picture.Height, 1, 32, BI_RGB};
    void* Bits = nullptr;
    const HDC Screen = GetDC(nullptr);
    const HDC Memory = CreateCompatibleDC(Screen);
    const HBITMAP Bitmap =
        CreateDIBSection(Screen, reinterpret_cast<BITMAPINFO*>(&Header), DIB_RGB_COLORS, &Bits, nullptr, 0);
    const auto Previous = SelectObject(Memory, Bitmap);
    // The window's own surface holds what it has painted. PrintWindow would make the window paint
    // again and can return that paint half done.
    const HDC Surface = GetDC(Window);
    BitBlt(Memory, 0, 0, Picture.Width, Picture.Height, Surface, 0, 0, SRCCOPY);
    ReleaseDC(Window, Surface);
    GdiFlush();
    const auto* First = static_cast<const std::uint32_t*>(Bits);
    Picture.Pixels.assign(First, First + static_cast<std::size_t>(Picture.Width) * Picture.Height);
    SelectObject(Memory, Previous);
    DeleteObject(Bitmap);
    DeleteDC(Memory);
    ReleaseDC(nullptr, Screen);
    return Picture;
}

void WriteBitmap(const wchar_t* Path, const TPicture& Picture)
{
    BITMAPINFOHEADER Header{sizeof(BITMAPINFOHEADER), Picture.Width, Picture.Height, 1, 32, BI_RGB};
    const auto Size = static_cast<DWORD>(Picture.Pixels.size() * sizeof(std::uint32_t));
    BITMAPFILEHEADER File{0x4D42, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + Size, 0, 0,
                          sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)};
    std::ofstream Output(Path, std::ios::binary);
    Output.write(reinterpret_cast<const char*>(&File), sizeof File);
    Output.write(reinterpret_cast<const char*>(&Header), sizeof Header);
    Output.write(reinterpret_cast<const char*>(Picture.Pixels.data()), Size);
}

// The surface is read without waiting for the program, so a capture can meet a paint in
// progress. The picture counts once two captures a short time apart are the same.
std::optional<TPicture> CaptureSettled(HWND Window)
{
    auto Picture = Capture(Window);
    for (int Attempt = 0; Attempt < MaximumAttempts; ++Attempt) {
        Sleep(AttemptPause);
        auto Next = Capture(Window);
        if (Next == Picture) return Picture;
        Picture = std::move(Next);
    }
    return std::nullopt;
}

} // namespace

int wmain(int Count, wchar_t** Arguments)
{
    if (Count != 4) {
        std::fwprintf(stderr, L"Usage: desktop_capture.exe OUTPUT.bmp SETTLE-MILLISECONDS COMMAND-LINE\n");
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t DesktopName[] = L"TaskMamblerCapture";
    const HDESK Desktop = CreateDesktopW(DesktopName, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!Desktop) {
        std::fwprintf(stderr, L"The desktop could not be created (error %lu).\n", GetLastError());
        return 3;
    }
    SetThreadDesktop(Desktop);
    STARTUPINFOW Startup{sizeof Startup};
    Startup.lpDesktop = DesktopName;
    PROCESS_INFORMATION Process{};
    std::wstring CommandLine = Arguments[3];
    if (!CreateProcessW(nullptr, CommandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &Startup,
                        &Process)) {
        std::fwprintf(stderr, L"The program could not be started (error %lu).\n", GetLastError());
        return 3;
    }
    Sleep(static_cast<DWORD>(_wtoi(Arguments[2])));
    TFind Find{Process.dwProcessId, nullptr};
    EnumDesktopWindows(Desktop, FindMainWindow, reinterpret_cast<LPARAM>(&Find));
    // Windows shows access key underlines and focus rectangles in a new window when the
    // system's last input came from the keyboard, so typing anywhere during a run would
    // change the picture. The capture always shows the state after a start by mouse.
    if (Find.Window)
        SendMessageW(Find.Window, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEACCEL | UISF_HIDEFOCUS), 0);
    int Result = 0;
    const auto Picture = Find.Window ? CaptureSettled(Find.Window) : std::nullopt;
    if (!Find.Window) {
        std::fwprintf(stderr, L"The program shows no main window.\n");
        Result = 3;
    } else if (!Picture) {
        std::fwprintf(stderr, L"The window's content keeps changing.\n");
        Result = 3;
    } else {
        WriteBitmap(Arguments[1], *Picture);
        std::wprintf(L"dpi=%u\n", GetDpiForWindow(Find.Window));
    }
    WaitForSingleObject(Process.hProcess, INFINITE);
    DWORD ExitCode = 0;
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    CloseDesktop(Desktop);
    if (ExitCode != 0) {
        std::fwprintf(stderr, L"The program ended with %lu.\n", ExitCode);
        Result = 4;
    }
    return Result;
}
