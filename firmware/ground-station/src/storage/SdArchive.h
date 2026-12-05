#pragma once

#include <cstdint>

#include "SdLog.h"

namespace mka {
class TelemetryService;
class E220Receiver;

struct SdArchiveStatus {
    SdState state = SdState::Disabled;
    bool mounted = false;
    uint8_t pending = 0;
    uint32_t dropped = 0, written = 0;
    uint64_t totalBytes = 0, freeBytes = 0;
    uint64_t lastWriteMs = 0;
};

void beginSdArchive(TelemetryService& telemetry);
void archiveTelemetryOnSd(const Record& record);
void archiveCommandsOnSd(const E220Receiver& radio);
SdArchiveStatus sdArchiveStatus();
}  // namespace mka
