#pragma once

#if __has_include("secrets.local.h")
#include "secrets.local.h"
#else
// Public password for the first bench test. Override in secrets.local.h.
#define MKA_AP_PASSWORD "MkaControl2026!"
#endif
