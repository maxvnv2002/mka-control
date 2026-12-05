#pragma once

#include "E220Profile.h"
#include "TxPower.h"

namespace mka {
// Drives a single asynchronous register change on the radio's owning loop.
template <class Radio>
class PowerChange {
public:
    enum class Result : uint8_t { Idle, Applying, Recovering, Applied, Failed };

    explicit PowerChange(Radio& radio) : radio_(radio) {}

    bool start(uint8_t targetDbm, uint32_t now) {
        if (busy() || !validPowerDbm(targetDbm) || !radio_.ready() || !radio_.verified()) return false;
        const auto target = Power((30 - targetDbm) / 3);
        if (!radio_.powerAllowed(target)) return false;
        resume_ = radio_.armed();
        if (!radio_.configurePower(target, now)) return false;
        target_ = target;
        result_ = Result::Applying;
        return true;
    }

    void poll(uint32_t now) {
        if (!busy()) return;
        const auto expected = result_ == Result::Applying ? target_ : Power::Dbm21;
        const bool ready = radio_.ready() && radio_.verified();
        if (radio_.error() != Radio::Error::None || (ready && radio_.profile().power() != expected)) {
            if (result_ == Result::Applying && radio_.configurePower(Power::Dbm21, now)) {
                result_ = Result::Recovering;
            } else {
                result_ = Result::Failed;
            }
        } else if (ready) {
            const bool resumed = !resume_ || radio_.arm();
            result_ = result_ == Result::Applying && resumed ? Result::Applied : Result::Failed;
        }
    }

    bool busy() const { return result_ == Result::Applying || result_ == Result::Recovering; }
    Result result() const { return result_; }
    void suppressResume() { resume_ = false; }

private:
    Radio& radio_;
    Result result_ = Result::Idle;
    Power target_ = Power::Dbm21;
    bool resume_ = false;
};
}  // namespace mka
