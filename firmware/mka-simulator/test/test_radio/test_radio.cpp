#include <unity.h>

#include <E220Profile.h>
#include <GroundCommands.h>
#include <GroundPower.h>
#include <OnboardLink.h>
#include <Simulation.h>

#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "NmeaGps.h"

using namespace mka;
void setUp() {}
void tearDown() {}
namespace {
// Fixed byte sequences from SPEC.md §8.2.6.
constexpr uint8_t telemetryVector[]{
    0xa5, 0x5a, 0x42, 0x21, 0x01, 0x07, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00, 0x00, 0x50, 0x34, 0x03,
    0x00, 0xff, 0x3f, 0x02, 0xe0, 0x6b, 0xd5, 0x1a, 0xcc, 0xa1, 0x43, 0x17, 0xb8, 0x88, 0x00, 0x00,
    0xfc, 0x30, 0x0e, 0x00, 0xf8, 0xff, 0x17, 0x00, 0x0c, 0x00, 0xf8, 0xff, 0xd5, 0x03, 0xe1, 0x00,
    0xad, 0xff, 0x9c, 0x01, 0x92, 0x09, 0x18, 0x10, 0x54, 0x10, 0x64, 0x0f, 0x55, 0x5c, 0x4c, 0x05,
    0x36, 0xba,
};
constexpr uint8_t commandVector[]{
    0xa5, 0x5a, 0x16, 0x22, 0x01, 0x01, 0xef, 0xcd, 0xab, 0x7b, 0x00, 0x00, 0x00, 0xd8, 0x59, 0x00,
    0x00, 0x01, 0x02, 0x01, 0x06, 0x43,
};
constexpr uint8_t ackVector[]{
    0xa5, 0x5a, 0x20, 0x23, 0x01, 0x07, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x60, 0x5b, 0x03,
    0x00, 0x01, 0xef, 0xcd, 0xab, 0x7b, 0x00, 0x00, 0x00, 0x01, 0x02, 0x01, 0x01, 0x00, 0x0d, 0x2a,
};

Frame decodeVector(const uint8_t* bytes, uint8_t size, Packet& packet) {
    Frame frame;
    frame.size = size;
    memcpy(frame.bytes, bytes, size);
    TEST_ASSERT_TRUE(decode(frame, packet) == DecodeResult::Ok);
    return frame;
}

void matchesVector(const Packet& packet, const uint8_t* vector, size_t size) {
    const auto frame = encodeV2(packet);
    TEST_ASSERT_EQUAL_UINT(size, frame.size);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(vector, frame.bytes, size);
}

void telemetryVectorMatchesSpec() {
    Packet packet{};
    packet.type = telemetryType;
    packet.spacecraft = 1;
    packet.session = 7;
    packet.id = 42;
    packet.onboardMs = 210000;
    packet.telemetry = {0x3fff, 2, 450194400, 390308300, 35000, 12540,
        {14, -8, 23}, {12, -8, 981}, {225, -83, 412}, 2450, {{4120, 85}, {4180, 92}, {3940, 76}}, 5};
    matchesVector(packet, telemetryVector, sizeof(telemetryVector));

    Packet decoded{};
    decodeVector(telemetryVector, sizeof(telemetryVector), decoded);
    TEST_ASSERT_EQUAL_UINT8(2, decoded.version);
    TEST_ASSERT_EQUAL_UINT8(1, decoded.spacecraft);
    TEST_ASSERT_EQUAL_UINT32(210000, decoded.onboardMs);
    TEST_ASSERT_EQUAL_INT32(450194400, decoded.telemetry.latitude);
    TEST_ASSERT_EQUAL_INT32(390308300, decoded.telemetry.longitude);
    TEST_ASSERT_EQUAL_INT32(35000, decoded.telemetry.altitudeCm);
    TEST_ASSERT_EQUAL_UINT16(12540, decoded.telemetry.headingCdeg);
    TEST_ASSERT_EQUAL_INT16_ARRAY(packet.telemetry.gyro, decoded.telemetry.gyro, 3);
    TEST_ASSERT_EQUAL_INT16_ARRAY(packet.telemetry.accel, decoded.telemetry.accel, 3);
    TEST_ASSERT_EQUAL_INT16_ARRAY(packet.telemetry.mag, decoded.telemetry.mag, 3);
    TEST_ASSERT_EQUAL_INT16(2450, decoded.telemetry.temperatureCdeg);
    for (unsigned i = 0; i < 3; ++i) {
        TEST_ASSERT_EQUAL_UINT16(packet.telemetry.batteries[i].millivolts, decoded.telemetry.batteries[i].millivolts);
        TEST_ASSERT_EQUAL_UINT8(packet.telemetry.batteries[i].percent, decoded.telemetry.batteries[i].percent);
    }
    TEST_ASSERT_EQUAL_UINT8(5, decoded.telemetry.transistors);
    TEST_ASSERT_EQUAL_HEX16(0x3fff, decoded.telemetry.valid);
    TEST_ASSERT_EQUAL_HEX16(0xba36, crc16(telemetryVector, sizeof(telemetryVector) - 2));
}

void commandAndAckVectorsMatchSpec() {
    Packet command{};
    command.type = commandType;
    command.spacecraft = 1;
    command.session = 0xabcdef01;
    command.id = 123;
    command.onboardMs = 23000;
    command.command = {setTransistor, 2, 1};
    matchesVector(command, commandVector, sizeof(commandVector));

    Packet ack{};
    ack.type = ackType;
    ack.spacecraft = 1;
    ack.session = 7;
    ack.id = 100;
    ack.onboardMs = 220000;
    ack.ack = {command.session, command.id, command.command, 1, AckResult::Executed};
    matchesVector(ack, ackVector, sizeof(ackVector));

    Packet decoded{};
    decodeVector(commandVector, sizeof(commandVector), decoded);
    TEST_ASSERT_EQUAL_HEX32(0xabcdef01, decoded.session);
    TEST_ASSERT_EQUAL_UINT32(123, decoded.id);
    TEST_ASSERT_TRUE(decoded.command == command.command);
    decodeVector(ackVector, sizeof(ackVector), decoded);
    TEST_ASSERT_EQUAL_UINT32(7, decoded.session);
    TEST_ASSERT_EQUAL_HEX32(0xabcdef01, decoded.ack.commandSession);
    TEST_ASSERT_EQUAL_UINT32(123, decoded.ack.commandId);
    TEST_ASSERT_TRUE(decoded.ack.command == command.command);
    TEST_ASSERT_EQUAL_UINT8(1, decoded.ack.actual);
    TEST_ASSERT_TRUE(decoded.ack.result == AckResult::Executed);
    TEST_ASSERT_EQUAL_HEX16(0x4306, crc16(commandVector, sizeof(commandVector) - 2));
    TEST_ASSERT_EQUAL_HEX16(0x2a0d, crc16(ackVector, sizeof(ackVector) - 2));
    TEST_ASSERT_EQUAL_HEX16(0x29b1, crc16(reinterpret_cast<const uint8_t*>("123456789"), 9));
}

struct Sink {
    unsigned messages = 0;
    uint8_t lastType = 0;
    static void receive(void* context, const Frame&, const Packet& packet) {
        auto& self = *static_cast<Sink*>(context);
        ++self.messages;
        self.lastType = packet.type;
    }
};

void streamRecoversAfterRejectedFrames() {
    Sink sink;
    PacketDecoder decoder(Sink::receive, &sink);
    const uint8_t badLength[]{0xa5, 0x5a, 21};
    decoder.push(badLength, sizeof(badLength));
    Packet packet{};
    auto frame = decodeVector(telemetryVector, sizeof(telemetryVector), packet);
    frame.bytes[3] = 0x31;
    seal(frame);
    decoder.push(frame.bytes, frame.size);
    frame.bytes[40] ^= 1;
    decoder.push(frame.bytes, frame.size);
    TEST_ASSERT_EQUAL_UINT(0, sink.messages);
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().length);
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().version);
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().crc);
    decoder.push(telemetryVector, 12);
    TEST_ASSERT_EQUAL_UINT(0, sink.messages);
    TEST_ASSERT_EQUAL_UINT(12, decoder.buffered());
    uint8_t suffix[telemetrySize - 12 + commandSize + ackSize];
    memcpy(suffix, telemetryVector + 12, telemetrySize - 12);
    memcpy(suffix + telemetrySize - 12, commandVector, commandSize);
    memcpy(suffix + telemetrySize - 12 + commandSize, ackVector, ackSize);
    decoder.push(suffix, sizeof(suffix));
    TEST_ASSERT_EQUAL_UINT(3, sink.messages);
    TEST_ASSERT_EQUAL_UINT8(ackType, sink.lastType);
    decoder.push(telemetryVector, 64);
    decoder.expire();
    TEST_ASSERT_EQUAL_UINT32(1, decoder.stats().partial);
    const auto legacy = referenceFrame();
    decoder.push(legacy.bytes, legacy.size);
    TEST_ASSERT_EQUAL_HEX16(0x3aa6, crc16(legacy.bytes, legacy.size - 2));
    TEST_ASSERT_EQUAL_UINT(4, sink.messages);
}

void absentGroupsAndRanges() {
    Packet packet{};
    auto frame = decodeVector(telemetryVector, sizeof(telemetryVector), packet);
    packet.telemetry.valid = (1u << TelemetryV2::Gps) | (1u << TelemetryV2::Battery2Voltage);
    packet.telemetry.gpsFix = 1;
    packet.telemetry.latitude = 0;
    packet.telemetry.longitude = 0;
    frame = encodeV2(packet);
    Packet decoded{};
    TEST_ASSERT_TRUE(decode(frame, decoded) == DecodeResult::Ok);
    TEST_ASSERT_TRUE(decoded.telemetry.has(TelemetryV2::Gps));
    TEST_ASSERT_FALSE(decoded.telemetry.has(TelemetryV2::Altitude));
    TEST_ASSERT_TRUE(decoded.telemetry.has(TelemetryV2::Battery2Voltage));
    TEST_ASSERT_FALSE(decoded.telemetry.has(TelemetryV2::Battery2Percent));
    TEST_ASSERT_EQUAL_UINT16(4180, decoded.telemetry.batteries[1].millivolts);
    TEST_ASSERT_EQUAL_INT32(0, decoded.telemetry.altitudeCm);
    TEST_ASSERT_EQUAL_UINT8(0, decoded.telemetry.transistors);
    frame.bytes[61] = 255;
    seal(frame);
    TEST_ASSERT_TRUE(decode(frame, decoded) == DecodeResult::Ok);

    const uint8_t invalid[][2]{{18, 0xff}, {19, 3}, {32, 0xff}, {60, 101}, {63, 8}};
    for (const auto& mutation : invalid) {
        memcpy(frame.bytes, telemetryVector, telemetrySize);
        frame.bytes[mutation[0]] = mutation[1];
        if (mutation[0] == 32) frame.bytes[33] = 0xff;
        seal(frame);
        TEST_ASSERT_TRUE(decode(frame, decoded) == DecodeResult::Payload);
    }
    memcpy(frame.bytes, telemetryVector, telemetrySize);
    putU32(frame.bytes + 20, 900000001);
    seal(frame);
    TEST_ASSERT_TRUE(decode(frame, decoded) == DecodeResult::Payload);
    memcpy(frame.bytes, telemetryVector, telemetrySize);
    frame.bytes[19] = 1; // 2D with the height bit set.
    seal(frame);
    TEST_ASSERT_TRUE(decode(frame, decoded) == DecodeResult::Payload);
}

Packet commandPacket(uint8_t channel, uint8_t state, uint32_t session, uint32_t id) {
    Packet packet{};
    packet.version = 2;
    packet.type = commandType;
    packet.spacecraft = 1;
    packet.session = session;
    packet.id = id;
    packet.command = {setTransistor, channel, state};
    return packet;
}

Ack deliver(OnboardLink& link, const Packet& packet, uint32_t now) {
    link.poll(now);
    TEST_ASSERT_TRUE(link.telemetryDue(now));
    link.telemetrySent(now);
    TEST_ASSERT_FALSE(link.receive(packet, now + 30));
    TEST_ASSERT_TRUE(link.receive(packet, now + 1250));
    TEST_ASSERT_FALSE(link.ackDue(now + 1280));
    TEST_ASSERT_TRUE(link.ackDue(now + 1500));
    const auto ack = link.ack(now + 1500).ack;
    link.ackSent();
    return ack;
}

void feedNmea(simulator::NmeaGps& gps, const char* text, uint32_t now) {
    uint8_t checksum = 0;
    gps.push('$', now);
    for (auto* byte = text; *byte; ++byte) {
        checksum ^= uint8_t(*byte);
        gps.push(*byte, now);
    }
    char ending[6];
    std::snprintf(ending, sizeof(ending), "*%02X\r\n", unsigned(checksum));
    for (auto* byte = ending; *byte; ++byte) gps.push(*byte, now);
}

void hardwareGnssPublishesOnlyFreshValidatedMeasurements() {
    simulator::NmeaGps gps;
    TEST_ASSERT_EQUAL_UINT16(0, gps.sample(0).valid);
    feedNmea(gps, "GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", 100);
    auto sample = gps.sample(100);
    TEST_ASSERT_EQUAL_UINT8(1, sample.gpsFix);
    TEST_ASSERT_EQUAL_INT32(481173000, sample.latitude);
    TEST_ASSERT_EQUAL_INT32(115166667, sample.longitude);
    TEST_ASSERT_EQUAL_UINT16(1u << TelemetryV2::Gps, sample.valid);

    feedNmea(gps, "GNGSA,A,3", 110);
    TEST_ASSERT_FALSE(gps.sample(110).has(TelemetryV2::Altitude));
    feedNmea(gps, "GPGSA,A,3", 120);
    sample = gps.sample(120);
    TEST_ASSERT_EQUAL_UINT8(2, sample.gpsFix);
    TEST_ASSERT_TRUE(sample.has(TelemetryV2::Altitude));
    TEST_ASSERT_EQUAL_INT32(54540, sample.altitudeCm);

    const char corrupt[] = "$GPGGA,123520,,,,,0,00,99.9,,,,,,*00\r\n";
    for (char byte : corrupt) gps.push(byte, 150);
    TEST_ASSERT_TRUE(gps.sample(150).has(TelemetryV2::Gps));
    TEST_ASSERT_EQUAL_UINT16(0, gps.sample(3101).valid);

    feedNmea(gps, "GPGGA,123521,4807.038,S,01131.000,W,1,08,0.9,-12.3,M,46.9,M,,", 3500);
    TEST_ASSERT_EQUAL_INT32(-481173000, gps.sample(3500).latitude);
    TEST_ASSERT_EQUAL_INT32(-115166667, gps.sample(3500).longitude);
    feedNmea(gps, "GPGSA,A,1", 3510);
    TEST_ASSERT_EQUAL_UINT16(0, gps.sample(3510).valid);
    feedNmea(gps, "GPGGA,123522,,,,,0,00,99.9,,,,,,", 3520);
    feedNmea(gps, "GPGSA,A,3", 3530);
    TEST_ASSERT_EQUAL_UINT16(0, gps.sample(3530).valid);
}

void hardwareProfileRejectsRemoteOutputCommands() {
    OnboardLink link(1, false);
    link.startSession(7, 0);
    const auto incoming = commandPacket(1, 1, 11, 42);
    const auto first = deliver(link, incoming, 0);
    TEST_ASSERT_TRUE(first.result == AckResult::Rejected);
    TEST_ASSERT_EQUAL_UINT32(42, first.commandId);
    TEST_ASSERT_TRUE(deliver(link, incoming, 5000).result == AckResult::Rejected);
    TEST_ASSERT_EQUAL_UINT32(0, link.applied());

    auto data = simulate(6000, false);
    data.transistors = 7;
    const auto frame = encodeV2(link.telemetry(data, 6000));
    Packet decoded{};
    TEST_ASSERT_TRUE(decode(frame, decoded) == DecodeResult::Ok);
    TEST_ASSERT_FALSE(decoded.telemetry.has(TelemetryV2::Transistors));
    TEST_ASSERT_EQUAL_UINT8(0, decoded.telemetry.transistors);
    TEST_ASSERT_TRUE(decoded.telemetry.has(TelemetryV2::Gps));
}

void virtualOutputsChangeOnlyForValidCommands() {
    OnboardLink link(1);
    link.startSession(7, 0);
    uint32_t now = 0, id = 0;
    TEST_ASSERT_EQUAL_UINT8(0, link.transistors());
    for (const auto state : {1, 0}) {
        for (uint8_t channel = 1; channel <= 3; ++channel, now += 5000) {
            const auto response = deliver(link, commandPacket(channel, state, 5, ++id), now);
            TEST_ASSERT_TRUE(response.result == AckResult::Executed);
            TEST_ASSERT_EQUAL_UINT8(state, (link.transistors() >> (channel - 1)) & 1);
            TEST_ASSERT_EQUAL_UINT8(state, response.actual);
        }
    }
    TEST_ASSERT_TRUE(deliver(link, commandPacket(0, 1, 5, ++id), now).result == AckResult::Rejected);
    TEST_ASSERT_TRUE(deliver(link, commandPacket(4, 1, 5, ++id), now + 5000).result == AckResult::Rejected);
    TEST_ASSERT_TRUE(deliver(link, commandPacket(2, 2, 5, ++id), now + 10000).result == AckResult::Rejected);
    auto wrongCode = commandPacket(2, 1, 5, ++id);
    wrongCode.command.code = 255;
    TEST_ASSERT_TRUE(deliver(link, wrongCode, now + 15000).result == AckResult::Rejected);
    link.telemetrySent(now + 20000);
    wrongCode.spacecraft = 2;
    TEST_ASSERT_FALSE(link.receive(wrongCode, now + 21250));
    TEST_ASSERT_EQUAL_UINT8(0, link.transistors());
    TEST_ASSERT_EQUAL_UINT32(6, link.applied());
}

void duplicateJournalAndRestart() {
    OnboardLink link(1);
    link.startSession(7, 0);
    const auto original = commandPacket(2, 1, 11, 42);
    TEST_ASSERT_TRUE(deliver(link, original, 0).result == AckResult::Executed);
    TEST_ASSERT_TRUE(deliver(link, commandPacket(2, 0, 11, 42), 5000).result == AckResult::Rejected);
    TEST_ASSERT_TRUE(deliver(link, commandPacket(2, 0, 12, 42), 10000).result == AckResult::Executed);
    TEST_ASSERT_EQUAL_UINT8(1, deliver(link, original, 15000).actual);
    TEST_ASSERT_EQUAL_UINT8(0, link.transistors());
    TEST_ASSERT_EQUAL_UINT32(2, link.applied());
    TEST_ASSERT_EQUAL_UINT32(2, link.duplicates());

    OnboardLink rebooted(1);
    rebooted.startSession(8, 0);
    const auto startup = rebooted.telemetry(simulate(0, false), 0);
    TEST_ASSERT_EQUAL_UINT32(8, startup.session);
    TEST_ASSERT_EQUAL_UINT32(0, startup.id);
    TEST_ASSERT_EQUAL_UINT8(0, startup.telemetry.transistors);
    TEST_ASSERT_TRUE(deliver(rebooted, original, 0).result == AckResult::Executed);
    TEST_ASSERT_EQUAL_UINT32(1, rebooted.applied());
}

void lostAckRetriesTheSameBytes() {
    OnboardLink onboard(1);
    onboard.startSession(7, 100);
    GroundCommands ground(1);
    ground.start(11);
    CommandStatus status;
    TEST_ASSERT_TRUE(ground.enqueue({setTransistor, 3, 1}, 100, status));
    Frame first, retry;
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t start = 100 + i * 5000;
        const auto telemetry = onboard.telemetry(simulate(start, false), start);
        onboard.telemetrySent(start);
        ground.receive(telemetry, start + 450);
        TEST_ASSERT_FALSE(ground.next(start + 1099, start + 900, retry));
        TEST_ASSERT_TRUE(ground.next(start + 1100, start + 1000, retry));
        ground.sent(start + 1100, start + 1000);
        Packet command{};
        TEST_ASSERT_TRUE(decode(retry, command) == DecodeResult::Ok);
        TEST_ASSERT_TRUE(onboard.receive(command, start + 1400));
        TEST_ASSERT_TRUE(onboard.ackDue(start + 1650));
        const auto ack = onboard.ack(start + 1650);
        onboard.ackSent();
        TEST_ASSERT_NOT_EQUAL(telemetry.id, ack.id);
        if (!i) {
            first = retry;
            ground.poll(start + 1100 + timing::ackTimeout);
            TEST_ASSERT_TRUE(ground.status(status.id, status));
            TEST_ASSERT_TRUE(status.phase == Phase::Queued);
            TEST_ASSERT_TRUE(status.failure == CommandFailure::AckTimeout);
        } else {
            auto stale = ack;
            stale.session = 6;
            ground.receive(stale, start + 1900);
            TEST_ASSERT_TRUE(ground.status(status.id, status));
            TEST_ASSERT_TRUE(status.phase == Phase::AwaitingAck);
            ground.receive(ack, start + 1901);
        }
    }
    TEST_ASSERT_EQUAL_HEX8_ARRAY(first.bytes, retry.bytes, commandSize);
    TEST_ASSERT_EQUAL_UINT32(1, onboard.applied());
    TEST_ASSERT_EQUAL_UINT32(1, onboard.duplicates());
    TEST_ASSERT_TRUE(ground.status(status.id, status));
    TEST_ASSERT_TRUE(status.phase == Phase::Executed);
    TEST_ASSERT_EQUAL_UINT8(1, status.actual);
    TEST_ASSERT_EQUAL_UINT8(2, status.attempts);
}

void timeoutsAndSessionChange() {
    GroundCommands ground(1);
    ground.start(11);
    CommandStatus status;
    Frame frame;
    Packet telemetry{};
    telemetry.version = 2;
    telemetry.spacecraft = 1;
    telemetry.type = telemetryType;
    telemetry.session = 7;
    TEST_ASSERT_TRUE(ground.enqueue({setTransistor, 2, 0}, 0, status));
    for (unsigned i = 0; i < timing::maxAttempts; ++i) {
        const uint32_t start = i * 5000;
        telemetry.id = i;
        ground.receive(telemetry, start);
        TEST_ASSERT_TRUE(ground.next(start + 650, start + 650, frame));
        ground.sent(start + 650, start + 650);
        ground.poll(start + 650 + timing::ackTimeout);
    }
    TEST_ASSERT_TRUE(ground.status(status.id, status));
    TEST_ASSERT_TRUE(status.phase == Phase::Timeout);
    TEST_ASSERT_EQUAL_UINT8(3, status.attempts);
    TEST_ASSERT_TRUE(status.failure == CommandFailure::AckTimeout);

    const uint32_t aroundWrap = UINT32_MAX - 1000;
    TEST_ASSERT_TRUE(ground.enqueue({setTransistor, 2, 0}, aroundWrap, status));
    ground.poll(aroundWrap + timing::commandLifetime);
    TEST_ASSERT_TRUE(ground.status(status.id, status));
    TEST_ASSERT_TRUE(status.phase == Phase::Timeout);
    TEST_ASSERT_EQUAL_UINT8(0, status.attempts);
    TEST_ASSERT_TRUE(status.failure == CommandFailure::QueueTimeout);

    TEST_ASSERT_TRUE(ground.enqueue({setTransistor, 1, 1}, 25000, status));
    telemetry.id = 99;
    ground.receive(telemetry, 25000);
    TEST_ASSERT_TRUE(ground.next(25650, 25650, frame));
    ground.sent(25650, 25650);
    telemetry.session = 8;
    telemetry.id = 0;
    ground.receive(telemetry, 30000);
    TEST_ASSERT_TRUE(ground.status(status.id, status));
    TEST_ASSERT_TRUE(status.phase == Phase::Error);
    TEST_ASSERT_TRUE(status.failure == CommandFailure::SessionChanged);

    ground.renew(12);
    TEST_ASSERT_TRUE(ground.status(status.id, status, 11));
    TEST_ASSERT_FALSE(ground.status(status.id, status, 12));
}

void encodedExchangeAndNextTelemetry() {
    constexpr uint32_t start = 100;
    OnboardLink onboard(1);
    onboard.startSession(7, start);
    GroundCommands ground(1);
    ground.start(11);
    CommandStatus status;
    TEST_ASSERT_TRUE(ground.enqueue({setTransistor, 2, 1}, start, status));
    const auto commandId = status.id;

    Packet sample{};
    const auto telemetry = encodeV2(onboard.telemetry(simulate(start, false), start));
    onboard.telemetrySent(start);
    TEST_ASSERT_TRUE(decode(telemetry, sample) == DecodeResult::Ok);
    TEST_ASSERT_EQUAL_UINT8(0, sample.telemetry.transistors);
    ground.receive(sample, start + 450);
    Frame command;
    TEST_ASSERT_TRUE(ground.next(start + 1100, 1100, command));
    ground.sent(start + 1100, 1100);

    Packet decoded{};
    auto damagedCommand = command;
    damagedCommand.bytes[18] ^= 1;
    TEST_ASSERT_TRUE(decode(damagedCommand, decoded) == DecodeResult::Crc);
    TEST_ASSERT_EQUAL_UINT8(0, onboard.transistors());
    TEST_ASSERT_TRUE(decode(command, decoded) == DecodeResult::Ok);
    TEST_ASSERT_TRUE(onboard.receive(decoded, start + 1400));
    TEST_ASSERT_EQUAL_UINT8(2, onboard.transistors());
    TEST_ASSERT_FALSE(onboard.ackDue(start + 1649));
    TEST_ASSERT_TRUE(onboard.ackDue(start + 1650));

    const auto reply = onboard.ack(start + 1650);
    const auto ack = encodeV2(reply);
    onboard.ackSent();
    auto damagedAck = ack;
    damagedAck.bytes[28] ^= 1;
    TEST_ASSERT_TRUE(decode(damagedAck, decoded) == DecodeResult::Crc);
    auto wrong = reply;
    ++wrong.ack.commandId;
    TEST_ASSERT_TRUE(decode(encodeV2(wrong), decoded) == DecodeResult::Ok);
    TEST_ASSERT_FALSE(ground.receive(decoded, start + 1920));
    TEST_ASSERT_TRUE(ground.status(commandId, status));
    TEST_ASSERT_TRUE(status.phase == Phase::AwaitingAck);

    TEST_ASSERT_TRUE(decode(ack, decoded) == DecodeResult::Ok);
    TEST_ASSERT_TRUE(ground.receive(decoded, start + 1921));
    TEST_ASSERT_TRUE(ground.status(commandId, status));
    TEST_ASSERT_TRUE(status.phase == Phase::Executed);
    TEST_ASSERT_TRUE(status.ackReceived);
    TEST_ASSERT_EQUAL_UINT32(reply.id, status.ackId);
    TEST_ASSERT_EQUAL_UINT8(1, status.actual);
    TEST_ASSERT_FALSE(ground.receive(decoded, start + 1922));

    onboard.poll(start + timing::period - 1);
    TEST_ASSERT_FALSE(onboard.telemetryDue(start + timing::period - 1));
    TEST_ASSERT_TRUE(onboard.telemetryDue(start + timing::period));
    const auto next = encodeV2(onboard.telemetry(simulate(start + timing::period, false), start + timing::period));
    TEST_ASSERT_TRUE(decode(next, sample) == DecodeResult::Ok);
    TEST_ASSERT_EQUAL_UINT8(2, sample.telemetry.transistors);
    TEST_ASSERT_EQUAL_HEX16(TelemetryV2::allGroups, sample.telemetry.valid);

    uint32_t cursor = 0;
    for (const auto phase : {Phase::Queued, Phase::Sent, Phase::AwaitingAck, Phase::Executed}) {
        TEST_ASSERT_TRUE(ground.eventAfter(cursor, status));
        TEST_ASSERT_TRUE(status.phase == phase);
    }
    TEST_ASSERT_FALSE(ground.eventAfter(cursor, status));
}

void timerOrderingAndTransportFailure() {
    GroundCommands ground(1);
    ground.start(11);
    CommandStatus first, second, result;
    TEST_ASSERT_TRUE(ground.enqueue({setTransistor, 1, 0}, 1001, first));
    Packet telemetry{};
    telemetry.version = 2;
    telemetry.spacecraft = 1;
    telemetry.type = telemetryType;
    telemetry.session = 7;
    ground.receive(telemetry, 1002);

    // HTTP and the UART callback can stamp an event after the radio loop sampled its clock.
    Frame command;
    TEST_ASSERT_FALSE(ground.next(1000, 1000, command));
    TEST_ASSERT_TRUE(ground.status(first.id, result));
    TEST_ASSERT_TRUE(result.phase == Phase::Queued);
    TEST_ASSERT_FALSE(ground.next(1651, 1651, command));
    TEST_ASSERT_TRUE(ground.next(1652, 1652, command));
    ground.sent(1652, 1652);
    TEST_ASSERT_TRUE(ground.enqueue({setTransistor, 2, 1}, 1653, second));
    ground.cancel(CommandFailure::TxFailed);
    TEST_ASSERT_TRUE(ground.status(first.id, result));
    TEST_ASSERT_TRUE(result.phase == Phase::Error);
    TEST_ASSERT_TRUE(result.failure == CommandFailure::TxFailed);
    TEST_ASSERT_TRUE(ground.status(second.id, result));
    TEST_ASSERT_TRUE(result.phase == Phase::Error);
    TEST_ASSERT_TRUE(result.failure == CommandFailure::Module);
}

void onboardWindowsAndSimulation() {
    const uint32_t start = UINT32_MAX - 1000;
    OnboardLink onboard(1);
    onboard.startSession(7, start);
    const auto initial = simulate(0, false);
    TEST_ASSERT_EQUAL_HEX16(TelemetryV2::allGroups, initial.valid);
    TEST_ASSERT_NOT_EQUAL(initial.batteries[0].millivolts, initial.batteries[1].millivolts);
    TEST_ASSERT_NOT_EQUAL(initial.batteries[1].percent, initial.batteries[2].percent);
    const auto later = simulate(5000, false);
    TEST_ASSERT_NOT_EQUAL(initial.latitude, later.latitude);
    TEST_ASSERT_NOT_EQUAL(initial.batteries[0].millivolts, later.batteries[0].millivolts);
    const auto altitudeMissing = simulate(20000, true);
    TEST_ASSERT_EQUAL_UINT8(1, altitudeMissing.gpsFix);
    TEST_ASSERT_FALSE(altitudeMissing.has(TelemetryV2::Altitude));
    TEST_ASSERT_FALSE(simulate(35000, true).has(TelemetryV2::Battery2Percent));
    TEST_ASSERT_TRUE(simulate(35000, true).has(TelemetryV2::Battery2Voltage));

    onboard.telemetrySent(start);
    onboard.poll(start + 2700);
    TEST_ASSERT_FALSE(onboard.receive(commandPacket(1, 1, 5, 5), start + 2700));
    TEST_ASSERT_FALSE(onboard.telemetryDue(start + 4999));
    TEST_ASSERT_TRUE(onboard.telemetryDue(start + 5000));
    onboard.telemetrySent(start + 5000);
    TEST_ASSERT_TRUE(onboard.receive(commandPacket(1, 1, 5, 5), start + 6200));
    onboard.poll(start + 6800);
    TEST_ASSERT_EQUAL_UINT32(1, onboard.missedAcks());
    TEST_ASSERT_TRUE(onboard.telemetryDue(start + 10000));
}

void e220PowerMasks() {
    E220Profile initial;
    const uint8_t registers[]{0, 0, 0x62, 0xa8, 0x17, 0x03};
    memcpy(initial.registers, registers, sizeof(registers));
    TEST_ASSERT_TRUE(initial.matchesBench(0x17));
    TEST_ASSERT_FALSE(initial.matchesBench(0x18));
    TEST_ASSERT_EQUAL_UINT(64, initial.packetBytes());
    for (unsigned i = 0; i < 4; ++i) {
        const auto candidate = initial.withPower(Power(i));
        TEST_ASSERT_EQUAL_HEX8(0xa8 | i, candidate.registers[3]);
        TEST_ASSERT_EQUAL_UINT(30 - 3 * i, dbm(candidate.power()));
    }
    const auto bench = initial.forBench(Power::Dbm21);
    TEST_ASSERT_EQUAL_UINT(128, bench.packetBytes());
    TEST_ASSERT_EQUAL_HEX8(0x6b, bench.registers[3]);
    TEST_ASSERT_EQUAL_UINT(21, dbm(bench.power()));
    TEST_ASSERT_EQUAL_UINT8(0x03, bench.registers[5]);
}

struct PowerExchange {
    uint32_t now = 100;
    OnboardLink onboard;
    GroundCommands ground{1};
    GroundPower power;

    explicit PowerExchange(uint8_t ceiling = 30) : onboard(1, true, ceiling) {
        onboard.startSession(7, now);
        onboard.observePower(21);
        ground.start(11);
    }

    void telemetry() {
        onboard.poll(now);
        TEST_ASSERT_TRUE(onboard.telemetryDue(now));
        ground.receive(onboard.telemetry({}, now), now + 450);
        onboard.telemetrySent(now);
        power.poll(ground, now + 450, true);
    }

    Packet command(uint8_t code) {
        Frame frame;
        TEST_ASSERT_TRUE(ground.next(now + 1100, now + 1100, frame));
        ground.sent(now + 1100, now + 1100);
        Packet packet;
        TEST_ASSERT_TRUE(decode(frame, packet) == DecodeResult::Ok);
        TEST_ASSERT_EQUAL_UINT8(code, packet.command.code);
        TEST_ASSERT_TRUE(onboard.receive(packet, now + 1250));
        return packet;
    }

    void ack(uint32_t offset, bool deliverAck) {
        TEST_ASSERT_TRUE(onboard.ackDue(now + offset));
        Packet packet;
        TEST_ASSERT_TRUE(decode(encodeV2(onboard.ack(now + offset)), packet) == DecodeResult::Ok);
        onboard.ackSent();
        if (deliverAck) TEST_ASSERT_TRUE(ground.receive(packet, now + offset + 200));
        power.poll(ground, now + offset + 200, true);
    }

    void discover() {
        telemetry();
        command(getTxPower);
        ack(1500, true);
        TEST_ASSERT_EQUAL_UINT8(21, power.status().confirmed);
        TEST_ASSERT_EQUAL_UINT8(30, power.status().ceiling);
        uint32_t cursor = 0;
        CommandStatus event;
        TEST_ASSERT_FALSE(ground.eventAfter(cursor, event));
    }
};

void powerExchangeConfirmsOnlyAfterVerificationAndProtectsDuplicates() {
    PowerExchange exchange;
    exchange.discover();
    TEST_ASSERT_TRUE(exchange.power.request(exchange.ground, 27, exchange.now + 1800, 5));
    exchange.now += timing::period;
    exchange.telemetry();
    const auto request = exchange.command(setTxPower);
    TEST_ASSERT_EQUAL_UINT(7, request.onboardMs);
    TEST_ASSERT_EQUAL_UINT8(27, exchange.onboard.takePowerChange(exchange.now + 1250));
    TEST_ASSERT_FALSE(exchange.onboard.ackDue(exchange.now + 1500));
    exchange.onboard.finishPowerChange(true, 27, exchange.now + 2450);
    exchange.ack(2700, true);
    TEST_ASSERT_EQUAL_STRING("confirming", exchange.power.status().phase);
    TEST_ASSERT_EQUAL_UINT8(21, exchange.power.status().confirmed);
    exchange.now += timing::period;
    exchange.telemetry();
    exchange.command(confirmTxPower);
    exchange.ack(1500, true);
    TEST_ASSERT_EQUAL_STRING("applied", exchange.power.status().phase);
    TEST_ASSERT_EQUAL_UINT8(27, exchange.power.status().confirmed);
    exchange.now += timing::period;
    const auto duplicate = deliver(exchange.onboard, request, exchange.now);
    TEST_ASSERT_TRUE(duplicate.result == AckResult::Executed);
    TEST_ASSERT_EQUAL_UINT8(0, exchange.onboard.takePowerChange(exchange.now + timing::powerConfirmLease));
    TEST_ASSERT_EQUAL_UINT(1, exchange.onboard.duplicates());
}

void lostPowerAckRetriesAndUnconfirmedSettingRollsBack() {
    PowerExchange exchange;
    exchange.discover();
    TEST_ASSERT_TRUE(exchange.power.request(exchange.ground, 30, exchange.now + 1800, 10));
    exchange.now += timing::period;
    exchange.telemetry();
    const auto request = exchange.command(setTxPower);
    TEST_ASSERT_EQUAL_UINT8(30, exchange.onboard.takePowerChange(exchange.now + 1250));
    const auto appliedAt = exchange.now + 1700;
    exchange.onboard.finishPowerChange(true, 30, appliedAt);
    exchange.ack(1950, false);
    for (unsigned attempt = 2; attempt <= timing::maxAttempts; ++attempt) {
        exchange.now += 2 * timing::period;
        exchange.telemetry();
        const auto retry = exchange.command(setTxPower);
        TEST_ASSERT_EQUAL_UINT(request.id, retry.id);
        TEST_ASSERT_EQUAL_UINT(request.onboardMs, retry.onboardMs);
        TEST_ASSERT_EQUAL_UINT8(0, exchange.onboard.takePowerChange(exchange.now + 1300));
        exchange.ack(1500, false);
    }
    exchange.ground.poll(exchange.now + 8000);
    exchange.power.poll(exchange.ground, exchange.now + 8000, true);
    TEST_ASSERT_EQUAL_STRING("unknown", exchange.power.status().phase);
    TEST_ASSERT_EQUAL_UINT8(0, exchange.power.status().confirmed);
    const auto deadline = appliedAt + timing::powerConfirmLease;
    TEST_ASSERT_EQUAL_UINT8(0, exchange.onboard.takePowerChange(deadline - 1));
    TEST_ASSERT_EQUAL_UINT8(21, exchange.onboard.takePowerChange(deadline));
    exchange.onboard.finishPowerChange(true, 21, deadline + 200);
    TEST_ASSERT_TRUE(deliver(exchange.onboard, request, deadline + 300).result == AckResult::Error);
    exchange.now = deadline + 5500;
    exchange.telemetry();
    exchange.command(getTxPower);
    exchange.ack(1500, true);
    TEST_ASSERT_EQUAL_STRING("recovered", exchange.power.status().phase);
    TEST_ASSERT_EQUAL_UINT8(21, exchange.power.status().confirmed);
}

void changedOnboardSessionCancelsPowerAndRejectsLateCommand() {
    PowerExchange exchange;
    exchange.discover();
    TEST_ASSERT_TRUE(exchange.power.request(exchange.ground, 24, exchange.now + 1800, 6));
    exchange.now += timing::period;
    exchange.onboard.startSession(8, exchange.now);
    exchange.onboard.observePower(21);
    exchange.telemetry();
    TEST_ASSERT_EQUAL_STRING("unknown", exchange.power.status().phase);
    exchange.command(getTxPower);
    exchange.ack(1500, true);
    TEST_ASSERT_EQUAL_UINT8(30, exchange.power.status().ceiling);
    TEST_ASSERT_EQUAL_UINT8(21, exchange.power.status().confirmed);
    TEST_ASSERT_FALSE(exchange.power.request(exchange.ground, 25, exchange.now + 1800, 7));
    auto old = commandPacket(0, 21, 11, 2);
    old.command = {setTxPower, 0, 21};
    old.onboardMs = 7;
    exchange.now += timing::period;
    TEST_ASSERT_TRUE(deliver(exchange.onboard, old, exchange.now).result == AckResult::Rejected);
    TEST_ASSERT_EQUAL_UINT8(0, exchange.onboard.takePowerChange(exchange.now + 1600));
}

void disarmCancelsPendingPowerAndRevertsAnInProgressChange() {
    PowerExchange exchange;
    exchange.discover();
    TEST_ASSERT_TRUE(exchange.power.request(exchange.ground, 24, exchange.now + 1800, 5));
    exchange.now += timing::period;
    exchange.telemetry();
    const auto request = exchange.command(setTxPower);
    exchange.onboard.cancelPower(exchange.now + 1300);
    TEST_ASSERT_EQUAL_UINT8(0, exchange.onboard.takePowerChange(exchange.now + 1300));
    exchange.now += timing::period;
    TEST_ASSERT_TRUE(deliver(exchange.onboard, request, exchange.now).result == AckResult::Error);

    auto next = request;
    ++next.id;
    exchange.now += timing::period;
    exchange.onboard.telemetrySent(exchange.now);
    TEST_ASSERT_TRUE(exchange.onboard.receive(next, exchange.now + 1250));
    TEST_ASSERT_EQUAL_UINT8(24, exchange.onboard.takePowerChange(exchange.now + 1250));
    exchange.onboard.cancelPower(exchange.now + 1260);
    exchange.onboard.finishPowerChange(true, 24, exchange.now + 1600);
    TEST_ASSERT_FALSE(exchange.onboard.ackDue(exchange.now + 1850));
    TEST_ASSERT_EQUAL_UINT8(21, exchange.onboard.takePowerChange(exchange.now + 1600));
}

void lostConfirmationAckIsResolvedByReadback() {
    PowerExchange exchange;
    exchange.discover();
    TEST_ASSERT_TRUE(exchange.power.request(exchange.ground, 24, exchange.now + 1800, 9));
    exchange.now += timing::period;
    exchange.telemetry();
    exchange.command(setTxPower);
    TEST_ASSERT_EQUAL_UINT8(24, exchange.onboard.takePowerChange(exchange.now + 1250));
    const uint32_t applied = exchange.now + 1700;
    exchange.onboard.finishPowerChange(true, 24, applied);
    exchange.ack(1950, true);
    uint32_t key = 0;
    for (unsigned attempt = 1; attempt <= timing::maxAttempts; ++attempt) {
        exchange.now += timing::period;
        exchange.telemetry();
        const auto packet = exchange.command(confirmTxPower);
        if (key) TEST_ASSERT_EQUAL_UINT(key, packet.id);
        key = packet.id;
        exchange.ack(1500, false);
    }
    exchange.ground.poll(exchange.now + 4000);
    exchange.power.poll(exchange.ground, exchange.now + 4000, true);
    TEST_ASSERT_EQUAL_STRING("unknown", exchange.power.status().phase);
    exchange.now = applied + timing::powerConfirmLease + timing::period;
    TEST_ASSERT_EQUAL_UINT8(0, exchange.onboard.takePowerChange(exchange.now));
    exchange.telemetry();
    exchange.command(getTxPower);
    exchange.ack(1500, true);
    TEST_ASSERT_EQUAL_STRING("recovered", exchange.power.status().phase);
    TEST_ASSERT_EQUAL_UINT8(24, exchange.power.status().confirmed);
}
}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(telemetryVectorMatchesSpec);
    RUN_TEST(commandAndAckVectorsMatchSpec);
    RUN_TEST(streamRecoversAfterRejectedFrames);
    RUN_TEST(absentGroupsAndRanges);
    RUN_TEST(virtualOutputsChangeOnlyForValidCommands);
    RUN_TEST(hardwareGnssPublishesOnlyFreshValidatedMeasurements);
    RUN_TEST(hardwareProfileRejectsRemoteOutputCommands);
    RUN_TEST(duplicateJournalAndRestart);
    RUN_TEST(lostAckRetriesTheSameBytes);
    RUN_TEST(timeoutsAndSessionChange);
    RUN_TEST(encodedExchangeAndNextTelemetry);
    RUN_TEST(timerOrderingAndTransportFailure);
    RUN_TEST(onboardWindowsAndSimulation);
    RUN_TEST(e220PowerMasks);
    RUN_TEST(powerExchangeConfirmsOnlyAfterVerificationAndProtectsDuplicates);
    RUN_TEST(lostPowerAckRetriesAndUnconfirmedSettingRollsBack);
    RUN_TEST(changedOnboardSessionCancelsPowerAndRejectsLateCommand);
    RUN_TEST(disarmCancelsPendingPowerAndRevertsAnInProgressChange);
    RUN_TEST(lostConfirmationAckIsResolvedByReadback);
    return UNITY_END();
}
