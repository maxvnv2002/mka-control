#pragma once

#include <ConsoleInput.h>
#include <E220.h>
#include <OnboardLink.h>

namespace simulator {
inline const char* execute(mka::ConsoleCommand command, mka::E220& radio, mka::OnboardLink& onboard,
                           uint32_t session, uint32_t now) {
    switch (command) {
        case mka::ConsoleCommand::Disarm:
            radio.disarm();
            onboard.cancelAck();
            onboard.cancelPower(now);
            return "Radio TX disabled\n";
        case mka::ConsoleCommand::Arm:
            if (radio.armed()) return "Radio TX already enabled\n";
            if (!session) return "Cannot arm: radio session unavailable\n";
            if (!radio.ready() || radio.profile().power() != mka::Power::Dbm21 || !radio.arm()) {
                return "Cannot arm: E220 is not ready at 21 dBm\n";
            }
            onboard.resetWindow(now);
            return "Radio TX enabled\n";
        case mka::ConsoleCommand::Retry:
            if (radio.armed()) return "Disarm radio TX before retry\n";
            if (!radio.configurePower(mka::Power::Dbm21, now)) return "Cannot retry E220 configuration now\n";
            onboard.cancelPower(now, true);
            return "E220 configuration retry started\n";
        case mka::ConsoleCommand::Unknown:
            return "Unknown command. Use arm 21, disarm, status, or retry.\n";
        case mka::ConsoleCommand::Status:
        case mka::ConsoleCommand::None:
            return nullptr;
    }
    return nullptr;
}
}  // namespace simulator
