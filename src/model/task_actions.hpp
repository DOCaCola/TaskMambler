#pragma once
#include "model/settings.hpp"
#include "model/snapshot.hpp"
#include "model/wait_chain.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace TaskMambler {

// LogonFailed: the password of a session's user was wrong.
enum class TActionResult { Completed, NotFound, Denied, Failed, LogonFailed };
enum class TServiceCommand { Start, Stop, Restart };
// The two live kernel memory dumps: the full dump with the pages the memory dump settings add,
// and the dump of the threads' kernel stacks only.
enum class TLiveDumpKind { Full, KernelStacks };

// The file a live kernel memory dump is captured into, which stays open until the object is
// destroyed.
class ILiveKernelDump {
public:
    virtual ~ILiveKernelDump() = default;
    virtual const std::wstring& Path() const = 0;
    // Captures the live kernel memory dump into the file and returns the NTSTATUS of the
    // capture. Takes as long as the kernel's memory needs, so callers run it off the UI
    // thread. Settings shape a full dump, and the user pages and the abort under memory
    // pressure also apply to a kernel stacks dump.
    virtual std::int32_t Capture(TLiveDumpKind Kind, const TLiveDumpSettings& Settings) = 0;
    // Stops a running capture, which then returns STATUS_CANCELLED. Safe to call on any
    // thread.
    virtual void Cancel() = 0;
    // Deletes the file when no dump was written.
    virtual void Discard() = 0;
};

class ITaskActions {
public:
    virtual ~ITaskActions() = default;
    // Whether the actions run with administrator rights, which commands on other users'
    // sessions and the system accounts' usage history need.
    virtual bool Administrator() const = 0;
    // The session Task Mambler runs in.
    virtual std::uint32_t OwnSessionId() const = 0;
    // Whether Switch user can show another session: Fast User Switching is allowed and
    // the user is local and no guest.
    virtual bool CanSwitchUsers() const = 0;
    // The End task on the Processes page: a process key ends the process after asking its windows
    // to close, a window key asks only that window to close.
    virtual TActionResult EndTask(std::uint64_t Key) = 0;
    // Ends Explorer as End task does and starts it again unless Windows restarts the
    // shell itself.
    virtual TActionResult RestartExplorer(std::uint64_t ProcessKey) = 0;
    // Ends the process at once, as the Details page's End task does.
    virtual TActionResult EndProcess(std::uint64_t ProcessKey) = 0;
    virtual TActionResult EndProcessTree(std::uint64_t ProcessKey) = 0;
    virtual TActionResult SetPriority(std::uint64_t ProcessKey, TPriorityClass Value) = 0;
    // The Efficiency mode. Turning it on lowers the process to Idle priority and turns EcoQoS on.
    // Turning it off restores the priority the process had before, Normal when that is unknown,
    // and leaves execution speed throttling to Windows.
    virtual TActionResult SetEfficiencyMode(std::uint64_t ProcessKey, bool Enabled) = 0;
    // Reads the processors the process may run on.
    virtual TActionResult GetAffinity(std::uint64_t ProcessKey, std::uint64_t& Mask) = 0;
    virtual TActionResult SetAffinity(std::uint64_t ProcessKey, std::uint64_t Mask) = 0;
    // Writes a full memory dump of the process to the file, replacing the file if it
    // exists. Takes as long as the process's memory needs, so callers run it off the UI
    // thread. Safe to call on any thread.
    virtual TActionResult WriteDumpFile(std::uint64_t ProcessKey, const std::wstring& Path) = 0;
    // Whether the system's postmortem debugger (AeDebug) is set, read once.
    virtual bool DebuggerInstalled() = 0;
    // The Debug: starts the postmortem debugger with "-p" and the process ID in a new console.
    virtual TActionResult AttachDebugger(std::uint64_t ProcessKey) = 0;
    // Reads whether UAC virtualization is allowed for the process's token and whether it is
    // on. A token that cannot be read gives Unknown.
    virtual TUacVirtualization GetUacVirtualization(std::uint64_t ProcessKey) = 0;
    virtual TActionResult SetUacVirtualization(std::uint64_t ProcessKey, bool Enabled) = 0;
    // The Analyze wait chain: reads the wait chain of every thread of the process, following COM,
    // ALPC and network I/O into other processes. Waits for blocked lookups to time out, so
    // callers run it off the UI thread. Safe to call on any thread.
    virtual TActionResult ReadWaitChains(std::uint64_t ProcessKey, std::vector<TWaitChain>& Chains) = 0;
    // Whether Windows turned full live kernel reports off (CrashControl's FullLiveReportsMax is
    // 0), which makes the live kernel dump menu unavailable.
    virtual bool LiveKernelDumpsDisabled() = 0;
    // Enables the debug privilege, which live kernel dumps need. Returns whether it is on.
    virtual bool EnableDebugPrivilege() = 0;
    // Creates the next free livedump.DMP in the LiveKernelDumps folder, readable only by
    // administrators and the system, and lists the folder for Disk Cleanup. On failure returns
    // nothing and sets Error to the HRESULT.
    virtual std::unique_ptr<ILiveKernelDump> CreateLiveKernelDump(std::int32_t& Error) = 0;
    virtual TActionResult ControlService(std::wstring_view Name, TServiceCommand Command) = 0;
    virtual TActionResult SetStartupEnabled(std::wstring_view EntryId, bool Enabled) = 0;
    // Starts collecting the usage history from the stored begin, a UTC FILETIME, or from the
    // default begin. The snapshots carry it from the next one on.
    virtual void StartAppHistory(std::optional<std::uint64_t> StoredBegin) = 0;
    // Forgets the usage history, which then begins now. Returns the new begin.
    virtual std::uint64_t DeleteAppHistory() = 0;
    // The session commands of the Users page.
    virtual TActionResult DisconnectSession(std::uint32_t SessionId) = 0;
    virtual TActionResult SignOutSession(std::uint32_t SessionId) = 0;
    // Connects the session to the current console with its user's password.
    virtual TActionResult ConnectSession(std::uint32_t SessionId, std::wstring_view Password) = 0;
    // Locks the current session and shows the given one.
    virtual TActionResult SwitchToSession(std::uint32_t SessionId) = 0;
    // Shows a message box in the session.
    virtual TActionResult SendSessionMessage(std::uint32_t SessionId, std::wstring_view Title,
                                             std::wstring_view Message) = 0;
};

} // namespace TaskMambler
