#include "app/process_icons.hpp"
#include "app/com_apartment.hpp"
#include "app/resource_ids.h"
#include "system/app_tile.hpp"
#include "system/resource_shortage.hpp"
#include <dcl/windows_color_mode.hpp>
#include <shellapi.h>
#include <shlobj_core.h>
#include <wincodec.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace TaskMambler {
namespace {

// The index of a Shell item's icon in the system image list, for example of a packaged
// app as shell:AppsFolder\<user model ID>. -1 when the Shell has no such item.
int ShellItemIcon(const std::wstring& ParsingName)
{
    PIDLIST_ABSOLUTE Item = nullptr;
    if (FAILED(SHParseDisplayName(ParsingName.c_str(), nullptr, &Item, 0, nullptr))) return -1;
    SHFILEINFOW Info{};
    const auto Found = SHGetFileInfoW(reinterpret_cast<const wchar_t*>(Item), 0, &Info, sizeof(Info),
                                      SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    CoTaskMemFree(Item);
    return Found ? Info.iIcon : -1;
}

// The application stops asking a window for its icon after this many lookups in a row found none.
constexpr std::uint16_t WindowIconAttempts = 3;
// SHAreIconsEqual, which shlwapi.dll exports by ordinal only.
constexpr WORD AreIconsEqualOrdinal = 548;
// Room for the default icons and a typical number of programs and windows before the list
// grows, and the growth in steps that a page with many new programs takes a few of.
constexpr int InitialOwnIcons = 64, OwnIconGrowth = 32;
// The most file icons resolved on the UI thread at once. Each takes up to a few milliseconds.
constexpr std::size_t InlineRequestLimit = 4;
// Keep short-lived programs warm across restarts without retaining every path seen.
constexpr std::size_t IdleFileLimit = 128;
constexpr auto IdleFileLifetime = std::chrono::seconds(60);
// How long the worker waits after a shortage of resources before it tries again.
constexpr auto ShortageDelay = std::chrono::seconds(1);

void CheckShell(HRESULT Result, const char* What)
{
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), What);
}

// The application shows its service host icon for every svchost.exe.
bool IsServiceHost(const TProcessRow& Process)
{
    constexpr std::wstring_view ServiceHost = L"svchost.exe";
    return CompareStringOrdinal(Process.Text->ImageName.data(), static_cast<int>(Process.Text->ImageName.size()),
                                ServiceHost.data(), static_cast<int>(ServiceHost.size()), TRUE) == CSTR_EQUAL;
}

// The small icon a window announces through WM_GETICON, or else its class's small or large icon,
// in the order. The window keeps the icon.
HICON AnnouncedWindowIcon(HWND Window)
{
    HICON Icon = nullptr;
    for (const WPARAM Kind : {ICON_SMALL2, ICON_SMALL}) {
        DWORD_PTR Result = 0;
        if (!Icon && SendMessageTimeoutW(Window, WM_GETICON, Kind, 0, SMTO_BLOCK | SMTO_ABORTIFHUNG, 100, &Result))
            Icon = reinterpret_cast<HICON>(Result);
    }
    for (const int Index : {GCLP_HICONSM, GCLP_HICON})
        if (!Icon) Icon = reinterpret_cast<HICON>(GetClassLongPtrW(Window, Index));
    return Icon;
}

// A tile logo: the unplated file for the color mode scaled into a square of the small icon size
// with its own transparency. Null when the file cannot be read.
HICON LogoIcon(const TLogo& Logo, bool Dark)
{
    using Microsoft::WRL::ComPtr;
    const int Size = GetSystemMetrics(SM_CXSMICON);
    const auto File = LogoFile(Logo, Size, Dark);
    ComPtr<IWICImagingFactory> Factory;
    ComPtr<IWICBitmapDecoder> Decoder;
    ComPtr<IWICBitmapFrameDecode> Frame;
    ComPtr<IWICBitmapScaler> Scaler;
    ComPtr<IWICFormatConverter> Converter;
    std::vector<std::uint32_t> Pixels(static_cast<std::size_t>(Size) * Size);
    const auto Stride = static_cast<UINT>(Size * sizeof(std::uint32_t));
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Factory))) ||
        FAILED(Factory->CreateDecoderFromFilename(File.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                  &Decoder)) ||
        FAILED(Decoder->GetFrame(0, &Frame)) || FAILED(Factory->CreateBitmapScaler(&Scaler)) ||
        FAILED(Scaler->Initialize(Frame.Get(), Size, Size, WICBitmapInterpolationModeFant)) ||
        FAILED(Factory->CreateFormatConverter(&Converter)) ||
        FAILED(Converter->Initialize(Scaler.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)) ||
        FAILED(Converter->CopyPixels(nullptr, Stride, Stride * Size, reinterpret_cast<BYTE*>(Pixels.data()))))
        return nullptr;
    const std::vector<BYTE> MaskBits(static_cast<std::size_t>((Size + 15) / 16 * 2) * Size);
    const auto Color = CreateBitmap(Size, Size, 1, 32, Pixels.data());
    const auto Mask = CreateBitmap(Size, Size, 1, 1, MaskBits.data());
    ICONINFO Info{TRUE, 0, 0, Mask, Color};
    const auto Icon = Color && Mask ? CreateIconIndirect(&Info) : nullptr;
    DeleteObject(Color);
    DeleteObject(Mask);
    return Icon;
}

// Adds one of Task Mambler's default icons at the list's size.
int AddDefaultIcon(HIMAGELIST List, int Id)
{
    int Width = 0, Height = 0;
    ImageList_GetIconSize(List, &Width, &Height);
    const TIcon Icon(static_cast<HICON>(
        LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(Id), IMAGE_ICON, Width, Height, LR_DEFAULTCOLOR)));
    if (!Icon) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "LoadImageW");
    const int Index = ImageList_ReplaceIcon(List, -1, Icon.get());
    if (Index < 0) throw std::runtime_error("A default icon cannot be added to the image list.");
    return Index;
}

// Adds Windows' stock program icon at the list's size, the icon the Shell shows for programs
// without one of their own. It is extracted from the location the Shell names for it, which
// leaves the Shell's image list unopened until the first worker opens it.
int AddStockProgramIcon(HIMAGELIST List)
{
    SHSTOCKICONINFO Location{.cbSize = sizeof(SHSTOCKICONINFO)};
    CheckShell(SHGetStockIconInfo(SIID_APPLICATION, SHGSI_ICONLOCATION, &Location),
               "The Shell's stock program icon has no location");
    int Width = 0, Height = 0;
    ImageList_GetIconSize(List, &Width, &Height);
    HICON Extracted = nullptr;
    CheckShell(SHDefExtractIconW(Location.szPath, Location.iIcon, 0, &Extracted, nullptr,
                                 static_cast<UINT>(MAKELONG(Width, Width))),
               "The Shell's stock program icon cannot be extracted");
    const TIcon Icon(Extracted);
    const int Index = ImageList_ReplaceIcon(List, -1, Icon.get());
    if (Index < 0) throw std::runtime_error("The stock program icon cannot be added to the image list.");
    return Index;
}

} // namespace

// The Shell may assign different indices to the same picture, even to the generic
// program icon. Render before GetIcon so a hit needs neither an HICON nor another
// image-list write. Keep the original GetIcon path for new pictures.
struct TProcessIcons::TIconSurface {
    explicit TIconSurface(IImageList& Images)
    {
        CheckShell(Images.GetIconSize(&Width, &Height), "The Shell icon size is unavailable");
        BITMAPINFO Info{};
        Info.bmiHeader = {sizeof(BITMAPINFOHEADER), Width, -Height, 1, 32, BI_RGB};
        // The UI can also use this DC and destroys it after joining the worker.
        // Passing a null source would tie the DC to the worker thread's lifetime.
        const auto Screen = GetDC(nullptr);
        // Neither function names a reason. They fail when Windows runs out of GDI resources.
        if (!Screen) throw std::system_error(ERROR_NOT_ENOUGH_MEMORY, std::system_category(), "GetDC");
        Dc = CreateCompatibleDC(Screen);
        ReleaseDC(nullptr, Screen);
        if (!Dc) throw std::system_error(ERROR_NOT_ENOUGH_MEMORY, std::system_category(), "CreateCompatibleDC");
        Bitmap = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, &Bits, nullptr, 0);
        if (!Bitmap) {
            const auto Error = GetLastError();
            DeleteDC(Dc);
            throw std::system_error(static_cast<int>(Error), std::system_category(), "CreateDIBSection");
        }
        Previous = SelectObject(Dc, Bitmap);
    }

    ~TIconSurface()
    {
        SelectObject(Dc, Previous);
        DeleteObject(Bitmap);
        DeleteDC(Dc);
    }

    bool Read(IImageList& Images, int Index)
    {
        DWORD Flags = 0;
        if (FAILED(Images.GetItemFlags(Index, &Flags))) return false;
        // Alpha icons carry transparency in BGRA. For a legacy mask, the two
        // backgrounds distinguish transparent and inverted pixels from solid ones.
        const int Passes = (Flags & ILIF_ALPHA) ? 1 : 2;
        const auto Count = static_cast<std::size_t>(Width) * Height;
        Pixels.resize(Count * Passes);
        IMAGELISTDRAWPARAMS Draw{sizeof(Draw)};
        Draw.i = Index;
        Draw.hdcDst = Dc;
        Draw.cx = Width;
        Draw.cy = Height;
        Draw.rgbBk = CLR_NONE;
        Draw.rgbFg = CLR_DEFAULT;
        Draw.fStyle = ILD_TRANSPARENT | ILD_PRESERVEALPHA;
        for (int Pass = 0; Pass < Passes; ++Pass) {
            std::memset(Bits, Pass ? 0xFF : 0, Count * sizeof(std::uint32_t));
            if (FAILED(Images.Draw(&Draw))) return false;
            GdiFlush();
            std::memcpy(Pixels.data() + Count * Pass, Bits, Count * sizeof(std::uint32_t));
        }
        return true;
    }

    int Width, Height;
    HDC Dc;
    HBITMAP Bitmap;
    HGDIOBJ Previous;
    void* Bits;
    std::vector<std::uint32_t> Pixels;
};

// Hash a pair of pixels per step. The map verifies every hit against all pixels.
std::size_t TProcessIcons::TPixelHash::operator()(const std::vector<std::uint32_t>& Pixels) const noexcept
{
    std::uint64_t Hash = 0;
    for (std::size_t I = 0; I + 1 < Pixels.size(); I += 2) {
        std::uint64_t Pair;
        std::memcpy(&Pair, Pixels.data() + I, sizeof(Pair));
        Hash = (Hash ^ Pair) * 0x100000001B3;
    }
    if (Pixels.size() % 2) Hash ^= Pixels.back();
    return static_cast<std::size_t>(Hash);
}

TProcessIcons::~TProcessIcons() = default;

TProcessIcons::TProcessIcons(Dcl::TUiDispatcher Dispatcher, Dcl::TComponentRef<Dcl::TComponent> Owner,
                             std::function<void()> Changed)
    : Own_(ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), ILC_COLOR32 | ILC_MASK,
                            InitialOwnIcons, OwnIconGrowth)),
      ShellLightweight_(LoadLibraryExW(L"shlwapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)),
      DarkLogos_(Dcl::IsDarkModeEnabled()),
      Random_(std::random_device{}()),
      Dispatcher_(std::move(Dispatcher)),
      Owner_(std::move(Owner)),
      Changed_(std::move(Changed))
{
    if (!Own_) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "ImageList_Create");
    DefaultProgram_ = AddStockProgramIcon(Own_.get());
    DefaultWindow_ = AddDefaultIcon(Own_.get(), IDI_DEFAULT_WINDOW);
    ServiceHost_ = AddDefaultIcon(Own_.get(), IDI_SERVICE_HOST);
    Service_ = AddDefaultIcon(Own_.get(), IDI_SERVICE);
    Probe_ = ImageList_GetImageCount(Own_.get());
    ImageList_SetImageCount(Own_.get(), static_cast<UINT>(Probe_ + 1));
    Generations_.resize(static_cast<std::size_t>(Probe_ + 1));
    if (!ShellLightweight_)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "shlwapi.dll");
    AreIconsEqual_ = reinterpret_cast<TAreIconsEqual>(
        GetProcAddress(ShellLightweight_.get(), MAKEINTRESOURCEA(AreIconsEqualOrdinal)));
    if (!AreIconsEqual_)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "SHAreIconsEqual");
}

void TProcessIcons::UseFile(const std::wstring& Path, std::vector<TRequest>& Requests)
{
    if (Path.empty()) return;
    auto [Entry, Added] = Files_.try_emplace(Path);
    Entry->second.Used = true;
    if (Added) Requests.emplace_back(Path);
}

// Replace just this page's references. Other pages can still paint their last
// snapshot. Never evict a pending request, even if its process has already exited.
void TProcessIcons::FinishFiles(TIconPage Page)
{
    const unsigned Bit = 1u << static_cast<unsigned>(Page);
    for (auto& [Path, File] : Files_) {
        if (File.Used) {
            if (!File.Pages && !File.Pending) Idle_.erase(File.Idle);
            File.Pages |= Bit;
            File.Used = false;
        } else if (File.Pages & Bit) {
            File.Pages &= ~Bit;
            if (!File.Pages && !File.Pending) KeepIdle(Path, File);
        }
    }
    TrimFiles();
}

void TProcessIcons::KeepIdle(const std::wstring& Path, TFile& File)
{
    File.UnusedSince = std::chrono::steady_clock::now();
    File.Idle = Idle_.insert(Idle_.end(), &Path);
}

void TProcessIcons::TrimFiles()
{
    const auto Cutoff = std::chrono::steady_clock::now() - IdleFileLifetime;
    while (!Idle_.empty()) {
        const auto It = Files_.find(*Idle_.front());
        const auto& File = It->second;
        if (Idle_.size() <= IdleFileLimit && File.UnusedSince > Cutoff) break;
        if (File.Picture) ReleasePicture(*File.Picture);
        Idle_.pop_front();
        Files_.erase(It);
    }
}

void TProcessIcons::ReleasePicture(TPictureEntry& Entry)
{
    const std::scoped_lock Lock(PicturesMutex_);
    if (--Entry.second.References) return;
    if (Entry.second.Slot >= 0) FreeSlots_.push_back(Entry.second.Slot);
    Pictures_.erase(Entry.first);
}

void TProcessIcons::Update(TIconPage Page, const TSnapshot& Snapshot)
{
    std::vector<TRequest> Requests;
    for (const auto& Process : *Snapshot.Processes) {
        if (!IsServiceHost(Process)) UseFile(Process.Text->ImagePath, Requests);
        if (Process.App && !Process.App->Logo.Empty() &&
            Logos_.try_emplace(Process.App->Logo, TLogoIcon{true, -1}).second)
            Requests.emplace_back(TLogoRequest{Process.App->Logo, DarkLogos_});
    }
    FinishFiles(Page);
    std::unordered_set<std::uint64_t> Current;
    for (const auto& Window : *Snapshot.Windows) Current.insert(Window.Key);
    std::erase_if(Windows_, [&](auto& Entry) {
        if (Current.contains(Entry.first)) return false;
        ReleaseSlot(Entry.second);
        return true;
    });
    // A window with an icon may look up a new one, a window without stops after a few
    // lookups. A window whose last lookup is still on the worker waits for its result. A
    // window's first icon is kept, and a later one is compared on one in five lookups,
    // which alone need a copy of the icon.
    for (const auto& Window : *Snapshot.Windows) {
        auto& Entry = Windows_.try_emplace(Window.Key, TWindowIcon{-1, 0, false}).first->second;
        if (Entry.Misses >= WindowIconAttempts || Entry.Pending) continue;
        Entry.Pending = true;
        const bool Copy = Entry.Slot < 0 || std::uniform_int_distribution(0, 99)(Random_) < 20;
        Requests.emplace_back(TWindowRequest{Window.Key, reinterpret_cast<HWND>(Window.Handle), Copy});
    }
    Submit(std::move(Requests));
}

void TProcessIcons::UpdateImageFiles(const TSnapshot& Snapshot, std::span<const std::shared_ptr<const TProcessRow>> Exited)
{
    std::vector<TRequest> Requests;
    for (const auto& Process : *Snapshot.Processes) UseFile(Process.Text->ImagePath, Requests);
    for (const auto& Process : Exited) UseFile(Process->Text->ImagePath, Requests);
    FinishFiles(TIconPage::Details);
    Submit(std::move(Requests));
}

void TProcessIcons::UpdateFiles(TIconPage Page, std::span<const std::wstring> Paths)
{
    std::vector<TRequest> Requests;
    for (const auto& Path : Paths) UseFile(Path, Requests);
    FinishFiles(Page);
    Submit(std::move(Requests));
}

void TProcessIcons::UpdateLogos(std::span<const TLogo> Logos)
{
    std::vector<TRequest> Requests;
    for (const auto& Logo : Logos)
        if (!Logo.Empty() && Logos_.try_emplace(Logo, TLogoIcon{true, -1}).second)
            Requests.emplace_back(TLogoRequest{Logo, DarkLogos_});
    Submit(std::move(Requests));
}

void TProcessIcons::UpdateColorMode()
{
    const bool Dark = Dcl::IsDarkModeEnabled();
    if (Dark == DarkLogos_) return;
    DarkLogos_ = Dark;
    std::vector<TRequest> Requests;
    for (const auto& Logo : Logos_) Requests.emplace_back(TLogoRequest{Logo.first, Dark});
    Submit(std::move(Requests));
}

void TProcessIcons::Submit(std::vector<TRequest> Requests)
{
    StoreResults();
    const auto IsFile = [](const TRequest& Request) { return !std::holds_alternative<TWindowRequest>(Request); };
    const auto Files = static_cast<std::size_t>(std::ranges::count_if(Requests, IsFile));
    std::vector<TRequest> Inline;
    {
        const std::scoped_lock Lock(Mutex_);
        if (Failure_) std::rethrow_exception(Failure_);
        // The worker resolves files alone while it has any, since both would use the Shell's
        // image list.
        const bool ResolveFilesHere = ShellImages_ && FilesQueued_ == 0 && Files <= InlineRequestLimit;
        for (auto& Request : Requests) {
            if (ResolveFilesHere && IsFile(Request))
                Inline.push_back(std::move(Request));
            else
                Queue_.push_back(std::move(Request));
        }
        if (!ResolveFilesHere) FilesQueued_ += Files;
    }
    // A thread that cannot start now starts with a later request.
    if (!Worker_.joinable())
        TryWithResources(
            [this] { Worker_ = std::jthread([this](std::stop_token Stop) { Work(std::move(Stop)); }); });
    else
        Wake_.notify_one();
    for (auto Request = Inline.begin(); Request != Inline.end(); ++Request) {
        std::optional<TResult> Result;
        if (TryWithResources([&] { Result = Resolve(*Request); })) {
            Store(std::move(*Result));
            continue;
        }
        // The worker tries again until the icons can be resolved.
        const std::scoped_lock Lock(Mutex_);
        const auto Left = static_cast<std::size_t>(Inline.end() - Request);
        Queue_.insert(Queue_.end(), std::make_move_iterator(Request), std::make_move_iterator(Inline.end()));
        FilesQueued_ += Left;
        Wake_.notify_one();
        break;
    }
}

TListIcon TProcessIcons::ProcessIcon(const TProcessRow& Process) const
{
    if (IsServiceHost(Process)) return Own(ServiceHost_);
    return FileIcon(Process.Text->ImagePath);
}

TListIcon TProcessIcons::EntryIcon(const TProcessRow& Root, bool Aggregate) const
{
    if (!Aggregate || !Root.App || Root.App->Logo.Empty()) return ProcessIcon(Root);
    const auto& Logo = Logos_.at(Root.App->Logo);
    if (Logo.Pending) return Own(DefaultProgram_);
    return Logo.Slot >= 0 ? Own(Logo.Slot) : ProcessIcon(Root);
}

TListIcon TProcessIcons::FileIcon(const std::wstring& Path) const
{
    if (Path.empty()) return Own(DefaultProgram_);
    const auto* Picture = Files_.at(Path).Picture;
    const int Slot = Picture ? Picture->second.Slot : -1;
    return Own(Slot >= 0 ? Slot : DefaultProgram_);
}

TListIcon TProcessIcons::TileIcon(const TLogo& Logo) const
{
    if (Logo.Empty()) return Own(DefaultProgram_);
    const int Slot = Logos_.at(Logo).Slot;
    return Own(Slot >= 0 ? Slot : DefaultProgram_);
}

TListIcon TProcessIcons::WindowIcon(const TWindowRow& Window) const
{
    const auto Slot = Windows_.at(Window.Key).Slot;
    return Own(Slot >= 0 ? Slot : DefaultWindow_);
}

TProcessIcons::TPictureEntry* TProcessIcons::ResolvePicture(int Index)
{
    if (!Surface_->Read(*ShellImages_.Get(), Index)) return nullptr;
    {
        const std::scoped_lock Lock(PicturesMutex_);
        const auto Found = Pictures_.find(Surface_->Pixels);
        if (Found != Pictures_.end()) {
            ++Found->second.References;
            return &*Found;
        }
    }
    // Only one thread resolves files at a time. Leave the map unlocked during
    // extraction so the UI can retire other pictures without waiting on the Shell.
    HICON Icon = nullptr;
    const auto Copied = ShellImages_->GetIcon(Index, ILD_NORMAL, &Icon);
    ThrowIfShortage(Copied, "IImageList::GetIcon");
    if (FAILED(Copied)) return nullptr;
    const std::scoped_lock Lock(PicturesMutex_);
    return &*Pictures_.try_emplace(Surface_->Pixels, TPicture{TIcon(Icon)}).first;
}

// The lookups: a copy of a file's first icon as the Shell caches it, a copy of a window's icon,
// which the window may destroy before the UI thread takes the result, and a drawn logo. The
// file's icon is copied at once, since the Shell may discard or reuse the entry of its image list
// later.
TProcessIcons::TResult TProcessIcons::Resolve(const TRequest& Request)
{
    TResult Result{Request, {}, false};
    if (const auto* Path = std::get_if<std::wstring>(&Request)) {
        const int Index = Path->starts_with(L"shell:") ? ShellItemIcon(*Path) : Shell_GetCachedImageIndexW(Path->c_str(), 0, 0);
        Result.Picture = Index >= 0 ? ResolvePicture(Index) : nullptr;
        Result.Found = Result.Picture != nullptr;
        return Result;
    }
    if (const auto* Logo = std::get_if<TLogoRequest>(&Request)) {
        Result.Icon.reset(LogoIcon(Logo->Logo, Logo->Dark));
        Result.Found = Result.Icon != nullptr;
        return Result;
    }
    const auto& Window = std::get<TWindowRequest>(Request);
    const auto Icon = AnnouncedWindowIcon(Window.Window);
    if (Icon && Window.Copy) Result.Icon.reset(CopyIcon(Icon));
    Result.Found = Icon != nullptr;
    return Result;
}

// Resolves the queued requests in a COM apartment of its own until the icons are destroyed. A
// request that fails because resources ran short stays first in the queue and is tried again.
void TProcessIcons::Work(std::stop_token Stop)
{
    try {
        std::optional<TComApartment> Apartment;
        std::optional<TResult> Result;
        while (!Stop.stop_requested()) {
            const bool Done = TryWithResources([&] {
                if (!Apartment) Apartment.emplace();
                if (!ShellImages_) OpenShellImages();
                ResolveNext(Stop, Result);
            });
            if (Done) continue;
            std::unique_lock Lock(Mutex_);
            Wake_.wait_for(Lock, Stop, ShortageDelay, [] { return false; });
        }
    } catch (...) {
        const std::scoped_lock Lock(Mutex_);
        Failure_ = std::current_exception();
    }
}

// Opening the Shell's image list loads a good part of the Shell and would delay the first frame
// on the UI thread.
void TProcessIcons::OpenShellImages()
{
    Microsoft::WRL::ComPtr<IImageList> Images;
    CheckShell(SHGetImageList(SHIL_SMALL, IID_PPV_ARGS(&Images)), "The Shell's small icons are unavailable");
    Surface_ = std::make_unique<TIconSurface>(*Images.Get());
    const std::scoped_lock Lock(Mutex_);
    ShellImages_ = std::move(Images);
}

// Waits for a request, resolves it and takes it off the queue with the delivery of its result.
// Result keeps a resolved icon whose delivery failed for the next call.
void TProcessIcons::ResolveNext(const std::stop_token& Stop, std::optional<TResult>& Result)
{
    std::unique_lock Lock(Mutex_);
    if (!Wake_.wait(Lock, Stop, [this] { return !Queue_.empty(); })) return;
    // The UI thread only appends to the queue, which leaves references to its elements valid.
    const auto& Request = Queue_.front();
    Lock.unlock();
    if (!Result) Result = Resolve(Request);
    Lock.lock();
    // One delivery takes all results that arrive before it runs.
    if (Results_.empty())
        Dispatcher_.Queue(Owner_, [this] {
            if (StoreResults()) Changed_();
        });
    Results_.push_back(std::move(*Result));
    Result.reset();
    if (!std::holds_alternative<TWindowRequest>(Request)) --FilesQueued_;
    Queue_.pop_front();
}

bool TProcessIcons::StoreResults()
{
    std::vector<TResult> Results;
    {
        const std::scoped_lock Lock(Mutex_);
        Results.swap(Results_);
    }
    bool Changed = false;
    for (auto& Result : Results) Changed = Store(std::move(Result)) || Changed;
    if (!Results.empty()) TrimFiles();
    return Changed;
}

// Shared file pictures take a slot on first use. A logo drawn again for another
// color mode moves to a new slot and keeps its icon when the file cannot be read. A window
// that is gone ignores its result.
bool TProcessIcons::Store(TResult Result)
{
    if (const auto* Path = std::get_if<std::wstring>(&Result.Request)) {
        auto& [Key, File] = *Files_.find(*Path);
        File.Pending = false;
        File.Picture = Result.Picture;
        if (!File.Pages) KeepIdle(Key, File);
        if (!File.Picture) return false;
        auto& Picture = File.Picture->second;
        if (Picture.Icon) {
            MoveToNewSlot(Picture.Slot, Picture.Icon.get());
            Picture.Icon.reset();
        }
        return File.Pages && Picture.Slot >= 0;
    }
    if (const auto* Logo = std::get_if<TLogoRequest>(&Result.Request)) {
        auto& Entry = Logos_.at(Logo->Logo);
        Entry.Pending = false;
        if (Result.Icon) MoveToNewSlot(Entry.Slot, Result.Icon.get());
        return true;
    }
    const auto Window = Windows_.find(std::get<TWindowRequest>(Result.Request).Key);
    if (Window == Windows_.end()) return false;
    Window->second.Pending = false;
    return StoreWindowResult(Window->second, std::move(Result));
}

// The window lookup. A lookup without an icon counts as a miss and drops the window's icon. A
// window's first icon is kept. A later one replaces it only when it looks different, which the
// application checks on the one in five lookups that copied the icon. A window that destroyed its
// icon before the copy keeps the icon it has.
bool TProcessIcons::StoreWindowResult(TWindowIcon& Entry, TResult Result)
{
    if (!Result.Found) {
        ++Entry.Misses;
        const bool HadIcon = Entry.Slot >= 0;
        ReleaseSlot(Entry);
        return HadIcon;
    }
    Entry.Misses = 0;
    if (!Result.Icon) return false;
    if (Entry.Slot >= 0) {
        ImageList_ReplaceIcon(Own_.get(), Probe_, Result.Icon.get());
        const TIcon Received(ImageList_GetIcon(Own_.get(), Probe_, ILD_NORMAL));
        const TIcon Stored(ImageList_GetIcon(Own_.get(), Entry.Slot, ILD_NORMAL));
        if (AreIconsEqual_(Received.get(), Stored.get())) return false;
    }
    MoveToNewSlot(Entry.Slot, Result.Icon.get());
    return true;
}

// A changed icon takes another slot and frees its old one, so a slot keeps its image while
// a table shows it and the table repaints the cells whose slot changed. An icon the window
// destroyed meanwhile leaves the default icon.
void TProcessIcons::MoveToNewSlot(int& Slot, HICON Icon)
{
    int Free = -1;
    if (!FreeSlots_.empty()) {
        Free = FreeSlots_.back();
        FreeSlots_.pop_back();
    }
    const int Stored = ImageList_ReplaceIcon(Own_.get(), Free, Icon);
    if (Stored >= 0) {
        if (Free < 0) Generations_.push_back(0);
        else ++Generations_[static_cast<std::size_t>(Stored)];
    } else if (Free >= 0) {
        FreeSlots_.push_back(Free);
    }
    if (Slot >= 0) FreeSlots_.push_back(Slot);
    Slot = Stored;
}

void TProcessIcons::ReleaseSlot(TWindowIcon& Entry)
{
    if (Entry.Slot < 0) return;
    FreeSlots_.push_back(Entry.Slot);
    Entry.Slot = -1;
}

} // namespace TaskMambler
