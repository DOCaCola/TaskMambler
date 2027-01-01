#pragma once
#include "controls/resource_table.hpp"
#include "model/snapshot.hpp"
#include <dcl/component.hpp>
#include <windows.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <wrl/client.h>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

namespace TaskMambler {

struct TIconDeleter {
    void operator()(HICON Icon) const noexcept { DestroyIcon(Icon); }
};
using TIcon = std::unique_ptr<std::remove_pointer_t<HICON>, TIconDeleter>;

struct TImageListDeleter {
    void operator()(HIMAGELIST List) const noexcept { ImageList_Destroy(List); }
};
using TImageList = std::unique_ptr<std::remove_pointer_t<HIMAGELIST>, TImageListDeleter>;

// Each page can retain a different snapshot, including while hidden.
enum class TIconPage { Processes, Users, Compact, Details, Startup, AppHistory };

// The icons of the Processes page's rows, resolved. A process shows the Shell's icon of its image
// file and a window the icon it announces. A process without one shows Windows' stock program
// icon and a window without one Task Mambler's default window icon. Service hosts always show the
// service host icon. A worker thread resolves the icons, starting with those of the first
// snapshot, while process rows show the stock program icon. It also asks the windows for their
// icons, so a busy window never holds up the UI thread. Once the worker has opened the Shell's
// image list and has no files left to resolve, a few new files, such as the new processes of a
// snapshot, are resolved at once on the UI thread, so their rows never show the stock program
// icon in between. Larger batches of files go to the worker. Windows are asked for their icon on
// every snapshot until three lookups in a row found none. A window's first icon is kept. A later
// one replaces it only when it looks different, which the application checks on one in five
// lookups. All icons are copied into an image list of their own, file icons from the Shell's
// image list of small icons as soon as they are resolved. The Shell discards and reuses entries
// of that list while the process runs, so an index into it is valid only right after the lookup.
// The list keeps no icon handles, which cost two or three GDI objects each. The worker hands its
// results to the UI thread through the dispatcher as they arrive, so their icon handles are
// released while no page applies snapshots, for example while the window is minimized. Changed
// runs after results that change what rows show. An icon that cannot be resolved because Windows
// ran short of resources is tried again until it can.
class TProcessIcons {
public:
    // Results are stored on the dispatcher's UI thread while the owner exists.
    TProcessIcons(Dcl::TUiDispatcher Dispatcher, Dcl::TComponentRef<Dcl::TComponent> Owner,
                  std::function<void()> Changed);
    ~TProcessIcons();

    // Takes over the worker's results, requests the icons of the snapshot's new image files
    // and looks up the icons of its windows. Forgets the icons of windows that are gone.
    void Update(TIconPage Page, const TSnapshot& Snapshot);
    // Takes over the worker's results and requests the icons of further files, for example
    // the programs of startup entries. Empty paths are unknown programs.
    void UpdateFiles(TIconPage Page, std::span<const std::wstring> Paths);
    // Takes over the worker's results and requests further tile logos, for example of the
    // apps on the App history page.
    void UpdateLogos(std::span<const TLogo> Logos);
    // Draws the tile logos again in the unplated form of the current color mode when it
    // changed.
    void UpdateColorMode();
    // Takes over the worker's results and requests the icons of every process's image
    // file, service hosts included, which the Details page shows.
    void UpdateImageFiles(const TSnapshot& Snapshot, std::span<const std::shared_ptr<const TProcessRow>> Exited);
    TListIcon ProcessIcon(const TProcessRow& Process) const;
    // The icon of an entry. The aggregated entry of a packaged app shows its tile's logo.
    // Other entries, and apps whose logo cannot be read, show the icon of their root process.
    TListIcon EntryIcon(const TProcessRow& Root, bool Aggregate) const;
    TListIcon WindowIcon(const TWindowRow& Window) const;
    // The icon of a service below its host process.
    TListIcon ServiceIcon() const { return Own(Service_); }
    // Details borrows this list and tracks the generation of each displayed slot.
    HIMAGELIST FileImages() const { return Own_.get(); }
    // The icon of a file passed to UpdateFiles.
    TListIcon FileIcon(const std::wstring& Path) const;
    // The icon of a logo passed to UpdateLogos or of a packaged app in a snapshot. An empty logo
    // or a logo that cannot be read shows Windows' stock program icon.
    TListIcon TileIcon(const TLogo& Logo) const;

private:
    struct TWindowRequest {
        std::uint64_t Key;
        HWND Window;
        // Whether the result carries a copy of the icon. Otherwise it only tells whether the
        // window announces one.
        bool Copy;
    };
    struct TLogoRequest {
        TLogo Logo;
        // Whether the logo is drawn for the dark color mode.
        bool Dark;
    };
    // An image file path, a window or a tile logo.
    using TRequest = std::variant<std::wstring, TWindowRequest, TLogoRequest>;
    // A picture has one reference for each resolved path, including results in transit.
    // The UI thread takes the icon into the list on first delivery.
    struct TPicture {
        TIcon Icon;
        int Slot = -1;
        std::size_t References = 1;
    };
    struct TPixelHash {
        std::size_t operator()(const std::vector<std::uint32_t>& Pixels) const noexcept;
    };
    using TPictures = std::unordered_map<std::vector<std::uint32_t>, TPicture, TPixelHash>;
    using TPictureEntry = TPictures::value_type;
    using TIdleFiles = std::list<const std::wstring*>;
    struct TFile {
        TPictureEntry* Picture = nullptr;
        unsigned Pages = 0;
        bool Used = false;
        bool Pending = true;
        // Only valid while no page uses this resolved file.
        TIdleFiles::iterator Idle;
        std::chrono::steady_clock::time_point UnusedSince;
    };
    struct TIconSurface;
    // Window and logo requests carry the icon directly. File results share a picture.
    struct TResult {
        TRequest Request;
        TIcon Icon;
        bool Found;
        TPictureEntry* Picture = nullptr;
    };
    struct TWindowIcon {
        int Slot;                // in the own image list, -1 while the window shows the default icon
        std::uint16_t Misses;    // lookups in a row that found no icon
        bool Pending;            // a lookup is queued on the worker
    };
    struct TLogoIcon {
        bool Pending;
        int Slot;                // in the own image list, -1 when the logo cannot be read
    };
    using TAreIconsEqual = BOOL(WINAPI*)(HICON, HICON);
    struct TLibraryDeleter {
        void operator()(HMODULE Module) const noexcept { FreeLibrary(Module); }
    };

    void UseFile(const std::wstring& Path, std::vector<TRequest>& Requests);
    void FinishFiles(TIconPage Page);
    void KeepIdle(const std::wstring& Path, TFile& File);
    void TrimFiles();
    void ReleasePicture(TPictureEntry& Entry);
    TPictureEntry* ResolvePicture(int Index);
    TResult Resolve(const TRequest& Request);
    // Queues requests on the worker and resolves a few files at once when it may.
    void Submit(std::vector<TRequest> Requests);
    void Work(std::stop_token Stop);
    void OpenShellImages();
    void ResolveNext(const std::stop_token& Stop, std::optional<TResult>& Result);
    // Stores the results the worker has delivered so far and returns whether rows show
    // other icons now.
    bool StoreResults();
    // Keeps a resolved icon and returns whether rows show another icon now.
    bool Store(TResult Result);
    bool StoreWindowResult(TWindowIcon& Entry, TResult Result);
    // Copies an icon into a free or new slot of the own image list and frees Slot, which
    // then holds the new slot, or -1 when the list could not take the icon.
    void MoveToNewSlot(int& Slot, HICON Icon);
    void ReleaseSlot(TWindowIcon& Entry);
    TListIcon Own(int Index) const { return {Own_.get(), Index, Generations_[static_cast<std::size_t>(Index)]}; }

    // Set by the worker before its first lookup. Only file lookups use it, on the worker
    // and, while the worker has no files to resolve, on the UI thread.
    Microsoft::WRL::ComPtr<IImageList> ShellImages_;
    std::unique_ptr<TIconSurface> Surface_;
    // File lookups are serialized, but the UI can retire a picture during a lookup.
    std::mutex PicturesMutex_;
    TPictures Pictures_;
    TImageList Own_;
    // DefaultProgram_ is Windows' stock program icon, the others are Task Mambler's own.
    int DefaultProgram_, DefaultWindow_, ServiceHost_, Service_;
    // A slot no row shows. A window's new icon passes through it before it is compared with
    // the window's slot, because the list converts every icon it stores.
    int Probe_;
    // Slots of the own image list that changed or gone icons left.
    std::vector<int> FreeSlots_;
    std::vector<std::uint64_t> Generations_;
    std::unique_ptr<std::remove_pointer_t<HMODULE>, TLibraryDeleter> ShellLightweight_;
    // The color mode the tile logos are drawn for.
    bool DarkLogos_;
    TAreIconsEqual AreIconsEqual_;
    std::minstd_rand Random_;
    // Includes pending lookups, negative results and recently unused paths.
    std::unordered_map<std::wstring, TFile> Files_;
    // Pointers to map keys survive rehashing. The oldest unused file is first.
    TIdleFiles Idle_;
    // Tile logos by package and name.
    std::map<TLogo, TLogoIcon> Logos_;
    // By window key.
    std::unordered_map<std::uint64_t, TWindowIcon> Windows_;
    Dcl::TUiDispatcher Dispatcher_;
    Dcl::TComponentRef<Dcl::TComponent> Owner_;
    std::function<void()> Changed_;
    // Shared with the worker.
    std::mutex Mutex_;
    std::condition_variable_any Wake_;
    std::deque<TRequest> Queue_;
    // The files and logos queued on the worker or being resolved there.
    std::size_t FilesQueued_ = 0;
    std::vector<TResult> Results_;
    std::exception_ptr Failure_;
    // Declared last, so it is joined before the members it uses are destroyed.
    std::jthread Worker_;
};

} // namespace TaskMambler
