#include "system/hardware_worker.hpp"
#include "system/resource_shortage.hpp"
#include <windows.h>
#include <objbase.h>
#include <utility>

namespace TaskMambler {

THardwareWorker::THardwareWorker(bool Measure, TCollect Collect, TFinish Finish)
    : Thread_([this, Measure, Collect = std::move(Collect), Finish = std::move(Finish)](std::stop_token Stop) {
          Run(Stop, Measure, Collect, Finish);
      })
{
}

void THardwareWorker::Request(std::uint64_t Sequence, const TSnapshotRequest& Options)
{
    {
        const std::lock_guard Lock(Mutex_);
        Pending_ = TRequest{Sequence, Options};
    }
    Wake_.notify_one();
}

std::shared_ptr<const THardwareSample> THardwareWorker::Latest()
{
    const std::lock_guard Lock(Mutex_);
    if (Error_) std::rethrow_exception(Error_);
    return Latest_;
}

void THardwareWorker::Run(std::stop_token Stop, bool Measure, const TCollect& Collect, const TFinish& Finish)
{
    SetThreadDescription(GetCurrentThread(), L"Hardware");
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
        for (;;) {
            TRequest Request;
            {
                std::unique_lock Lock(Mutex_);
                Wake_.wait(Lock, Stop, [this] { return Pending_.has_value(); });
                if (Stop.stop_requested()) break;
                Request = *Pending_;
                Pending_.reset();
            }
            const auto Started = TRefreshTrace::TClock::now();
            Trace_.Begin(Request.Sequence, "setup", Started);
            std::shared_ptr<THardwareSample> Sample;
            bool Collected = false;
            TryWithResources([&] {
                Sample = std::make_shared<THardwareSample>();
                Sample->Sequence = Request.Sequence;
                Sample->Started = Started;
                FILETIME Time;
                GetSystemTimePreciseAsFileTime(&Time);
                Sample->CaptureTime = static_cast<std::int64_t>(Time.dwHighDateTime) << 32 | Time.dwLowDateTime;
                Collected = Collect(*Sample, Request.Options, Trace_);
            });
            if (!Collected) Trace_.Stage("resources_unavailable");
            Trace_.Finish(Measure, "hardware");
            if (!Collected) continue;

            // Release the previous sample outside the publication lock.
            std::shared_ptr<const THardwareSample> Published = std::move(Sample);
            const std::lock_guard Lock(Mutex_);
            Latest_.swap(Published);
        }
    } catch (...) {
        const std::lock_guard Lock(Mutex_);
        Error_ = std::current_exception();
    }
    Finish();
    CoUninitialize();
}

} // namespace TaskMambler
