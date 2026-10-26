#pragma once
#include <stdint.h>
#include "config.h"

// =============================================================================
//  EnergyStore — our own kWh accumulator + NVS persistence.
//  This is the core of the project: the PZEM has its own counter, but a real
//  meter owns its reading, so we integrate power ourselves and persist it.
// =============================================================================

// ---- Pure integration maths -------------------------------------------------
// Kept outside the ARDUINO guard below on purpose: test/test_logic.cpp compiles
// this header on the host to check the maths without an ESP32 attached.

// Milliseconds between two millis() samples. Unsigned subtraction wraps
// correctly, so this stays right across the ~49.7-day millis() rollover — which
// a meter left running WILL eventually hit.
static inline uint32_t elapsedMs(uint32_t now, uint32_t then) { return now - then; }

// Watt-hours accrued by `power_W` over `elapsed_ms`.
//
// Two deliberate choices:
//  * double, not float. float's 24-bit mantissa cannot represent the ~0.03 Wh
//    added each second once the total is in the thousands of Wh, so a float
//    accumulator silently stops advancing. Visible within days of running.
//  * the comparison is `!(power > cutoff)` rather than `power <= cutoff` so a
//    NaN power (failed PZEM read) falls into the zero branch instead of
//    propagating NaN into the stored total. A bad read must never corrupt it.
static inline double whDelta(double power_W, uint32_t elapsed_ms, double cutoff_W) {
    if (!(power_W > cutoff_W)) return 0.0;
    return power_W * (elapsed_ms / 3600000.0);
}

#ifdef ARDUINO
#include <Preferences.h>

class EnergyStore {
public:
    // Restores the stored total from NVS. Must be called before the first
    // render so the user never sees a momentary 0.000 kWh after a power cut.
    void begin();

    // Integrate one sample. Call with the raw power from the meter — NaN is
    // safe and simply contributes nothing, while still re-baselining the clock
    // so a comms outage is not retroactively billed at the recovery power.
    void update(double power_W, uint32_t now_ms);

    // Periodic NVS save. Cheap to call every loop; it decides internally.
    void tick(uint32_t now_ms);

    void resetSession(uint32_t now_ms);

    // Ends the billing cycle, like a meter reader's visit: what the cycle used
    // becomes the last bill and a new cycle starts from here. `epoch` is the
    // wall-clock time if known, 0 if not (no NTP yet).
    void closeCycle(uint32_t now_ms, uint32_t epoch);

    double   totalWh()    const { return totalWh_; }
    double   sessionWh()  const { return totalWh_ - sessionBaseWh_; }
    double   cycleWh()    const { return totalWh_ - cycleBaseWh_; }
    uint32_t lastSaveMs() const { return lastSaveMs_; }   // millis() of last write
    bool     everSaved()  const { return everSaved_; }

    bool     hasLastBill()   const { return hasLastBill_; }
    double   lastBillWh()    const { return lastBillWh_; }
    uint32_t lastBillEpoch() const { return lastBillEpoch_; }  // 0 = date unknown

private:
    void save(uint32_t now_ms);

    Preferences prefs_;
    double   totalWh_         = 0.0;
    double   sessionBaseWh_   = 0.0;
    double   cycleBaseWh_     = 0.0;
    double   lastBillWh_      = 0.0;
    uint32_t lastBillEpoch_   = 0;
    bool     hasLastBill_     = false;
    double   savedWh_         = 0.0;   // what NVS currently holds
    uint32_t lastIntegrateMs_ = 0;
    uint32_t lastSaveCheckMs_ = 0;     // when we last evaluated the save schedule
    uint32_t lastSaveMs_      = 0;     // when we last actually wrote
    bool     integrating_     = false;
    bool     everSaved_       = false;
};

#endif  // ARDUINO
