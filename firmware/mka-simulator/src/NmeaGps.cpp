#include "NmeaGps.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace simulator {
namespace {
constexpr uint32_t maxAgeMs = 3000;

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool decimal(const char* field, double& value) {
    // NMEA numeric fields are decimal. Reject whitespace, exponents, NaN and infinity.
    const char* digit = field;
    if (*digit == '-' || *digit == '+') ++digit;
    if (*digit < '0' || *digit > '9') return false;
    while (*digit >= '0' && *digit <= '9') ++digit;
    if (*digit == '.') {
        ++digit;
        if (*digit < '0' || *digit > '9') return false;
        while (*digit >= '0' && *digit <= '9') ++digit;
    }
    if (*digit) return false;
    value = std::strtod(field, nullptr);
    return std::isfinite(value);
}

bool coordinate(const char* field, const char* hemisphere, bool latitude, int32_t& result) {
    const auto integral = std::strcspn(field, ".");
    if (integral != (latitude ? 4u : 5u) || *field < '0' || *field > '9' ||
        std::strlen(hemisphere) != 1) return false;
    const char positive = latitude ? 'N' : 'E', negative = latitude ? 'S' : 'W';
    if (*hemisphere != positive && *hemisphere != negative) return false;
    double raw;
    if (!decimal(field, raw)) return false;
    const double degrees = std::floor(raw / 100);
    const double minutes = raw - degrees * 100;
    const double position = degrees + minutes / 60;
    if (minutes >= 60 || position > (latitude ? 90 : 180)) return false;
    result = int32_t(std::lround(position * 10000000)) * (*hemisphere == negative ? -1 : 1);
    return true;
}
}  // namespace

void NmeaGps::push(int byte, uint32_t now) {
    if (byte == '$') {
        size_ = 0;
        collecting_ = true;
    } else if (collecting_) {
        if (byte == '\r' || byte == '\n') {
            line_[size_] = '\0';
            collecting_ = false;
            parse(now);
        } else if (byte < ' ' || byte > '~' || size_ == sizeof(line_) - 1) {
            collecting_ = false;
        } else {
            line_[size_++] = char(byte);
        }
    }
}

void NmeaGps::parse(uint32_t now) {
    auto* checksum = std::strchr(line_, '*');
    if (!checksum || std::strlen(checksum) != 3) return;
    const int high = hexDigit(checksum[1]), low = hexDigit(checksum[2]);
    if (high < 0 || low < 0) return;
    uint8_t calculated = 0;
    for (auto* byte = line_; byte != checksum; ++byte) calculated ^= uint8_t(*byte);
    if (calculated != (high << 4 | low)) return;
    *checksum = '\0';
    const char* fields[11]{};
    size_t count = 0;
    for (auto* field = line_; field && count < 11;) {
        fields[count++] = field;
        auto* comma = std::strchr(field, ',');
        if (comma) *comma = '\0';
        field = comma ? comma + 1 : nullptr;
    }
    if (std::strlen(fields[0]) != 5) return;
    if (std::strcmp(fields[0] + 2, "GGA") == 0) {
        haveFix_ = false;
        if (count >= 11) readFix(fields, now);
    } else if (std::strcmp(fields[0] + 2, "GSA") == 0 && count >= 3 &&
               std::strlen(fields[2]) == 1 && fields[2][0] >= '1' && fields[2][0] <= '3') {
        std::memcpy(modeTalker_, fields[0], sizeof(modeTalker_));
        mode_ = fields[2][0];
        lastMode_ = now;
    }
}

void NmeaGps::readFix(const char* const* fields, uint32_t now) {
    if (std::strlen(fields[6]) != 1 || fields[6][0] < '1' || fields[6][0] > '5' ||
        !coordinate(fields[2], fields[3], true, latitude_) ||
        !coordinate(fields[4], fields[5], false, longitude_)) return;

    double metres;
    haveAltitude_ = std::strcmp(fields[10], "M") == 0 && decimal(fields[9], metres) &&
        metres >= INT32_MIN / 100.0 && metres <= INT32_MAX / 100.0;
    if (haveAltitude_) altitudeCm_ = int32_t(std::lround(metres * 100));
    std::memcpy(fixTalker_, fields[0], sizeof(fixTalker_));
    lastFix_ = now;
    haveFix_ = true;
}

mka::TelemetryV2 NmeaGps::sample(uint32_t now) const {
    mka::TelemetryV2 data{};
    const bool currentMode = mode_ && now - lastMode_ <= maxAgeMs &&
        std::memcmp(modeTalker_, fixTalker_, sizeof(fixTalker_)) == 0;
    if (!haveFix_ || now - lastFix_ > maxAgeMs || (currentMode && mode_ == '1')) return data;
    data.valid = 1u << mka::TelemetryV2::Gps;
    data.gpsFix = currentMode && mode_ == '3' ? 2 : 1;
    data.latitude = latitude_;
    data.longitude = longitude_;
    if (data.gpsFix == 2 && haveAltitude_) {
        data.valid |= 1u << mka::TelemetryV2::Altitude;
        data.altitudeCm = altitudeCm_;
    }
    return data;
}
}  // namespace simulator
