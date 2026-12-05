#pragma once

#include "config.h"
#include "Record.h"

namespace mka {
struct HistoryMatch {
    uint32_t exact = 0;
    uint32_t newest = 0;
    uint32_t firstHigher = 0;
    void add(uint32_t sequence, uint32_t id, uint32_t requested);
};

struct StorageStatus {
    bool enabled = false;
    uint32_t records = 0;
    uint32_t writeErrors = 0;
    uint32_t readErrors = 0;
    uint32_t damagedSegments = 0;
    uint32_t rotatedRecords = 0;
};

class TelemetryStorage {
public:
    void begin(const char* directory);
    void append(const Record* records, size_t count);
    uint32_t oldest() const;
    uint32_t newest() const;
    uint32_t newestPacket(int spacecraft = -1) const;
    uint32_t next(uint32_t after) const;
    bool read(uint32_t sequence, Record& out);
    uint64_t anchorFor(uint32_t boot) const;
    uint64_t latestUtc() const;
    bool hasBoot(uint32_t boot) const;
    void match(const SampleIdentity& identity, HistoryMatch& result) const;
    StorageStatus status() const { return status_; }

private:
    struct Index {
        uint64_t time;
        uint64_t utc;
        uint32_t sequence;
        uint32_t boot;
        uint32_t session;
        uint32_t packet;
        uint16_t offset;
        uint8_t spacecraft;
        bool anchor;
    };
    struct Segment {
        Index entries[config::segmentRecords];
        uint16_t count = 0;
        uint16_t packets = 0;
        uint16_t bytes = 0;
        bool sealed = false;
        uint32_t sequence(size_t slot) const { return entries[slot].sequence; }
        size_t upperBound(uint32_t after) const;
    };

    void recover(size_t slot);
    bool rotate();
    void index(Segment& segment, const Record& record);
    static constexpr size_t pathSize = 96;
    void path(size_t slot, char (&name)[pathSize]) const;

    char directory_[pathSize - 16]{};
    Segment segments_[config::segmentCount]{};
    int active_ = -1;
    StorageStatus status_;
};
}  // namespace mka
