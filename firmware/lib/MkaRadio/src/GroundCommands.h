#pragma once

#include "LinkTiming.h"
#include "PacketDecoder.h"

namespace mka {
enum class Phase : uint8_t { Queued, Sent, AwaitingAck, Executed, Rejected, Error, Timeout };
enum class CommandFailure : uint8_t { None, Module, SessionChanged, UnknownAck, AckTimeout, QueueTimeout, TxFailed };

const char* commandPhaseName(Phase phase);
const char* commandFailureName(CommandFailure failure);

struct CommandStatus {
    uint32_t id = 0, stationSession = 0, onboardSession = 0;
    uint32_t ackId = 0;
    uint64_t sentUptimeMs = 0, ackUptimeMs = 0, eventUptimeMs = 0;
    Command command{};
    Phase phase = Phase::Queued;
    CommandFailure failure = CommandFailure::None;
    uint8_t actual = 0, attempts = 0;
    bool ackReceived = false;
};

class GroundCommands {
public:
    static constexpr unsigned capacity = 8;
    static constexpr unsigned retained = 32;

    using Clock = uint64_t (*)();
    explicit GroundCommands(uint8_t spacecraft, Clock clock = nullptr) : spacecraft_(spacecraft), clock_(clock) {}
    void start(uint32_t session);
    void renew(uint32_t session);
    bool enqueue(Command command, uint32_t now, CommandStatus& status);
    bool receive(const Packet& packet, uint64_t uptimeMs);  // True when a matching ACK completes a command.
    bool next(uint32_t now, uint32_t uptime, Frame& frame);
    void sent(uint64_t uptimeMs, uint32_t sourceMs);
    void poll(uint32_t now);
    void cancel(CommandFailure firstFailure = CommandFailure::Module);
    bool status(uint32_t id, CommandStatus& out, uint32_t session = 0) const;
    bool eventAfter(uint32_t& cursor, CommandStatus& out) const;
    bool idle() const { return count_ == 0; }
    uint32_t spacecraftSession() const { return knownSession_ ? onboardSession_ : 0; }
    bool freshTelemetry(uint32_t now) const { return knownSession_ && now - telemetryAt_ <= 2 * timing::period; }

private:
    struct Item {
        CommandStatus status;
        uint32_t queuedAt = 0, uptime = 0;
    };
    void publish(const CommandStatus& status);
    void finish(Phase phase, CommandFailure failure = CommandFailure::None, const Packet* ack = nullptr);
    uint32_t ackDeadline() const;
    uint32_t commandDeadline() const;

    uint8_t spacecraft_;
    Clock clock_;
    uint32_t session_ = 0, nextId_ = 1, revision_ = 0;
    uint32_t telemetryAt_ = 0, onboardSession_ = 0, sampleId_ = 0, sampleUptime_ = 0;
    uint32_t lastSent_ = 0;
    bool window_ = false, knownSession_ = false, waiting_ = false;
    uint32_t previousSessions_[4]{};
    uint8_t retiredCount_ = 0, retiredHead_ = 0;
    Item queue_[capacity]{};
    uint8_t head_ = 0, count_ = 0;
    CommandStatus lastPowerRead_{};
    CommandStatus events_[retained]{};
};
}  // namespace mka
