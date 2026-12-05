#include "GroundPower.h"

namespace mka {
namespace {
constexpr uint32_t readPeriodMs = 35000;
constexpr uint32_t recoveryReadMs = 12000;
}

bool GroundPower::enqueue(GroundCommands& commands, uint8_t code, uint8_t value, uint32_t now, Stage stage) {
    CommandStatus queued;
    if (!commands.enqueue({code, 0, value}, now, queued)) return false;
    stage_ = stage;
    id_ = queued.id;
    stationSession_ = queued.stationSession;
    return true;
}

void GroundPower::finish(const char* phase, const char* reason) {
    stage_ = Stage::Idle;
    status_.phase = phase;
    status_.reason = reason;
}

bool GroundPower::request(GroundCommands& commands, uint8_t target, uint32_t now, uint32_t operation) {
    if (busy() || !status_.confirmed || !commands.idle() || spacecraftSession_ != commands.spacecraftSession() ||
        !commands.freshTelemetry(now) || !validPowerDbm(target) || target > status_.ceiling ||
        !enqueue(commands, setTxPower, target, now, Stage::Set)) return false;
    status_.operation = operation;
    status_.requested = target;
    status_.phase = "applying";
    status_.reason = nullptr;
    recovering_ = false;
    return true;
}

void GroundPower::poll(GroundCommands& commands, uint32_t now, bool canSend) {
    const auto session = commands.spacecraftSession();
    if (session != spacecraftSession_) {
        const bool interrupted = busy();
        spacecraftSession_ = session;
        unsupported_ = false;
        recovering_ = interrupted;
        if (!interrupted) status_ = {};
        status_.confirmed = status_.ceiling = 0;
        finish(interrupted ? "unknown" : "discovering", interrupted ? "spacecraft_session_changed" : nullptr);
        nextRead_ = now;
    }

    if (stage_ != Stage::Idle) {
        CommandStatus outcome;
        const bool found = commands.status(id_, outcome, stationSession_);
        if (found && (outcome.phase == Phase::Queued || outcome.phase == Phase::Sent ||
                      outcome.phase == Phase::AwaitingAck)) return;
        const bool executed = found && outcome.phase == Phase::Executed;
        if (stage_ == Stage::Set && executed && canSend &&
            enqueue(commands, confirmTxPower, status_.requested, now, Stage::Confirm)) {
            status_.phase = "confirming";
            return;
        }
        if (stage_ == Stage::Confirm && executed) {
            status_.confirmed = outcome.actual;
            recovering_ = false;
            finish("applied");
            nextRead_ = now + readPeriodMs;
        } else if (stage_ == Stage::Read && executed && validPowerStatus(outcome.actual)) {
            status_.confirmed = powerStatusCurrent(outcome.actual);
            status_.ceiling = powerStatusCeiling(outcome.actual);
            const auto* phase = recovering_ ? "recovered" : status_.operation ? status_.phase : "idle";
            const auto* reason = recovering_ ? nullptr : status_.reason;
            recovering_ = false;
            finish(phase, reason);
            nextRead_ = now + readPeriodMs;
        } else if (stage_ == Stage::Read && found && outcome.phase == Phase::Rejected && !status_.ceiling) {
            unsupported_ = true;
            finish("unavailable", "spacecraft_power_unsupported");
        } else if (stage_ == Stage::Set && found && outcome.phase == Phase::Rejected) {
            status_.confirmed = validPowerDbm(outcome.actual) ? outcome.actual : 0;
            finish("rejected", "spacecraft_rejected");
            nextRead_ = now + readPeriodMs;
        } else if (stage_ == Stage::Set && found && outcome.ackReceived && outcome.phase == Phase::Error &&
                   outcome.failure == CommandFailure::None) {
            status_.confirmed = validPowerDbm(outcome.actual) ? outcome.actual : 0;
            finish("error", "configuration_failed");
            nextRead_ = now + recoveryReadMs;
        } else {
            status_.confirmed = 0;
            recovering_ = status_.operation != 0;
            const auto* reason = found && outcome.failure != CommandFailure::None
                ? commandFailureName(outcome.failure) : "power_unconfirmed";
            finish("unknown", reason);
            nextRead_ = now + recoveryReadMs;
        }
    }
    if (canSend && session && commands.freshTelemetry(now) && !unsupported_ &&
        commands.idle() && reached(now, nextRead_)) {
        if (enqueue(commands, getTxPower, 0, now, Stage::Read) && !status_.operation && !status_.confirmed) {
            status_.phase = "discovering";
        }
    }
}
}  // namespace mka
