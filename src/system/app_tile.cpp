#include "system/app_tile.hpp"
#include "system/handles.hpp"
#include <appmodel.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string_view>
#include <vector>

namespace TaskMambler {
namespace {

// PKEY_Tile_LongDisplayName, PKEY_ItemNameDisplay and PKEY_Tile_SmallLogoPath.
constexpr GUID TileProperties{0x86d40b4d, 0x9069, 0x443c, {0x81, 0x9a, 0x2a, 0x54, 0x09, 0x0d, 0xcc, 0xec}};
constexpr PROPERTYKEY TileLongDisplayName{TileProperties, 11};
constexpr PROPERTYKEY ItemNameDisplay{{0xb725f130, 0x47ef, 0x101a, {0xa5, 0xf1, 0x02, 0x60, 0x8c, 0x9e, 0xeb, 0xac}}, 10};
constexpr PROPERTYKEY TileSmallLogoPath{TileProperties, 2};

// The Modern Resource Technology's COM resource manager (CLSID_MrtResourceManager in
// mrmcorer.dll), with which the application resolves logos for a context of its own. Windows' SDK
// does not declare these interfaces. The method order is that of mrmcorer.dll's vtables. Task
// Mambler calls only the methods named here, so later ones are left out.
MIDL_INTERFACE("e3c22b30-8502-4b2f-9133-559674587e51")
IMrtResourceContext : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetLanguage(PWSTR* Language) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetHomeRegion(PWSTR* Region) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLayoutDirection(int* Direction) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTargetSize(WORD* Size) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetScale(int* Scale) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetContrast(int* Contrast) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAlternateForm(PWSTR* Form) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQualifierValue(PCWSTR Qualifier, PWSTR* Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLanguage(PCWSTR Language) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetHomeRegion(PCWSTR Region) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLayoutDirection(int Direction) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetTargetSize(WORD Size) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetScale(int Scale) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetContrast(int Contrast) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAlternateForm(PCWSTR Form) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetQualifierValue(PCWSTR Qualifier, PCWSTR Value) = 0;
};

MIDL_INTERFACE("6e21e72b-b9b0-42ae-a686-983cf784edcd")
IMrtResourceMap : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetUri(PWSTR* Uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSubtree(PCWSTR Name, REFIID Riid, void** Subtree) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetString(PCWSTR Name, PWSTR* Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStringForContext(IMrtResourceContext* Context, PCWSTR Name, PWSTR* Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFilePath(PCWSTR Name, PWSTR* Path) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFilePathForContext(IMrtResourceContext* Context, PCWSTR Name, PWSTR* Path) = 0;
};

MIDL_INTERFACE("130a2f65-2be7-4309-9a58-a9052ff2b61c")
IMrtResourceManager : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Initialize() = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeForCurrentApplication() = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeForPackage(PCWSTR PackageFullName) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeForFile(PCWSTR File) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMainResourceMap(REFIID Riid, void** Map) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResourceMap(PCWSTR Name, REFIID Riid, void** Map) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDefaultContext(REFIID Riid, void** Context) = 0;
};

constexpr CLSID MrtResourceManagerClass{0xdbce7e40, 0x7345, 0x439d, {0xb1, 0x2c, 0x11, 0x4a, 0x11, 0x81, 0x9a, 0x09}};

// The folder a package is installed in. Empty when the package is unknown.
std::filesystem::path PackageFolder(const wchar_t* PackageFullName)
{
    UINT32 Length = 0;
    GetPackagePathByFullName(PackageFullName, &Length, nullptr);
    std::vector<wchar_t> Folder(Length);
    if (Length == 0 || GetPackagePathByFullName(PackageFullName, &Length, Folder.data()) != ERROR_SUCCESS) return {};
    return Folder.data();
}

// A logo as a package's tile or manifest names it. A file:// URL names the file itself, any
// other name is relative to the package, also as an ms-appx:/// URL.
TLogo PackageLogo(const wchar_t* PackageFullName, std::wstring_view Logo)
{
    constexpr std::wstring_view FileUrl = L"file://", AppUrl = L"ms-appx:///";
    if (Logo.starts_with(FileUrl)) return {{}, std::wstring(Logo.substr(FileUrl.size()))};
    if (Logo.starts_with(AppUrl)) Logo.remove_prefix(AppUrl.size());
    TLogo Result{PackageFullName, std::wstring(Logo)};
    std::ranges::replace(Result.Name, L'\\', L'/');
    return Result;
}

// A streaming reader over the manifest in a package's folder. Null when the manifest cannot
// be opened.
Microsoft::WRL::ComPtr<IXmlReader> OpenManifest(const std::filesystem::path& Folder)
{
    Microsoft::WRL::ComPtr<IStream> Manifest;
    Microsoft::WRL::ComPtr<IXmlReader> Reader;
    if (Folder.empty() ||
        FAILED(SHCreateStreamOnFileEx((Folder / L"AppXManifest.xml").c_str(), STGM_READ | STGM_SHARE_DENY_WRITE,
                                      FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &Manifest)) ||
        FAILED(CreateXmlReader(IID_PPV_ARGS(&Reader), nullptr)) || FAILED(Reader->SetInput(Manifest.Get())))
        return nullptr;
    return Reader;
}

// The value of an unprefixed attribute of the element the reader is on, or empty when the
// element has none. The reader stays on the element.
std::wstring AttributeValue(IXmlReader& Reader, const wchar_t* Name)
{
    std::wstring Result;
    const wchar_t* Value = nullptr;
    if (Reader.MoveToAttributeByName(Name, nullptr) == S_OK && SUCCEEDED(Reader.GetValue(&Value, nullptr)))
        Result = Value;
    Reader.MoveToElement();
    return Result;
}

// The functions that read a package's app container registration. AppXGetPackageSid and
// AppXFreeMemory are exported by kernelbase, LookupAppContainerDisplayName by userenv's
// ordinal 211 only. Loaded once and kept for the process's lifetime.
struct TAppContainerFunctions {
    using TGetPackageSid = HRESULT(WINAPI*)(PCWSTR, PSID*);
    using TFreeMemory = void(WINAPI*)(void*);
    using TLookupDisplayName = HRESULT(WINAPI*)(PSID, PWSTR*);
    TGetPackageSid GetPackageSid;
    TFreeMemory FreeMemory;
    TLookupDisplayName LookupDisplayName;
};

template <typename TFunction>
TFunction ModuleFunction(HMODULE Module, LPCSTR Export, const char* Name)
{
    const auto Function = reinterpret_cast<TFunction>(GetProcAddress(Module, Export));
    if (!Function) ThrowLastError(Name);
    return Function;
}

const TAppContainerFunctions& AppContainerFunctions()
{
    static const TAppContainerFunctions Functions = [] {
        const auto KernelBase = GetModuleHandleW(L"kernelbase.dll");
        const auto UserEnvironment = LoadLibraryExW(L"userenv.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!UserEnvironment) ThrowLastError("userenv.dll");
        return TAppContainerFunctions{
            ModuleFunction<TAppContainerFunctions::TGetPackageSid>(KernelBase, "AppXGetPackageSid", "AppXGetPackageSid"),
            ModuleFunction<TAppContainerFunctions::TFreeMemory>(KernelBase, "AppXFreeMemory", "AppXFreeMemory"),
            ModuleFunction<TAppContainerFunctions::TLookupDisplayName>(UserEnvironment, MAKEINTRESOURCEA(211),
                                                                       "LookupAppContainerDisplayName")};
    }();
    return Functions;
}

} // namespace

std::optional<std::wstring> TextProperty(IPropertyStore& Store, const PROPERTYKEY& Key)
{
    PROPVARIANT Value{};
    wchar_t* Text = nullptr;
    const bool Found =
        SUCCEEDED(Store.GetValue(Key, &Value)) && Value.vt != VT_EMPTY && SUCCEEDED(PropVariantToStringAlloc(Value, &Text));
    PropVariantClear(&Value);
    if (!Found) return std::nullopt;
    std::wstring Result(Text);
    CoTaskMemFree(Text);
    return Result;
}

TAppTile ReadAppTile(IPropertyStore& Store, const wchar_t* PackageFullName)
{
    TAppTile Tile{};
    auto Name = TextProperty(Store, TileLongDisplayName);
    if (!Name) Name = TextProperty(Store, ItemNameDisplay);
    Tile.Name = Name.value_or(std::wstring{});
    const auto Logo = TextProperty(Store, TileSmallLogoPath);
    if (Logo) Tile.Logo = PackageLogo(PackageFullName, *Logo);
    return Tile;
}

std::optional<std::wstring> PackageDisplayName(const wchar_t* PackageFullName)
{
    const auto& Functions = AppContainerFunctions();
    PSID Sid = nullptr;
    if (FAILED(Functions.GetPackageSid(PackageFullName, &Sid))) return std::nullopt;
    PWSTR DisplayName = nullptr;
    std::optional<std::wstring> Name;
    if (SUCCEEDED(Functions.LookupDisplayName(Sid, &DisplayName)) && DisplayName) {
        Name = DisplayName;
        HeapFree(GetProcessHeap(), 0, DisplayName);
    }
    Functions.FreeMemory(Sid);
    return Name;
}

std::wstring PackageLogoPath(const wchar_t* PackageFullName)
{
    const auto Folder = PackageFolder(PackageFullName);
    const auto Reader = OpenManifest(Folder);
    if (!Reader) return {};
    // Logo is a child of Properties, which is a child of the root element Package.
    bool InProperties = false;
    XmlNodeType Node = XmlNodeType_None;
    while (Reader->Read(&Node) == S_OK) {
        if (Node != XmlNodeType_Element) continue;
        UINT Depth = 0;
        const wchar_t* Name = nullptr;
        Reader->GetDepth(&Depth);
        Reader->GetLocalName(&Name, nullptr);
        if (Depth == 1) InProperties = std::wstring_view(Name) == L"Properties";
        if (Depth != 2 || !InProperties || std::wstring_view(Name) != L"Logo") continue;
        const wchar_t* Logo = nullptr;
        if (Reader->Read(&Node) != S_OK || Node != XmlNodeType_Text || FAILED(Reader->GetValue(&Logo, nullptr)))
            return {};
        auto Path = Folder / Logo;
        std::error_code Error;
        return std::filesystem::is_regular_file(Path, Error) ? Path.wstring() : std::wstring();
    }
    return {};
}

TLogo AppLogo(const wchar_t* PackageFullName, std::wstring_view ApplicationId)
{
    const auto Reader = OpenManifest(PackageFolder(PackageFullName));
    if (!Reader) return {};
    // VisualElements is a child of Application, which is a child of Applications under the
    // root element Package. Windows 8.1 manifests name the logo Square30x30Logo, Windows 8
    // manifests SmallLogo.
    bool InApplication = false;
    XmlNodeType Node = XmlNodeType_None;
    while (Reader->Read(&Node) == S_OK) {
        if (Node != XmlNodeType_Element) continue;
        UINT Depth = 0;
        const wchar_t* Name = nullptr;
        Reader->GetDepth(&Depth);
        Reader->GetLocalName(&Name, nullptr);
        const std::wstring_view Element(Name);
        if (Depth == 2)
            InApplication = Element == L"Application" && AttributeValue(*Reader.Get(), L"Id") == ApplicationId;
        if (Depth != 3 || !InApplication || Element != L"VisualElements") continue;
        for (const auto* Attribute : {L"Square44x44Logo", L"Square30x30Logo", L"SmallLogo"})
            if (const auto Logo = AttributeValue(*Reader.Get(), Attribute); !Logo.empty())
                return PackageLogo(PackageFullName, Logo);
        return {};
    }
    return {};
}

std::wstring LogoFile(const TLogo& Logo, int Size, bool Dark)
{
    using Microsoft::WRL::ComPtr;
    if (Logo.Package.empty()) return Logo.Name;
    const auto Reference = L"ms-resource:///Files/" + Logo.Name;
    ComPtr<IMrtResourceManager> Manager;
    ComPtr<IMrtResourceMap> Map;
    ComPtr<IMrtResourceContext> Context;
    const bool Resources =
        SUCCEEDED(CoCreateInstance(MrtResourceManagerClass, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Manager))) &&
        SUCCEEDED(Manager->InitializeForPackage(Logo.Package.c_str())) &&
        SUCCEEDED(Manager->GetMainResourceMap(IID_PPV_ARGS(&Map))) &&
        SUCCEEDED(Manager->GetDefaultContext(IID_PPV_ARGS(&Context))) &&
        SUCCEEDED(Context->SetTargetSize(static_cast<WORD>(Size))) &&
        SUCCEEDED(Context->SetQualifierValue(L"Theme", Dark ? L"dark" : L"light"));
    // The file of the logo in an alternate form. Empty when the resources have no file for it.
    const auto Resolve = [&](const wchar_t* Form) {
        std::wstring File;
        PWSTR Path = nullptr;
        if (SUCCEEDED(Context->SetQualifierValue(L"AlternateForm", Form)) &&
            SUCCEEDED(Map->GetFilePathForContext(Context.Get(), Reference.c_str(), &Path))) {
            File = Path;
            CoTaskMemFree(Path);
        }
        return File;
    };
    if (Resources) {
        if (!Dark) {
            // The resources fall back to a file without the form, so a light logo counts
            // only when its path carries the form's qualifier.
            auto Light = Resolve(L"LIGHTUNPLATED");
            std::wstring Lower(Light);
            std::ranges::transform(Lower, Lower.begin(), [](wchar_t Letter) { return std::towlower(Letter); });
            if (Lower.find(L"lightunplated") != std::wstring::npos) return Light;
        }
        if (auto File = Resolve(L"UNPLATED"); !File.empty()) return File;
    }
    const auto Folder = PackageFolder(Logo.Package.c_str());
    return Folder.empty() ? std::wstring() : (Folder / Logo.Name).wstring();
}

} // namespace TaskMambler
