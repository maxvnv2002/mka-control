#pragma once

#include <E220.h>

#ifndef MKA_SIM_DROPOUTS
#define MKA_SIM_DROPOUTS 0
#endif
#ifndef MKA_LOG_LEVEL
#define MKA_LOG_LEVEL 2
#endif
#ifndef MKA_AUTO_ARM_ON_BOOT
#define MKA_AUTO_ARM_ON_BOOT 1
#endif
#ifndef MKA_REAL_TELEMETRY
#define MKA_REAL_TELEMETRY 0
#endif

namespace config {
constexpr mka::RadioPins radio{4, 5, 6, 7, 10};
constexpr bool realTelemetry = MKA_REAL_TELEMETRY == 1;
constexpr int gpsRx = 20;
constexpr uint32_t gpsBaud = 9600;
constexpr uint8_t spacecraft = 1;
constexpr uint8_t channel = 0x17;
constexpr bool autoArmOnBoot = MKA_AUTO_ARM_ON_BOOT == 1;
constexpr bool dropouts = MKA_SIM_DROPOUTS;
constexpr unsigned logLevel = MKA_LOG_LEVEL;
}
