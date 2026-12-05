#include "GroundCommands.h"

#include <algorithm>

namespace mka {
const char* commandPhaseName(Phase phase) {
    constexpr const char* names[]{"queued", "sent", "awaiting_ack", "executed", "rejected", "error", "timeout"};
    return names[unsigned(phase)];
}

const char* commandFailureName(CommandFailure failure) {
    constexpr const char* names[]{"", "radio_unavailable", "spacecraft_session_changed", "unknown_ack",
                                  "ack_timeout", "queue_timeout", "tx_failed"};
    return names[unsigned(failure)];
}
void GroundCommands::start(uint32_t session) {
    session_ = session;
    nextId_ = 1;
    revision_ = 0;
    head_ = count_ = retiredCount_ = retiredHead_ = 0;
    lastPowerRead_ = {};
    window_ = knownSession_ = waiting_ = false;
}

void GroundCommands::renew(uint32_t session) {
    window_ = false;
    while (count_) finish(Phase::Error, CommandFailure::SessionChanged);
    nextId_ = 1;
    session_ = session;
}

void GroundCommands::publish(const CommandStatus& status) {
    // Periodic register reads should not evict operator commands from the replay log.
    if (status.command.code == getTxPower) {
        lastPowerRead_ = status;
        return;
    }
    auto& event = events_[revision_ % retained];
    event = status;
    if (clock_) event.eventUptimeMs = clock_();
    ++revision_;
}

bool GroundCommands::enqueue(Command command, uint32_t now, CommandStatus& status) {
    if (!command.valid() || count_ == capacity || !nextId_) return false;
    auto& item = queue_[(head_ + count_) % capacity];
    item = {};
    item.status.id = nextId_++;
    item.status.stationSession = session_;
    item.status.command = command;
    item.queuedAt = now;
    ++count_;
    status = item.status;
    publish(status);
    return true;
}

void GroundCommands::finish(Phase phase, CommandFailure failure, const Packet* ack) {
    auto& status = queue_[head_].status;
    status.phase = phase;
    status.failure = failure;
    if (ack) {
        status.ackReceived = true;
        status.ackId = ack->id;
        status.actual = ack->ack.actual;
    }
    publish(status);
    head_ = (head_ + 1) % capacity;
    --count_;
    waiting_ = false;
}

uint32_t GroundCommands::ackDeadline() const {
    return lastSent_ + (queue_[head_].status.command.code == setTxPower ? timing::powerAckTimeout : timing::ackTimeout);
}

uint32_t GroundCommands::commandDeadline() const {
    const auto& item = queue_[head_];
    return item.queuedAt + (item.status.command.code == setTxPower ? timing::powerSetLifetime : timing::commandLifetime);
}

bool GroundCommands::receive(const Packet& packet, uint64_t uptimeMs) {
    const auto now = uint32_t(uptimeMs);
    if (packet.version != 2 || packet.spacecraft != spacecraft_) return false;
    if (packet.type == telemetryType) {
        if (!knownSession_ || packet.session != onboardSession_) {
            for (unsigned i = 0; i < retiredCount_; ++i) if (previousSessions_[i] == packet.session) return false;
            if (knownSession_) {
                previousSessions_[retiredHead_] = onboardSession_;
                retiredHead_ = (retiredHead_ + 1) % 4;
                if (retiredCount_ < 4) ++retiredCount_;
            }
            if (knownSession_ && count_ &&
                (queue_[head_].status.attempts || queue_[head_].status.command.isPower())) {
                finish(Phase::Error, CommandFailure::SessionChanged);
            }
        } else if (packet.id <= sampleId_ || packet.onboardMs < sampleUptime_) {
            return false;
        }
        knownSession_ = window_ = true;
        telemetryAt_ = now;
        onboardSession_ = packet.session;
        sampleId_ = packet.id;
        sampleUptime_ = packet.onboardMs;
        return false;
    }
    if (packet.type != ackType || !waiting_ || packet.session != onboardSession_ ||
        !reached(now, lastSent_) || reached(now, ackDeadline()) ||
        reached(now, commandDeadline())) return false;
    const auto& a = packet.ack;
    const auto& command = queue_[head_].status;
    if (a.commandSession != session_ || a.commandId != command.id || !(a.command == command.command)) return false;
    if (a.result == AckResult::Executed &&
        (a.command.code == getTxPower ? !validPowerStatus(a.actual) : a.actual != a.command.state)) return false;
    queue_[head_].status.ackUptimeMs = uptimeMs;
    switch (a.result) {
        case AckResult::Executed:
            finish(Phase::Executed, CommandFailure::None, &packet);
            return true;
        case AckResult::Rejected: finish(Phase::Rejected, CommandFailure::None, &packet); return true;
        case AckResult::Error: finish(Phase::Error, CommandFailure::None, &packet); return true;
        case AckResult::Unknown: finish(Phase::Error, CommandFailure::UnknownAck, &packet); return true;
    }
    return false;
}

bool GroundCommands::next(uint32_t now, uint32_t uptime, Frame& frame) {
    poll(now);
    if (!count_ || waiting_ || !window_) return false;
    if (!reached(now, telemetryAt_ + timing::groundTurnaround)) return false;
    const auto& item = queue_[head_];
    Packet packet{};
    packet.version = 2;
    packet.type = commandType;
    packet.spacecraft = spacecraft_;
    packet.session = session_;
    packet.id = item.status.id;
    packet.onboardMs = item.status.command.isPower() ? onboardSession_ : item.status.attempts ? item.uptime : uptime;
    packet.command = item.status.command;
    frame = encodeV2(packet);
    return true;
}

void GroundCommands::sent(uint64_t uptimeMs, uint32_t sourceMs) {
    auto& item = queue_[head_];
    auto& status = item.status;
    if (!status.attempts) item.uptime = sourceMs;
    status.sentUptimeMs = uptimeMs;
    status.phase = Phase::Sent;
    status.failure = CommandFailure::None;
    status.onboardSession = onboardSession_;
    ++status.attempts;
    publish(status);
    status.phase = Phase::AwaitingAck;
    publish(status);
    waiting_ = true;
    window_ = false;
    lastSent_ = uint32_t(uptimeMs);
}

void GroundCommands::poll(uint32_t now) {
    if (window_ && reached(now, telemetryAt_ + timing::lastCommandStart + 1)) window_ = false;
    if (waiting_ && reached(now, ackDeadline())) {
        auto& item = queue_[head_];
        if (item.status.attempts >= timing::maxAttempts || reached(now, commandDeadline())) {
            finish(Phase::Timeout, CommandFailure::AckTimeout);
        } else {
            waiting_ = false;
            item.status.phase = Phase::Queued;
            item.status.failure = CommandFailure::AckTimeout;
            publish(item.status);
        }
    }
    while (count_ && reached(now, commandDeadline())) {
        finish(Phase::Timeout, queue_[head_].status.attempts ? CommandFailure::AckTimeout : CommandFailure::QueueTimeout);
    }
}

void GroundCommands::cancel(CommandFailure firstFailure) {
    window_ = false;
    if (count_) finish(Phase::Error, firstFailure);
    while (count_) finish(Phase::Error, CommandFailure::Module);
}

bool GroundCommands::status(uint32_t id, CommandStatus& out, uint32_t session) const {
    for (unsigned i = 0; i < count_; ++i) {
        const auto& status = queue_[(head_ + i) % capacity].status;
        if (status.id == id && (!session || status.stationSession == session)) { out = status; return true; }
    }
    if (lastPowerRead_.id && lastPowerRead_.id == id && (!session || lastPowerRead_.stationSession == session)) {
        out = lastPowerRead_;
        return true;
    }
    const auto available = std::min(revision_, uint32_t(retained));
    for (uint32_t i = 0; i < available; ++i) {
        const auto& status = events_[(revision_ - 1 - i) % retained];
        if (status.id == id && (!session || status.stationSession == session)) { out = status; return true; }
    }
    return false;
}

bool GroundCommands::eventAfter(uint32_t& cursor, CommandStatus& out) const {
    if (cursor >= revision_) return false;
    if (revision_ - cursor > retained) cursor = revision_ - retained;
    out = events_[cursor++ % retained];
    return true;
}
}  // namespace mka
