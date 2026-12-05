#include "SdLog.h"

#include <cstdio>

#include "server/CommandJson.h"
#include "server/TelemetryJson.h"

namespace mka {
const char* sdStateName(SdState state) {
    switch (state) {
        case SdState::Disabled: return "disabled";
        case SdState::Starting: return "starting";
        case SdState::Ready: return "ready";
        case SdState::NoCard: return "no_card";
        case SdState::MountError: return "mount_error";
        case SdState::Full: return "full";
        case SdState::WriteError: return "write_error";
        case SdState::WorkerError: return "worker_error";
    }
    return "write_error";
}

bool SdQueue::push(const SdItem& item) {
    if (count_ == config::sdQueue) return false;
    items_[(head_ + count_) % config::sdQueue] = item;
    ++count_;
    return true;
}

bool SdQueue::pop(SdItem& item) {
    if (!count_) return false;
    item = items_[head_];
    head_ = (head_ + 1) % config::sdQueue;
    --count_;
    return true;
}

SdState SdLog::begin(bool enabled) {
    if (!enabled) return state_ = SdState::Disabled;
    state_ = files_.mount();
    if (state_ == SdState::Ready &&
        (!files_.tail(SdStream::Telemetry, tails_[0]) || !files_.tail(SdStream::Commands, tails_[1]))) {
        state_ = SdState::MountError;
    }
    return state_;
}

SdState SdLog::append(SdStream stream, const char* line, size_t length) {
    if (state_ != SdState::Ready) return state_;
    if (!length || length > maxBytes_ || line[length - 1] != '\n') return state_ = SdState::WriteError;
    auto& tail = tails_[unsigned(stream)];
    if (!tail.index || !tail.complete || tail.bytes > maxBytes_ - length) {
        if (tail.index >= config::sdLastSegment) return state_ = SdState::Full;
        ++tail.index;
        tail.bytes = 0;
        tail.complete = true;
    }
    const auto result = files_.append(stream, tail.index, line, length);
    if (result == SdState::Ready) tail.bytes += length;
    return state_ = result;
}

size_t formatSdRecord(char* out, size_t capacity, const SdItem& item, uint64_t stationId, uint64_t clockEpoch) {
    JsonDocument doc;
    const auto& record = item.reading;
    const bool telemetry = item.stream == SdStream::Telemetry;
    if (telemetry) {
        Reading reading;
        reading.record = record;
        reading.utc = record.utc;
        if (!writeTelemetry(doc.to<JsonObject>(), reading)) return 0;
        if (!doc["source"].is<JsonObject>()) {
            Packet packet{};
            if (!record.decodePacket(packet)) return 0;
            auto source = doc["source"].to<JsonObject>();
            source["spacecraft_id"] = packet.spacecraft;
            source["session_id"] = packet.session;
            source["packet_id"] = packet.id;
            source["uptime_ms"] = packet.onboardMs;
            source["protocol_version"] = packet.version;
        }
    } else {
        writeCommandStatus(doc.to<JsonObject>(), item.command);
        if (item.command.ackReceived && !item.command.command.isPower()) doc["actual_state"] = item.command.actual;
    }
    char station[13];
    snprintf(station, sizeof(station), "%012llx", static_cast<unsigned long long>(stationId & 0xffffffffffffULL));
    doc["schema_version"] = 1;
    doc["station_id"] = station;
    doc["station_boot_id"] = record.boot;
    const auto uptime = telemetry ? record.time : item.command.eventUptimeMs;
    doc[telemetry ? "rx_uptime_ms" : "event_uptime_ms"] = uptime;
    const auto utc = telemetry ? record.utc : clockEpoch ? clockEpoch + uptime : 0;
    if (utc) doc["timestamp_ms"] = utc;
    else doc["timestamp_ms"] = nullptr;
    doc["time_source"] = utc ? (telemetry ? "station_utc" : "station_utc_from_uptime") : "station_uptime";
    const auto size = measureJson(doc);
    if (doc.overflowed() || size >= capacity || serializeJson(doc, out, capacity) != size) return 0;
    out[size] = '\n';
    return size + 1;
}
}  // namespace mka
