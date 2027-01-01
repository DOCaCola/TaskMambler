#pragma once
// The parts of the native system information interface that Task Mambler reads. The
// layouts are those of the x64 Windows 10 and 11 kernels. winternl.h declares the
// functions but only part of these structures.
#include <windows.h>
#include <winternl.h>
#include <cstddef>
#include <cstdint>
#include <system_error>

// Queries system information for one part of the system, such as SystemProcessorPerformance
// for the processor group given as a USHORT. winternl.h does not declare it.
extern "C" NTSTATUS NTAPI NtQuerySystemInformationEx(SYSTEM_INFORMATION_CLASS SystemInformationClass,
                                                     PVOID InputBuffer, ULONG InputBufferLength,
                                                     PVOID SystemInformation, ULONG SystemInformationLength,
                                                     PULONG ReturnLength);

namespace TaskMambler::Nt {

inline constexpr NTSTATUS InfoLengthMismatch = static_cast<NTSTATUS>(0xC0000004L);

// Raises a status as the Win32 error it stands for, which has a message and can be compared.
[[noreturn]] inline void ThrowStatus(NTSTATUS Status, const char* Operation)
{
    throw std::system_error(static_cast<int>(RtlNtStatusToDosError(Status)), std::system_category(), Operation);
}

inline constexpr SYSTEM_INFORMATION_CLASS SystemProcessInformationClass = static_cast<SYSTEM_INFORMATION_CLASS>(5);
inline constexpr SYSTEM_INFORMATION_CLASS SystemProcessorPerformanceClass = static_cast<SYSTEM_INFORMATION_CLASS>(8);
inline constexpr SYSTEM_INFORMATION_CLASS SystemMemoryListInformationClass = static_cast<SYSTEM_INFORMATION_CLASS>(80);
inline constexpr SYSTEM_INFORMATION_CLASS SystemProcessorIdleCycleTimeClass = static_cast<SYSTEM_INFORMATION_CLASS>(83);
inline constexpr SYSTEM_INFORMATION_CLASS SystemProcessIdInformationClass = static_cast<SYSTEM_INFORMATION_CLASS>(88);
inline constexpr SYSTEM_INFORMATION_CLASS SystemMemoryUsageInformationClass = static_cast<SYSTEM_INFORMATION_CLASS>(182);
inline constexpr PROCESSINFOCLASS ProcessBreakOnTerminationClass = static_cast<PROCESSINFOCLASS>(29);
// MEM_EXECUTE_OPTION_* flags. ExecuteEnable set means data execution prevention is off.
inline constexpr PROCESSINFOCLASS ProcessExecuteFlagsClass = static_cast<PROCESSINFOCLASS>(34);
inline constexpr ULONG ExecuteEnable = 0x2;
inline constexpr PROCESSINFOCLASS ProcessCommandLineClass = static_cast<PROCESSINFOCLASS>(60);
// THREAD_CYCLE_TIME_INFORMATION of a thread.
inline constexpr THREADINFOCLASS ThreadCycleTimeClass = static_cast<THREADINFOCLASS>(23);

// Thread states and wait reasons of the kernel scheduler.
inline constexpr ULONG ThreadStateWaiting = 5;
inline constexpr ULONG WaitReasonSuspended = 5;

struct TThreadInformation {
    LARGE_INTEGER KernelTime, UserTime, CreateTime;
    ULONG WaitTime;
    PVOID StartAddress;
    CLIENT_ID ClientId;
    LONG Priority, BasePriority;
    ULONG ContextSwitches, ThreadState, WaitReason;
};
static_assert(sizeof(TThreadInformation) == 0x50);

// One record of SystemProcessInformation, followed by NumberOfThreads thread records.
struct TProcessInformation {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime, UserTime, KernelTime;
    UNICODE_STRING ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId, InheritedFromUniqueProcessId;
    ULONG HandleCount, SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize, VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage, QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage, PeakPagefileUsage, PrivatePageCount;
    LARGE_INTEGER ReadOperationCount, WriteOperationCount, OtherOperationCount;
    LARGE_INTEGER ReadTransferCount, WriteTransferCount, OtherTransferCount;

    const TThreadInformation* Threads() const { return reinterpret_cast<const TThreadInformation*>(this + 1); }
};
static_assert(sizeof(TProcessInformation) == 0x100);

struct TMemoryUsageInformation {
    ULONGLONG TotalPhysicalBytes, AvailableBytes, ResidentAvailableBytes;
    ULONGLONG CommittedBytes, SharedCommittedBytes, CommitLimitBytes, PeakCommitmentBytes;
};
static_assert(sizeof(TMemoryUsageInformation) == 56);

struct TProcessorPerformance {
    LARGE_INTEGER IdleTime, KernelTime, UserTime, DpcTime, InterruptTime;
    ULONG InterruptCount;
};
static_assert(sizeof(TProcessorPerformance) == 0x30);

// The extension that follows the thread records of a SystemProcessInformation record on Windows
// 10 and later. The application reads the disk bytes of its Disk column and the Details page's
// job object ID from it.
struct TProcessExtension {
    ULONGLONG DiskBytesRead, DiskBytesWritten;
    ULONGLONG DiskReadOperations, DiskWriteOperations, DiskFlushOperations;
    ULONGLONG ContextSwitches;
    // Bit 0 is HasStrongId, bits 1 to 4 the classification: 1 System, 2 Secure System,
    // 3 Memory Compression and 4 Registry.
    ULONG Flags;
    // The offsets of the user SID and package name, the energy values, the offset of the
    // app ID and the shared commit charge.
    BYTE Unread[300];
    ULONG JobObjectId;

    unsigned Classification() const { return (Flags >> 1) & 0xF; }
    bool IsMemoryCompression() const { return Classification() == 3; }
};
static_assert(offsetof(TProcessExtension, JobObjectId) == 352);

inline const TProcessExtension& ExtensionOf(const TProcessInformation& Process)
{
    return *reinterpret_cast<const TProcessExtension*>(Process.Threads() + Process.NumberOfThreads);
}

// SystemMemoryListInformation, in pages.
struct TMemoryListInformation {
    ULONG_PTR ZeroPageCount, FreePageCount, ModifiedPageCount, ModifiedNoWritePageCount, BadPageCount;
    ULONG_PTR PageCountByPriority[8];
    ULONG_PTR RepurposedPagesByPriority[8];
    ULONG_PTR ModifiedPageCountPageFile;
};
static_assert(sizeof(TMemoryListInformation) == 176);

// SystemProcessIdInformation: the caller sets the process ID and a buffer for the native
// path of its image file.
struct TProcessIdInformation {
    HANDLE ProcessId;
    UNICODE_STRING ImageName;
};

} // namespace TaskMambler::Nt
