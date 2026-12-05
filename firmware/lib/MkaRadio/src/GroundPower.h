#pragma once

#include "GroundCommands.h"

namespace mka {
struct TxPowerStatus {
    uint32_t operation = 0;
    uint8_t requested = 0, confirmed = 0, ceiling = 0;
    const char* phase = "idle";
    const char* reason = nullptr;
    bool operator==(const TxPowerStatus& other) const {
        return operation == other.operation && requested == other.requested &&
               confirmed == other.confirmed && ceiling == other.ceiling &&
               phase == other.phase && reason == other.reason;
    }
};

// Coordinates remote power operations without changing the radio scheduler.
class GroundPower {
public:
    bool busy() const { return stage_ == Stage::Set || stage_ == Stage::Confirm; }
    const TxPowerStatus& status() const { return status_; }
    void poll(GroundCommands& commands, uint32_t now, bool canSend);
    bool request(GroundCommands& commands, uint8_t target, uint32_t now, uint32_t operation);

private:
    enum class Stage : uint8_t { Idle, Read, Set, Confirm };
    bool enqueue(GroundCommands& commands, uint8_t code, uint8_t value, uint32_t now, Stage stage);
    void finish(const char* phase, const char* reason = nullptr);

    TxPowerStatus status_;
    Stage stage_ = Stage::Idle;
    uint32_t spacecraftSession_ = 0, id_ = 0, stationSession_ = 0, nextRead_ = 0;
    bool unsupported_ = false, recovering_ = false;
};
}  // namespace mka
