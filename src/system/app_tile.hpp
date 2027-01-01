#pragma once
#include "model/snapshot.hpp"
#include <windows.h>
#include <propsys.h>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace TaskMambler {

// The Shell's Start menu cache (CLSID_StartMenuCacheAndAppResolver), which the application asks
// for the tile properties of a packaged app. Task Mambler calls only GetItem.
MIDL_INTERFACE("02c5ccf3-805f-4654-a7b7-340a74335365")
IStartMenuAppItems : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE EnumItems(DWORD Flags, REFIID Riid, void** Items) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetItem(DWORD Flags, PCWSTR AppUserModelId, REFIID Riid, void** Item) = 0;
};

// CLSID_StartMenuCacheAndAppResolver, the class the application creates for IStartMenuAppItems.
inline constexpr CLSID StartMenuCacheClass{0x660b90c8, 0x73a9, 0x4b58, {0x8c, 0xae, 0x35, 0x5b, 0x7f, 0x55, 0x34, 0x1b}};

// PKEY_AppUserModel_PackageFullName, the full name of the package an app list entry belongs to.
inline constexpr PROPERTYKEY PackageFullNameKey{{0x9f4c2855, 0x9f79, 0x4b39, {0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3}},
                                                21};

// A text property of a Shell property store, or nothing when the store has no value for it.
std::optional<std::wstring> TextProperty(IPropertyStore& Store, const PROPERTYKEY& Key);

// A packaged app's tile from the app's property store in the Start menu's app list.
struct TAppTile {
    // The tile's long display name, else the item's display name. Empty when the store
    // names neither.
    std::wstring Name;
    // The small logo. Empty when the tile has none.
    TLogo Logo;
};
TAppTile ReadAppTile(IPropertyStore& Store, const wchar_t* PackageFullName);

// The display name that the system's app container registration holds for a package, such as
// ms-resource:PkgDisplayName when it holds a resource reference, which the application shows as
// it is. Nothing when the registration has none.
std::optional<std::wstring> PackageDisplayName(const wchar_t* PackageFullName);

// The logo file that a package's manifest names (Properties/Logo) in the package's folder, taken
// literally. The manifest is streamed only up to the logo, because Windows' AppX manifest reader
// parses and validates the whole document and keeps about 12 MB of caches for the rest of the
// process. Empty when the manifest cannot be read or the file does not exist. The caller can then
// use the first app's icon.
std::wstring PackageLogoPath(const wchar_t* PackageFullName);

// The small logo that a package's manifest declares for one of its apps
// (VisualElements/Square44x44Logo). This also covers apps omitted from the Start menu. Empty when
// the manifest declares no such app or logo.
TLogo AppLogo(const wchar_t* PackageFullName, std::wstring_view ApplicationId);

// The file Windows draws for a logo of a size without its plate, as on the taskbar, which the
// application draws on its rows. The package's resources choose it, for the user's scale,
// language and contrast, the target size, the color mode's theme and the unplated form of the
// color mode: altform-unplated for dark and altform-lightunplated for light, which falls back to
// altform-unplated as Windows' own lookup does. Packages without such files get the logo they
// designed for their tile color. When the package has no resources for the logo, as packages
// without a resource index, the file in the package's folder as the logo names it. Empty when the
// package is not installed. The calling thread must be in a COM apartment.
std::wstring LogoFile(const TLogo& Logo, int Size, bool Dark);

} // namespace TaskMambler
