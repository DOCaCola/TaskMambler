#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace TaskMambler {

enum class TProcessGroup { App, Background, Windows };
enum class TPowerUsage { VeryLow, Low, Moderate, High, VeryHigh };
// Only the saved Details copies of processes that have ended carry Exited.
enum class TProcessStatus { Running, Suspended, NotResponding, Exited };
enum class TPriorityClass { Idle, BelowNormal, Normal, AboveNormal, High, Realtime };
// The service states of the service control manager, with its values.
enum class TServiceStatus { Stopped = 1, Starting, Stopping, Running, Continuing, Pausing, Paused };
enum class TStartupImpact { NotMeasured, None, Low, Medium, High };
enum class TStartupType { Registry, Folder, Package };
enum class TSessionStatus { Active, Disconnected, Shadowing };
enum class TVirtualization { Enabled, Disabled, NotCapable };
// The values of the Details page's security and compatibility columns. Unknown values,
// such as those of processes Task Mambler cannot open, show nothing.
enum class TUacVirtualization { Unknown, Disabled, Enabled, NotAllowed };
enum class TDpiAwareness { Unavailable, Unaware, UnawareGdiScaled, System, PerMonitor, PerMonitorV2 };
// The Windows version a process runs in the compatibility context of. Processes of the
// current context and processes without one have none.
enum class TOperatingSystemContext { None, WindowsXp, WindowsVista, Windows7, Windows8, Windows81 };
// Hardware-enforced Stack Protection, the user shadow stack mitigation.
enum class TStackProtection { Unknown, Disabled, CompatibleModules, AllModules, CompatibleModulesAudit, AllModulesAudit };
enum class TExtendedFlowGuard { Unknown, Disabled, Enabled, EnabledAudit };
// The isolation the process's token gives it, Unknown when the token cannot be read.
enum class TIsolation { Unknown, None, Silo, AppContainer, AgenticAppContainer };

// A list that rarely changes. Successive snapshots share it while it stays the same, so
// views can tell from the pointer whether it changed.
template <class TRow>
using TSharedRows = std::shared_ptr<const std::vector<TRow>>;

// Returns Previous when Rows equal it, otherwise Rows as a new shared list.
template <class TRow>
TSharedRows<TRow> ShareRows(const TSharedRows<TRow>& Previous, std::vector<TRow>&& Rows)
{
    if (Previous && *Previous == Rows) return Previous;
    return std::make_shared<const std::vector<TRow>>(std::move(Rows));
}

// A tile logo as a package declares it: the package's full name and the logo's name in the
// package, such as Assets/AppList.png, which the package's resources resolve to a file for
// the size, color mode, scale and contrast the logo is drawn in. A logo outside a package's
// resources has no package and names its file. Empty when there is no logo.
struct TLogo {
    std::wstring Package;
    std::wstring Name;
    bool Empty() const { return Name.empty(); }
    auto operator<=>(const TLogo&) const = default;
    bool operator==(const TLogo&) const = default;
};

// The rates of a process cover the time since the previous snapshot. A process's first snapshot
// has no earlier sample to measure against, so its CPU, disk and network rates are zero, as the
// deltas of the cumulative counters are. A packaged app, shared by the processes of the app.
struct TPackagedApp {
    std::wstring UserModelId;     // the application user model ID
    // The key by which the app's processes share an entry on the Processes page with the
    // package's other processes. The application groups by the package family when the package
    // lists one application, and by the application user model ID otherwise. Empty when the
    // package does not list the app, as for the runtime broker of a packaged app, whose processes
    // then join no package entry.
    std::wstring GroupKey;
    // The app's name in the Start menu (its tile's long display name), which names the
    // app's entry on the Processes page. Empty when the Start menu does not know the app.
    std::wstring Name;
    // The tile's small logo, which the application draws with its own transparency as the entry's
    // icon.
    TLogo Logo;
    // The Details page's Package name: the display name the system's app container
    // registration holds for the app's package, such as ms-resource:PkgDisplayName when it
    // holds a resource reference, else the application user model ID.
    std::wstring PackageName;
    // The publisher on the app's Start menu entry, which the Processes page shows for the
    // app's immersive processes. Empty when the entry names none.
    std::wstring Publisher;
};

// The texts of a process, which stay the same while it runs. The rows of one process in
// successive snapshots share them.
struct TProcessText {
    std::wstring Name, ImageName, Publisher, UserName, CommandLine;
    std::wstring ImagePath;       // the full path of the image file, empty for processes without one
    // The description of the image file as the Details page shows it, or the image name
    // for a file without one. Name differs: it falls back to the image name without its
    // extension, names service hosts after their services and marks 32-bit processes.
    std::wstring Description;
};

struct TProcessRow {
    std::uint64_t Key;            // process ID and creation stamp
    std::uint32_t ProcessId, ParentProcessId, SessionId;
    // When the process started, in 100 ns units. A process is the child of the process
    // its parent ID names only when that one started earlier.
    std::int64_t CreateTime;
    TProcessGroup Group;
    std::shared_ptr<const TProcessText> Text;
    // The packaged app of the process. Null for processes of no package.
    std::shared_ptr<const TPackagedApp> App;
    // The share of all logical processors' time the process ran since the previous snapshot,
    // 0..1, as a fraction of total capacity.
    float Cpu;
    // The earlier measure, the Details page's CPU utility: the process's part of the processor
    // utility, which counts work relative to the nominal frequency, 0..1.
    float CpuUtility;
    std::uint64_t PrivateBytes, WorkingSet;
    std::uint64_t PrivateWorkingSet; // the part of the working set no other process shares
    // Gpu is the busiest GPU engine's share, zero below 0.01 percentage points as the Processes
    // page counts it.
    float DiskBytesPerSecond, NetworkBytesPerSecond, Gpu;
    // The GPU engine that the process uses most, as "GPU 0 - 3D", and its engine number. Null
    // and -1 when Gpu is zero or the engine's GPU is not listed.
    std::shared_ptr<const std::wstring> GpuEngine;
    std::int32_t GpuEngineNumber = -1;
    double CpuSeconds;            // kernel and user time since the process started
    TProcessStatus Status;
    TPriorityClass Priority;
    std::uint64_t AffinityMask;
    std::uint32_t ThreadCount, HandleCount;
    // The Details page's further columns.
    std::uint64_t PeakWorkingSet, PagedPool, NonPagedPool;
    std::uint32_t PageFaults;
    std::uint64_t IoReads, IoWrites, IoOther, IoReadBytes, IoWriteBytes, IoOtherBytes;
    std::uint16_t Machine;            // IMAGE_FILE_MACHINE_*, zero when unknown
    // On ARM64 Windows, whether the x64 or x86 process runs a main image with ARM64 code
    // (ARM64EC or ARM64X for x64, CHPE for x86).
    bool HybridImage;
    std::optional<bool> Elevated;     // unknown without access to the process's token
    TIsolation Isolation;
    // The changes since the previous snapshot, zero in a process's first snapshot. The working
    // set changes by whole kilobytes.
    std::int64_t WorkingSetDeltaKilobytes, PageFaultDelta;
    // The processor cycles the process used since the previous snapshot, in percent of the
    // cycles all logical processors ran.
    float CyclePercent;
    std::uint32_t JobObjectId;        // the job the process belongs to, zero for none
    TOperatingSystemContext OperatingSystemContext;
    std::optional<bool> DataExecutionPrevention; // unknown without access to the process
    TStackProtection StackProtection;
    TExtendedFlowGuard ExtendedFlowGuard;
    // Collected only on request (TProcessDetailRequest). A value the source could not read
    // keeps the one it read before.
    std::uint32_t UserObjects, GdiObjects;
    TUacVirtualization UacVirtualization;
    TDpiAwareness DpiAwareness;
    // The Windows Information Protection context, such as N/A or Personal. Empty for
    // processes Task Mambler cannot open.
    std::wstring EnterpriseContext;
    std::uint64_t DedicatedGpuMemory, SharedGpuMemory; // summed over the GPUs, in bytes
    // The same values for the adapters that the application lists as NPUs: the busiest NPU
    // engine's share, that engine's label such as "NPU 0 - Compute" and number, and the NPU
    // memory summed over the NPUs, read only on request.
    float Npu;
    std::shared_ptr<const std::wstring> NpuEngine;
    std::int32_t NpuEngineNumber = -1;
    std::uint64_t DedicatedNpuMemory, SharedNpuMemory;
    bool StopsSystem;                 // ending the process stops Windows, as ending csrss.exe does
    // System, System interrupts and the kernel's other processes, such as Registry and Secure
    // System, which the process commands leave alone.
    bool Kernel;
    // Windows Explorer, which Restart ends and Windows starts again.
    bool Explorer;
    // Whether the process can belong to an app's process tree. The application leaves out
    // Explorer and Windows Error Reporting.
    bool Groupable;
    // Whether the process runs in an immersive (UWP) UI context or brokers one, as
    // GetProcessUIContextInformation reports it when the application first sees the process. The
    // Processes and Users pages count such a process as using no memory while it is suspended.
    bool Immersive;
    // Whether the process runs in Efficiency mode: its power throttling state turns on execution
    // speed throttling (EcoQoS).
    bool EfficiencyMode;
    // Keep availability with the row for the Details menu's frozen clipboard data.
    bool UtilityAvailable = true;
    bool AdapterAvailable = true;
    bool AdapterMemoryAvailable = true;
};

// Whether a process runs 32-bit code on 64-bit Windows (IMAGE_FILE_MACHINE_I386 or
// IMAGE_FILE_MACHINE_ARMNT), which the application marks in its names.
inline bool Is32Bit(const TProcessRow& Process)
{
    return Process.Machine == 0x014C || Process.Machine == 0x01C4;
}

struct TWindowRow {
    std::uint64_t Key;
    std::uint64_t ProcessKey;
    std::wstring Title;
    std::uintptr_t Handle;        // the HWND, zero for the sample's windows, which have none
};

struct TServiceRow {
    std::wstring Name;
    std::wstring Description;     // The display name, which the Description column shows
    std::wstring Group;           // the svchost group after -k in the service's command line, empty for none
    std::uint32_t ProcessId;      // 0 while stopped
    TServiceStatus Status;
    bool operator==(const TServiceRow&) const = default;
};

struct TStartupRow {
    std::wstring EntryId, Name, Publisher;
    bool Enabled;
    TStartupImpact Impact;
    TStartupType Type;
    std::wstring CommandLine;
    // The program the command starts, which Open file location and Properties show. A
    // packaged task's executable as its package names it.
    std::wstring Program;
    // The file the entry is named after and shows the icon of: the program, or the library
    // that rundll32.exe runs. Empty for packaged tasks and unknown programs.
    std::wstring ImagePath;
    std::uint64_t DisabledTime;   // FILETIME of the time the entry was disabled, zero when unknown
    // A packaged task's tile logo.
    TLogo Logo;
    // The entry starts for every user, so changing it takes an administrator.
    bool MachineWide;
    bool operator==(const TStartupRow&) const = default;
};

struct TUserRow {
    std::uint32_t SessionId;
    std::wstring UserName;
    TSessionStatus Status;
    std::wstring Domain, FullName;
    // The Microsoft account the local account signs in with, empty for none.
    std::wstring InternetPrincipal;
    std::wstring StationName, ClientName;
    bool Remote;                  // a Remote Desktop session
    // The account picture, empty when the account has none.
    std::wstring PicturePath;
    bool operator==(const TUserRow&) const = default;
};

// What a row of the App history page stands for. The application keeps a row per package and per
// desktop program.
enum class TAppHistoryKind : std::uint8_t {
    Program, // a desktop program or service, or a package that is no longer installed
    App,      // an installed package of one app, shown as that app
    Package,  // an installed package of several apps, shown under the package's name
};

// An app of the App history page with its usage since the history began.
struct TAppHistoryRow {
    std::uint64_t Key;
    std::wstring Name;
    TAppHistoryKind Kind;
    // A program's file, which Search online and Properties use, or an app's user model ID,
    // which Switch to starts. Empty for a package of several apps and an unknown program.
    std::wstring Target;
    // The logo of an app or package, which the row shows with its own transparency. Empty when
    // there is none, and for programs, which show their file's icon.
    TLogo Logo;
    // Shown only with Options > Show history for all processes, as desktop programs are.
    bool Hidden;
    double CpuSeconds;
    std::uint64_t NetworkBytes, MeteredNetworkBytes, NonMeteredNetworkBytes;
    std::uint64_t TileUpdateBytes, DownloadBytes, UploadBytes;
    bool operator==(const TAppHistoryRow&) const = default;
};

// The memory compression store as the store query reports it, in bytes.
struct TCompressionStore {
    std::uint64_t DataBytes;       // the data the store holds, uncompressed
    std::uint64_t CompressedBytes; // the space that data takes in compressed form
};

struct TMemoryComposition {
    std::uint64_t Total;
    // The composition bar's segments, which add up to Total. The In use segment leaves out the
    // modified pages, which its usage figures count (see UsedMemory).
    std::uint64_t InUse, Modified, Standby, Free;
    std::uint64_t Compressed;     // the part of InUse held in compressed form
    // Unknown when memory compression is off or the store query failed.
    std::optional<TCompressionStore> Store;
    std::uint64_t Committed, CommitLimit;
    std::uint64_t PagedPool, NonPagedPool;
    std::uint64_t HardwareReserved;
};

// The memory in use as the usage graph, percentages and In use figure count it: all memory that
// is not available, that is everything except the standby and free lists.
inline std::uint64_t UsedMemory(const TMemoryComposition& Memory)
{
    return Memory.Total - Memory.Standby - Memory.Free;
}

// Available: the standby and free lists.
inline std::uint64_t AvailableMemory(const TMemoryComposition& Memory)
{
    return Memory.Standby + Memory.Free;
}

// A memory slot that SMBIOS describes. Bytes is zero for an empty slot.
struct TMemorySlot {
    std::uint64_t Bytes;
    std::uint32_t SpeedMegatransfers;
};

// The installed memory modules. Zero and empty values are unknown, and the Performance page
// leaves out their rows. Speed and form factor are those of the last populated slot.
struct TMemoryModules {
    std::uint32_t SpeedMegatransfers;
    std::wstring FormFactor;      // for example DIMM or SODIMM
    TSharedRows<TMemorySlot> Slots;
};

struct TDiskSample {
    std::wstring Name, Model;
    std::wstring Type;            // the medium and the bus, such as SSD (NVMe)
    std::uint64_t CapacityBytes, FormattedBytes;
    bool SystemDisk, PageFile;
    float ActiveTime;             // 0..1
    float AverageResponseMilliseconds;
    float ReadBytesPerSecond, WriteBytesPerSecond;
};

// Empty texts are unknown or do not apply, such as the SSID of a wired adapter.
struct TAdapterSample {
    std::wstring Name;            // the kind of adapter, for example Ethernet or Wi-Fi
    std::wstring Description;     // the adapter's device description
    std::wstring ConnectionName;  // the name of the network connection, for example Ethernet 2
    std::wstring ConnectionType;  // for example Ethernet or 802.11ac
    std::wstring Ssid, DnsName;
    std::wstring Ipv4Address, Ipv6Address;
    float SendBitsPerSecond, ReceiveBitsPerSecond;
    float LinkBitsPerSecond;
};

struct TDate {
    std::uint16_t Year;
    std::uint8_t Month, Day;
};

// A GPU engine, such as 3D, Video Decode or Copy 1.
struct TGpuEngine {
    std::uint32_t Number; // the engine number of the GPU counters
    std::wstring Name;
    bool operator==(const TGpuEngine&) const = default;
};

// A GPU adapter: its LUID and physical adapter index. A device restart replaces the adapter
// with one under a new LUID.
struct TGpuIdentity {
    std::uint64_t Luid;
    std::uint32_t PhysicalAdapter;
    bool operator==(const TGpuIdentity&) const = default;
};

// Empty texts, a zero driver date, a zero reserved size and a zero temperature are unknown.
struct TGpuSample {
    std::wstring Name, Description;
    // DXCore's hardware type, which chooses the adapter's name and labels: a neural processing
    // unit or compute accelerator (NPU n, NPU labels), a media accelerator (Media n, Media
    // labels) or otherwise a GPU.
    bool Npu;
    bool Media;
    float Utilization;            // 0..1, of the busiest engine
    // The engines in the order: 3D, Copy, Video Encode and Video Decode first.
    TSharedRows<TGpuEngine> Engines;
    std::vector<float> EngineUtilization; // 0..1, in the order of Engines
    std::uint64_t DedicatedUsed, DedicatedTotal;
    std::uint64_t SharedUsed, SharedTotal;
    std::wstring DriverVersion;
    TDate DriverDate;
    std::wstring DirectXVersion, PhysicalLocation;
    std::uint64_t HardwareReserved;
    int Temperature; // degrees Celsius
    TGpuIdentity Identity;
};

// The number of processes, including the System Idle Process, and of their threads and
// handles, which the CPU detail shows.
struct TProcessCounts {
    std::uint32_t Processes, Threads, Handles;
};

struct TSystemSample {
    std::wstring ProcessorName;
    float ProcessorBaseGigahertz;
    std::uint32_t ProcessorSockets, ProcessorCores;
    TVirtualization Virtualization;
    std::uint64_t L1CacheBytes, L2CacheBytes, L3CacheBytes;
    float Cpu, CpuKernel;         // 0..1 of all logical processors
    float CpuGigahertz;
    std::vector<float> ProcessorLoads, ProcessorKernelLoads;
    // Whether the power manager parked each logical processor, in the order of ProcessorLoads.
    std::vector<bool> ProcessorParked;
    TMemoryComposition Memory;
    TMemoryModules MemoryModules;
    std::vector<TDiskSample> Disks;
    std::vector<TAdapterSample> Adapters;
    std::vector<TGpuSample> Gpus;
    // The totals of the latest snapshot that read the processes, unknown before the first.
    std::optional<TProcessCounts> ProcessCounts;
    std::uint64_t UpTimeSeconds;
    // The time the firmware took before Windows started, as the Startup page shows it.
    // Unknown on systems that do not record it.
    std::optional<float> LastBiosSeconds;
    // Whether the per-process network counters delivered new data since the previous snapshot.
    // The network source (SRUM) has refreshes without new data. In those the network rates repeat
    // the previous ones and the network averages hold.
    bool NetworkSampled;
    // A repeated hardware reading keeps its device identities and graph history.
    bool HardwareSampled = true;
    bool HardwareAvailable = true;
};

// The recovery window reads only these fields. No per-process metadata or handles.
struct TRecoveryProcess {
    std::uint64_t Key;
    std::uint32_t ProcessId;
    std::int64_t CreateTime;
    std::wstring ImageName;
    std::uint64_t PrivateWorkingSet;
    std::uint64_t PrivateBytes;
};

struct TSnapshot {
    TSharedRows<TRecoveryProcess> RecoveryProcesses;
    std::uint64_t Sequence;
    TSystemSample System;
    // Whether this snapshot read the processes, their windows, the services, the startup entries
    // and the users. As in the fast path for a minimized window, the snapshots taken while the
    // window is not shown read none of them. Such a snapshot repeats those of the snapshot before
    // it, or has none before any snapshot read them.
    bool ProcessesRead;
    TSharedRows<TProcessRow> Processes;
    // The System Idle Process (PID 0), which only the Details page lists. Its CPU is the
    // share of processor time no process used. Unknown until a snapshot read the processes.
    std::optional<TProcessRow> IdleProcess;
    TSharedRows<TWindowRow> Windows;
    TSharedRows<TServiceRow> Services;
    TSharedRows<TStartupRow> Startup;
    TSharedRows<TUserRow> Users;
    // Empty until the App history page started collecting.
    TSharedRows<TAppHistoryRow> AppHistory;
    // The UTC FILETIME the usage history begins at, zero until the collection started.
    std::uint64_t AppHistoryBegin;
};

// The process values that cost a query of every process in every snapshot. A snapshot reads them
// only while a visible column shows them, and leaves them as they were otherwise.
struct TProcessDetailRequest {
    bool GuiObjects = false;        // User objects and GDI objects
    bool UacVirtualization = false;
    bool DpiAwareness = false;
    bool EnterpriseContext = false;
    bool GpuMemory = false;         // dedicated and shared GPU and NPU memory
    bool operator==(const TProcessDetailRequest&) const = default;
};

// What a snapshot reads beyond what every page needs, for the page that is shown.
struct TSnapshotRequest {
    // The processes, their windows, the services, the startup entries and the users, which every
    // page reads while the window is shown.
    bool Processes = false;
    TProcessDetailRequest ProcessDetails;
    // The DirectX version of new GPUs, which only the Performance page shows. Probing it
    // loads Direct3D and takes about 150 ms once per GPU.
    bool DirectXVersions = false;
    bool operator==(const TSnapshotRequest&) const = default;
};

class ISnapshotSource {
public:
    virtual ~ISnapshotSource() = default;
    // Called on the snapshot thread, which is in the multithreaded apartment.
    // A source with no sample under memory pressure returns null to skip this delivery.
    virtual std::shared_ptr<const TSnapshot> Next(const TSnapshotRequest& Request) = 0;
    // Called on the snapshot thread after its last Next(), before the thread leaves the
    // apartment. Releases what the source holds for that thread.
    virtual void EndCollection() = 0;
};

} // namespace TaskMambler
