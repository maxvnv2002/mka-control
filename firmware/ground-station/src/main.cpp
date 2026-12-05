#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <cstring>

#include "config.h"
#include "radio/E220Receiver.h"
#include "secrets.h"
#include "server/HttpServer.h"
#include "telemetry/ArchiveMount.h"
#include "storage/SdArchive.h"

namespace {
mka::TelemetryService telemetry;
mka::E220Receiver radio(
    [](void* context, const mka::Frame& frame, const mka::Packet& packet) {
        static_cast<mka::TelemetryService*>(context)->submit(frame, packet);
    }, &telemetry);
mka::HttpServer http(telemetry, radio);

bool startAccessPoint() {
    constexpr char password[] = MKA_AP_PASSWORD;
    wifi_config_t wifiConfig{};
    auto& ap = wifiConfig.ap;
    static_assert(sizeof(config::ssid) > 1 && sizeof(config::ssid) - 1 <= sizeof(ap.ssid),
                  "Wi-Fi SSID must contain 1 to 32 bytes");
    static_assert(sizeof(password) >= 9 && sizeof(password) <= sizeof(ap.password),
                  "WPA2 passphrase must contain 8 to 63 bytes");
    std::memcpy(ap.ssid, config::ssid, sizeof(config::ssid) - 1);
    std::memcpy(ap.password, password, sizeof(password));
    ap.ssid_len = sizeof(config::ssid) - 1;
    ap.channel = 1;
    ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
    ap.max_connection = config::maxWifiClients;
    ap.beacon_interval = 100;

    WiFi.persistent(false);
    IPAddress ip;
    return ip.fromString(config::stationIp) && WiFi.mode(WIFI_AP) &&
        esp_wifi_set_config(WIFI_IF_AP, &wifiConfig) == ESP_OK &&
        WiFi.softAPConfig(ip, ip, IPAddress(255, 255, 255, 0));
}
bool writeSerialLine(const char* line, int size, size_t capacity) {
    if (size <= 0 || size_t(size) >= capacity || Serial.availableForWrite() < size) return false;
    return Serial.write(reinterpret_cast<const uint8_t*>(line), size) == size_t(size);
}

void logDiagnostics() {
    static uint32_t lastLog = 0;
    static uint32_t commandCursor = 0;
    static bool profilePending = false;
    static bool startupPending = false;
    static bool statusRequested = false;
    char line[120];
    if (config::transceiver) {
        if (radio.takeConsoleStatusRequest()) statusRequested = true;
        if (!radio.flushConsoleReply()) return;
    }
    if (config::transceiver && !statusRequested && !profilePending && !startupPending) {
        auto after = commandCursor;
        mka::CommandStatus status;
        if (radio.commandEvent(after, status)) {
            char detail[56]{};
            if (status.phase == mka::Phase::Executed) {
                snprintf(detail, sizeof(detail), " ack_id=%lu actual=%u",
                         static_cast<unsigned long>(status.ackId), unsigned(status.actual));
            } else if (status.ackReceived) {
                snprintf(detail, sizeof(detail), " ack_id=%lu %s",
                         static_cast<unsigned long>(status.ackId), mka::commandFailureName(status.failure));
            } else if (status.failure != mka::CommandFailure::None) {
                snprintf(detail, sizeof(detail), " reason=%s", mka::commandFailureName(status.failure));
            }
            const int size = snprintf(line, sizeof(line), "CMD %s sid=%lu id=%lu ch=%u req=%u try=%u%s\n",
                mka::commandPhaseName(status.phase), static_cast<unsigned long>(status.stationSession),
                static_cast<unsigned long>(status.id), unsigned(status.command.channel), unsigned(status.command.state),
                unsigned(status.attempts), detail);
            if (writeSerialLine(line, size, sizeof(line))) commandCursor = after;
            return;
        }
    }

    const auto now = millis();
    if (!statusRequested && !profilePending && !startupPending && now - lastLog < 10000) return;
    const auto link = radio.status();
    if (profilePending) {
        const int size = snprintf(line, sizeof(line),
            "E220 stage=%u err=%u power=%u armed=%u ch=%u packet=%u TX=%lu ACK=%lu\n",
            unsigned(link.e220State), unsigned(link.e220Error), unsigned(link.powerDbm),
            unsigned(link.armed), unsigned(link.channel), unsigned(link.packetBytes),
            static_cast<unsigned long>(link.commandsSent), static_cast<unsigned long>(link.acksReceived));
        if (writeSerialLine(line, size, sizeof(line))) {
            profilePending = false;
            startupPending = true;
        }
        return;
    }
    if (startupPending) {
        const int size = snprintf(line, sizeof(line), "Radio startup mode=%s result=%s reason=%s\n",
            config::autoArmOnBoot ? "automatic" : "manual", link.txStartupResult,
            link.txStartupReason ? link.txStartupReason : "none");
        if (writeSerialLine(line, size, sizeof(line))) startupPending = false;
        return;
    }
    const int size = snprintf(line, sizeof(line), "%sUART=%lu AUX=%s valid=%lu CRC=%lu overruns=%lu partial=%lu\n",
        statusRequested ? "STATUS " : "", static_cast<unsigned long>(link.bytes), link.auxHigh ? "high" : "low/unavailable",
        static_cast<unsigned long>(link.decoder.valid), static_cast<unsigned long>(link.decoder.crc),
        static_cast<unsigned long>(link.uartOverruns), static_cast<unsigned long>(link.decoder.partial));
    if (writeSerialLine(line, size, sizeof(line))) {
        lastLog = now;
        statusRequested = false;
        profilePending = config::transceiver;
    }
}
}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.printf("\nMKA Control %s [%s]\n", config::version,
                  config::injection ? "test injection" : !config::transceiver ? "receive only" :
                  config::autoArmOnBoot ? "bench; automatic TX after verification" : "bench; manual TX");
    if (!config::injection && !config::transceiver) radio.begin(0);
    const bool telemetryStarted = telemetry.begin(mka::mountArchive());
    if (config::injection) radio.begin(telemetry.nextInjectionSession());
    const bool mounted = LittleFS.begin(false);
    const bool ap = startAccessPoint();
    // Start the bench AUX deadline after filesystem recovery and AP initialization.
    if (config::transceiver) radio.begin(0);
    http.begin(mounted, ap);
    if (config::sdEnabled) mka::beginSdArchive(telemetry);
    Serial.printf("AP: %s, IP: %s | frontend: %s | journal: %s | worker: %s\n",
                  ap ? config::ssid : "failed", WiFi.softAPIP().toString().c_str(),
                  mounted && LittleFS.exists("/index.html") ? "ready" : "missing",
                  telemetry.status().storage.enabled ? "ready" : "unavailable",
                  telemetryStarted ? "ready" : "failed");
}

void loop() {
    radio.poll();
    if (config::sdEnabled && config::transceiver) mka::archiveCommandsOnSd(radio);
    logDiagnostics();
    delay(1);
}
