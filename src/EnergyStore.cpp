#include "EnergyStore.h"
#include <math.h>

namespace {
constexpr const char *NVS_NS       = "energy";
constexpr const char *KEY_TOTAL_WH = "total_wh";
constexpr const char *KEY_SESS_WH  = "sess_wh";
constexpr const char *KEY_CYC_WH   = "cyc_wh";    // total when this cycle began
constexpr const char *KEY_BILL_WH  = "bill_wh";   // what the last closed cycle used
constexpr const char *KEY_BILL_TS  = "bill_ts";   // when it was closed, epoch s

// Stored values that are NaN, negative or beyond the total are corrupt; fall
// back to `fallback` rather than billing or displaying nonsense.
double sane(double v, double total, double fallback) {
    return (isnan(v) || v < 0.0 || v > total) ? fallback : v;
}
}  // namespace

void EnergyStore::begin() {
    prefs_.begin(NVS_NS, false);
    // isKey() first, rather than leaning on getDouble's default. Functionally
    // identical, but reading an absent key makes Preferences log an ERROR line
    // to Serial — which on a virgin meter lands in the middle of the CSV stream
    // that is supposed to paste cleanly into a spreadsheet.
    totalWh_       = prefs_.isKey(KEY_TOTAL_WH) ? prefs_.getDouble(KEY_TOTAL_WH, 0.0) : 0.0;
    sessionBaseWh_ = prefs_.isKey(KEY_SESS_WH)  ? prefs_.getDouble(KEY_SESS_WH, 0.0)  : 0.0;

    // A corrupt or absurd stored value would otherwise poison every future
    // reading; treat it as a fresh meter rather than displaying nonsense.
    if (isnan(totalWh_) || totalWh_ < 0.0) totalWh_ = 0.0;
    sessionBaseWh_ = sane(sessionBaseWh_, totalWh_, totalWh_);

    // Absent on a meter that has never closed a bill: the first cycle then
    // runs from zero, i.e. everything since the meter was installed.
    cycleBaseWh_ = sane(prefs_.isKey(KEY_CYC_WH) ? prefs_.getDouble(KEY_CYC_WH, 0.0) : 0.0,
                        totalWh_, totalWh_);
    hasLastBill_ = prefs_.isKey(KEY_BILL_WH);
    if (hasLastBill_) {
        lastBillWh_    = sane(prefs_.getDouble(KEY_BILL_WH, 0.0), totalWh_, 0.0);
        lastBillEpoch_ = prefs_.isKey(KEY_BILL_TS) ? prefs_.getULong(KEY_BILL_TS, 0) : 0;
    }
    savedWh_ = totalWh_;
}

void EnergyStore::update(double power_W, uint32_t now_ms) {
    if (!integrating_) {
        // First sample after boot: establish the clock baseline only. Crediting
        // power for the milliseconds spent booting would be inventing energy.
        lastIntegrateMs_ = now_ms;
        integrating_     = true;
        return;
    }
    const uint32_t dt = elapsedMs(now_ms, lastIntegrateMs_);
    lastIntegrateMs_  = now_ms;
    totalWh_         += whDelta(power_W, dt, POWER_CUTOFF_W);
}

void EnergyStore::tick(uint32_t now_ms) {
    if (elapsedMs(now_ms, lastSaveCheckMs_) < NVS_SAVE_MS) return;
    // Reset the schedule even when we skip the write, otherwise an idle meter
    // re-evaluates this every single loop for the rest of its life.
    lastSaveCheckMs_ = now_ms;
    if (fabs(totalWh_ - savedWh_) < NVS_SAVE_MIN_DELTA_WH) return;
    save(now_ms);
}

void EnergyStore::resetSession(uint32_t now_ms) {
    sessionBaseWh_ = totalWh_;
    // Rare, user-initiated: worth a write straight away so a power cut a second
    // later doesn't resurrect the session the user just cleared.
    prefs_.putDouble(KEY_SESS_WH, sessionBaseWh_);
    save(now_ms);
}

void EnergyStore::closeCycle(uint32_t now_ms, uint32_t epoch) {
    lastBillWh_    = cycleWh();
    lastBillEpoch_ = epoch;
    hasLastBill_   = true;
    cycleBaseWh_   = totalWh_;
    // Written straight away for the same reason as resetSession(): a power cut
    // must not reopen a bill the user has just closed. Rare, so endurance is
    // no concern.
    //
    // Order matters, because the three keys are not written atomically. The
    // new cycle start goes first: a cut after it leaves Last Bill showing the
    // previous close (stale). The other way round, the next bill would charge
    // again for units already billed. Stale beats double-charged.
    prefs_.putDouble(KEY_CYC_WH, cycleBaseWh_);
    prefs_.putDouble(KEY_BILL_WH, lastBillWh_);
    prefs_.putULong(KEY_BILL_TS, lastBillEpoch_);
    save(now_ms);
}

void EnergyStore::save(uint32_t now_ms) {
    prefs_.putDouble(KEY_TOTAL_WH, totalWh_);
    savedWh_    = totalWh_;
    lastSaveMs_ = now_ms;
    everSaved_  = true;
}
