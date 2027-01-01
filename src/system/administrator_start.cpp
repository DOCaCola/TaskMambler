#include "system/administrator_start.hpp"
#include "system/standard_access.hpp"
#include "system/task_manager.hpp"
#include "system/windows_system.hpp"
#include <sddl.h>
#include <shlobj.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <array>
#include <filesystem>
#include <format>
#include <new>
#include <optional>
#include <span>

namespace TaskMambler {
namespace {

using Microsoft::WRL::ComPtr;

constexpr auto RegistrationKey = LR"(SOFTWARE\TaskMambler\AdministratorStart)";
constexpr auto NoTimeLimit = L"PT0S";
constexpr DWORD OpenTimeout = 10000;
constexpr DWORD OpenInterval = 20;

class TBstr {
public:
    TBstr() = default;
    explicit TBstr(const std::wstring& Text) : Text_(SysAllocStringLen(Text.data(), static_cast<UINT>(Text.size())))
    {
        if (!Text_) throw std::bad_alloc();
    }
    TBstr(const TBstr&) = delete;
    TBstr& operator=(const TBstr&) = delete;
    ~TBstr() { SysFreeString(Text_); }
    BSTR Get() const { return Text_; }
    BSTR* Put() { return &Text_; }
    std::wstring Value() const { return {Text_, SysStringLen(Text_)}; }

private:
    BSTR Text_ = nullptr;
};

void ThrowIfFailed(HRESULT Result, const char* Operation)
{
    if (FAILED(Result)) throw std::system_error(Result, std::system_category(), Operation);
}

std::wstring TaskName()
{
    return L"Task Mambler administrator start " + CurrentAccountId();
}

ComPtr<ITaskService> Connect()
{
    ComPtr<ITaskService> Service;
    ThrowIfFailed(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Service)),
                  "Task Scheduler");
    const VARIANT None{};
    ThrowIfFailed(Service->Connect(None, None, None, None), "ITaskService::Connect");
    return Service;
}

ComPtr<ITaskFolder> RootFolder(ITaskService& Service)
{
    ComPtr<ITaskFolder> Folder;
    ThrowIfFailed(Service.GetFolder(TBstr(L"\\").Get(), &Folder), "ITaskService::GetFolder");
    return Folder;
}

// Null when there is no task of that name.
ComPtr<IRegisteredTask> FindTask(ITaskFolder& Folder)
{
    ComPtr<IRegisteredTask> Task;
    const auto Result = Folder.GetTask(TBstr(TaskName()).Get(), &Task);
    if (Result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return nullptr;
    ThrowIfFailed(Result, "ITaskFolder::GetTask");
    return Task;
}

TAdministratorStart StateOf(IRegisteredTask& Task, bool Registered)
{
    using enum TAdministratorStart;
    // Only administrators can create a task that the Administrators group owns, and only they
    // can change it afterwards.
    TBstr Owner;
    ThrowIfFailed(Task.GetSecurityDescriptor(OWNER_SECURITY_INFORMATION, Owner.Put()), "GetSecurityDescriptor");
    if (Owner.Value() != L"O:BA") return Foreign;

    ComPtr<ITaskDefinition> Definition;
    ThrowIfFailed(Task.get_Definition(&Definition), "IRegisteredTask::get_Definition");
    ComPtr<IActionCollection> Actions;
    ThrowIfFailed(Definition->get_Actions(&Actions), "ITaskDefinition::get_Actions");
    LONG Count = 0;
    ThrowIfFailed(Actions->get_Count(&Count), "IActionCollection::get_Count");
    if (Count != 1) return Foreign;
    ComPtr<IAction> Action;
    ThrowIfFailed(Actions->get_Item(1, &Action), "IActionCollection::get_Item");
    ComPtr<IExecAction> Execute;
    if (FAILED(Action.As(&Execute))) return Foreign;
    TBstr Path, Arguments;
    ThrowIfFailed(Execute->get_Path(Path.Put()), "IExecAction::get_Path");
    ThrowIfFailed(Execute->get_Arguments(Arguments.Put()), "IExecAction::get_Arguments");
    if (TaskManagerOwner(Path.Value(), CurrentExecutablePath()) != TTaskManagerDefault::ThisCopy) return Foreign;

    ComPtr<IPrincipal> Principal;
    ThrowIfFailed(Definition->get_Principal(&Principal), "ITaskDefinition::get_Principal");
    TASK_RUNLEVEL_TYPE Level{};
    ThrowIfFailed(Principal->get_RunLevel(&Level), "IPrincipal::get_RunLevel");
    TASK_LOGON_TYPE Logon{};
    ThrowIfFailed(Principal->get_LogonType(&Logon), "IPrincipal::get_LogonType");
    ComPtr<ITriggerCollection> Triggers;
    ThrowIfFailed(Definition->get_Triggers(&Triggers), "ITaskDefinition::get_Triggers");
    ThrowIfFailed(Triggers->get_Count(&Count), "ITriggerCollection::get_Count");
    ComPtr<ITaskSettings> Settings;
    ThrowIfFailed(Definition->get_Settings(&Settings), "ITaskDefinition::get_Settings");
    TBstr Limit;
    ThrowIfFailed(Settings->get_ExecutionTimeLimit(Limit.Put()), "ITaskSettings::get_ExecutionTimeLimit");
    VARIANT_BOOL Enabled = VARIANT_FALSE;
    ThrowIfFailed(Task.get_Enabled(&Enabled), "IRegisteredTask::get_Enabled");
    return Registered && Enabled && Level == TASK_RUNLEVEL_HIGHEST && Logon == TASK_LOGON_INTERACTIVE_TOKEN &&
                   Count == 0 && Limit.Value() == NoTimeLimit && Arguments.Value() == AdministratorStartArguments
               ? On : Broken;
}

TAdministratorStart ReadState(ITaskFolder& Folder)
{
    const bool Registered = AdministratorStartRegistered();
    const auto Task = FindTask(Folder);
    if (!Task) return Registered ? TAdministratorStart::Broken : TAdministratorStart::Off;
    return StateOf(*Task.Get(), Registered);
}

void CreateTask(ITaskService& Service, ITaskFolder& Folder)
{
    ComPtr<ITaskDefinition> Definition;
    ThrowIfFailed(Service.NewTask(0, &Definition), "ITaskService::NewTask");

    ComPtr<IRegistrationInfo> Information;
    ThrowIfFailed(Definition->get_RegistrationInfo(&Information), "ITaskDefinition::get_RegistrationInfo");
    ThrowIfFailed(Information->put_Description(
                      TBstr(L"Opens Task Mambler with administrator rights when the user starts it. "
                            L"Turn this off in Task Mambler under Preferences > Advanced.").Get()),
                  "IRegistrationInfo::put_Description");

    const TBstr Account(CurrentAccountId());
    ComPtr<IPrincipal> Principal;
    ThrowIfFailed(Definition->get_Principal(&Principal), "ITaskDefinition::get_Principal");
    ThrowIfFailed(Principal->put_UserId(Account.Get()), "IPrincipal::put_UserId");
    ThrowIfFailed(Principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN), "IPrincipal::put_LogonType");
    ThrowIfFailed(Principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST), "IPrincipal::put_RunLevel");

    // The defaults suit background work: they end a task after three days, keep it from starting
    // on battery power and run it below normal priority.
    ComPtr<ITaskSettings> Settings;
    ThrowIfFailed(Definition->get_Settings(&Settings), "ITaskDefinition::get_Settings");
    ThrowIfFailed(Settings->put_ExecutionTimeLimit(TBstr(NoTimeLimit).Get()), "put_ExecutionTimeLimit");
    ThrowIfFailed(Settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE), "put_DisallowStartIfOnBatteries");
    ThrowIfFailed(Settings->put_StopIfGoingOnBatteries(VARIANT_FALSE), "put_StopIfGoingOnBatteries");
    ThrowIfFailed(Settings->put_Priority(4), "put_Priority");
    // TSingleInstance decides whether a start opens a window.
    ThrowIfFailed(Settings->put_MultipleInstances(TASK_INSTANCES_PARALLEL), "put_MultipleInstances");

    ComPtr<IActionCollection> Actions;
    ThrowIfFailed(Definition->get_Actions(&Actions), "ITaskDefinition::get_Actions");
    ComPtr<IAction> Action;
    ThrowIfFailed(Actions->Create(TASK_ACTION_EXEC, &Action), "IActionCollection::Create");
    ComPtr<IExecAction> Execute;
    ThrowIfFailed(Action.As(&Execute), "IExecAction");
    ThrowIfFailed(Execute->put_Path(TBstr(L'"' + CurrentExecutablePath() + L'"').Get()), "IExecAction::put_Path");
    ThrowIfFailed(Execute->put_Arguments(TBstr(AdministratorStartArguments).Get()), "IExecAction::put_Arguments");

    // The account may read and run the task. Only administrators may change it.
    const TBstr Security(std::format(L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;GRGX;;;{})", CurrentAccountId()));
    VARIANT User{}, SecurityText{};
    User.vt = SecurityText.vt = VT_BSTR;
    User.bstrVal = Account.Get();
    SecurityText.bstrVal = Security.Get();
    ComPtr<IRegisteredTask> Task;
    // TASK_CREATE refuses to replace a task that appeared since the check.
    ThrowIfFailed(Folder.RegisterTaskDefinition(TBstr(TaskName()).Get(), Definition.Get(), TASK_CREATE, User, VARIANT{},
                                                TASK_LOGON_INTERACTIVE_TOKEN, SecurityText, &Task),
                  "ITaskFolder::RegisterTaskDefinition");
}

DWORD WriteRegistration()
{
    const auto Path = CurrentExecutablePath();
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, RegistrationKey, CurrentAccountId().c_str(), REG_SZ, Path.c_str(),
                           static_cast<DWORD>((Path.size() + 1) * sizeof(wchar_t)));
}

DWORD RemoveRegistration()
{
    const auto Error = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, RegistrationKey, CurrentAccountId().c_str());
    return Error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : Error;
}

// Whether Windows refuses every one of the rights to the calling thread.
bool AllDenied(const std::filesystem::path& Path, std::span<const DWORD> Rights)
{
    for (const auto Right : Rights) {
        const auto Handle = CreateFileW(Path.c_str(), Right, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (Handle != INVALID_HANDLE_VALUE) {
            CloseHandle(Handle);
            return false;
        }
        if (GetLastError() != ERROR_ACCESS_DENIED) return false;
    }
    return true;
}

// Whether the account needs elevation to replace this executable. A program without
// administrator rights could otherwise put its own code into the approved task.
bool IsProtectedCopy()
{
    PWSTR Known = nullptr;
    const auto Result = SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &Known);
    const std::filesystem::path ProgramFiles(SUCCEEDED(Result) ? Known : L"");
    CoTaskMemFree(Known);
    ThrowIfFailed(Result, "SHGetKnownFolderPath(FOLDERID_ProgramFiles)");

    const std::filesystem::path Executable = CurrentExecutablePath();
    std::optional<TStandardUserAccess> Access;
    if (RunsAsAdministrator()) Access.emplace();
    constexpr std::array<DWORD, 5> FileRights{FILE_WRITE_DATA, FILE_APPEND_DATA, DELETE, WRITE_DAC, WRITE_OWNER};
    if (!AllDenied(Executable, FileRights)) return false;
    constexpr std::array<DWORD, 6> FolderRights{FILE_ADD_FILE, FILE_ADD_SUBDIRECTORY, FILE_DELETE_CHILD,
                                               DELETE,        WRITE_DAC,             WRITE_OWNER};
    for (auto Folder = Executable.parent_path(); Folder != Folder.parent_path(); Folder = Folder.parent_path()) {
        if (_wcsicmp(Folder.c_str(), ProgramFiles.c_str()) == 0) return true;
        if (!AllDenied(Folder, FolderRights)) return false;
    }
    return false;
}

} // namespace

std::wstring CurrentAccountId()
{
    HANDLE Opened = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Opened)) ThrowLastError("OpenProcessToken");
    const TUniqueHandle Token(Opened);
    alignas(TOKEN_USER) std::array<std::byte, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> User{};
    DWORD Length = 0;
    if (!GetTokenInformation(Token.get(), TokenUser, User.data(), static_cast<DWORD>(User.size()), &Length))
        ThrowLastError("GetTokenInformation(TokenUser)");
    wchar_t* Text = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(User.data())->User.Sid, &Text))
        ThrowLastError("ConvertSidToStringSidW");
    std::wstring Result(Text);
    LocalFree(Text);
    return Result;
}

bool AdministratorStartRegistered()
{
    std::wstring Path(32768, L'\0');
    auto Size = static_cast<DWORD>(Path.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, RegistrationKey, CurrentAccountId().c_str(), RRF_RT_REG_SZ, nullptr,
                     Path.data(), &Size) != ERROR_SUCCESS)
        return false;
    return _wcsicmp(Path.c_str(), CurrentExecutablePath().c_str()) == 0;
}

TAdministratorStart ReadAdministratorStart()
{
    try {
        const auto Service = Connect();
        return ReadState(*RootFolder(*Service.Get()).Get());
    } catch (const std::system_error&) {
        return TAdministratorStart::Unknown;
    }
}

TAdministratorStartLimit AdministratorStartLimit()
{
    HANDLE Opened = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Opened)) ThrowLastError("OpenProcessToken");
    const TUniqueHandle Token(Opened);
    // Only administrators under User Account Control have a second token to start with.
    TOKEN_ELEVATION_TYPE Type{};
    DWORD Length = 0;
    if (!GetTokenInformation(Token.get(), TokenElevationType, &Type, sizeof(Type), &Length))
        ThrowLastError("GetTokenInformation(TokenElevationType)");
    if (Type == TokenElevationTypeDefault) return TAdministratorStartLimit::Account;
    return IsProtectedCopy() ? TAdministratorStartLimit::None : TAdministratorStartLimit::UnprotectedCopy;
}

HRESULT ChangeAdministratorStart(bool Enable)
{
    using enum TAdministratorStart;
    try {
        const auto Service = Connect();
        const auto Folder = RootFolder(*Service.Get());
        const auto State = ReadState(*Folder.Get());
        if (Enable) {
            if (State != Off) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            if (AdministratorStartLimit() != TAdministratorStartLimit::None)
                return HRESULT_FROM_WIN32(ERROR_ACCESS_DISABLED_BY_POLICY);
            if (const auto Error = WriteRegistration()) return HRESULT_FROM_WIN32(Error);
            try {
                CreateTask(*Service.Get(), *Folder.Get());
            } catch (...) {
                RemoveRegistration();
                throw;
            }
            return ReadState(*Folder.Get()) == On ? S_OK : HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        }
        if (State != On && State != Broken) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        if (FindTask(*Folder.Get()))
            ThrowIfFailed(Folder->DeleteTask(TBstr(TaskName()).Get(), 0), "ITaskFolder::DeleteTask");
        if (const auto Error = RemoveRegistration()) return HRESULT_FROM_WIN32(Error);
        return ReadState(*Folder.Get()) == Off ? S_OK : HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    } catch (const std::system_error& Error) {
        return HRESULT_FROM_WIN32(static_cast<DWORD>(Error.code().value()));
    }
}

HRESULT RunAdministratorStart(const std::wstring& Page, const std::wstring& Chord,
                              const std::function<bool()>& Opened)
{
    try {
        const auto Service = Connect();
        const auto Folder = RootFolder(*Service.Get());
        const auto Task = FindTask(*Folder.Get());
        if (!Task) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        if (StateOf(*Task.Get(), true) != TAdministratorStart::On) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);

        DWORD Session = 0;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &Session)) ThrowLastError("ProcessIdToSessionId");
        VARIANT Words{};
        Words.vt = VT_ARRAY | VT_BSTR;
        Words.parray = SafeArrayCreateVector(VT_BSTR, 0, 2);
        if (!Words.parray) return E_OUTOFMEMORY;
        LONG Index = 0;
        auto Result = SafeArrayPutElement(Words.parray, &Index, TBstr(Page).Get());
        Index = 1;
        if (SUCCEEDED(Result)) Result = SafeArrayPutElement(Words.parray, &Index, TBstr(Chord).Get());
        ComPtr<IRunningTask> Running;
        if (SUCCEEDED(Result))
            Result = Task->RunEx(Words, TASK_RUN_USE_SESSION_ID, static_cast<LONG>(Session), nullptr, &Running);
        VariantClear(&Words);
        ThrowIfFailed(Result, "IRegisteredTask::RunEx");

        const auto Deadline = GetTickCount64() + OpenTimeout;
        while (!Opened()) {
            // The task can end because another start opened the window.
            if (Running->Refresh() == SCHED_E_TASK_NOT_RUNNING) return Opened() ? S_OK : SCHED_E_TASK_NOT_RUNNING;
            if (GetTickCount64() >= Deadline) {
                // A window that opened later would come on top of the user's next choice, and the
                // hanging start would keep holding up others.
                ThrowIfFailed(Running->Stop(), "IRunningTask::Stop");
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
            Sleep(OpenInterval);
        }
        return S_OK;
    } catch (const std::system_error& Error) {
        return HRESULT_FROM_WIN32(static_cast<DWORD>(Error.code().value()));
    }
}

} // namespace TaskMambler
