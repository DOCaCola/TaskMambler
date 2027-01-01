#pragma once
#include "system/query_buffer.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace TaskMambler {

// A counter of a multi-instance counter set, queried for all of its instances.
struct TPerfCounterId {
    GUID CounterSet;
    ULONG Counter;
};

// One instance's raw value of a counter.
struct TPerfValue {
    std::wstring_view Instance;
    std::uint64_t Value;
};

// A PerfLib V2 query of raw counter values. Each collection keeps the previous one, so rates are
// the differences of the two. A counter set that is not registered reads as no instances.
class TPerfQuery {
public:
    explicit TPerfQuery(std::span<const TPerfCounterId> Counters);
    TPerfQuery(const TPerfQuery&) = delete;
    TPerfQuery& operator=(const TPerfQuery&) = delete;

    // On buffer exhaustion the latest successful sample remains the next rate baseline.
    bool TryCollect();
    bool HasSample() const { return Current_.Buffer.Data() != nullptr; }
    // The time between the latest two collections in 100 ns units, zero after the first.
    std::int64_t Elapsed() const;
    // The values of the constructor's counter at Counter, sorted by instance name.
    std::span<const TPerfValue> Values(std::size_t Counter) const { return Current_.Counters[Counter]; }
    // The increase of an instance's value since the previous collection. An instance that
    // was not there before has not increased.
    std::uint64_t Increase(std::size_t Counter, const TPerfValue& Value) const;
    // The increase of a counter's instance divided by the increase of its base counter's,
    // zero when the base has not increased.
    double Ratio(std::size_t Counter, std::size_t Base, std::size_t Index) const;

private:
    struct TSample {
        TQueryBuffer Buffer;
        std::int64_t Time = 0;
        std::vector<std::vector<TPerfValue>> Counters;
    };

    struct TQueryCloser {
        void operator()(HANDLE Query) const noexcept;
    };

    std::unique_ptr<std::remove_pointer_t<HANDLE>, TQueryCloser> Query_;
    // The constructor's counter that each data block of a collection holds.
    std::vector<std::size_t> CounterOfBlock_;
    TSample Current_, Previous_;
};

} // namespace TaskMambler
