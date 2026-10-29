#pragma once
#include <Arduino.h>
#include <WebServer.h>
#include "UiState.h"
#include "config.h"

// =============================================================================
//  NetManager — Wi-Fi, clock and the web dashboard. Read-only by design: the
//  web page can look at the meter but cannot reset or close anything. Every
//  action that changes a stored value stays on the device, behind a long press.
//
//  The meter always runs its own hotspot, so the dashboard works anywhere. If
//  secrets.h names a router it joins that too, and a router with internet is
//  what sets the clock (NTP) that bill dates come from.
// =============================================================================

class NetManager {
public:
    // False if the hotspot did not start. The meter carries on regardless.
    bool begin();

    // Serves any waiting web request and watches the router link. Never waits
    // for the network. `st` is what the dashboard reports: this frame's state.
    void tick(uint32_t now_ms, const UiState &st);

    const NetStatus &status() const { return status_; }

    // Wall clock in seconds, or 0 if NTP has not set it yet.
    uint32_t epoch() const { return status_.epoch; }

private:
    void handleApi();
    void handleQr();

    WebServer      server_{HTTP_PORT};
    NetStatus      status_;
    const UiState *st_        = nullptr;   // valid only inside tick()
    uint32_t       staSinceMs_ = 0;
    uint32_t       blynkLastMs_ = 0;      // 0 = push at the next chance
    bool           blynkUp_     = false;
};
