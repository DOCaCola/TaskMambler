#include "app/measurement.hpp"
#include <dcl/windows_trend_graph.hpp>
#include <Psapi.h>
#include <array>
#include <chrono>
#include <cmath>

namespace TaskMambler {
namespace {

std::uint64_t ThreadCycles()
{
    ULONG64 Cycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &Cycles);
    return Cycles;
}

// Thread cycle counts have no fixed relation to time, so the mode calibrates them
// against the performance counter with a short busy loop at startup.
double CalibrateCyclesPerMillisecond()
{
    using Clock = std::chrono::steady_clock;
    const auto StartTime = Clock::now();
    const auto StartCycles = ThreadCycles();
    while (Clock::now() - StartTime < std::chrono::milliseconds(20)) {
    }
    const auto Cycles = static_cast<double>(ThreadCycles() - StartCycles);
    const std::chrono::duration<double, std::milli> Elapsed = Clock::now() - StartTime;
    return Cycles / Elapsed.count();
}

std::uint64_t FileTimeValue(const FILETIME& Time)
{
    return (static_cast<std::uint64_t>(Time.dwHighDateTime) << 32) | Time.dwLowDateTime;
}

DWORD HandleCount()
{
    DWORD Count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &Count);
    return Count;
}

} // namespace

TMeasurement::TMeasurement(std::FILE* Output) : Output_(Output)
{
}

namespace {

// The time since the process was created.
double ElapsedMilliseconds()
{
    FILETIME Creation{}, Exit{}, Kernel{}, User{}, Now{};
    GetProcessTimes(GetCurrentProcess(), &Creation, &Exit, &Kernel, &User);
    GetSystemTimePreciseAsFileTime(&Now);
    return static_cast<double>(FileTimeValue(Now) - FileTimeValue(Creation)) / 10000.0;
}

} // namespace

void TMeasurement::LogFirstPaint()
{
    std::fprintf(Output_, "first_paint ms=%.1f\n", ElapsedMilliseconds());
    std::fflush(Output_);
    CyclesPerMillisecond_ = CalibrateCyclesPerMillisecond();
}

void TMeasurement::LogTrendRepaint(Dcl::TTrendRendering Rendering)
{
    constexpr int Width = 1000, Height = 400, Repaints = 20;
    Dcl::TTrendHistory History(2, 60);
    for (int Sample = 0; Sample < 60; ++Sample) {
        const float Load = 40 + 30 * std::sin(Sample * 0.3f);
        const std::array Values{Load, Load * 0.3f};
        History.Push(Values);
    }
    Dcl::TTrendStyle Style;
    Style.Series = {Dcl::TTrendSeriesStyle{Dcl::TColorValue(Dcl::TRgbColor{0x0E, 0x7C, 0x86}),
                                           Dcl::TColorValue(Dcl::TRgbColor{0xE2, 0xF2, 0xF3}), true},
                    Dcl::TTrendSeriesStyle{Dcl::TColorValue(Dcl::TRgbColor{0x0E, 0x7C, 0x86}),
                                           Dcl::TColorValue(Dcl::TRgbColor{0xE2, 0xF2, 0xF3}), false,
                                           Dcl::TTrendLineStyle::Dashed}};
    Style.Rendering = Rendering;

    const HDC ScreenDc = GetDC(nullptr);
    const HDC MemoryDc = CreateCompatibleDC(ScreenDc);
    const HBITMAP Bitmap = CreateCompatibleBitmap(ScreenDc, Width, Height);
    ReleaseDC(nullptr, ScreenDc);
    const auto PreviousBitmap = SelectObject(MemoryDc, Bitmap);
    const RECT Bounds{0, 0, Width, Height};
    Dcl::TTrendRenderer Renderer;
    Renderer.Paint(MemoryDc, Bounds, History, Style, Dcl::TDpi(96));
    const auto Start = std::chrono::steady_clock::now();
    for (int Repaint = 0; Repaint < Repaints; ++Repaint) Renderer.Paint(MemoryDc, Bounds, History, Style, Dcl::TDpi(96));
    GdiFlush();
    const std::chrono::duration<double, std::milli> Elapsed = std::chrono::steady_clock::now() - Start;
    SelectObject(MemoryDc, PreviousBitmap);
    DeleteObject(Bitmap);
    DeleteDC(MemoryDc);
    std::fprintf(Output_, "trend_repaint rendering=%s width=%d height=%d samples=60 series=2 ms=%.3f\n",
                 Rendering == Dcl::TTrendRendering::Aliased ? "aliased" : "antialiased", Width, Height,
                 Elapsed.count() / Repaints);
    std::fflush(Output_);
}

void TMeasurement::BeginRefresh()
{
    RefreshStartCycles_ = ThreadCycles();
}

void TMeasurement::EndRefresh(std::uint64_t Sequence, std::string_view Page, bool Applied,
                              std::uint64_t CollectionCycles)
{
    const double Milliseconds = static_cast<double>(ThreadCycles() - RefreshStartCycles_) / CyclesPerMillisecond_;
    const double CollectionMilliseconds = static_cast<double>(CollectionCycles) / CyclesPerMillisecond_;
    PROCESS_MEMORY_COUNTERS_EX2 Memory{};
    Memory.cb = sizeof(Memory);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Memory), sizeof(Memory));
    const auto Process = GetCurrentProcess();
    FILETIME Creation{}, Exit{}, Kernel{}, User{};
    GetProcessTimes(Process, &Creation, &Exit, &Kernel, &User);
    const double CpuMilliseconds = static_cast<double>(FileTimeValue(Kernel) + FileTimeValue(User)) / 10000.0;
    std::fprintf(Output_,
                 "refresh sequence=%llu page=%.*s applied=%d elapsed_ms=%.1f ui_ms=%.3f collect_ms=%.3f "
                 "process_cpu_ms=%.1f "
                 "private_kb=%llu working_set_kb=%llu private_working_set_kb=%llu gdi=%lu user=%lu handles=%lu\n",
                 static_cast<unsigned long long>(Sequence), static_cast<int>(Page.size()), Page.data(), Applied ? 1 : 0,
                 ElapsedMilliseconds(), Milliseconds, CollectionMilliseconds, CpuMilliseconds,
                 static_cast<unsigned long long>(Memory.PrivateUsage / 1024),
                 static_cast<unsigned long long>(Memory.WorkingSetSize / 1024),
                 static_cast<unsigned long long>(Memory.PrivateWorkingSetSize / 1024),
                 GetGuiResources(Process, GR_GDIOBJECTS), GetGuiResources(Process, GR_USEROBJECTS), HandleCount());
    std::fflush(Output_);
}

} // namespace TaskMambler
