#pragma once

#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <atomic>

#include "telemetry/TelemetryService.h"
#include "radio/E220Receiver.h"

namespace mka {
class SseService final : public AsyncWebHandler {
public:
    explicit SseService(TelemetryService& telemetry, const E220Receiver& radio) : telemetry_(telemetry), radio_(radio) {}
    uint8_t clients() const { return clients_.load(); }

private:
    bool canHandle(AsyncWebServerRequest* request) const override;
    void handleRequest(AsyncWebServerRequest* request) override;

    struct Client {
        bool inUse = false;
        bool clockSent = false;
        bool clockSynced = false;
        bool initialGap = false;
        bool unanchoredReported = false;
        uint32_t after = 0;
        uint32_t commandCursor = 0;
        uint32_t lastSend = 0;
        bool powerSent = false;
        TxPowerStatus stationPower, spacecraftPower;
        size_t length = 0;
        size_t offset = 0;
        char frame[1024];
    };

    size_t fill(Client& client, uint8_t* output, size_t capacity);
    void prepare(Client& client);
    void writePacket(Client& client, const Reading& reading);
    void writeGap(Client& client, const char* reason);
    void writeFrame(Client& client, const char* frame);
    bool writeJsonEvent(Client& client, const char* event, const JsonDocument& json);

    TelemetryService& telemetry_;
    const E220Receiver& radio_;
    Client slots_[config::maxSseClients]{};
    std::atomic<uint8_t> clients_{0};
};
}  // namespace mka
