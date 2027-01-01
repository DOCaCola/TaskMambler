#pragma once
#include "model/snapshot.hpp"
#include "model/task_actions.hpp"
#include "system/handles.hpp"
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace TaskMambler {

// The QUERY_SERVICE_CONFIGW of a service with its texts, empty when it cannot be read. Raises a
// shortage of resources.
std::vector<std::byte> ReadServiceConfig(SC_HANDLE Manager, const wchar_t* Name);

// Collects the services of the Services page from the service control manager. One
// enumeration per collection reads every service's state and process ID. The load order
// group, which needs a query per service, is read once per service.
class TServiceCollector {
public:
    TServiceCollector();

    TSharedRows<TServiceRow> Collect();
    // Starts, stops or restarts a service. Restart stops the service and starts it on a
    // thread pool thread once it has stopped.
    TActionResult Control(std::wstring_view Name, TServiceCommand Command);

private:
    const std::wstring& GroupOf(const wchar_t* Name);

    TServiceHandle Manager_;
    std::vector<std::byte> Buffer_;
    std::unordered_map<std::wstring, std::wstring> Groups_;
    TSharedRows<TServiceRow> Latest_;
};

// Collects the startup entries of the Startup page: the Run keys of the user and the machine and
// the two Startup folders, each with its state in Explorer's StartupApproved keys, and the
// startup tasks of the user's packaged apps. The entries are read again only when one of these
// keys or folders, the packaged apps' data or an entry's state through SetEnabled changes.
// Collect and SetEnabled wait for the packaged apps' startup tasks.
class TStartupCollector {
public:
    TStartupCollector();

    TSharedRows<TStartupRow> Collect();
    TActionResult SetEnabled(std::wstring_view EntryId, bool Enabled);

private:
    // A registry key or folder whose change makes the entries be read again.
    struct TRegistryWatch {
        TRegistryKey Key;
        TUniqueHandle Event;
    };

    void Watch(HKEY Root, const wchar_t* Path);
    bool TakeChanges();
    std::vector<TStartupRow> Enumerate();

    std::vector<TRegistryWatch> RegistryWatches_;
    std::vector<TChangeNotification> FolderWatches_;
    std::vector<std::wstring> Folders_;
    // Set when the entries must be read again without a notification, at first and after
    // a change of an entry's state.
    bool Changed_ = true;
    TSharedRows<TStartupRow> Latest_;
};

// Collects the signed-in user sessions of the Users page. The account details are looked
// up once per account.
class TUserCollector {
public:
    TSharedRows<TUserRow> Collect();

private:
    struct TAccount {
        std::wstring FullName, InternetPrincipal, PicturePath;
    };

    const TAccount& AccountOf(const std::wstring& Domain, const std::wstring& UserName);

    // By domain and account name.
    std::unordered_map<std::wstring, TAccount> Accounts_;
    TSharedRows<TUserRow> Latest_;
};

} // namespace TaskMambler
