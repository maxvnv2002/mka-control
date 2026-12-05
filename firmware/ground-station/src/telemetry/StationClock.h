#pragma once

#include <cstdint>

namespace mka {
enum class SyncResult { Set, AlreadySet, Invalid, BeforeHistory };

class StationClock {
public:
    SyncResult synchronize(uint64_t unixMs, uint64_t uptime, uint64_t latestArchivedUtc) {
        if (epoch_) return SyncResult::AlreadySet;
        // Bound implausible values and keep receipt times ordered across station restarts.
        if (unixMs < 1704067200000ULL || unixMs >= 4102444800000ULL || unixMs <= uptime) {
            return SyncResult::Invalid;
        }
        const auto epoch = unixMs - uptime;
        if (epoch < latestArchivedUtc) return SyncResult::BeforeHistory;
        epoch_ = epoch;
        return SyncResult::Set;
    }

    uint64_t epoch() const { return epoch_; }
    uint64_t toUtc(uint64_t uptime) const { return epoch_ ? epoch_ + uptime : 0; }

private:
    uint64_t epoch_ = 0;
};
}  // namespace mka
