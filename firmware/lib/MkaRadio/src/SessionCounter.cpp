#ifdef ARDUINO
#include "SessionCounter.h"

#include <Preferences.h>
#include <esp_system.h>

namespace mka {
uint32_t allocateSession() {
    Preferences nvs;
    if (!nvs.begin("mka-radio")) return 0;
    uint32_t previous = nvs.getUInt("session", 0);
    // A new installation picks a starting point in the lower half of the ID space.
    if (!previous) previous = esp_random() & 0x7fffffffu;
    if (previous == UINT32_MAX) return 0;
    const uint32_t next = previous + 1;
    return nvs.putUInt("session", next) == sizeof(next) ? next : 0;
}
}  // namespace mka
#endif
