#include <unity.h>

#include <initializer_list>

// Exercise the production state machine with fake GPIO and UART, without Arduino hardware.
#define ARDUINO 10819
#include "../../../lib/MkaRadio/src/E220.cpp"
#include <BootArm.h>
#include <PowerChange.h>
#include "RadioConsole.h"

namespace {
constexpr int auxPin = 6, m0Pin = 7, m1Pin = 10;
int levels[11]{};
int modes[11]{};
}

int digitalRead(int pin) { return levels[pin]; }
void digitalWrite(int pin, int value) { levels[pin] = value; }
void pinMode(int pin, int mode) { modes[pin] = mode; }

void setUp() { levels[auxPin] = HIGH; }
void tearDown() {}

namespace {
using namespace mka;
constexpr uint8_t allow21 = 1u << unsigned(Power::Dbm21);

struct Module {
    HardwareSerial uart;
    E220 radio;

    explicit Module(bool packetRssi = false, uint8_t powerMask = allow21)
        : radio(uart, {4, 5, auxPin, m0Pin, m1Pin}, 0x17, powerMask, packetRssi) {}

    void expect(std::initializer_list<uint8_t> command) {
        TEST_ASSERT_EQUAL_UINT(1, uart.tx.size());
        TEST_ASSERT_EQUAL_UINT(command.size(), uart.tx.front().size());
        TEST_ASSERT_EQUAL_HEX8_ARRAY(command.begin(), uart.tx.front().data(), command.size());
        uart.tx.clear();
    }

    void reply(std::initializer_list<uint8_t> bytes) { uart.rx.insert(uart.rx.end(), bytes); }

    void readProfile(uint32_t now, uint8_t reg1, uint8_t reg3 = 0x03) {
        reply({0xc1, 0, 6, 0, 0, 0x62, reg1, 0x17, reg3});
        radio.poll(now);
        radio.poll(now + 5);
    }

    void beginRead() {
        radio.begin(0);
        TEST_ASSERT_EQUAL_INT(INPUT, modes[auxPin]);
        TEST_ASSERT_EQUAL_INT(HIGH, levels[m0Pin]);
        TEST_ASSERT_EQUAL_INT(HIGH, levels[m1Pin]);
        radio.poll(0);
        radio.poll(30);
        expect({0xc1, 0, 6});
    }

    void alreadyVerified() {
        beginRead();
        readProfile(31, 0x03);
        expect({0xc1, 0, 6});
        readProfile(37, 0x03);
        radio.poll(72);
        radio.poll(77);
        TEST_ASSERT_TRUE(radio.ready());
        TEST_ASSERT_TRUE(radio.verified());
    }
};

void writesOnceAndWaitsForAux() {
    Module module;
    auto& radio = module.radio;
    module.beginRead();
    module.reply({0xc1, 0});
    radio.poll(31);
    TEST_ASSERT_TRUE(module.uart.tx.empty());
    module.reply({6, 0, 0, 0x62, 0xa8, 0x17, 0x03});
    radio.poll(32);
    radio.poll(37);
    module.expect({0xc0, 3, 1, 0x6b});
    module.reply({0xc1, 3, 1, 0x6b});
    radio.poll(38);
    radio.poll(43);
    module.expect({0xc1, 0, 6});
    module.readProfile(44, 0x6b);
    TEST_ASSERT_EQUAL_INT(LOW, levels[m0Pin]);
    TEST_ASSERT_EQUAL_INT(LOW, levels[m1Pin]);
    radio.poll(79);
    radio.poll(84);
    TEST_ASSERT_TRUE(radio.ready());
    TEST_ASSERT_EQUAL_UINT(21, dbm(radio.profile().power()));
    TEST_ASSERT_EQUAL_UINT(128, radio.profile().packetBytes());
    const uint8_t bytes[]{0xa5, 0x5a};
    TEST_ASSERT_FALSE(radio.send(bytes, sizeof(bytes), 85, 500));
    TEST_ASSERT_TRUE(radio.arm());
    TEST_ASSERT_TRUE(radio.send(bytes, sizeof(bytes), 85, 500));
    module.expect({0xa5, 0x5a});
    levels[auxPin] = LOW;
    radio.poll(90);
    levels[auxPin] = HIGH;
    radio.poll(120);
    radio.poll(584);
    TEST_ASSERT_FALSE(radio.ready());
    TEST_ASSERT_TRUE(radio.receiving());
    radio.poll(585);
    TEST_ASSERT_TRUE(radio.ready());
}

void configuresRssiForTheReceiverWithoutPersistingReg3() {
    Module module(true);
    auto& radio = module.radio;
    module.beginRead();
    module.readProfile(31, 0x00, 0x07);
    module.expect({0xc0, 3, 1, 0x03});
    module.reply({0xc1, 3, 1, 0x03});
    radio.poll(37);
    radio.poll(42);
    module.expect({0xc2, 5, 1, 0x87});
    module.reply({0xc1, 5, 1, 0x87});
    radio.poll(43);
    radio.poll(48);
    module.expect({0xc1, 0, 6});
    module.readProfile(49, 0x03, 0x87);
    radio.poll(84);
    radio.poll(89);
    TEST_ASSERT_TRUE(radio.verified());
    TEST_ASSERT_TRUE(radio.profile().packetRssi());
    TEST_ASSERT_EQUAL_UINT(21, dbm(radio.profile().power()));
    TEST_ASSERT_TRUE(radio.arm());

    Module plain;
    plain.beginRead();
    plain.readProfile(31, 0x03, 0x87);
    plain.expect({0xc2, 5, 1, 0x07});
}

void automaticBootArmsOnceAfterVerifiedNormalMode() {
    Module module;
    BootArm startup(true);
    auto& radio = module.radio;
    const uint8_t bytes[]{0xa5, 0x5a};
    module.beginRead();
    TEST_ASSERT_FALSE(startup.poll(radio, 7));
    module.readProfile(31, 0x03);
    module.expect({0xc1, 0, 6});
    module.readProfile(37, 0x03);
    TEST_ASSERT_FALSE(startup.poll(radio, 7));
    TEST_ASSERT_FALSE(radio.send(bytes, sizeof(bytes), 42, timing::telemetryGuard));
    TEST_ASSERT_TRUE(startup.result() == BootArm::Result::Pending);
    radio.poll(72);
    radio.poll(77);
    TEST_ASSERT_TRUE(startup.poll(radio, 7));
    TEST_ASSERT_TRUE(radio.armed());
    TEST_ASSERT_EQUAL_UINT(21, dbm(radio.profile().power()));
    TEST_ASSERT_TRUE(startup.result() == BootArm::Result::Armed);
    TEST_ASSERT_FALSE(startup.poll(radio, 7));
    TEST_ASSERT_TRUE(radio.send(bytes, sizeof(bytes), 77, timing::telemetryGuard));
    module.expect({0xa5, 0x5a});

    // A runtime loss of the radio cannot schedule another autonomous attempt.
    module.uart.reportError(1);
    radio.poll(78);
    TEST_ASSERT_FALSE(radio.armed());
    TEST_ASSERT_FALSE(startup.poll(radio, 7));
    TEST_ASSERT_TRUE(startup.result() == BootArm::Result::Armed);
}

void manualModeAndOperatorDisarmKeepBootTxOff() {
    Module module;
    BootArm manual(false), earlyDisarm(true), armedThenDisarmed(true);
    module.beginRead();
    earlyDisarm.suppress();
    module.readProfile(31, 0x03);
    module.expect({0xc1, 0, 6});
    module.readProfile(37, 0x03);
    module.radio.poll(72);
    module.radio.poll(77);
    TEST_ASSERT_FALSE(manual.poll(module.radio, 7));
    TEST_ASSERT_TRUE(manual.result() == BootArm::Result::Manual);
    TEST_ASSERT_FALSE(earlyDisarm.poll(module.radio, 7));
    TEST_ASSERT_FALSE(module.radio.armed());
    TEST_ASSERT_EQUAL_STRING("manual_disarm", earlyDisarm.reason());

    TEST_ASSERT_TRUE(armedThenDisarmed.poll(module.radio, 7));
    OnboardLink onboard(1);
    armedThenDisarmed.suppress();
    simulator::execute(ConsoleCommand::Disarm, module.radio, onboard, 7, 78);
    TEST_ASSERT_FALSE(armedThenDisarmed.poll(module.radio, 7));
    TEST_ASSERT_FALSE(module.radio.armed());
    TEST_ASSERT_TRUE(armedThenDisarmed.result() == BootArm::Result::Suppressed);
    simulator::execute(ConsoleCommand::Arm, module.radio, onboard, 7, 79);
    TEST_ASSERT_TRUE(module.radio.armed());
    TEST_ASSERT_TRUE(onboard.telemetryDue(79));
}

void automaticBootFailureRequiresLocalArmAfterRetry() {
    Module module;
    BootArm startup(true);
    levels[auxPin] = LOW;
    module.radio.begin(0);
    module.radio.poll(1500);
    TEST_ASSERT_FALSE(startup.poll(module.radio, 7));
    TEST_ASSERT_TRUE(startup.result() == BootArm::Result::InitializationFailed);
    TEST_ASSERT_EQUAL_STRING("aux_timeout", startup.reason());
    TEST_ASSERT_TRUE(module.uart.tx.empty());

    levels[auxPin] = HIGH;
    TEST_ASSERT_TRUE(module.radio.configurePower(Power::Dbm21, 1501));
    for (const uint32_t now : {1501, 1506, 1511, 1536}) module.radio.poll(now);
    module.expect({0xc1, 0, 6});
    module.readProfile(1537, 0x03);
    module.expect({0xc1, 0, 6});
    module.readProfile(1543, 0x03);
    module.radio.poll(1583);
    module.radio.poll(1588);
    TEST_ASSERT_TRUE(module.radio.verified());
    TEST_ASSERT_FALSE(startup.poll(module.radio, 7));
    TEST_ASSERT_FALSE(module.radio.armed());
    TEST_ASSERT_EQUAL_STRING("aux_timeout", startup.reason());

    BootArm missingSession(true);
    TEST_ASSERT_FALSE(missingSession.poll(module.radio, 0));
    TEST_ASSERT_EQUAL_STRING("session_unavailable", missingSession.reason());
    TEST_ASSERT_FALSE(module.radio.armed());
    OnboardLink onboard(1);
    simulator::execute(ConsoleCommand::Arm, module.radio, onboard, 7, 1589);
    TEST_ASSERT_TRUE(module.radio.armed());
}

mka::ConsoleCommand serialInput(mka::ConsoleInput& input, const char* text) {
    auto command = mka::ConsoleCommand::None;
    for (; *text; ++text) {
        const auto parsed = input.push(static_cast<unsigned char>(*text));
        if (parsed == mka::ConsoleCommand::None) continue;
        TEST_ASSERT_TRUE(command == mka::ConsoleCommand::None);
        command = parsed;
    }
    return command;
}

void serialRunsArmDisarmAndRearm() {
    using mka::ConsoleCommand;
    Module module;
    auto& radio = module.radio;
    OnboardLink onboard(1);
    mka::ConsoleInput input;
    onboard.startSession(7, 77);
    module.alreadyVerified();
    const auto arm = serialInput(input, "  arm\t21 \r\n");
    TEST_ASSERT_TRUE(arm == ConsoleCommand::Arm);
    TEST_ASSERT_EQUAL_STRING("Radio TX enabled\n", simulator::execute(arm, radio, onboard, 7, 85));
    TEST_ASSERT_TRUE(radio.armed());

    TelemetryV2 sample{};
    sample.valid = 1u << TelemetryV2::Transistors;
    const auto telemetry = encodeV2(onboard.telemetry(sample, 85));
    TEST_ASSERT_TRUE(radio.send(telemetry.bytes, telemetry.size, 85, timing::telemetryGuard));
    onboard.telemetrySent(85);
    levels[auxPin] = LOW;
    radio.poll(90);
    levels[auxPin] = HIGH;
    radio.poll(120);
    const auto receivedAt = 900;
    radio.poll(receivedAt);
    Packet command{};
    command.version = 2;
    command.type = commandType;
    command.spacecraft = 1;
    command.session = 11;
    command.id = 42;
    command.command = {setTransistor, 2, 1};
    TEST_ASSERT_TRUE(onboard.receive(command, receivedAt));

    TEST_ASSERT_TRUE(serialInput(input, "dis") == ConsoleCommand::None);
    const auto disarm = serialInput(input, "arx\bm \t\n");
    TEST_ASSERT_TRUE(disarm == ConsoleCommand::Disarm);
    const auto dueAt = receivedAt + timing::ackTurnaround;
    TEST_ASSERT_TRUE(onboard.ackDue(dueAt));
    const auto ack = encodeV2(onboard.ack(dueAt));
    TEST_ASSERT_EQUAL_STRING("Radio TX disabled\n", simulator::execute(disarm, radio, onboard, 7, dueAt));
    TEST_ASSERT_FALSE(radio.armed());
    TEST_ASSERT_TRUE(radio.receiving());
    TEST_ASSERT_TRUE(radio.verified());
    TEST_ASSERT_FALSE(onboard.ackDue(dueAt));
    TEST_ASSERT_FALSE(radio.send(ack.bytes, ack.size, dueAt, timing::ackGuard));
    TEST_ASSERT_FALSE(radio.send(telemetry.bytes, telemetry.size, dueAt, timing::telemetryGuard));
    TEST_ASSERT_EQUAL_UINT(1, module.uart.tx.size());
    TEST_ASSERT_EQUAL_UINT8(2, onboard.transistors());

    TEST_ASSERT_EQUAL_STRING("Radio TX enabled\n", simulator::execute(
        serialInput(input, "arm 21\r"), radio, onboard, 7, 1200));
    TEST_ASSERT_TRUE(radio.armed());
    TEST_ASSERT_FALSE(onboard.ackDue(1200));
    TEST_ASSERT_TRUE(onboard.telemetryDue(1200));
    const auto next = encodeV2(onboard.telemetry(sample, 1200));
    TEST_ASSERT_TRUE(radio.send(next.bytes, next.size, 1200, timing::telemetryGuard));
    TEST_ASSERT_EQUAL_UINT(2, module.uart.tx.size());

    // Disarm while UART/AUX still belongs to the transmitted frame.
    TEST_ASSERT_EQUAL_STRING("Radio TX disabled\n", simulator::execute(
        serialInput(input, "disarm\r\n"), radio, onboard, 7, 1201));
    TEST_ASSERT_FALSE(radio.armed());
    TEST_ASSERT_TRUE(radio.receiving());
    TEST_ASSERT_TRUE(radio.state() == E220::State::Sending);
    TEST_ASSERT_EQUAL_INT(LOW, levels[m0Pin]);
    TEST_ASSERT_EQUAL_INT(LOW, levels[m1Pin]);
}

void serialReportsUnknownAndRecovers() {
    using mka::ConsoleCommand;
    Module module;
    OnboardLink onboard(1);
    mka::ConsoleInput input;
    module.alreadyVerified();
    TEST_ASSERT_TRUE(module.radio.arm());
    for (const auto* line : {"disarm extra\n", "arm 30\n", "this command is too long to fit in the console buffer\r"}) {
        const auto command = serialInput(input, line);
        TEST_ASSERT_TRUE(command == ConsoleCommand::Unknown);
        TEST_ASSERT_EQUAL_STRING("Unknown command. Use arm 21, disarm, status, or retry.\n",
                                 simulator::execute(command, module.radio, onboard, 7, 80));
        TEST_ASSERT_TRUE(module.radio.armed());
    }
    TEST_ASSERT_TRUE(serialInput(input, "\t\r\n") == ConsoleCommand::None);
    TEST_ASSERT_TRUE(serialInput(input, "status\r\n") == ConsoleCommand::Status);
    const auto disarm = serialInput(input, "disarm\n");
    TEST_ASSERT_EQUAL_STRING("Radio TX disabled\n", simulator::execute(disarm, module.radio, onboard, 7, 81));
    TEST_ASSERT_FALSE(module.radio.armed());
}

void failedReadbackAndMissingModuleDisarm() {
    Module module;
    module.beginRead();
    module.readProfile(31, 0x03);
    module.expect({0xc1, 0, 6});
    module.readProfile(37, 0x02);
    TEST_ASSERT_TRUE(module.radio.error() == E220::Error::Verify);
    TEST_ASSERT_FALSE(module.radio.verified());
    TEST_ASSERT_FALSE(module.radio.arm());

    levels[auxPin] = LOW;
    Module missing;
    missing.radio.begin(0);
    missing.radio.poll(1500);
    TEST_ASSERT_TRUE(missing.radio.error() == E220::Error::AuxTimeout);
    TEST_ASSERT_FALSE(missing.radio.arm());
    TEST_ASSERT_TRUE(missing.uart.tx.empty());
}

void firmwarePowerLimitAppliesBeforeRegisterWrite() {
    Module module;
    module.alreadyVerified();
    TEST_ASSERT_TRUE(module.radio.arm());
    for (auto power : {Power::Dbm24, Power::Dbm27, Power::Dbm30}) {
        TEST_ASSERT_FALSE(module.radio.configurePower(power, 80));
    }
    TEST_ASSERT_TRUE(module.radio.armed());
    TEST_ASSERT_TRUE(module.uart.tx.empty());
}

void runtimePowerUsesVolatileWrites() {
    for (auto power : {Power::Dbm24, Power::Dbm27, Power::Dbm30}) {
        Module module(false, powerMaskThrough(30));
        auto& radio = module.radio;
        PowerChange<E220> change(radio);
        module.alreadyVerified();
        TEST_ASSERT_TRUE(radio.arm());
        TEST_ASSERT_TRUE(change.start(dbm(power), 80));
        TEST_ASSERT_FALSE(radio.armed());
        radio.poll(80);
        radio.poll(85);
        radio.poll(90);
        radio.poll(115);
        module.expect({0xc1, 0, 6});
        module.readProfile(116, 0x03);
        const uint8_t reg = uint8_t(power);
        module.expect({0xc2, 3, 1, reg});
        module.reply({0xc1, 3, 1, reg});
        radio.poll(122);
        radio.poll(127);
        module.expect({0xc1, 0, 6});
        module.readProfile(128, reg);
        radio.poll(163);
        radio.poll(168);
        TEST_ASSERT_TRUE(radio.verified());
        change.poll(168);
        TEST_ASSERT_TRUE(change.result() == PowerChange<E220>::Result::Applied);
        TEST_ASSERT_EQUAL_UINT(dbm(power), dbm(radio.profile().power()));
        TEST_ASSERT_TRUE(radio.armed());
        // Reinitializing ESP while E220 still has the volatile setting restores 21.
        module.beginRead();
        module.readProfile(31, reg);
        module.expect({0xc0, 3, 1, 3});
    }
}

void invalidReadbackRecoversWithoutReportingSuccessOrRearmingAfterDisarm() {
    Module module(false, powerMaskThrough(30));
    auto& radio = module.radio;
    using Change = PowerChange<E220>;
    Change change(radio);
    module.alreadyVerified();
    TEST_ASSERT_TRUE(radio.arm());
    TEST_ASSERT_TRUE(change.start(30, 80));
    for (auto now : {80, 85, 90, 115}) radio.poll(now);
    module.expect({0xc1, 0, 6});
    module.readProfile(116, 3);
    module.expect({0xc2, 3, 1, 0});
    module.reply({0xc1, 3, 1, 0});
    radio.poll(122);
    radio.poll(127);
    module.expect({0xc1, 0, 6});
    module.readProfile(128, 3);  // Echo said 30, independent readback still says 21.
    TEST_ASSERT_TRUE(radio.error() == E220::Error::Verify);
    change.poll(134);
    TEST_ASSERT_TRUE(change.result() == Change::Result::Recovering);
    change.suppressResume();
    for (auto now : {134, 139, 144, 169}) radio.poll(now);
    module.expect({0xc1, 0, 6});
    module.readProfile(170, 3);
    module.expect({0xc1, 0, 6});
    module.readProfile(176, 3);
    radio.poll(211);
    radio.poll(216);
    change.poll(216);
    TEST_ASSERT_TRUE(change.result() == Change::Result::Failed);
    TEST_ASSERT_TRUE(radio.verified());
    TEST_ASSERT_EQUAL_UINT(21, dbm(radio.profile().power()));
    TEST_ASSERT_FALSE(radio.armed());
}

void applying21RechecksRegistersWithoutWriting() {
    Module module;
    auto& radio = module.radio;
    PowerChange<E220> change(radio);
    module.alreadyVerified();
    TEST_ASSERT_TRUE(change.start(21, 80));
    for (auto now : {80, 85, 90, 115}) radio.poll(now);
    module.expect({0xc1, 0, 6});
    module.readProfile(116, 3);
    module.expect({0xc1, 0, 6});
    module.readProfile(122, 3);
    radio.poll(157);
    radio.poll(162);
    change.poll(162);
    TEST_ASSERT_TRUE(change.result() == PowerChange<E220>::Result::Applied);
    TEST_ASSERT_FALSE(radio.armed());
    TEST_ASSERT_TRUE(module.uart.tx.empty());
}

void uartTxAndReplyTimeout() {
    Module noReply;
    noReply.beginRead();
    noReply.radio.poll(380);
    TEST_ASSERT_TRUE(noReply.radio.error() == E220::Error::ReplyTimeout);
    TEST_ASSERT_FALSE(noReply.radio.arm());

    Module tx;
    tx.alreadyVerified();
    TEST_ASSERT_TRUE(tx.radio.arm());
    const uint8_t bytes[]{0xa5, 0x5a};
    TEST_ASSERT_TRUE(tx.radio.send(bytes, sizeof(bytes), 85, 500));
    tx.radio.poll(1485);
    TEST_ASSERT_TRUE(tx.radio.error() == E220::Error::TxTimeout);
    TEST_ASSERT_FALSE(tx.radio.armed());

    Module uart;
    uart.alreadyVerified();
    TEST_ASSERT_TRUE(uart.radio.arm());
    uart.uart.reportError(1);
    uart.radio.poll(80);
    TEST_ASSERT_TRUE(uart.radio.error() == E220::Error::Uart);
    TEST_ASSERT_FALSE(uart.radio.armed());
}
}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(writesOnceAndWaitsForAux);
    RUN_TEST(configuresRssiForTheReceiverWithoutPersistingReg3);
    RUN_TEST(automaticBootArmsOnceAfterVerifiedNormalMode);
    RUN_TEST(manualModeAndOperatorDisarmKeepBootTxOff);
    RUN_TEST(automaticBootFailureRequiresLocalArmAfterRetry);
    RUN_TEST(serialRunsArmDisarmAndRearm);
    RUN_TEST(serialReportsUnknownAndRecovers);
    RUN_TEST(failedReadbackAndMissingModuleDisarm);
    RUN_TEST(firmwarePowerLimitAppliesBeforeRegisterWrite);
    RUN_TEST(runtimePowerUsesVolatileWrites);
    RUN_TEST(invalidReadbackRecoversWithoutReportingSuccessOrRearmingAfterDisarm);
    RUN_TEST(applying21RechecksRegistersWithoutWriting);
    RUN_TEST(uartTxAndReplyTimeout);
    return UNITY_END();
}
