#pragma once

#include <cstdint>
#include "TxPower.h"

namespace mka {
constexpr uint8_t telemetryType = 1, commandType = 2, ackType = 3;
constexpr uint8_t telemetrySize = 66, commandSize = 22, ackSize = 32;
constexpr uint8_t setTransistor = 1;
constexpr uint8_t setTxPower = 2, getTxPower = 3, confirmTxPower = 4;

struct Battery {
    uint16_t millivolts;
    uint8_t percent;
};

struct TelemetryV2 {
    enum Group : uint8_t {
        Gps, Compass, Gyro, Accel, Magnetometer, Temperature,
        Battery1Voltage, Battery1Percent, Battery2Voltage, Battery2Percent,
        Battery3Voltage, Battery3Percent, Transistors, Altitude
    };
    static constexpr uint16_t allGroups = 0x3fff;
    bool has(Group group) const { return (valid & (1u << group)) != 0; }
    static Group voltage(unsigned index) { return Group(Battery1Voltage + 2 * index); }
    static Group percent(unsigned index) { return Group(Battery1Percent + 2 * index); }

    uint16_t valid;
    uint8_t gpsFix;
    int32_t latitude, longitude, altitudeCm;
    uint16_t headingCdeg;
    int16_t gyro[3], accel[3], mag[3], temperatureCdeg;
    Battery batteries[3];
    uint8_t transistors;
};

struct Command {
    uint8_t code, channel, state;
    bool operator==(const Command& other) const {
        return code == other.code && channel == other.channel && state == other.state;
    }
    bool isPower() const { return code == setTxPower || code == getTxPower || code == confirmTxPower; }
    bool valid() const {
        if (code == setTransistor) return channel >= 1 && channel <= 3 && state <= 1;
        return channel == 0 && (code == getTxPower ? state == 0 : isPower() && validPowerDbm(state));
    }
};

enum class AckResult : uint8_t { Executed, Rejected, Error, Unknown };
struct Ack {
    uint32_t commandSession, commandId;
    Command command;
    uint8_t actual;
    AckResult result;
};
}  // namespace mka
