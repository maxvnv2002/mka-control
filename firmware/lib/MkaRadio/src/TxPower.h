#pragma once

#include <cstdint>

#ifndef MKA_MAX_TX_POWER_DBM
#define MKA_MAX_TX_POWER_DBM 21
#endif

namespace mka {
constexpr bool validPowerDbm(unsigned value) {
    return value == 21 || value == 24 || value == 27 || value == 30;
}

constexpr uint8_t maxTxPowerDbm = MKA_MAX_TX_POWER_DBM;
static_assert(validPowerDbm(MKA_MAX_TX_POWER_DBM), "MKA_MAX_TX_POWER_DBM must be 21, 24, 27 or 30");
constexpr uint8_t powerMaskThrough(uint8_t ceiling) {
    return validPowerDbm(ceiling) ? 0x0f & (0x0f << ((30 - ceiling) / 3)) : 0;
}
constexpr uint8_t allowedTxPowers = powerMaskThrough(maxTxPowerDbm);

// GET_TX_POWER uses two 2-bit indices, 0=21, 1=24, 2=27, 3=30.
inline uint8_t encodePowerStatus(uint8_t current, uint8_t ceiling) {
    return uint8_t(((ceiling - 21) / 3) << 2) | uint8_t((current - 21) / 3);
}
inline uint8_t powerStatusCurrent(uint8_t packed) { return 21 + 3 * (packed & 3); }
inline uint8_t powerStatusCeiling(uint8_t packed) { return 21 + 3 * ((packed >> 2) & 3); }
inline bool validPowerStatus(uint8_t packed) {
    return packed < 16 && powerStatusCurrent(packed) <= powerStatusCeiling(packed);
}
}  // namespace mka
