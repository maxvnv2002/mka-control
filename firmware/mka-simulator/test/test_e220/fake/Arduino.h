#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

constexpr int LOW = 0, HIGH = 1, INPUT = 1, INPUT_PULLDOWN = 3, OUTPUT = 4;
constexpr int SERIAL_8N1 = 0;
using hardwareSerial_error_t = int;

int digitalRead(int pin);
void digitalWrite(int pin, int value);
void pinMode(int pin, int mode);

class HardwareSerial {
public:
    void setRxBufferSize(size_t) {}
    void begin(uint32_t, int, int, int) {}
    explicit operator bool() const { return true; }
    void onReceiveError(std::function<void(hardwareSerial_error_t)> callback) { reportError = callback; }
    int available() const { return rx.size(); }
    int availableForWrite() const { return 128; }

    int read() {
        if (rx.empty()) return -1;
        const auto value = rx.front();
        rx.pop_front();
        return value;
    }
    size_t write(const uint8_t* bytes, size_t length) {
        tx.emplace_back(bytes, bytes + length);
        return length;
    }

    std::deque<uint8_t> rx;
    std::vector<std::vector<uint8_t>> tx;
    std::function<void(hardwareSerial_error_t)> reportError;
};
