#include "system/recovery_source.hpp"
#include "model/ui_text.hpp"
#include <algorithm>

namespace TaskMambler {
namespace {

// Compare whole remaining MiB.
constexpr std::uint64_t MiB = 1 << 20;
constexpr bool LowCommit(std::uint64_t Limit, std::uint64_t Committed)
{
    return Committed >= Limit || (Limit - Committed) / MiB <= 45;
}

static_assert(LowCommit(100 * MiB, 100 * MiB));
static_assert(LowCommit(100 * MiB, 54 * MiB + 1));
static_assert(!LowCommit(100 * MiB, 54 * MiB));

} // namespace

bool LowMemoryAtStartup()
{
    Nt::TMemoryUsageInformation Usage;
    const auto Status = NtQuerySystemInformation(Nt::SystemMemoryUsageInformationClass, &Usage, sizeof(Usage), nullptr);
    // Only a successful reading can trigger recovery.
    return Status >= 0 && LowCommit(Usage.CommitLimitBytes, Usage.CommittedBytes);
}

std::shared_ptr<const TSnapshot> TRecoverySource::Next(const TSnapshotRequest&)
{
    const auto* Position = Snapshot_.TryRead();
    if (!Position) return {};
    auto Rows = std::make_shared<std::vector<TRecoveryProcess>>();
    if (Previous_) Rows->reserve(Previous_->size() + 16);
    for (;;) {
        const auto& Record = *reinterpret_cast<const Nt::TProcessInformation*>(Position);
        // As on Details, the compression store is system memory, not an app to close.
        if (!Record.UniqueProcessId || !Nt::ExtensionOf(Record).IsMemoryCompression()) {
            const auto& Name = Record.ImageName;
            Rows->push_back({
                .ProcessId = HandleToULong(Record.UniqueProcessId),
                .CreateTime = Record.CreateTime.QuadPart,
                .ImageName = Name.Length ? std::wstring(Name.Buffer, Name.Length / sizeof(wchar_t))
                                         : std::wstring(UiText(IDS_SYSTEM_IDLE_PROCESS)),
                .PrivateWorkingSet = static_cast<std::uint64_t>(Record.WorkingSetPrivateSize.QuadPart),
                .PrivateBytes = Record.PrivatePageCount,
            });
        }
        if (!Record.NextEntryOffset) break;
        Position += Record.NextEntryOffset;
    }

    // Merge in PID order. A recycled PID gets a new grid identity even if the image
    // name is unchanged. The view sorts indices, so it can share these rows.
    std::ranges::sort(*Rows, {}, &TRecoveryProcess::ProcessId);
    std::size_t Index = 0;
    for (auto& Row : *Rows) {
        if (Previous_) {
            while (Index < Previous_->size() && (*Previous_)[Index].ProcessId < Row.ProcessId) ++Index;
            if (Index < Previous_->size()) {
                const auto& Old = (*Previous_)[Index];
                if (Old.ProcessId == Row.ProcessId && Old.CreateTime == Row.CreateTime) Row.Key = Old.Key;
            }
        }
        if (!Row.Key) Row.Key = NextKey_++;
    }
    auto Result = std::make_shared<TSnapshot>();
    Result->Sequence = ++Sequence_;
    Result->RecoveryProcesses = Previous_ = std::move(Rows);
    return Result;
}

} // namespace TaskMambler
