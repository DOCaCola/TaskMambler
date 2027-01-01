#pragma once
#include "model/snapshot.hpp"
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace TaskMambler {

// The entries of a snapshot, as the Processes page and the compact view show them. The processes
// of a package share one entry wherever they run in the process tree, Notepad excepted, and that
// entry takes in only their descendants that run the image of their parent. Any other app process
// is a root, and its entry takes in its descendants whatever images they run, for example a
// browser with its helper processes. The walks stop at descendants that are roots themselves,
// belong to a package entry or are Explorer. A process keeps its entry when its parent ends.
// Every other process is an entry of its own. An entry also holds the windows of its processes
// and the services they host.
class TProcessTree {
public:
    struct TEntry {
        std::size_t Root;                     // index in the snapshot's processes, the first root of a package
        TProcessGroup Group;                  // the first group of its processes: Apps before Background before Windows
        std::size_t FirstMember, MemberCount; // range in the members, the root included
        std::size_t FirstWindow, WindowCount; // range in the windows
        std::size_t FirstService, ServiceCount; // range in the services
    };

    // Rebuilds the entries of a snapshot, reusing the buffers of the previous one.
    void Build(const TSnapshot& Snapshot);

    const std::vector<TEntry>& Entries() const { return Entries_; }
    // The snapshot indices of an entry's processes. The caller may reorder them.
    std::span<std::size_t> Members(const TEntry& Entry)
    {
        return std::span(Members_).subspan(Entry.FirstMember, Entry.MemberCount);
    }
    std::span<const std::size_t> Members(const TEntry& Entry) const
    {
        return std::span(Members_).subspan(Entry.FirstMember, Entry.MemberCount);
    }
    // The snapshot indices of an entry's windows.
    std::span<const std::size_t> Windows(const TEntry& Entry) const
    {
        return std::span(WindowMembers_).subspan(Entry.FirstWindow, Entry.WindowCount);
    }
    // The snapshot indices of the services that an entry's processes host, the ones that
    // are not stopped. The caller may reorder them.
    std::span<std::size_t> Services(const TEntry& Entry)
    {
        return std::span(ServiceMembers_).subspan(Entry.FirstService, Entry.ServiceCount);
    }
    std::span<const std::size_t> Services(const TEntry& Entry) const
    {
        return std::span(ServiceMembers_).subspan(Entry.FirstService, Entry.ServiceCount);
    }
    std::size_t RootOf(std::size_t Process) const { return RootOf_[Process]; }
    std::size_t EntryOf(std::size_t Process) const { return EntryOf_[Process]; }
    std::optional<std::size_t> FindProcessId(std::uint32_t ProcessId) const;
    std::optional<std::size_t> FindProcessKey(std::uint64_t Key) const;

private:
    void Attach(const TSnapshot& Snapshot, std::size_t Process, std::size_t Entry, bool SameImage);

    // Lookups into the snapshot's processes, sorted by process ID and by key.
    std::vector<std::pair<std::uint32_t, std::size_t>> ByProcessId_;
    std::vector<std::pair<std::uint64_t, std::size_t>> ByKey_;
    // The parent and child of every parent link, sorted by parent. A link needs the
    // parent to have started before the child, which rules out reused process IDs.
    std::vector<std::pair<std::size_t, std::size_t>> Links_;
    // Per snapshot process: whether its parent is in the snapshot and started before it.
    std::vector<bool> HasParent_;
    // The process keys of the previous snapshot's entries with several processes and the
    // keys of their roots, sorted, so that a process whose parent ended keeps its entry.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> PreviousRoots_;
    // Per snapshot process: the root of its entry and the entry.
    std::vector<std::size_t> RootOf_, EntryOf_;
    std::vector<std::size_t> Pending_;
    // Per snapshot window: its entry.
    std::vector<std::size_t> WindowEntry_;
    // The hosted services by snapshot index, with their entries.
    std::vector<std::pair<std::size_t, std::size_t>> HostedServices_;
    std::vector<TEntry> Entries_;
    std::vector<std::size_t> Members_, WindowMembers_, ServiceMembers_;
};

// The names that process rows and entries show before their counts. A process shows its caption
// from TMonitorModel::ProcessCaptions, if it has one, else its name. The aggregated entry of a
// packaged app shows the app's Start menu name. The application shows an entry that is not
// aggregated as the row of its process, so it shows the process's name, and any other entry shows
// its root's name.
std::wstring_view ProcessName(const TSnapshot& Snapshot, std::span<const std::wstring_view> Captions,
                              std::size_t Process);
std::wstring_view EntryName(const TSnapshot& Snapshot, std::span<const std::wstring_view> Captions,
                            const TProcessTree::TEntry& Entry);
// The name of a process row below an aggregated entry. The application names a WebView2 process
// of an app after the app's entry, without the entry's 32-bit mark when the WebView2 process is
// 64-bit, and any other process as ProcessName does.
std::wstring_view MemberName(const TSnapshot& Snapshot, std::span<const std::wstring_view> Captions,
                             const TProcessTree::TEntry& Entry, std::size_t Process);

// Whether the application shows an entry as an app whose processes are its rows: an entry of
// several processes, or of one process of a packaged app in an immersive UI context. The
// application shows any other entry as the row of its process, a single process of a packaged
// desktop app such as Notepad included.
bool Aggregated(const TSnapshot& Snapshot, const TProcessTree::TEntry& Entry);

} // namespace TaskMambler
