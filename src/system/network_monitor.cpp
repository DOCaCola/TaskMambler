#include "system/network_monitor.hpp"
#include "system/resource_shortage.hpp"
#include <algorithm>
#include <system_error>

namespace TaskMambler {
namespace {

// The network fields of a record: the bytes sent and received, and the process ID.
constexpr std::uint16_t BytesSentField = 3, BytesReceivedField = 4;
// Older network events report the process ID in field 5. Later builds of the network provider put
// a wake count there and the process ID in field 6, so field 6 is the process ID where records
// have it.
constexpr std::uint16_t LegacyProcessIdField = 5, ProcessIdField = 6;
constexpr std::int64_t TicksPerSecond = 10'000'000;

std::int64_t NowUtc()
{
    FILETIME Now{};
    GetSystemTimeAsFileTime(&Now);
    return static_cast<std::int64_t>((static_cast<std::uint64_t>(Now.dwHighDateTime) << 32) | Now.dwLowDateTime);
}

FILETIME FileTimeOf(std::int64_t Ticks)
{
    return FILETIME{static_cast<DWORD>(Ticks), static_cast<DWORD>(static_cast<std::uint64_t>(Ticks) >> 32)};
}

} // namespace

void TNetworkMonitor::Start(bool Administrator)
{
    Library_.emplace();
    PreviousRefresh_ = NowUtc();
    try {
        Subscription_.emplace(*Library_, Srum::TProvider::Network, FileTimeOf(PreviousRefresh_),
                              Administrator ? Srum::AllUsersScope : Srum::CallerScope,
                              static_cast<Srum::IRecordSink&>(*this));
        Ready_.store(true, std::memory_order_release);
    } catch (const std::system_error& Error) {
        // A refused subscription leaves process traffic at zero. After a shortage the caller
        // starts again.
        if (IsResourceShortage(Error.code())) throw;
    }
}

void TNetworkMonitor::Stop()
{
    Subscription_.reset();
    Library_.reset();
}

// Records without a user are the system's aggregate traffic, which the Processes page
// does not show. Traffic there is no memory to record is left out of the totals.
void TNetworkMonitor::Receive(const Srum::TRecordSet& Records) noexcept
{
    const std::lock_guard Lock(Mutex_);
    Delivered_ = true;
    TryWithResources([&] {
        for (std::uint32_t Index = 0; Index < Records.RecordCount; ++Index) {
            const auto& Record = Records.Records[Index];
            if (!Record.Sid) continue;
            auto ProcessId = Srum::Number(Record, ProcessIdField);
            if (!ProcessId) ProcessId = Srum::Number(Record, LegacyProcessIdField);
            if (!ProcessId) continue;
            Totals_[static_cast<std::uint32_t>(*ProcessId)] +=
                Srum::Number(Record, BytesSentField).value_or(0) + Srum::Number(Record, BytesReceivedField).value_or(0);
        }
    });
}

// The application divides by the whole seconds since the previous refresh, rounded and at least
// one, and counts only increases over a known earlier total.
bool TNetworkMonitor::Refresh(std::span<const std::uint32_t> RunningProcessIds)
{
    if (!Ready_.load(std::memory_order_acquire)) return false;
    const auto Now = NowUtc();
    const auto Seconds = std::max<std::int64_t>(1, (Now - PreviousRefresh_ + TicksPerSecond / 2) / TicksPerSecond);
    PreviousRefresh_ = Now;
    const std::lock_guard Lock(Mutex_);
    if (!Delivered_) return false;
    Delivered_ = false;
    const auto Ended = [&](const auto& Entry) { return !std::ranges::binary_search(RunningProcessIds, Entry.first); };
    std::erase_if(Totals_, Ended);
    std::erase_if(Baseline_, Ended);
    Rates_.clear();
    for (const auto& [ProcessId, Total] : Totals_) {
        auto& Previous = Baseline_[ProcessId];
        if (Previous != 0 && Total > Previous)
            Rates_[ProcessId] = static_cast<float>((Total - Previous) / static_cast<std::uint64_t>(Seconds));
        Previous = Total;
    }
    return true;
}

float TNetworkMonitor::Rate(std::uint32_t ProcessId) const
{
    const auto Entry = Rates_.find(ProcessId);
    return Entry == Rates_.end() ? 0.0f : Entry->second;
}

} // namespace TaskMambler
