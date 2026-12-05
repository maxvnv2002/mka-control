#include "storage/SdArchive.h"
#include "telemetry/ArchiveMount.h"
#include "HttpServer.h"

#include <AsyncJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <algorithm>
#include <cstring>

#include "CommandJson.h"
#include "TelemetryJson.h"

namespace mka {
namespace {
constexpr char statusPath[] = "/api/station/status";
constexpr char timePath[] = "/api/station/time";
constexpr size_t historyPacketBytes = 960;

void sendJson(AsyncWebServerRequest* request, int code, const char* body) {
    auto* response = request->beginResponse(code, "application/json", body);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
}

void sendJson(AsyncWebServerRequest* request, const JsonDocument& json, int code = 200) {
    if (json.overflowed()) {
        sendJson(request, 503, "{\"error\":\"low_memory\"}");
        return;
    }
    const auto size = measureJson(json);
    auto* response = request->beginResponseStream("application/json", size + 1);
    response->addHeader("Cache-Control", "no-store");
    if (serializeJson(json, *response) != size) {
        delete response;
        sendJson(request, 503, "{\"error\":\"low_memory\"}");
        return;
    }
    response->setCode(code);
    request->send(response);
}

bool queryNumber(AsyncWebServerRequest* request, const char* key, uint64_t max, uint64_t& value) {
    const auto* parameter = request->getParam(key);
    return !parameter || parseDecimal(parameter->value().c_str(), max, value);
}

bool sameOrigin(AsyncWebServerRequest* request, const char* markerHeader) {
    const auto* marker = request->getHeader(markerHeader);
    if (!marker || marker->value() != "1") return false;
    const String host = request->host();
    if (host != String(config::stationIp) + ":" + config::httpPort &&
        (config::httpPort != 80 || host != config::stationIp)) return false;
    const auto* origin = request->getHeader("Origin");
    return !origin || origin->value() == String("http://") + host;
}
}  // namespace

void HttpServer::begin(bool webMounted, bool apStarted) {
    webMounted_ = webMounted;
    apStarted_ = apStarted;
    server_.on(statusPath, HTTP_GET, [this](AsyncWebServerRequest* request) { status(request); });
    server_.on(timePath, HTTP_POST, [this](AsyncWebServerRequest* request) { synchronize(request); });
    server_.on("/api/telemetry/latest", HTTP_GET, [this](AsyncWebServerRequest* request) { latest(request); });
    server_.on("/api/telemetry/history", HTTP_GET, [this](AsyncWebServerRequest* request) { history(request); });
    auto* postCommand = new AsyncCallbackJsonWebHandler("/api/commands",
        [this](AsyncWebServerRequest* request, JsonVariant& json) { enqueueCommand(request, json); });
    postCommand->setMethod(HTTP_POST);
    postCommand->setMaxContentLength(192);
    server_.addHandler(postCommand);
    for (const bool remote : {false, true}) {
        const char* path = remote ? "/api/radio/spacecraft/power" : "/api/radio/station/power";
        auto* postPower = new AsyncCallbackJsonWebHandler(path,
            [this, remote](AsyncWebServerRequest* request, JsonVariant& json) { setPower(request, json, remote); });
        postPower->setMethod(HTTP_POST);
        postPower->setMaxContentLength(128);
        server_.addHandler(postPower);
    }
    server_.on("/api/commands", HTTP_GET, [this](AsyncWebServerRequest* request) { commandStatus(request); });
    sse_ = new SseService(telemetry_, radio_);
    server_.addHandler(sse_);
    if (webMounted_ && LittleFS.exists("/index.html")) {
        server_.serveStatic("/", LittleFS, "/").setDefaultFile("index.html").setCacheControl("no-cache");
    } else {
        server_.on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
            request->send(503, "text/plain; charset=utf-8",
                "Файлы МКА Control не загружены. Выполните pio run -t uploadfs.\n"
                "Диагностика доступна на /api/station/status");
        });
    }
    server_.onNotFound([](AsyncWebServerRequest* request) {
        sendJson(request, 404, "{\"error\":\"not_found\"}");
    });
    server_.begin();
}

void HttpServer::status(AsyncWebServerRequest* request) {
    const auto radio = radio_.status();
    const auto telemetry = telemetry_.status();
    const auto uptime = uptimeMs();
    JsonDocument doc;
    doc["firmware_version"] = config::version;
    doc["uptime_ms"] = uptime;
    doc["boot_id"] = telemetry.boot;
    doc["sse_clients"] = sse_->clients();
    doc["telemetry_task_running"] = telemetry.running;

    auto wifi = doc["wifi"].to<JsonObject>();
    wifi["mode"] = apStarted_ ? "ap" : "unavailable";
    wifi["clients"] = WiFi.softAPgetStationNum();
    wifi["ip"] = apStarted_ ? config::stationIp : "";

    auto link = doc["radio"].to<JsonObject>();
    link["source"] = config::injection ? "injection" : "uart";
    link["spacecraft_filter"] = config::injection ? 1 : config::spacecraft;
    link["imu_profile"] = config::imuProfile;
    link["uart_initialized"] = radio.initialized;
    if (radio.initialized) link["aux_high"] = radio.auxHigh;
    else link["aux_high"] = nullptr;
    link["bytes_received"] = radio.bytes;
    link["valid_packets"] = radio.decoder.valid;
    link["crc_errors"] = radio.decoder.crc;
    link["length_errors"] = radio.decoder.length;
    link["version_errors"] = radio.decoder.version;
    link["type_errors"] = radio.decoder.type;
    link["payload_errors"] = radio.decoder.payload;
    link["decode_errors"] = radio.decoder.length + radio.decoder.version + radio.decoder.type + radio.decoder.payload;
    link["partial_frames"] = radio.decoder.partial;
    link["noise_bytes"] = radio.decoder.noise;
    link["uart_overruns"] = radio.uartOverruns;
    link["uart_line_errors"] = radio.uartErrors;
    link["accepted_packets"] = telemetry.accepted;
    link["dropped_packets"] = telemetry.dropped;
    link["queue_drops"] = telemetry.queueDrops;
    link["duplicates"] = telemetry.duplicates;
    link["out_of_order"] = telemetry.outOfOrder;
    link["retired_session_packets"] = telemetry.retiredSessions;
    link["other_spacecraft_packets"] = telemetry.otherSpacecraft;
    if (telemetry.accepted) link["last_packet_age_ms"] = uptime - telemetry.lastAcceptedMs;
    else link["last_packet_age_ms"] = nullptr;

    link["transceiver"] = config::transceiver;
    link["tx_armed"] = radio.armed;
    link["station_power_dbm"] = nullptr;
    if (radio.powerDbm) link["station_power_dbm"] = radio.powerDbm;
    link["spacecraft_power_dbm"] = nullptr;
    if (radio.spacecraftPower.confirmed) link["spacecraft_power_dbm"] = radio.spacecraftPower.confirmed;
    link["rssi_dbm"] = nullptr;
    if (telemetry.lastRssiCode) link["rssi_dbm"] = packetRssiDbm(telemetry.lastRssiCode);
    link["packet_rssi_enabled"] = radio.packetRssiEnabled;
    link["snr_db"] = nullptr;
    link["estimated_lost_packets"] = nullptr;
    link["delivery_percent"] = nullptr;
    link["last_exchange_age_ms"] = nullptr;
    if (radio.acksReceived && uptime >= radio.lastAckUptimeMs) link["last_exchange_age_ms"] = uptime - radio.lastAckUptimeMs;
    if (config::transceiver) {
        auto power = link["power"].to<JsonObject>();
        writePowerStatus(power["station"].to<JsonObject>(), radio.stationPower);
        writePowerStatus(power["spacecraft"].to<JsonObject>(), radio.spacecraftPower);
        link["command_session_available"] = radio.commandSession != 0;
        if (radio.commandSession) link["command_session_id"] = radio.commandSession;
        link["e220_state"] = radio.e220State;
        link["e220_error"] = radio.e220Error;
        link["e220_error_name"] = radio.e220ErrorName;
        auto startup = link["tx_startup"].to<JsonObject>();
        startup["mode"] = config::autoArmOnBoot ? "automatic" : "manual";
        startup["result"] = radio.txStartupResult;
        if (radio.txStartupReason) startup["reason"] = radio.txStartupReason;
        link["commands_sent"] = radio.commandsSent;
        link["acks_received"] = radio.acksReceived;
        if (radio.powerDbm) {
            link["channel"] = radio.channel;
            link["subpacket_bytes"] = radio.packetBytes;
        }
    }

    auto storage = doc["storage"].to<JsonObject>();
    storage["enabled"] = telemetry.storage.enabled;
    storage["web_mounted"] = webMounted_;
    storage["records"] = telemetry.storage.records;
    storage["ram_records"] = telemetry.ramRecords;
    storage["pending_writes"] = telemetry.pendingWrites;
    storage["oldest_cursor"] = telemetry.oldest;
    storage["newest_cursor"] = telemetry.newest;
    storage["write_errors"] = telemetry.storage.writeErrors;
    storage["read_errors"] = telemetry.storage.readErrors;
    storage["damaged_segments"] = telemetry.storage.damagedSegments;
    storage["rotated_records"] = telemetry.storage.rotatedRecords;
    storage["archive_mount"] = archiveMountState();
    const auto sd = sdArchiveStatus();
    const bool sdReady = sd.state == SdState::Ready;
    storage["archive_mode"] = sdReady ? "sd" : telemetry.storage.enabled ? "littlefs" : "ram";
    auto card = storage["sd"].to<JsonObject>();
    card["enabled"] = config::sdEnabled;
    card["state"] = sdStateName(sd.state);
    card["write_available"] = sdReady;
    if (sd.mounted || sd.state == SdState::NoCard) card["detected"] = sd.mounted;
    card["pending"] = sd.pending;
    card["written"] = sd.written;
    card["dropped"] = sd.dropped;
    if (sd.totalBytes) {
        card["total_bytes"] = sd.totalBytes;
        card["free_bytes"] = sd.freeBytes;
    }
    if (sd.written) card["last_write_uptime_ms"] = sd.lastWriteMs;


    auto clock = doc["clock"].to<JsonObject>();
    clock["synchronized"] = telemetry.synchronized;
    if (telemetry.synchronized) clock["epoch_ms"] = telemetry.clockEpochMs;
    clock["source"] = telemetry.synchronized ? "browser" : "none";
    doc["memory"]["free_heap_bytes"] = ESP.getFreeHeap();
    sendJson(request, doc);
}

void HttpServer::setPower(AsyncWebServerRequest* request, JsonVariantConst payload, bool remote) {
    if (request->url() != (remote ? "/api/radio/spacecraft/power" : "/api/radio/station/power")) {
        sendJson(request, 404, "{\"error\":\"not_found\"}");
        return;
    }
    if (!sameOrigin(request, "X-MKA-Command")) {
        sendJson(request, 403, "{\"error\":\"command_origin\"}");
        return;
    }
    if (!config::transceiver) {
        sendJson(request, 503, "{\"error\":\"power_unavailable\"}");
        return;
    }
    if (!payload["dbm"].is<uint8_t>() || !validPowerDbm(payload["dbm"].as<uint8_t>())) {
        sendJson(request, 400, "{\"error\":\"invalid_power\"}");
        return;
    }
    const auto dbm = payload["dbm"].as<uint8_t>();
    const auto radio = radio_.status();
    const auto ceiling = remote ? radio.spacecraftPower.ceiling : maxTxPowerDbm;
    if (ceiling && dbm > ceiling) {
        sendJson(request, 403, "{\"error\":\"power_limit\"}");
        return;
    }
    if (dbm > 21 && (!payload["bench_confirmed"].is<bool>() || !payload["bench_confirmed"].as<bool>())) {
        sendJson(request, 403, "{\"error\":\"bench_confirmation_required\"}");
        return;
    }
    uint32_t operation = 0;
    switch (radio_.requestPower(remote, dbm, operation)) {
        case E220Receiver::PowerRequest::Unavailable:
            sendJson(request, 503, "{\"error\":\"power_unavailable\"}"); return;
        case E220Receiver::PowerRequest::Busy:
            sendJson(request, 409, "{\"error\":\"power_busy\"}"); return;
        case E220Receiver::PowerRequest::Limit:
            sendJson(request, 403, "{\"error\":\"power_limit\"}"); return;
        case E220Receiver::PowerRequest::Accepted: break;
    }
    JsonDocument response;
    response["operation_id"] = operation;
    response["requested_dbm"] = dbm;
    sendJson(request, response, 202);
}

void HttpServer::enqueueCommand(AsyncWebServerRequest* request, JsonVariantConst payload) {
    if (request->url() != "/api/commands") {
        sendJson(request, 404, "{\"error\":\"not_found\"}");
        return;
    }
    if (!sameOrigin(request, "X-MKA-Command")) {
        sendJson(request, 403, "{\"error\":\"command_origin\"}");
        return;
    }
    const auto name = payload["command"].as<JsonString>();
    if (!payload.is<JsonObjectConst>() || name.size() != sizeof("SET_TRANSISTOR") - 1 ||
        memcmp(name.c_str(), "SET_TRANSISTOR", name.size()) != 0 ||
        !payload["channel"].is<uint8_t>() || !payload["state"].is<uint8_t>()) {
        sendJson(request, 400, "{\"error\":\"invalid_command\"}");
        return;
    }
    const Command command{setTransistor, payload["channel"].as<uint8_t>(), payload["state"].as<uint8_t>()};
    if (!command.valid()) {
        sendJson(request, 400, "{\"error\":\"invalid_command\"}");
        return;
    }
    CommandStatus status;
    switch (radio_.enqueue(command, status)) {
        case E220Receiver::Enqueue::Disabled:
            sendJson(request, 503, "{\"error\":\"radio_unavailable\"}");
            return;
        case E220Receiver::Enqueue::Full:
            sendJson(request, 429, "{\"error\":\"command_queue_full\"}");
            return;
        case E220Receiver::Enqueue::Accepted:
            break;
    }
    JsonDocument doc;
    writeCommandStatus(doc.to<JsonObject>(), status);
    sendJson(request, doc, 202);
}

void HttpServer::commandStatus(AsyncWebServerRequest* request) {
    constexpr char prefix[] = "/api/commands/";
    uint64_t id = 0, station = 0;
    CommandStatus status;
    const auto& url = request->url();
    if (!queryNumber(request, "station_session_id", UINT32_MAX, station)) {
        sendJson(request, 400, "{\"error\":\"invalid_station_session_id\"}");
        return;
    }
    if (!url.startsWith(prefix) || !parseDecimal(url.c_str() + sizeof(prefix) - 1, UINT32_MAX, id) ||
        !radio_.commandStatus(id, station, status)) {
        sendJson(request, 404, "{\"error\":\"unknown_command\"}");
        return;
    }
    JsonDocument doc;
    writeCommandStatus(doc.to<JsonObject>(), status);
    sendJson(request, doc);
}

void HttpServer::synchronize(AsyncWebServerRequest* request) {
    if (!sameOrigin(request, "X-MKA-Clock")) {
        sendJson(request, 403, "{\"error\":\"clock_origin\"}");
        return;
    }
    uint64_t unixMs = 0;
    if (!queryNumber(request, "unix_ms", UINT64_MAX, unixMs) || !unixMs) {
        sendJson(request, 400, "{\"error\":\"invalid_unix_ms\"}");
        return;
    }
    switch (telemetry_.synchronize(unixMs)) {
        case SyncResult::Invalid:
            sendJson(request, 400, "{\"error\":\"implausible_clock\"}");
            return;
        case SyncResult::BeforeHistory:
            sendJson(request, 409, "{\"error\":\"clock_before_archived_history\"}");
            return;
        case SyncResult::Set:
        case SyncResult::AlreadySet:
            sendJson(request, 200, "{\"synchronized\":true}");
            return;
    }
}

void HttpServer::latest(AsyncWebServerRequest* request) {
    Reading reading;
    switch (telemetry_.latest(reading)) {
        case ReadResult::End:
            sendJson(request, 404, "{\"error\":\"no_measurements\"}");
            return;
        case ReadResult::Record: {
            JsonDocument doc;
            if (writeTelemetry(doc.to<JsonObject>(), reading)) {
                sendJson(request, doc);
                return;
            }
            break;
        }
        case ReadResult::Unanchored:
        case ReadResult::WaitingForClock:
            sendJson(request, 503, "{\"error\":\"reception_utc_unavailable\"}");
            return;
        default: break;
    }
    sendJson(request, 503, "{\"error\":\"record_unreadable\"}");
}

void HttpServer::history(AsyncWebServerRequest* request) {
    const auto station = telemetry_.status();
    uint64_t after = 0, through = station.newest, limit = config::maxHistoryPage, unsynced = 0;
    if (!queryNumber(request, "after", UINT32_MAX, after) ||
        !queryNumber(request, "through", UINT32_MAX, through) ||
        !queryNumber(request, "limit", config::maxHistoryPage, limit) || !limit ||
        !queryNumber(request, "include_unsynced", 1, unsynced)) {
        sendJson(request, 400, "{\"error\":\"invalid_history_query\"}");
        return;
    }
    if (historyClients_ >= 2) {
        sendJson(request, 503, "{\"error\":\"history_client_limit\"}");
        return;
    }
    through = std::min<uint64_t>(through, station.newest);
    ++historyClients_;
    request->onDisconnect([this]() { --historyClients_; });
    request->client()->setAckTimeout(10000);

    auto* response = request->beginResponseStream("application/json", limit * (historyPacketBytes + 1) + 256);
    response->addHeader("Cache-Control", "no-store");
    constexpr char prefix[] = "{\"packets\":[";
    bool complete = response->print(prefix) == sizeof(prefix) - 1;
    bool gap = (station.oldest && after < station.oldest - 1);
    bool unavailableUtc = false;
    uint32_t cursor = after;
    size_t emitted = 0;
    bool ended = cursor >= through;
    for (size_t scanned = 0; complete && scanned < config::maxHistoryPage * 2 && emitted < limit && !ended; ++scanned) {
        Reading reading;
        const auto result = telemetry_.next(cursor, through, reading);
        if (result == ReadResult::End || (result == ReadResult::WaitingForClock && !unsynced)) {
            unavailableUtc |= result == ReadResult::WaitingForClock;
            if (result == ReadResult::End && cursor < through) {
                gap = true;
                cursor = through;
            }
            ended = true;
            break;
        }
        if (reading.record.sequence - cursor > 1) gap = true;
        cursor = reading.record.sequence;
        if (result == ReadResult::Anchor) continue;
        if (result == ReadResult::Unreadable) {
            gap = true;
            continue;
        }
        if (!reading.utc && !unsynced) {
            unavailableUtc = true;
            continue;
        }
        JsonDocument packet;
        if (!writeTelemetry(packet.to<JsonObject>(), reading) || packet.overflowed()) {
            gap = true;
            continue;
        }
        const auto size = measureJson(packet);
        if (size > historyPacketBytes) {
            gap = true;
            continue;
        }
        complete = (!emitted || response->print(',') == 1) && serializeJson(packet, *response) == size;
        ++emitted;
    }
    char suffix[224];
    const int suffixSize = snprintf(suffix, sizeof(suffix),
        "],\"next_after\":%lu,\"through\":%lu,\"oldest_cursor\":%lu,"
        "\"boot_id\":%lu,\"has_more\":%s,\"gap\":%s,\"utc_unavailable\":%s}",
        static_cast<unsigned long>(cursor), static_cast<unsigned long>(through),
        static_cast<unsigned long>(station.oldest), static_cast<unsigned long>(station.boot),
        !ended && cursor < through ? "true" : "false",
        gap ? "true" : "false", unavailableUtc ? "true" : "false");
    if (!complete || suffixSize < 0 || size_t(suffixSize) >= sizeof(suffix) ||
        response->print(suffix) != size_t(suffixSize)) {
        delete response;
        sendJson(request, 503, "{\"error\":\"low_memory\"}");
        return;
    }
    request->send(response);
}
}  // namespace mka
