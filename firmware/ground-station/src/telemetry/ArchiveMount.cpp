#include "ArchiveMount.h"

#include <Arduino.h>
#include <esp_littlefs.h>
#include <esp_partition.h>
#include <algorithm>

namespace mka {
namespace {
constexpr char mountPoint[] = "/archive";
constexpr char partitionName[] = "archive";
const char* state = "not_checked";

const char* inspectPartition(const esp_partition_t& partition) {
    uint8_t bytes[512];
    for (size_t offset = 0; offset < partition.size; offset += sizeof(bytes)) {
        const size_t length = std::min(sizeof(bytes), size_t(partition.size - offset));
        if (esp_partition_read(&partition, offset, bytes, length) != ESP_OK) return "read_failed";
        if (!std::all_of(bytes, bytes + length, [](uint8_t byte) { return byte == 0xff; })) return "mount_failed";
        if (offset % 16384 == 0) delay(1);
    }
    return "uninitialized";
}
}  // namespace

const char* mountArchive() {
    const auto* partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, partitionName);
    if (!partition) {
        state = "partition_missing";
        return nullptr;
    }
    esp_vfs_littlefs_conf_t options{};
    options.base_path = mountPoint;
    options.partition_label = partitionName;
    const auto result = esp_vfs_littlefs_register(&options);
    if (result == ESP_OK) {
        state = "mounted";
        return mountPoint;
    }
    state = inspectPartition(*partition);
    Serial.printf("LittleFS archive: %s (%s)\n", state, esp_err_to_name(result));
    return nullptr;
}

const char* archiveMountState() { return state; }
}  // namespace mka
