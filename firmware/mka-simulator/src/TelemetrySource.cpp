#include "TelemetrySource.h"

#include <Arduino.h>
#include <Simulation.h>

#include "config.h"
#include "NmeaGps.h"

namespace simulator {
namespace {
NmeaGps gps;
}  // namespace

void beginTelemetrySource() {
    if (!config::realTelemetry) return;
    Serial0.setRxBufferSize(512);
    Serial0.begin(config::gpsBaud, SERIAL_8N1, config::gpsRx, -1);
}

void pollTelemetrySource(uint32_t now) {
    if (!config::realTelemetry) return;
    for (unsigned i = 0; i < 128; ++i) {
        const int byte = Serial0.read();
        if (byte < 0) break;
        gps.push(byte, now);
    }
}

mka::TelemetryV2 telemetrySample(uint32_t now, uint32_t sessionUptime) {
    if (!config::realTelemetry) return mka::simulate(sessionUptime, config::dropouts);

    // Merge measurements from added sensor drivers here, setting valid bits only for fresh readings.
    return gps.sample(now);
}
}  // namespace simulator
