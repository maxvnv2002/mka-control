#include "PacketDecoder.h"

#include <cstring>

namespace mka {
namespace {
uint16_t u16(const uint8_t* p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

uint32_t u32(const uint8_t* p) {
    return u16(p) | (uint32_t(u16(p + 2)) << 16);
}

int16_t i16(const uint8_t* p) {
    const int32_t value = u16(p);
    return value < 0x8000 ? value : value - 0x10000;
}

int32_t i32(const uint8_t* p) {
    const uint32_t value = u32(p);
    return value < 0x80000000u ? int32_t(value) : -1 - int32_t(~value);
}
void putU16(uint8_t* bytes, uint16_t value) {
    bytes[0] = value;
    bytes[1] = value >> 8;
}

bool supportedLength(size_t size) {
    return size == baseSize || size == gpsV1Size || size == telemetrySize ||
           size == commandSize || size == ackSize;
}

uint8_t lengthV2(uint8_t type) {
    switch (type) {
        case telemetryType: return telemetrySize;
        case commandType: return commandSize;
        case ackType: return ackSize;
        default: return 0;
    }
}

bool validTelemetry(const TelemetryV2& t) {
    if ((t.valid & ~TelemetryV2::allGroups) || (t.transistors & ~7) || t.gpsFix > 2 ||
        (t.gpsFix != 0) != t.has(TelemetryV2::Gps) ||
        (t.gpsFix != 2 && t.has(TelemetryV2::Altitude))) return false;
    if (t.has(TelemetryV2::Gps) && (t.latitude < -900000000 || t.latitude > 900000000 ||
        t.longitude < -1800000000 || t.longitude > 1800000000)) return false;
    if (t.has(TelemetryV2::Compass) && t.headingCdeg >= 36000) return false;
    for (unsigned i = 0; i < 3; ++i) {
        if (t.has(TelemetryV2::percent(i)) && t.batteries[i].percent > 100) return false;
    }
    return true;
}

bool validAck(const Ack& a) {
    if (uint8_t(a.result) > uint8_t(AckResult::Unknown)) return false;
    if (!a.command.isPower() && a.actual > 1) return false;
    if (a.result != AckResult::Executed) return !a.command.isPower() || !a.actual || validPowerDbm(a.actual);
    if (!a.command.valid()) return false;
    return a.command.code == getTxPower ? validPowerStatus(a.actual) : a.actual == a.command.state;
}

bool decodeV2(const uint8_t* b, Packet& packet) {
    if (packet.type == commandType) {
        packet.command = {b[17], b[18], b[19]};
        // Preserve invalid parameters so the onboard handler can explicitly reject them.
        return true;
    }
    if (packet.type == ackType) {
        packet.ack = {u32(b + 17), u32(b + 21), {b[25], b[26], b[27]}, b[28], AckResult(b[29])};
        return validAck(packet.ack);
    }
    auto& t = packet.telemetry;
    t.valid = u16(b + 17);
    t.gpsFix = b[19];
    t.latitude = i32(b + 20);
    t.longitude = i32(b + 24);
    t.altitudeCm = i32(b + 28);
    t.headingCdeg = u16(b + 32);
    for (unsigned i = 0; i < 3; ++i) {
        t.gyro[i] = i16(b + 34 + 2 * i);
        t.accel[i] = i16(b + 40 + 2 * i);
        t.mag[i] = i16(b + 46 + 2 * i);
        t.batteries[i] = {u16(b + 54 + 2 * i), b[60 + i]};
    }
    t.temperatureCdeg = i16(b + 52);
    t.transistors = b[63];
    return validTelemetry(t);
}
}  // namespace

uint16_t crc16(const uint8_t* bytes, size_t length) {
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < length; ++i) {
        crc ^= uint16_t(bytes[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
        }
    }
    return crc;
}

DecodeResult decode(const Frame& frame, Packet& packet) {
    const auto* b = frame.bytes;
    if (!supportedLength(frame.size) ||
        b[0] != 0xa5 || b[1] != 0x5a || b[2] != frame.size) return DecodeResult::Length;
    if (crc16(b, frame.size - 2) != u16(b + frame.size - 2)) return DecodeResult::Crc;
    const uint8_t version = b[3] >> 4;
    const uint8_t type = b[3] & 0x0f;
    if (version != 1 && version != 2) return DecodeResult::Version;
    const auto length = version == 2 ? lengthV2(type) : type == 1 ? baseSize : type == 2 ? gpsV1Size : 0;
    if (!length) return DecodeResult::Type;
    if (frame.size != length) return DecodeResult::Length;

    packet = {};
    packet.version = version;
    packet.type = type;
    packet.spacecraft = b[4];
    packet.session = u32(b + 5);
    packet.id = u32(b + 9);
    packet.onboardMs = u32(b + 13);
    if (version == 2) {
        return decodeV2(b, packet) ? DecodeResult::Ok : DecodeResult::Payload;
    }
    packet.flags = b[17] & 0x1f;
    packet.batteryMv = u16(b + 18);
    packet.solarMv = u16(b + 20);
    for (size_t axis = 0; axis < 3; ++axis) {
        packet.gyro[axis] = i16(b + 22 + axis * 2);
        packet.accel[axis] = i16(b + 28 + axis * 2);
    }
    if (type == 2 && packet.has(Packet::Gps)) {
        packet.latitude = i32(b + 34);
        packet.longitude = i32(b + 38);
        packet.altitudeCm = i32(b + 42);
        if (packet.latitude >= -900000000 && packet.latitude <= 900000000 &&
            packet.longitude >= -1800000000 && packet.longitude <= 1800000000) {
            return DecodeResult::Ok;
        }
    }
    packet.flags &= ~Packet::Gps;
    return DecodeResult::Ok;
}

void putU32(uint8_t* bytes, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) bytes[i] = value >> (i * 8);
}

void seal(Frame& frame) {
    const auto crc = crc16(frame.bytes, frame.size - 2);
    frame.bytes[frame.size - 2] = crc;
    frame.bytes[frame.size - 1] = crc >> 8;
}

Frame encodeV2(const Packet& packet) {
    Frame frame;
    frame.size = lengthV2(packet.type);
    if (!frame.size) return frame;
    auto* b = frame.bytes;
    b[0] = 0xa5;
    b[1] = 0x5a;
    b[2] = frame.size;
    b[3] = 0x20 | packet.type;
    b[4] = packet.spacecraft;
    putU32(b + 5, packet.session);
    putU32(b + 9, packet.id);
    putU32(b + 13, packet.onboardMs);
    if (packet.type == commandType) {
        b[17] = packet.command.code;
        b[18] = packet.command.channel;
        b[19] = packet.command.state;
    } else if (packet.type == ackType) {
        const auto& a = packet.ack;
        putU32(b + 17, a.commandSession);
        putU32(b + 21, a.commandId);
        b[25] = a.command.code;
        b[26] = a.command.channel;
        b[27] = a.command.state;
        if (!validAck(a)) return {};
        b[28] = a.actual;
        b[29] = uint8_t(a.result);
    } else {
        const auto& t = packet.telemetry;
        if (!validTelemetry(t)) return {};
        putU16(b + 17, t.valid);
        b[19] = t.gpsFix;
        if (t.has(TelemetryV2::Gps)) {
            putU32(b + 20, t.latitude);
            putU32(b + 24, t.longitude);
        }
        if (t.has(TelemetryV2::Altitude)) putU32(b + 28, t.altitudeCm);
        if (t.has(TelemetryV2::Compass)) putU16(b + 32, t.headingCdeg);
        for (unsigned i = 0; i < 3; ++i) {
            if (t.has(TelemetryV2::Gyro)) putU16(b + 34 + 2 * i, t.gyro[i]);
            if (t.has(TelemetryV2::Accel)) putU16(b + 40 + 2 * i, t.accel[i]);
            if (t.has(TelemetryV2::Magnetometer)) putU16(b + 46 + 2 * i, t.mag[i]);
            if (t.has(TelemetryV2::voltage(i))) putU16(b + 54 + 2 * i, t.batteries[i].millivolts);
            if (t.has(TelemetryV2::percent(i))) b[60 + i] = t.batteries[i].percent;
        }
        if (t.has(TelemetryV2::Temperature)) putU16(b + 52, t.temperatureCdeg);
        if (t.has(TelemetryV2::Transistors)) b[63] = t.transistors;
    }
    seal(frame);
    return frame;
}

Frame referenceFrame() {
    constexpr uint8_t bytes[] = {
        0xa5, 0x5a, 0x30, 0x12, 0x01, 0x07, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00, 0x00, 0x50, 0x34, 0x03,
        0x00, 0x1f, 0xe4, 0x1f, 0x26, 0x16, 0x0e, 0x00, 0xf8, 0xff, 0x17, 0x00, 0x0c, 0x00, 0xf8, 0xff,
        0xd5, 0x03, 0xe0, 0x6b, 0xd5, 0x1a, 0xcc, 0xa1, 0x43, 0x17, 0xb8, 0x88, 0x00, 0x00, 0xa6, 0x3a
    };
    Frame frame;
    frame.size = sizeof(bytes);
    memcpy(frame.bytes, bytes, sizeof(bytes));
    return frame;
}

void PacketDecoder::push(const uint8_t* bytes, size_t size) {
    for (size_t index = 0; index < size; ++index) {
        // scan() may hold a full frame and one ambiguous RSSI byte.
        buffer_[used_++] = bytes[index];
        scan(false);
    }
}

void PacketDecoder::finishRssiTrailer() {
    if (packetRssi_ && used_ >= 3 && used_ >= buffer_[2]) scan(true);
}

void PacketDecoder::expire() {
    finishRssiTrailer();
    if (!used_) return;
    ++stats_.partial;
    scan(true);
}

void PacketDecoder::discontinuity() {
    if (used_) ++stats_.partial;
    used_ = 0;
}

void PacketDecoder::discard(size_t count) {
    used_ -= count;
    memmove(buffer_, buffer_ + count, used_);
}

void PacketDecoder::scan(bool expired) {
    while (used_) {
        if (buffer_[0] != 0xa5 || (used_ >= 2 && buffer_[1] != 0x5a)) {
            ++stats_.noise;
            discard(1);
            continue;
        }
        const size_t length = used_ >= 3 ? buffer_[2] : 0;
        if (used_ >= 3 && !supportedLength(length)) {
            ++stats_.length;
            discard(1);
            continue;
        }
        if (used_ < 3 || used_ < length) {
            if (!expired) return;
            discard(1);
            continue;
        }

        Frame frame;
        frame.size = length;
        memcpy(frame.bytes, buffer_, length);
        Packet packet{};
        switch (decode(frame, packet)) {
            case DecodeResult::Ok: {
                size_t consumed = length;
                if (packetRssi_) {
                    if (!expired && (used_ == length ||
                        (used_ == length + 1 && buffer_[length] == 0xa5))) return;
                    // A marker immediately after the CRC indicates a missing trailer.
                    if (used_ > length && !(used_ > length + 1 &&
                        buffer_[length] == 0xa5 && buffer_[length + 1] == 0x5a)) {
                        frame.rssiCode = uint16_t(buffer_[length]) + 1;
                        ++consumed;
                    }
                }
                ++stats_.valid;
                callback_(context_, frame, packet);
                discard(consumed);
                continue;
            }
            case DecodeResult::Crc:
                ++stats_.crc;
                break;
            case DecodeResult::Length:
                ++stats_.length;
                break;
            case DecodeResult::Version:
                ++stats_.version;
                discard(length);
                continue;
            case DecodeResult::Payload:
                ++stats_.payload;
                discard(length);
                continue;
            case DecodeResult::Type:
                ++stats_.type;
                discard(length);
                continue;
        }
        discard(1);
    }
}
}  // namespace mka
