#pragma once

#include <cstring>

namespace mka {
enum class ConsoleCommand { None, Arm, Disarm, Status, Retry, Unknown };

class ConsoleInput {
public:
    ConsoleCommand push(int byte) {
        if (byte < 0) return ConsoleCommand::None;
        if (byte == '\r' || byte == '\n') {
            const auto command = invalid_ ? ConsoleCommand::Unknown : parse();
            size_ = 0;
            invalid_ = false;
            return command;
        }
        if (invalid_) return ConsoleCommand::None;
        if (byte == '\b' || byte == 0x7f) {
            if (size_) --size_;
        } else if (size_ == sizeof(line_) - 1 || (byte != '\t' && (byte < ' ' || byte > '~'))) {
            invalid_ = true;
        } else {
            line_[size_++] = char(byte);
        }
        return ConsoleCommand::None;
    }

private:
    ConsoleCommand parse() {
        size_t used = 0;
        bool space = false;
        for (size_t i = 0; i < size_; ++i) {
            const char c = line_[i];
            if (c == ' ' || c == '\t') {
                space = used != 0;
                continue;
            }
            if (space) line_[used++] = ' ';
            line_[used++] = c;
            space = false;
        }
        line_[used] = '\0';
        if (!used) return ConsoleCommand::None;
        if (strcmp(line_, "arm 21") == 0) return ConsoleCommand::Arm;
        if (strcmp(line_, "disarm") == 0) return ConsoleCommand::Disarm;
        if (strcmp(line_, "status") == 0) return ConsoleCommand::Status;
        if (strcmp(line_, "retry") == 0) return ConsoleCommand::Retry;
        return ConsoleCommand::Unknown;
    }

    char line_[32]{};
    size_t size_ = 0;
    bool invalid_ = false;
};
}  // namespace mka
