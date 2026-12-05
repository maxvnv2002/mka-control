#pragma once

#include <Arduino.h>
#include <atomic>

#include "E220Profile.h"

namespace mka {
struct RadioPins {
    int rx, tx, aux, m0, m1;
};

class E220 {
public:
    enum class State : uint8_t { Idle, EnterConfig, Read, Write, Verify, EnterNormal, Ready, Sending, Fault };
    enum class Error : uint8_t { None, Uart, AuxTimeout, ReplyTimeout, Reply, Profile, Verify, TxTimeout };

    E220(HardwareSerial& uart, RadioPins pins, uint8_t channel, uint8_t qualifiedPowers, bool packetRssi = false)
        : uart_(uart), pins_(pins), channel_(channel), qualifiedPowers_(qualifiedPowers), packetRssi_(packetRssi) {}

    void begin(uint32_t now);
    void poll(uint32_t now);
    bool configurePower(Power power, uint32_t now);  // Disarms TX before touching registers.
    bool powerAllowed(Power power) const {
        return unsigned(power) <= 3 && (qualifiedPowers_ & (1u << unsigned(power)));
    }
    bool arm();
    void disarm() { armed_ = false; }
    bool armed() const { return armed_; }
    bool ready() const { return state_ == State::Ready; }
    bool receiving() const { return ready() || state_ == State::Sending; }
    bool aux() const { return digitalRead(pins_.aux) == HIGH; }
    bool send(const uint8_t* bytes, size_t size, uint32_t now, uint32_t guardMs);
    State state() const { return state_; }
    Error error() const { return error_; }
    const char* errorName() const;
    const E220Profile& profile() const { return observed_; }
    bool verified() const { return verified_; }
    uint32_t uartErrors() const { return uartErrors_.load(); }

private:
    void enterConfig(uint32_t now);
    void fail(Error reason);
    void mode(bool configuration);
    void request(State state, uint32_t now);
    void writeNextSetting(uint32_t now);
    void receiveReply(uint32_t now);
    void advance(uint32_t now);
    bool settled(uint32_t now);
    bool observeUartErrors();

    HardwareSerial& uart_;
    RadioPins pins_;
    uint8_t channel_, qualifiedPowers_;
    bool packetRssi_;
    bool persistBaseline_ = true;
    State state_ = State::Idle;
    Error error_ = Error::None;
    Power desiredPower_ = Power::Dbm21;
    E220Profile observed_{}, expected_{};
    uint8_t response_[9]{};
    uint8_t received_ = 0, writeRegister_ = 3;
    uint32_t started_ = 0, highSince_ = 0, guard_ = 0, seenUartErrors_ = 0;
    bool high_ = false, switched_ = false, armed_ = false, verified_ = false;
    bool sawTxBusy_ = false, idleBusy_ = false;
    uint32_t idleBusySince_ = 0;
    std::atomic<uint32_t> uartErrors_{0};
};
}  // namespace mka
