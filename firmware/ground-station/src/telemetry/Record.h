#pragma once

#include <cstddef>
#include <cstdint>

#include <PacketDecoder.h>

namespace mka {
// Versioned local ESP32 little-endian format with explicit layout. UART decoding uses Frame.
struct Record {
    uint64_t time = 0;  // Reception uptime, or UTC at boot for an anchor.
    uint64_t utc = 0;   // Reception UTC if known when the record was queued.
    uint32_t sequence = 0;
    uint32_t boot = 0;
    uint8_t size = 0;   // Zero denotes a clock anchor.
    uint8_t profile = 0;
    uint16_t rssiCode = 0;  // Formerly reserved. Zero in all pre-RSSI records.
    uint8_t bytes[maxFrameSize]{};
    static constexpr size_t diskPrefix = 28;
    static constexpr size_t maxDiskSize = diskPrefix + maxFrameSize + 4;
    static size_t diskSize(uint8_t frameLength);
    size_t writeDisk(uint8_t* output) const;
    bool readDisk(const uint8_t* input, size_t length);

    bool anchor() const { return size == 0; }

    bool decodePacket(Packet& packet) const;

};

static_assert(offsetof(Record, size) == 24 && offsetof(Record, bytes) == Record::diskPrefix,
              "Journal metadata layout");

struct Reading {
    Record record;
    uint64_t utc = 0;
};

struct SampleIdentity {
    uint8_t spacecraft = 0;
    uint32_t session = 0;
    uint32_t packet = 0;
    uint32_t stationBoot = 0;
};
}  // namespace mka
