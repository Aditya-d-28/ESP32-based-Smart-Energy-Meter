// =============================================================================
//  ESP32 Smart Energy Meter — Phase 2
//
//  Reads a PZEM-004T v3.0, keeps its own kWh accumulator, survives power cuts,
//  and puts the lot on an ILI9341 driven by a rotary encoder. Phase 2 adds a
//  BESCOM bill, a UPI QR to pay it, and a read-only Wi-Fi dashboard.
//
//  Nothing in loop() blocks. That is not style: a blocking delay drops encoder
//  detents, and dropped detents are the difference between a menu that works
//  and one that does not.
// =============================================================================

#include <Arduino.h>
#include "Billing.h"
#include "DisplayManager.h"
#include "EnergyStore.h"
#include "InputManager.h"
#include "MenuSystem.h"
#include "MeterReader.h"
#include "NetManager.h"
#include "config.h"

#if USE_FAKE_METER
static FakeSource source;   // `pio run -e bench`: full UI, no mains, no PZEM
#else
static PzemSource source;
#endif

static MeterReader    meter(source);
static EnergyStore    energy;
static InputManager   input;
static MenuSystem     menu;
static DisplayManager display;
static NetManager     net;

static uint32_t lastCsvMs = 0;

// One header, then one line every SERIAL_CSV_MS. Stable and machine-readable —
// this pastes straight into a spreadsheet. Unknown values are left as empty
// fields rather than 0, because a spreadsheet averaging a column of injected
// zeroes will quietly lie to you.
static void printCsvHeader() {
    Serial.println();
    Serial.println(F("millis,voltage,current,power,pf,freq,"
                     "energy_ours_kWh,energy_pzem_kWh"));
}

static void printCsvField(float v, uint8_t dec) {
    Serial.print(',');
    if (!isnan(v)) Serial.print(v, dec);
}

static void printCsvLine(uint32_t now) {
    const Reading &r  = meter.last();
    const bool     ok = meter.commsOk();

    Serial.print(now);
    printCsvField(ok ? r.voltage_V    : NAN, 1);
    printCsvField(ok ? r.current_A    : NAN, 3);
    printCsvField(ok ? r.power_W      : NAN, 1);
    printCsvField(ok ? r.powerFactor  : NAN, 2);
    printCsvField(ok ? r.frequency_Hz : NAN, 2);
    Serial.print(',');
    Serial.print(energy.totalWh() / 1000.0, 4);
    printCsvField(ok ? r.energy_kWh : NAN, 3);
    Serial.println();
}

void setup() {
    Serial.begin(115200);

    // Restored before anything renders, so a power cut never shows the user a
    // momentary 0.000 kWh on the way back up.
    energy.begin();

    input.begin();
    meter.begin();

    if (!display.begin()) {
        // A dead panel is not a dead meter. Say so once and carry on measuring,
        // accumulating and logging over Serial.
        Serial.println(F("# TFT init check failed - continuing headless"));
    }
    display.splash();

    // After the splash is up: the hotspot takes a moment to start, and the
    // screen should not sit blank meanwhile.
    const bool apOk = net.begin();

    Serial.print(F("# "));
    Serial.print(F(FW_NAME));
    Serial.print(' ');
    Serial.print(F(FW_VERSION));
#if USE_FAKE_METER
    Serial.print(F("  [BENCH BUILD - SYNTHETIC READINGS]"));
#endif
    Serial.println();
    Serial.print(F("# restored total: "));
    Serial.print(energy.totalWh() / 1000.0, 4);
    Serial.println(F(" kWh"));
    if (apOk) {
        Serial.print(F("# dashboard: join Wi-Fi \"" WIFI_AP_SSID "\", open http://"));
        Serial.println(net.status().apIp);
    } else {
        Serial.println(F("# Wi-Fi hotspot failed to start - dashboard unavailable"));
    }
    if (net.status().rtcOk) {
        Serial.print(F("# RTC: DS3231 found, clock "));
        Serial.println(net.epoch() ? F("set from it") : F("not set yet (waits for NTP)"));
    } else {
        Serial.println(F("# RTC: no DS3231 on SDA 21 / SCL 22 - clock comes from NTP only"));
    }
#ifdef SECRETS_ARE_EXAMPLE
    Serial.println(F("# using secrets.example.h - default hotspot password, no UPI payee"));
#endif
    printCsvHeader();
}

void loop() {
    const uint32_t now = millis();

    // Drain the input queue: one poll() yields at most one event, and a fast
    // spin of the encoder can have several waiting.
    for (UiEvent e = input.poll(); e != UiEvent::NONE; e = input.poll()) {
        display.wake(now);
        switch (menu.handle(e, now)) {
            case MenuAction::RESET_SESSION:
                energy.resetSession(now);
                meter.resetStats(now);
                break;
            case MenuAction::BRIGHTNESS_UP:
                display.nudgeBrightness(BACKLIGHT_STEP);
                break;
            case MenuAction::BRIGHTNESS_DOWN:
                display.nudgeBrightness(-(int16_t)BACKLIGHT_STEP);
                break;
            case MenuAction::CLOSE_CYCLE:
                energy.closeCycle(now, net.epoch());
                break;
            case MenuAction::NONE:
                break;
        }
    }

    menu.tick(now);

    if (meter.poll(now)) {
        // A failed read contributes NaN, which whDelta() treats as zero energy
        // while still re-baselining the clock. The outage is under-counted, not
        // guessed at, and the stored total cannot be corrupted by it.
        energy.update(meter.lastReadOk() ? meter.last().power_W : NAN, now);
    }
    energy.tick(now);

    UiState st;
    st.reading    = &meter.last();
    st.stats      = &meter.stats();
    st.commsOk    = meter.commsOk();
    st.failCount  = meter.failCount();
    st.totalWh    = energy.totalWh();
    st.sessionWh  = energy.sessionWh();
    st.lastSaveMs = energy.lastSaveMs();
    st.everSaved  = energy.everSaved();
    st.cycleWh       = energy.cycleWh();
    st.cycleBill     = computeBill(TARIFF, st.cycleWh / 1000.0, SANCTIONED_LOAD_KW);
    st.hasLastBill   = energy.hasLastBill();
    // Recomputed from its units rather than stored, so it always matches the
    // tariff in Billing.h — re-flashing a new tariff re-prices the last bill.
    st.lastBill      = computeBill(TARIFF, energy.lastBillWh() / 1000.0, SANCTIONED_LOAD_KW);
    st.lastBillEpoch = energy.lastBillEpoch();
    st.net           = &net.status();
    display.tick(now, menu, st);
    net.tick(now, st);

    if (elapsedMs(now, lastCsvMs) >= SERIAL_CSV_MS) {
        lastCsvMs = now;
        printCsvLine(now);
    }
}
