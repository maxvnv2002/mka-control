#pragma once

#include <cstddef>
#include <ProtocolV2.h>

namespace simulator {
class NmeaGps {
public:
    void push(int byte, uint32_t now);
    mka::TelemetryV2 sample(uint32_t now) const;

private:
    void parse(uint32_t now);
    void readFix(const char* const* fields, uint32_t now);

    char line_[96]{};
    size_t size_ = 0;
    bool collecting_ = false;
    bool haveFix_ = false, haveAltitude_ = false;
    int32_t latitude_ = 0, longitude_ = 0, altitudeCm_ = 0;
    uint32_t lastFix_ = 0, lastMode_ = 0;
    char fixTalker_[2]{}, modeTalker_[2]{};
    char mode_ = 0;
};
}  // namespace simulator
