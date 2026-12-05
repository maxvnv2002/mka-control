#pragma once

#include "E220Profile.h"

namespace mka {
class BootArm {
public:
    enum class Result : uint8_t {
        Manual, Pending, Armed, Suppressed, ManualOverride, InitializationFailed, Blocked
    };

    explicit BootArm(bool automatic) : result_(automatic ? Result::Pending : Result::Manual) {}

    // Called after polling the radio and handling local console input.
    template <class Radio>
    bool poll(Radio& radio, uint32_t session) {
        if (result_ != Result::Pending) return false;
        if (radio.error() != Radio::Error::None) {
            result_ = Result::InitializationFailed;
            reason_ = radio.errorName();
            return false;
        }
        if (!radio.ready()) return false;
        if (!session) return block("session_unavailable");
        if (radio.armed()) {
            result_ = Result::ManualOverride;
            return false;
        }
        if (!radio.verified() || radio.profile().power() != Power::Dbm21 || !radio.arm()) {
            return block("profile_not_qualified");
        }
        result_ = Result::Armed;
        return true;
    }

    void suppress() {
        if (result_ == Result::Pending || result_ == Result::Armed || result_ == Result::ManualOverride) {
            result_ = Result::Suppressed;
            reason_ = "manual_disarm";
        }
    }

    Result result() const { return result_; }
    const char* reason() const { return reason_; }
    const char* resultName() const {
        switch (result_) {
            case Result::Manual: return "manual";
            case Result::Pending: return "pending";
            case Result::Armed: return "armed";
            case Result::Suppressed: return "suppressed";
            case Result::ManualOverride: return "manual_override";
            case Result::InitializationFailed: return "initialization_failed";
            case Result::Blocked: return "blocked";
        }
        return "unknown";
    }

private:
    bool block(const char* reason) {
        result_ = Result::Blocked;
        reason_ = reason;
        return false;
    }

    Result result_;
    const char* reason_ = nullptr;
};
}  // namespace mka
