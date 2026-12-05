#include "SdArchive.h"

#if MKA_SD_ENABLED
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <strings.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "radio/E220Receiver.h"
#include "telemetry/TelemetryService.h"

namespace mka {
namespace {
constexpr char mountPoint[] = "/sd";
constexpr char archiveRoot[] = "/sd/mka";
constexpr size_t workerStack = 5120;

const char* directory(SdStream stream) {
    return stream == SdStream::Telemetry ? "/sd/mka/telemetry" : "/sd/mka/commands";
}

bool makeDirectory(const char* path) {
    if (mkdir(path, 0777) == 0) return true;
    struct stat info{};
    return errno == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

void filePath(char (&path)[64], SdStream stream, uint32_t index) {
    snprintf(path, sizeof(path), "%s/%06" PRIu32 ".ndjson", directory(stream), index);
}

class CardFiles final : public SdFiles {
public:
    SdState mount() override {
        spi_.begin(config::sdSck, config::sdMiso, config::sdMosi, config::sdCs);
        mounted = SD.begin(config::sdCs, spi_, config::sdFrequency, mountPoint, 2, false);
        if (!mounted) return SdState::MountError;
        if (SD.cardType() == CARD_NONE) {
            mounted = false;
            return SdState::NoCard;
        }
        return makeDirectory(archiveRoot) && makeDirectory(directory(SdStream::Telemetry)) &&
            makeDirectory(directory(SdStream::Commands)) ? SdState::Ready : SdState::MountError;
    }

    bool tail(SdStream stream, SdTail& result) override {
        auto* dir = opendir(directory(stream));
        if (!dir) return false;
        int readError = 0;
        for (;;) {
            errno = 0;
            const auto* entry = readdir(dir);
            if (!entry) {
                readError = errno;
                break;
            }
            uint32_t index = 0;
            int prefix = 0;
            if (sscanf(entry->d_name, "%6" SCNu32 "%n", &index, &prefix) == 1 && prefix == 6 &&
                strcasecmp(entry->d_name + prefix, ".ndjson") == 0 && index > result.index) {
                result.index = index;
            }
            delay(1);
        }
        closedir(dir);
        if (readError) return false;
        if (!result.index) return true;
        char path[64];
        filePath(path, stream, result.index);
        FILE* file = fopen(path, "rb");
        if (!file) return false;
        const bool positioned = fseek(file, 0, SEEK_END) == 0;
        const auto size = positioned ? ftell(file) : -1;
        if (size >= 0) {
            result.bytes = uint32_t(size);
            if (size > 0) {
                result.complete = fseek(file, -1, SEEK_END) == 0 && fgetc(file) == '\n';
            }
        }
        return fclose(file) == 0 && size >= 0;
    }

    SdState append(SdStream stream, uint32_t index, const char* text, size_t length) override {
        char path[64];
        filePath(path, stream, index);
        const int file = open(path, O_WRONLY | O_APPEND | O_CREAT, 0666);
        if (file < 0) return errno == ENOSPC ? SdState::Full : SdState::WriteError;
        errno = 0;
        const auto written = write(file, text, length);
        const int syncError = written == ssize_t(length) ? (fsync(file) == 0 ? 0 : errno) : errno;
        const int closeError = close(file) == 0 ? 0 : errno;
        if (written == ssize_t(length) && !syncError && !closeError) return SdState::Ready;
        return syncError == ENOSPC || closeError == ENOSPC ? SdState::Full : SdState::WriteError;
    }

    void end() {
        SD.end();
        spi_.end();
    }

    bool mounted = false;

private:
    SPIClass spi_{VSPI};
};

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
SdQueue queue;
SdArchiveStatus status;
bool accepting = false;
uint32_t commandCursor = 0;
uint32_t boot = 0;

void publish(const SdArchiveStatus& next) {
    portENTER_CRITICAL(&lock);
    status.state = next.state;
    status.mounted = next.mounted;
    status.totalBytes = next.totalBytes;
    status.freeBytes = next.freeBytes;
    status.written = next.written;
    status.lastWriteMs = next.lastWriteMs;
    portEXIT_CRITICAL(&lock);
}

void stopQueue() {
    portENTER_CRITICAL(&lock);
    accepting = false;
    status.dropped += queue.size();
    portEXIT_CRITICAL(&lock);
}

void submit(const SdItem& item) {
    portENTER_CRITICAL(&lock);
    if (!accepting || !queue.push(item)) ++status.dropped;
    portEXIT_CRITICAL(&lock);
}

void readCapacity(SdArchiveStatus& next) {
    next.totalBytes = SD.totalBytes();
    const auto used = next.totalBytes ? SD.usedBytes() : 0;
    next.freeBytes = used <= next.totalBytes ? next.totalBytes - used : 0;
}

void worker(void* context) {
    auto& telemetry = *static_cast<TelemetryService*>(context);
    CardFiles files;
    SdLog log(files, config::sdSegmentBytes);
    SdArchiveStatus info;
    info.state = log.begin(config::sdEnabled);
    info.mounted = files.mounted;
    if (info.state == SdState::Ready) readCapacity(info);
    publish(info);
    uint32_t lastCapacityMs = millis();
    const auto stationId = ESP.getEfuseMac();

    while (info.state == SdState::Ready) {
        SdItem item;
        portENTER_CRITICAL(&lock);
        const bool available = queue.pop(item);
        portEXIT_CRITICAL(&lock);
        if (!available) {
            delay(50);
            continue;
        }
        const auto epoch = item.stream == SdStream::Commands ? telemetry.status().clockEpochMs : 0;
        char line[1200];
        const size_t size = formatSdRecord(line, sizeof(line), item, stationId, epoch);
        info.state = log.append(item.stream, line, size);
        if (info.state == SdState::Ready) {
            ++info.written;
            info.lastWriteMs = uptimeMs();
        }
        if (info.state != SdState::Ready || millis() - lastCapacityMs >= 30000) {
            readCapacity(info);
            lastCapacityMs = millis();
            if (info.state == SdState::WriteError && info.totalBytes && !info.freeBytes) info.state = SdState::Full;
        }
        publish(info);
        delay(1);
    }
    stopQueue();
    if (info.state == SdState::WriteError || info.state == SdState::Full) {
        portENTER_CRITICAL(&lock);
        ++status.dropped;
        portEXIT_CRITICAL(&lock);
    }
    Serial.printf("SD archive: %s\n", sdStateName(info.state));
    files.end();
    vTaskDelete(nullptr);
}
}  // namespace

void beginSdArchive(TelemetryService& telemetry) {
    boot = telemetry.status().boot;
    portENTER_CRITICAL(&lock);
    accepting = true;
    status.state = SdState::Starting;
    portEXIT_CRITICAL(&lock);
    if (xTaskCreate(worker, "sd-archive", workerStack, &telemetry, 1, nullptr) != pdPASS) {
        SdArchiveStatus failed;
        failed.state = SdState::WorkerError;
        publish(failed);
        stopQueue();
    }
}

void archiveTelemetryOnSd(const Record& record) {
    SdItem item;
    item.reading = record;
    submit(item);
}

void archiveCommandsOnSd(const E220Receiver& radio) {
    SdItem item;
    item.stream = SdStream::Commands;
    item.reading.boot = boot;
    for (unsigned i = 0; i < 4; ++i) {
        const auto previous = commandCursor;
        if (!radio.commandEvent(commandCursor, item.command)) break;
        if (commandCursor - previous > 1) {
            portENTER_CRITICAL(&lock);
            status.dropped += commandCursor - previous - 1;
            portEXIT_CRITICAL(&lock);
        }
        submit(item);
    }
}

SdArchiveStatus sdArchiveStatus() {
    portENTER_CRITICAL(&lock);
    auto snapshot = status;
    snapshot.pending = accepting ? queue.size() : 0;
    portEXIT_CRITICAL(&lock);
    return snapshot;
}
}  // namespace mka
#else
namespace mka {
void beginSdArchive(TelemetryService&) {}
void archiveTelemetryOnSd(const Record&) {}
void archiveCommandsOnSd(const E220Receiver&) {}
SdArchiveStatus sdArchiveStatus() { return {}; }
}  // namespace mka
#endif
