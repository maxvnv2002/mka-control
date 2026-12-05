#pragma once

namespace mka {
// On success, return the mount path. Otherwise return nullptr for RAM-only history.
const char* mountArchive();
const char* archiveMountState();
}
