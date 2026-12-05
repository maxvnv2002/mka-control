#pragma once

#include "LinkTiming.h"
#include "PacketDecoder.h"

namespace mka {
class OnboardLink {
public:
    explicit OnboardLink(uint8_t spacecraft, bool virtualOutputs = true, uint8_t powerCeiling = 0)
        : spacecraft_(spacecraft), virtualOutputs_(virtualOutputs), powerCeiling_(powerCeiling) {}
    void startSession(uint32_t session, uint32_t now);
    void resetWindow(uint32_t now);
    bool telemetryDue(uint32_t now) const;
    Packet telemetry(const TelemetryV2& data, uint32_t uptime) const;
    void telemetrySent(uint32_t now);
    bool receive(const Packet& command, uint32_t now);
    bool ackDue(uint32_t now) const;
    Packet ack(uint32_t uptime) const;
    void ackSent();
    void cancelAck() { pending_ = false; }
    uint8_t transistors() const { return transistors_; }
    uint32_t applied() const { return applied_; }
    uint32_t duplicates() const { return duplicates_; }
    uint32_t missedAcks() const { return missedAcks_; }
    void poll(uint32_t now);
    void observePower(uint8_t dbm) { currentPower_ = dbm; }
    void cancelPower(uint32_t now, bool restoreBaseline = false);
    uint8_t takePowerChange(uint32_t now);
    bool powerChangeActive() const { return changingPower_ || powerRequest_; }
    void finishPowerChange(bool applied, uint8_t actualDbm, uint32_t now);

private:
    struct Entry {
        bool used = false;
        Ack ack{};
    };
    Ack apply(const Packet& command, uint32_t now);
    void remember(const Ack& ack);
    Packet message(uint8_t type, uint32_t uptime) const;

    uint8_t spacecraft_, transistors_ = 0;
    bool virtualOutputs_;
    const uint8_t powerCeiling_;
    uint8_t currentPower_ = 0, powerRequest_ = 0, previousPower_ = 0;
    bool changingPower_ = false, applyingPowerCommand_ = false, provisional_ = false, powerCancelled_ = false;
    uint32_t powerLeaseUntil_ = 0, lastPowerSession_ = 0, lastPowerId_ = 0;
    Ack provisionalCommand_{};
    uint32_t session_ = 0, nextId_ = 0, nextTelemetry_ = 0, lastTelemetry_ = 0, lastCommand_ = 0;
    uint32_t applied_ = 0, duplicates_ = 0, missedAcks_ = 0;
    bool window_ = false, pending_ = false;
    Ack pendingAck_{};
    static constexpr unsigned journalSize = 16;
    Entry journal_[journalSize]{};
    unsigned journalHead_ = 0;
};
}  // namespace mka
