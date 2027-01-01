#pragma once
#include "model/snapshot.hpp"
#include <dcl/component.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace TaskMambler {

// A snapshot and the processor cycles its collection took on the snapshot thread.
struct TCollectedSnapshot {
    std::shared_ptr<const TSnapshot> Snapshot;
    std::uint64_t CollectionCycles;
    std::chrono::steady_clock::time_point Completed;
};

// Takes snapshots on a thread of its own in the multithreaded apartment, so collecting never
// blocks the window, and delivers them on the UI thread. The thread takes the first snapshot at
// once, and every later one on request. Requests made while a snapshot is taken are combined into
// one more snapshot. Deliveries stop when the owner is destroyed. The window creates the worker
// once it has painted, so the first snapshot arrives like every later one and the pages show no
// data until then. Snapshots the window is done with are freed on this thread too, which takes a
// good part of a millisecond for a few thousand processes. A snapshot that Windows lacks the
// memory for is left out, and the window keeps showing the one before until the next request
// succeeds. Any other failure of the source is raised on the UI thread, where it takes the event
// handler exception path. EndCollection joins any hardware worker and releases the source's
// snapshot-thread state before this thread leaves COM.
class TSnapshotWorker {
public:
    using TDelivery = std::function<void(const TCollectedSnapshot&)>;

    // The source must outlive the worker. Request is what the snapshots read beyond what
    // every page needs, until SetRequest changes it.
    TSnapshotWorker(ISnapshotSource& Source, Dcl::TUiDispatcher Dispatcher, Dcl::TComponentRef<Dcl::TComponent> Owner,
                    const TSnapshotRequest& Request, TDelivery Deliver);
    TSnapshotWorker(const TSnapshotWorker&) = delete;
    TSnapshotWorker& operator=(const TSnapshotWorker&) = delete;

    void Request();
    // Applies to the snapshots that start after the call.
    void SetRequest(const TSnapshotRequest& Request);
    // Drops the window's reference to a snapshot on the snapshot thread, which frees it
    // there unless something else still holds it.
    void Retire(std::shared_ptr<const TSnapshot> Snapshot);

private:
    void Run(std::stop_token Stop);
    TCollectedSnapshot Collect();

    ISnapshotSource& Source_;
    Dcl::TUiDispatcher Dispatcher_;
    Dcl::TComponentRef<Dcl::TComponent> Owner_;
    TDelivery Deliver_;
    std::mutex Mutex_;
    std::condition_variable_any Wake_;
    // The first snapshot is requested from the start.
    bool Requested_ = true;
    std::vector<std::shared_ptr<const TSnapshot>> Retired_;
    TSnapshotRequest Request_;
    // Last, so the thread stops before the members it uses are destroyed.
    std::jthread Thread_;
};

} // namespace TaskMambler
