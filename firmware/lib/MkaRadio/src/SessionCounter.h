#pragma once

#include <cstdint>

namespace mka {
// Monotonic across controller restarts on an intact NVS partition. Returns 0 on failure.
uint32_t allocateSession();
}
