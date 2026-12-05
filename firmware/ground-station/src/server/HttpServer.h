#pragma once

#include <ArduinoJson.h>

#include "SseService.h"
#include "radio/E220Receiver.h"

namespace mka {
class HttpServer {
public:
    HttpServer(TelemetryService& telemetry, E220Receiver& radio)
        : telemetry_(telemetry), radio_(radio) {}

    void begin(bool webMounted, bool apStarted);

private:
    void status(AsyncWebServerRequest* request);
    void synchronize(AsyncWebServerRequest* request);
    void latest(AsyncWebServerRequest* request);
    void commandStatus(AsyncWebServerRequest* request);
    void enqueueCommand(AsyncWebServerRequest* request, JsonVariantConst json);
    void setPower(AsyncWebServerRequest* request, JsonVariantConst json, bool remote);
    void history(AsyncWebServerRequest* request);

    TelemetryService& telemetry_;
    E220Receiver& radio_;
    AsyncWebServer server_{config::httpPort};
    SseService* sse_ = nullptr;  // Owned by server_.
    uint8_t historyClients_ = 0;
    bool webMounted_ = false;
    bool apStarted_ = false;
};
}  // namespace mka
