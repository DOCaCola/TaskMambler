#include "model/process_tree.hpp"
#include "model/ui_text.hpp"
#include <windows.h>
#include <algorithm>
#include <stdexcept>

namespace TaskMambler {
namespace {

constexpr std::size_t NoEntry = static_cast<std::size_t>(-1);

bool ImageIs(const TProcessRow& Process, std::wstring_view ImageName)
{
    return CompareStringOrdinal(Process.Text->ImageName.c_str(), static_cast<int>(Process.Text->ImageName.size()), ImageName.data(),
                                static_cast<int>(ImageName.size()), TRUE) == CSTR_EQUAL;
}

// Whether a process belongs to a packaged app that runs in an immersive UI context. The
// application shows a single process of such an app as the app.
bool ImmersiveApp(const TProcessRow& Process)
{
    return Process.App && Process.Immersive;
}

// Whether a process joins the entry of its package, wherever it runs in the process tree. The
// data layer groups every process with a package identity before it looks at parents, except
// Notepad, which it leaves to the parent rules by its image name.
bool PackageMember(const TProcessRow& Process)
{
    return Process.Groupable && Process.App && !Process.App->GroupKey.empty() && !ImageIs(Process, L"Notepad.exe");
}

// The roots of the parent walk: app processes outside a package entry.
bool IsRoot(const TProcessRow& Process)
{
    return Process.Groupable && Process.Group == TProcessGroup::App && !PackageMember(Process);
}

// Whether a process names its package entry before another member: the earlier started one, with
// the package's runtime brokers after its other processes.
bool NamesPackageBefore(const TProcessRow& Process, const TProcessRow& Other)
{
    const bool Broker = ImageIs(Process, L"RuntimeBroker.exe"), OtherBroker = ImageIs(Other, L"RuntimeBroker.exe");
    if (Broker != OtherBroker) return OtherBroker;
    return Process.CreateTime < Other.CreateTime;
}

} // namespace

std::wstring_view ProcessName(const TSnapshot& Snapshot, std::span<const std::wstring_view> Captions,
                              std::size_t Process)
{
    return Captions[Process].empty() ? std::wstring_view((*Snapshot.Processes)[Process].Text->Name) : Captions[Process];
}

std::wstring_view EntryName(const TSnapshot& Snapshot, std::span<const std::wstring_view> Captions,
                            const TProcessTree::TEntry& Entry)
{
    const auto& Root = (*Snapshot.Processes)[Entry.Root];
    if (!Aggregated(Snapshot, Entry)) return ProcessName(Snapshot, Captions, Entry.Root);
    if (Root.App && !Root.App->Name.empty()) return Root.App->Name;
    return Root.Text->Name;
}

std::wstring_view MemberName(const TSnapshot& Snapshot, std::span<const std::wstring_view> Captions,
                             const TProcessTree::TEntry& Entry, std::size_t Process)
{
    const auto& Member = (*Snapshot.Processes)[Process];
    if (!ImageIs(Member, L"msedgewebview2.exe")) return ProcessName(Snapshot, Captions, Process);
    auto Name = EntryName(Snapshot, Captions, Entry);
    static const std::wstring_view WowMark = UiText(IDS_32_BIT_MARK);
    if (!Is32Bit(Member) && Name.ends_with(WowMark)) Name.remove_suffix(WowMark.size());
    return Name;
}

bool Aggregated(const TSnapshot& Snapshot, const TProcessTree::TEntry& Entry)
{
    return Entry.MemberCount > 1 || ImmersiveApp((*Snapshot.Processes)[Entry.Root]);
}

std::optional<std::size_t> TProcessTree::FindProcessId(std::uint32_t ProcessId) const
{
    const auto Found = std::ranges::lower_bound(ByProcessId_, ProcessId, {}, &std::pair<std::uint32_t, std::size_t>::first);
    if (Found == ByProcessId_.end() || Found->first != ProcessId) return std::nullopt;
    return Found->second;
}

std::optional<std::size_t> TProcessTree::FindProcessKey(std::uint64_t Key) const
{
    const auto Found = std::ranges::lower_bound(ByKey_, Key, {}, &std::pair<std::uint64_t, std::size_t>::first);
    if (Found == ByKey_.end() || Found->first != Key) return std::nullopt;
    return Found->second;
}

// Adds a process to an entry with its descendants, stopping at descendants that are roots,
// belong to a package entry or cannot be in a tree. With SameImage the walk also stops at
// descendants that run another image than their parent.
void TProcessTree::Attach(const TSnapshot& Snapshot, std::size_t Process, std::size_t Entry, bool SameImage)
{
    EntryOf_[Process] = Entry;
    Pending_.assign(1, Process);
    while (!Pending_.empty()) {
        const auto Parent = Pending_.back();
        Pending_.pop_back();
        const auto Children = std::ranges::equal_range(Links_, Parent, {}, &std::pair<std::size_t, std::size_t>::first);
        for (const auto& [_, Child] : Children) {
            const auto& Row = (*Snapshot.Processes)[Child];
            if (EntryOf_[Child] != NoEntry || !Row.Groupable || IsRoot(Row) || PackageMember(Row)) continue;
            if (SameImage && !ImageIs(Row, (*Snapshot.Processes)[Parent].Text->ImageName)) continue;
            EntryOf_[Child] = Entry;
            Pending_.push_back(Child);
        }
    }
}

void TProcessTree::Build(const TSnapshot& Snapshot)
{
    const auto& Processes = *Snapshot.Processes;
    const auto Count = Processes.size();
    ByProcessId_.clear();
    ByKey_.clear();
    for (std::size_t Index = 0; Index < Count; ++Index) {
        ByProcessId_.emplace_back(Processes[Index].ProcessId, Index);
        ByKey_.emplace_back(Processes[Index].Key, Index);
    }
    std::ranges::sort(ByProcessId_);
    std::ranges::sort(ByKey_);

    Links_.clear();
    HasParent_.assign(Count, false);
    for (std::size_t Index = 0; Index < Count; ++Index) {
        const auto Parent = FindProcessId(Processes[Index].ParentProcessId);
        if (!Parent || *Parent == Index || Processes[*Parent].CreateTime >= Processes[Index].CreateTime) continue;
        Links_.emplace_back(*Parent, Index);
        HasParent_[Index] = true;
    }
    std::ranges::sort(Links_);

    // The processes of a package share one entry, which also takes in their descendants that
    // run the image of their parent. Every root starts an entry of its own with its
    // descendants.
    Entries_.clear();
    EntryOf_.assign(Count, NoEntry);
    for (std::size_t Index = 0; Index < Count; ++Index) {
        const auto& Process = Processes[Index];
        if (!PackageMember(Process)) continue;
        // Only package entries exist yet.
        const auto Shared = std::ranges::find(Entries_, Process.App->GroupKey,
                                              [&](const TEntry& Entry) -> const std::wstring& {
                                                  return Processes[Entry.Root].App->GroupKey;
                                              });
        EntryOf_[Index] = static_cast<std::size_t>(Shared - Entries_.begin());
        if (Shared == Entries_.end())
            Entries_.push_back(TEntry{Index, Process.Group, 0, 0, 0, 0, 0, 0});
        else if (NamesPackageBefore(Process, Processes[Shared->Root]))
            Shared->Root = Index;
    }
    for (std::size_t Index = 0; Index < Count; ++Index)
        if (PackageMember(Processes[Index])) Attach(Snapshot, Index, EntryOf_[Index], true);
    for (std::size_t Index = 0; Index < Count; ++Index) {
        if (!IsRoot(Processes[Index])) continue;
        Entries_.push_back(TEntry{Index, Processes[Index].Group, 0, 0, 0, 0, 0, 0});
        Attach(Snapshot, Index, Entries_.size() - 1, false);
    }
    // A process whose parent ended keeps the entry it had, with its descendants, while the
    // root of that entry is still there.
    for (std::size_t Index = 0; Index < Count; ++Index) {
        if (EntryOf_[Index] != NoEntry || HasParent_[Index] || !Processes[Index].Groupable) continue;
        const auto Previous = std::ranges::lower_bound(PreviousRoots_, Processes[Index].Key, {},
                                                       &std::pair<std::uint64_t, std::uint64_t>::first);
        if (Previous == PreviousRoots_.end() || Previous->first != Processes[Index].Key) continue;
        const auto Root = FindProcessKey(Previous->second);
        if (Root && EntryOf_[*Root] != NoEntry && IsRoot(Processes[*Root])) Attach(Snapshot, Index, EntryOf_[*Root], false);
    }
    for (std::size_t Index = 0; Index < Count; ++Index)
        if (EntryOf_[Index] == NoEntry) {
            EntryOf_[Index] = Entries_.size();
            Entries_.push_back(TEntry{Index, Processes[Index].Group, 0, 0, 0, 0, 0, 0});
        }
    RootOf_.resize(Count);
    for (std::size_t Index = 0; Index < Count; ++Index) {
        auto& Entry = Entries_[EntryOf_[Index]];
        RootOf_[Index] = Entry.Root;
        ++Entry.MemberCount;
        Entry.Group = std::min(Entry.Group, Processes[Index].Group);
    }

    const auto& Windows = *Snapshot.Windows;
    WindowEntry_.resize(Windows.size());
    for (std::size_t Index = 0; Index < Windows.size(); ++Index) {
        const auto Process = FindProcessKey(Windows[Index].ProcessKey);
        if (!Process) throw std::logic_error("A window refers to a process that is not in the snapshot.");
        WindowEntry_[Index] = EntryOf_[*Process];
        ++Entries_[WindowEntry_[Index]].WindowCount;
    }

    // The application links a service to the process with its process ID, unless it is stopped.
    const auto& Services = *Snapshot.Services;
    HostedServices_.clear();
    for (std::size_t Index = 0; Index < Services.size(); ++Index) {
        if (Services[Index].Status == TServiceStatus::Stopped) continue;
        const auto Process = FindProcessId(Services[Index].ProcessId);
        if (!Process) continue;
        HostedServices_.emplace_back(Index, EntryOf_[*Process]);
        ++Entries_[EntryOf_[*Process]].ServiceCount;
    }

    std::size_t NextMember = 0, NextWindow = 0, NextService = 0;
    for (auto& Entry : Entries_) {
        Entry.FirstMember = NextMember;
        Entry.FirstWindow = NextWindow;
        Entry.FirstService = NextService;
        NextMember += std::exchange(Entry.MemberCount, 0);
        NextWindow += std::exchange(Entry.WindowCount, 0);
        NextService += std::exchange(Entry.ServiceCount, 0);
    }
    Members_.resize(Count);
    for (std::size_t Index = 0; Index < Count; ++Index) {
        auto& Entry = Entries_[EntryOf_[Index]];
        Members_[Entry.FirstMember + Entry.MemberCount++] = Index;
    }
    WindowMembers_.resize(Windows.size());
    for (std::size_t Index = 0; Index < Windows.size(); ++Index) {
        auto& Entry = Entries_[WindowEntry_[Index]];
        WindowMembers_[Entry.FirstWindow + Entry.WindowCount++] = Index;
    }
    ServiceMembers_.resize(HostedServices_.size());
    for (const auto& [Service, EntryIndex] : HostedServices_) {
        auto& Entry = Entries_[EntryIndex];
        ServiceMembers_[Entry.FirstService + Entry.ServiceCount++] = Service;
    }

    PreviousRoots_.clear();
    for (std::size_t Index = 0; Index < Count; ++Index) {
        const auto& Entry = Entries_[EntryOf_[Index]];
        if (Entry.MemberCount > 1 && Entry.Root != Index)
            PreviousRoots_.emplace_back(Processes[Index].Key, Processes[Entry.Root].Key);
    }
    std::ranges::sort(PreviousRoots_);
}

} // namespace TaskMambler
