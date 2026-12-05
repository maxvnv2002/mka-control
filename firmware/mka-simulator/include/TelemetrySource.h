#pragma once

#include <ProtocolV2.h>

namespace simulator {
void beginTelemetrySource();
void pollTelemetrySource(uint32_t now);
mka::TelemetryV2 telemetrySample(uint32_t now, uint32_t sessionUptime);
}  // namespace simulator
