#pragma once
#include <stdint.h>

// =============================================================================
//  Smart Energy Meter — configuration
//  Every pin, interval and threshold lives here. Nothing magic in the .cpp files.
//  Credentials do not: they live in secrets.h (gitignored), see below.
// =============================================================================

#define FW_NAME    "Smart Energy Meter"
#define FW_VERSION "2.0.0-phase2"

// Wi-Fi passwords and the UPI payee. Copy secrets.example.h to secrets.h and
// fill it in; until then the example builds, so a fresh clone still compiles.
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
static_assert(sizeof(WIFI_AP_PASSWORD) - 1 >= 8 && sizeof(WIFI_AP_PASSWORD) - 1 <= 63,
              "WIFI_AP_PASSWORD must be 8-63 characters, or WPA2 refuses to start the hotspot");

// -----------------------------------------------------------------------------
//  Pin map — ESP32 DevKit V1, 30-pin variant
// -----------------------------------------------------------------------------
//  !! 30-pin boards are NOT standardised between manufacturers.
//  !! Verify every pin below against your board's silkscreen before wiring.
//
//  Deliberately avoided on this board:
//    GPIO 0        often not broken out on 30-pin variants
//    GPIO 6..11    wired to the SPI flash chip
//    GPIO 12       MTDI strapping pin; held high at boot it stops the chip starting
//    GPIO 34/35/36/39  input-only, no internal pull-ups -> useless for our buttons

// --- ILI9341 TFT on VSPI ------------------------------------------------------
// These are mirrored into TFT_eSPI via build_flags in platformio.ini. The
// static_asserts at the bottom of this file fail the build if the two drift.
static constexpr int PIN_TFT_MOSI = 23;
static constexpr int PIN_TFT_SCK  = 18;
static constexpr int PIN_TFT_CS   = 5;
static constexpr int PIN_TFT_DC   = 2;
static constexpr int PIN_TFT_RST  = 4;
static constexpr int PIN_TFT_BL   = 15;  // PWM backlight, driven by DisplayManager

// --- Display panel orientation -----------------------------------------------
// MADCTL (register 0x36) written by hand after setRotation(1). On THIS module the
// glass is mounted 90 degrees from a stock ILI9341, so TFT_eSPI's own rotation-1
// value (0x28 = MV|BGR) puts the panel in portrait with red and blue swapped:
// the layout then clips at x=240, the bottom 80 rows never get painted, and every
// sprite push smears. 0x80 (MY only) gives landscape, correct corners, RGB order.
//
// Derived by sweeping the register on the real hardware, not from a datasheet. If
// you fit a different panel and the image comes up rotated, mirrored or with red
// and blue exchanged, sweep it again: bits are MY=0x80 MX=0x40 MV=0x20 BGR=0x08.
static constexpr uint8_t TFT_MADCTL_LANDSCAPE = 0x80;

// --- PZEM-004T v3.0 on UART2 --------------------------------------------------
static constexpr int PIN_PZEM_RX = 16;   // ESP32 RX2  <- PZEM TX  (see README: 5 V check)
static constexpr int PIN_PZEM_TX = 17;   // ESP32 TX2  -> PZEM RX

// --- EC11 encoder + BACK button ----------------------------------------------
// All four wired to GND, all INPUT_PULLUP, all active LOW. No external resistors.
static constexpr int PIN_ENC_A    = 32;  // CLK
static constexpr int PIN_ENC_B    = 33;  // DT
static constexpr int PIN_ENC_SW   = 25;  // push = SELECT
static constexpr int PIN_BTN_BACK = 26;

// --- DS3231 mini RTC (I2C, the ESP32's default pins) --------------------------
// Powered from 3V3; the module carries its own 4.3 k pull-ups. Its 5th pin is
// GND and is unlabelled: a ground on NC leaves the RTC answering only sometimes.
static constexpr int PIN_RTC_SDA  = 21;
static constexpr int PIN_RTC_SCL  = 22;

// -----------------------------------------------------------------------------
//  Timing (all non-blocking millis() schedules)
// -----------------------------------------------------------------------------
static constexpr uint32_t METER_POLL_MS      = 1000;   // PZEM sample rate
static constexpr uint32_t NVS_SAVE_MS        = 60000;  // see endurance note in README
static constexpr uint32_t SERIAL_CSV_MS      = 5000;   // one CSV line for the report
static constexpr uint32_t DISPLAY_REFRESH_MS = 250;    // value repaint cadence
static constexpr uint32_t HOME_CYCLE_MS      = 4000;   // HOME page auto-advance
static constexpr uint32_t MENU_TIMEOUT_MS    = 30000;  // idle in any menu page before HOME
static constexpr uint32_t SPLASH_MS          = 2000;   // splash hold, non-blocking
static constexpr uint32_t BACKLIGHT_DIM_MS   = 60000;  // idle before dimming
static constexpr uint32_t DEBOUNCE_MS        = 40;     // push switch + BACK
static constexpr uint32_t LONG_PRESS_MS      = 1000;   // SELECT_LONG threshold
static constexpr uint32_t CONFIRM_MSG_MS     = 2500;   // "done" line after a long press

// -----------------------------------------------------------------------------
//  Measurement thresholds
// -----------------------------------------------------------------------------
// Consecutive failed PZEM reads before the UI stops showing numbers at all.
// 5 x 1000 ms poll = error visible within ~5 s, comfortably inside the 10 s
// acceptance criterion.
static constexpr uint8_t COMMS_FAIL_LIMIT = 5;

// Low-current (noise-floor) cutoff. A 100 A split-core CT reports tens of
// milliamps with nothing connected; left alone that integrates into phantom kWh
// overnight. Power at or below this is treated as exactly zero for our
// accumulator. 5 W is a deliberately conservative starting point — MEASURE YOUR
// OWN NOISE FLOOR and lower it (see "Noise floor procedure" in the README).
static constexpr double POWER_CUTOFF_W = 5.0;

// Skip the NVS write if the accumulator has not moved by at least this much.
// 0.05 Wh is ~3 s of a 60 W bulb, so a genuinely idle meter writes nothing.
static constexpr double NVS_SAVE_MIN_DELTA_WH = 0.05;

// -----------------------------------------------------------------------------
//  Encoder decoding
// -----------------------------------------------------------------------------
// Quadrature transitions per physical detent. This is a DIVISOR, so a smaller
// number means a more sensitive knob. It must match what your encoder actually
// emits per click: most bare EC11s are 4, many KY-040 breakout boards are 2.
//
//   one click moves nothing / takes two clicks to move  -> too high, lower it
//   one click jumps two or more rows                    -> too low, raise it
//
// 2 for the KY-040 on this build. Set to 1 only if you deliberately want more
// than one menu move per click — that breaks the "20 detents = 20 movements"
// acceptance criterion by design.
static constexpr int8_t ENC_STEPS_PER_DETENT = 2;
// Flip if turning clockwise scrolls the wrong way — cheaper than re-soldering.
static constexpr bool ENC_REVERSED = false;

// -----------------------------------------------------------------------------
//  Backlight (8-bit PWM via analogWrite)
// -----------------------------------------------------------------------------
static constexpr uint8_t BACKLIGHT_MIN     = 15;
static constexpr uint8_t BACKLIGHT_MAX     = 255;
static constexpr uint8_t BACKLIGHT_DEFAULT = 200;
static constexpr uint8_t BACKLIGHT_DIMMED  = 20;   // level after idle timeout
static constexpr uint8_t BACKLIGHT_STEP    = 16;   // per encoder detent

// -----------------------------------------------------------------------------
//  Billing (the tariff itself is in Billing.h)
// -----------------------------------------------------------------------------
// Sanctioned load of the installation, printed on your BESCOM bill. The fixed
// charge is billed per kW of this, whatever is actually drawn.
static constexpr double SANCTIONED_LOAD_KW = 1.0;

// -----------------------------------------------------------------------------
//  Network
// -----------------------------------------------------------------------------
static constexpr uint16_t HTTP_PORT = 80;

// How long to keep trying the router before dropping back to hotspot-only.
// A station hunting for an absent router scans every channel, and the hotspot
// has to follow it — which knocks phones off the dashboard. So it gives up.
static constexpr uint32_t STA_GIVEUP_MS = 30000;

// Start of one router attempt to the start of the next. After a power cut the
// router boots slower than the meter, so the first attempt often misses it.
static constexpr uint32_t STA_RETRY_MS = 300000;
static_assert(STA_RETRY_MS > STA_GIVEUP_MS, "a retry must not start before the last one ends");

// Blynk push period, set by BLYNK_LIVE in secrets.h. Every value sent is one
// message against the free plan's 30k/month.
static constexpr uint32_t BLYNK_PUSH_MS = BLYNK_LIVE ? 5000 : 300000;

// India Standard Time, POSIX form (the sign is inverted: UTC+5:30).
#define TZ_INFO     "IST-5:30"
#define NTP_SERVER1 "pool.ntp.org"
#define NTP_SERVER2 "time.google.com"

// time() below this has not been set by NTP yet (it is 2023-11-14).
static constexpr uint32_t EPOCH_VALID_AFTER = 1700000000UL;

// -----------------------------------------------------------------------------
//  Bench mode
// -----------------------------------------------------------------------------
// Build `pio run -e bench` to drive the whole UI from FakeSource — no mains, no
// PZEM, USB power only.
#ifndef USE_FAKE_METER
#define USE_FAKE_METER 0
#endif

// Make FakeSource fail every Nth read so the comms-error banner can be verified
// on the bench. 0 disables. Only has any effect in bench builds.
#ifndef FAKE_FAIL_EVERY
#define FAKE_FAIL_EVERY 0
#endif

// -----------------------------------------------------------------------------
//  Guard against config.h and platformio.ini drifting apart
// -----------------------------------------------------------------------------
#ifdef TFT_MOSI
static_assert(PIN_TFT_MOSI == TFT_MOSI, "config.h and platformio.ini disagree on TFT MOSI");
static_assert(PIN_TFT_SCK  == TFT_SCLK, "config.h and platformio.ini disagree on TFT SCK");
static_assert(PIN_TFT_CS   == TFT_CS,   "config.h and platformio.ini disagree on TFT CS");
static_assert(PIN_TFT_DC   == TFT_DC,   "config.h and platformio.ini disagree on TFT DC");
static_assert(PIN_TFT_RST  == TFT_RST,  "config.h and platformio.ini disagree on TFT RST");
#endif
