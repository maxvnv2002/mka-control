#include "Simulation.h"

#include <cmath>

namespace mka {
TelemetryV2 simulate(uint32_t uptime, bool dropouts) {
    const double t = uptime / 1000.0;
    TelemetryV2 data{};
    data.valid = TelemetryV2::allGroups;
    data.gpsFix = 2;
    data.latitude = 450194400 + std::lround(8500 * std::sin(t / 100));
    data.longitude = 390308300 + std::lround(11000 * std::sin(t / 130));
    data.altitudeCm = 35000 + std::lround(2400 * std::sin(t / 90));
    data.headingCdeg = 12540 + std::lround(1800 * std::sin(t / 60));
    data.gyro[0] = std::lround(17 * std::sin(t / 18));
    data.gyro[1] = std::lround(11 * std::cos(t / 25));
    data.gyro[2] = std::lround(27 * std::sin(t / 13));
    data.accel[0] = std::lround(16 * std::sin(t / 25));
    data.accel[1] = std::lround(11 * std::cos(t / 18));
    data.accel[2] = 981 + std::lround(9 * std::sin(t / 22));
    data.mag[0] = 225 + std::lround(35 * std::sin(t / 60));
    data.mag[1] = -83 + std::lround(19 * std::cos(t / 60));
    data.mag[2] = 412 + std::lround(24 * std::sin(t / 45));
    data.temperatureCdeg = 2450 + std::lround(170 * std::sin(t / 210));
    constexpr int volts[]{4120, 4180, 3940};
    constexpr int charge[]{85, 92, 76};
    constexpr double periods[]{200, 320, 260};
    constexpr double timeConstants[]{2100, 3600, 2700};
    for (unsigned i = 0; i < 3; ++i) {
        const double discharge = 1 - std::exp(-t / timeConstants[i]);
        data.batteries[i].millivolts = volts[i] - std::lround(650 * discharge + 25 * std::sin(t / periods[i]));
        data.batteries[i].percent = charge[i] - std::lround(65 * discharge);
    }
    if (dropouts) {
        const auto step = (uptime / 5000) % 12;
        if (step == 4 || step == 5) {
            data.gpsFix = step == 4 ? 1 : 0;
            data.valid &= ~(1u << TelemetryV2::Altitude);
            if (!data.gpsFix) data.valid &= ~(1u << TelemetryV2::Gps);
        }
        if (step == 7) data.valid &= ~(1u << TelemetryV2::Battery2Percent);
        if (step == 9) data.valid &= ~(1u << TelemetryV2::Magnetometer);
    }
    return data;
}
}  // namespace mka
