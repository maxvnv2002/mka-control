#pragma once

#include <Arduino.h>
#include <atomic>

#include <E220.h>
#include <BootArm.h>
#include <GroundCommands.h>
#include <GroundPower.h>
#include <PowerChange.h>

#include "config.h"

namespace mka {
uint64_t uptimeMs();

struct RadioStatus {
    DecoderStats decoder;
    uint32_t bytes = 0;
    uint32_t uartOverruns = 0;
    uint32_t uartErrors = 0;
    uint8_t e220State = 0;
    uint8_t e220Error = 0;
    const char* e220ErrorName = "none";
    const char* txStartupResult = config::autoArmOnBoot ? "pending" : "manual";
    const char* txStartupReason = nullptr;
    uint8_t powerDbm = 0;
    uint8_t channel = 0;
    uint8_t packetBytes = 0;
    uint32_t commandsSent = 0;
    uint32_t acksReceived = 0;
    uint64_t lastAckUptimeMs = 0;
    uint32_t commandSession = 0;
    bool armed = false;
    bool initialized = false;
    bool auxHigh = false;
    bool packetRssiEnabled = false;
    TxPowerStatus stationPower, spacecraftPower;
};

class E220Receiver {
public:
    E220Receiver(PacketDecoder::Callback callback, void* context)
        : decoder_(receive, this, config::packetRssi), telemetry_(callback), context_(context) {}
    void begin(uint32_t injectionSession);
    void poll();
    RadioStatus status() const;
    bool flushConsoleReply();
    bool takeConsoleStatusRequest();
    enum class Enqueue { Accepted, Disabled, Full };
    enum class PowerRequest { Accepted, Unavailable, Busy, Limit };
    Enqueue enqueue(Command command, CommandStatus& status);
    bool commandStatus(uint32_t id, uint32_t session, CommandStatus& out) const;
    bool commandEvent(uint32_t& cursor, CommandStatus& out) const;
    PowerRequest requestPower(bool remote, uint8_t dbm, uint32_t& operation);

private:
    static void receive(void* context, const Frame& frame, const Packet& packet);
    void receive(const Frame& frame, const Packet& packet);
    void console(uint32_t now);
    void pollCommands();

    HardwareSerial uart_{2};
    E220 e220_{uart_, {config::uartRx, config::uartTx, config::radioAux, config::radioM0, config::radioM1},
               config::radioChannel, allowedTxPowers, config::packetRssi};
    PowerChange<E220> localPower_{e220_};
    GroundPower remotePower_;
    TxPowerStatus localPowerStatus_;
    uint32_t nextPowerOperation_ = 1;
    uint8_t localPowerPending_ = 0;
    bool localPowerStarted_ = false, powerConfigurationAvailable_ = false;
    BootArm bootArm_{config::autoArmOnBoot};
    GroundCommands commands_{config::spacecraft, uptimeMs};
    mutable portMUX_TYPE commandLock_ = portMUX_INITIALIZER_UNLOCKED;
    PacketDecoder decoder_;
    PacketDecoder::Callback telemetry_;
    void* context_;
    uint64_t sessionStart_ = 0, lastAckUptime_ = 0;
    uint32_t stationSession_ = 0, sent_ = 0, acks_ = 0;
    bool accepting_ = false;
    bool consoleStatusRequested_ = false;
    const char* consoleReply_ = nullptr;
    bool disarmReplyPending_ = false;
    std::atomic<uint32_t> overruns_{0};
    std::atomic<uint32_t> lineErrors_{0};
    mutable portMUX_TYPE statusLock_ = portMUX_INITIALIZER_UNLOCKED;
    RadioStatus status_;
    uint32_t seenOverruns_ = 0;
    uint32_t seenLineErrors_ = 0;
    uint32_t lastByteMs_ = 0;
    uint32_t totalBytes_ = 0;
    uint32_t injectionSession_ = 7;
    uint32_t samples_ = 0;
    uint32_t nextSampleMs_ = 0;
    bool initialized_ = false;
};
}  // namespace mka
