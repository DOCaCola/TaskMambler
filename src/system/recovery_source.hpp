#pragma once
#include "system/process_collector.hpp"

namespace TaskMambler {

// Read once at launch, before creating the normal collectors or loading preferences.
bool LowMemoryAtStartup();

// One native process query per tick. No window enumeration or process opens.
class TRecoverySource final : public ISnapshotSource {
public:
    std::shared_ptr<const TSnapshot> Next(const TSnapshotRequest&) override;
    void EndCollection() override {}

private:
    TProcessSnapshot Snapshot_;
    TSharedRows<TRecoveryProcess> Previous_;
    std::uint64_t Sequence_ = 0;
    std::uint64_t NextKey_ = 1;
};

} // namespace TaskMambler
