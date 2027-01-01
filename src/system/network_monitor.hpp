#pragma once
#include "system/srum.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>

namespace TaskMambler {

// The network traffic of each process as the Processes page measures it. SRUM's network provider
// reports the bytes each process sent and received since the subscription started. A refresh
// after a delivery turns the increase of each process's total into a rate. Refreshes without a
// delivery keep the previous rates.
class TNetworkMonitor final : private Srum::IRecordSink {
public:
    // Subscribes to all users' traffic as an administrator and to the user's own otherwise.
    // Both calls run on the hardware thread inside its COM apartment.
    void Start(bool Administrator);
    void Stop();

    // Measures the rates since the previous refresh and forgets processes that ended. The
    // running process IDs are sorted. Returns whether SRUM delivered data since then.
    bool Refresh(std::span<const std::uint32_t> RunningProcessIds);
    // The bytes per second a process sent and received, as of the latest delivery.
    float Rate(std::uint32_t ProcessId) const;

private:
    void Receive(const Srum::TRecordSet& Records) noexcept override;

    // Shared with the COM worker threads that deliver the records.
    std::mutex Mutex_;
    std::unordered_map<std::uint32_t, std::uint64_t> Totals_;
    bool Delivered_ = false;
    // The totals of the previous delivery and the rates measured from them.
    std::unordered_map<std::uint32_t, std::uint64_t> Baseline_;
    std::unordered_map<std::uint32_t, float> Rates_;
    // Start publishes the initial timestamp after registration. From that point
    // only the snapshot thread touches the timestamp, baselines and rates.
    std::atomic<bool> Ready_ = false;
    std::int64_t PreviousRefresh_ = 0;
    std::optional<Srum::TLibrary> Library_;
    // Last, so it is unregistered before the members its deliveries use are destroyed.
    std::optional<Srum::TSubscription> Subscription_;
};

} // namespace TaskMambler
