#include "system/app_history_collector.hpp"
#include "system/app_tile.hpp"
#include "system/file_version.hpp"
#include "system/inventory_collector.hpp"
#include "system/resource_shortage.hpp"
#include <windows.h>
#include <appmodel.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <filesystem>
#include <functional>
#include <system_error>

namespace TaskMambler {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint64_t TicksPerSecond = 10'000'000;
constexpr std::uint64_t HistoryDays = 30;
constexpr std::uint64_t TicksPerDay = 86'400 * TicksPerSecond;
// Seconds between the FILETIME epoch, 1601, and the Unix epoch, 1970.
constexpr std::uint64_t UnixEpochSeconds = 11'644'473'600;

// The fields the application reads.
constexpr std::uint16_t NetworkProfileField = 2, BytesSentField = 3, BytesReceivedField = 4;
constexpr std::uint16_t ForegroundCyclesField = 0, BackgroundCyclesField = 1;
constexpr std::uint16_t NotificationTypeField = 0, PayloadField = 1, NotificationNetworkField = 2;
// Notifications of this type reach the device through a service host, the others through Explorer.
constexpr std::uint64_t ServiceHostNotification = 128;

// The Settings app, which the application always hides.
constexpr std::wstring_view SettingsFamily = L"windows.immersivecontrolpanel_cw5n1h2txyewy";
// The app list properties the application selects and identifies immersive apps with:
// PKEY_AppUserModel_HostEnvironment, PKEY_AppUserModel_ParentID and
// PKEY_AppUserModel_PackageFamilyName.
constexpr GUID AppUserModelProperties{0x9f4c2855, 0x9f79, 0x4b39, {0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3}};
constexpr PROPERTYKEY HostEnvironmentKey{AppUserModelProperties, 14};
constexpr PROPERTYKEY ParentIdKey{AppUserModelProperties, 19};
constexpr PROPERTYKEY PackageFamilyNameKey{AppUserModelProperties, 17};
// The host environments of immersive apps.
constexpr ULONG ImmersiveHost = 1, ImmersiveWebHost = 2;
// The one desktop program that the application shows by default once it has CPU or network usage.
constexpr std::wstring_view ShownProgram = L"Microsoft Edge";

std::uint64_t NowUtc()
{
    FILETIME Now{};
    GetSystemTimeAsFileTime(&Now);
    return (static_cast<std::uint64_t>(Now.dwHighDateTime) << 32) | Now.dwLowDateTime;
}

void Check(HRESULT Result, const char* Operation)
{
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), Operation);
}

bool EqualText(std::wstring_view A, std::wstring_view B)
{
    return CompareStringOrdinal(A.data(), static_cast<int>(A.size()), B.data(), static_cast<int>(B.size()), TRUE) ==
           CSTR_EQUAL;
}

std::wstring Lowercase(std::wstring Text)
{
    CharLowerBuffW(Text.data(), static_cast<DWORD>(Text.size()));
    return Text;
}

std::uint64_t KeyOf(const std::wstring& Text)
{
    return std::hash<std::wstring>{}(Lowercase(Text));
}

std::vector<std::byte> WellKnownSid(WELL_KNOWN_SID_TYPE Type)
{
    std::vector<std::byte> Sid(SECURITY_MAX_SID_SIZE);
    DWORD Size = static_cast<DWORD>(Sid.size());
    if (!CreateWellKnownSid(Type, nullptr, Sid.data(), &Size)) ThrowLastError("CreateWellKnownSid");
    Sid.resize(Size);
    return Sid;
}

std::vector<std::byte> CurrentUserSid()
{
    HANDLE Token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token)) ThrowLastError("OpenProcessToken");
    const TUniqueHandle Owned(Token);
    std::vector<std::byte> User(sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE);
    DWORD Size = 0;
    if (!GetTokenInformation(Token, TokenUser, User.data(), static_cast<DWORD>(User.size()), &Size))
        ThrowLastError("GetTokenInformation");
    const auto Sid = static_cast<const std::byte*>(reinterpret_cast<const TOKEN_USER*>(User.data())->User.Sid);
    return {Sid, Sid + GetLengthSid(reinterpret_cast<const TOKEN_USER*>(User.data())->User.Sid)};
}

// The program of a service's command line: the quoted path, or the text up to .exe.
std::wstring ProgramOf(std::wstring_view CommandLine)
{
    std::wstring_view Program;
    if (CommandLine.starts_with(L'"')) {
        Program = CommandLine.substr(1, CommandLine.find(L'"', 1) - 1);
    } else {
        const auto Lower = Lowercase(std::wstring(CommandLine));
        const auto Extension = Lower.find(L".exe");
        Program = CommandLine.substr(0, Extension == std::wstring::npos ? CommandLine.find(L' ') : Extension + 4);
    }
    std::wstring Expanded(MAX_PATH, L'\0');
    const auto Length = ExpandEnvironmentStringsW(std::wstring(Program).c_str(), Expanded.data(),
                                                  static_cast<DWORD>(Expanded.size()));
    Expanded.resize(Length == 0 || Length > Expanded.size() ? 0 : Length - 1);
    return Expanded;
}

} // namespace

std::uint64_t AppHistoryBegin(std::optional<std::uint64_t> Stored)
{
    const auto Now = NowUtc();
    std::uint64_t Begin = 0;
    if (Stored) {
        Begin = *Stored;
    } else {
        DWORD InstallDate = 0, Size = sizeof(InstallDate);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"InstallDate",
                         RRF_RT_REG_DWORD, nullptr, &InstallDate, &Size) == ERROR_SUCCESS)
            Begin = (InstallDate + UnixEpochSeconds) * TicksPerSecond;
    }
    if (Begin > Now || Now - Begin >= HistoryDays * TicksPerDay) Begin = Now - HistoryDays * TicksPerDay;
    return Begin;
}

TAppHistoryCollector::TAppHistoryCollector(const Srum::TLibrary& Library, bool Administrator, std::uint64_t Begin,
                                           double MaximumMegahertz)
    : MaximumMegahertz_(MaximumMegahertz),
      UserSid_(CurrentUserSid()),
      ServiceSids_{WellKnownSid(WinLocalSystemSid), WellKnownSid(WinNtAuthoritySid),
                   WellKnownSid(WinNetworkServiceSid), WellKnownSid(WinLocalServiceSid), WellKnownSid(WinServiceSid)},
      ServiceManager_(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)),
      Begin_(Begin),
      Sinks_{{TSink(*this, Srum::TProvider::Network), TSink(*this, Srum::TProvider::Cpu),
              TSink(*this, Srum::TProvider::Notifications)}}
{
    if (!ServiceManager_) ThrowLastError("OpenSCManager");
    for (wchar_t Letter = L'A'; Letter <= L'Z'; ++Letter) {
        const wchar_t Drive[] = {Letter, L':', L'\0'};
        std::array<wchar_t, MAX_PATH> Device{};
        if (QueryDosDeviceW(Drive, Device.data(), static_cast<DWORD>(Device.size())))
            Devices_.emplace_back(Drive, Device.data());
    }
    ListPackages();
    // The application starts with any provider that accepts the registration, so a provider the
    // service refuses leaves its columns at zero.
    const auto Start = FILETIME{static_cast<DWORD>(Begin), static_cast<DWORD>(Begin >> 32)};
    const DWORD Flags = Srum::AsynchronousStart | (Administrator ? Srum::AllUsersScope : Srum::CallerScope);
    for (std::size_t Index = 0; Index < Sinks_.size(); ++Index) {
        try {
            Subscriptions_[Index].emplace(Library, static_cast<Srum::TProvider>(Index), Start, Flags, Sinks_[Index]);
        } catch (const std::system_error& Error) {
            // After a shortage the caller starts the collection again.
            if (IsResourceShortage(Error.code())) throw;
        }
    }
}

std::uint64_t TAppHistoryCollector::Begin() const
{
    const std::lock_guard Lock(Mutex_);
    return Begin_;
}

std::uint64_t TAppHistoryCollector::Clear()
{
    const std::lock_guard Lock(Mutex_);
    Begin_ = NowUtc();
    Usage_.clear();
    ExplorerCorrection_ = {};
    ServiceHostCorrection_ = {};
    ++Generation_;
    return Begin_;
}

// The application accepts the usage of the user, of the system's service accounts and of the
// Desktop Window Manager, which runs under an account of its own.
bool TAppHistoryCollector::Accepts(const Srum::TRecord& Record) const
{
    if (!Record.Sid || !Record.Identity) return false;
    if (EqualSid(Record.Sid, const_cast<std::byte*>(UserSid_.data()))) return true;
    for (const auto& Sid : ServiceSids_)
        if (EqualSid(Record.Sid, const_cast<std::byte*>(Sid.data()))) return true;
    const std::wstring_view Identity(Record.Identity);
    return Record.IdentityType == 0 && Identity.size() >= 8 && EqualText(Identity.substr(Identity.size() - 8), L"\\dwm.exe");
}

// Usage there is no memory to record is left out.
void TAppHistoryCollector::Receive(Srum::TProvider Provider, const Srum::TRecordSet& Records) noexcept
{
    const std::lock_guard Lock(Mutex_);
    ++Generation_;
    TryWithResources([&] { Add(Provider, Records); });
}

void TAppHistoryCollector::Add(Srum::TProvider Provider, const Srum::TRecordSet& Records)
{
    for (std::uint32_t Index = 0; Index < Records.RecordCount; ++Index) {
        const auto& Record = Records.Records[Index];
        if (!Accepts(Record)) continue;
        const auto Field = [&](std::uint16_t Id) { return Srum::Number(Record, Id).value_or(0); };
        if (Provider == Srum::TProvider::Notifications) {
            const auto Type = Field(NotificationTypeField);
            if (Type != 1 && Type != 2 && Type != 3 && Type != ServiceHostNotification) continue;
        }
        auto& Usage = Usage_[static_cast<wchar_t>(L'0' + Record.IdentityType) + std::wstring(Record.Identity)];
        switch (Provider) {
        case Srum::TProvider::Network: {
            const auto Sent = Field(BytesSentField), Received = Field(BytesReceivedField);
            Usage.Network += Sent + Received;
            (Field(NetworkProfileField) & 1 ? Usage.Metered : Usage.NonMetered) += Sent + Received;
            Usage.Uploads += Sent;
            Usage.Downloads += Received;
            break;
        }
        case Srum::TProvider::Cpu:
            Usage.Cycles += Field(ForegroundCyclesField) + Field(BackgroundCyclesField);
            break;
        case Srum::TProvider::Notifications: {
            const auto Payload = Field(PayloadField);
            const bool Metered = Field(NotificationNetworkField) == 1;
            Usage.TileUpdates += Payload;
            Usage.Downloads += Payload;
            Usage.Network += Payload;
            (Metered ? Usage.Metered : Usage.NonMetered) += Payload;
            auto& Correction =
                Field(NotificationTypeField) == ServiceHostNotification ? ServiceHostCorrection_ : ExplorerCorrection_;
            Correction.Bytes += Payload;
            (Metered ? Correction.Metered : Correction.NonMetered) += Payload;
            break;
        }
        }
    }
}

TSharedRows<TAppHistoryRow> TAppHistoryCollector::Collect()
{
    std::unordered_map<std::wstring, TUsage> Usage;
    TCorrection Explorer, ServiceHost;
    std::uint64_t Generation = 0;
    {
        const std::lock_guard Lock(Mutex_);
        if (Generation_ == LatestGeneration_) return Latest_;
        Generation = Generation_;
        Usage = Usage_;
        Explorer = ExplorerCorrection_;
        ServiceHost = ServiceHostCorrection_;
    }
    std::vector<TAppHistoryRow> Rows;
    std::vector<std::uint64_t> Cycles;
    std::vector<const TApp*> RowApps;
    std::unordered_map<std::uint64_t, std::size_t> RowOfKey;
    const auto RowOf = [&](const TApp& App) -> std::size_t {
        const auto [Entry, Added] = RowOfKey.emplace(App.Key, Rows.size());
        if (Added) {
            Rows.push_back({App.Key, App.Name, App.Kind, App.Target, App.Logo, App.Hidden});
            Cycles.push_back(0);
            RowApps.push_back(&App);
        }
        return Entry->second;
    };
    for (const auto& Package : Packages_) RowOf(Resolve(L'2' + Package.FullName));
    for (const auto& [Identity, Used] : Usage) {
        const auto Index = RowOf(Resolve(Identity));
        auto& Row = Rows[Index];
        Cycles[Index] += Used.Cycles;
        Row.NetworkBytes += Used.Network;
        Row.MeteredNetworkBytes += Used.Metered;
        Row.NonMeteredNetworkBytes += Used.NonMetered;
        Row.TileUpdateBytes += Used.TileUpdates;
        Row.DownloadBytes += Used.Downloads;
        Row.UploadBytes += Used.Uploads;
    }
    const auto Subtract = [](std::uint64_t& Value, std::uint64_t Amount) { Value -= std::min(Value, Amount); };
    for (std::size_t Index = 0; Index < Rows.size(); ++Index) {
        auto& Row = Rows[Index];
        const auto& FileName = RowApps[Index]->FileName;
        const TCorrection* Correction = FileName == L"explorer.exe" ? &Explorer
                                        : FileName == L"svchost.exe" ? &ServiceHost
                                                                     : nullptr;
        if (Correction) {
            Subtract(Row.NetworkBytes, Correction->Bytes);
            Subtract(Row.DownloadBytes, Correction->Bytes);
            Subtract(Row.MeteredNetworkBytes, Correction->Metered);
            Subtract(Row.NonMeteredNetworkBytes, Correction->NonMetered);
        }
        Row.CpuSeconds = static_cast<double>(Cycles[Index]) / (MaximumMegahertz_ * 1e6);
        if (Row.Hidden && Row.Name == ShownProgram && (Cycles[Index] > 0 || Row.NetworkBytes > 0)) Row.Hidden = false;
    }
    std::ranges::sort(Rows, {}, &TAppHistoryRow::Key);
    Latest_ = ShareRows(Latest_, std::move(Rows));
    LatestGeneration_ = Generation;
    return Latest_;
}

const TAppHistoryCollector::TApp& TAppHistoryCollector::Resolve(const std::wstring& Identity)
{
    if (const auto Known = Apps_.find(Identity); Known != Apps_.end()) return Known->second;
    const std::wstring_view Name = std::wstring_view(Identity).substr(1);
    // An identity whose program cannot be found keeps its name and is hidden.
    const auto UnknownProgram = [&] {
        return TApp{KeyOf(Identity), std::wstring(Name), TAppHistoryKind::Program, {}, {}, {}, true};
    };
    TApp App;
    switch (Identity.front()) {
    case L'0': {
        // Service hosts carry their service in brackets after the path.
        const auto Path = DrivePath(Name.substr(0, Name.find(L" [")));
        App = Path.empty() ? UnknownProgram() : ResolveProgram(Path);
        break;
    }
    case L'1': {
        const auto Path = ServiceImage(Name);
        App = Path.empty() ? UnknownProgram() : ResolveProgram(Path);
        break;
    }
    default: App = ResolvePackage(Name); break;
    }
    return Apps_.emplace(Identity, std::move(App)).first->second;
}

// A desktop program shows its file description, as on the Processes page.
TAppHistoryCollector::TApp TAppHistoryCollector::ResolveProgram(std::wstring Path)
{
    auto FileName = std::filesystem::path(Path).filename().wstring();
    auto Description = ReadVersionText(Path).Description;
    return {KeyOf(Path), Description.empty() ? FileName : std::move(Description), TAppHistoryKind::Program, Path, {},
            Lowercase(FileName), true};
}

// A package's usage goes to the row of its package family, whichever app the identity names
// after its '!'. Packages that are no longer installed are hidden.
TAppHistoryCollector::TApp TAppHistoryCollector::ResolvePackage(std::wstring_view Package) const
{
    const std::wstring FullName(Package.substr(0, Package.find(L'!')));
    std::array<wchar_t, PACKAGE_FAMILY_NAME_MAX_LENGTH + 1> Family{};
    UINT32 Length = static_cast<UINT32>(Family.size());
    const std::wstring FamilyName =
        PackageFamilyNameFromFullName(FullName.c_str(), &Length, Family.data()) == ERROR_SUCCESS ? Family.data()
                                                                                                 : FullName;
    const auto Installed = std::ranges::find_if(
        Packages_, [&](const TPackage& Candidate) { return EqualText(Candidate.Family, FamilyName); });
    if (Installed != Packages_.end()) return PackageRow(*Installed);
    return {KeyOf(FamilyName), FullName.substr(0, FullName.find(L'_')), TAppHistoryKind::Program, {}, {}, {}, true};
}

TAppHistoryCollector::TApp TAppHistoryCollector::PackageRow(const TPackage& Package) const
{
    const auto Kind = Package.UserModelId.empty() ? TAppHistoryKind::Package : TAppHistoryKind::App;
    return {KeyOf(Package.Family), Package.Name, Kind, Package.UserModelId, Package.Logo, {},
            EqualText(Package.Family, SettingsFamily)};
}

std::wstring TAppHistoryCollector::DrivePath(std::wstring_view DevicePath) const
{
    for (const auto& [Drive, Device] : Devices_) {
        if (DevicePath.size() > Device.size() && DevicePath[Device.size()] == L'\\' &&
            EqualText(DevicePath.substr(0, Device.size()), Device))
            return Drive + std::wstring(DevicePath.substr(Device.size()));
    }
    return {};
}

std::wstring TAppHistoryCollector::ServiceImage(std::wstring_view Service) const
{
    const auto Config = ReadServiceConfig(ServiceManager_.get(), std::wstring(Service).c_str());
    if (Config.empty()) return {};
    const auto* CommandLine = reinterpret_cast<const QUERY_SERVICE_CONFIGW*>(Config.data())->lpBinaryPathName;
    return CommandLine ? ProgramOf(CommandLine) : std::wstring();
}

// The packages of the immersive apps in the Start menu's app list: entries hosted as immersive
// apps that belong to no other entry, grouped by package.
void TAppHistoryCollector::ListPackages()
{
    ComPtr<IShellItem> Folder;
    Check(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&Folder)),
          "SHGetKnownFolderItem");
    ComPtr<IEnumShellItems> Items;
    Check(Folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&Items)), "BindToHandler");
    ComPtr<IShellItem> Item;
    for (;;) {
        const auto Next = Items->Next(1, &Item, nullptr);
        ThrowIfShortage(Next, "IEnumShellItems::Next");
        if (Next != S_OK) break;
        ComPtr<IShellItem2> Properties;
        ComPtr<IPropertyStore> Store;
        if (FAILED(Item.As(&Properties))) continue;
        ThrowIfShortage(Properties->GetPropertyStore(GPS_DEFAULT, IID_PPV_ARGS(&Store)), "GetPropertyStore");
        if (!Store) continue;
        PROPVARIANT Value{};
        ULONG Host = 0;
        const bool Hosted = SUCCEEDED(Store->GetValue(HostEnvironmentKey, &Value)) &&
                            SUCCEEDED(PropVariantToUInt32(Value, &Host)) && (Host == ImmersiveHost || Host == ImmersiveWebHost);
        PropVariantClear(&Value);
        if (!Hosted || TextProperty(*Store.Get(), ParentIdKey)) continue;
        const auto UserModelId = TextProperty(*Store.Get(), PKEY_AppUserModel_ID);
        const auto Family = TextProperty(*Store.Get(), PackageFamilyNameKey);
        const auto FullName = TextProperty(*Store.Get(), PackageFullNameKey);
        if (!UserModelId || !Family || !FullName) continue;
        auto Tile = ReadAppTile(*Store.Get(), FullName->c_str());
        const auto Package = std::ranges::find(Packages_, *FullName, &TPackage::FullName);
        if (Package == Packages_.end()) {
            Packages_.push_back({*Family, *FullName, std::move(Tile.Name), std::move(Tile.Logo), *UserModelId});
            continue;
        }
        // The application links each further app in front of the package's apps and falls back to
        // the icon of the app in front.
        Package->Logo = std::move(Tile.Logo);
        Package->UserModelId.clear();
    }
    // A package of several apps takes the name of its app container and the logo of its manifest.
    // The application drops a package whose name it cannot read.
    for (auto Package = Packages_.begin(); Package != Packages_.end();) {
        if (!Package->UserModelId.empty()) {
            ++Package;
            continue;
        }
        auto Name = PackageDisplayName(Package->FullName.c_str());
        if (!Name) {
            Package = Packages_.erase(Package);
            continue;
        }
        Package->Name = std::move(*Name);
        if (auto Logo = PackageLogoPath(Package->FullName.c_str()); !Logo.empty()) Package->Logo = {{}, std::move(Logo)};
        ++Package;
    }
}

} // namespace TaskMambler
