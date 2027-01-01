#pragma once
#include "model/snapshot.hpp"
#include "system/app_tile.hpp"
#include "system/file_version.hpp"
#include "system/handles.hpp"
#include "system/nt.hpp"
#include "system/query_buffer.hpp"
#include <objbase.h>
#include <propsys.h>
#include <wrl/client.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace TaskMambler {

// The system figures that the process figures of one collection depend on.
struct TProcessInputs {
    double ElapsedSeconds;       // since the previous collection, zero for the first
    float SystemCpu;             // the share of the processors' time they did not idle, 0..1
    std::uint64_t InterruptTime; // DPC and interrupt time of all processors in 100 ns units, cumulative
    // The process values to read that cost a query of every process.
    const TProcessDetailRequest& Request;
};

// Whether the token lets UAC virtualize the process's writes, and whether it does. A
// process whose token cannot be read keeps the state read before. Needs an open process
// with limited query access.
TUacVirtualization UacVirtualizationOf(HANDLE Process, TUacVirtualization Previous);

// A process as the actions see it: its ID and the creation time that tells it apart from
// a later process with the same ID.
struct TProcessIdentity {
    std::uint32_t ProcessId;
    std::int64_t CreateTime;
};

// The query overwrites the entire result. Grow without retaining a second copy, and
// reuse the allocation across refreshes even when the machine is low on commit.
class TProcessSnapshot {
public:
    // A null result means the buffer could not grow. Retry on the next sample.
    const std::byte* TryRead();

private:
    TQueryBuffer Buffer_;
};

// The processes of one collection with the System Idle Process, their app windows and
// their totals.
struct TProcessCollection {
    std::vector<TProcessRow> Processes;
    TProcessRow IdleProcess;
    std::vector<TWindowRow> Windows;
    TProcessCounts Counts{};
};

// Collects the processes and their app windows. One system process snapshot per collection is
// read into a buffer that is reused. What is costly to find out about a process, such as its file
// description, publisher, path and account, is resolved once per process and kept until the
// process ends. A process that Windows lacked the memory to resolve is listed with its kernel
// name and resolved by a later collection.
class TProcessCollector {
public:
    // OwnSessionId is the session of Task Mambler, the only one whose processes' DPI awareness
    // the application reads.
    explicit TProcessCollector(std::uint32_t OwnSessionId);

    // Reads the processes and their windows into an empty collection.
    // On buffer exhaustion, leave all baselines untouched and return false.
    bool TryCollect(const TProcessInputs& Inputs, TProcessCollection& Result);
    // The identity of a process of the latest collection.
    std::optional<TProcessIdentity> Identity(std::uint64_t Key) const;
    // The app windows of a process of the latest collection.
    std::vector<HWND> WindowsOf(std::uint32_t ProcessId) const;
    // Reads the processes now and returns the descendants of a process, each after its own
    // descendants, followed by the process itself. A descendant is a process whose parent ID
    // names a process of the tree and that started after that parent, as in the End process tree.
    std::vector<TProcessIdentity> TreeOf(const TProcessIdentity& Root);
    // The working set of the Memory Compression process of the latest collection, which the
    // application shows as the compressed part of the memory in use.
    std::uint64_t CompressedBytes() const { return CompressedBytes_; }

private:
    struct TMetadata {
        std::shared_ptr<const TProcessText> Text;
        std::shared_ptr<const TPackagedApp> App;
        bool Critical;
        bool Explorer;
        bool Groupable;
        std::uint16_t Machine;
        bool HybridImage;
        std::optional<bool> Elevated;
        TIsolation Isolation;
        bool StopsSystem;
        bool Kernel;
        bool Immersive;
        // The Details page's values that the application reads once, when it first sees the
        // process.
        std::uint32_t JobObjectId;
        TOperatingSystemContext OperatingSystemContext;
        std::optional<bool> DataExecutionPrevention;
        TStackProtection StackProtection;
        TExtendedFlowGuard ExtendedFlowGuard;
        // The process, open with query rights until it ends or loses its last thread, which
        // reads the values of every collection. Null for a process that denies even limited
        // queries.
        TUniqueHandle Handle;
        // Whether the rest is still unknown because resources ran short.
        bool Incomplete;
    };
    struct TState {
        std::uint64_t Key;
        std::int64_t CreateTime;
        std::uint64_t Generation;
        std::int64_t CpuTime;     // kernel and user time, 100 ns units
        std::uint64_t DiskBytes;  // read and written
        // The cycles, working set and page faults of the previous collection. A new state
        // starts with the current ones, so a process's first changes are zero.
        std::uint64_t CycleTime;
        std::int64_t WorkingSetKilobytes;
        std::uint32_t PageFaults;
        bool Measured;            // whether CpuTime and DiskBytes hold an earlier sample
        TMetadata Metadata;
        // The values read only on request (TProcessDetailRequest), kept from the last
        // collection that could read them.
        std::uint32_t UserObjects = 0, GdiObjects = 0;
        TUacVirtualization UacVirtualization = TUacVirtualization::Unknown;
        TDpiAwareness DpiAwareness = TDpiAwareness::Unavailable;
        std::wstring EnterpriseContext;
    };
    // An app window and the ID of the process it belongs to.
    struct TWindow {
        HWND Handle;
        std::uint32_t ProcessId;
    };

    void EnumerateWindows();
    void AcceptWindow(HWND Window);
    void AcceptDesktopWindow(HWND Window);
    void AcceptShellWindow(HWND Window);
    TMetadata ResolveOrDefer(const Nt::TProcessInformation& Process);
    TMetadata Resolve(const Nt::TProcessInformation& Process);
    TOperatingSystemContext OperatingSystemContextOf(HANDLE Process) const;
    void ReadDetails(TState& State, std::uint32_t ProcessId, std::uint32_t SessionId,
                     const TProcessDetailRequest& Request, bool InformationProtection);
    bool InformationProtectionEnforced();
    std::optional<std::wstring> EnterpriseContextOf(std::uint32_t ProcessId) const;
    std::wstring ImagePathOf(HANDLE Process, std::uint32_t ProcessId);
    std::wstring DosPath(std::wstring_view NativePath);
    const TVersionText& VersionTextOf(const std::wstring& Path);
    void TrimVersionTexts();
    std::shared_ptr<const TPackagedApp> AppOf(HANDLE Process);
    TPackagedApp ResolveApp(HANDLE Process, std::wstring UserModelId);
    std::wstring PackageNameOf(IPropertyStore& Store, const std::wstring& UserModelId) const;
    std::wstring AccountOf(HANDLE Process);
    TProcessGroup GroupOf(const Nt::TProcessInformation& Process, const TMetadata& Metadata,
                          std::size_t WindowCount, bool ShellApp) const;

    TProcessSnapshot Snapshot_;
    // By process ID. A process with the same ID and a different creation time replaces the
    // state of the one that ended.
    std::unordered_map<std::uint32_t, TState> States_;
    std::unordered_map<std::wstring, TVersionText> VersionTexts_;
    // The packaged apps by application user model ID, and the Start menu cache that looks
    // up their tiles, which is held only during a collection.
    std::unordered_map<std::wstring, std::shared_ptr<const TPackagedApp>> Apps_;
    Microsoft::WRL::ComPtr<IStartMenuAppItems> StartMenu_;
    // Account names by SID text.
    std::unordered_map<std::wstring, std::wstring> Accounts_;
    // Native device names and their drive letters, for example \Device\HarddiskVolume3 and C:.
    std::vector<std::pair<std::wstring, std::wstring>> Devices_;
    std::vector<std::wstring> CriticalPaths_;
    // The background brokers that run tasks for packaged apps in System32, which the application
    // names after the app and themselves.
    std::array<std::wstring, 2> BrokerPaths_;
    std::wstring ExplorerPath_, ErrorReportingPath_, KernelPath_;
    std::vector<TWindow> Windows_;
    // The processes of the packaged apps whose windows the Shell has shown, sorted.
    std::vector<std::uint32_t> ShellApps_;
    // User32 functions without an import library entry.
    using TGetWindowBand = BOOL(WINAPI*)(HWND, DWORD*);
    using TWindowTest = BOOL(WINAPI*)(HWND);
    using TGetModernAppWindow = HWND(WINAPI*)(HWND);
    struct TCompositionData {
        DWORD Attribute;
        void* Data;
        SIZE_T Size;
    };
    using TGetWindowCompositionAttribute = BOOL(WINAPI*)(HWND, TCompositionData*);
    TGetWindowBand GetWindowBand_;
    TWindowTest IsShellManagedWindow_, IsShellFrameWindow_;
    TGetModernAppWindow GetModernAppWindow_;
    TGetWindowCompositionAttribute GetWindowCompositionAttribute_;
    // GetProcessUIContextInformation, which the SDK headers do not declare, with its
    // PROCESS_UICONTEXT_INFORMATION. Context 1 is an immersive process, 2 an immersive broker.
    struct TProcessUIContextInformation {
        DWORD Context;
        DWORD Flags;
    };
    using TGetProcessUIContextInformation = BOOL(WINAPI*)(HANDLE, TProcessUIContextInformation*);
    TGetProcessUIContextInformation GetProcessUIContextInformation_;
    // Kernelbase and userenv functions without an import library entry, which the application
    // reads the compatibility context and the package name with.
    using TReadAppCompatData = LONG(WINAPI*)(HANDLE, void**, DWORD);
    using TFreeMemory = void(WINAPI*)(void*);
    TReadAppCompatData ReadAppCompatData_;
    TFreeMemory FreeAppCompatData_;
    // Windows Information Protection, loaded when the Enterprise context column first asks
    // for it. The functions stay null on systems without it.
    using TQueryWnfStateData = NTSTATUS(NTAPI*)(const std::uint64_t*, const void*, const void*, ULONG*, void*, ULONG*);
    using TGetEdpContext = HRESULT(WINAPI*)(DWORD, void**);
    TQueryWnfStateData QueryWnfStateData_;
    bool InformationProtectionLoaded_ = false;
    TModule InformationProtection_;
    TGetEdpContext GetEdpContext_ = nullptr;
    TFreeMemory FreeEdpContext_ = nullptr;
    const std::uint32_t OwnSessionId_;
    const std::uint32_t ProcessorCount_;
    // Whether Windows runs on an ARM64 processor, where x64 and x86 processes can run
    // hybrid images.
    const bool NativeArm64_;
    std::wstring Text_;
    // The texts of the System Idle Process and of System interrupts.
    const std::shared_ptr<const TProcessText> IdleText_, InterruptsText_;
    std::uint32_t NextStamp_ = 2;
    std::uint64_t Generation_ = 0;
    std::int64_t InterruptTime_ = -1;
    // The time stamp counter before the previous collection's process query and the cycles
    // of the idle process and of the interrupts at that collection, which the Cycle column
    // measures against.
    std::uint64_t TimeStamp_ = 0;
    std::uint64_t IdleCycles_ = 0, InterruptCycles_ = 0;
    std::uint64_t CompressedBytes_ = 0;
};

} // namespace TaskMambler
