#pragma once

#include <cstddef>
#include <cstdint>

#include "ProtocolV2.h"

namespace mka {
constexpr size_t baseSize = 36;
constexpr size_t gpsV1Size = 48;
constexpr size_t maxFrameSize = telemetrySize;

// E220 RSSI is an extra UART byte. An offset of one keeps 0 as "no measurement".
constexpr uint16_t maxPacketRssiCode = 256;
constexpr int packetRssiDbm(uint16_t code) { return code <= 1 ? 0 : int(code) - 257; }

struct Frame {
    uint8_t bytes[maxFrameSize]{};
    uint8_t size = 0;
    uint16_t rssiCode = 0;
};

struct Packet {
    uint8_t version;
    uint8_t type;
    uint8_t spacecraft;
    uint32_t session;
    uint32_t id;
    uint32_t onboardMs;
    uint8_t flags;
    uint16_t batteryMv;
    uint16_t solarMv;
    int16_t gyro[3];
    int16_t accel[3];
    int32_t latitude;
    int32_t longitude;
    int32_t altitudeCm;

    TelemetryV2 telemetry;
    Command command;
    Ack ack;

    bool isTelemetry() const { return version == 1 || (version == 2 && type == telemetryType); }

    enum Validity : uint8_t { Battery = 1, Solar = 2, Gyro = 4, Accel = 8, Gps = 16 };
    bool has(Validity group) const { return (flags & group) != 0; }
};

enum class DecodeResult { Ok, Length, Crc, Version, Type, Payload };
uint16_t crc16(const uint8_t* bytes, size_t length);
DecodeResult decode(const Frame& frame, Packet& packet);
Frame referenceFrame();
Frame encodeV2(const Packet& packet);
void putU32(uint8_t* bytes, uint32_t value);
void seal(Frame& frame);

struct DecoderStats {
    uint32_t valid = 0;
    uint32_t crc = 0;
    uint32_t length = 0;
    uint32_t version = 0;
    uint32_t type = 0;
    uint32_t payload = 0;
    uint32_t noise = 0;
    uint32_t partial = 0;
};

class PacketDecoder {
public:
    using Callback = void (*)(void*, const Frame&, const Packet&);
    PacketDecoder(Callback callback, void* context, bool packetRssi = false)
        : callback_(callback), context_(context), packetRssi_(packetRssi) {}
    void push(const uint8_t* bytes, size_t size);
    void finishRssiTrailer();
    void expire();
    void discontinuity();
    const DecoderStats& stats() const { return stats_; }
    size_t buffered() const { return used_; }

private:
    void scan(bool expired);
    void discard(size_t count);

    Callback callback_;
    void* context_;
    bool packetRssi_;
    uint8_t buffer_[maxFrameSize + 2]{};
    size_t used_ = 0;
    DecoderStats stats_;
};
}  // namespace mka
