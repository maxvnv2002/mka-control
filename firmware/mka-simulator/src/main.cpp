#include <Arduino.h>
#include <esp_timer.h>
#include <cstdarg>
#include <cstring>

#include <E220.h>
#include <BootArm.h>
#include <OnboardLink.h>
#include <PowerChange.h>
#include <SessionCounter.h>

#include "RadioConsole.h"
#include "TelemetrySource.h"
#include "config.h"

namespace {
HardwareSerial radioUart(1);
mka::E220 radio(radioUart, config::radio, config::channel, mka::allowedTxPowers);
mka::PowerChange<mka::E220> powerChange(radio);
mka::BootArm bootArm(config::autoArmOnBoot);
mka::OnboardLink onboard(config::spacecraft, !config::realTelemetry,
                         config::realTelemetry ? 0 : mka::maxTxPowerDbm);
uint32_t telemetryTx = 0, ackTx = 0, commandsRx = 0;
uint32_t lastByte = 0, session = 0;
uint64_t sessionStart = 0;
const char* consoleReply = nullptr;
const char* disarmReply = nullptr;
bool consoleStatusPending = false;

bool writeSerial(const char* line, size_t size) {
    if (!Serial || Serial.availableForWrite() < int(size)) return false;
    return Serial.write(reinterpret_cast<const uint8_t*>(line), size) == size;
}

void log(unsigned level, const char* format, ...) {
    if (level > config::logLevel || disarmReply || consoleReply || !Serial) return;
    char line[192];
    va_list args;
    va_start(args, format);
    const int size = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (size > 0 && size < int(sizeof(line))) writeSerial(line, size);
}

void receive(void*, const mka::Frame& frame, const mka::Packet& packet) {
    if (!radio.ready() || (packet.type == mka::commandType && packet.command.isPower() && !radio.armed())) return;
    const auto before = onboard.duplicates();
    const auto applied = onboard.applied();
    if (!onboard.receive(packet, millis())) return;
    ++commandsRx;
    const auto ack = onboard.ack(0).ack;
    if (!radio.armed()) onboard.cancelAck();
    log(2, "RX COMMAND len=%u sid=%lu id=%lu crc=OK ch=%u req=%u mask=0x%X duplicate=%u applied=%u result=%u\n",
        unsigned(frame.size), static_cast<unsigned long>(packet.session), static_cast<unsigned long>(packet.id),
        unsigned(packet.command.channel), unsigned(packet.command.state), unsigned(onboard.transistors()),
        unsigned(onboard.duplicates() != before), unsigned(onboard.applied() != applied), unsigned(ack.result));
}
mka::PacketDecoder decoder(receive, nullptr);

void startSession(uint32_t now, uint64_t uptime) {
    session = mka::allocateSession();
    if (!session) {
        radio.disarm();
        log(1, "Session allocation failed; RF disarmed\n");
    }
    sessionStart = uptime;
    onboard.startSession(session, now);
}

void status() {
    const auto& p = radio.profile();
    const auto& s = decoder.stats();
    log(1, "E220 stage=%u error=%s verified=%u armed=%u AUX=%u uart_errors=%lu\n",
        unsigned(radio.state()), radio.errorName(), unsigned(radio.verified()),
        unsigned(radio.armed()), unsigned(radio.aux()), static_cast<unsigned long>(radio.uartErrors()));
    log(1, "Radio startup mode=%s result=%s reason=%s\n",
        config::autoArmOnBoot ? "automatic" : "manual", bootArm.resultName(), bootArm.reason() ? bootArm.reason() : "none");
    log(1, "E220 registers=%02X %02X %02X %02X %02X %02X%s\n",
        unsigned(p.registers[0]), unsigned(p.registers[1]), unsigned(p.registers[2]),
        unsigned(p.registers[3]), unsigned(p.registers[4]), unsigned(p.registers[5]),
        radio.verified() ? " verified" : " unverified");
    if (radio.verified()) log(1, "profile=9600 8N1 air=2.4kbps CH=%u packet=%u power=%u dBm\n",
        unsigned(p.registers[4]), p.packetBytes(), mka::dbm(p.power()));
    if (config::realTelemetry) {
        log(1, "Telemetry source=GNSS UART0 gps_fix=%u outputs=blocked\n",
            unsigned(simulator::telemetrySample(millis(), 0).gpsFix));
    }
    log(1, "%s session=%08lX telemetry_tx=%lu cmd_rx=%lu ack_tx=%lu duplicates=%lu applied=%lu ack_missed=%lu crc_errors=%lu partial=%lu\n",
        config::realTelemetry ? "hardware" : "synthetic", static_cast<unsigned long>(session), static_cast<unsigned long>(telemetryTx),
        static_cast<unsigned long>(commandsRx), static_cast<unsigned long>(ackTx),
        static_cast<unsigned long>(onboard.duplicates()), static_cast<unsigned long>(onboard.applied()),
        static_cast<unsigned long>(onboard.missedAcks()), static_cast<unsigned long>(s.crc),
        static_cast<unsigned long>(s.partial));
}

void flushConsoleOutput() {
    if (disarmReply) {
        if (!writeSerial(disarmReply, strlen(disarmReply))) return;
        disarmReply = nullptr;
    }
    if (consoleReply) {
        if (!writeSerial(consoleReply, strlen(consoleReply))) return;
        consoleReply = nullptr;
    }
    if (consoleStatusPending) {
        consoleStatusPending = false;
        status();
    }
}

void console(uint32_t now) {
    using mka::ConsoleCommand;
    static mka::ConsoleInput input;
    flushConsoleOutput();
    for (unsigned i = 0; i < 32 && Serial.available(); ++i) {
        const auto command = input.push(Serial.read());
        if (command == ConsoleCommand::None) continue;
        if (command == ConsoleCommand::Disarm) {
            bootArm.suppress();
            powerChange.suppressResume();
        }
        const bool wasArmed = radio.armed();
        const auto* reply = simulator::execute(command, radio, onboard, session, now);
        if (!wasArmed && radio.armed()) decoder.discontinuity();
        if (command == ConsoleCommand::Disarm) {
            disarmReply = reply;
            consoleReply = nullptr;  // A queued enable response would now be stale.
        } else if (reply) {
            consoleReply = reply;
        }
        if (command != ConsoleCommand::Unknown) consoleStatusPending = true;
        flushConsoleOutput();
    }
}
void pollPower(uint32_t now) {
    using Change = mka::PowerChange<mka::E220>;
    const auto previous = powerChange.result();
    if (radio.state() == mka::E220::State::Fault && !powerChange.busy()) onboard.cancelPower(now);
    powerChange.poll(now);
    const auto measured = radio.verified() ? uint8_t(mka::dbm(radio.profile().power())) : 0;
    onboard.observePower(measured);
    if ((previous == Change::Result::Applying || previous == Change::Result::Recovering) && !powerChange.busy()) {
        onboard.finishPowerChange(powerChange.result() == Change::Result::Applied, measured, now);
    }
    if (radio.ready() && radio.aux()) {
        if (const auto target = onboard.takePowerChange(now)) {
            if (!powerChange.start(target, now)) onboard.finishPowerChange(false, measured, now);
        }
    }
}

void uartInput(uint32_t now) {
    const auto errors = radio.uartErrors();
    if (!radio.receiving()) {
        decoder.discontinuity();
        return;
    }
    if (now - lastByte >= mka::timing::uartIdle) decoder.expire();
    uint8_t chunk[128];
    size_t size = 0;
    while (size < sizeof(chunk)) {
        const int byte = radioUart.read();
        if (byte < 0) break;
        chunk[size++] = byte;
    }
    if (size) {
        if (errors == radio.uartErrors()) decoder.push(chunk, size);
        else decoder.discontinuity();
        lastByte = now;
    }
}
}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);
    const auto now = millis();
    startSession(now, esp_timer_get_time() / 1000);
    simulator::beginTelemetrySource();
    radio.begin(millis());
    log(1, "MKA ESP32-C3 boot; %s; TX startup=%s\n",
        config::realTelemetry ? "GNSS" : "SYNTHETIC", config::autoArmOnBoot ? "automatic" : "manual");
}

void loop() {
    static auto previousState = mka::E220::State::Idle;
    static uint32_t lastStatus = 0;
    const auto now = millis();
    const uint64_t uptime = esp_timer_get_time() / 1000;
    radio.poll(now);
    console(now);
    if (session && uptime - sessionStart >= UINT32_MAX && radio.ready() && !onboard.powerChangeActive()) {
        startSession(now, uptime);
    }
    const auto previousResult = bootArm.result();
    if (bootArm.poll(radio, session)) {
        decoder.discontinuity();
        onboard.resetWindow(now);
    }
    const auto elapsed = uptime - sessionStart;
    onboard.poll(now);
    // Publish the verified setting before dispatching any received power commands.
    onboard.observePower(radio.verified() ? uint8_t(mka::dbm(radio.profile().power())) : 0);
    uartInput(now);
    pollPower(now);
    simulator::pollTelemetrySource(now);
    if (radio.armed() && radio.ready() && elapsed < UINT32_MAX) {
        const auto sourceMs = uint32_t(elapsed);
        const bool ack = onboard.ackDue(now);
        if (ack || onboard.telemetryDue(now)) {
            const auto packet = ack ? onboard.ack(sourceMs) :
                onboard.telemetry(simulator::telemetrySample(now, sourceMs), sourceMs);
            const auto frame = mka::encodeV2(packet);
            if (radio.send(frame.bytes, frame.size, now, ack ? mka::timing::ackGuard : mka::timing::telemetryGuard)) {
                if (ack) {
                    onboard.ackSent();
                    ++ackTx;
                    log(2, "TX ACK len=%u id=%lu cmd_sid=%lu cmd_id=%lu actual=%u result=%u\n",
                        unsigned(frame.size), static_cast<unsigned long>(packet.id),
                        static_cast<unsigned long>(packet.ack.commandSession),
                        static_cast<unsigned long>(packet.ack.commandId),
                        unsigned(packet.ack.actual), unsigned(packet.ack.result));
                } else {
                    onboard.telemetrySent(now);
                    ++telemetryTx;
                    log(2, "TX TELEMETRY len=%u id=%lu mask=0x%X\n", unsigned(frame.size),
                        static_cast<unsigned long>(packet.id), unsigned(packet.telemetry.transistors));
                }
            }
        }
    }
    const auto state = radio.state();
    if (bootArm.result() != previousResult ||
        (state != previousState && state != mka::E220::State::Sending &&
         previousState != mka::E220::State::Sending) ||
        (state == mka::E220::State::Fault && state != previousState) || now - lastStatus >= 10000) {
        lastStatus = now;
        status();
    }
    previousState = state;
    delay(1);
}
