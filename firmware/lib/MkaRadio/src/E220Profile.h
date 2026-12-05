#pragma once

#include <cstdint>

namespace mka {
enum class Power : uint8_t { Dbm30 = 0, Dbm27 = 1, Dbm24 = 2, Dbm21 = 3 };
inline unsigned dbm(Power power) { return 30 - 3 * unsigned(power); }

struct E220Profile {
    // ADDH, ADDL, REG0 (UART/air), REG1 (packet/power), REG2 (channel), REG3 (options).
    uint8_t registers[6]{};

    static constexpr uint8_t packetRssiMask = 0x80;
    bool packetRssi() const { return (registers[5] & packetRssiMask) != 0; }
    Power power() const { return Power(registers[3] & 3); }
    unsigned packetBytes() const {
        constexpr unsigned lengths[]{200, 128, 64, 32};
        return lengths[registers[3] >> 6];
    }
    bool matchesBench(uint8_t channel) const {
        const auto uart = registers[2];
        return registers[0] == 0 && registers[1] == 0 &&
            (uart & 0xe7) == 0x62 && ((uart & 0x18) == 0 || (uart & 0x18) == 0x18) &&
            registers[4] == channel && !(registers[5] & 0x50);
    }
    E220Profile withPower(Power requested) const {
        E220Profile desired = *this;
        desired.registers[3] = (registers[3] & 0xfc) | uint8_t(requested);
        return desired;
    }
    E220Profile forBench(Power requested, bool packetRssi = false) const {
        E220Profile desired = withPower(requested);
        if (packetBytes() < 128) desired.registers[3] = (desired.registers[3] & 0x3f) | 0x40;
        if (packetRssi) desired.registers[5] |= packetRssiMask;
        else desired.registers[5] &= ~packetRssiMask;
        return desired;
    }
};
}  // namespace mka
