#include "InputManager.h"
#include "EnergyStore.h"  // elapsedMs()
#include <Arduino.h>

// =============================================================================
//  Encoder: hand-rolled quadrature state table, interrupt driven.
//
//  Why not ESP32Encoder? It is maintained, but its current major version is
//  built on the ESP-IDF 5 PCNT driver, which ties this project to a particular
//  Arduino-core generation — and a college project that has to still build in
//  six months does not need that coupling. The decoder is a 16-entry lookup
//  table: it costs no dependency, has no version surface, and rejects contact
//  bounce as a side effect. If you would rather use the library's hardware
//  glitch filter, this is the only file that has to change.
//
//  The decode itself lives in InputManager.h as quadStep()/takeDetent() so the
//  host test can drive it without an ESP32; this file is the wiring around it.
// =============================================================================

namespace {

portMUX_TYPE encMux = portMUX_INITIALIZER_UNLOCKED;

// Written by the ISR, read by poll(). volatile is not optional here.
volatile int16_t encAccum = 0;
volatile uint8_t encPrev  = 0;

inline uint8_t IRAM_ATTR readAB() {
    return (uint8_t)((digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B));
}

// Minimal by design: two pin reads, a table lookup, an add. Everything that
// could take time — deciding what a detent means, talking to the UI — happens
// in poll() from loop().
void IRAM_ATTR encIsr() {
    const uint8_t cur = readAB();
    encAccum += quadStep(encPrev, cur);
    encPrev   = cur;
}

}  // namespace

void InputManager::begin() {
    pinMode(PIN_ENC_A, INPUT_PULLUP);
    pinMode(PIN_ENC_B, INPUT_PULLUP);
    pinMode(PIN_ENC_SW, INPUT_PULLUP);
    pinMode(PIN_BTN_BACK, INPUT_PULLUP);

    select_.pin = PIN_ENC_SW;
    back_.pin   = PIN_BTN_BACK;

    // Seed the state machine with where the shaft actually is, or the very
    // first interrupt decodes against a made-up previous state.
    encPrev  = readAB();
    encAccum = 0;

    attachInterrupt(digitalPinToInterrupt(PIN_ENC_A), encIsr, CHANGE);
    attachInterrupt(digitalPinToInterrupt(PIN_ENC_B), encIsr, CHANGE);
}

bool InputManager::debounce(Button &b, uint32_t now_ms) {
    const bool raw = (digitalRead(b.pin) == LOW);  // wired to GND, active LOW
    if (raw != b.rawLast) {
        b.rawLast   = raw;
        b.changedMs = now_ms;
        return false;
    }
    if (b.pressed == raw) return false;
    if (elapsedMs(now_ms, b.changedMs) < DEBOUNCE_MS) return false;
    b.pressed = raw;
    return true;
}

UiEvent InputManager::poll() {
    const uint32_t now = millis();

    // ---- Encoder: emit exactly one event per physical detent ----------------
    // Interrupts are off for the read-modify-write, so the ISR cannot land
    // between taking the accumulator and putting the remainder back.
    portENTER_CRITICAL(&encMux);
    int16_t     accum = encAccum;
    const int8_t step = takeDetent(accum, ENC_STEPS_PER_DETENT);
    encAccum          = accum;
    portEXIT_CRITICAL(&encMux);

    if (step != 0) {
        const int8_t dir = ENC_REVERSED ? (int8_t)-step : step;
        return dir > 0 ? UiEvent::SCROLL_DOWN : UiEvent::SCROLL_UP;
    }

    // ---- SELECT: short press on release, long press while still held --------
    const bool selChanged = debounce(select_, now);
    if (selChanged && select_.pressed) {
        select_.pressedMs = now;
        select_.longFired = false;
    }
    if (select_.pressed && !select_.longFired &&
        elapsedMs(now, select_.pressedMs) >= LONG_PRESS_MS) {
        select_.longFired = true;
        return UiEvent::SELECT_LONG;
    }
    // Suppressed after a long press, so one hold never also fires a short one.
    if (selChanged && !select_.pressed && !select_.longFired) {
        return UiEvent::SELECT;
    }

    // ---- BACK: fires on press, which feels immediate ------------------------
    if (debounce(back_, now) && back_.pressed) return UiEvent::BACK;

    return UiEvent::NONE;
}
