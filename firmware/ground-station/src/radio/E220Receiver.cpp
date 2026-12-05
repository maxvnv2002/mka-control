#include "E220Receiver.h"

#include <esp_timer.h>
#include <cstring>
#include <ConsoleInput.h>
#include <SessionCounter.h>

#include "config.h"

namespace mka {
namespace {
// A UART byte at 9600 baud takes about 1 ms. Allow a short gap to resolve an optional trailer.
constexpr uint32_t rssiTrailerIdleMs = 12;
}

void E220Receiver::begin(uint32_t injectionSession) {
    injectionSession_ = injectionSession;
    if (config::injection) return;
    if (config::transceiver) {
        stationSession_ = allocateSession();
        commands_.start(stationSession_);
        sessionStart_ = esp_timer_get_time() / 1000;
        e220_.begin(millis());
        initialized_ = bool(uart_);
        return;
    }

    pinMode(config::radioAux, INPUT);
    uart_.setRxBufferSize(config::uartRxBytes);
    // TX stays at UART idle. Only this receiver owns the UART and never writes to it.
    uart_.begin(config::uartBaud, SERIAL_8N1, config::uartRx, config::uartTx);
    initialized_ = bool(uart_);
    if (initialized_) {
        uart_.onReceiveError([this](hardwareSerial_error_t error) {
            if (error == UART_BUFFER_FULL_ERROR || error == UART_FIFO_OVF_ERROR) {
                ++overruns_;
            } else {
                ++lineErrors_;
            }
        });
    }
}

void E220Receiver::poll() {
    const auto now = millis();
    if (config::transceiver) {
        const auto previousState = e220_.state();
        e220_.poll(now);
        console(now);
        const auto previousResult = bootArm_.result();
        bootArm_.poll(e220_, stationSession_);
        const bool reachedReady = e220_.ready() && previousState != E220::State::Ready &&
                                  previousState != E220::State::Sending;
        const bool reachedFault = e220_.state() == E220::State::Fault && previousState != E220::State::Fault;
        if (previousResult != bootArm_.result() || reachedReady || reachedFault) {
            consoleStatusRequested_ = true;
        }
    }
    const auto overruns = overruns_.load();
    const auto errors = config::transceiver ? e220_.uartErrors() : lineErrors_.load();
    if (overruns != seenOverruns_ || errors != seenLineErrors_) {
        decoder_.discontinuity();
        seenOverruns_ = overruns;
        seenLineErrors_ = errors;
    }

    if (config::injection) {
        if (!samples_ || int32_t(now - nextSampleMs_) >= 0) {
            if (samples_ > (UINT32_MAX - 210000) / config::sampleIntervalMs) {
                ++injectionSession_;
                samples_ = 0;
            }
            Frame frame = referenceFrame();
            putU32(frame.bytes + 5, injectionSession_);
            putU32(frame.bytes + 9, 42 + samples_);
            putU32(frame.bytes + 13, 210000 + samples_ * config::sampleIntervalMs);
            seal(frame);
            decoder_.push(frame.bytes, 11);
            decoder_.push(frame.bytes + 11, frame.size - 11);
            ++samples_;
            nextSampleMs_ = now + config::sampleIntervalMs;
        }
    } else if (initialized_ && (!config::transceiver || e220_.receiving())) {
        uint8_t chunk[256];
        size_t count = 0;
        if (now - lastByteMs_ >= (config::transceiver ? timing::uartIdle : config::frameIdleMs)) decoder_.expire();
        while (count < sizeof(chunk)) {
            const int byte = uart_.read();
            if (byte < 0) break;
            chunk[count++] = byte;
        }
        if (count) {
            totalBytes_ += count;
            lastByteMs_ = now;
            if (overruns == overruns_.load() && errors == (config::transceiver ? e220_.uartErrors() : lineErrors_.load())) {
                decoder_.push(chunk, count);
            } else {
                decoder_.discontinuity();
            }
        } else if (config::packetRssi && now - lastByteMs_ >= rssiTrailerIdleMs) {
            if (errors == e220_.uartErrors()) decoder_.finishRssiTrailer();
            else decoder_.discontinuity();
        }
    }

    if (config::transceiver) pollCommands();
    RadioStatus status;
    status.decoder = decoder_.stats();
    status.bytes = totalBytes_;
    status.uartOverruns = overruns;
    status.uartErrors = errors;
    status.initialized = initialized_;
    status.auxHigh = initialized_ && digitalRead(config::radioAux) == HIGH;
    if (config::transceiver) {
        status.e220State = uint8_t(e220_.state());
        status.e220Error = uint8_t(e220_.error());
        status.e220ErrorName = e220_.errorName();
        status.txStartupResult = bootArm_.resultName();
        status.txStartupReason = bootArm_.reason();
        status.armed = e220_.armed();
        status.commandsSent = sent_;
        status.acksReceived = acks_;
        status.lastAckUptimeMs = lastAckUptime_;
        status.commandSession = stationSession_;
        if (e220_.verified()) {
            status.powerDbm = dbm(e220_.profile().power());
            status.channel = e220_.profile().registers[4];
            status.packetBytes = e220_.profile().packetBytes();
            status.packetRssiEnabled = e220_.profile().packetRssi();
        }
        portENTER_CRITICAL(&commandLock_);
        status.stationPower = localPowerStatus_;
        status.stationPower.ceiling = maxTxPowerDbm;
        status.stationPower.confirmed = status.powerDbm;
        status.spacecraftPower = remotePower_.status();
        portEXIT_CRITICAL(&commandLock_);
    }
    portENTER_CRITICAL(&statusLock_);
    status_ = status;
    portEXIT_CRITICAL(&statusLock_);
}

void E220Receiver::receive(void* context, const Frame& frame, const Packet& packet) {
    static_cast<E220Receiver*>(context)->receive(frame, packet);
}

void E220Receiver::receive(const Frame& frame, const Packet& packet) {
    if (config::transceiver && e220_.armed()) {
        portENTER_CRITICAL(&commandLock_);
        const auto uptime = uint64_t(esp_timer_get_time() / 1000);
        if (commands_.receive(packet, uptime)) {
            ++acks_;
            lastAckUptime_ = uptime;
        }
        portEXIT_CRITICAL(&commandLock_);
    }
    if (packet.isTelemetry()) telemetry_(context_, frame, packet);
}

void E220Receiver::console(uint32_t now) {
    static ConsoleInput input;
    for (unsigned i = 0; i < 32 && Serial.available(); ++i) {
        switch (input.push(Serial.read())) {
            case ConsoleCommand::Arm:
                if (e220_.armed()) {
                    consoleReply_ = "Radio TX already enabled\n";
                } else if (!stationSession_) {
                    consoleReply_ = "Cannot arm: radio session unavailable\n";
                } else if (e220_.profile().power() != Power::Dbm21 || !e220_.arm()) {
                    consoleReply_ = "Cannot arm: E220 is not ready at 21 dBm\n";
                } else {
                    consoleReply_ = "Radio TX enabled\n";
                }
                consoleStatusRequested_ = true;
                break;
            case ConsoleCommand::Disarm:
                bootArm_.suppress();
                portENTER_CRITICAL(&commandLock_);
                e220_.disarm();
                localPower_.suppressResume();
                accepting_ = false;
                commands_.cancel();
                portEXIT_CRITICAL(&commandLock_);
                consoleReply_ = nullptr;  // A queued enable response would now be stale.
                disarmReplyPending_ = true;
                consoleStatusRequested_ = true;
                break;
            case ConsoleCommand::Status:
                consoleStatusRequested_ = true;
                break;
            case ConsoleCommand::Retry:
                if (e220_.armed()) {
                    consoleReply_ = "Disarm radio TX before retry\n";
                } else if (e220_.configurePower(Power::Dbm21, now)) {
                    decoder_.discontinuity();
                    consoleReply_ = "E220 configuration retry started\n";
                } else {
                    consoleReply_ = "Cannot retry E220 configuration now\n";
                }
                consoleStatusRequested_ = true;
                break;
            case ConsoleCommand::Unknown:
                consoleReply_ = "Unknown command. Use arm 21, disarm, status, or retry.\n";
                break;
            case ConsoleCommand::None:
                continue;
        }
        flushConsoleReply();
    }
}

bool E220Receiver::flushConsoleReply() {
    if (disarmReplyPending_) {
        constexpr char reply[] = "Radio TX disabled\n";
        if (Serial.availableForWrite() < int(sizeof(reply) - 1) ||
            Serial.write(reinterpret_cast<const uint8_t*>(reply), sizeof(reply) - 1) != sizeof(reply) - 1) return false;
        disarmReplyPending_ = false;
    }
    if (!consoleReply_) return true;
    const auto size = strlen(consoleReply_);
    if (Serial.availableForWrite() < int(size) ||
        Serial.write(reinterpret_cast<const uint8_t*>(consoleReply_), size) != size) return false;
    consoleReply_ = nullptr;
    return true;
}

bool E220Receiver::takeConsoleStatusRequest() {
    const bool requested = consoleStatusRequested_;
    consoleStatusRequested_ = false;
    return requested;
}

void E220Receiver::pollCommands() {
    const auto uptime = uint64_t(esp_timer_get_time() / 1000);
    const bool rollover = stationSession_ && uptime - sessionStart_ >= UINT32_MAX;
    const uint32_t newSession = rollover ? allocateSession() : stationSession_;
    if (!newSession) e220_.disarm();
    const auto sourceMs = rollover ? 0 : uint32_t(uptime - sessionStart_);
    Frame frame;
    portENTER_CRITICAL(&commandLock_);
    const auto startedAt = uint64_t(esp_timer_get_time() / 1000);
    const auto now = uint32_t(startedAt);
    if (rollover) {
        stationSession_ = newSession;
        sessionStart_ = uptime;
        commands_.renew(stationSession_);
    }
    if (localPowerPending_) {
        using Change = PowerChange<E220>;
        if (!localPowerStarted_ && e220_.ready() && e220_.aux()) {
            localPowerStarted_ = localPower_.start(localPowerPending_, now);
            if (localPowerStarted_) {
                decoder_.discontinuity();
            } else {
                localPowerStatus_.phase = "error";
                localPowerStatus_.reason = "configuration_failed";
                localPowerPending_ = 0;
            }
        }
        if (localPowerStarted_) {
            localPower_.poll(now);
            localPowerStatus_.phase = localPower_.result() == Change::Result::Recovering ? "recovering" : "applying";
            if (!localPower_.busy()) {
                const bool applied = localPower_.result() == Change::Result::Applied;
                localPowerStatus_.phase = applied ? "applied" : "error";
                localPowerStatus_.reason = applied ? nullptr : "configuration_failed";
                localPowerPending_ = 0;
                localPowerStarted_ = false;
            }
        } else if (localPowerPending_ && e220_.state() == E220::State::Fault) {
            localPowerStatus_.phase = "error";
            localPowerStatus_.reason = "configuration_failed";
            localPowerPending_ = 0;
        }
    }
    powerConfigurationAvailable_ = e220_.verified();
    accepting_ = e220_.armed();
    if (!accepting_) {
        commands_.cancel(e220_.error() == E220::Error::TxTimeout ? CommandFailure::TxFailed : CommandFailure::Module);
    }
    remotePower_.poll(commands_, now, accepting_ && !localPowerPending_);
    if (accepting_ && !localPowerPending_ && e220_.ready()) {
        commands_.next(now, sourceMs, frame);
    } else if (accepting_) {
        commands_.poll(now);
    }
    portEXIT_CRITICAL(&commandLock_);
    if (!frame.size) return;
    const bool sent = e220_.send(frame.bytes, frame.size, now, timing::commandGuard);
    if (!sent && e220_.state() != E220::State::Fault) return;
    portENTER_CRITICAL(&commandLock_);
    if (sent) {
        commands_.sent(startedAt, sourceMs);
        ++sent_;
    } else {
        accepting_ = false;
        commands_.cancel(CommandFailure::TxFailed);
    }
    portEXIT_CRITICAL(&commandLock_);
}

E220Receiver::Enqueue E220Receiver::enqueue(Command command, CommandStatus& status) {
    portENTER_CRITICAL(&commandLock_);
    auto result = Enqueue::Disabled;
    if (accepting_ && !localPowerPending_ && !remotePower_.busy()) {
        result = commands_.enqueue(command, millis(), status)
            ? Enqueue::Accepted : Enqueue::Full;
    }
    portEXIT_CRITICAL(&commandLock_);
    return result;
}

E220Receiver::PowerRequest E220Receiver::requestPower(bool remote, uint8_t dbm, uint32_t& operation) {
    portENTER_CRITICAL(&commandLock_);
    auto result = PowerRequest::Unavailable;
    const auto ceiling = remote ? remotePower_.status().ceiling : maxTxPowerDbm;
    if (ceiling && (!validPowerDbm(dbm) || dbm > ceiling)) {
        result = PowerRequest::Limit;
    } else if (localPowerPending_ || remotePower_.busy() || !commands_.idle()) {
        result = PowerRequest::Busy;
    } else if (powerConfigurationAvailable_ && ceiling && (!remote || accepting_)) {
        if (remote) {
            if (remotePower_.request(commands_, dbm, millis(), nextPowerOperation_)) result = PowerRequest::Accepted;
        } else {
            localPowerPending_ = dbm;
            localPowerStatus_.requested = dbm;
            localPowerStatus_.phase = "applying";
            localPowerStatus_.reason = nullptr;
            localPowerStatus_.operation = nextPowerOperation_;
            result = PowerRequest::Accepted;
        }
        if (result == PowerRequest::Accepted) {
            operation = nextPowerOperation_++;
            if (!nextPowerOperation_) ++nextPowerOperation_;
        }
    }
    portEXIT_CRITICAL(&commandLock_);
    return result;
}

bool E220Receiver::commandStatus(uint32_t id, uint32_t session, CommandStatus& out) const {
    portENTER_CRITICAL(&commandLock_);
    const bool found = commands_.status(id, out, session);
    portEXIT_CRITICAL(&commandLock_);
    return found;
}

bool E220Receiver::commandEvent(uint32_t& cursor, CommandStatus& out) const {
    portENTER_CRITICAL(&commandLock_);
    const bool found = commands_.eventAfter(cursor, out);
    portEXIT_CRITICAL(&commandLock_);
    return found;
}

RadioStatus E220Receiver::status() const {
    portENTER_CRITICAL(&statusLock_);
    const RadioStatus copy = status_;
    portEXIT_CRITICAL(&statusLock_);
    return copy;
}
}  // namespace mka
