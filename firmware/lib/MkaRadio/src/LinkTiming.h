#pragma once

#include <cstdint>

namespace mka {
namespace timing {
constexpr uint32_t period = 5000;
constexpr uint32_t telemetryGuard = 700;
constexpr uint32_t commandGuard = 450;
constexpr uint32_t ackGuard = 500;
constexpr uint32_t txTimeout = 1400;
constexpr uint32_t groundTurnaround = 650;
constexpr uint32_t lastCommandStart = 1000;
constexpr uint32_t onboardCommandEnd = 2700;
constexpr uint32_t ackTurnaround = 250;
constexpr uint32_t ackStartBudget = 600;
constexpr uint32_t ackTimeout = 2400;
constexpr uint32_t powerAckTimeout = 6400;
constexpr uint32_t powerConfirmLease = 45000;
constexpr uint32_t commandLifetime = 24000;
constexpr uint32_t powerSetLifetime = 34000;
constexpr uint32_t uartIdle = 150;
constexpr unsigned maxAttempts = 3;
}

inline bool reached(uint32_t now, uint32_t deadline) {
    return int32_t(now - deadline) >= 0;
}
}  // namespace mka
