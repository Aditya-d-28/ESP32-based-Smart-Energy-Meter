#include "MeterReader.h"
#include "EnergyStore.h"  // elapsedMs()
#include <PZEM004Tv30.h>
#include <math.h>

// =============================================================================
//  PzemSource
// =============================================================================

// Constructed on first use, not at global scope: the library's constructor
// calls Serial2.begin(), and running that before the Arduino core has finished
// starting up is asking for trouble. First call comes from begin(), in setup().
static PZEM004Tv30 &pzem() {
    static PZEM004Tv30 dev(Serial2, PIN_PZEM_RX, PIN_PZEM_TX);
    return dev;
}

void PzemSource::begin() { pzem(); }

Reading PzemSource::sample() {
    Reading r;
    // The library caches a Modbus frame for 200 ms, so these six calls cost one
    // transaction. Each returns NAN if that transaction failed.
    r.voltage_V    = pzem().voltage();
    r.current_A    = pzem().current();
    r.power_W      = pzem().power();
    r.energy_kWh   = pzem().energy();
    r.frequency_Hz = pzem().frequency();
    r.powerFactor  = pzem().pf();

    // Voltage is the canonical liveness check: a working mains meter always has
    // one, whereas current and power are legitimately zero with no load.
    r.valid = !isnan(r.voltage_V);
    return r;
}

// =============================================================================
//  FakeSource — bench mode
// =============================================================================

void FakeSource::begin() { lastMs_ = millis(); }

Reading FakeSource::sample() {
    const uint32_t now = millis();
    const double   t   = now / 1000.0;

    Reading r;
    reads_++;

#if FAKE_FAIL_EVERY > 0
    // Lets the comms-error banner be exercised without unplugging anything.
    if (reads_ % (uint32_t)FAKE_FAIL_EVERY == 0) return r;  // all NAN, valid=false
#endif

    // Slow 120 s sine over roughly one bulb to one kettle, so every digit on the
    // live page moves and the statistics page has something to chew on.
    const double power = 560.0 + 540.0 * sin(TWO_PI * t / 120.0);
    // Mains wanders a couple of volts and jitters; a rock-steady 230.0 on screen
    // would look fake and would not exercise the min/max tracking.
    const double volts = 230.0 + 2.5 * sin(TWO_PI * t / 47.0)
                               + (random(-40, 41) / 100.0);
    const double pf    = 0.97 + (random(0, 21) / 1000.0);

    r.voltage_V    = (float)volts;
    r.power_W      = (float)power;
    r.current_A    = (float)(power / (volts * pf));
    r.frequency_Hz = (float)(50.0 + random(-5, 6) / 100.0);
    r.powerFactor  = (float)pf;

    energy_kWh_ += power * (elapsedMs(now, lastMs_) / 3600000.0) / 1000.0;
    lastMs_      = now;
    r.energy_kWh = (float)energy_kWh_;
    r.valid      = true;
    return r;
}

// =============================================================================
//  MeterReader
// =============================================================================

void MeterReader::begin() {
    src_.begin();
    resetStats(millis());
}

bool MeterReader::poll(uint32_t now_ms) {
    if (started_ && elapsedMs(now_ms, lastPollMs_) < METER_POLL_MS) return false;
    lastPollMs_ = now_ms;
    started_    = true;

    const Reading r = src_.sample();
    lastReadOk_     = r.valid;
    if (!r.valid) {
        // Saturate rather than wrap; the exact count past the limit is noise.
        if (fails_ < 0xFFFF) fails_++;
        // last_ is deliberately left alone. One dropped frame is routine; the
        // display keeps the previous value until commsOk() gives up entirely.
        return true;
    }

    fails_ = 0;
    last_  = r;

    if (r.power_W > stats_.peakW) stats_.peakW = r.power_W;
    if (isnan(stats_.minV) || r.voltage_V < stats_.minV) stats_.minV = r.voltage_V;
    if (isnan(stats_.maxV) || r.voltage_V > stats_.maxV) stats_.maxV = r.voltage_V;
    stats_.sumW += r.power_W;
    stats_.samples++;
    return true;
}

void MeterReader::resetStats(uint32_t now_ms) {
    stats_         = Stats();
    stats_.startMs = now_ms;
}
