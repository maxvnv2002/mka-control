#pragma once

#include <Arduino.h>
#include <atomic>

#include "SessionOrder.h"
#include "StationClock.h"
#include "TelemetryStorage.h"

namespace mka {
uint64_t uptimeMs();

struct TelemetryStatus {
    StorageStatus storage;
    uint64_t lastAcceptedMs = 0;
    uint64_t clockEpochMs = 0;
    uint32_t boot = 0;
    uint32_t accepted = 0;
    uint32_t duplicates = 0;
    uint32_t outOfOrder = 0;
    uint32_t retiredSessions = 0;
    uint32_t otherSpacecraft = 0;
    uint32_t queueDrops = 0;
    uint32_t dropped = 0;
    uint32_t oldest = 0;
    uint32_t newest = 0;
    uint32_t ramRecords = 0;
    uint32_t pendingWrites = 0;
    uint16_t lastRssiCode = 0;
    bool synchronized = false;
    bool running = false;
};

enum class ReadResult { End, Record, Anchor, Unreadable, Unanchored, WaitingForClock };
struct ReplayStart {
    uint32_t after;
    bool gap;
};

class TelemetryService {
public:
    bool begin(const char* archiveDirectory);
    void submit(const Frame& frame, const Packet& packet);
    uint32_t nextInjectionSession() const;
    TelemetryStatus status() const;
    SyncResult synchronize(uint64_t unixMs);
    ReplayStart replayStart(bool hasCursor, const SampleIdentity& identity);
    ReadResult next(uint32_t after, uint32_t through, Reading& out);
    ReadResult latest(Reading& out);

private:
    struct Input {
        uint64_t time;
        Frame frame;
        Packet packet;
    };

    static void task(void* context);
    void run();
    void accept(const Input& input);
    void flush();
    void queueRecord(Record& record);
    void queueAnchor();
    void match(const SampleIdentity& identity, HistoryMatch& result) const;
    uint32_t oldest() const;
    uint32_t newest() const;
    const Record& recent(size_t fromOldest) const;
    ReadResult classify(Reading& out) const;

    TelemetryStorage storage_;
    SessionOrder order_;
    StationClock clock_;
    StaticSemaphore_t mutexBuffer_;
    SemaphoreHandle_t mutex_ = nullptr;
    StaticQueue_t queueBuffer_;
    alignas(Input) uint8_t queueBytes_[sizeof(Input) * config::inputQueue];
    QueueHandle_t queue_ = nullptr;

    Record recent_[config::ramRecords];
    size_t recentCount_ = 0;
    size_t recentHead_ = 0;
    Record pending_[config::writeBatch];
    size_t pendingCount_ = 0;
    uint32_t lastFlush_ = 0;
    uint32_t sequence_ = 0;
    uint64_t lastArchivedUtc_ = 0;
    bool pendingClock_ = false;
    TelemetryStatus status_;
    std::atomic<uint32_t> queueDrops_{0};
};
}  // namespace mka
