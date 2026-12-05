#include "TelemetryService.h"
#include "storage/SdArchive.h"

#include <esp_system.h>
#include <esp_timer.h>
#include <algorithm>
#include <cstring>

namespace mka {
namespace {
constexpr uint8_t acceptedSpacecraft = config::injection ? 1 : config::spacecraft;

class Lock {
public:
    explicit Lock(SemaphoreHandle_t mutex) : mutex_(mutex) { xSemaphoreTake(mutex_, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(mutex_); }

private:
    SemaphoreHandle_t mutex_;
};
}  // namespace

uint64_t uptimeMs() {
    return esp_timer_get_time() / 1000;
}

bool TelemetryService::begin(const char* archiveDirectory) {
    mutex_ = xSemaphoreCreateMutexStatic(&mutexBuffer_);
    queue_ = xQueueCreateStatic(config::inputQueue, sizeof(Input), queueBytes_, &queueBuffer_);
    storage_.begin(archiveDirectory);
    sequence_ = storage_.newest();
    lastArchivedUtc_ = storage_.latestUtc();
    Record previous;
    Packet packet{};
    if (storage_.read(storage_.newestPacket(acceptedSpacecraft), previous) && previous.decodePacket(packet)) {
        order_.accept(packet);
    }
    do {
        status_.boot = esp_random();
    } while (!status_.boot || storage_.hasBoot(status_.boot));
    status_.running = xTaskCreate(task, "telemetry", 4096, this, 1, nullptr) == pdPASS;
    return status_.running;
}

uint32_t TelemetryService::nextInjectionSession() const {
    Lock lock(mutex_);
    return order_.hasLatest() ? order_.session() + 1 : 7;
}

void TelemetryService::submit(const Frame& frame, const Packet& packet) {
    const Input input{uptimeMs(), frame, packet};
    if (xQueueSend(queue_, &input, 0) != pdPASS) ++queueDrops_;
}

void TelemetryService::task(void* context) {
    static_cast<TelemetryService*>(context)->run();
}

void TelemetryService::run() {
    for (;;) {
        Input input;
        const bool received = xQueueReceive(queue_, &input, pdMS_TO_TICKS(100)) == pdPASS;
        Lock lock(mutex_);
        if (pendingClock_) queueAnchor();
        if (received) accept(input);
        if (pendingCount_ && millis() - lastFlush_ >= config::flushIntervalMs) flush();
    }
}

void TelemetryService::match(const SampleIdentity& identity, HistoryMatch& result) const {
    storage_.match(identity, result);
    for (size_t i = 0; i < recentCount_; ++i) {
        const auto& item = recent(i);
        Packet packet{};
        if (item.decodePacket(packet) && packet.spacecraft == identity.spacecraft &&
            packet.session == identity.session) {
            result.add(item.sequence, packet.id, identity.packet);
        }
    }
}

void TelemetryService::accept(const Input& input) {
    const auto& packet = input.packet;
    if (packet.spacecraft != acceptedSpacecraft) {
        ++status_.otherSpacecraft;
        return;
    }
    HistoryMatch known;
    if (order_.hasLatest() && (packet.session != order_.session() || packet.id < order_.id())) {
        SampleIdentity identity;
        identity.spacecraft = packet.spacecraft;
        identity.session = packet.session;
        identity.packet = packet.id;
        match(identity, known);
    }
    switch (order_.check(packet, known.newest, known.exact)) {
        case OrderResult::Duplicate: ++status_.duplicates; return;
        case OrderResult::OutOfOrder: ++status_.outOfOrder; return;
        case OrderResult::RetiredSession: ++status_.retiredSessions; return;
        case OrderResult::Accepted: break;
    }
    if (sequence_ == UINT32_MAX) {
        ++queueDrops_;
        return;
    }
    order_.accept(packet);
    ++status_.accepted;
    status_.lastAcceptedMs = input.time;
    status_.lastRssiCode = input.frame.rssiCode;
    Record record;
    record.time = input.time;
    record.utc = clock_.toUtc(input.time);
    record.size = input.frame.size;
    record.profile = config::imuProfile;
    record.rssiCode = input.frame.rssiCode;
    memcpy(record.bytes, input.frame.bytes, record.size);
    queueRecord(record);
    if (config::sdEnabled) archiveTelemetryOnSd(record);
    recent_[recentHead_] = record;
    recentHead_ = (recentHead_ + 1) % config::ramRecords;
    recentCount_ = std::min(recentCount_ + 1, config::ramRecords);
}

void TelemetryService::queueRecord(Record& record) {
    record.sequence = ++sequence_;
    record.boot = status_.boot;
    if (!storage_.status().enabled) return;
    if (!pendingCount_) lastFlush_ = millis();
    pending_[pendingCount_++] = record;
    if (pendingCount_ == config::writeBatch) flush();
}

void TelemetryService::queueAnchor() {
    pendingClock_ = false;
    if (!storage_.status().enabled || sequence_ == UINT32_MAX) return;
    Record anchor;
    anchor.time = clock_.epoch();
    queueRecord(anchor);
    flush();
}

void TelemetryService::flush() {
    storage_.append(pending_, pendingCount_);
    pendingCount_ = 0;
}

const Record& TelemetryService::recent(size_t fromOldest) const {
    const size_t index = (recentHead_ + config::ramRecords - recentCount_ + fromOldest) % config::ramRecords;
    return recent_[index];
}

uint32_t TelemetryService::oldest() const {
    const uint32_t disk = storage_.oldest();
    const uint32_t ram = recentCount_ ? recent(0).sequence : 0;
    return disk && ram ? std::min(disk, ram) : std::max(disk, ram);
}

uint32_t TelemetryService::newest() const {
    return std::max(storage_.newest(), recentCount_ ? recent(recentCount_ - 1).sequence : 0);
}

TelemetryStatus TelemetryService::status() const {
    Lock lock(mutex_);
    auto copy = status_;
    copy.storage = storage_.status();
    copy.oldest = oldest();
    copy.newest = newest();
    copy.ramRecords = recentCount_;
    copy.pendingWrites = pendingCount_;
    copy.clockEpochMs = clock_.epoch();
    copy.synchronized = copy.clockEpochMs != 0;
    copy.queueDrops = queueDrops_.load();
    copy.dropped = copy.queueDrops + copy.duplicates + copy.outOfOrder + copy.retiredSessions + copy.otherSpacecraft;
    return copy;
}

SyncResult TelemetryService::synchronize(uint64_t unixMs) {
    Lock lock(mutex_);
    const auto result = clock_.synchronize(unixMs, uptimeMs(), lastArchivedUtc_);
    if (result == SyncResult::Set) pendingClock_ = true;
    return result;
}

ReplayStart TelemetryService::replayStart(bool hasCursor, const SampleIdentity& identity) {
    Lock lock(mutex_);
    const uint32_t first = oldest();
    const uint32_t after = first ? first - 1 : 0;
    if (!hasCursor) return {after, after != 0};

    if (identity.stationBoot) {
        Reading reading;
        for (size_t i = 0; i < recentCount_; ++i) {
            const auto& record = recent(i);
            if (record.sequence == identity.packet && record.boot == identity.stationBoot && record.size == telemetrySize) {
                return {record.sequence, false};
            }
        }
        if (storage_.read(identity.packet, reading.record) && reading.record.boot == identity.stationBoot &&
            reading.record.size == telemetrySize) return {reading.record.sequence, false};
        return {after, true};
    }

    HistoryMatch found;
    match(identity, found);
    if (found.exact) return {found.exact, false};
    if (found.firstHigher) return {found.firstHigher - 1, true};
    if (found.newest) return {found.newest, true};
    return {after, true};
}

ReadResult TelemetryService::classify(Reading& out) const {
    const auto& record = out.record;
    if (record.anchor()) return ReadResult::Anchor;
    out.utc = record.utc;
    if (out.utc) return ReadResult::Record;

    const auto epoch = record.boot == status_.boot ? clock_.epoch() : storage_.anchorFor(record.boot);
    if (epoch) {
        out.utc = epoch + record.time;
        return ReadResult::Record;
    }
    return record.boot == status_.boot ? ReadResult::WaitingForClock : ReadResult::Unanchored;
}

ReadResult TelemetryService::next(uint32_t after, uint32_t through, Reading& out) {
    Lock lock(mutex_);
    const auto disk = storage_.next(after);
    for (size_t i = 0; i < recentCount_; ++i) {
        const auto& record = recent(i);
        if (record.sequence <= after) continue;
        if (record.sequence <= through && (!disk || record.sequence <= disk)) {
            out.record = record;
            return classify(out);
        }
        break;
    }
    if (!disk || disk > through) return ReadResult::End;
    if (!storage_.read(disk, out.record)) {
        out.record.sequence = disk;
        return ReadResult::Unreadable;
    }
    return classify(out);
}

ReadResult TelemetryService::latest(Reading& out) {
    Lock lock(mutex_);
    if (recentCount_) {
        out.record = recent(recentCount_ - 1);
        return classify(out);
    }
    const auto sequence = storage_.newestPacket();
    if (!sequence) return ReadResult::End;
    if (!storage_.read(sequence, out.record)) return ReadResult::Unreadable;
    return classify(out);
}
}  // namespace mka
