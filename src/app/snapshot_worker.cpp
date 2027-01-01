#include "app/snapshot_worker.hpp"
#include "system/resource_shortage.hpp"
#include <windows.h>
#include <objbase.h>
#include <utility>

namespace TaskMambler {

TSnapshotWorker::TSnapshotWorker(ISnapshotSource& Source, Dcl::TUiDispatcher Dispatcher,
                                 Dcl::TComponentRef<Dcl::TComponent> Owner, const TSnapshotRequest& Request,
                                 TDelivery Deliver)
    : Source_(Source),
      Dispatcher_(std::move(Dispatcher)),
      Owner_(std::move(Owner)),
      Deliver_(std::move(Deliver)),
      Request_(Request),
      Thread_([this](std::stop_token Stop) { Run(std::move(Stop)); })
{
}

void TSnapshotWorker::Request()
{
    {
        const std::lock_guard Lock(Mutex_);
        Requested_ = true;
    }
    Wake_.notify_one();
}

void TSnapshotWorker::SetRequest(const TSnapshotRequest& Request)
{
    const std::lock_guard Lock(Mutex_);
    Request_ = Request;
}

void TSnapshotWorker::Retire(std::shared_ptr<const TSnapshot> Snapshot)
{
    {
        const std::lock_guard Lock(Mutex_);
        Retired_.push_back(std::move(Snapshot));
    }
    Wake_.notify_one();
}

void TSnapshotWorker::Run(std::stop_token Stop)
{
    SetThreadDescription(GetCurrentThread(), L"Snapshot");
    // SRUM delivers its records to subscribers in this apartment on COM worker threads,
    // and the startup entries resolve shortcuts through the Shell.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        std::vector<std::shared_ptr<const TSnapshot>> Retired;
        bool Requested = false;
        {
            std::unique_lock Lock(Mutex_);
            if (!Wake_.wait(Lock, Stop, [this] { return Requested_ || !Retired_.empty(); })) break;
            Retired.swap(Retired_);
            Requested = std::exchange(Requested_, false);
        }
        Retired.clear();
        if (!Requested) continue;
        try {
            TryWithResources([this] {
                auto Collected = Collect();
                if (!Collected.Snapshot) return;
                Dispatcher_.Queue(Owner_,
                                  [Deliver = Deliver_, Collected = std::move(Collected)] { Deliver(Collected); });
            });
        } catch (...) {
            TryWithResources([this, Error = std::current_exception()] {
                Dispatcher_.Queue(Owner_, [Error] { std::rethrow_exception(Error); });
            });
        }
    }
    Source_.EndCollection();
    CoUninitialize();
}

TCollectedSnapshot TSnapshotWorker::Collect()
{
    TSnapshotRequest Request;
    {
        const std::lock_guard Lock(Mutex_);
        Request = Request_;
    }
    ULONG64 StartCycles = 0, EndCycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &StartCycles);
    auto Snapshot = Source_.Next(Request);
    QueryThreadCycleTime(GetCurrentThread(), &EndCycles);
    return {std::move(Snapshot), EndCycles - StartCycles, std::chrono::steady_clock::now()};
}

} // namespace TaskMambler
