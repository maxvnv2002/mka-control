#include <unity.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>

#include <ConsoleInput.h>
#include <PacketDecoder.h>
#include "server/CommandJson.h"
#include "server/TelemetryJson.h"
#include "storage/SdLog.h"
#include "telemetry/SessionOrder.h"
#include "telemetry/StationClock.h"
#include "telemetry/TelemetryStorage.h"

using namespace mka;

void setUp() {}
void tearDown() {}

namespace {
struct Sink {
    std::vector<Packet> packets;
    std::vector<uint16_t> rssiCodes;
    static void receive(void* context, const Frame& frame, const Packet& packet) {
        auto& sink = *static_cast<Sink*>(context);
        sink.packets.push_back(packet);
        sink.rssiCodes.push_back(frame.rssiCode);
    }
};

Frame baseFrame() {
    auto frame = referenceFrame();
    frame.size = baseSize;
    frame.bytes[2] = baseSize;
    frame.bytes[3] = 0x11;
    seal(frame);
    return frame;
}

Record sample(uint32_t sequence, uint32_t boot, uint32_t id, uint64_t time) {
    auto frame = referenceFrame();
    putU32(frame.bytes + 9, id);
    seal(frame);
    Record record;
    record.sequence = sequence;
    record.boot = boot;
    record.time = time;
    record.size = frame.size;
    record.profile = config::imuBench;
    std::memcpy(record.bytes, frame.bytes, frame.size);
    return record;
}

struct TempArchive {
    char path[32] = "/tmp/mka-archive-XXXXXX";
    TempArchive() { TEST_ASSERT_NOT_NULL(mkdtemp(path)); }
    ~TempArchive() {
        for (size_t i = 0; i < config::segmentCount; ++i) {
            unlink((std::string(path) + "/live-" + std::to_string(i) + ".bin").c_str());
        }
        rmdir(path);
    }
};

void reference48() {
    const auto frame = referenceFrame();
    TEST_ASSERT_EQUAL_HEX16(0x29b1, crc16(reinterpret_cast<const uint8_t*>("123456789"), 9));
    TEST_ASSERT_EQUAL_HEX16(0x3aa6, crc16(frame.bytes, 46));
    Packet p{};
    TEST_ASSERT_TRUE(decode(frame, p) == DecodeResult::Ok);
    TEST_ASSERT_EQUAL_UINT8(1, p.version);
    TEST_ASSERT_EQUAL_UINT8(2, p.type);
    TEST_ASSERT_EQUAL_UINT8(1, p.spacecraft);
    TEST_ASSERT_EQUAL_UINT32(7, p.session);
    TEST_ASSERT_EQUAL_UINT32(42, p.id);
    TEST_ASSERT_EQUAL_UINT32(210000, p.onboardMs);
    TEST_ASSERT_EQUAL_UINT16(8164, p.batteryMv);
    TEST_ASSERT_EQUAL_UINT16(5670, p.solarMv);
    const int16_t gyro[]{14, -8, 23};
    const int16_t accel[]{12, -8, 981};
    TEST_ASSERT_EQUAL_INT16_ARRAY(gyro, p.gyro, 3);
    TEST_ASSERT_EQUAL_INT16_ARRAY(accel, p.accel, 3);
    TEST_ASSERT_EQUAL_INT32(450194400, p.latitude);
    TEST_ASSERT_EQUAL_INT32(390308300, p.longitude);
    TEST_ASSERT_EQUAL_INT32(35000, p.altitudeCm);
    TEST_ASSERT_EQUAL_HEX8(0x1f, p.flags);
}

void base36() {
    const auto frame = baseFrame();
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    decoder.push(frame.bytes, frame.size);
    TEST_ASSERT_EQUAL_UINT(1, sink.packets.size());
    TEST_ASSERT_EQUAL_UINT8(1, sink.packets.front().type);
    TEST_ASSERT_FALSE(sink.packets.front().has(Packet::Gps));
}

void rejectsCrcAndRecovers() {
    auto frame = referenceFrame();
    frame.bytes[43] ^= 1;
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    decoder.push(frame.bytes, frame.size);
    TEST_ASSERT_TRUE(sink.packets.empty());
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().crc);
    frame = referenceFrame();
    decoder.push(frame.bytes, frame.size);
    TEST_ASSERT_EQUAL_UINT(1, sink.packets.size());
}

void rejectsWrongLengths() {
    auto wrong = baseFrame();
    wrong.bytes[3] = 0x12;
    seal(wrong);
    const uint8_t invalid[]{0xa5, 0x5a, 255};
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    decoder.push(invalid, sizeof(invalid));
    decoder.push(wrong.bytes, wrong.size);
    TEST_ASSERT_TRUE(sink.packets.empty());
    TEST_ASSERT_EQUAL_UINT32(2, decoder.stats().length);
}

void rejectsUnknownVersionAndType() {
    auto frame = referenceFrame();
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    frame.bytes[3] = 0x32;
    seal(frame);
    decoder.push(frame.bytes, frame.size);
    frame.bytes[3] = 0x1f;
    seal(frame);
    decoder.push(frame.bytes, frame.size);
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().version);
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().type);
    TEST_ASSERT_TRUE(sink.packets.empty());
}

void partialAndConsecutiveFrames() {
    const auto frame = referenceFrame();
    const auto base = baseFrame();
    std::vector<uint8_t> rest(frame.bytes + 16, frame.bytes + frame.size);
    rest.insert(rest.end(), base.bytes, base.bytes + base.size);
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    decoder.push(frame.bytes, 16);
    TEST_ASSERT_TRUE(sink.packets.empty());
    TEST_ASSERT_EQUAL_UINT(16, decoder.buffered());
    decoder.push(rest.data(), rest.size());
    TEST_ASSERT_EQUAL_UINT(2, sink.packets.size());
    TEST_ASSERT_EQUAL_UINT8(2, sink.packets[0].type);
    TEST_ASSERT_EQUAL_UINT8(1, sink.packets[1].type);
    TEST_ASSERT_EQUAL_UINT(0, decoder.buffered());
}

void recoversAfterIdleAndNoise() {
    const uint8_t broken[]{0x09, 0x19, 0xa5, 0xa5, 0x5a, 48};
    const auto valid = baseFrame();
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    decoder.push(broken, sizeof(broken));
    decoder.push(valid.bytes, valid.size);
    TEST_ASSERT_TRUE(sink.packets.empty());
    TEST_ASSERT_EQUAL_UINT32(3, decoder.stats().noise);
    decoder.expire();
    TEST_ASSERT_EQUAL_UINT(1, sink.packets.size());
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().partial);
    TEST_ASSERT_EQUAL_UINT(0, decoder.buffered());
}

void boundedUnderOverflowAndDiscontinuity() {
    const auto frame = referenceFrame();
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    const std::vector<uint8_t> noise(16384, 0xa5);
    decoder.push(noise.data(), noise.size());
    TEST_ASSERT_EQUAL_UINT(1, decoder.buffered());
    decoder.push(frame.bytes, 47);
    TEST_ASSERT_EQUAL_UINT(47, decoder.buffered());
    decoder.discontinuity();
    decoder.push(frame.bytes + 47, 1);
    TEST_ASSERT_TRUE(sink.packets.empty());
    decoder.push(frame.bytes, frame.size);
    TEST_ASSERT_EQUAL_UINT(1, sink.packets.size());
}

void flagsAndGpsRange() {
    auto record = sample(1, 1, 42, 120);
    record.bytes[17] = Packet::Gps | 0xe0;
    putU32(record.bytes + 34, 900000001);
    Frame frame;
    frame.size = record.size;
    memcpy(frame.bytes, record.bytes, frame.size);
    seal(frame);
    Packet packet{};
    TEST_ASSERT_TRUE(decode(frame, packet) == DecodeResult::Ok);
    TEST_ASSERT_EQUAL_UINT8(0, packet.flags);

    Reading reading;
    memcpy(record.bytes, frame.bytes, frame.size);
    reading.record = record;
    reading.utc = 1794312000000;
    JsonDocument json;
    TEST_ASSERT_TRUE(writeTelemetry(json.to<JsonObject>(), reading));
    const auto data = json["data"].as<JsonObject>();
    TEST_ASSERT_EQUAL_UINT(0, data.size());
}

void webJsonAndStringSse() {
    Reading reading;
    reading.record = sample(1, 1, 42, 120);
    reading.utc = 1794312000000;
    char output[640];
    const size_t count = formatTelemetryEvent(output, sizeof(output), reading);
    TEST_ASSERT_GREATER_THAN(0, count);
    const std::string event(output, count);
    const std::string header = "id: mka-1-session-7:42\nevent: telemetry\ndata: ";
    TEST_ASSERT_EQUAL_UINT(0, event.find(header));
    TEST_ASSERT_EQUAL_STRING("\n\n", event.substr(count - 2).c_str());

    JsonDocument json;
    TEST_ASSERT_FALSE(deserializeJson(json, event.c_str() + header.size()));
    TEST_ASSERT_EQUAL_UINT64(reading.utc, json["timestamp_ms"].as<uint64_t>());
    TEST_ASSERT_EQUAL_UINT32(210000, json["onboard_ms"].as<uint32_t>());
    TEST_ASSERT_EQUAL_STRING("mka-1-session-7", json["session_id"].as<const char*>());
    TEST_ASSERT_EQUAL_FLOAT(8.164f, json["data"]["battery_v"].as<float>());
    TEST_ASSERT_EQUAL_FLOAT(5.67f, json["data"]["solar_v"].as<float>());
    TEST_ASSERT_EQUAL_FLOAT(-0.08f, json["data"]["gyro_deg_s"]["y"].as<float>());
    TEST_ASSERT_EQUAL_FLOAT(9.81f, json["data"]["accel_m_s2"]["z"].as<float>());
    constexpr char latKey[] = "\"latitude_deg\":";
    constexpr char lonKey[] = "\"longitude_deg\":";
    const auto lat = event.find(latKey);
    const auto lon = event.find(lonKey);
    TEST_ASSERT_TRUE(lat != std::string::npos && lon != std::string::npos);
    TEST_ASSERT_DOUBLE_WITHIN(0.00000001, 45.01944, std::strtod(event.c_str() + lat + sizeof(latKey) - 1, nullptr));
    TEST_ASSERT_DOUBLE_WITHIN(0.00000001, 39.03083, std::strtod(event.c_str() + lon + sizeof(lonKey) - 1, nullptr));
    TEST_ASSERT_EQUAL_FLOAT(350, json["data"]["gps"]["altitude_m"].as<float>());
    TEST_ASSERT_TRUE(json["data"]["radio"].isNull());

    SampleIdentity id;
    TEST_ASSERT_TRUE(parseEventId("mka-1-session-7:42", id));
    TEST_ASSERT_EQUAL_UINT8(1, id.spacecraft);
    TEST_ASSERT_EQUAL_UINT32(7, id.session);
    TEST_ASSERT_EQUAL_UINT32(42, id.packet);
    TEST_ASSERT_FALSE(parseEventId("42", id));
    TEST_ASSERT_FALSE(parseEventId("mka-256-session-7:42", id));
    TEST_ASSERT_FALSE(parseEventId("mka-1-session-7:4294967296", id));
    TEST_ASSERT_FALSE(parseEventId("mka-1-session-7:42\r", id));
    TEST_ASSERT_EQUAL_UINT(0, formatTelemetryEvent(output, 12, reading));
}

void rawProfileAndUnknownTime() {
    Reading reading;
    reading.record = sample(1, 9, 42, 120);
    reading.record.profile = config::imuRawOnly;
    JsonDocument json;
    TEST_ASSERT_TRUE(writeTelemetry(json.to<JsonObject>(), reading));
    TEST_ASSERT_TRUE(json["timestamp_ms"].isNull());
    TEST_ASSERT_EQUAL_UINT64(120, json["rx_uptime_ms"].as<uint64_t>());
    TEST_ASSERT_EQUAL_UINT32(9, json["rx_boot_id"].as<uint32_t>());
    TEST_ASSERT_TRUE(json["data"]["gyro_deg_s"].isNull());
    TEST_ASSERT_TRUE(json["data"]["accel_m_s2"].isNull());
    char output[640];
    TEST_ASSERT_EQUAL_UINT(0, formatTelemetryEvent(output, sizeof(output), reading));
}

Record sampleV2(uint32_t sequence, uint32_t boot) {
    auto packet = Packet{};
    packet.type = telemetryType;
    packet.spacecraft = 1;
    packet.session = 22;
    packet.id = 42;
    packet.onboardMs = 210000;
    packet.telemetry = {uint16_t(TelemetryV2::allGroups & ~(1u << TelemetryV2::Battery2Percent)
                                 & ~(1u << TelemetryV2::Altitude)),
        1, 0, 0, 35000, 12540, {14, -8, 23}, {12, -8, 981}, {225, -83, 412},
        2450, {{4120, 85}, {4180, 92}, {3940, 76}}, 5};
    const auto frame = encodeV2(packet);
    TEST_ASSERT_EQUAL_UINT8(telemetrySize, frame.size);
    Record record;
    record.sequence = sequence;
    record.boot = boot;
    record.time = 123456;
    record.size = frame.size;
    memcpy(record.bytes, frame.bytes, frame.size);
    return record;
}

class FakeCard final : public SdFiles {
public:
    SdState mount() override {
        ++mounts;
        return startup;
    }

    bool tail(SdStream stream, SdTail& result) override {
        const auto& segments = files[unsigned(stream)];
        if (!segments.empty()) {
            const auto& newest = *segments.rbegin();
            result.index = newest.first;
            result.bytes = newest.second.size();
            result.complete = newest.second.empty() || newest.second.back() == '\n';
        }
        return readable;
    }

    SdState append(SdStream stream, uint32_t index, const char* text, size_t length) override {
        if (writes != SdState::Ready) return writes;
        files[unsigned(stream)][index].append(text, length);
        return SdState::Ready;
    }

    std::map<uint32_t, std::string> files[2];
    SdState startup = SdState::Ready, writes = SdState::Ready;
    unsigned mounts = 0;
    bool readable = true;
};

void sdSwitchAndMissingCardUseFallback() {
    FakeCard card;
    SdLog log(card, 32);
    TEST_ASSERT_TRUE(log.begin(false) == SdState::Disabled);
    TEST_ASSERT_TRUE(log.append(SdStream::Telemetry, "{}\n", 3) == SdState::Disabled);
    TEST_ASSERT_EQUAL_UINT(0, card.mounts);
    card.startup = SdState::NoCard;
    TEST_ASSERT_TRUE(log.begin(true) == SdState::NoCard);
    TEST_ASSERT_TRUE(log.append(SdStream::Commands, "{}\n", 3) == SdState::NoCard);
    TEST_ASSERT_EQUAL_UINT(1, card.mounts);
    card.startup = SdState::MountError;
    TEST_ASSERT_TRUE(log.begin(true) == SdState::MountError);
    card.startup = SdState::Ready;
    card.readable = false;
    TEST_ASSERT_TRUE(log.begin(true) == SdState::MountError);
}

void sdQueueBoundsWorkWaitingForSlowMedia() {
    SdQueue queue;
    SdItem item;
    for (unsigned i = 0; i < config::sdQueue; ++i) {
        item.reading.sequence = i + 1;
        TEST_ASSERT_TRUE(queue.push(item));
    }
    TEST_ASSERT_FALSE(queue.push(item));
    TEST_ASSERT_EQUAL_UINT(config::sdQueue, queue.size());
    TEST_ASSERT_TRUE(queue.pop(item));
    TEST_ASSERT_EQUAL_UINT(1, item.reading.sequence);
    item.stream = SdStream::Commands;
    TEST_ASSERT_TRUE(queue.push(item));
    for (unsigned i = 2; i <= config::sdQueue; ++i) {
        TEST_ASSERT_TRUE(queue.pop(item));
        TEST_ASSERT_EQUAL_UINT(i, item.reading.sequence);
    }
    TEST_ASSERT_TRUE(queue.pop(item));
    TEST_ASSERT_TRUE(item.stream == SdStream::Commands);
    TEST_ASSERT_FALSE(queue.pop(item));
}

void sdContinuesAndRotatesWithoutOverwritingTornData() {
    FakeCard card;
    auto& telemetry = card.files[0];
    auto& commands = card.files[1];
    SdLog firstBoot(card, 6);
    TEST_ASSERT_TRUE(firstBoot.begin(true) == SdState::Ready);
    TEST_ASSERT_TRUE(firstBoot.append(SdStream::Telemetry, "{}\n", 3) == SdState::Ready);
    TEST_ASSERT_TRUE(firstBoot.append(SdStream::Commands, "{}\n", 3) == SdState::Ready);
    SdLog secondBoot(card, 6);
    TEST_ASSERT_TRUE(secondBoot.begin(true) == SdState::Ready);
    TEST_ASSERT_TRUE(secondBoot.append(SdStream::Telemetry, "[]\n", 3) == SdState::Ready);
    TEST_ASSERT_EQUAL_STRING("{}\n[]\n", telemetry[1].c_str());
    TEST_ASSERT_TRUE(secondBoot.append(SdStream::Telemetry, "{}\n", 3) == SdState::Ready);
    TEST_ASSERT_EQUAL_STRING("{}\n", telemetry[2].c_str());
    telemetry[2] += "{";
    SdLog afterPowerLoss(card, 6);
    TEST_ASSERT_TRUE(afterPowerLoss.begin(true) == SdState::Ready);
    TEST_ASSERT_TRUE(afterPowerLoss.append(SdStream::Telemetry, "[]\n", 3) == SdState::Ready);
    TEST_ASSERT_EQUAL_STRING("{}\n{", telemetry[2].c_str());
    TEST_ASSERT_EQUAL_STRING("[]\n", telemetry[3].c_str());
    TEST_ASSERT_EQUAL_STRING("{}\n", commands[1].c_str());
}

void sdStopsAfterFullOrIoFailure() {
    FakeCard card;
    SdLog log(card, 32);
    TEST_ASSERT_TRUE(log.begin(true) == SdState::Ready);
    card.writes = SdState::Full;
    TEST_ASSERT_TRUE(log.append(SdStream::Telemetry, "{}\n", 3) == SdState::Full);
    card.writes = SdState::Ready;
    TEST_ASSERT_TRUE(log.append(SdStream::Telemetry, "{}\n", 3) == SdState::Full);
    TEST_ASSERT_TRUE(card.files[0].empty());
    TEST_ASSERT_TRUE(log.begin(true) == SdState::Ready);
    card.writes = SdState::WriteError;
    TEST_ASSERT_TRUE(log.append(SdStream::Commands, "{}\n", 3) == SdState::WriteError);
    TEST_ASSERT_TRUE(card.files[1].empty());
}

void sdRecordsPreserveSourceValidityTimesAndCommandOutcomes() {
    SdItem item;
    item.reading = sampleV2(3, 10);
    char line[1200];
    auto length = formatSdRecord(line, sizeof(line), item, 0x1234, 0);
    TEST_ASSERT_GREATER_THAN(0, length);
    TEST_ASSERT_EQUAL_CHAR('\n', line[length - 1]);
    JsonDocument json;
    TEST_ASSERT_FALSE(deserializeJson(json, line, length));
    TEST_ASSERT_EQUAL_STRING("000000001234", json["station_id"].as<const char*>());
    TEST_ASSERT_EQUAL_UINT(1, json["schema_version"].as<unsigned>());
    TEST_ASSERT_EQUAL_UINT(10, json["station_boot_id"].as<unsigned>());
    TEST_ASSERT_EQUAL_UINT(42, json["source"]["packet_id"].as<unsigned>());
    TEST_ASSERT_EQUAL_UINT(22, json["source"]["session_id"].as<unsigned>());
    TEST_ASSERT_TRUE(json["timestamp_ms"].isNull());
    TEST_ASSERT_EQUAL_STRING("station_uptime", json["time_source"].as<const char*>());
    TEST_ASSERT_TRUE(json["data"]["batteries"]["2"]["percent"].isNull());
    TEST_ASSERT_FALSE(json["data"]["batteries"]["2"]["voltage_v"].isNull());
    item.reading.utc = 1780000000000;
    length = formatSdRecord(line, sizeof(line), item, 0x1234, 0);
    TEST_ASSERT_FALSE(deserializeJson(json, line, length));
    TEST_ASSERT_EQUAL_UINT64(item.reading.utc, json["timestamp_ms"].as<uint64_t>());

    item.stream = SdStream::Commands;
    item.command.stationSession = 22;
    item.command.eventUptimeMs = 123;
    item.command.phase = Phase::Timeout;
    item.command.failure = CommandFailure::AckTimeout;
    length = formatSdRecord(line, sizeof(line), item, 0x1234, 1780000000000);
    TEST_ASSERT_FALSE(deserializeJson(json, line, length));
    TEST_ASSERT_EQUAL_STRING("timeout", json["status"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("ack_timeout", json["reason"].as<const char*>());
    TEST_ASSERT_TRUE(json["actual_state"].isNull());
    TEST_ASSERT_EQUAL_UINT64(1780000000123, json["timestamp_ms"].as<uint64_t>());
    item.command.phase = Phase::Rejected;
    item.command.ackReceived = true;
    item.command.ackId = 99;
    length = formatSdRecord(line, sizeof(line), item, 0x1234, 0);
    TEST_ASSERT_FALSE(deserializeJson(json, line, length));
    TEST_ASSERT_EQUAL_UINT(99, json["ack_id"].as<unsigned>());
    TEST_ASSERT_TRUE(json["actual_state"].is<uint8_t>());
}

void packetRssiTravelsWithTheValidatedFrame() {
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink, true);
    auto sample = sampleV2(3, 10);
    decoder.push(sample.bytes, sample.size);
    const uint8_t tail = 0xa5;  // Also the first byte of a frame marker.
    decoder.push(&tail, 1);
    TEST_ASSERT_TRUE(sink.packets.empty());
    decoder.finishRssiTrailer();
    TEST_ASSERT_EQUAL_UINT(1, sink.packets.size());
    TEST_ASSERT_EQUAL_INT(-91, packetRssiDbm(sink.rssiCodes[0]));

    Packet ack{};
    ack.version = 2;
    ack.type = ackType;
    ack.spacecraft = 1;
    ack.session = 22;
    ack.id = 43;
    ack.ack = {11, 42, {setTransistor, 1, 1}, 1, AckResult::Executed};
    const auto ackFrame = encodeV2(ack);
    decoder.push(ackFrame.bytes, ackFrame.size);  // Missing its trailer.
    decoder.push(sample.bytes, sample.size);  // The next marker must survive.
    const uint8_t signal = 0xc4;
    decoder.push(&signal, 1);
    TEST_ASSERT_EQUAL_UINT(3, sink.packets.size());
    TEST_ASSERT_EQUAL_UINT8(ackType, sink.packets[1].type);
    TEST_ASSERT_EQUAL_UINT(0, sink.rssiCodes[1]);
    TEST_ASSERT_EQUAL_INT(-60, packetRssiDbm(sink.rssiCodes[2]));

    auto corrupt = sample;
    corrupt.bytes[corrupt.size - 1] ^= 1;
    decoder.push(corrupt.bytes, corrupt.size);
    decoder.push(&tail, 1);
    decoder.push(ackFrame.bytes, ackFrame.size);
    decoder.push(&signal, 1);
    TEST_ASSERT_EQUAL_UINT(4, sink.packets.size());
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().crc);
    TEST_ASSERT_EQUAL_UINT8(ackType, sink.packets.back().type);

    decoder.push(sample.bytes, sample.size);
    decoder.finishRssiTrailer();
    TEST_ASSERT_EQUAL_UINT(5, sink.packets.size());
    TEST_ASSERT_EQUAL_UINT(0, sink.rssiCodes.back());
}

void packetRssiSurvivesHistoryEncodingAndJson() {
    const auto previous = sampleV2(2, 10);
    auto current = sampleV2(3, 10);
    current.rssiCode = 0xc4 + 1;
    for (const auto& source : {previous, current}) {
        uint8_t bytes[Record::maxDiskSize];
        const auto size = source.writeDisk(bytes);
        Reading reading;
        TEST_ASSERT_TRUE(reading.record.readDisk(bytes, size));
        JsonDocument json;
        TEST_ASSERT_TRUE(writeTelemetry(json.to<JsonObject>(), reading));
        if (source.rssiCode) {
            TEST_ASSERT_EQUAL_INT(-60, json["data"]["radio"]["rssi_dbm"].as<int>());
        } else {
            TEST_ASSERT_TRUE(json["data"]["radio"]["rssi_dbm"].isNull());
        }
    }
}

void v2JsonAndReplayIdentity() {
    Reading reading;
    reading.record = sampleV2(3, 10);
    reading.utc = 1796389200000ULL;
    char output[1024];
    const auto length = formatTelemetryEvent(output, sizeof(output), reading);
    TEST_ASSERT_GREATER_THAN(0, length);
    const std::string header = "id: station-10:3\nevent: telemetry\ndata: ";
    TEST_ASSERT_EQUAL_STRING_LEN(header.c_str(), output, header.size());
    JsonDocument json;
    TEST_ASSERT_FALSE(deserializeJson(json, output + header.size(), length - header.size()));
    TEST_ASSERT_EQUAL_UINT32(3, json["packet_id"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(42, json["source"]["packet_id"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(22, json["source"]["session_id"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(210000, json["source"]["uptime_ms"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT8(2, json["source"]["protocol_version"].as<uint8_t>());
    JsonObject data = json["data"];
    TEST_ASSERT_EQUAL_FLOAT(125.4f, data["compass_heading_deg"].as<float>());
    TEST_ASSERT_EQUAL_FLOAT(-8.3f, data["magnetometer_uT"]["y"].as<float>());
    TEST_ASSERT_EQUAL_STRING("2d", data["gps"]["fix"].as<const char*>());
    TEST_ASSERT_TRUE(data["gps"]["latitude_deg"].is<double>());
    TEST_ASSERT_EQUAL_FLOAT(0, data["gps"]["latitude_deg"].as<float>());
    TEST_ASSERT_TRUE(data["gps"]["altitude_m"].isNull());
    TEST_ASSERT_EQUAL_FLOAT(4.18f, data["batteries"]["2"]["voltage_v"].as<float>());
    TEST_ASSERT_TRUE(data["batteries"]["2"]["percent"].isNull());
    TEST_ASSERT_EQUAL_UINT8(76, data["batteries"]["3"]["percent"].as<uint8_t>());
    TEST_ASSERT_EQUAL_UINT8(1, data["transistors"]["1"].as<uint8_t>());
    TEST_ASSERT_TRUE(data["transistors"]["2"].is<uint8_t>());
    TEST_ASSERT_EQUAL_UINT8(0, data["transistors"]["2"].as<uint8_t>());
    TEST_ASSERT_EQUAL_UINT8(1, data["transistors"]["3"].as<uint8_t>());
    TEST_ASSERT_TRUE(data["radio"].isNull());
    TEST_ASSERT_TRUE(data["solar_v"].isNull());
    SampleIdentity cursor;
    TEST_ASSERT_TRUE(parseEventId("station-10:3", cursor));
    TEST_ASSERT_EQUAL_UINT32(10, cursor.stationBoot);
    TEST_ASSERT_EQUAL_UINT32(3, cursor.packet);
    TEST_ASSERT_FALSE(parseEventId("station-0:3", cursor));
}

void mixedJournalReadsLegacyBytes() {
    TempArchive directory;
    {
        // Write the original on-disk format independently of the current writer.
        uint8_t bytes[80]{};
        putU32(bytes, 90);
        putU32(bytes + 16, 1);
        putU32(bytes + 20, 10);
        const auto frame = referenceFrame();
        bytes[24] = frame.size;
        bytes[25] = config::imuBench;
        memcpy(bytes + 28, frame.bytes, frame.size);
        bytes[76] = 0x31;
        bytes[77] = 0x4d;
        const auto crc = crc16(bytes, 78);
        bytes[78] = crc;
        bytes[79] = crc >> 8;
        std::ofstream file(std::string(directory.path) + "/live-0.bin", std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
    }
    {
        TelemetryStorage storage;
        storage.begin(directory.path);
        const Record records[]{sampleV2(2, 10), sample(3, 10, 43, 124000)};
        storage.append(records, 2);
        TEST_ASSERT_EQUAL_UINT32(0, storage.status().writeErrors);
    }
    TelemetryStorage restored;
    restored.begin(directory.path);
    TEST_ASSERT_EQUAL_UINT32(3, restored.status().records);
    TEST_ASSERT_EQUAL_UINT32(0, restored.status().damagedSegments);
    Record record;
    Packet decoded{};
    for (uint32_t seq = 1; seq <= 3; ++seq) {
        TEST_ASSERT_TRUE(restored.read(seq, record));
        TEST_ASSERT_TRUE(record.decodePacket(decoded));
        TEST_ASSERT_EQUAL_UINT8(seq == 2 ? 2 : 1, decoded.version);
        TEST_ASSERT_EQUAL_UINT32(seq == 3 ? 43 : 42, decoded.id);
    }
}

void consoleLineEndingsAndUnknownCommands() {
    ConsoleInput input;
    struct Example {
        const char* text;
        ConsoleCommand expected;
    };
    constexpr Example examples[]{
        {"status", ConsoleCommand::Status}, {" arm\t21 ", ConsoleCommand::Arm},
        {"disarm", ConsoleCommand::Disarm}, {"retry", ConsoleCommand::Retry},
        {"arm 30", ConsoleCommand::Unknown}, {"disarm now", ConsoleCommand::Unknown}
    };
    for (const auto* ending : {"\n", "\r\n", "\r"}) {
        for (const auto& example : examples) {
            for (const char* byte = example.text; *byte; ++byte) {
                TEST_ASSERT_TRUE(input.push(*byte) == ConsoleCommand::None);
            }
            TEST_ASSERT_TRUE(input.push(*ending) == example.expected);
            if (ending[1]) TEST_ASSERT_TRUE(input.push(ending[1]) == ConsoleCommand::None);
        }
    }
}

void disarmCancelsQueueAndClosesCommandWindow() {
    GroundCommands commands(1);
    commands.start(11);
    CommandStatus active, queued, state;
    TEST_ASSERT_TRUE(commands.enqueue({setTransistor, 1, 1}, 100, active));
    TEST_ASSERT_TRUE(commands.enqueue({setTransistor, 2, 0}, 100, queued));
    Packet telemetry{};
    telemetry.version = 2;
    telemetry.spacecraft = 1;
    telemetry.type = telemetryType;
    telemetry.session = 7;
    telemetry.id = 50;
    telemetry.onboardMs = 100;
    commands.receive(telemetry, 100);
    Frame frame;
    TEST_ASSERT_TRUE(commands.next(750, 750, frame));
    commands.sent(750, 750);

    commands.cancel();
    for (const auto id : {active.id, queued.id}) {
        TEST_ASSERT_TRUE(commands.status(id, state, 11));
        TEST_ASSERT_TRUE(state.phase == Phase::Error);
        TEST_ASSERT_TRUE(state.failure == CommandFailure::Module);
    }
    Packet ack = telemetry;
    ack.type = ackType;
    ack.id = 51;
    ack.ack = {11, active.id, active.command, 1, AckResult::Executed};
    TEST_ASSERT_FALSE(commands.receive(ack, 800));
    TEST_ASSERT_TRUE(commands.status(active.id, state, 11));
    TEST_ASSERT_TRUE(state.phase == Phase::Error);

    CommandStatus afterRearm;
    TEST_ASSERT_TRUE(commands.enqueue({setTransistor, 3, 1}, 810, afterRearm));
    commands.receive(telemetry, 810);
    TEST_ASSERT_FALSE(commands.next(900, 900, frame));
    ++telemetry.id;
    telemetry.onboardMs += timing::period;
    commands.receive(telemetry, 5100);
    TEST_ASSERT_TRUE(commands.next(5750, 5750, frame));
    Packet next{};
    TEST_ASSERT_TRUE(decode(frame, next) == DecodeResult::Ok);
    TEST_ASSERT_EQUAL_UINT32(afterRearm.id, next.id);
    TEST_ASSERT_EQUAL_UINT8(3, next.command.channel);
}

void freshCommandSessionRequiresANewRequestAndTelemetryWindow() {
    GroundCommands commands(1);
    commands.start(11);
    CommandStatus active, queued, result;
    TEST_ASSERT_TRUE(commands.enqueue({setTransistor, 1, 1}, 100, active));
    TEST_ASSERT_TRUE(commands.enqueue({setTransistor, 2, 1}, 100, queued));
    Packet telemetry{};
    telemetry.version = 2;
    telemetry.spacecraft = 1;
    telemetry.type = telemetryType;
    telemetry.session = 7;
    telemetry.id = 50;
    commands.receive(telemetry, 100);
    Frame frame;
    TEST_ASSERT_TRUE(commands.next(750, 750, frame));
    commands.sent(750, 750);

    commands.start(12);
    TEST_ASSERT_FALSE(commands.status(active.id, result, 11));
    TEST_ASSERT_FALSE(commands.status(queued.id, result, 11));
    ++telemetry.id;
    commands.receive(telemetry, 100);
    TEST_ASSERT_FALSE(commands.next(750, 750, frame));
    Packet staleAck = telemetry;
    staleAck.type = ackType;
    staleAck.ack = {11, active.id, active.command, 1, AckResult::Executed};
    TEST_ASSERT_FALSE(commands.receive(staleAck, 800));

    CommandStatus newRequest;
    TEST_ASSERT_TRUE(commands.enqueue(active.command, 2000, newRequest));
    TEST_ASSERT_FALSE(commands.next(2000, 2000, frame));
    ++telemetry.id;
    commands.receive(telemetry, 5100);
    TEST_ASSERT_TRUE(commands.next(5750, 5750, frame));
    Packet packet{};
    TEST_ASSERT_TRUE(decode(frame, packet) == DecodeResult::Ok);
    TEST_ASSERT_EQUAL_UINT32(12, packet.session);
    TEST_ASSERT_EQUAL_UINT32(newRequest.id, packet.id);
    commands.sent(5750, 5750);
    TEST_ASSERT_FALSE(commands.receive(staleAck, 5800));
    TEST_ASSERT_TRUE(commands.status(newRequest.id, result, 12));
    TEST_ASSERT_TRUE(result.phase == Phase::AwaitingAck);
}

void commandStatusJsonDistinguishesDeliveryFromConfirmation() {
    CommandStatus status;
    status.id = 42;
    status.stationSession = 11;
    status.onboardSession = 7;
    status.command = {setTransistor, 2, 0};
    status.attempts = 1;
    status.sentUptimeMs = (1ULL << 32) + 1234;
    status.phase = Phase::AwaitingAck;
    JsonDocument json;
    writeCommandStatus(json.to<JsonObject>(), status);
    TEST_ASSERT_EQUAL_STRING("awaiting_ack", json["status"].as<const char*>());
    TEST_ASSERT_TRUE(json["actual_state"].isNull());
    TEST_ASSERT_TRUE(json["ack_id"].isNull());
    TEST_ASSERT_EQUAL_UINT64(status.sentUptimeMs, json["sent_uptime_ms"].as<uint64_t>());
    TEST_ASSERT_TRUE(json["ack_uptime_ms"].isNull());
    TEST_ASSERT_EQUAL_UINT32(11, json["station_session_id"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(42, json["command_id"].as<uint32_t>());
    status.phase = Phase::Executed;
    status.ackReceived = true;
    status.ackId = 0;
    status.ackUptimeMs = status.sentUptimeMs + 500;
    writeCommandStatus(json.to<JsonObject>(), status);
    TEST_ASSERT_EQUAL_STRING("executed", json["status"].as<const char*>());
    TEST_ASSERT_TRUE(json["actual_state"].is<uint8_t>());
    TEST_ASSERT_EQUAL_UINT8(0, json["actual_state"].as<uint8_t>());
    TEST_ASSERT_TRUE(json["ack_id"].is<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(0, json["ack_id"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT64(status.ackUptimeMs, json["ack_uptime_ms"].as<uint64_t>());
}

void orderAndSessionRestart() {
    Packet packet{};
    TEST_ASSERT_TRUE(decode(referenceFrame(), packet) == DecodeResult::Ok);
    SessionOrder order;
    TEST_ASSERT_TRUE(order.check(packet, false, false) == OrderResult::Accepted);
    order.accept(packet);
    TEST_ASSERT_TRUE(order.check(packet, true, true) == OrderResult::Duplicate);
    packet.id = 31;
    TEST_ASSERT_TRUE(order.check(packet, true, true) == OrderResult::Duplicate);
    TEST_ASSERT_TRUE(order.check(packet, true, false) == OrderResult::OutOfOrder);
    packet.id = 43;
    packet.onboardMs = 100;
    TEST_ASSERT_TRUE(order.check(packet, true, false) == OrderResult::OutOfOrder);
    packet.session = 8;
    packet.id = 0;
    TEST_ASSERT_TRUE(order.check(packet, false, false) == OrderResult::Accepted);
    order.accept(packet);
    packet.session = 7;
    TEST_ASSERT_TRUE(order.check(packet, true, false) == OrderResult::RetiredSession);
}

void utcRequiresPlausibleAnchor() {
    constexpr uint64_t utc = 1794312000000ULL;
    StationClock clock;
    TEST_ASSERT_EQUAL_UINT64(0, clock.toUtc(5000));
    TEST_ASSERT_TRUE(clock.synchronize(5000, 5000, 0) == SyncResult::Invalid);
    TEST_ASSERT_TRUE(clock.synchronize(utc, 5000, utc - 2000) == SyncResult::BeforeHistory);
    TEST_ASSERT_TRUE(clock.synchronize(utc, 5000, utc - 6000) == SyncResult::Set);
    TEST_ASSERT_EQUAL_UINT64(utc - 3000, clock.toUtc(2000));
    TEST_ASSERT_EQUAL_UINT64(utc + 4000, clock.toUtc(9000));
    TEST_ASSERT_TRUE(clock.synchronize(utc + 60, 5000, 0) == SyncResult::AlreadySet);
    TEST_ASSERT_EQUAL_UINT64(utc, clock.toUtc(5000));
}

void archiveRecoversTornTailAndAnchor() {
    TempArchive directory;
    constexpr uint64_t epoch = 1794312000000ULL;
    {
        TelemetryStorage storage;
        storage.begin(directory.path);
        Record anchor;
        anchor.sequence = 2;
        anchor.boot = 14;
        anchor.time = epoch;
        const Record records[]{sample(1, 14, 42, 90), anchor};
        storage.append(records, 2);
        TEST_ASSERT_EQUAL_UINT32(0, storage.status().writeErrors);
    }
    {
        std::ofstream damaged(std::string(directory.path) + "/live-0.bin", std::ios::binary | std::ios::app);
        damaged.put('\x4d');
    }
    TelemetryStorage restored;
    restored.begin(directory.path);
    TEST_ASSERT_EQUAL_UINT32(1, restored.status().damagedSegments);
    TEST_ASSERT_EQUAL_UINT32(1, restored.status().records);
    TEST_ASSERT_EQUAL_UINT64(epoch, restored.anchorFor(14));
    TEST_ASSERT_EQUAL_UINT64(epoch + 90, restored.latestUtc());
    TEST_ASSERT_EQUAL_UINT32(0, restored.anchorFor(15));
    const auto next = sample(3, 15, 43, 80);
    restored.append(&next, 1);
    TEST_ASSERT_EQUAL_UINT32(3, restored.newestPacket());

    TelemetryStorage restarted;
    restarted.begin(directory.path);
    TEST_ASSERT_EQUAL_UINT32(2, restarted.status().records);
    TEST_ASSERT_EQUAL_UINT32(3, restarted.next(2));
    Record saved;
    TEST_ASSERT_TRUE(restarted.read(1, saved));
    Packet decoded{};
    TEST_ASSERT_TRUE(saved.decodePacket(decoded));
    TEST_ASSERT_EQUAL_UINT32(42, decoded.id);
}

void archiveRotatesAndFindsReplayCursor() {
    TempArchive directory;
    TelemetryStorage storage;
    storage.begin(directory.path);
    constexpr size_t capacity = config::segmentCount * config::segmentRecords;
    std::vector<Record> records;
    for (size_t i = 1; i <= capacity + 1; ++i) records.push_back(sample(i, 10, i, i * 5));
    storage.append(records.data(), records.size());
    TEST_ASSERT_EQUAL_UINT32(capacity + 1, storage.newest());
    TEST_ASSERT_EQUAL_UINT32(config::segmentRecords, storage.status().rotatedRecords);
    TEST_ASSERT_EQUAL_UINT32(config::segmentRecords + 1, storage.oldest());
    HistoryMatch match;
    SampleIdentity request;
    request.spacecraft = 1;
    request.session = 7;
    request.packet = 1;
    storage.match(request, match);
    TEST_ASSERT_EQUAL_UINT32(0, match.exact);
    TEST_ASSERT_EQUAL_UINT32(config::segmentRecords + 1, match.firstHigher);
    TEST_ASSERT_EQUAL_UINT32(capacity + 1, match.newest);
    request.packet = capacity;
    storage.match(request, match = {});
    TEST_ASSERT_EQUAL_UINT32(capacity, match.exact);
    TEST_ASSERT_EQUAL_UINT32(capacity + 1, storage.next(match.exact));
}
}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(reference48);
    RUN_TEST(base36);
    RUN_TEST(rejectsCrcAndRecovers);
    RUN_TEST(rejectsWrongLengths);
    RUN_TEST(rejectsUnknownVersionAndType);
    RUN_TEST(partialAndConsecutiveFrames);
    RUN_TEST(recoversAfterIdleAndNoise);
    RUN_TEST(boundedUnderOverflowAndDiscontinuity);
    RUN_TEST(flagsAndGpsRange);
    RUN_TEST(webJsonAndStringSse);
    RUN_TEST(rawProfileAndUnknownTime);
    RUN_TEST(v2JsonAndReplayIdentity);
    RUN_TEST(packetRssiTravelsWithTheValidatedFrame);
    RUN_TEST(packetRssiSurvivesHistoryEncodingAndJson);
    RUN_TEST(sdSwitchAndMissingCardUseFallback);
    RUN_TEST(sdQueueBoundsWorkWaitingForSlowMedia);
    RUN_TEST(sdContinuesAndRotatesWithoutOverwritingTornData);
    RUN_TEST(sdStopsAfterFullOrIoFailure);
    RUN_TEST(sdRecordsPreserveSourceValidityTimesAndCommandOutcomes);
    RUN_TEST(mixedJournalReadsLegacyBytes);
    RUN_TEST(consoleLineEndingsAndUnknownCommands);
    RUN_TEST(disarmCancelsQueueAndClosesCommandWindow);
    RUN_TEST(freshCommandSessionRequiresANewRequestAndTelemetryWindow);
    RUN_TEST(commandStatusJsonDistinguishesDeliveryFromConfirmation);
    RUN_TEST(orderAndSessionRestart);
    RUN_TEST(utcRequiresPlausibleAnchor);
    RUN_TEST(archiveRecoversTornTailAndAnchor);
    RUN_TEST(archiveRotatesAndFindsReplayCursor);
    return UNITY_END();
}
