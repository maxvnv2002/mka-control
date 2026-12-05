#pragma once

#include <ArduinoJson.h>

#include "telemetry/Record.h"

namespace mka {
bool parseEventId(const char* text, SampleIdentity& out);
bool parseDecimal(const char* text, uint64_t max, uint64_t& value);
bool writeTelemetry(JsonObject json, const Reading& reading);
size_t formatTelemetryEvent(char* output, size_t capacity, const Reading& reading);
}  // namespace mka
