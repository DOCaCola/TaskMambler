#include "system/system_collector.hpp"
#include "model/ui_text.hpp"
#include "system/handles.hpp"
#include "system/nt.hpp"
#include "system/resource_shortage.hpp"
#include <dxgi1_4.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3dkmthk.h>
#include <powerbase.h>
#include <psapi.h>
#include <setupapi.h>
#include <wrl/client.h>
#include <intrin.h>
// The device classes, property keys and DXCore adapter attributes are defined in this file.
#include <initguid.h>
#include <devguid.h>
#include <devpkey.h>
#include <dxcore_interface.h>
#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <string_view>
#include <utility>

namespace TaskMambler {
namespace {

constexpr DEVPROPKEY GpuLuidKey{{0x60b193cb, 0x5276, 0x4d0f, {0x96, 0xfc, 0xf1, 0x73, 0xab, 0xad, 0x3e, 0xc6}}, 2};
constexpr DEVPROPKEY GpuPhysicalAdapterKey{{0x60b193cb, 0x5276, 0x4d0f, {0x96, 0xfc, 0xf1, 0x73, 0xab, 0xad, 0x3e, 0xc6}},
                                           3};
// The engines whose utilization the application counts for a GPU and a process.
constexpr std::array<std::wstring_view, 8> CountedEngineTypes{L"3D",           L"VideoDecode",   L"VideoEncode",
                                                              L"Copy",         L"VideoProcessing", L"SceneAssembly",
                                                              L"LegacyOverlay", L"Crypto"};
// The engines the application shows first, in reverse order.
constexpr std::array<std::wstring_view, 4> LeadingEngineTypes{L"VideoDecode", L"VideoEncode", L"Copy", L"3D"};
// The Direct3D 11 feature levels the application probes, from the highest on.
constexpr std::array<D3D_FEATURE_LEVEL, 9> FeatureLevels{
    D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
    D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_2,  D3D_FEATURE_LEVEL_9_1};
constexpr std::uint64_t Mebibyte = 1 << 20;
constexpr UINT AmdVendorId = 0x1002;
// The DirectX version the application gives every compute accelerator.
constexpr std::wstring_view ComputeDirectXVersion = L"12 (FL 1.0 : Compute)";

// The counter sets and counter IDs of the query.
constexpr GUID ProcessorInformationSet{0xb4fc721a, 0x0378, 0x476f, {0x89, 0xba, 0xa5, 0xa7, 0x9f, 0x81, 0x0b, 0x36}};
constexpr GUID GpuEngineSet{0x978c167d, 0x4764, 0x4d9c, {0x98, 0x24, 0x14, 0x74, 0x73, 0x51, 0xdc, 0x81}};
constexpr GUID GpuAdapterMemorySet{0xbe2139c7, 0xab81, 0x424d, {0xb1, 0x07, 0xd8, 0x7f, 0x7c, 0x93, 0x22, 0xac}};
constexpr GUID GpuProcessMemorySet{0xf802502b, 0x77b4, 0x4713, {0x81, 0xb3, 0x3b, 0xe0, 0x57, 0x59, 0xda, 0x5d}};
enum TCounter : std::size_t {
    UtilityCounter,
    UtilityBase,
    FrequencyCounter,
    FrequencyBase,
    GpuRunningTime,
    GpuDedicatedUsage,
    GpuSharedUsage,
    ParkingStatus,
};
// In the order of TCounter. % Processor Utility and Actual Frequency are averages of their
// counter's increase over their base's. An engine's utilization is its running time's
// increase over the elapsed time. Parking Status is nonzero while the processor is parked.
constexpr std::array<TPerfCounterId, 8> Counters{{
    {ProcessorInformationSet, 26},
    {ProcessorInformationSet, 27},
    {ProcessorInformationSet, 33},
    {ProcessorInformationSet, 34},
    {GpuEngineSet, 1},
    {GpuAdapterMemorySet, 2},
    {GpuAdapterMemorySet, 3},
    {ProcessorInformationSet, 16},
}};
// The Dedicated Usage and Shared Usage counters of GPU Process Memory, which the Details page
// sums over a process's GPUs.
enum TProcessMemoryCounter : std::size_t { ProcessDedicatedUsage, ProcessSharedUsage };
constexpr std::array<TPerfCounterId, 2> ProcessMemoryCounters{{
    {GpuProcessMemorySet, 4},
    {GpuProcessMemorySet, 5},
}};

// CallNtPowerInformation(ProcessorInformation) returns one of these per processor.
struct TProcessorPowerInformation {
    ULONG Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState;
};

// SystemSuperfetchInformation with the memory list query, which the application reads the
// modified, standby and free pages from.
constexpr auto SystemSuperfetchInformationClass = static_cast<SYSTEM_INFORMATION_CLASS>(79);
struct TSuperfetchInformation {
    ULONG Version = 45;
    ULONG Magic = 0x6B756843; // 'Chuk'
    ULONG InfoClass = 16;     // SuperfetchMemoryListQuery
    void* Data;
    ULONG Length;
};
struct TMemoryListNode {
    ULONGLONG Node;
    ULONGLONG StandbyLowPageCount, StandbyMediumPageCount, StandbyHighPageCount;
    ULONGLONG FreePageCount, ModifiedPageCount;
};
struct TMemoryListInfo {
    ULONG Version, Size, NodeCount;
    TMemoryListNode Nodes[1];
};

// SystemStoreInformation with the compression information query, which the application reads the
// compressed memory from.
constexpr auto SystemStoreInformationClass = static_cast<SYSTEM_INFORMATION_CLASS>(109);
struct TStoreCompressionInformation {
    ULONG Version = 3;
    ULONG CompressionProcessId;
    ULONGLONG WorkingSetSize;
    ULONGLONG DataSize, CompressedSize, UniqueDataSize;
};
struct TStoreInformation {
    ULONG Version = 1;
    ULONG InfoClass = 22; // MemCompressionInfoRequest
    void* Data;
    ULONG Length;
};

// A decimal or 0x-prefixed hexadecimal number.
std::uint32_t ParseNumber(std::wstring_view Text)
{
    int Base = 10;
    if (Text.starts_with(L"0x")) {
        Base = 16;
        Text.remove_prefix(2);
    }
    std::uint32_t Value = 0;
    for (const auto Character : Text) {
        const int Digit = Character >= L'0' && Character <= L'9'   ? Character - L'0'
                          : Character >= L'a' && Character <= L'f' ? Character - L'a' + 10
                          : Character >= L'A' && Character <= L'F' ? Character - L'A' + 10
                                                                   : Base;
        if (Digit >= Base) break;
        Value = Value * static_cast<std::uint32_t>(Base) + static_cast<std::uint32_t>(Digit);
    }
    return Value;
}

// A GPU counter instance such as pid_10056_luid_0x00000000_0x00015052_phys_0_eng_3_engtype_Copy.
struct TGpuInstance {
    std::uint32_t ProcessId = 0;
    TGpuEngineId Id{};
    std::wstring_view EngineType;
};

TGpuInstance ParseGpuInstance(std::wstring_view Name)
{
    TGpuInstance Result;
    const auto Next = [&Name] {
        const auto End = Name.find(L'_');
        const auto Token = Name.substr(0, End);
        Name = End == std::wstring_view::npos ? std::wstring_view{} : Name.substr(End + 1);
        return Token;
    };
    while (!Name.empty()) {
        const auto Token = Next();
        if (Token == L"engtype") {
            Result.EngineType = Name;
            break;
        }
        if (Token == L"pid") {
            Result.ProcessId = ParseNumber(Next());
        } else if (Token == L"luid") {
            Result.Id.LuidHigh = ParseNumber(Next());
            Result.Id.LuidLow = ParseNumber(Next());
        } else if (Token == L"phys") {
            Result.Id.Physical = ParseNumber(Next());
        } else if (Token == L"eng") {
            Result.Id.Engine = ParseNumber(Next());
        }
    }
    return Result;
}

bool SameAdapter(const TGpuEngineId& A, const TGpuEngineId& B)
{
    return A.LuidHigh == B.LuidHigh && A.LuidLow == B.LuidLow && A.Physical == B.Physical;
}

bool CountedEngine(std::wstring_view Type)
{
    return std::ranges::find(CountedEngineTypes, Type) != CountedEngineTypes.end();
}

// The application writes the video, scene assembly and overlay engine names with spaces and keeps
// the other counter names, such as 3D, Copy or Compute_0.
std::wstring_view EngineName(std::wstring_view Type)
{
    static const std::array<std::pair<std::wstring_view, std::wstring_view>, 5> Spaced{{
        {L"VideoDecode", UiText(IDS_VIDEO_DECODE)},
        {L"VideoEncode", UiText(IDS_VIDEO_ENCODE)},
        {L"VideoProcessing", UiText(IDS_VIDEO_PROCESSING)},
        {L"SceneAssembly", UiText(IDS_SCENE_ASSEMBLY)},
        {L"LegacyOverlay", UiText(IDS_LEGACY_OVERLAY)},
    }};
    const auto Found = std::ranges::find(Spaced, Type, &std::pair<std::wstring_view, std::wstring_view>::first);
    return Found == Spaced.end() ? Type : Found->second;
}

// A library of the system directory, loaded for one query and released again.
class TSystemLibrary {
public:
    explicit TSystemLibrary(const wchar_t* Name) : Module_(LoadLibraryExW(Name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
    {
        if (!Module_) ThrowIfShortage(GetLastError(), "LoadLibraryEx");
    }
    TSystemLibrary(const TSystemLibrary&) = delete;
    TSystemLibrary& operator=(const TSystemLibrary&) = delete;
    ~TSystemLibrary()
    {
        if (Module_) FreeLibrary(Module_);
    }

    // The function, or null when the library or the function is missing.
    template <class TFunction>
    TFunction Function(const char* Name) const
    {
        return Module_ ? reinterpret_cast<TFunction>(GetProcAddress(Module_, Name)) : nullptr;
    }

private:
    HMODULE Module_;
};

// The processor instances of Processor Information are named group,number.
bool ParseProcessorInstance(std::wstring_view Name, std::uint32_t& Group, std::uint32_t& Number)
{
    const auto Comma = Name.find(L',');
    if (Comma == std::wstring_view::npos || Name.substr(Comma + 1) == L"_Total") return false;
    Group = ParseNumber(Name.substr(0, Comma));
    Number = ParseNumber(Name.substr(Comma + 1));
    return true;
}

std::wstring_view FormFactorName(BYTE FormFactor)
{
    static const std::array<std::wstring_view, 17> Names{
        L"",    L"",      L"",          UiText(IDS_SIMM), UiText(IDS_SIP),  UiText(IDS_CHIP),   UiText(IDS_DIP),    UiText(IDS_ZIP),   UiText(IDS_PROPRIETARY_CARD),
        UiText(IDS_DIMM), UiText(IDS_TSOP), UiText(IDS_ROW_OF_CHIPS), UiText(IDS_RIMM), UiText(IDS_SODIMM), UiText(IDS_SRIMM), UiText(IDS_FB_DIMM), UiText(IDS_DIE)};
    return FormFactor < Names.size() ? Names[FormFactor] : L"";
}

// The string, or none when the device lacks the property or it is empty, as the
// GetDeviceProperty. An empty string that is stored has its terminator and is present.
std::optional<std::wstring> StringProperty(HDEVINFO Set, SP_DEVINFO_DATA& Device, const DEVPROPKEY& Key)
{
    std::array<wchar_t, 256> Text{};
    DEVPROPTYPE Type = 0;
    DWORD Size = 0;
    if (!SetupDiGetDevicePropertyW(Set, &Device, &Key, &Type, reinterpret_cast<PBYTE>(Text.data()),
                                   static_cast<DWORD>(Text.size() * sizeof(wchar_t)), &Size, 0) ||
        Type != DEVPROP_TYPE_STRING || Size == 0)
        return {};
    return std::wstring(Text.data());
}

template <class T>
bool ScalarProperty(HDEVINFO Set, SP_DEVINFO_DATA& Device, const DEVPROPKEY& Key, T& Value)
{
    DEVPROPTYPE Type = 0;
    return SetupDiGetDevicePropertyW(Set, &Device, &Key, &Type, reinterpret_cast<PBYTE>(&Value), sizeof(Value),
                                     nullptr, 0) != FALSE;
}

} // namespace

TSystemCollector::TSystemCollector()
{
    ReadStaticProcessor();
    ReadStaticMemory();
    ReadFirmwareTime();
    std::size_t Start = 0;
    for (WORD Group = 0; Group < GetActiveProcessorGroupCount(); ++Group) {
        GroupStarts_.push_back(Start);
        Start += GetActiveProcessorCount(Group);
    }
    ReadProcessorTimes();
}

THardwareCollector::THardwareCollector(bool ShowSoftwareGpus) : Query_(Counters), ShowSoftwareGpus_(ShowSoftwareGpus)
{
}

void TSystemCollector::ReadStaticProcessor()
{
    DWORD Size = 0;
    const auto ProcessorKey = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    if (RegGetValueW(HKEY_LOCAL_MACHINE, ProcessorKey, L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, nullptr,
                     &Size) == ERROR_SUCCESS) {
        std::wstring Name(Size / sizeof(wchar_t), L'\0');
        RegGetValueW(HKEY_LOCAL_MACHINE, ProcessorKey, L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, Name.data(),
                     &Size);
        // The application collapses runs of white space.
        for (const auto Character : std::wstring_view(Name.c_str())) {
            const bool Space = iswspace(Character) != 0;
            if (Space && (Static_.ProcessorName.empty() || Static_.ProcessorName.back() == L' ')) continue;
            Static_.ProcessorName += Space ? L' ' : Character;
        }
        if (Static_.ProcessorName.ends_with(L' ')) Static_.ProcessorName.pop_back();
    }

    DWORD Length = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &Length);
    std::vector<std::byte> Topology(Length);
    if (!GetLogicalProcessorInformationEx(
            RelationAll, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(Topology.data()), &Length))
        ThrowLastError("GetLogicalProcessorInformationEx");
    for (std::size_t Offset = 0; Offset < Length;) {
        const auto& Entry = *reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(Topology.data() + Offset);
        if (Entry.Relationship == RelationProcessorPackage) ++Static_.ProcessorSockets;
        if (Entry.Relationship == RelationProcessorCore) ++Static_.ProcessorCores;
        if (Entry.Relationship == RelationCache) {
            const auto& Cache = Entry.Cache;
            if (Cache.Level == 1) Static_.L1CacheBytes += Cache.CacheSize;
            if (Cache.Level == 2) Static_.L2CacheBytes += Cache.CacheSize;
            if (Cache.Level == 3) Static_.L3CacheBytes += Cache.CacheSize;
        }
        Offset += Entry.Size;
    }

    std::vector<TProcessorPowerInformation> Power(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    if (CallNtPowerInformation(ProcessorInformation, nullptr, 0, Power.data(),
                               static_cast<ULONG>(Power.size() * sizeof(TProcessorPowerInformation))) == 0) {
        const auto Fastest = std::ranges::max(Power, {}, &TProcessorPowerInformation::MaxMhz);
        Static_.ProcessorBaseGigahertz = static_cast<float>(Fastest.MaxMhz) / 1000;
    }

    std::array<int, 4> Registers{};
    __cpuid(Registers.data(), 1);
    const bool Hypervisor = Registers[2] & (1 << 31);
    const bool Vmx = Registers[2] & (1 << 5);
    __cpuid(Registers.data(), static_cast<int>(0x80000001));
    const bool Svm = Registers[2] & (1 << 2);
    Static_.Virtualization = Hypervisor || IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED)
                                 ? TVirtualization::Enabled
                             : Vmx || Svm ? TVirtualization::Disabled
                                          : TVirtualization::NotCapable;
}

// The page size, the installed memory and the memory modules that SMBIOS describes. A slot is
// empty when its size or its speed is unknown. From SMBIOS 2.7 on, the extended size and the
// configured speed apply.
void TSystemCollector::ReadStaticMemory()
{
    SYSTEM_INFO Info{};
    GetSystemInfo(&Info);
    PageSize_ = Info.dwPageSize;
    ULONGLONG InstalledKilobytes = 0;
    if (GetPhysicallyInstalledSystemMemory(&InstalledKilobytes)) InstalledMemory_ = InstalledKilobytes * 1024;

    auto& Modules = Static_.MemoryModules;
    Modules.Slots = std::make_shared<const std::vector<TMemorySlot>>();
    constexpr DWORD Provider = 'RSMB';
    const auto Size = GetSystemFirmwareTable(Provider, 0, nullptr, 0);
    std::vector<BYTE> Table(Size);
    if (Size < 8 || GetSystemFirmwareTable(Provider, 0, Table.data(), Size) != Size) return;
    const bool Smbios27 = Table[1] > 2 || (Table[1] == 2 && Table[2] >= 7);
    const auto Length = std::min<std::size_t>(*reinterpret_cast<const DWORD*>(&Table[4]), Size - 8);
    const BYTE* Data = Table.data() + 8;
    std::vector<TMemorySlot> Slots;
    for (std::size_t Position = 0; Position + 4 <= Length;) {
        const BYTE Type = Data[Position], StructureLength = Data[Position + 1];
        if (Type == 127 || StructureLength < 4) break;
        // Memory devices that hold DRAM.
        if (Type == 17 && StructureLength >= 0x17 && Position + StructureLength <= Length &&
            (Data[Position + 0x12] < 8 || Data[Position + 0x12] > 12)) {
            const BYTE* Device = Data + Position;
            const auto SizeWord = *reinterpret_cast<const WORD*>(Device + 0x0C);
            const auto LegacySpeed = *reinterpret_cast<const WORD*>(Device + 0x15);
            TMemorySlot Slot{};
            if (SizeWord != 0 && SizeWord != 0xFFFF && LegacySpeed != 0) {
                const bool Extended = Smbios27 && StructureLength >= 0x22;
                const DWORD ExtendedMegabytes = Extended ? *reinterpret_cast<const DWORD*>(Device + 0x1C) : 0;
                // Bit 15 of the size word selects kilobytes instead of megabytes.
                Slot.Bytes = ExtendedMegabytes != 0 ? ExtendedMegabytes * Mebibyte
                             : (SizeWord & 0x8000) != 0 ? (SizeWord & 0x7FFFull) * 1024
                                                         : SizeWord * Mebibyte;
                Slot.SpeedMegatransfers = Extended ? *reinterpret_cast<const WORD*>(Device + 0x20) : LegacySpeed;
                Modules.SpeedMegatransfers = Slot.SpeedMegatransfers;
                Modules.FormFactor = FormFactorName(Data[Position + 0x0E]);
            }
            Slots.push_back(Slot);
        }
        // The structure's strings end with two zero bytes.
        auto End = Position + StructureLength;
        while (End + 1 < Length && (Data[End] != 0 || Data[End + 1] != 0)) ++End;
        Position = End + 2;
    }
    Modules.Slots = std::make_shared<const std::vector<TMemorySlot>>(std::move(Slots));
}

// The Last BIOS time: FwPOSTTime when it is set, otherwise POSTTime, both in milliseconds. A
// recorded zero POSTTime still counts.
void TSystemCollector::ReadFirmwareTime()
{
    const auto PowerKey = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power";
    for (const std::wstring_view Value : {L"FwPOSTTime", L"POSTTime"}) {
        DWORD Milliseconds = 0, Size = sizeof(Milliseconds);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, PowerKey, Value.data(), RRF_RT_REG_DWORD, nullptr, &Milliseconds,
                         &Size) != ERROR_SUCCESS)
            continue;
        if (Milliseconds == 0 && Value == L"FwPOSTTime") continue;
        Static_.LastBiosSeconds = static_cast<float>(Milliseconds) / 1000;
        return;
    }
}

// The adapter list, updated on every collection. Each instance of GPU Adapter Memory is an
// adapter, identified by its LUID and physical adapter index. An adapter whose instance is gone
// leaves the list, as when DXCore reports it no longer valid, and new ones join its end. An
// adapter that comes back under a new LUID, as after a device restart, is a new adapter with new
// histories. After every change the shown adapters are numbered again in list order, from 0 in
// each of three sequences: GPUs, NPUs together with compute accelerators, and media accelerators.
// An adapter that stays can so change its number. A shortage of resources leaves the rest of the
// change to the next collection.
void THardwareCollector::UpdateGpus()
{
    std::vector<TGpuEngineId> Instances;
    for (const auto& Item : Query_.Values(GpuDedicatedUsage)) Instances.push_back(ParseGpuInstance(Item.Instance).Id);
    const auto Gone = [&Instances](const auto& Gpu) {
        return std::ranges::find(Instances, Gpu->Adapter) == Instances.end();
    };
    if (std::erase_if(Gpus_, Gone) > 0) GpusChanged_ = true;
    std::vector<TGpuEngineId> Added;
    for (const auto& Id : Instances)
        if (std::ranges::none_of(Gpus_, [&Id](const auto& Gpu) { return Gpu->Adapter == Id; })) Added.push_back(Id);
    if (!Added.empty()) {
        GpusChanged_ = true;
        AddGpus(Added);
    }
    if (!GpusChanged_) return;

    std::array<std::int32_t, 3> Next{};
    for (const auto& Gpu : Gpus_) {
        if (!Shown(*Gpu)) continue;
        Gpu->Number = Next[Gpu->Npu ? 1 : Gpu->Media ? 2 : 0]++;
        NameGpu(*Gpu);
    }
    GpusChanged_ = false;
}

// DXCore gives the memory sizes, whether the adapter is hardware, its kind and whether it
// computes without graphics, the device installation the rest. A compute accelerator has a fixed
// DirectX version, the others' is probed later. The application reads the vendor from DXGI for
// the others only, so a compute accelerator has none. New adapters join the list in DXCore's
// order: the lists of GPUs, NPUs, compute accelerators, media accelerators and other Direct3D 12
// core compute adapters, each sorted by DXCore's hardware preference, the physical adapters of a
// LUID in their order. An adapter sharing its LUID with one in the list is linked to it. DXCore
// is loaded for this and released again.
void THardwareCollector::AddGpus(std::span<const TGpuEngineId> Adapters)
{
    const TSystemLibrary Core(L"dxcore.dll");
    using TCreateAdapterFactory = HRESULT(WINAPI*)(REFIID, void**);
    const auto CreateAdapterFactory = Core.Function<TCreateAdapterFactory>("DXCoreCreateAdapterFactory");
    Microsoft::WRL::ComPtr<IDXCoreAdapterFactory> Factory;
    if (CreateAdapterFactory) ThrowIfShortage(CreateAdapterFactory(IID_PPV_ARGS(&Factory)), "DXCoreCreateAdapterFactory");

    std::vector<std::uint64_t> Order;
    for (const auto& Attribute : {DXCORE_HARDWARE_TYPE_ATTRIBUTE_GPU, DXCORE_HARDWARE_TYPE_ATTRIBUTE_NPU,
                                  DXCORE_HARDWARE_TYPE_ATTRIBUTE_COMPUTE_ACCELERATOR,
                                  DXCORE_HARDWARE_TYPE_ATTRIBUTE_MEDIA_ACCELERATOR, DXCORE_ADAPTER_ATTRIBUTE_D3D12_CORE_COMPUTE}) {
        Microsoft::WRL::ComPtr<IDXCoreAdapterList> List;
        if (!Factory || FAILED(Factory->CreateAdapterList(1, &Attribute, IID_PPV_ARGS(&List)))) continue;
        const auto Preference = DXCoreAdapterPreference::Hardware;
        List->Sort(1, &Preference);
        for (std::uint32_t Index = 0; Index < List->GetAdapterCount(); ++Index) {
            Microsoft::WRL::ComPtr<IDXCoreAdapter> Adapter;
            LUID Luid{};
            if (FAILED(List->GetAdapter(Index, IID_PPV_ARGS(&Adapter))) ||
                FAILED(Adapter->GetProperty(DXCoreAdapterProperty::InstanceLuid, &Luid)))
                continue;
            const auto Key = std::uint64_t{static_cast<std::uint32_t>(Luid.HighPart)} << 32 | Luid.LowPart;
            if (std::ranges::find(Order, Key) == Order.end()) Order.push_back(Key);
        }
    }
    const auto Place = [&Order](const TGpuEngineId& Id) {
        const auto Key = std::uint64_t{Id.LuidHigh} << 32 | Id.LuidLow;
        return std::pair(std::ranges::find(Order, Key) - Order.begin(), Id.Physical);
    };
    std::vector<TGpuEngineId> Sorted(Adapters.begin(), Adapters.end());
    std::ranges::stable_sort(Sorted, {}, Place);

    for (const auto& Id : Sorted) {
        auto Gpu = std::make_unique<TGpu>();
        Gpu->Adapter = Id;
        Gpu->Sample.Identity = {std::uint64_t{Id.LuidHigh} << 32 | Id.LuidLow, Id.Physical};
        Microsoft::WRL::ComPtr<IDXCoreAdapter> Adapter;
        const LUID Luid{Id.LuidLow, static_cast<LONG>(Id.LuidHigh)};
        if (Factory) ThrowIfShortage(Factory->GetAdapterByLuid(Luid, IID_PPV_ARGS(&Adapter)), "GetAdapterByLuid");
        if (Adapter) {
            DXCoreHardwareID HardwareId{};
            Adapter->GetProperty(DXCoreAdapterProperty::DedicatedAdapterMemory, &Gpu->DedicatedAdapterMemory);
            Adapter->GetProperty(DXCoreAdapterProperty::DedicatedSystemMemory, &Gpu->DedicatedSystemMemory);
            Adapter->GetProperty(DXCoreAdapterProperty::SharedSystemMemory, &Gpu->Sample.SharedTotal);
            Adapter->GetProperty(DXCoreAdapterProperty::IsHardware, &Gpu->Hardware);
            Adapter->GetProperty(DXCoreAdapterProperty::HardwareID, &HardwareId);
            Gpu->Npu = Adapter->IsAttributeSupported(DXCORE_HARDWARE_TYPE_ATTRIBUTE_NPU) ||
                       Adapter->IsAttributeSupported(DXCORE_HARDWARE_TYPE_ATTRIBUTE_COMPUTE_ACCELERATOR);
            Gpu->Media = !Gpu->Npu && Adapter->IsAttributeSupported(DXCORE_HARDWARE_TYPE_ATTRIBUTE_MEDIA_ACCELERATOR);
            Gpu->ComputeOnly = Adapter->IsAttributeSupported(DXCORE_ADAPTER_ATTRIBUTE_D3D12_CORE_COMPUTE) &&
                               !Adapter->IsAttributeSupported(DXCORE_ADAPTER_ATTRIBUTE_D3D12_GRAPHICS);
            Gpu->Sample.Npu = Gpu->Npu;
            Gpu->Sample.Media = Gpu->Media;
            // An NPU has neither graphics nor a DirectX version.
            if (Gpu->ComputeOnly) {
                Gpu->Sample.DirectXVersion = ComputeDirectXVersion;
            } else if (!Gpu->Npu) {
                Gpu->VendorId = HardwareId.vendorID;
                Gpu->DirectXPending = true;
            }
        }
        ReadGpuDevice(*Gpu);
        // The estimate of the memory the firmware keeps: the dedicated memory rounded up to a
        // power of two near a tenth of it, at most 512 MiB.
        const auto Dedicated = DedicatedMemory(*Gpu);
        if (Dedicated >= 10) {
            const auto Quantum = std::min<std::uint64_t>(512 * Mebibyte, std::bit_ceil(Dedicated / 10));
            Gpu->Sample.HardwareReserved = (Dedicated + Quantum - 1) / Quantum * Quantum - Dedicated;
        }

        const auto Linked = std::ranges::find_if(Gpus_, [&Id](const auto& Other) {
            return Other->Adapter.LuidHigh == Id.LuidHigh && Other->Adapter.LuidLow == Id.LuidLow;
        });
        if (Linked != Gpus_.end()) {
            if ((*Linked)->LinkGroup < 0) (*Linked)->LinkGroup = LinkGroups_++;
            Gpu->LinkGroup = (*Linked)->LinkGroup;
        }
        Gpus_.push_back(std::move(Gpu));
    }
}

// The adapter's device among the present display adapters, or the compute accelerators for
// a compute accelerator, found by LUID and physical adapter index: its name, manufacturer,
// driver and location. NPU drivers install in classes of their own, so an NPU is looked for
// among all present devices.
void THardwareCollector::ReadGpuDevice(TGpu& Gpu)
{
    const auto Set = Gpu.Npu ? SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES)
                             : SetupDiGetClassDevsW(Gpu.ComputeOnly ? &GUID_DEVCLASS_COMPUTEACCELERATOR : &GUID_DEVCLASS_DISPLAY,
                                                    nullptr, nullptr, DIGCF_PRESENT | DIGCF_PROFILE);
    if (Set == INVALID_HANDLE_VALUE) {
        ThrowIfShortage(GetLastError(), "SetupDiGetClassDevs");
        return;
    }
    const TDeviceSet Owned(Set);
    const auto AdapterLuid = std::uint64_t{Gpu.Adapter.LuidHigh} << 32 | Gpu.Adapter.LuidLow;
    SP_DEVINFO_DATA Device{sizeof(Device)};
    for (DWORD Index = 0; SetupDiEnumDeviceInfo(Set, Index, &Device); ++Index) {
        std::uint64_t Luid = 0;
        std::uint32_t Physical = 0;
        if (!ScalarProperty(Set, Device, GpuLuidKey, Luid) || Luid != AdapterLuid ||
            !ScalarProperty(Set, Device, GpuPhysicalAdapterKey, Physical) || Physical != Gpu.Adapter.Physical)
            continue;
        Gpu.Sample.Description = StringProperty(Set, Device, DEVPKEY_NAME).value_or(L"");
        Gpu.Manufacturer = StringProperty(Set, Device, DEVPKEY_Device_Manufacturer).value_or(L"");
        Gpu.Sample.DriverVersion = StringProperty(Set, Device, DEVPKEY_Device_DriverVersion).value_or(L"");
        FILETIME Date{};
        SYSTEMTIME Time{};
        if (ScalarProperty(Set, Device, DEVPKEY_Device_DriverDate, Date) && FileTimeToSystemTime(&Date, &Time))
            Gpu.Sample.DriverDate = {Time.wYear, static_cast<std::uint8_t>(Time.wMonth), static_cast<std::uint8_t>(Time.wDay)};
        Gpu.Sample.PhysicalLocation = StringProperty(Set, Device, DEVPKEY_Device_LocationInfo).value_or(L"");
        break;
    }
}

// The dedicated memory of an adapter: the firmware's reserve and the adapter's and the system's
// memory dedicated to it. An Intel GPU that uses no dedicated memory has none.
std::uint64_t THardwareCollector::DedicatedMemory(const TGpu& Gpu)
{
    if (Gpu.Manufacturer == L"Intel Corporation" && Gpu.Sample.DedicatedUsed == 0 && !Gpu.ComputeOnly) return 0;
    return Gpu.Sample.HardwareReserved + Gpu.DedicatedAdapterMemory + Gpu.DedicatedSystemMemory;
}

// The names, which the resource list and the engine labels both use: GPU n, or GPU n (Link m) for
// a linked adapter, NPU n and Media n.
void THardwareCollector::NameGpu(TGpu& Gpu)
{
    auto Name = Gpu.Npu               ? FormatUiText(IDS_NPU_NUMBER, Gpu.Number)
                : Gpu.Media          ? FormatUiText(IDS_MEDIA_NUMBER, Gpu.Number)
                : Gpu.LinkGroup < 0 ? FormatUiText(IDS_GPU_NUMBER, Gpu.Number)
                                    : FormatUiText(IDS_GPU_LINK_NUMBER, Gpu.Number, Gpu.LinkGroup);
    if (Name == Gpu.Sample.Name) return;
    for (auto& Engine : Gpu.Engines)
        Engine.Label = std::make_shared<const std::wstring>(std::format(L"{} - {}", Name, EngineName(Engine.Type)));
    Gpu.Sample.Name = std::move(Name);
}

// The DirectX version of a GPU: 12 when Direct3D 12 supports the adapter at feature level 11_0
// and 11 otherwise, with the highest feature level Direct3D 11 reaches, probed one level at a
// time from 12_1 down. It stays empty when Direct3D 11 reaches none. Each adapter is probed once,
// unless a shortage of resources ends the probe. The probes create no devices, and the Direct3D
// libraries are released afterwards.
void THardwareCollector::ReadDirectXVersions()
{
    std::vector<TGpu*> Pending;
    for (const auto& Gpu : Gpus_)
        if (Gpu->DirectXPending) Pending.push_back(Gpu.get());
    if (Pending.empty()) return;
    ProbeDirectX(Pending);
    for (auto* Gpu : Pending) Gpu->DirectXPending = false;
}

void THardwareCollector::ProbeDirectX(std::span<TGpu* const> Gpus)
{
    const TSystemLibrary Dxgi(L"dxgi.dll"), Direct3D11(L"d3d11.dll"), Direct3D12(L"d3d12.dll");
    using TCreateFactory = HRESULT(WINAPI*)(UINT, REFIID, void**);
    const auto CreateFactory = Dxgi.Function<TCreateFactory>("CreateDXGIFactory2");
    const auto CreateDevice11 = Direct3D11.Function<PFN_D3D11_CREATE_DEVICE>("D3D11CreateDevice");
    const auto CreateDevice12 = Direct3D12.Function<PFN_D3D12_CREATE_DEVICE>("D3D12CreateDevice");
    Microsoft::WRL::ComPtr<IDXGIFactory4> Factory;
    if (!CreateFactory || !CreateDevice11) return;
    const auto Created = CreateFactory(0, IID_PPV_ARGS(&Factory));
    ThrowIfShortage(Created, "CreateDXGIFactory2");
    if (FAILED(Created)) return;
    for (auto* Gpu : Gpus) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> Adapter;
        const LUID Luid{Gpu->Adapter.LuidLow, static_cast<LONG>(Gpu->Adapter.LuidHigh)};
        if (FAILED(Factory->EnumAdapterByLuid(Luid, IID_PPV_ARGS(&Adapter)))) continue;
        const auto Level = std::ranges::find_if(FeatureLevels, [&](D3D_FEATURE_LEVEL Level) {
            return SUCCEEDED(CreateDevice11(Adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &Level, 1,
                                            D3D11_SDK_VERSION, nullptr, nullptr, nullptr));
        });
        if (Level == FeatureLevels.end()) continue;
        const bool Direct3D12Supported =
            CreateDevice12 &&
            SUCCEEDED(CreateDevice12(Adapter.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr));
        Gpu->Sample.DirectXVersion = std::format(L"{} (FL {}.{})", Direct3D12Supported ? 12 : 11,
                                                 (*Level >> 12) & 0xF, (*Level >> 8) & 0xF);
    }
}

bool THardwareCollector::TryCollect(THardwareSample& Sample, const TSnapshotRequest& Request, TRefreshTrace& Trace)
{
    Trace.Stage("perflib");
    // Prime the rates and adapter inventory once, including after a missed first read.
    if (!Query_.HasSample()) {
        if (!Query_.TryCollect()) return false;
        TryWithResources([this] { UpdateGpus(); });
    }
    if (!Query_.TryCollect()) return false;
    Trace.Stage("gpu_discovery");
    TryWithResources([this] { UpdateGpus(); });
    if (++Collections_ > 1 && Request.DirectXVersions) {
        Trace.Stage("directx");
        TryWithResources([this] { ReadDirectXVersions(); });
    }
    Trace.Stage("counters");
    CollectCounters(Sample);
    Trace.Stage("gpu");
    CollectGpus(Sample);
    if (Request.ProcessDetails.GpuMemory) {
        Trace.Stage("gpu_memory");
        CollectProcessGpuMemory(Sample);
    } else {
        ProcessMemoryQuery_.reset();
    }
    Trace.Stage("disks");
    Disks_.Collect(Sample.Disks);
    Trace.Stage("adapters");
    Adapters_.Collect(Sample.Adapters);
    return true;
}

void THardwareCollector::CollectCounters(THardwareSample& System)
{
    Processors_.clear();
    const auto Utility = Query_.Values(UtilityCounter);
    const auto Parking = Query_.Values(ParkingStatus);
    for (std::size_t Index = 0; Index < Utility.size(); ++Index) {
        const auto Name = Utility[Index].Instance;
        std::uint32_t Group = 0, Number = 0;
        if (Name == L"_Total")
            System.Utility = std::min(static_cast<float>(Query_.Ratio(UtilityCounter, UtilityBase, Index) / 100), 1.0f);
        else if (ParseProcessorInstance(Name, Group, Number))
            Processors_.push_back({Group, Number, Parking[Index].Value != 0});
    }
    std::ranges::sort(Processors_, [](const TProcessor& A, const TProcessor& B) {
        return A.Group != B.Group ? A.Group < B.Group : A.Number < B.Number;
    });

    for (const auto& Processor : Processors_) System.ProcessorParked.push_back(Processor.Parked);
    const auto Frequency = Query_.Values(FrequencyCounter);
    const auto Total = std::ranges::find(Frequency, std::wstring_view(L"_Total"), &TPerfValue::Instance);
    if (Total != Frequency.end())
        System.CpuGigahertz = static_cast<float>(
            Query_.Ratio(FrequencyCounter, FrequencyBase, static_cast<std::size_t>(Total - Frequency.begin())) / 1000);
}

// Logical processors are in group and processor-number order. Standard CPU usage
// depends only on the native idle, kernel and user times.
void TSystemCollector::CollectProcessors(TSystemSample& System)
{
    const auto& Static = Static_;
    System.ProcessorName = Static.ProcessorName;
    System.ProcessorBaseGigahertz = Static.ProcessorBaseGigahertz;
    System.ProcessorSockets = Static.ProcessorSockets;
    System.ProcessorCores = Static.ProcessorCores;
    System.Virtualization = Static.Virtualization;
    System.L1CacheBytes = Static.L1CacheBytes;
    System.L2CacheBytes = Static.L2CacheBytes;
    System.L3CacheBytes = Static.L3CacheBytes;
    System.UpTimeSeconds = GetTickCount64() / 1000;
    System.LastBiosSeconds = Static.LastBiosSeconds;
    ReadProcessorTimes();
    double Busy = 0, Privileged = 0, Elapsed = 0;
    for (std::size_t Index = 0; Index < ProcessorTimes_.size(); ++Index) {
        const auto& Now = ProcessorTimes_[Index];
        const auto& Before = PreviousProcessorTimes_[Index];
        // The kernel time includes the idle time.
        const auto Idle = static_cast<double>(Now.IdleTime.QuadPart - Before.IdleTime.QuadPart);
        const auto Kernel = static_cast<double>(Now.KernelTime.QuadPart - Before.KernelTime.QuadPart);
        const auto Total = Kernel + static_cast<double>(Now.UserTime.QuadPart - Before.UserTime.QuadPart);
        const auto Load = Total > 0 ? std::clamp((Total - Idle) / Total, 0.0, 1.0) : 0.0;
        const auto KernelLoad = Total > 0 ? std::clamp((Kernel - Idle) / Total, 0.0, Load) : 0.0;
        System.ProcessorLoads.push_back(static_cast<float>(Load));
        System.ProcessorKernelLoads.push_back(static_cast<float>(KernelLoad));
        Busy += Load * Total;
        Privileged += KernelLoad * Total;
        Elapsed += Total;
    }
    System.Cpu = Elapsed > 0 ? static_cast<float>(Busy / Elapsed) : 0.0f;
    System.CpuKernel = Elapsed > 0 ? static_cast<float>(Privileged / Elapsed) : 0.0f;
}

// Reads the times of every processor group, keeping the previous ones, and sums the time
// all processors spent in deferred procedure calls and interrupts.
void TSystemCollector::ReadProcessorTimes()
{
    std::swap(PreviousProcessorTimes_, ProcessorTimes_);
    ProcessorTimes_.resize(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    for (std::size_t Group = 0; Group < GroupStarts_.size(); ++Group) {
        auto GroupNumber = static_cast<USHORT>(Group);
        const auto Count = GetActiveProcessorCount(GroupNumber);
        const auto Status = NtQuerySystemInformationEx(
            Nt::SystemProcessorPerformanceClass, &GroupNumber, sizeof(GroupNumber), &ProcessorTimes_[GroupStarts_[Group]],
            static_cast<ULONG>(Count * sizeof(Nt::TProcessorPerformance)), nullptr);
        if (Status < 0) Nt::ThrowStatus(Status, "SystemProcessorPerformance");
    }
    InterruptTime_ = 0;
    for (const auto& Times : ProcessorTimes_)
        InterruptTime_ += static_cast<std::uint64_t>(Times.DpcTime.QuadPart + Times.InterruptTime.QuadPart);
}

// An engine's utilization is its running time's increase over the elapsed time, summed over the
// processes that use it. A GPU's utilization is its busiest engine's among the types the
// application counts. A process's is its busiest engine's of these types on any GPU when it takes
// at least 0.01 percentage points, the first of equal ones winning. That engine names the
// process's GPU engine when its GPU is shown. NPUs are measured the same way apart from the GPUs,
// with every engine counted, as the NPU column is the highest utilization across all NPU engines.
void THardwareCollector::CollectGpus(THardwareSample& System)
{
    constexpr float MinimumEnginePercent = 0.01f;
    for (auto& Gpu : Gpus_)
        for (auto& Engine : Gpu->Engines) {
            Engine.RunningTime = 0;
            Engine.Percent = 0;
        }
    const auto Elapsed = static_cast<float>(Query_.Elapsed());
    for (const auto& Item : Query_.Values(GpuRunningTime)) {
        const auto Instance = ParseGpuInstance(Item.Instance);
        const auto Increase = Query_.Increase(GpuRunningTime, Item);
        const auto Percent = Increase ? static_cast<float>(Increase) * 100 / Elapsed : 0.0f;
        const auto Gpu = std::ranges::find_if(Gpus_, [&](const auto& Gpu) { return SameAdapter(Instance.Id, Gpu->Adapter); });
        // The engine when its GPU is shown.
        const TEngine* ShownEngine = nullptr;
        if (Gpu != Gpus_.end()) {
            auto& Engines = (*Gpu)->Engines;
            auto Found = std::ranges::find(Engines, Instance.Id.Engine, &TEngine::Number);
            if (Found == Engines.end()) {
                // The application puts new engines at the front and lists the engines again.
                auto Label = std::make_shared<const std::wstring>(
                    std::format(L"{} - {}", (*Gpu)->Sample.Name, EngineName(Instance.EngineType)));
                Found = Engines.insert(Engines.begin(), TEngine{Instance.Id.Engine, std::wstring(Instance.EngineType),
                                                                std::move(Label), 0, 0});
                (*Gpu)->Sample.Engines.reset();
            }
            Found->RunningTime += Item.Value;
            Found->Percent += Percent;
            if (Shown(**Gpu)) ShownEngine = &*Found;
        }
        const bool Npu = Gpu != Gpus_.end() && (*Gpu)->Npu;
        if (!Npu && !CountedEngine(Instance.EngineType)) continue;
        auto& Uses = System.GpuByProcessId[Instance.ProcessId];
        auto& Process = Npu ? Uses.Npu : Uses.Gpu;
        if (Percent >= MinimumEnginePercent && Percent > Process.EnginePercent) {
            Process.EnginePercent = Percent;
            Process.Utilization = std::min(Percent / 100, 1.0f);
            Process.EngineNumber = ShownEngine ? static_cast<std::int32_t>(ShownEngine->Number) : -1;
            Process.Engine = ShownEngine ? ShownEngine->Label : nullptr;
        }
    }
    for (const auto& Listed : Gpus_) {
        auto& Gpu = *Listed;
        if (!Shown(Gpu)) continue;
        if (!Gpu.Sample.Engines) ListEngines(Gpu);
        float Busiest = 0;
        Gpu.Sample.EngineUtilization.clear();
        for (const auto& Engine : Gpu.Engines) {
            if (Gpu.Npu || CountedEngine(Engine.Type)) Busiest = std::max(Busiest, Engine.Percent);
            Gpu.Sample.EngineUtilization.push_back(std::min(Engine.Percent / 100, 1.0f));
        }
        Gpu.Sample.Utilization = std::min(Busiest / 100, 1.0f);
        for (const auto& Item : Query_.Values(GpuDedicatedUsage))
            if (SameAdapter(ParseGpuInstance(Item.Instance).Id, Gpu.Adapter)) Gpu.Sample.DedicatedUsed = Item.Value;
        for (const auto& Item : Query_.Values(GpuSharedUsage))
            if (SameAdapter(ParseGpuInstance(Item.Instance).Id, Gpu.Adapter)) Gpu.Sample.SharedUsed = Item.Value;
        Gpu.Sample.DedicatedTotal = DedicatedMemory(Gpu);
        Gpu.Sample.Temperature = GpuTemperature(Gpu);
        System.Gpus.push_back(Gpu.Sample);
    }
}

// The GPU memory of a process is the sum of its instances, one per GPU it uses, as in the Details
// page, and its NPU memory the same over the NPUs.
void THardwareCollector::CollectProcessGpuMemory(THardwareSample& System)
{
    if (!ProcessMemoryQuery_) ProcessMemoryQuery_.emplace(ProcessMemoryCounters);
    System.GpuMemory = ProcessMemoryQuery_->TryCollect();
    if (!System.GpuMemory) return;
    const auto UseOf = [this, &System](std::wstring_view Name) -> TAdapterUse& {
        const auto Instance = ParseGpuInstance(Name);
        const auto Gpu = std::ranges::find_if(Gpus_, [&](const auto& Gpu) { return SameAdapter(Instance.Id, Gpu->Adapter); });
        auto& Uses = System.GpuByProcessId[Instance.ProcessId];
        return Gpu != Gpus_.end() && (*Gpu)->Npu ? Uses.Npu : Uses.Gpu;
    };
    for (const auto& Item : ProcessMemoryQuery_->Values(ProcessDedicatedUsage)) UseOf(Item.Instance).DedicatedMemory += Item.Value;
    for (const auto& Item : ProcessMemoryQuery_->Values(ProcessSharedUsage)) UseOf(Item.Instance).SharedMemory += Item.Value;
}

// The engine list: of Video Decode, Video Encode, Copy and 3D in turn, the engine with the most
// running time moves to the front, so these four lead in reverse order. A name that repeats gets
// an ordinal from its second engine on, such as Copy, Copy 1 and Copy 2.
void THardwareCollector::ListEngines(TGpu& Gpu)
{
    auto& Engines = Gpu.Engines;
    for (const auto Type : LeadingEngineTypes) {
        auto Busiest = Engines.end();
        for (auto Engine = Engines.begin(); Engine != Engines.end(); ++Engine)
            if (Engine->Type == Type && (Busiest == Engines.end() || Engine->RunningTime > Busiest->RunningTime))
                Busiest = Engine;
        if (Busiest != Engines.end()) std::rotate(Engines.begin(), Busiest, std::next(Busiest));
    }
    std::vector<TGpuEngine> List;
    for (auto Engine = Engines.begin(); Engine != Engines.end(); ++Engine) {
        std::wstring Name(EngineName(Engine->Type));
        const auto Ordinal = std::count_if(Engines.begin(), Engine, [&](const TEngine& Earlier) {
            return Earlier.Type == Engine->Type;
        });
        if (Ordinal != 0) Name += std::format(L" {}", Ordinal);
        List.push_back({Engine->Number, std::move(Name)});
    }
    Gpu.Sample.Engines = std::make_shared<const std::vector<TGpuEngine>>(std::move(List));
}

// The GPU temperature: the adapter performance data in tenths of a degree, which AMD drivers
// report a hundred times too large from 1000 on. Each physical adapter of a linked adapter has
// its own reading, using DXCore's AdapterTemperatureCelsius per physical adapter. The adapter is
// opened for the query only. Zero when the driver gives no temperature.
int THardwareCollector::GpuTemperature(const TGpu& Gpu)
{
    D3DKMT_OPENADAPTERFROMLUID Open{};
    Open.AdapterLuid = LUID{Gpu.Adapter.LuidLow, static_cast<LONG>(Gpu.Adapter.LuidHigh)};
    if (D3DKMTOpenAdapterFromLuid(&Open) < 0) return 0;
    D3DKMT_ADAPTER_PERFDATA Data{.PhysicalAdapterIndex = Gpu.Adapter.Physical};
    const D3DKMT_QUERYADAPTERINFO Query{Open.hAdapter, KMTQAITYPE_ADAPTERPERFDATA, &Data, sizeof(Data)};
    const bool Read = D3DKMTQueryAdapterInfo(&Query) >= 0;
    const D3DKMT_CLOSEADAPTER Close{Open.hAdapter};
    D3DKMTCloseAdapter(&Close);
    if (!Read) return 0;
    auto Temperature = Data.Temperature / 10;
    if (Gpu.VendorId == AmdVendorId && Temperature >= 1000) Temperature /= 100;
    return static_cast<int>(Temperature);
}

// The composition: the memory lists give the modified, standby and free pages, and in use is the
// rest of the usable memory. A list query that fails keeps the previous lists. The compressed
// memory is the working set of the compression store, or of the Memory Compression process when
// the store query fails.
void TSystemCollector::CollectMemory(TSystemSample& System, std::uint64_t CompressedBytes)
{
    MEMORYSTATUSEX Status{sizeof(Status)};
    if (!GlobalMemoryStatusEx(&Status)) ThrowLastError("GlobalMemoryStatusEx");
    std::array<std::byte, 1024> ListBuffer{};
    TSuperfetchInformation Query{.Data = ListBuffer.data(), .Length = static_cast<ULONG>(ListBuffer.size())};
    if (NtQuerySystemInformation(SystemSuperfetchInformationClass, &Query, sizeof(Query), nullptr) >= 0) {
        const auto& Lists = *reinterpret_cast<const TMemoryListInfo*>(ListBuffer.data());
        Lists_ = {};
        for (ULONG Node = 0; Node < Lists.NodeCount; ++Node) {
            const auto& Entry = Lists.Nodes[Node];
            Lists_.Modified += Entry.ModifiedPageCount * PageSize_;
            Lists_.Standby +=
                (Entry.StandbyLowPageCount + Entry.StandbyMediumPageCount + Entry.StandbyHighPageCount) * PageSize_;
            Lists_.Free += Entry.FreePageCount * PageSize_;
        }
    }
    PERFORMANCE_INFORMATION Performance{sizeof(Performance)};
    if (!GetPerformanceInfo(&Performance, sizeof(Performance))) ThrowLastError("GetPerformanceInfo");
    auto& Memory = System.Memory;
    Memory.Total = Status.ullTotalPhys;
    Memory.Modified = Lists_.Modified;
    Memory.Standby = Lists_.Standby;
    Memory.Free = Lists_.Free;
    Memory.InUse = Memory.Total - std::min(Memory.Total, Memory.Modified + Memory.Standby + Memory.Free);
    TStoreCompressionInformation Compression{};
    TStoreInformation StoreQuery{.Data = &Compression, .Length = sizeof(Compression)};
    if (NtQuerySystemInformation(SystemStoreInformationClass, &StoreQuery, sizeof(StoreQuery), nullptr) >= 0) {
        Memory.Compressed = std::min(Compression.WorkingSetSize, Memory.InUse);
        Memory.Store = TCompressionStore{Compression.DataSize, Compression.CompressedSize};
    } else {
        Memory.Compressed = std::min(CompressedBytes, Memory.InUse);
    }
    Memory.Committed = static_cast<std::uint64_t>(Performance.CommitTotal) * Performance.PageSize;
    Memory.CommitLimit = static_cast<std::uint64_t>(Performance.CommitLimit) * Performance.PageSize;
    Memory.PagedPool = static_cast<std::uint64_t>(Performance.KernelPaged) * Performance.PageSize;
    Memory.NonPagedPool = static_cast<std::uint64_t>(Performance.KernelNonpaged) * Performance.PageSize;
    Memory.HardwareReserved = InstalledMemory_ > Memory.Total ? InstalledMemory_ - Memory.Total : 0;
    System.MemoryModules = Static_.MemoryModules;
}

} // namespace TaskMambler
