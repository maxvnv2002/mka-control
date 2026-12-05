#include "OnboardLink.h"

namespace mka {
void OnboardLink::startSession(uint32_t session, uint32_t now) {
    session_ = session;
    nextId_ = 0;
    resetWindow(now);
}

void OnboardLink::resetWindow(uint32_t now) {
    nextTelemetry_ = now;
    window_ = pending_ = false;
}

bool OnboardLink::telemetryDue(uint32_t now) const {
    return !window_ && !pending_ && !powerChangeActive() && reached(now, nextTelemetry_);
}

Packet OnboardLink::message(uint8_t type, uint32_t uptime) const {
    Packet packet{};
    packet.version = 2;
    packet.type = type;
    packet.spacecraft = spacecraft_;
    packet.session = session_;
    packet.id = nextId_;
    packet.onboardMs = uptime;
    return packet;
}

Packet OnboardLink::telemetry(const TelemetryV2& data, uint32_t uptime) const {
    auto packet = message(telemetryType, uptime);
    packet.telemetry = data;
    const uint16_t outputs = 1u << TelemetryV2::Transistors;
    if (virtualOutputs_) {
        packet.telemetry.valid |= outputs;
        packet.telemetry.transistors = transistors_;
    } else {
        packet.telemetry.valid &= ~outputs;
        packet.telemetry.transistors = 0;
    }
    return packet;
}

void OnboardLink::telemetrySent(uint32_t now) {
    ++nextId_;
    window_ = true;
    lastTelemetry_ = now;
    nextTelemetry_ = now + timing::period;
}

void OnboardLink::remember(const Ack& ack) {
    journal_[journalHead_].used = true;
    journal_[journalHead_].ack = ack;
    journalHead_ = (journalHead_ + 1) % journalSize;
}

Ack OnboardLink::apply(const Packet& packet, uint32_t now) {
    const auto& command = packet.command;
    Ack reply{packet.session, packet.id, command, 0, AckResult::Rejected};
    if (command.isPower() && packet.onboardMs != session_) {
        reply.actual = provisional_ ? 0 : currentPower_;
        return reply;
    }
    const bool knownChannel = command.channel >= 1 && command.channel <= 3;
    const uint8_t mask = knownChannel ? 1u << (command.channel - 1) : 0;
    if (mask) reply.actual = bool(transistors_ & mask);
    for (const auto& entry : journal_) {
        if (!entry.used || entry.ack.commandSession != packet.session || entry.ack.commandId != packet.id) continue;
        ++duplicates_;
        return command == entry.ack.command ? entry.ack : reply;
    }
    if (command.isPower()) {
        reply.actual = provisional_ ? 0 : currentPower_;
        if (powerCeiling_ && command.valid() && currentPower_) {
            if (command.code == getTxPower) {
                if (!provisional_) {
                    reply.result = AckResult::Executed;
                    reply.actual = encodePowerStatus(currentPower_, powerCeiling_);
                } else {
                    reply.result = AckResult::Unknown;
                }
            } else if (packet.session > lastPowerSession_ ||
                       (packet.session == lastPowerSession_ && packet.id > lastPowerId_)) {
                lastPowerSession_ = packet.session;
                lastPowerId_ = packet.id;
                if (command.code == setTxPower && !provisional_ && command.state <= powerCeiling_) {
                    previousPower_ = currentPower_;
                    powerRequest_ = command.state;
                    return reply;  // Save the final ACK only after the hardware readback.
                }
                if (command.code == confirmTxPower && provisional_ && !reached(now, powerLeaseUntil_) &&
                    packet.session == provisionalCommand_.commandSession &&
                    command.state == currentPower_ && command.state == provisionalCommand_.command.state) {
                    provisional_ = false;
                    reply.actual = currentPower_;
                    reply.result = AckResult::Executed;
                }
            }
        }
    } else if (virtualOutputs_ && command.valid()) {
        transistors_ = command.state ? transistors_ | mask : transistors_ & ~mask;
        reply.actual = command.state;
        reply.result = AckResult::Executed;
        ++applied_;
    }
    remember(reply);
    return reply;
}

bool OnboardLink::receive(const Packet& command, uint32_t now) {
    if (command.version != 2 || command.type != commandType || command.spacecraft != spacecraft_ ||
        now - lastTelemetry_ < timing::telemetryGuard ||
        now - lastTelemetry_ >= timing::onboardCommandEnd || !window_ || powerChangeActive()) return false;
    window_ = false;
    pendingAck_ = apply(command, now);
    pending_ = true;
    lastCommand_ = now;
    return true;
}

bool OnboardLink::ackDue(uint32_t now) const {
    return pending_ && !powerChangeActive() && now - lastCommand_ >= timing::ackTurnaround &&
        now - lastCommand_ < timing::ackStartBudget;
}

Packet OnboardLink::ack(uint32_t uptime) const {
    auto packet = message(ackType, uptime);
    packet.ack = pendingAck_;
    return packet;
}

void OnboardLink::ackSent() {
    ++nextId_;
    pending_ = false;
}

void OnboardLink::poll(uint32_t now) {
    if (window_ && now - lastTelemetry_ >= timing::onboardCommandEnd) window_ = false;
    if (pending_ && !powerChangeActive() && now - lastCommand_ >= timing::ackStartBudget) {
        pending_ = false;
        ++missedAcks_;
    }
}

void OnboardLink::cancelPower(uint32_t now, bool restoreBaseline) {
    if (powerRequest_) {
        powerRequest_ = 0;
        pending_ = false;
        pendingAck_.result = AckResult::Error;
        pendingAck_.actual = 0;
        remember(pendingAck_);
    }
    if (provisional_) powerLeaseUntil_ = now;
    if (changingPower_ && applyingPowerCommand_) powerCancelled_ = true;
    if (restoreBaseline) previousPower_ = 21;
}

uint8_t OnboardLink::takePowerChange(uint32_t now) {
    if (changingPower_) return 0;
    if (powerRequest_) {
        const auto target = powerRequest_;
        powerRequest_ = 0;
        changingPower_ = applyingPowerCommand_ = true;
        powerCancelled_ = false;
        return target;
    }
    // Let an ACK already queued on the current setting finish before rolling back.
    if (!pending_ && provisional_ && reached(now, powerLeaseUntil_)) {
        provisional_ = false;
        window_ = false;
        changingPower_ = true;
        applyingPowerCommand_ = false;
        // A retry after rollback must never receive the earlier provisional success.
        for (auto& entry : journal_) {
            if (entry.used && entry.ack.commandSession == provisionalCommand_.commandSession &&
                entry.ack.commandId == provisionalCommand_.commandId) {
                entry.ack.result = AckResult::Error;
                entry.ack.actual = 0;
            }
        }
        return previousPower_;
    }
    return 0;
}

void OnboardLink::finishPowerChange(bool applied, uint8_t actualDbm, uint32_t now) {
    if (!changingPower_) return;
    changingPower_ = false;
    currentPower_ = actualDbm;
    if (!applyingPowerCommand_) return;
    const bool success = applied && actualDbm == pendingAck_.command.state;
    pendingAck_.result = success && !powerCancelled_ ? AckResult::Executed : AckResult::Error;
    pendingAck_.actual = powerCancelled_ ? 0 : actualDbm;
    remember(pendingAck_);
    if (success) {
        provisional_ = true;
        provisionalCommand_ = pendingAck_;
        powerLeaseUntil_ = powerCancelled_ ? now : now + timing::powerConfirmLease;
        if (powerCancelled_) pending_ = false;
    }
    lastCommand_ = now;
}
}  // namespace mka
