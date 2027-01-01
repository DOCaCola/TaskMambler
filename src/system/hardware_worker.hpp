#pragma once
#include "system/hardware_sample.hpp"
#include "system/refresh_trace.hpp"
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace TaskMambler {

// The snapshot thread posts one request per tick, then reads the latest completed
// sample without waiting. At most one additional request survives a slow collection.
class THardwareWorker {
public:
    // A missed sample, including one that ends in a resource shortage, leaves the last completed
    // reading published. Any other exception ends the worker and is raised by Latest.
    using TCollect = std::function<bool(THardwareSample&, const TSnapshotRequest&, TRefreshTrace&)>;

    using TFinish = std::function<void()>;
    THardwareWorker(bool Measure, TCollect Collect, TFinish Finish);
    void Request(std::uint64_t Sequence, const TSnapshotRequest& Options);
    std::shared_ptr<const THardwareSample> Latest();

private:
    struct TRequest {
        std::uint64_t Sequence;
        TSnapshotRequest Options;
    };
    void Run(std::stop_token Stop, bool Measure, const TCollect& Collect, const TFinish& Finish);

    std::mutex Mutex_;
    std::condition_variable_any Wake_;
    std::optional<TRequest> Pending_;
    std::shared_ptr<const THardwareSample> Latest_;
    std::exception_ptr Error_;
    TRefreshTrace Trace_;
    std::jthread Thread_;
};

} // namespace TaskMambler
