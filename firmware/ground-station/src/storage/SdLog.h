#pragma once

#include <cstddef>
#include <cstdint>

#include <GroundCommands.h>

#include "config.h"
#include "telemetry/Record.h"

namespace mka {
enum class SdStream : uint8_t { Telemetry, Commands };
enum class SdState : uint8_t { Disabled, Starting, Ready, NoCard, MountError, Full, WriteError, WorkerError };
const char* sdStateName(SdState state);

struct SdItem {
    SdStream stream = SdStream::Telemetry;
    Record reading;
    CommandStatus command;
};

class SdQueue {
public:
    bool push(const SdItem& item);
    bool pop(SdItem& item);
    uint8_t size() const { return count_; }

private:
    SdItem items_[config::sdQueue]{};
    uint8_t head_ = 0, count_ = 0;
};

struct SdTail {
    uint32_t index = 0, bytes = 0;
    bool complete = true;
};

class SdFiles {
public:
    virtual SdState mount() = 0;
    virtual bool tail(SdStream stream, SdTail& tail) = 0;
    virtual SdState append(SdStream stream, uint32_t index, const char* text, size_t length) = 0;
    virtual ~SdFiles() = default;
};

class SdLog {
public:
    SdLog(SdFiles& files, uint32_t maxBytes) : files_(files), maxBytes_(maxBytes) {}
    SdState begin(bool enabled);
    SdState append(SdStream stream, const char* line, size_t length);

private:
    SdFiles& files_;
    const uint32_t maxBytes_;
    SdTail tails_[2]{};
    SdState state_ = SdState::Disabled;
};

size_t formatSdRecord(char* out, size_t capacity, const SdItem& item, uint64_t stationId, uint64_t clockEpoch);
}  // namespace mka
