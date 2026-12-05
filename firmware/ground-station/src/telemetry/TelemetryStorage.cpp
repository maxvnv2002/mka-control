#include "TelemetryStorage.h"

#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace mka {
namespace {
static_assert(config::segmentRecords * Record::maxDiskSize < UINT16_MAX, "Journal offset capacity");

enum class DiskRead { Record, End, Damaged, Error };

DiskRead readRecord(int file, Record& record) {
    uint8_t data[Record::maxDiskSize];
    const auto prefix = ::read(file, data, Record::diskPrefix);
    if (prefix == 0) return DiskRead::End;
    if (prefix < 0) return DiskRead::Error;
    if (prefix != Record::diskPrefix) return DiskRead::Damaged;
    const auto length = Record::diskSize(data[offsetof(Record, size)]);
    if (!length) return DiskRead::Damaged;
    const auto suffix = ::read(file, data + prefix, length - prefix);
    if (suffix < 0) return DiskRead::Error;
    return size_t(suffix) == length - prefix && record.readDisk(data, length)
        ? DiskRead::Record : DiskRead::Damaged;
}
}  // namespace

void HistoryMatch::add(uint32_t sequence, uint32_t id, uint32_t requested) {
    if (id == requested) exact = sequence;
    if (id > requested && (!firstHigher || sequence < firstHigher)) firstHigher = sequence;
    newest = std::max(newest, sequence);
}

size_t TelemetryStorage::Segment::upperBound(uint32_t after) const {
    size_t low = 0, high = count;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (sequence(middle) <= after) low = middle + 1;
        else high = middle;
    }
    return low;
}

void TelemetryStorage::path(size_t slot, char (&name)[pathSize]) const {
    snprintf(name, sizeof(name), "%s/%s-%u.bin", directory_,
             config::injection ? "test" : "live", unsigned(slot));
}

void TelemetryStorage::begin(const char* directory) {
    if (!directory || strlen(directory) >= sizeof(directory_)) return;
    strcpy(directory_, directory);
    status_.enabled = true;

    uint32_t newestSequence = 0;
    for (size_t slot = 0; slot < config::segmentCount; ++slot) {
        recover(slot);
        const auto& segment = segments_[slot];
        if (segment.count && segment.sequence(segment.count - 1) > newestSequence) {
            newestSequence = segment.sequence(segment.count - 1);
            active_ = slot;
        }
    }
}

void TelemetryStorage::index(Segment& segment, const Record& record) {
    auto& entry = segment.entries[segment.count++];
    entry = {record.time, record.utc, record.sequence, record.boot, 0, 0, segment.bytes, 0, record.anchor()};
    segment.bytes += Record::diskSize(record.size);
    if (!entry.anchor) {
        Packet packet{};
        record.decodePacket(packet);
        entry.session = packet.session;
        entry.packet = packet.id;
        entry.spacecraft = packet.spacecraft;
        ++segment.packets;
        ++status_.records;
    }
}

void TelemetryStorage::recover(size_t slot) {
    char name[pathSize];
    path(slot, name);
    const int file = open(name, O_RDONLY);
    if (file < 0) {
        if (errno != ENOENT) ++status_.readErrors;
        return;
    }
    auto& segment = segments_[slot];
    Record record;
    while (segment.count < config::segmentRecords) {
        const auto result = readRecord(file, record);
        if (result == DiskRead::End) break;
        if (result != DiskRead::Record ||
            (segment.count && record.sequence <= segment.sequence(segment.count - 1))) {
            segment.sealed = true;
            ++status_.damagedSegments;
            if (result == DiskRead::Error) ++status_.readErrors;
            break;
        }
        index(segment, record);
    }
    close(file);
}

bool TelemetryStorage::rotate() {
    const int slot = (active_ + 1) % config::segmentCount;
    char name[pathSize];
    path(slot, name);
    if (unlink(name) != 0 && errno != ENOENT) return false;
    auto& segment = segments_[slot];
    status_.rotatedRecords += segment.packets;
    status_.records -= segment.packets;
    segment.count = 0;
    segment.packets = 0;
    segment.bytes = 0;
    segment.sealed = false;
    active_ = slot;
    return true;
}

void TelemetryStorage::append(const Record* records, size_t count) {
    if (!status_.enabled) return;
    while (count) {
        if (active_ < 0 || segments_[active_].sealed ||
            segments_[active_].count == config::segmentRecords) {
            if (!rotate()) {
                ++status_.writeErrors;
                return;
            }
        }
        auto& segment = segments_[active_];
        const size_t chunk = std::min({count, config::segmentRecords - segment.count, config::writeBatch});
        uint8_t encoded[config::writeBatch * Record::maxDiskSize];
        size_t bytes = 0;
        for (size_t i = 0; i < chunk; ++i) {
            const size_t length = records[i].writeDisk(encoded + bytes);
            if (!length) {
                ++status_.writeErrors;
                return;
            }
            bytes += length;
        }
        char name[pathSize];
        path(active_, name);
        const int file = open(name, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (file < 0) {
            segment.sealed = true;
            ++status_.writeErrors;
            return;
        }
        const bool flushed = write(file, encoded, bytes) == static_cast<ssize_t>(bytes) && fsync(file) == 0;
        const bool closed = close(file) == 0;
        if (!flushed || !closed) {
            segment.sealed = true;
            ++status_.writeErrors;
            return;
        }
        for (size_t i = 0; i < chunk; ++i) index(segment, records[i]);
        records += chunk;
        count -= chunk;
    }
}

uint32_t TelemetryStorage::oldest() const {
    return next(0);
}

uint32_t TelemetryStorage::newest() const {
    uint32_t newestSequence = 0;
    for (const auto& segment : segments_) {
        if (segment.count) newestSequence = std::max(newestSequence, segment.sequence(segment.count - 1));
    }
    return newestSequence;
}

uint32_t TelemetryStorage::newestPacket(int spacecraft) const {
    uint32_t newestSequence = 0;
    for (const auto& segment : segments_) {
        for (size_t i = segment.count; i > 0; --i) {
            const auto& entry = segment.entries[i - 1];
            if (!entry.anchor && (spacecraft < 0 || entry.spacecraft == spacecraft)) {
                newestSequence = std::max(newestSequence, segment.sequence(i - 1));
                break;
            }
        }
    }
    return newestSequence;
}

uint32_t TelemetryStorage::next(uint32_t after) const {
    uint32_t nextSequence = 0;
    for (const auto& segment : segments_) {
        const size_t slot = segment.upperBound(after);
        if (slot == segment.count) continue;
        const auto sequence = segment.sequence(slot);
        if (!nextSequence || sequence < nextSequence) nextSequence = sequence;
    }
    return nextSequence;
}

bool TelemetryStorage::read(uint32_t sequence, Record& out) {
    if (!sequence) return false;
    for (size_t i = 0; i < config::segmentCount; ++i) {
        const auto& segment = segments_[i];
        const size_t slot = segment.upperBound(sequence - 1);
        if (slot == segment.count || segment.sequence(slot) != sequence) continue;
        char name[pathSize];
        path(i, name);
        const int file = open(name, O_RDONLY);
        if (file >= 0) {
            const auto offset = off_t(segment.entries[slot].offset);
            const bool valid = lseek(file, offset, SEEK_SET) == offset &&
                readRecord(file, out) == DiskRead::Record && out.sequence == sequence;
            close(file);
            if (valid) return true;
        }
        ++status_.readErrors;
        break;
    }
    return false;
}

uint64_t TelemetryStorage::anchorFor(uint32_t boot) const {
    for (const auto& segment : segments_) {
        for (size_t i = 0; i < segment.count; ++i) {
            const auto& entry = segment.entries[i];
            if (entry.anchor && entry.boot == boot) return entry.time;
        }
    }
    return 0;
}

uint64_t TelemetryStorage::latestUtc() const {
    uint32_t newestSequence = 0;
    uint64_t time = 0;
    for (const auto& segment : segments_) {
        for (size_t i = segment.count; i > 0 && segment.sequence(i - 1) > newestSequence; --i) {
            const auto& entry = segment.entries[i - 1];
            if (entry.anchor) continue;
            const uint64_t epoch = entry.utc ? 0 : anchorFor(entry.boot);
            if (entry.utc || epoch) {
                newestSequence = entry.sequence;
                time = entry.utc ? entry.utc : epoch + entry.time;
                break;
            }
        }
    }
    return time;
}

bool TelemetryStorage::hasBoot(uint32_t boot) const {
    for (const auto& segment : segments_) {
        for (size_t i = 0; i < segment.count; ++i) {
            if (segment.entries[i].boot == boot) return true;
        }
    }
    return false;
}

void TelemetryStorage::match(const SampleIdentity& identity, HistoryMatch& result) const {
    for (const auto& segment : segments_) {
        for (size_t i = 0; i < segment.count; ++i) {
            const auto& entry = segment.entries[i];
            if (!entry.anchor && entry.spacecraft == identity.spacecraft &&
                entry.session == identity.session) {
                result.add(entry.sequence, entry.packet, identity.packet);
            }
        }
    }
}
}  // namespace mka
