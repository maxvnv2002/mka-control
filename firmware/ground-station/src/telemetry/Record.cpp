#include "Record.h"

#include <cstring>

namespace mka {
namespace {
constexpr uint16_t magicV1 = 0x4d31;
constexpr uint16_t magicV2 = 0x4d32;
constexpr size_t legacyDiskSize = 80;
static_assert(legacyDiskSize == Record::diskPrefix + gpsV1Size + 4, "Journal format v1");

uint16_t readU16(const uint8_t* bytes) {
    return uint16_t(bytes[0]) | uint16_t(bytes[1]) << 8;
}

void writeU16(uint8_t* bytes, uint16_t value) {
    bytes[0] = value;
    bytes[1] = value >> 8;
}
}

size_t Record::diskSize(uint8_t frameLength) {
    if (frameLength == telemetrySize) return maxDiskSize;
    if (frameLength == 0 || frameLength == baseSize || frameLength == gpsV1Size) return legacyDiskSize;
    return 0;
}

bool Record::decodePacket(Packet& packet) const {
    Frame frame;
    frame.size = size;
    memcpy(frame.bytes, bytes, sizeof(bytes));
    return decode(frame, packet) == DecodeResult::Ok && packet.isTelemetry();
}

size_t Record::writeDisk(uint8_t* output) const {
    const auto length = diskSize(size);
    if (!length) return 0;
    // Keep the installed journal's ESP32 little-endian prefix and legacy padding.
    memset(output, 0, length);
    memcpy(output, this, diskPrefix);
    memcpy(output + diskPrefix, bytes, size);
    writeU16(output + length - 4, size == telemetrySize ? magicV2 : magicV1);
    writeU16(output + length - 2, crc16(output, length - 2));
    return length;
}

bool Record::readDisk(const uint8_t* input, size_t length) {
    if (length < diskPrefix || length != diskSize(input[offsetof(Record, size)]) ||
        readU16(input + length - 4) != (length == legacyDiskSize ? magicV1 : magicV2) ||
        readU16(input + length - 2) != crc16(input, length - 2)) return false;
    *this = {};
    memcpy(static_cast<void*>(this), input, diskPrefix);
    if (!sequence || !boot || rssiCode > maxPacketRssiCode || (anchor() && rssiCode)) return false;
    memcpy(bytes, input + diskPrefix, size);
    Packet packet{};
    return anchor() ? time != 0 && utc == 0 : decodePacket(packet);
}
}  // namespace mka
