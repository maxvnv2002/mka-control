#ifdef ARDUINO
#include "E220.h"
#include "LinkTiming.h"

#include <cstring>

namespace mka {
namespace {
constexpr uint32_t auxTimeoutMs = 1500;
constexpr uint32_t replyTimeoutMs = 350;
constexpr uint32_t auxSettleMs = 5;
constexpr uint32_t modeSettleMs = 30;
constexpr uint32_t uartBaud = 9600;
}  // namespace

void E220::begin(uint32_t now) {
    desiredPower_ = Power::Dbm21;
    persistBaseline_ = true;
    pinMode(pins_.aux, INPUT);
    digitalWrite(pins_.m1, HIGH);
    digitalWrite(pins_.m0, HIGH);
    pinMode(pins_.m1, OUTPUT);
    pinMode(pins_.m0, OUTPUT);
    mode(true);
    uart_.setRxBufferSize(2048);
    uart_.begin(uartBaud, SERIAL_8N1, pins_.rx, pins_.tx);
    if (!uart_) {
        fail(Error::Uart);
        return;
    }
    uart_.onReceiveError([this](hardwareSerial_error_t) { ++uartErrors_; });
    enterConfig(now);
    switched_ = true;
}

void E220::mode(bool configuration) {
    digitalWrite(pins_.m1, configuration ? HIGH : LOW);
    digitalWrite(pins_.m0, configuration ? HIGH : LOW);
}

void E220::enterConfig(uint32_t now) {
    armed_ = verified_ = false;
    high_ = switched_ = false;
    state_ = State::EnterConfig;
    started_ = now;
}

bool E220::configurePower(Power power, uint32_t now) {
    if ((!ready() && state_ != State::Fault) || !uart_ || !powerAllowed(power)) return false;
    if (state_ == State::Fault && power != Power::Dbm21) return false;
    seenUartErrors_ = uartErrors_.load();
    desiredPower_ = power;
    persistBaseline_ = false;
    error_ = Error::None;
    enterConfig(now);
    return true;
}

bool E220::arm() {
    armed_ = ready() && verified_ && powerAllowed(observed_.power());
    return armed_;
}

void E220::fail(Error reason) {
    armed_ = verified_ = false;
    state_ = State::Fault;
    error_ = reason;
}

const char* E220::errorName() const {
    switch (error_) {
        case Error::None: return "none";
        case Error::Uart: return "uart";
        case Error::AuxTimeout: return "aux_timeout";
        case Error::ReplyTimeout: return "register_reply_timeout";
        case Error::Reply: return "invalid_register_reply";
        case Error::Profile: return "incompatible_radio_profile";
        case Error::Verify: return "register_verify_failed";
        case Error::TxTimeout: return "tx_aux_timeout";
    }
    return "unknown";
}

bool E220::settled(uint32_t now) {
    if (!aux()) {
        high_ = false;
        return false;
    }
    if (!high_) {
        high_ = true;
        highSince_ = now;
    }
    return now - highSince_ >= auxSettleMs;
}

void E220::request(State state, uint32_t now) {
    const bool write = state == State::Write;
    const uint8_t readCommand[]{0xc1, 0, sizeof(observed_.registers)};
    const uint8_t opcode = writeRegister_ == 3 && persistBaseline_ ? 0xc0 : 0xc2;
    const uint8_t writeCommand[]{opcode, writeRegister_, 1, expected_.registers[writeRegister_]};
    const size_t size = write ? sizeof(writeCommand) : sizeof(readCommand);
    if (uart_.write(write ? writeCommand : readCommand, size) != size) {
        fail(Error::Uart);
        return;
    }
    state_ = state;
    started_ = now;
    received_ = 0;
    high_ = false;
}

void E220::writeNextSetting(uint32_t now) {
    constexpr uint8_t settings[]{3, 5};
    for (const uint8_t address : settings) {
        if (observed_.registers[address] != expected_.registers[address]) {
            writeRegister_ = address;
            request(State::Write, now);
            return;
        }
    }
    request(State::Verify, now);
}

void E220::advance(uint32_t now) {
    state_ = State::EnterNormal;
    mode(false);
    started_ = now;
    high_ = false;
}

void E220::receiveReply(uint32_t now) {
    const bool write = state_ == State::Write;
    const uint8_t length = write ? 1 : sizeof(observed_.registers);
    while (received_ < 3 + length) {
        const int byte = uart_.read();
        if (byte < 0) break;
        response_[received_++] = byte;
        if ((received_ == 1 && byte != 0xc1) ||
            (received_ == 2 && byte != (write ? writeRegister_ : 0)) ||
            (received_ == 3 && byte != length)) {
            fail(Error::Reply);
            return;
        }
    }
    if (received_ != 3 + length || !settled(now)) {
        if (now - started_ >= replyTimeoutMs) fail(Error::ReplyTimeout);
        return;
    }
    if (uart_.available()) {
        fail(Error::Reply);
        return;
    }
    if (write) {
        if (response_[3] != expected_.registers[writeRegister_]) {
            fail(Error::Reply);
        } else {
            observed_.registers[writeRegister_] = response_[3];
            writeNextSetting(now);
        }
        return;
    }
    memcpy(observed_.registers, response_ + 3, length);
    if (state_ == State::Verify) {
        if (memcmp(observed_.registers, expected_.registers, length) != 0) fail(Error::Verify);
        else advance(now);
        return;
    }
    if (!observed_.matchesBench(channel_)) {
        fail(Error::Profile);
        return;
    }
    expected_ = observed_.forBench(desiredPower_, packetRssi_);
    writeNextSetting(now);
}

bool E220::observeUartErrors() {
    const auto errors = uartErrors_.load();
    if (errors == seenUartErrors_) return false;
    seenUartErrors_ = errors;
    fail(Error::Uart);
    return true;
}

void E220::poll(uint32_t now) {
    if (state_ == State::Idle || state_ == State::Fault || observeUartErrors()) return;
    switch (state_) {
        case State::EnterConfig:
            if (settled(now)) {
                if (!switched_) {
                    mode(true);
                    high_ = false;
                    switched_ = true;
                    started_ = now;
                } else if (now - started_ >= modeSettleMs) {
                    for (size_t i = 0; i < 2048 && uart_.read() >= 0; ++i) {}
                    request(State::Read, now);
                }
            }
            if (state_ == State::EnterConfig && now - started_ >= auxTimeoutMs) fail(Error::AuxTimeout);
            break;
        case State::Read:
        case State::Write:
        case State::Verify:
            receiveReply(now);
            break;
        case State::EnterNormal:
            if (settled(now) && now - started_ >= modeSettleMs) {
                verified_ = true;
                state_ = State::Ready;
                idleBusy_ = false;
            } else if (now - started_ >= auxTimeoutMs) fail(Error::AuxTimeout);
            break;
        case State::Ready:
            settled(now);
            if (high_) {
                idleBusy_ = false;
            } else if (!idleBusy_) {
                idleBusy_ = true;
                idleBusySince_ = now;
            } else if (now - idleBusySince_ >= auxTimeoutMs) {
                fail(Error::AuxTimeout);
            }
            break;
        case State::Sending:
            if (!aux()) sawTxBusy_ = true;
            if (settled(now) && sawTxBusy_ && now - started_ >= guard_) {
                state_ = State::Ready;
                idleBusy_ = false;
            } else if (now - started_ >= timing::txTimeout) fail(Error::TxTimeout);
            break;
        default: break;
    }
}

bool E220::send(const uint8_t* bytes, size_t size, uint32_t now, uint32_t guardMs) {
    if (!armed_ || !ready() || !settled(now) || size == 0 || size > 66 ||
        uart_.availableForWrite() < int(size)) return false;
    if (uart_.write(bytes, size) != size) {
        fail(Error::Uart);
        return false;
    }
    started_ = now;
    guard_ = guardMs;
    high_ = sawTxBusy_ = false;
    state_ = State::Sending;
    return true;
}
}  // namespace mka
#endif
