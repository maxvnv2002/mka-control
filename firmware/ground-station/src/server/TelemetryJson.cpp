#include "TelemetryJson.h"

#include <cstdio>
#include <cstring>

#include "config.h"

namespace mka {
namespace {
void formatSession(char (&text)[32], const Reading& reading, const Packet& packet) {
    if (packet.version == 2) {
        snprintf(text, sizeof(text), "station-%lu", static_cast<unsigned long>(reading.record.boot));
    } else {
        snprintf(text, sizeof(text), "mka-%u-session-%lu", unsigned(packet.spacecraft),
                 static_cast<unsigned long>(packet.session));
    }
}

void writeAxes(JsonObject object, const int16_t (&values)[3], double scale) {
    object["x"] = values[0] * scale;
    object["y"] = values[1] * scale;
    object["z"] = values[2] * scale;
}

void writeV2(JsonObject data, const TelemetryV2& t) {
    auto gps = data["gps"].to<JsonObject>();
    gps["fix"] = t.gpsFix == 2 ? "3d" : t.gpsFix == 1 ? "2d" : "none";
    if (t.has(TelemetryV2::Gps)) {
        gps["latitude_deg"] = t.latitude / 10000000.0;
        gps["longitude_deg"] = t.longitude / 10000000.0;
    }
    if (t.has(TelemetryV2::Altitude)) gps["altitude_m"] = t.altitudeCm / 100.0;
    if (t.has(TelemetryV2::Compass)) data["compass_heading_deg"] = t.headingCdeg / 100.0;
    if (t.has(TelemetryV2::Gyro)) writeAxes(data["gyro_deg_s"].to<JsonObject>(), t.gyro, 0.01);
    if (t.has(TelemetryV2::Accel)) writeAxes(data["accel_m_s2"].to<JsonObject>(), t.accel, 0.01);
    if (t.has(TelemetryV2::Magnetometer)) writeAxes(data["magnetometer_uT"].to<JsonObject>(), t.mag, 0.1);
    if (t.has(TelemetryV2::Temperature)) data["temperature_c"] = t.temperatureCdeg / 100.0;
    constexpr const char* channels[]{"1", "2", "3"};
    for (unsigned i = 0; i < 3; ++i) {
        if (t.has(TelemetryV2::voltage(i))) data["batteries"][channels[i]]["voltage_v"] = t.batteries[i].millivolts / 1000.0;
        if (t.has(TelemetryV2::percent(i))) data["batteries"][channels[i]]["percent"] = t.batteries[i].percent;
        if (t.has(TelemetryV2::Transistors)) data["transistors"][channels[i]] = (t.transistors >> i) & 1;
    }
}

bool consumeNumber(const char*& text, uint64_t max, uint64_t& value) {
    if (!text || *text < '0' || *text > '9') return false;
    value = 0;
    do {
        const auto digit = unsigned(*text - '0');
        if (digit > max || value > (max - digit) / 10) return false;
        value = value * 10 + digit;
        ++text;
    } while (*text >= '0' && *text <= '9');
    return true;
}
}  // namespace

bool parseDecimal(const char* text, uint64_t max, uint64_t& value) {
    return consumeNumber(text, max, value) && *text == '\0';
}

bool parseEventId(const char* text, SampleIdentity& out) {
    out = {};
    if (text && strncmp(text, "station-", 8) == 0) {
        text += 8;
        uint64_t boot, id;
        if (!consumeNumber(text, UINT32_MAX, boot) || !boot || *text++ != ':' ||
            !parseDecimal(text, UINT32_MAX, id) || !id) return false;
        out.stationBoot = boot;
        out.packet = id;
        return true;
    }
    if (!text || strncmp(text, "mka-", 4) != 0) return false;
    text += 4;
    uint64_t spacecraft, session, id;
    if (!consumeNumber(text, UINT8_MAX, spacecraft) || strncmp(text, "-session-", 9) != 0) return false;
    text += 9;
    if (!consumeNumber(text, UINT32_MAX, session) || *text++ != ':' ||
        !parseDecimal(text, UINT32_MAX, id)) return false;
    out.spacecraft = spacecraft;
    out.session = session;
    out.packet = id;
    return true;
}

bool writeTelemetry(JsonObject json, const Reading& reading) {
    Packet packet{};
    if (!reading.record.decodePacket(packet)) return false;
    char session[32];
    formatSession(session, reading, packet);
    json["version"] = 1;
    json["session_id"] = session;
    json["packet_id"] = packet.version == 2 ? reading.record.sequence : packet.id;
    json["onboard_ms"] = packet.onboardMs;
    if (reading.utc) {
        json["timestamp_ms"] = reading.utc;
    } else {
        json["timestamp_ms"] = nullptr;
        json["rx_uptime_ms"] = reading.record.time;
        json["rx_boot_id"] = reading.record.boot;
    }

    auto data = json["data"].to<JsonObject>();
    if (reading.record.rssiCode) data["radio"]["rssi_dbm"] = packetRssiDbm(reading.record.rssiCode);
    if (packet.version == 2) {
        auto source = json["source"].to<JsonObject>();
        source["spacecraft_id"] = packet.spacecraft;
        source["session_id"] = packet.session;
        source["packet_id"] = packet.id;
        source["uptime_ms"] = packet.onboardMs;
        source["protocol_version"] = packet.version;
        writeV2(data, packet.telemetry);
        return true;
    }
    if (packet.has(Packet::Battery)) data["battery_v"] = packet.batteryMv / 1000.0;
    if (packet.has(Packet::Solar)) data["solar_v"] = packet.solarMv / 1000.0;
    if (reading.record.profile == config::imuBench) {
        if (packet.has(Packet::Gyro)) {
            writeAxes(data["gyro_deg_s"].to<JsonObject>(), packet.gyro, config::benchGyroDegPerCount);
        }
        if (packet.has(Packet::Accel)) {
            writeAxes(data["accel_m_s2"].to<JsonObject>(), packet.accel,
                      config::benchAccelMetersPerSecondSquaredPerCount);
        }
    }
    if (packet.has(Packet::Gps)) {
        auto gps = data["gps"].to<JsonObject>();
        gps["fix"] = "3d";
        gps["latitude_deg"] = packet.latitude / 10000000.0;
        gps["longitude_deg"] = packet.longitude / 10000000.0;
        gps["altitude_m"] = packet.altitudeCm / 100.0;
    }
    return true;
}

size_t formatTelemetryEvent(char* output, size_t capacity, const Reading& reading) {
    if (!reading.utc) return 0;
    JsonDocument json;
    if (!writeTelemetry(json.to<JsonObject>(), reading) || json.overflowed()) return 0;

    const char* session = json["session_id"];
    const auto packet = json["packet_id"].as<uint32_t>();
    const int prefix = snprintf(output, capacity, "id: %s:%lu\nevent: telemetry\ndata: ", session,
                                static_cast<unsigned long>(packet));
    const size_t size = measureJson(json);
    if (prefix < 0 || size_t(prefix) + size + 2 > capacity) return 0;
    size_t length = prefix + serializeJson(json, output + prefix, capacity - prefix);
    output[length++] = '\n';
    output[length++] = '\n';
    return length;
}
}  // namespace mka
