#include "system/inventory_collector.hpp"
#include "system/app_tile.hpp"
#include "system/file_version.hpp"
#include "system/resource_shortage.hpp"
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <sddl.h>
#include <lm.h>
#include <wtsapi32.h>
#include <roapi.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <optional>
#include <thread>

namespace TaskMambler {
namespace {

// SUCCEEDED for the calls that read entries: a shortage of resources ends the collection, so an
// entry is not dropped or misnamed until the next change.
bool Succeeded(HRESULT Result, const char* Operation)
{
    ThrowIfShortage(Result, Operation);
    return SUCCEEDED(Result);
}

TActionResult ResultOfError(DWORD Error)
{
    switch (Error) {
    case ERROR_ACCESS_DENIED:
        return TActionResult::Denied;
    case ERROR_SERVICE_DOES_NOT_EXIST:
    case ERROR_FILE_NOT_FOUND:
        return TActionResult::NotFound;
    default:
        return TActionResult::Failed;
    }
}

// The argument after -k of a svchost.exe command line, empty for other programs.
std::wstring SvchostGroup(const wchar_t* CommandLine)
{
    int Count = 0;
    auto Release = [](LPWSTR* Arguments) { LocalFree(Arguments); };
    const std::unique_ptr<LPWSTR[], decltype(Release)> Arguments(CommandLineToArgvW(CommandLine, &Count), Release);
    if (!Arguments) {
        ThrowIfShortage(GetLastError(), "CommandLineToArgv");
        return {};
    }
    if (CompareStringOrdinal(PathFindFileNameW(Arguments[0]), -1, L"svchost.exe", -1, TRUE) != CSTR_EQUAL) return {};
    for (int Index = 1; Index + 1 < Count; ++Index)
        if (CompareStringOrdinal(Arguments[Index], -1, L"-k", -1, TRUE) == CSTR_EQUAL) return Arguments[Index + 1];
    return {};
}

// Waits on a thread pool thread until a stopping service has stopped, then starts it.
// Gives up after the time the service control manager allows a service for stopping.
void StartWhenStopped(TServiceHandle Service)
{
    struct TWork {
        TServiceHandle Service;
    };
    auto Work = std::make_unique<TWork>(std::move(Service));
    const auto Run = [](PTP_CALLBACK_INSTANCE, void* Context) {
        const std::unique_ptr<TWork> Work(static_cast<TWork*>(Context));
        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;) {
            SERVICE_STATUS_PROCESS Status{};
            DWORD Needed = 0;
            if (!QueryServiceStatusEx(Work->Service.get(), SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&Status),
                                      sizeof(Status), &Needed))
                return;
            if (Status.dwCurrentState == SERVICE_STOPPED) break;
            if (std::chrono::steady_clock::now() > Deadline) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        StartServiceW(Work->Service.get(), 0, nullptr);
    };
    if (!TrySubmitThreadpoolCallback(Run, Work.get(), nullptr)) ThrowLastError("TrySubmitThreadpoolCallback");
    Work.release();
}

constexpr const wchar_t* RunPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* Run32Path = L"Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* ApprovedPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved";
// The user's data of packaged apps, which holds the states of their startup tasks.
constexpr const wchar_t* PackageDataPath =
    L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\SystemAppData";
constexpr std::wstring_view ProgramFilesPrefix = L"%ProgramFiles%\\";

// The places startup entries come from. An entry's ID is the index of its source and its value or
// file name. Explorer keeps each source's enabled states in a subkey of the StartupApproved key
// of the same root. The application reads no Run key in the user's 32-bit view.
struct TStartupSource {
    HKEY Root;
    const wchar_t* RunKey;        // null for a folder
    REGSAM View;                  // the registry view of the Run key
    const KNOWNFOLDERID* Folder;  // null for a Run key
    const wchar_t* ApprovedKey;
};

const std::array<TStartupSource, 5> StartupSources{{
    {HKEY_LOCAL_MACHINE, RunPath, KEY_WOW64_64KEY, nullptr, L"Run"},
    {HKEY_CURRENT_USER, RunPath, KEY_WOW64_64KEY, nullptr, L"Run"},
    {HKEY_LOCAL_MACHINE, Run32Path, KEY_WOW64_32KEY, nullptr, L"Run32"},
    {HKEY_CURRENT_USER, nullptr, 0, &FOLDERID_Startup, L"StartupFolder"},
    {HKEY_LOCAL_MACHINE, nullptr, 0, &FOLDERID_CommonStartup, L"StartupFolder"},
}};
// The source index in the IDs of packaged apps' startup tasks, which continue with the
// package's full name and the task's ID.
constexpr std::size_t PackagedSource = StartupSources.size();

// The first bit of an approved state marks a disabled entry. A disabled entry's state is
// followed by the time it was disabled.
struct TApprovedState {
    DWORD Flags;
    FILETIME DisabledTime;
};
static_assert(sizeof(TApprovedState) == 12);

TRegistryKey OpenKey(HKEY Root, const std::wstring& Path, REGSAM Access)
{
    HKEY Key = nullptr;
    ThrowIfShortage(RegOpenKeyExW(Root, Path.c_str(), 0, Access, &Key), "RegOpenKeyEx");
    return TRegistryKey(Key);
}

struct TFileSearchCloser {
    void operator()(HANDLE Search) const noexcept { FindClose(Search); }
};
using TFileSearch = std::unique_ptr<std::remove_pointer_t<HANDLE>, TFileSearchCloser>;

std::wstring ExpandText(const std::wstring& Text)
{
    std::wstring Expanded(ExpandEnvironmentStringsW(Text.c_str(), nullptr, 0), L'\0');
    ExpandEnvironmentStringsW(Text.c_str(), Expanded.data(), static_cast<DWORD>(Expanded.size()));
    Expanded.resize(wcslen(Expanded.c_str()));
    return Expanded;
}

// An entry's state in its StartupApproved key: the value's first 12 bytes, all clear when the key
// or the value does not exist. Nothing when the value cannot be read, which drops the entry.
std::optional<TApprovedState> ReadApproval(HKEY Approved, const std::wstring& Name)
{
    TApprovedState State{};
    if (!Approved) return State;
    DWORD Size = sizeof(State);
    auto Status =
        RegGetValueW(Approved, nullptr, Name.c_str(), RRF_RT_REG_BINARY | RRF_ZEROONFAILURE, nullptr, &State, &Size);
    if (Status == ERROR_MORE_DATA) {
        std::vector<std::byte> Value(Size);
        Status = RegGetValueW(Approved, nullptr, Name.c_str(), RRF_RT_REG_BINARY, nullptr, Value.data(), &Size);
        if (Status == ERROR_SUCCESS) std::memcpy(&State, Value.data(), sizeof(State));
    }
    ThrowIfShortage(Status, "RegGetValue");
    if (Status != ERROR_SUCCESS && Status != ERROR_FILE_NOT_FOUND && Status != ERROR_UNSUPPORTED_TYPE)
        return std::nullopt;
    return State;
}

// A startup command split: with its environment variables expanded, by the Shell into the program
// and its parameters, and for network paths and commands the Shell cannot split, at the end of
// the quoted or space-delimited first part.
struct TStartupCommand {
    std::wstring Program, Parameters;
};

std::optional<TStartupCommand> SplitCommand(const std::wstring& Crude)
{
    const auto Expanded = ExpandText(Crude);
    if (!PathIsNetworkPathW(Expanded.c_str())) {
        PWSTR Program = nullptr, Parameters = nullptr;
        if (Succeeded(SHEvaluateSystemCommandTemplate(Expanded.c_str(), &Program, nullptr, &Parameters),
                      "SHEvaluateSystemCommandTemplate")) {
            TStartupCommand Command{Program, Parameters ? Parameters : L""};
            CoTaskMemFree(Program);
            CoTaskMemFree(Parameters);
            return Command;
        }
    }
    const auto Start = Expanded.find_first_not_of(L' ');
    if (Start == std::wstring::npos) return std::nullopt;
    const wchar_t Delimiter = Expanded[Start] == L'"' ? L'"' : L' ';
    const auto ProgramStart = Expanded.find_first_not_of(L'"', Start);
    if (ProgramStart == std::wstring::npos) return std::nullopt;
    const auto ProgramEnd = std::min(Expanded.find(Delimiter, ProgramStart), Expanded.size());
    const auto ParametersStart = std::min(Expanded.find_first_not_of(L' ', ProgramEnd + 1), Expanded.size());
    return TStartupCommand{Expanded.substr(ProgramStart, ProgramEnd - ProgramStart),
                           ProgramEnd < Expanded.size() ? Expanded.substr(ParametersStart) : std::wstring()};
}

// The file the application names an entry after: for rundll32.exe the library before the comma in
// its parameters, else the program.
std::wstring ImageOf(const std::wstring& Program, const std::wstring& CommandLine)
{
    const auto FileName = Program.substr(Program.rfind(L'\\') + 1);
    if (CompareStringOrdinal(FileName.c_str(), -1, L"rundll32.exe", -1, TRUE) != CSTR_EQUAL) return Program;
    const std::wstring_view Arguments = PathGetArgsW(CommandLine.c_str());
    const auto Comma = Arguments.find(L',');
    if (Comma == 0 || Comma == std::wstring_view::npos) return Program;
    return std::wstring(Arguments.substr(0, Comma));
}

// The command of a shortcut: the target's path with its environment variables unexpanded,
// followed by the arguments. Empty when the shortcut cannot be read or has no target.
std::wstring ShortcutCommand(const std::wstring& Path)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IShellLinkW> Link;
    ComPtr<IPersistFile> File;
    std::array<wchar_t, MAX_PATH> Target{}, Arguments{};
    if (!Succeeded(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Link)),
                   "CLSID_ShellLink") ||
        FAILED(Link.As(&File)) || !Succeeded(File->Load(Path.c_str(), STGM_READ), "IPersistFile::Load") ||
        !Succeeded(Link->GetPath(Target.data(), static_cast<int>(Target.size()), nullptr, SLGP_RAWPATH),
                   "IShellLink::GetPath"))
        return {};
    if (SUCCEEDED(Link->GetArguments(Arguments.data(), static_cast<int>(Arguments.size()))) && Arguments[0] != L'\0')
        return std::format(L"{} {}", Target.data(), Arguments.data());
    return Target.data();
}

std::wstring KnownFolderPath(const KNOWNFOLDERID& Folder)
{
    wchar_t* Path = nullptr;
    const auto Result = SHGetKnownFolderPath(Folder, KF_FLAG_DEFAULT, nullptr, &Path);
    std::wstring Text = SUCCEEDED(Result) ? Path : L"";
    CoTaskMemFree(Path);
    return Text;
}

// The name the Shell shows for a file, parsed with a bind context that only tests the file's
// existence. Empty for network paths and when the Shell cannot parse the path.
std::wstring ShellDisplayName(const std::wstring& Path)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IBindCtx> Context;
    BIND_OPTS Options{sizeof(Options)};
    PIDLIST_ABSOLUTE Item = nullptr;
    if (PathIsNetworkPathW(Path.c_str()) || !Succeeded(CreateBindCtx(0, &Context), "CreateBindCtx") ||
        FAILED(Context->GetBindOptions(&Options)))
        return {};
    Options.grfFlags = BIND_JUSTTESTEXISTENCE;
    if (FAILED(Context->SetBindOptions(&Options)) ||
        !Succeeded(SHParseDisplayName(Path.c_str(), Context.Get(), &Item, 0, nullptr), "SHParseDisplayName"))
        return {};
    ComPtr<IShellFolder> Folder;
    PCUITEMID_CHILD Child = nullptr;
    STRRET Name{};
    std::array<wchar_t, MAX_PATH> Text{};
    const bool Named = SUCCEEDED(SHBindToParent(Item, IID_PPV_ARGS(&Folder), &Child)) &&
                       SUCCEEDED(Folder->GetDisplayNameOf(Child, SHGDN_NORMAL, &Name)) &&
                       SUCCEEDED(StrRetToBufW(&Name, Child, Text.data(), static_cast<UINT>(Text.size())));
    CoTaskMemFree(Item);
    return Named ? std::wstring(Text.data()) : std::wstring();
}

// A text without its leading and trailing spaces (PathRemoveBlanks).
std::wstring WithoutBlanks(std::wstring Text)
{
    PathRemoveBlanksW(Text.data());
    Text.resize(wcslen(Text.c_str()));
    return Text;
}

// Names an entry: after the file description of its image, else the image's name in the Shell,
// else the image's file name without its extension and with its first letter in upper case. The
// publisher is the image's company. The application reads no version resources over the network.
void Describe(TStartupRow& Row)
{
    const auto& Image = Row.ImagePath;
    const auto Version = PathIsNetworkPathW(Image.c_str()) ? TVersionText{} : ReadVersionText(Image);
    auto Name = Version.Description;
    if (Name.empty()) Name = ShellDisplayName(Image);
    if (Name.empty()) {
        const auto FileName = PathFindFileNameW(Image.c_str());
        Name.assign(FileName, PathFindExtensionW(FileName));
        CharUpperBuffW(Name.data(), static_cast<DWORD>(std::min<std::size_t>(Name.size(), 1)));
    }
    Row.Name = WithoutBlanks(std::move(Name));
    Row.Publisher = WithoutBlanks(Version.Company);
}

// IAsyncOperation<T> without its result type, with the methods in their slots.
struct IStartupOperation : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* Handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** Handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(void* Results) = 0;
};

// Windows.ApplicationModel.Internal.StartupTaskInternal, which the application lists and changes
// the startup tasks of packaged apps with. The class is internal, so its interfaces are declared
// with the IDs and with the methods in the slots the application calls. The unused slots are
// placeholders.
struct IStartupTask : public IInspectable {
    // Takes a StartupTaskState and completes with the state the task has then.
    virtual HRESULT STDMETHODCALLTYPE RequestSetStateAsync(int State, IStartupOperation** Operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DisabledTime(INT64* Time) = 0; // FILETIME
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING* Name) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Publisher(HSTRING* Publisher) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused10() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AppUserModelId(HSTRING* UserModelId) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Executable(HSTRING* Executable) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused13() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PackageFullName(HSTRING* FullName) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Logo(HSTRING* Path) = 0; // the medium tile's logo file
    virtual HRESULT STDMETHODCALLTYPE get_State(int* State) = 0;   // StartupTaskState
    virtual HRESULT STDMETHODCALLTYPE Unused17() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_TaskId(HSTRING* TaskId) = 0;
};

// IVectorView<StartupTaskInternal>.
struct IStartupTaskList : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT Index, IStartupTask** Task) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT* Size) = 0;
};

MIDL_INTERFACE("9a3392ce-bb67-4d5d-a130-59b6ca9ee5a3")
IStartupTaskStatics : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetForCurrentUserAsync(IStartupOperation** Operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused9() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAsync(HSTRING PackageFullName, HSTRING TaskId, IStartupOperation** Operation) = 0;
};

// The interface IDs of the operations' completion handlers, by the operation's result: the
// task list, a task and a task's state.
constexpr GUID TaskListCompletion{0xf771cc67, 0x0856, 0x5efd, {0xac, 0x6f, 0x37, 0xb6, 0xe0, 0x5c, 0x63, 0xe2}};
constexpr GUID TaskCompletion{0x1b56d989, 0x5d74, 0x5b59, {0xb1, 0x09, 0x9b, 0xdf, 0x26, 0xc3, 0x87, 0x26}};
constexpr GUID TaskStateCompletion{0x70a0bf67, 0x19e8, 0x5a86, {0xa3, 0x2e, 0x3c, 0x98, 0x63, 0x82, 0x5a, 0x04}};
// StartupTaskState values.
constexpr int TaskDisabledByUser = 1;
constexpr int TaskEnabled = 2;

// The completion handler of an asynchronous operation, which signals an event. It is
// agile, so the operation calls it on the thread the operation completes on.
class TCompletionHandler : public IUnknown {
public:
    explicit TCompletionHandler(const GUID& Interface) : Interface_(Interface)
    {
        if (!Done_) ThrowLastError("CreateEvent");
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID Id, void** Object) override
    {
        if (Id != __uuidof(IUnknown) && Id != Interface_ && Id != __uuidof(IAgileObject)) {
            *Object = nullptr;
            return E_NOINTERFACE;
        }
        *Object = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++References_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG Left = --References_;
        if (Left == 0) delete this;
        return Left;
    }
    // The handler's Invoke(operation, status), the first slot after IUnknown's.
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, int)
    {
        SetEvent(Done_.get());
        return S_OK;
    }

    HANDLE Done() const { return Done_.get(); }

private:
    const GUID Interface_;
    std::atomic<ULONG> References_{1};
    TUniqueHandle Done_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
};

// Waits for an asynchronous operation and reads its results. The wait lets a
// single-threaded apartment take incoming calls.
HRESULT Await(IStartupOperation& Operation, const GUID& Completion, void* Results)
{
    Microsoft::WRL::ComPtr<TCompletionHandler> Handler;
    Handler.Attach(new TCompletionHandler(Completion));
    const HRESULT Started = Operation.put_Completed(Handler.Get());
    if (FAILED(Started)) return Started;
    HANDLE Done = Handler->Done();
    DWORD Index = 0;
    CoWaitForMultipleHandles(0, INFINITE, 1, &Done, &Index);
    return Operation.GetResults(Results);
}

Microsoft::WRL::ComPtr<IStartupTaskStatics> StartupTaskStatics()
{
    Microsoft::WRL::ComPtr<IStartupTaskStatics> Statics;
    ThrowIfShortage(
        RoGetActivationFactory(
            Microsoft::WRL::Wrappers::HStringReference(L"Windows.ApplicationModel.Internal.StartupTaskInternal").Get(),
            IID_PPV_ARGS(&Statics)),
        "StartupTaskInternal");
    return Statics;
}

// Adds the startup tasks of the user's packaged apps: named and published as the package declares
// them, with the executable for a command line, and with the logo of the task's app. Read
// Square44x44Logo from the package's manifest, so apps hidden from the Start menu get it too.
void AddPackagedTasks(std::vector<TStartupRow>& Rows)
{
    using Microsoft::WRL::ComPtr;
    using Microsoft::WRL::Wrappers::HString;
    const auto Statics = StartupTaskStatics();
    ComPtr<IStartupOperation> Operation;
    ComPtr<IStartupTaskList> Tasks;
    UINT Count = 0;
    if (!Statics || !Succeeded(Statics->GetForCurrentUserAsync(&Operation), "GetForCurrentUserAsync") ||
        !Succeeded(Await(*Operation.Get(), TaskListCompletion, Tasks.GetAddressOf()), "GetForCurrentUserAsync") ||
        FAILED(Tasks->get_Size(&Count)))
        return;
    for (UINT Index = 0; Index < Count; ++Index) {
        ComPtr<IStartupTask> Task;
        HString Name, Publisher, UserModelId, Executable, FullName, Logo, TaskId;
        int State = 0;
        if (FAILED(Tasks->GetAt(Index, &Task)) || FAILED(Task->get_DisplayName(Name.GetAddressOf())) ||
            FAILED(Task->get_Publisher(Publisher.GetAddressOf())) ||
            FAILED(Task->get_AppUserModelId(UserModelId.GetAddressOf())) ||
            FAILED(Task->get_Executable(Executable.GetAddressOf())) ||
            FAILED(Task->get_PackageFullName(FullName.GetAddressOf())) || FAILED(Task->get_Logo(Logo.GetAddressOf())) ||
            FAILED(Task->get_State(&State)) || FAILED(Task->get_TaskId(TaskId.GetAddressOf())))
            continue;
        TStartupRow Row{};
        Row.EntryId =
            std::format(L"{}\\{}\\{}", PackagedSource, FullName.GetRawBuffer(nullptr), TaskId.GetRawBuffer(nullptr));
        Row.Name = Name.GetRawBuffer(nullptr);
        Row.Publisher = Publisher.GetRawBuffer(nullptr);
        Row.Enabled = State == TaskEnabled;
        Row.Impact = Row.Enabled ? TStartupImpact::NotMeasured : TStartupImpact::None;
        Row.Type = TStartupType::Package;
        Row.CommandLine = Executable.GetRawBuffer(nullptr);
        Row.Program = Row.CommandLine;
        INT64 DisabledTime = 0;
        if (!Row.Enabled && SUCCEEDED(Task->get_DisabledTime(&DisabledTime)))
            Row.DisabledTime = static_cast<std::uint64_t>(DisabledTime);
        const std::wstring_view AppUserModelId = UserModelId.GetRawBuffer(nullptr);
        Row.Logo = AppLogo(FullName.GetRawBuffer(nullptr), AppUserModelId.substr(AppUserModelId.find(L'!') + 1));
        if (Row.Logo.Empty()) Row.Logo = {{}, Logo.GetRawBuffer(nullptr)};
        Rows.push_back(std::move(Row));
    }
}

// Enables or disables a packaged app's startup task, named by the package's full name and
// the task's ID separated by a backslash.
TActionResult SetTaskEnabled(std::wstring_view Name, bool Enabled)
{
    using Microsoft::WRL::ComPtr;
    using Microsoft::WRL::Wrappers::HStringReference;
    const auto Separator = Name.find(L'\\');
    const std::wstring FullName(Name.substr(0, Separator)), TaskId(Name.substr(Separator + 1));
    const auto Statics = StartupTaskStatics();
    ComPtr<IStartupOperation> Found, Changed;
    ComPtr<IStartupTask> Task;
    int State = 0;
    if (!Statics ||
        FAILED(Statics->GetAsync(HStringReference(FullName.c_str()).Get(), HStringReference(TaskId.c_str()).Get(),
                                 &Found)) ||
        FAILED(Await(*Found.Get(), TaskCompletion, Task.GetAddressOf())))
        return TActionResult::Failed;
    if (!Task) return TActionResult::NotFound;
    const HRESULT Result = SUCCEEDED(Task->RequestSetStateAsync(Enabled ? TaskEnabled : TaskDisabledByUser, &Changed))
                               ? Await(*Changed.Get(), TaskStateCompletion, &State)
                               : E_FAIL;
    if (Result == E_ACCESSDENIED) return TActionResult::Denied;
    return SUCCEEDED(Result) ? TActionResult::Completed : TActionResult::Failed;
}

struct TSessionMemoryFreer {
    void operator()(void* Memory) const noexcept { WTSFreeMemory(Memory); }
};
template <class T>
using TSessionMemory = std::unique_ptr<T, TSessionMemoryFreer>;

struct TNetworkBufferFreer {
    void operator()(void* Buffer) const noexcept { NetApiBufferFree(Buffer); }
};

// One value of a session, null when it cannot be read, as for a session that just ended.
template <class T>
TSessionMemory<T> SessionValue(DWORD SessionId, WTS_INFO_CLASS Information)
{
    wchar_t* Value = nullptr;
    DWORD Size = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, SessionId, Information, &Value, &Size)) {
        ThrowIfShortage(GetLastError(), "WTSQuerySessionInformation");
        return nullptr;
    }
    return TSessionMemory<T>(reinterpret_cast<T*>(Value));
}

std::wstring SessionText(DWORD SessionId, WTS_INFO_CLASS Information)
{
    const auto Text = SessionValue<wchar_t>(SessionId, Information);
    return Text ? Text.get() : std::wstring();
}

bool IsRemoteSession(DWORD SessionId)
{
    const auto Remote = SessionValue<BOOLEAN>(SessionId, WTSIsRemoteSession);
    return Remote && *Remote != FALSE;
}

// The details of a local account at an information level, null for an account the computer does
// not know.
template <class T>
std::unique_ptr<T, TNetworkBufferFreer> AccountInformation(const std::wstring& UserName, DWORD Level)
{
    BYTE* Information = nullptr;
    ThrowIfShortage(static_cast<long>(NetUserGetInfo(nullptr, UserName.c_str(), Level, &Information)), "NetUserGetInfo");
    return std::unique_ptr<T, TNetworkBufferFreer>(reinterpret_cast<T*>(Information));
}

// The account picture Windows keeps for an account's SID, as the user tile store reports it.
std::wstring PicturePathOf(const std::wstring& Domain, const std::wstring& UserName)
{
    const auto Account = Domain.empty() ? UserName : Domain + L'\\' + UserName;
    std::array<std::byte, SECURITY_MAX_SID_SIZE> Sid{};
    DWORD SidSize = static_cast<DWORD>(Sid.size());
    std::array<wchar_t, 256> ReferencedDomain{};
    DWORD DomainSize = static_cast<DWORD>(ReferencedDomain.size());
    SID_NAME_USE Use{};
    if (!LookupAccountNameW(nullptr, Account.c_str(), Sid.data(), &SidSize, ReferencedDomain.data(), &DomainSize,
                            &Use)) {
        ThrowIfShortage(GetLastError(), "LookupAccountName");
        return {};
    }
    wchar_t* SidText = nullptr;
    if (!ConvertSidToStringSidW(Sid.data(), &SidText)) {
        ThrowIfShortage(GetLastError(), "ConvertSidToStringSid");
        return {};
    }
    const auto Key = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\") + SidText;
    LocalFree(SidText);
    std::array<wchar_t, MAX_PATH> Path{};
    DWORD Size = static_cast<DWORD>(Path.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, Key.c_str(), L"Image32", RRF_RT_REG_SZ, nullptr, Path.data(), &Size) !=
        ERROR_SUCCESS)
        return {};
    return Path.data();
}

} // namespace

std::vector<std::byte> ReadServiceConfig(SC_HANDLE Manager, const wchar_t* Name)
{
    std::vector<std::byte> Config;
    const TServiceHandle Service(OpenServiceW(Manager, Name, SERVICE_QUERY_CONFIG));
    if (!Service) {
        ThrowIfShortage(GetLastError(), "OpenService");
        return Config;
    }
    DWORD Needed = 0;
    if (!QueryServiceConfigW(Service.get(), nullptr, 0, &Needed) && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        Config.resize(Needed);
        if (QueryServiceConfigW(Service.get(), reinterpret_cast<QUERY_SERVICE_CONFIGW*>(Config.data()), Needed, &Needed))
            return Config;
    }
    ThrowIfShortage(GetLastError(), "QueryServiceConfig");
    return {};
}

TServiceCollector::TServiceCollector()
    : Manager_(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE)),
      Buffer_(64 * 1024)
{
    if (!Manager_) ThrowLastError("OpenSCManager");
}

TSharedRows<TServiceRow> TServiceCollector::Collect()
{
    std::vector<TServiceRow> Rows;
    DWORD Resume = 0;
    for (;;) {
        DWORD Needed = 0, Count = 0;
        const bool Complete =
            EnumServicesStatusExW(Manager_.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32 | SERVICE_USER_SERVICE,
                                  SERVICE_STATE_ALL,
                                  reinterpret_cast<BYTE*>(Buffer_.data()), static_cast<DWORD>(Buffer_.size()), &Needed,
                                  &Count, &Resume, nullptr) != FALSE;
        if (!Complete && GetLastError() != ERROR_MORE_DATA) ThrowLastError("EnumServicesStatusEx");
        const auto* Services = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(Buffer_.data());
        for (DWORD Index = 0; Index < Count; ++Index) {
            const auto& Service = Services[Index];
            const auto& Status = Service.ServiceStatusProcess;
            Rows.push_back(TServiceRow{Service.lpServiceName, Service.lpDisplayName, GroupOf(Service.lpServiceName),
                                       Status.dwProcessId, static_cast<TServiceStatus>(Status.dwCurrentState)});
        }
        if (Complete) break;
    }
    Latest_ = ShareRows(Latest_, std::move(Rows));
    return Latest_;
}

// The group is the argument after "-k" in the command line of services hosted by svchost.exe.
const std::wstring& TServiceCollector::GroupOf(const wchar_t* Name)
{
    const auto Known = Groups_.find(Name);
    if (Known != Groups_.end()) return Known->second;
    std::wstring Group;
    if (const auto Config = ReadServiceConfig(Manager_.get(), Name); !Config.empty()) {
        const auto& Query = *reinterpret_cast<const QUERY_SERVICE_CONFIGW*>(Config.data());
        if (Query.lpBinaryPathName) Group = SvchostGroup(Query.lpBinaryPathName);
    }
    return Groups_.emplace(Name, std::move(Group)).first->second;
}

TActionResult TServiceCollector::Control(std::wstring_view Name, TServiceCommand Command)
{
    const std::wstring ServiceName(Name);
    const DWORD Access = Command == TServiceCommand::Start  ? SERVICE_START
                         : Command == TServiceCommand::Stop ? SERVICE_STOP
                                                            : SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS;
    TServiceHandle Service(OpenServiceW(Manager_.get(), ServiceName.c_str(), Access));
    if (!Service) return ResultOfError(GetLastError());
    if (Command == TServiceCommand::Start) {
        if (!StartServiceW(Service.get(), 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
            return ResultOfError(GetLastError());
        return TActionResult::Completed;
    }
    SERVICE_STATUS Status{};
    if (!ControlService(Service.get(), SERVICE_CONTROL_STOP, &Status) && GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
        return ResultOfError(GetLastError());
    if (Command == TServiceCommand::Restart) StartWhenStopped(std::move(Service));
    return TActionResult::Completed;
}

TStartupCollector::TStartupCollector()
{
    for (const auto& Source : StartupSources) {
        Folders_.push_back(Source.Folder ? KnownFolderPath(*Source.Folder) : L"");
        if (Source.RunKey) Watch(Source.Root, Source.RunKey);
    }
    Watch(HKEY_CURRENT_USER, ApprovedPath);
    Watch(HKEY_LOCAL_MACHINE, ApprovedPath);
    Watch(HKEY_CURRENT_USER, PackageDataPath);
    for (const auto& Folder : Folders_) {
        if (Folder.empty()) continue;
        const auto Notification = FindFirstChangeNotificationW(
            Folder.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        if (Notification != INVALID_HANDLE_VALUE) FolderWatches_.emplace_back(Notification);
    }
}

// Keys that do not exist are not watched.
void TStartupCollector::Watch(HKEY Root, const wchar_t* Path)
{
    auto Key = OpenKey(Root, Path, KEY_NOTIFY);
    if (!Key) return;
    TUniqueHandle Event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!Event) ThrowLastError("CreateEvent");
    if (RegNotifyChangeKeyValue(Key.get(), TRUE,
                                REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC,
                                Event.get(), TRUE) != ERROR_SUCCESS)
        return;
    RegistryWatches_.push_back({std::move(Key), std::move(Event)});
}

// Whether a watched key or folder changed since the last call. Rearms the notifications
// that fired.
bool TStartupCollector::TakeChanges()
{
    bool Changed = false;
    for (const auto& Watch : RegistryWatches_)
        if (WaitForSingleObject(Watch.Event.get(), 0) == WAIT_OBJECT_0) {
            Changed = true;
            const auto Status = RegNotifyChangeKeyValue(
                Watch.Key.get(), TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC,
                Watch.Event.get(), TRUE);
            // The next call finds the event set and rearms the notification.
            if (IsResourceShortage(Status)) SetEvent(Watch.Event.get());
        }
    for (const auto& Watch : FolderWatches_)
        if (WaitForSingleObject(Watch.get(), 0) == WAIT_OBJECT_0) {
            Changed = true;
            FindNextChangeNotification(Watch.get());
        }
    return Changed;
}

TSharedRows<TStartupRow> TStartupCollector::Collect()
{
    Changed_ = TakeChanges() || Changed_;
    if (Changed_) {
        Latest_ = ShareRows(Latest_, Enumerate());
        Changed_ = false;
    }
    return Latest_;
}

std::vector<TStartupRow> TStartupCollector::Enumerate()
{
    std::vector<TStartupRow> Rows;
    for (std::size_t Index = 0; Index < StartupSources.size(); ++Index) {
        const auto& Source = StartupSources[Index];
        const auto Approved =
            OpenKey(Source.Root, std::format(L"{}\\{}", ApprovedPath, Source.ApprovedKey), KEY_QUERY_VALUE);
        // Adds the entry of a value or file that starts a command. The application drops an entry
        // whose state it cannot read and one without a command it can split, which includes empty
        // values and shortcuts it cannot read.
        const auto AddEntry = [&](const std::wstring& ItemName, TStartupType Type, const std::wstring& Crude) {
            const auto State = ReadApproval(Approved.get(), ItemName);
            const auto Command = Crude.empty() ? std::nullopt : SplitCommand(Crude);
            if (!State || !Command) return;
            TStartupRow Row{};
            Row.EntryId = std::format(L"{}\\{}", Index, ItemName);
            Row.Type = Type;
            Row.Program = Command->Program;
            Row.CommandLine = Command->Parameters.empty()
                                  ? std::format(L"\"{}\"", Command->Program)
                                  : std::format(L"\"{}\" {}", Command->Program, Command->Parameters);
            Row.ImagePath = ImageOf(Row.Program, Row.CommandLine);
            Describe(Row);
            Row.Enabled = (State->Flags & 1) == 0;
            if (!Row.Enabled)
                Row.DisabledTime = (static_cast<std::uint64_t>(State->DisabledTime.dwHighDateTime) << 32) |
                                   State->DisabledTime.dwLowDateTime;
            // Entries without measurements of a past startup have no impact when they are
            // disabled and an unmeasured one when they are enabled.
            Row.Impact = Row.Enabled ? TStartupImpact::NotMeasured : TStartupImpact::None;
            Row.MachineWide = Source.Root == HKEY_LOCAL_MACHINE;
            Rows.push_back(std::move(Row));
        };
        if (Source.RunKey) {
            const auto Run = OpenKey(Source.Root, Source.RunKey, KEY_QUERY_VALUE | Source.View);
            if (!Run) continue;
            DWORD NameCapacity = 0, DataCapacity = 0;
            RegQueryInfoKeyW(Run.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &NameCapacity,
                             &DataCapacity, nullptr, nullptr);
            std::wstring Name(NameCapacity + 1, L'\0');
            std::vector<wchar_t> Data(DataCapacity / sizeof(wchar_t) + 1);
            for (DWORD Value = 0;; ++Value) {
                auto NameLength = static_cast<DWORD>(Name.size());
                auto DataSize = static_cast<DWORD>(Data.size() * sizeof(wchar_t));
                DWORD Type = 0;
                const auto Status = RegEnumValueW(Run.get(), Value, Name.data(), &NameLength, nullptr, &Type,
                                                  reinterpret_cast<BYTE*>(Data.data()), &DataSize);
                if (Status != ERROR_SUCCESS) {
                    ThrowIfShortage(Status, "RegEnumValue");
                    break;
                }
                if (Type != REG_SZ && Type != REG_EXPAND_SZ) continue;
                std::wstring Command(Data.data(), wcsnlen(Data.data(), DataSize / sizeof(wchar_t)));
                // The application points the 32-bit Run key's program folder at the 32-bit one.
                if (Source.View == KEY_WOW64_32KEY && Command.starts_with(ProgramFilesPrefix))
                    Command.replace(0, ProgramFilesPrefix.size(), L"%ProgramFiles(x86)%\\");
                AddEntry(std::wstring(Name.data(), NameLength), TStartupType::Registry, Command);
            }
            continue;
        }
        const auto& Folder = Folders_[Index];
        if (Folder.empty()) continue;
        WIN32_FIND_DATAW File{};
        const auto Found = FindFirstFileW((Folder + L"\\*.*").c_str(), &File);
        if (Found == INVALID_HANDLE_VALUE) {
            ThrowIfShortage(GetLastError(), "FindFirstFile");
            continue;
        }
        const TFileSearch Search(Found);
        do {
            if (File.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) continue;
            if (CompareStringOrdinal(File.cFileName, -1, L"desktop.ini", -1, TRUE) == CSTR_EQUAL) continue;
            const std::wstring FileName = File.cFileName;
            const auto Path = Folder + L"\\" + FileName;
            // The application reads only files whose names end in .lnk in lower case as
            // shortcuts. Other files start themselves.
            AddEntry(FileName, TStartupType::Folder, FileName.ends_with(L".lnk") ? ShortcutCommand(Path) : Path);
        } while (FindNextFileW(Search.get(), &File));
        ThrowIfShortage(GetLastError(), "FindNextFile");
    }
    AddPackagedTasks(Rows);
    return Rows;
}

TActionResult TStartupCollector::SetEnabled(std::wstring_view EntryId, bool Enabled)
{
    const auto Separator = EntryId.find(L'\\');
    const auto Index = static_cast<std::size_t>(EntryId.front() - L'0');
    if (Separator != 1 || Index > PackagedSource) return TActionResult::NotFound;
    // Neither a packaged task's state nor a StartupApproved key that did not exist before
    // is watched.
    Changed_ = true;
    if (Index == PackagedSource) return SetTaskEnabled(EntryId.substr(Separator + 1), Enabled);
    const auto& Source = StartupSources[Index];
    const std::wstring ItemName(EntryId.substr(Separator + 1));
    HKEY Key = nullptr;
    const auto Status = RegCreateKeyExW(Source.Root, std::format(L"{}\\{}", ApprovedPath, Source.ApprovedKey).c_str(),
                                        0, nullptr, 0, KEY_SET_VALUE, nullptr, &Key, nullptr);
    if (Status != ERROR_SUCCESS) return ResultOfError(static_cast<DWORD>(Status));
    const TRegistryKey Approved(Key);
    TApprovedState State{Enabled ? 2u : 3u, {}};
    if (!Enabled) GetSystemTimeAsFileTime(&State.DisabledTime);
    const auto Written = RegSetValueExW(Approved.get(), ItemName.c_str(), 0, REG_BINARY,
                                        reinterpret_cast<const BYTE*>(&State), sizeof(State));
    if (Written != ERROR_SUCCESS) return ResultOfError(static_cast<DWORD>(Written));
    return TActionResult::Completed;
}

TSharedRows<TUserRow> TUserCollector::Collect()
{
    WTS_SESSION_INFOW* First = nullptr;
    DWORD Count = 0;
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &First, &Count))
        ThrowLastError("WTSEnumerateSessions");
    const TSessionMemory<WTS_SESSION_INFOW[]> Sessions(First);
    std::vector<TUserRow> Rows;
    for (DWORD Index = 0; Index < Count; ++Index) {
        const auto& Session = Sessions[Index];
        const auto State = Session.State;
        if (State != WTSActive && State != WTSConnected && State != WTSShadow && State != WTSDisconnected) continue;
        auto UserName = SessionText(Session.SessionId, WTSUserName);
        if (UserName.empty()) continue;
        const auto Status = State == WTSDisconnected ? TSessionStatus::Disconnected
                            : State == WTSShadow     ? TSessionStatus::Shadowing
                                                     : TSessionStatus::Active;
        auto Domain = SessionText(Session.SessionId, WTSDomainName);
        const auto& Account = AccountOf(Domain, UserName);
        Rows.push_back(TUserRow{Session.SessionId, std::move(UserName), Status, std::move(Domain), Account.FullName,
                                Account.InternetPrincipal, Session.pWinStationName ? Session.pWinStationName : L"",
                                SessionText(Session.SessionId, WTSClientName), IsRemoteSession(Session.SessionId),
                                Account.PicturePath});
    }
    Latest_ = ShareRows(Latest_, std::move(Rows));
    return Latest_;
}

// The full name and Microsoft account of a local account, which accounts the local computer does
// not know have neither.
const TUserCollector::TAccount& TUserCollector::AccountOf(const std::wstring& Domain, const std::wstring& UserName)
{
    const auto Id = Domain + L'\\' + UserName;
    if (const auto Known = Accounts_.find(Id); Known != Accounts_.end()) return Known->second;
    TAccount Account{.PicturePath = PicturePathOf(Domain, UserName)};
    if (const auto Local = AccountInformation<USER_INFO_10>(UserName, 10)) Account.FullName = Local->usri10_full_name;
    if (const auto Internet = AccountInformation<USER_INFO_24>(UserName, 24);
        Internet && Internet->usri24_internet_identity && Internet->usri24_internet_principal_name)
        Account.InternetPrincipal = Internet->usri24_internet_principal_name;
    return Accounts_.emplace(Id, std::move(Account)).first->second;
}

} // namespace TaskMambler
