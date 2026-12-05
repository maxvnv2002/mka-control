#pragma once

#include <PacketDecoder.h>

namespace mka {
enum class OrderResult { Accepted, Duplicate, OutOfOrder, RetiredSession };

// A different session ID starts a new stream unless it is still in station history.
class SessionOrder {
public:
    OrderResult check(const Packet& packet, bool knownSession, bool knownPacket) const {
        if (!hasLatest_) return OrderResult::Accepted;
        if (packet.session != session_) {
            return knownSession ? OrderResult::RetiredSession : OrderResult::Accepted;
        }
        if (packet.id == id_ || knownPacket) return OrderResult::Duplicate;
        if (packet.id < id_ || packet.onboardMs < onboardMs_) return OrderResult::OutOfOrder;
        return OrderResult::Accepted;
    }

    void accept(const Packet& packet) {
        hasLatest_ = true;
        session_ = packet.session;
        id_ = packet.id;
        onboardMs_ = packet.onboardMs;
    }

    bool hasLatest() const { return hasLatest_; }
    uint32_t session() const { return session_; }
    uint32_t id() const { return id_; }

private:
    bool hasLatest_ = false;
    uint32_t session_ = 0;
    uint32_t id_ = 0;
    uint32_t onboardMs_ = 0;
};
}  // namespace mka
