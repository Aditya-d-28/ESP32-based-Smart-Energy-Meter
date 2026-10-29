#pragma once
#include <stdint.h>
#include "Billing.h"
#include "MeterReader.h"

// =============================================================================
//  One frame's worth of state, gathered by main.cpp and read by both the TFT
//  (DisplayManager) and the web dashboard (NetManager). Neither of them talks
//  to the meter or the store directly.
// =============================================================================

enum class StaState : uint8_t {
    OFF,          // no router configured
    CONNECTING,
    CONNECTED,
    GAVE_UP,      // router absent or refused; hotspot-only until reboot
};

struct NetStatus {
    char     apIp[16]  = "";
    StaState sta       = StaState::OFF;
    char     staIp[16] = "";
    uint32_t epoch     = 0;   // wall clock in seconds, 0 until NTP or the RTC set it
    bool     rtcOk     = false;  // a DS3231 answered at boot
};

struct UiState {
    const Reading   *reading       = nullptr;
    const Stats     *stats         = nullptr;
    bool             commsOk       = true;
    uint16_t         failCount     = 0;
    double           totalWh       = 0.0;
    double           sessionWh     = 0.0;
    uint32_t         lastSaveMs    = 0;
    bool             everSaved     = false;

    double           cycleWh       = 0.0;
    Bill             cycleBill;               // running bill for the open cycle
    bool             hasLastBill   = false;
    Bill             lastBill;
    uint32_t         lastBillEpoch = 0;       // 0 = closed before the clock was set

    const NetStatus *net           = nullptr;
};
