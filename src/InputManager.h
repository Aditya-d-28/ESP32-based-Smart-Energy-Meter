#pragma once
#include <stdint.h>
#include "config.h"

// =============================================================================
//  InputManager — the ONLY place in this firmware that touches the encoder or
//  button pins. Everything above it speaks UiEvent. Swapping to a touchscreen
//  in a later phase means replacing this file and nothing else.
//
//  Note this header pulls in no Arduino types, so MenuSystem (which needs
//  UiEvent) stays host-compilable for test/test_logic.cpp.
// =============================================================================

enum class UiEvent : uint8_t {
    NONE,
    SCROLL_UP,
    SCROLL_DOWN,
    SELECT,
    BACK,
    SELECT_LONG,
};

// ---- Pure quadrature decoding ------------------------------------------------
// Arduino-free on purpose: test/test_logic.cpp drives these on the host to prove
// the "20 detents -> exactly 20 menu movements" acceptance criterion without an
// encoder attached. If that test passes and the bench build still miscounts, the
// fault is ENC_STEPS_PER_DETENT or the wiring, not the decoder.

// One quadrature transition. `prev` and `cur` are the two-bit (A << 1) | B pin
// states. Index = (prev << 2) | cur: legal single-bit transitions give +1/-1,
// while the impossible both-bits-changed cases — which is what contact bounce
// looks like — give 0, so bounce contributes nothing rather than registering a
// phantom step.
static inline int8_t quadStep(uint8_t prev, uint8_t cur) {
    static const int8_t TABLE[16] = {
         0, -1,  1,  0,
         1,  0,  0, -1,
        -1,  0,  0,  1,
         0,  1, -1,  0,
    };
    return TABLE[((prev << 2) | cur) & 0x0F];
}

// Consume one detent's worth of sub-steps from `accum`, returning -1, 0 or +1.
// Sub-steps left over from a partial turn stay in `accum` rather than being
// discarded, so a shaft resting between detents does not lose the next click.
static inline int8_t takeDetent(int16_t &accum, int8_t stepsPerDetent) {
    if (accum >= stepsPerDetent)  { accum -= stepsPerDetent; return  1; }
    if (accum <= -stepsPerDetent) { accum += stepsPerDetent; return -1; }
    return 0;
}

class InputManager {
public:
    void begin();

    // Returns one pending event, or NONE. Call in a loop until NONE so a fast
    // spin of the encoder is never silently dropped.
    UiEvent poll();

private:
    struct Button {
        int8_t   pin       = -1;
        bool     pressed   = false;   // debounced state
        bool     rawLast   = false;
        uint32_t changedMs = 0;
        uint32_t pressedMs = 0;
        bool     longFired = false;
    };

    // True on a debounced state change.
    static bool debounce(Button &b, uint32_t now_ms);

    Button select_;
    Button back_;
};
