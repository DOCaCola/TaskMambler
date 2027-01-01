#include "system/perf_query.hpp"
#include <perflib.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <system_error>

namespace TaskMambler {
namespace {

void ThrowOnError(ULONG Status, const char* Function)
{
    if (Status != ERROR_SUCCESS) throw std::system_error(static_cast<int>(Status), std::system_category(), Function);
}

// A PERF_COUNTER_IDENTIFIER block with the wildcard instance name, padded to 8 bytes.
constexpr std::size_t IdentifierSize = (sizeof(PERF_COUNTER_IDENTIFIER) + sizeof(PERF_WILDCARD_INSTANCE) + 7) / 8 * 8;

} // namespace

TPerfQuery::TPerfQuery(std::span<const TPerfCounterId> Counters)
{
    HANDLE Query = nullptr;
    ThrowOnError(PerfOpenQueryHandle(nullptr, &Query), "PerfOpenQueryHandle");
    Query_.reset(Query);
    std::vector<std::byte> Identifiers(Counters.size() * IdentifierSize);
    for (std::size_t Index = 0; Index < Counters.size(); ++Index) {
        auto* Block = Identifiers.data() + Index * IdentifierSize;
        auto& Identifier = *reinterpret_cast<PERF_COUNTER_IDENTIFIER*>(Block);
        Identifier.CounterSetGuid = Counters[Index].CounterSet;
        Identifier.Size = IdentifierSize;
        Identifier.CounterId = Counters[Index].Counter;
        Identifier.InstanceId = PERF_WILDCARD_COUNTER;
        std::memcpy(Block + sizeof(PERF_COUNTER_IDENTIFIER), PERF_WILDCARD_INSTANCE, sizeof(PERF_WILDCARD_INSTANCE));
    }
    ThrowOnError(PerfAddCounters(Query, reinterpret_cast<PERF_COUNTER_IDENTIFIER*>(Identifiers.data()),
                                 static_cast<DWORD>(Identifiers.size())),
                 "PerfAddCounters");

    // The data blocks follow the query's own order, which PerfQueryCounterInfo reports.
    DWORD Size = 0;
    PerfQueryCounterInfo(Query, nullptr, 0, &Size);
    std::vector<std::byte> Added(Size);
    ThrowOnError(PerfQueryCounterInfo(Query, reinterpret_cast<PERF_COUNTER_IDENTIFIER*>(Added.data()), Size, &Size),
                 "PerfQueryCounterInfo");
    for (std::size_t Offset = 0; Offset < Size;) {
        const auto& Identifier = *reinterpret_cast<const PERF_COUNTER_IDENTIFIER*>(Added.data() + Offset);
        const auto Counter = std::ranges::find_if(Counters, [&](const TPerfCounterId& Id) {
            return Id.CounterSet == Identifier.CounterSetGuid && Id.Counter == Identifier.CounterId;
        });
        if (CounterOfBlock_.size() <= Identifier.Index) CounterOfBlock_.resize(Identifier.Index + 1);
        CounterOfBlock_[Identifier.Index] = static_cast<std::size_t>(Counter - Counters.begin());
        Offset += Identifier.Size;
    }
    Current_.Counters.resize(Counters.size());
    Previous_.Counters.resize(Counters.size());
}

void TPerfQuery::TQueryCloser::operator()(HANDLE Query) const noexcept
{
    PerfCloseQueryHandle(Query);
}

bool TPerfQuery::TryCollect()
{
    // Instance names point into the raw buffer. Retire only the older sample
    // and keep Current_ intact until its successor has been read successfully.
    for (auto& Values : Previous_.Counters) Values.clear();
    Previous_.Time = 0;
    auto& Buffer = Previous_.Buffer;
    for (;;) {
        DWORD Size = 0;
        const auto Status = PerfQueryCounterData(Query_.get(), reinterpret_cast<PERF_DATA_HEADER*>(Buffer.Data()),
                                                 Buffer.Capacity(), &Size);
        if (Status != ERROR_NOT_ENOUGH_MEMORY) {
            ThrowOnError(Status, "PerfQueryCounterData");
            break;
        }
        // Room for instances that appear before the next collection.
        if (Size <= Buffer.Capacity()) return false;
        const auto Extra = std::min(Size / 8, std::numeric_limits<DWORD>::max() - Size);
        if (!Buffer.TryGrow(Size + Extra)) return false;
    }

    std::swap(Current_, Previous_);
    const auto* Data = Current_.Buffer.Data();
    const auto& Header = *reinterpret_cast<const PERF_DATA_HEADER*>(Data);
    Current_.Time = Header.PerfTime100NSec;
    std::size_t Offset = sizeof(PERF_DATA_HEADER);
    for (ULONG Block = 0; Block < Header.dwNumCounters; ++Block) {
        const auto& Counter = *reinterpret_cast<const PERF_COUNTER_HEADER*>(Data + Offset);
        if (Counter.dwType == PERF_MULTIPLE_INSTANCES) {
            auto& Values = Current_.Counters[CounterOfBlock_[Block]];
            const auto& Instances = *reinterpret_cast<const PERF_MULTI_INSTANCES*>(Data + Offset + sizeof(Counter));
            auto Position = Offset + sizeof(Counter) + sizeof(Instances);
            for (ULONG Index = 0; Index < Instances.dwInstances; ++Index) {
                const auto& Instance = *reinterpret_cast<const PERF_INSTANCE_HEADER*>(Data + Position);
                const auto* Name = reinterpret_cast<const wchar_t*>(Data + Position + sizeof(Instance));
                const auto& Value = *reinterpret_cast<const PERF_COUNTER_DATA*>(Data + Position + Instance.Size);
                std::uint64_t Raw = 0;
                std::memcpy(&Raw, Data + Position + Instance.Size + sizeof(Value),
                            std::min<std::size_t>(Value.dwDataSize, sizeof(Raw)));
                Values.push_back({Name, Raw});
                Position += Instance.Size + Value.dwSize;
            }
            std::ranges::sort(Values, {}, &TPerfValue::Instance);
        }
        Offset += Counter.dwSize;
    }
    return true;
}

std::int64_t TPerfQuery::Elapsed() const
{
    return Previous_.Time ? Current_.Time - Previous_.Time : 0;
}

std::uint64_t TPerfQuery::Increase(std::size_t Counter, const TPerfValue& Value) const
{
    const auto& Previous = Previous_.Counters[Counter];
    const auto Match = std::ranges::lower_bound(Previous, Value.Instance, {}, &TPerfValue::Instance);
    if (Match == Previous.end() || Match->Instance != Value.Instance || Match->Value > Value.Value) return 0;
    return Value.Value - Match->Value;
}

double TPerfQuery::Ratio(std::size_t Counter, std::size_t Base, std::size_t Index) const
{
    const auto Divisor = Increase(Base, Values(Base)[Index]);
    return Divisor ? static_cast<double>(Increase(Counter, Values(Counter)[Index])) / static_cast<double>(Divisor) : 0;
}

} // namespace TaskMambler
