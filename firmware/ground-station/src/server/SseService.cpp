#include "SseService.h"

#include "CommandJson.h"
#include "TelemetryJson.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mka {
bool SseService::canHandle(AsyncWebServerRequest* request) const {
    // ESPAsyncWebServer classifies EventSource requests separately from ordinary HTTP routes.
    return request->method() == HTTP_GET && request->url() == "/api/telemetry/events" &&
        (request->isSSE() || request->isHTTP());
}

void SseService::handleRequest(AsyncWebServerRequest* request) {
    Client* slot = nullptr;
    for (auto& client : slots_) {
        if (!client.inUse) {
            slot = &client;
            break;
        }
    }
    if (!slot) {
        auto* response = request->beginResponse(503, "text/plain", "SSE client limit reached");
        response->addHeader("Retry-After", "3");
        request->send(response);
        return;
    }

    SampleIdentity cursor;
    const auto* header = request->getHeader("Last-Event-ID");
    const bool supplied = header && header->value().length() != 0;
    const bool parsed = supplied && parseEventId(header->value().c_str(), cursor);
    const auto start = telemetry_.replayStart(parsed, cursor);
    *slot = {};
    slot->inUse = true;
    slot->after = start.after;
    slot->initialGap = start.gap || (supplied && !parsed);
    ++clients_;

    request->onDisconnect([this, slot]() {
        slot->inUse = false;
        --clients_;
    });
    request->client()->setAckTimeout(10000);
    // AsyncEventSource accepts only uint32_t IDs. Write SSE frames over the library's
    // generic chunked response while retaining its TCP-level backpressure.
    auto* response = request->beginChunkedResponse("text/event-stream",
        [this, slot](uint8_t* output, size_t capacity, size_t) {
            return fill(*slot, output, capacity);
        });
    response->addHeader("Cache-Control", "no-cache");
    request->send(response);
}

size_t SseService::fill(Client& client, uint8_t* output, size_t capacity) {
    if (!capacity) return RESPONSE_TRY_AGAIN;
    if (client.offset == client.length) {
        client.offset = client.length = 0;
        prepare(client);
    }
    if (!client.length) return RESPONSE_TRY_AGAIN;
    const auto count = std::min(capacity, client.length - client.offset);
    memcpy(output, client.frame + client.offset, count);
    client.offset += count;
    client.lastSend = millis();
    return count;
}

void SseService::prepare(Client& client) {
    const bool synced = telemetry_.status().synchronized;
    if (!client.clockSent || client.clockSynced != synced) {
        client.clockSent = true;
        client.clockSynced = synced;
        writeFrame(client, synced
            ? "retry: 3000\nevent: station_clock\ndata: {\"synchronized\":true}\n\n"
            : "retry: 3000\nevent: station_clock\ndata: {\"synchronized\":false}\n\n");
        return;
    }
    if (client.initialGap) {
        client.initialGap = false;
        writeGap(client, "cursor_outside_history");
        return;
    }

    CommandStatus status;
    if (config::transceiver && radio_.commandEvent(client.commandCursor, status)) {
        JsonDocument json;
        writeCommandStatus(json.to<JsonObject>(), status);
        if (writeJsonEvent(client, "command_status", json)) return;
    }

    if (config::transceiver) {
        const auto snapshot = radio_.status();
        if (!client.powerSent || !(snapshot.stationPower == client.stationPower) ||
            !(snapshot.spacecraftPower == client.spacecraftPower)) {
            JsonDocument json;
            writePowerStatus(json["station"].to<JsonObject>(), snapshot.stationPower);
            writePowerStatus(json["spacecraft"].to<JsonObject>(), snapshot.spacecraftPower);
            if (writeJsonEvent(client, "power_status", json)) {
                client.stationPower = snapshot.stationPower;
                client.spacecraftPower = snapshot.spacecraftPower;
                client.powerSent = true;
                return;
            }
        }
    }

    for (int skipped = 0; skipped < 8; ++skipped) {
        Reading reading;
        const auto result = telemetry_.next(client.after, UINT32_MAX, reading);
        if (result == ReadResult::End || result == ReadResult::WaitingForClock) break;
        if (client.after && reading.record.sequence > client.after + 1) {
            client.after = reading.record.sequence - 1;
            writeGap(client, "records_unavailable");
            return;
        }
        client.after = reading.record.sequence;
        if (result == ReadResult::Record) {
            writePacket(client, reading);
            return;
        }
        if (result == ReadResult::Unreadable) {
            writeGap(client, "record_unreadable");
            return;
        }
        if (result == ReadResult::Unanchored && !client.unanchoredReported) {
            client.unanchoredReported = true;
            writeGap(client, "utc_unavailable");
            return;
        }
    }
    if (millis() - client.lastSend >= config::heartbeatMs) writeFrame(client, ": heartbeat\n\n");
}

bool SseService::writeJsonEvent(Client& client, const char* event, const JsonDocument& json) {
    const int offset = snprintf(client.frame, sizeof(client.frame), "event: %s\ndata: ", event);
    if (offset < 0 || json.overflowed() ||
        size_t(offset) + measureJson(json) + 2 > sizeof(client.frame)) return false;
    const auto length = offset + serializeJson(json, client.frame + offset, sizeof(client.frame) - offset);
    client.frame[length] = client.frame[length + 1] = '\n';
    client.length = length + 2;
    return true;
}

void SseService::writeFrame(Client& client, const char* frame) {
    client.length = strlen(frame);
    memcpy(client.frame, frame, client.length);
}

void SseService::writeGap(Client& client, const char* reason) {
    client.length = snprintf(client.frame, sizeof(client.frame),
        "event: history_gap\ndata: {\"reason\":\"%s\"}\n\n", reason);
}

void SseService::writePacket(Client& client, const Reading& reading) {
    client.length = formatTelemetryEvent(client.frame, sizeof(client.frame), reading);
    if (!client.length) writeGap(client, "serialization_failed");
}
}  // namespace mka
