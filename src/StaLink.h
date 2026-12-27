#pragma once
#include <stdint.h>
#include "config.h"

// =============================================================================
//  When to chase the router and when to leave it alone. No Arduino in here, so
//  test/test_logic.cpp can run it on the host; NetManager makes the Wi-Fi calls.
// =============================================================================

enum class StaState : uint8_t {
    OFF,          // no router configured
    CONNECTING,
    CONNECTED,
    WAITING,      // router absent or refused; hotspot-only until the next retry
};

enum class StaAction : uint8_t {
    NONE,
    CONNECTED,    // the link just came up
    LOST,         // the link just dropped
    STOP,         // this attempt ran out of time: leave the radio to the hotspot
    RETRY,        // STA_RETRY_MS after the last attempt began: try once more
};

// `sinceAttempt_ms` counts from the start of the latest attempt (or from the
// moment the link dropped), so attempts start STA_RETRY_MS apart.
static inline StaAction staNext(StaState s, bool up, uint32_t sinceAttempt_ms) {
    switch (s) {
        case StaState::CONNECTING:
            if (up) return StaAction::CONNECTED;
            return sinceAttempt_ms >= STA_GIVEUP_MS ? StaAction::STOP : StaAction::NONE;
        case StaState::CONNECTED:
            return up ? StaAction::NONE : StaAction::LOST;
        case StaState::WAITING:
            return sinceAttempt_ms >= STA_RETRY_MS ? StaAction::RETRY : StaAction::NONE;
        default:
            return StaAction::NONE;
    }
}
