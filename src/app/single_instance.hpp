#pragma once
#include <windows.h>
#include <filesystem>

namespace TaskMambler {

enum class TLaunchMode;

// The application runs once per session: a second start brings the first window to the front and
// exits. The first instance holds a named mutex while it starts, so a second start waits until
// its window exists. Instances are told apart by their settings file, so runs with separate
// settings stay independent.
class TSingleInstance {
public:
    TSingleInstance(const std::filesystem::path& SettingsPath, TLaunchMode Mode);
    TSingleInstance(const TSingleInstance&) = delete;
    TSingleInstance& operator=(const TSingleInstance&) = delete;
    ~TSingleInstance();

    // Asks the running instance to show its window. True when it took the request, so this start
    // should end. False when no instance runs or it does not respond.
    bool ActivateRunning();
    // Lets another process start as the first instance while this one waits for its window.
    void HandOver();
    // Whether another process published its window since ActivateRunning.
    bool OpenedElsewhere() const;
    // Publishes the shown main window for later starts and ends the start phase.
    void Publish(HWND Window);
    // Withdraws the published window, so a later start runs on as the first instance. The
    // window can be published again.
    void Withdraw();
    // The message that a later start posts to the main window. wParam is the launch mode.
    static UINT ActivateMessage();

private:
    TLaunchMode Mode_;
    HANDLE Mutex_ = nullptr;
    HANDLE Window_ = nullptr;
    // The window this instance published. It is withdrawn on exit, so a later start does not
    // address a closed window.
    HWND Published_ = nullptr;
    // The window ActivateRunning found, which did not respond.
    HWND Unresponsive_ = nullptr;
    // Whether this process owns the mutex: as the first instance, or after waiting for it.
    bool Owned_ = false;
};

} // namespace TaskMambler
