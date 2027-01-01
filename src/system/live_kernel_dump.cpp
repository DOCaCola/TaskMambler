#include "system/live_kernel_dump.hpp"
#include "system/handles.hpp"
#include <aclapi.h>
#include <shlobj_core.h>
#include <winternl.h>
#include <array>
#include <filesystem>
#include <string>
#include <system_error>

// Runs a kernel debugger command. ntdll exports it, and no SDK header declares it.
extern "C" NTSTATUS NTAPI NtSystemDebugControl(ULONG Command, PVOID InputBuffer, ULONG InputBufferLength,
                                               PVOID OutputBuffer, ULONG OutputBufferLength, PULONG ReturnLength);

namespace TaskMambler::LiveKernelDump {
namespace {

// SYSDBG_COMMAND SysDbgGetLiveKernelDump and its control blocks in the x64 layout of the
// Windows 10 and 11 kernels.
constexpr ULONG SysDbgGetLiveKernelDump = 37;

struct TSelectiveControl {
    ULONG Version;
    ULONG Size;
    ULONGLONG Flags;
    ULONGLONG Reserved[4];
};
static_assert(sizeof(TSelectiveControl) == 0x30);

struct TControl {
    ULONG Version;
    ULONG BugCheckCode;
    ULONG_PTR BugCheckParameters[4];
    HANDLE DumpFileHandle;
    HANDLE CancelEventHandle;
    ULONG Flags;
    ULONG AddPagesControl;
    TSelectiveControl* SelectiveControl;
};
static_assert(sizeof(TControl) == 0x48);

// TControl::Flags.
constexpr ULONG IncludeUserSpaceMemoryPages = 0x4;
constexpr ULONG AbortIfMemoryPressure = 0x8;
constexpr ULONG SelectiveDump = 0x10;
// TControl::AddPagesControl.
constexpr ULONG HypervisorPages = 0x1;
constexpr ULONG NonEssentialHypervisorPages = 0x2;

// Live dump folder registered for Disk Cleanup.
constexpr wchar_t DumpFolderEntry[] = L"%LOCALAPPDATA%\\Microsoft\\Windows\\TaskManager\\LiveKernelDumps";

std::int32_t HresultOfLastError()
{
    return HRESULT_FROM_WIN32(GetLastError());
}

// The protection of its dump folder and files: only Administrators and the system have access,
// and the parent's permissions are not inherited. Returns a Win32 error code.
DWORD Protect(HANDLE Object)
{
    std::array<std::array<std::byte, SECURITY_MAX_SID_SIZE>, 2> Sids{};
    constexpr std::array<WELL_KNOWN_SID_TYPE, 2> SidTypes{WinBuiltinAdministratorsSid, WinLocalSystemSid};
    std::array<EXPLICIT_ACCESS_W, 2> Entries{};
    for (std::size_t Index = 0; Index < Entries.size(); ++Index) {
        DWORD Size = static_cast<DWORD>(Sids[Index].size());
        if (!CreateWellKnownSid(SidTypes[Index], nullptr, Sids[Index].data(), &Size)) return GetLastError();
        auto& Entry = Entries[Index];
        Entry.grfAccessPermissions = GENERIC_ALL | WRITE_DAC | WRITE_OWNER | DELETE;
        Entry.grfAccessMode = SET_ACCESS;
        Entry.grfInheritance = NO_INHERITANCE;
        Entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        Entry.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        Entry.Trustee.ptstrName = reinterpret_cast<LPWSTR>(Sids[Index].data());
    }
    PACL Acl = nullptr;
    if (const auto Error = SetEntriesInAclW(static_cast<ULONG>(Entries.size()), Entries.data(), nullptr, &Acl))
        return Error;
    const auto Error = SetSecurityInfo(Object, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                       nullptr, nullptr, Acl, nullptr);
    LocalFree(Acl);
    return Error;
}

// The application lists its dump folder among the folders Disk Cleanup's Temporary files empties,
// and does not write a dump when that fails. Returns an HRESULT.
std::int32_t ListForDiskCleanup()
{
    HKEY Opened = nullptr;
    if (const auto Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                         L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VolumeCaches\\Temporary Files",
                                         0, KEY_READ | KEY_SET_VALUE, &Opened))
        return HRESULT_FROM_WIN32(Error);
    const TRegistryKey Key(Opened);
    DWORD Size = 0;
    constexpr DWORD Flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND;
    if (const auto Error = RegGetValueW(Key.get(), nullptr, L"Folder", Flags, nullptr, nullptr, &Size))
        return HRESULT_FROM_WIN32(Error);
    std::wstring Folders(Size / sizeof(wchar_t), L'\0');
    if (const auto Error = RegGetValueW(Key.get(), nullptr, L"Folder", Flags, nullptr, Folders.data(), &Size))
        return HRESULT_FROM_WIN32(Error);
    Folders.resize(wcslen(Folders.c_str()));
    if (Folders.find(DumpFolderEntry) != std::wstring::npos) return S_OK;
    Folders += L'|';
    Folders += DumpFolderEntry;
    return HRESULT_FROM_WIN32(RegSetValueExW(Key.get(), L"Folder", 0, REG_EXPAND_SZ,
                                             reinterpret_cast<const BYTE*>(Folders.c_str()),
                                             static_cast<DWORD>((Folders.size() + 1) * sizeof(wchar_t))));
}

// Creates the dump folder and protects it when it is new. Create the parent folder too if needed.
// Returns an HRESULT.
std::int32_t CreateDumpFolder(const std::filesystem::path& Folder)
{
    std::error_code Error;
    std::filesystem::create_directories(Folder.parent_path(), Error);
    if (Error) return HRESULT_FROM_WIN32(static_cast<DWORD>(Error.value()));
    if (!CreateDirectoryW(Folder.c_str(), nullptr))
        return GetLastError() == ERROR_ALREADY_EXISTS ? S_OK : HresultOfLastError();
    // SetSecurityInfo reads the folder's security before it protects the new DACL.
    const auto Opened = CreateFileW(Folder.c_str(), READ_CONTROL | WRITE_DAC, 0, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (Opened == INVALID_HANDLE_VALUE) return HresultOfLastError();
    const TUniqueHandle Handle(Opened);
    return HRESULT_FROM_WIN32(Protect(Handle.get()));
}

void DeleteByHandle(HANDLE File)
{
    FILE_DISPOSITION_INFO Disposition{TRUE};
    SetFileInformationByHandle(File, FileDispositionInfo, &Disposition, sizeof(Disposition));
}

class TLiveKernelDump final : public ILiveKernelDump {
public:
    TLiveKernelDump(std::wstring Path, TUniqueHandle File, TUniqueHandle CancelEvent)
        : Path_(std::move(Path)), File_(std::move(File)), CancelEvent_(std::move(CancelEvent))
    {
    }

    const std::wstring& Path() const override { return Path_; }

    // The control block: version 2, no bug check code, so the kernel uses its live dump code, and
    // for a kernel stacks dump a selective control whose flags the application leaves at zero.
    std::int32_t Capture(TLiveDumpKind Kind, const TLiveDumpSettings& Settings) override
    {
        ResetEvent(CancelEvent_.get());
        TSelectiveControl Selective{};
        TControl Control{};
        Control.Version = 2;
        Control.DumpFileHandle = File_.get();
        Control.CancelEventHandle = CancelEvent_.get();
        if (Settings.UserPages) Control.Flags |= IncludeUserSpaceMemoryPages;
        if (Settings.AbortOnMemoryPressure) Control.Flags |= AbortIfMemoryPressure;
        if (Kind == TLiveDumpKind::KernelStacks) {
            Selective.Version = 1;
            Selective.Size = sizeof(Selective);
            Control.Flags |= SelectiveDump;
            Control.SelectiveControl = &Selective;
        } else if (Settings.HypervisorPages) {
            Control.AddPagesControl =
                HypervisorPages | (Settings.NonEssentialHypervisorPages ? NonEssentialHypervisorPages : 0);
        }
        return NtSystemDebugControl(SysDbgGetLiveKernelDump, &Control, sizeof(Control), nullptr, 0, nullptr);
    }

    void Cancel() override { SetEvent(CancelEvent_.get()); }

    void Discard() override { DeleteByHandle(File_.get()); }

private:
    std::wstring Path_;
    TUniqueHandle File_;
    TUniqueHandle CancelEvent_;
};

} // namespace

bool Disabled()
{
    DWORD Maximum = 0;
    DWORD Size = sizeof(Maximum);
    return RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\CrashControl\\FullLiveKernelReports",
                        L"FullLiveReportsMax", RRF_RT_REG_DWORD, nullptr, &Maximum, &Size) == ERROR_SUCCESS &&
           Maximum == 0;
}

bool EnableDebugPrivilege()
{
    HANDLE Opened = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Opened)) return false;
    const TUniqueHandle Token(Opened);
    TOKEN_PRIVILEGES Privileges{};
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &Privileges.Privileges[0].Luid)) return false;
    return AdjustTokenPrivileges(Token.get(), FALSE, &Privileges, sizeof(Privileges), nullptr, nullptr) &&
           GetLastError() == ERROR_SUCCESS;
}

std::unique_ptr<ILiveKernelDump> Create(std::int32_t& Error)
{
    PWSTR LocalAppData = nullptr;
    Error = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &LocalAppData);
    if (FAILED(Error)) return nullptr;
    const auto Folder = std::filesystem::path(LocalAppData) / L"Microsoft\\Windows\\TaskManager\\LiveKernelDumps";
    CoTaskMemFree(LocalAppData);
    Error = ListForDiskCleanup();
    if (FAILED(Error)) return nullptr;
    Error = CreateDumpFolder(Folder);
    if (FAILED(Error)) return nullptr;
    // The application numbers further dumps as Windows numbers copies: livedump (2).DMP.
    std::array<wchar_t, MAX_PATH> Path{};
    if (!PathYetAnotherMakeUniqueName(Path.data(), (Folder / L"livedump.DMP").c_str(), nullptr, nullptr)) {
        Error = HresultOfLastError();
        return nullptr;
    }
    const auto Created = CreateFileW(Path.data(), GENERIC_WRITE | DELETE | WRITE_DAC | FILE_READ_DATA, 0, nullptr,
                                     CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (Created == INVALID_HANDLE_VALUE) {
        Error = HresultOfLastError();
        return nullptr;
    }
    TUniqueHandle File(Created);
    if (const auto Denied = Protect(File.get())) {
        DeleteByHandle(File.get());
        Error = HRESULT_FROM_WIN32(Denied);
        return nullptr;
    }
    // The cancel event resets itself when the kernel sees it.
    TUniqueHandle CancelEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!CancelEvent) {
        Error = HresultOfLastError();
        DeleteByHandle(File.get());
        return nullptr;
    }
    Error = S_OK;
    return std::make_unique<TLiveKernelDump>(Path.data(), std::move(File), std::move(CancelEvent));
}

} // namespace TaskMambler::LiveKernelDump
