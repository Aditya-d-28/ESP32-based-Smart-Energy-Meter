#pragma once
#include <Arduino.h>
#include "config.h"

// =============================================================================
//  MeterReader — polling, comms health and session statistics on top of a
//  swappable measurement source.
// =============================================================================

// One sample. Every field is NAN when the read failed — never 0, because 0 W is
// a perfectly valid reading and must not be confused with "I don't know".
struct Reading {
    float voltage_V    = NAN;
    float current_A    = NAN;
    float power_W      = NAN;
    float energy_kWh   = NAN;   // the PZEM's own counter, for comparison
    float frequency_Hz = NAN;
    float powerFactor  = NAN;
    bool  valid        = false;
};

// Session statistics, derived from the sample stream.
struct Stats {
    float    peakW    = 0.0f;
    float    minV     = NAN;
    float    maxV     = NAN;
    double   sumW     = 0.0;    // for the running average
    uint32_t samples  = 0;
    uint32_t startMs  = 0;

    float avgW() const { return samples ? (float)(sumW / samples) : 0.0f; }
};

// Anything that can produce a Reading. The real module and the bench fake both
// implement this, which is the whole point: the UI, the accumulator and the menu
// never learn whether a PZEM is attached.
class IMeterSource {
public:
    virtual ~IMeterSource() {}
    virtual void    begin()  = 0;
    virtual Reading sample() = 0;
};

// -----------------------------------------------------------------------------
//  Real PZEM-004T v3.0 over UART2.
// -----------------------------------------------------------------------------
class PzemSource : public IMeterSource {
public:
    void    begin() override;
    Reading sample() override;
};

// -----------------------------------------------------------------------------
//  Bench fake: plausible synthetic readings, no hardware.
// -----------------------------------------------------------------------------
class FakeSource : public IMeterSource {
public:
    void    begin() override;
    Reading sample() override;

private:
    double   energy_kWh_ = 0.0;   // stands in for the PZEM's internal counter
    uint32_t lastMs_     = 0;
    uint32_t reads_      = 0;
};

// -----------------------------------------------------------------------------
//  The poller itself.
// -----------------------------------------------------------------------------
class MeterReader {
public:
    explicit MeterReader(IMeterSource &src) : src_(src) {}

    void begin();

    // Non-blocking; takes a sample at most every METER_POLL_MS.
    // Returns true on the loop iteration where a fresh sample was taken.
    bool poll(uint32_t now_ms);

    // Last GOOD sample. A single dropped Modbus frame is normal, so this is not
    // cleared on one failure — the UI keeps showing it until commsOk() goes
    // false, at which point it stops showing numbers at all.
    const Reading &last()  const { return last_; }
    const Stats   &stats() const { return stats_; }

    // Whether the most recent read specifically succeeded. Energy integration
    // uses this: an unknown power must contribute nothing, not the last one.
    bool lastReadOk() const { return lastReadOk_; }

    // False once COMMS_FAIL_LIMIT reads have failed back to back. The UI shows
    // an error instead of stale numbers rather than pretending it still knows.
    bool     commsOk()   const { return fails_ < COMMS_FAIL_LIMIT; }
    uint16_t failCount() const { return fails_; }

    void resetStats(uint32_t now_ms);

private:
    IMeterSource &src_;
    Reading   last_;
    Stats     stats_;
    uint32_t  lastPollMs_ = 0;
    uint16_t  fails_      = 0;
    bool      started_    = false;
    bool      lastReadOk_ = false;
};
