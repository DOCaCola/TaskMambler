#include <winsock2.h>
#include <winternl.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <ip2string.h>
#include <wlanapi.h>
#include "system/device_collector.hpp"
#include "model/ui_text.hpp"
#include "system/resource_shortage.hpp"
#include <algorithm>
#include <array>
#include <format>
#include <string_view>

namespace TaskMambler {
namespace {

constexpr GUID DiskInterface{0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
constexpr GUID VolumeInterface{0x53f5630d, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
constexpr double TimeUnitsPerSecond = 1e7;

DWORD CALLBACK DevicesChanged(HCMNOTIFICATION, PVOID Context, CM_NOTIFY_ACTION, PCM_NOTIFY_EVENT_DATA, DWORD)
{
    static_cast<TDiskCollector*>(Context)->MarkChanged();
    return ERROR_SUCCESS;
}

void WINAPI AddressChanged(PVOID Context, PMIB_UNICASTIPADDRESS_ROW, MIB_NOTIFICATION_TYPE)
{
    static_cast<TAdapterCollector*>(Context)->MarkChanged();
}

struct TVolumeSearchCloser {
    void operator()(HANDLE Search) const noexcept { FindVolumeClose(Search); }
};

HCMNOTIFICATION RegisterInterfaceNotification(const GUID& Interface, TDiskCollector& Collector)
{
    CM_NOTIFY_FILTER Filter{sizeof(Filter)};
    Filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
    Filter.u.DeviceInterface.ClassGuid = Interface;
    HCMNOTIFICATION Notification = nullptr;
    if (const auto Result = CM_Register_Notification(&Filter, &Collector, DevicesChanged, &Notification);
        Result != CR_SUCCESS)
        throw std::system_error(static_cast<int>(CM_MapCrToWin32Err(Result, ERROR_GEN_FAILURE)), std::system_category(),
                                "CM_Register_Notification");
    return Notification;
}

template <class TOutput>
bool Control(HANDLE Device, DWORD Code, const void* Input, DWORD InputSize, TOutput& Output)
{
    DWORD Returned = 0;
    return DeviceIoControl(Device, Code, const_cast<void*>(Input), InputSize, &Output, sizeof(Output), &Returned,
                           nullptr) != FALSE;
}

// Bus labels. Unlisted bus types show Unknown.
std::wstring_view BusText(STORAGE_BUS_TYPE Bus)
{
    switch (Bus) {
    case BusTypeScsi: return UiText(IDS_BUS_SCSI);
    case BusTypeAtapi: return UiText(IDS_BUS_ATAPI);
    case BusTypeAta: return UiText(IDS_BUS_ATA);
    case BusType1394: return UiText(IDS_BUS_1394);
    case BusTypeSsa: return UiText(IDS_BUS_SSA);
    case BusTypeFibre: return UiText(IDS_BUS_FIBRE_CHANNEL);
    case BusTypeUsb: return UiText(IDS_USB);
    case BusTypeRAID: return UiText(IDS_BUS_RAID);
    case BusTypeiScsi: return UiText(IDS_BUS_ISCSI);
    case BusTypeSas: return UiText(IDS_BUS_SAS);
    case BusTypeSata: return UiText(IDS_BUS_SATA);
    case BusTypeSd: return UiText(IDS_SD);
    case BusTypeMmc: return UiText(IDS_BUS_MMC);
    case BusTypeVirtual:
    case BusTypeFileBackedVirtual: return UiText(IDS_BUS_VIRTUAL);
    case BusTypeSpaces: return UiText(IDS_BUS_SPACES);
    case BusTypeNvme: return UiText(IDS_BUS_NVME);
    case BusTypeSCM: return UiText(IDS_BUS_SCM);
    case BusTypeUfs: return UiText(IDS_BUS_UFS);
    default: return UiText(IDS_UNKNOWN);
    }
}

// The disk type: storage class memory, USB and SD by bus, others by whether seeks cost time. The
// application follows it with the bus in parentheses, as in SSD (NVMe), whenever the bus type is
// not 0.
std::wstring DiskType(HANDLE Disk)
{
    STORAGE_PROPERTY_QUERY Query{StorageDeviceProperty, PropertyStandardQuery};
    std::array<std::byte, 1024> Buffer{};
    auto Bus = BusTypeUnknown;
    if (Control(Disk, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), Buffer))
        Bus = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(Buffer.data())->BusType;
    std::wstring_view Medium;
    switch (Bus) {
    case BusTypeSCM: Medium = UiText(IDS_PERSISTENT_MEMORY); break;
    case BusTypeUsb: Medium = UiText(IDS_USB); break;
    case BusTypeSd: Medium = UiText(IDS_SD); break;
    default: {
        Query.PropertyId = StorageDeviceSeekPenaltyProperty;
        DEVICE_SEEK_PENALTY_DESCRIPTOR SeekPenalty{};
        const bool Solid = Control(Disk, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), SeekPenalty) &&
                           !SeekPenalty.IncursSeekPenalty;
        Medium = Solid ? UiText(IDS_SSD) : UiText(IDS_HDD);
        break;
    }
    }
    if (Bus == BusTypeUnknown) return std::wstring(Medium);
    return FormatUiText(IDS_DISK_TYPE_AND_BUS, Medium, BusText(Bus));
}

// The drive letters of the paging files, from the memory management settings.
std::wstring PageFileDrives()
{
    std::array<wchar_t, 4096> Files{};
    DWORD Size = sizeof(Files) - sizeof(wchar_t);
    std::wstring Drives;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management",
                     L"ExistingPageFiles", RRF_RT_REG_MULTI_SZ, nullptr, Files.data(), &Size) != ERROR_SUCCESS)
        return Drives;
    for (const wchar_t* File = Files.data(); *File; File += wcslen(File) + 1) {
        const std::wstring_view Path(File);
        if (const auto Colon = Path.find(L':'); Colon != std::wstring_view::npos && Colon > 0)
            Drives += static_cast<wchar_t>(towupper(Path[Colon - 1]));
    }
    return Drives;
}

// The text of the PHY type of a wireless connection.
std::wstring_view PhyTypeName(DOT11_PHY_TYPE Type)
{
    switch (Type) {
    case dot11_phy_type_ofdm: return L"802.11a";
    case dot11_phy_type_hrdsss: return L"802.11b";
    case dot11_phy_type_erp: return L"802.11g";
    case dot11_phy_type_ht: return L"802.11n";
    case dot11_phy_type_vht: return L"802.11ac";
    case dot11_phy_type_dmg: return L"802.11ad";
    case dot11_phy_type_he: return L"802.11ax";
    default: return L"";
    }
}

// The SSID and PHY type of a connected wireless adapter.
void ReadWirelessConnection(const GUID& Interface, TAdapterSample& Sample)
{
    DWORD Version = 0;
    HANDLE Client = nullptr;
    if (WlanOpenHandle(2, nullptr, &Version, &Client) != ERROR_SUCCESS) return;
    DWORD Size = 0;
    WLAN_CONNECTION_ATTRIBUTES* Connection = nullptr;
    if (WlanQueryInterface(Client, &Interface, wlan_intf_opcode_current_connection, nullptr, &Size,
                           reinterpret_cast<void**>(&Connection), nullptr) == ERROR_SUCCESS) {
        const auto& Ssid = Connection->wlanAssociationAttributes.dot11Ssid;
        const int Length = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(Ssid.ucSSID),
                                               static_cast<int>(Ssid.uSSIDLength), nullptr, 0);
        Sample.Ssid.resize(static_cast<std::size_t>(Length));
        MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(Ssid.ucSSID), static_cast<int>(Ssid.uSSIDLength),
                            Sample.Ssid.data(), Length);
        Sample.ConnectionType = PhyTypeName(Connection->wlanAssociationAttributes.dot11PhyType);
        WlanFreeMemory(Connection);
    }
    WlanCloseHandle(Client, nullptr);
}

std::wstring AddressText(const SOCKADDR* Address)
{
    std::array<wchar_t, 64> Text{};
    ULONG Length = static_cast<ULONG>(Text.size());
    if (Address->sa_family == AF_INET) {
        RtlIpv4AddressToStringW(&reinterpret_cast<const sockaddr_in*>(Address)->sin_addr, Text.data());
    } else {
        const auto& Ipv6 = *reinterpret_cast<const sockaddr_in6*>(Address);
        RtlIpv6AddressToStringExW(&Ipv6.sin6_addr, Ipv6.sin6_scope_id, 0, Text.data(), &Length);
    }
    return Text.data();
}

// The application prefers a global IPv6 address to a site-local and that to a link-local one.
int Ipv6Preference(const sockaddr_in6& Address)
{
    if (IN6_IS_ADDR_LINKLOCAL(&Address.sin6_addr)) return 0;
    if (IN6_IS_ADDR_SITELOCAL(&Address.sin6_addr)) return 1;
    return 2;
}

} // namespace

TDiskCollector::TDiskCollector()
    : DiskNotification_(RegisterInterfaceNotification(DiskInterface, *this)),
      VolumeNotification_(RegisterInterfaceNotification(VolumeInterface, *this))
{
}

// A disk or volume that cannot be read because resources ran short is left out until the next
// collection enumerates again.
void TDiskCollector::Enumerate()
{
    const auto RetryAfterShortage = [this](DWORD Error) {
        if (IsResourceShortage(static_cast<long>(Error))) MarkChanged();
    };
    // The volumes of each disk: their drive letters and their sizes, which the application adds
    // up as the formatted size.
    struct TVolumePart {
        std::uint32_t Disk;
        std::uint64_t Bytes;
        std::wstring Drives;
    };
    std::vector<TVolumePart> Parts;
    std::array<wchar_t, MAX_PATH> Volume{};
    const auto FirstVolume = FindFirstVolumeW(Volume.data(), static_cast<DWORD>(Volume.size()));
    if (FirstVolume == INVALID_HANDLE_VALUE) {
        RetryAfterShortage(GetLastError());
    } else {
        const std::unique_ptr<std::remove_pointer_t<HANDLE>, TVolumeSearchCloser> Search(FirstVolume);
        do {
            std::array<wchar_t, 512> Mounts{};
            DWORD Length = 0;
            std::wstring Drives;
            if (GetVolumePathNamesForVolumeNameW(Volume.data(), Mounts.data(), static_cast<DWORD>(Mounts.size()), &Length))
                for (const wchar_t* Mount = Mounts.data(); *Mount; Mount += wcslen(Mount) + 1)
                    if (wcslen(Mount) == 3) Drives += Mount[0];
            std::wstring Device(Volume.data());
            Device.pop_back();
            const auto Handle = OpenDevice(Device.c_str());
            std::array<std::byte, sizeof(VOLUME_DISK_EXTENTS) + 15 * sizeof(DISK_EXTENT)> Buffer{};
            if (!Handle || !Control(Handle.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, Buffer)) {
                RetryAfterShortage(GetLastError());
                continue;
            }
            const auto& Extents = *reinterpret_cast<const VOLUME_DISK_EXTENTS*>(Buffer.data());
            for (DWORD Index = 0; Index < Extents.NumberOfDiskExtents; ++Index)
                Parts.push_back({Extents.Extents[Index].DiskNumber,
                                 static_cast<std::uint64_t>(Extents.Extents[Index].ExtentLength.QuadPart), Drives});
        } while (FindNextVolumeW(Search.get(), Volume.data(), static_cast<DWORD>(Volume.size())));
    }
    std::array<wchar_t, MAX_PATH> SystemDirectory{};
    GetSystemDirectoryW(SystemDirectory.data(), static_cast<UINT>(SystemDirectory.size()));
    const auto SystemDrive = static_cast<wchar_t>(towupper(SystemDirectory[0]));
    const auto PageFiles = PageFileDrives();

    std::vector<TDisk> Disks;
    const auto Set = SetupDiGetClassDevsW(&DiskInterface, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (Set == INVALID_HANDLE_VALUE) ThrowLastError("SetupDiGetClassDevsW");
    const TDeviceSet Owned(Set);
    SP_DEVICE_INTERFACE_DATA Interface{sizeof(Interface)};
    for (DWORD Index = 0; SetupDiEnumDeviceInterfaces(Set, nullptr, &DiskInterface, Index, &Interface); ++Index) {
        DWORD Size = 0;
        SetupDiGetDeviceInterfaceDetailW(Set, &Interface, nullptr, 0, &Size, nullptr);
        std::vector<std::byte> DetailBuffer(Size);
        auto* Detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(DetailBuffer.data());
        Detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA Device{sizeof(Device)};
        if (!SetupDiGetDeviceInterfaceDetailW(Set, &Interface, Detail, Size, nullptr, &Device)) continue;
        auto Handle = OpenDevice(Detail->DevicePath);
        STORAGE_DEVICE_NUMBER Number{};
        if (!Handle || !Control(Handle.get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, Number)) {
            RetryAfterShortage(GetLastError());
            continue;
        }
        TDisk Disk{Number.DeviceNumber, std::move(Handle), {}, {}, false};
        auto& Sample = Disk.Sample;
        std::array<wchar_t, 256> FriendlyName{};
        if (SetupDiGetDeviceRegistryPropertyW(Set, &Device, SPDRP_FRIENDLYNAME, nullptr,
                                              reinterpret_cast<PBYTE>(FriendlyName.data()),
                                              static_cast<DWORD>(sizeof(FriendlyName) - sizeof(wchar_t)), nullptr))
            Sample.Model = FriendlyName.data();
        Sample.Type = DiskType(Disk.Handle.get());
        DISK_GEOMETRY_EX Geometry{};
        if (Control(Disk.Handle.get(), IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, Geometry))
            Sample.CapacityBytes = static_cast<std::uint64_t>(Geometry.DiskSize.QuadPart);
        std::wstring Drives;
        for (const auto& Part : Parts) {
            if (Part.Disk != Disk.Number) continue;
            Sample.FormattedBytes += Part.Bytes;
            Drives += Part.Drives;
        }
        std::ranges::sort(Drives);
        Drives.erase(std::ranges::unique(Drives).begin(), Drives.end());
        std::wstring Letters;
        for (const auto Drive : Drives) {
            if (!Letters.empty()) Letters += L' ';
            Letters += std::format(L"{}:", Drive);
        }
        Sample.Name = Letters.empty() ? FormatUiText(IDS_DISK_NUMBER, Disk.Number)
                                      : FormatUiText(IDS_DISK_NUMBER_LETTERS, Disk.Number, Letters);
        Sample.SystemDisk = Drives.find(SystemDrive) != std::wstring::npos;
        Sample.PageFile = Drives.find_first_of(PageFiles) != std::wstring::npos;
        // A disk that was known before keeps its last counters.
        if (const auto Known = std::ranges::find(Disks_, Disk.Number, &TDisk::Number); Known != Disks_.end()) {
            Disk.Previous = Known->Previous;
            Disk.Measured = Known->Measured;
        }
        Disks.push_back(std::move(Disk));
    }
    std::ranges::sort(Disks, {}, &TDisk::Number);
    Disks_ = std::move(Disks);
}

// The arithmetic, including its response time, which divides the read and write time by the reads
// only.
void TDiskCollector::Collect(std::vector<TDiskSample>& Disks)
{
    // The known disks are still sampled while the enumeration waits for memory.
    if (Changed_.exchange(false) && !TryWithResources([this] { Enumerate(); })) MarkChanged();
    for (auto& Disk : Disks_) {
        DISK_PERFORMANCE Current{};
        auto& Sample = Disk.Sample;
        if (Control(Disk.Handle.get(), IOCTL_DISK_PERFORMANCE, nullptr, 0, Current)) {
            const auto& Previous = Disk.Previous;
            const auto Elapsed = Current.QueryTime.QuadPart - Previous.QueryTime.QuadPart;
            if (Disk.Measured && Elapsed > 0) {
                const auto Seconds = static_cast<double>(Elapsed) / TimeUnitsPerSecond;
                const auto Idle = Current.IdleTime.QuadPart - Previous.IdleTime.QuadPart;
                Sample.ActiveTime = Idle < Elapsed ? static_cast<float>(1 - static_cast<double>(Idle) / Elapsed) : 0;
                Sample.ReadBytesPerSecond = static_cast<float>(
                    std::max<LONGLONG>(0, Current.BytesRead.QuadPart - Previous.BytesRead.QuadPart) / Seconds);
                Sample.WriteBytesPerSecond = static_cast<float>(
                    std::max<LONGLONG>(0, Current.BytesWritten.QuadPart - Previous.BytesWritten.QuadPart) / Seconds);
                auto Response = static_cast<double>(Current.ReadTime.QuadPart + Current.WriteTime.QuadPart -
                                                    Previous.ReadTime.QuadPart - Previous.WriteTime.QuadPart) /
                                (20000 * Seconds);
                if (const auto Reads = Current.ReadCount - Previous.ReadCount; Reads != 0) Response /= Reads;
                Sample.AverageResponseMilliseconds = static_cast<float>(std::max(0.0, Response));
            }
            Disk.Previous = Current;
            Disk.Measured = true;
        }
        Disks.push_back(Sample);
    }
}

TAdapterCollector::TAdapterCollector()
{
    HANDLE Notification = nullptr;
    if (const auto Result = NotifyUnicastIpAddressChange(AF_UNSPEC, AddressChanged, this, FALSE, &Notification);
        Result != NO_ERROR)
        throw std::system_error(static_cast<int>(Result), std::system_category(), "NotifyUnicastIpAddressChange");
    Notification_.reset(Notification);
}

void TAdapterCollector::TNotificationCloser::operator()(HANDLE Notification) const noexcept
{
    CancelMibChangeNotify2(Notification);
}

// The connected adapters, without dial-up, loopback and tunnel interfaces.
bool TAdapterCollector::TryEnumerate()
{
    constexpr ULONG Flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    for (;;) {
        auto Size = Addresses_.Capacity();
        const auto Result = GetAdaptersAddresses(
            AF_UNSPEC, Flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(Addresses_.Data()), &Size);
        if (Result == ERROR_BUFFER_OVERFLOW) {
            if (Size <= Addresses_.Capacity() || !Addresses_.TryGrow(Size)) return false;
            continue;
        }
        if (Result == ERROR_NO_DATA) {
            Adapters_.clear();
            return true;
        }
        if (Result != NO_ERROR)
            throw std::system_error(static_cast<int>(Result), std::system_category(), "GetAdaptersAddresses");
        break;
    }
    std::vector<TAdapter> Adapters;
    const auto* First = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(Addresses_.Data());
    for (const auto* Address = First; Address; Address = Address->Next) {
        if (Address->IfType == IF_TYPE_PPP || Address->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
            Address->IfType == IF_TYPE_TUNNEL || Address->IfIndex == 0 || Address->OperStatus != IfOperStatusUp)
            continue;
        MIB_IF_ROW2 Row{};
        Row.InterfaceLuid = Address->Luid;
        if (GetIfEntry2(&Row) != NO_ERROR) continue;
        TAdapter Adapter{Address->Luid.Value, {}, Row.InOctets, Row.OutOctets, GetTickCount64(), false};
        auto& Sample = Adapter.Sample;
        switch (Row.PhysicalMediumType) {
        case NdisPhysicalMediumNative802_11:
            Sample.Name = UiText(IDS_WI_FI);
            ReadWirelessConnection(Row.InterfaceGuid, Sample);
            break;
        case NdisPhysicalMediumWirelessWan: Sample.Name = UiText(IDS_MOBILE); break;
        case NdisPhysicalMediumBluetooth: Sample.Name = UiText(IDS_BLUETOOTH_PAN); break;
        default:
            Sample.Name = UiText(IDS_ETHERNET);
            Sample.ConnectionType = UiText(IDS_ETHERNET);
            break;
        }
        Sample.Description = Address->Description;
        Sample.ConnectionName = Address->FriendlyName;
        Sample.DnsName = Address->DnsSuffix;
        int Ipv6Rank = -1;
        for (const auto* Unicast = Address->FirstUnicastAddress; Unicast; Unicast = Unicast->Next) {
            const auto* Socket = Unicast->Address.lpSockaddr;
            if (Socket->sa_family == AF_INET && Sample.Ipv4Address.empty()) {
                Sample.Ipv4Address = AddressText(Socket);
            } else if (Socket->sa_family == AF_INET6) {
                const auto Rank = Ipv6Preference(*reinterpret_cast<const sockaddr_in6*>(Socket));
                if (Rank > Ipv6Rank) {
                    Ipv6Rank = Rank;
                    Sample.Ipv6Address = AddressText(Socket);
                }
            }
        }
        // An adapter that was known before keeps its last counters.
        if (const auto Known = std::ranges::find(Adapters_, Adapter.Luid, &TAdapter::Luid); Known != Adapters_.end()) {
            Adapter.InOctets = Known->InOctets;
            Adapter.OutOctets = Known->OutOctets;
            Adapter.Tick = Known->Tick;
            Adapter.Measured = Known->Measured;
        }
        Adapters.push_back(std::move(Adapter));
    }
    Adapters_ = std::move(Adapters);
    return true;
}

// The rates are whole bytes per millisecond in bits per second.
void TAdapterCollector::Collect(std::vector<TAdapterSample>& Adapters)
{
    // Keep sampling known adapters while an address refresh waits for storage.
    if (Changed_.exchange(false)) {
        bool Complete = false;
        TryWithResources([&] { Complete = TryEnumerate(); });
        if (!Complete) MarkChanged();
    }
    for (auto& Adapter : Adapters_) {
        MIB_IF_ROW2 Row{};
        Row.InterfaceLuid.Value = Adapter.Luid;
        if (GetIfEntry2(&Row) == NO_ERROR) {
            const auto Tick = GetTickCount64();
            const auto Milliseconds = Tick - Adapter.Tick;
            auto& Sample = Adapter.Sample;
            if (Adapter.Measured && Milliseconds > 0) {
                const auto Rate = [Milliseconds](std::uint64_t Current, std::uint64_t Previous) {
                    return Current >= Previous ? static_cast<float>(8000 * ((Current - Previous) / Milliseconds)) : 0.0f;
                };
                Sample.SendBitsPerSecond = Rate(Row.OutOctets, Adapter.OutOctets);
                Sample.ReceiveBitsPerSecond = Rate(Row.InOctets, Adapter.InOctets);
            }
            const auto Link = std::max(Row.TransmitLinkSpeed, Row.ReceiveLinkSpeed);
            Sample.LinkBitsPerSecond = Link == ~0ull ? 0 : static_cast<float>(Link);
            Adapter.InOctets = Row.InOctets;
            Adapter.OutOctets = Row.OutOctets;
            Adapter.Tick = Tick;
            Adapter.Measured = true;
        }
        Adapters.push_back(Adapter.Sample);
    }
}

} // namespace TaskMambler
