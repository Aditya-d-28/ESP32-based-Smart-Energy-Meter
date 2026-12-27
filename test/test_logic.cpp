// =============================================================================
//  Host-side check for the pieces of this firmware that are logic rather than
//  wiring: the energy integration maths, the bill, the UPI link, the encoder
//  decoder, the menu navigation and the router retry timing.
//
//  No ESP32, no framework, no fixtures. Build and run:
//
//      g++ -std=c++11 -I src test/test_logic.cpp src/MenuSystem.cpp -o test_logic
//      ./test_logic
//
//  This is NOT a `pio test` suite — it is compiled directly by the host
//  compiler, which is the whole point: it runs without hardware attached.
// =============================================================================

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "Billing.h"
#include "EnergyStore.h"  // whDelta(), elapsedMs() — the Arduino half is guarded out
#include "InputManager.h"  // quadStep(), takeDetent()
#include "MenuSystem.h"
#include "RtcClock.h"
#include "StaLink.h"

static bool near(double a, double b, double eps = 1e-9) {
    return std::fabs(a - b) < eps;
}

static void testElapsed() {
    assert(elapsedMs(1000, 400) == 600);
    // The case that bites people: millis() wrapping at 2^32. A meter left
    // running hits this after ~49.7 days, and a signed subtraction here would
    // hand whDelta a gigantic elapsed time and invent kilowatt-hours.
    assert(elapsedMs(5u, 0xFFFFFFFBu) == 10);
    assert(elapsedMs(0u, 0xFFFFFFFFu) == 1);
}

static void testIntegration() {
    // 100 W for exactly one hour is 100 Wh, by definition.
    assert(near(whDelta(100.0, 3600000u, POWER_CUTOFF_W), 100.0));

    // The examiner's test: a 100 W bulb sampled every second for an hour has to
    // land inside 0.095 - 0.105 kWh.
    double wh = 0.0;
    for (int s = 0; s < 3600; s++) wh += whDelta(100.0, 1000u, POWER_CUTOFF_W);
    const double kWh = wh / 1000.0;
    assert(kWh > 0.095 && kWh < 0.105);

    // No load for 30 minutes must not creep upward, even with the CT clamp
    // reporting noise just under the cutoff.
    double creep = 0.0;
    for (int s = 0; s < 1800; s++) {
        creep += whDelta(POWER_CUTOFF_W - 0.01, 1000u, POWER_CUTOFF_W);
    }
    assert(near(creep, 0.0));

    // Exactly at the cutoff is still off — the comparison is strictly greater.
    assert(near(whDelta(POWER_CUTOFF_W, 3600000u, POWER_CUTOFF_W), 0.0));
    // Just above it counts.
    assert(whDelta(POWER_CUTOFF_W + 1.0, 3600000u, POWER_CUTOFF_W) > 0.0);

    // A failed PZEM read arrives as NaN. It must contribute nothing rather than
    // turning the whole stored total into NaN forever.
    double total = 123.456;
    total += whDelta(NAN, 1000u, POWER_CUTOFF_W);
    assert(near(total, 123.456));
    assert(!std::isnan(total));
}

// Scroll to an absolute row and select it. Note this cannot assume the cursor
// starts at 0: walking back up a level deliberately restores it to the row you
// came out of, so the helper drives to the row it actually wants.
static void selectChild(MenuSystem &m, uint8_t index, uint32_t t) {
    while (m.cursor() != index) m.handle(UiEvent::SCROLL_DOWN, t);
    m.handle(UiEvent::SELECT, t);
}

// Row indices within their parent list, matching MENU_NODES.
enum : uint8_t { M_LIVE, M_ENERGY, M_BILLING, M_STATS, M_SETTINGS };
enum : uint8_t { B_CURRENT, B_PAY };
enum : uint8_t { S_RESET, S_BACKLIGHT, S_NETWORK, S_ABOUT };

// Depth-first over every row below the current list. Each row must open
// somewhere new, and BACK must land on the list it came from with the cursor
// on that row. A mis-numbered parent/firstChild in the table fails here.
static int walkAll(MenuSystem &m) {
    const MenuNode *self = &m.node();
    int leaves = 0;
    for (uint8_t i = 0; i < self->childCount; i++) {
        if (m.child(i).screen == ScreenId::HOME) continue;  // "leave the menu" row
        selectChild(m, i, 0);
        assert(&m.node() != self);
        leaves += (m.childCount() > 0) ? walkAll(m) : 1;
        m.handle(UiEvent::BACK, 0);
        assert(&m.node() == self);
        assert(m.cursor() == i);
    }
    return leaves;
}

static void testNavigation() {
    MenuSystem m;
    const uint32_t t = 0;

    assert(m.screen() == ScreenId::HOME);

    // BACK from HOME is a no-op, not a crash and not a wrap to somewhere odd.
    m.handle(UiEvent::BACK, t);
    assert(m.screen() == ScreenId::HOME);

    // 20 detents produce 20 page moves — no skips, no doubles.
    for (int i = 0; i < 20; i++) m.handle(UiEvent::SCROLL_DOWN, t);
    assert(m.homePage() == 20 % MenuSystem::HOME_PAGES);

    // Every screen in the tree is reachable and every BACK retraces its step.
    m.handle(UiEvent::SELECT, t);
    assert(m.screen() == ScreenId::MENU);
    // Energy, Statistics, Current Bill, Pay, Reset, Backlight, Network, About.
    assert(walkAll(m) == 8);
    m.handle(UiEvent::BACK, t);
    assert(m.screen() == ScreenId::HOME);

    // Deepest paths in the tree are 3 levels: HOME > Menu > Settings > About
    // and HOME > Menu > Billing > Pay Last Bill.
    m.handle(UiEvent::SELECT, t);
    selectChild(m, M_SETTINGS, t);
    assert(m.screen() == ScreenId::SETTINGS);
    selectChild(m, S_ABOUT, t);
    assert(m.screen() == ScreenId::ABOUT);

    // BACK from depth 3 reaches HOME in exactly 3 presses.
    m.handle(UiEvent::BACK, t);
    assert(m.screen() == ScreenId::SETTINGS);
    // Coming back up parks the cursor on the row we left, not the top.
    assert(m.cursor() == S_ABOUT);
    m.handle(UiEvent::BACK, t);
    assert(m.screen() == ScreenId::MENU);
    assert(m.cursor() == M_SETTINGS);
    m.handle(UiEvent::BACK, t);
    assert(m.screen() == ScreenId::HOME);

    m.handle(UiEvent::SELECT, t);
    selectChild(m, M_BILLING, t);
    selectChild(m, B_PAY, t);
    assert(m.screen() == ScreenId::PAY);
    for (int i = 0; i < 3; i++) m.handle(UiEvent::BACK, t);
    assert(m.screen() == ScreenId::HOME);

    // "Live Readings" is a table row whose screen is HOME, so selecting it
    // leaves the menu rather than parking on a dead leaf.
    m.handle(UiEvent::SELECT, t);
    assert(m.screen() == ScreenId::MENU);
    assert(m.cursor() == 0);
    m.handle(UiEvent::SELECT, t);
    assert(m.screen() == ScreenId::HOME);
}

static void testActions() {
    MenuSystem m;
    const uint32_t t = 0;

    // HOME > Menu > Settings > Backlight
    m.handle(UiEvent::SELECT, t);
    selectChild(m, M_SETTINGS, t);
    selectChild(m, S_BACKLIGHT, t);
    assert(m.screen() == ScreenId::BRIGHTNESS);

    // A long press on a screen with no long-press action does nothing.
    assert(m.handle(UiEvent::SELECT_LONG, t) == MenuAction::NONE);

    // On this screen the encoder adjusts instead of navigating.
    assert(m.handle(UiEvent::SCROLL_UP, t) == MenuAction::BRIGHTNESS_UP);
    assert(m.handle(UiEvent::SCROLL_DOWN, t) == MenuAction::BRIGHTNESS_DOWN);
    assert(m.screen() == ScreenId::BRIGHTNESS);

    // BACK still works from an action screen.
    m.handle(UiEvent::BACK, t);
    assert(m.screen() == ScreenId::SETTINGS);

    // Reset session: a short press must NOT wipe anything.
    selectChild(m, S_RESET, t);
    assert(m.screen() == ScreenId::RESET_SESSION);
    assert(m.handle(UiEvent::SELECT, t) == MenuAction::NONE);
    assert(m.handle(UiEvent::SCROLL_DOWN, t) == MenuAction::NONE);
    assert(m.confirmedAtMs() == 0);
    assert(m.handle(UiEvent::SELECT_LONG, 1234) == MenuAction::RESET_SESSION);
    assert(m.confirmedAtMs() == 1234);

    // Closing a bill is the same gesture, on the Current Bill screen.
    m.handle(UiEvent::BACK, t);
    m.handle(UiEvent::BACK, t);
    // The acknowledgement belongs to the screen it happened on; leaving must
    // clear it, or the Bill screen would claim a bill was just closed.
    assert(m.confirmedAtMs() == 0);
    selectChild(m, M_BILLING, t);
    selectChild(m, B_CURRENT, t);
    assert(m.screen() == ScreenId::BILL);
    assert(m.handle(UiEvent::SELECT, t) == MenuAction::NONE);
    assert(m.handle(UiEvent::SELECT_LONG, 5678) == MenuAction::CLOSE_CYCLE);
    assert(m.confirmedAtMs() == 5678);
    assert(m.screen() == ScreenId::BILL);
}

// Bill amounts are compared to the paisa.
static bool rupees(double a, double b) { return std::fabs(a - b) < 0.005; }

static void testBill() {
    // Hand-computed against KERC Tariff Order 2025, LT-1, FY2026-27:
    //   100 kWh on a 1 kW sanctioned load
    //   energy     100 x 5.80                    = 580.00
    //   fixed      1 kW x 150                    = 150.00
    //   surcharge  100 x (0.35 P&G + 0.56 true-up) =  91.00
    //   tax        9% of (580 + 150 + 91)        =  73.89
    //   total                                    = 894.89
    const Bill b = computeBill(BESCOM_LT1_FY2627, 100.0, 1.0);
    assert(rupees(b.units, 100.0));
    assert(rupees(b.energy, 580.00));
    assert(rupees(b.fixed, 150.00));
    assert(rupees(b.surcharge, 91.00));
    assert(rupees(b.tax, 73.89));
    assert(rupees(b.total, 894.89));

    // The printed lines must add up to the printed total, to the paisa.
    assert(rupees(b.energy + b.fixed + b.surcharge + b.tax, b.total));

    // Nothing consumed still owes the fixed charge and the tax on it.
    const Bill z = computeBill(BESCOM_LT1_FY2627, 0.0, 2.0);
    assert(rupees(z.energy, 0.0));
    assert(rupees(z.fixed, 300.0));
    assert(rupees(z.tax, 27.0));
    assert(rupees(z.total, 327.0));

    // Garbage in is billed as nothing consumed, never as NaN or a refund.
    assert(rupees(computeBill(BESCOM_LT1_FY2627, NAN, 1.0).total, 163.50));
    assert(rupees(computeBill(BESCOM_LT1_FY2627, -5.0, 1.0).total, 163.50));

    // Telescopic slabs: each band is charged at its own rate. BESCOM is one
    // band today, so the slab walk is proven on a made-up three-band tariff.
    static const TariffSlab SLABS[] = {{50, 3.0}, {100, 5.0}, {INFINITY, 7.0}};
    const Tariff three = {SLABS, 3, 0.0, 0.0, 0.0};
    assert(rupees(computeBill(three, 30.0, 0.0).energy, 90.0));
    assert(rupees(computeBill(three, 50.0, 0.0).energy, 150.0));   // exactly on a boundary
    assert(rupees(computeBill(three, 120.0, 0.0).energy, 540.0));  // 150 + 250 + 140
}

static void testUpi() {
    char buf[160];
    assert(buildUpiUri(buf, sizeof buf, "meter@okaxis", "BESCOM Demo", 894.89, "Bill 18-09-2026"));
    assert(std::strcmp(buf, "upi://pay?pa=meter@okaxis&pn=BESCOM%20Demo&am=894.89"
                            "&cu=INR&tn=Bill%2018-09-2026") == 0);

    // Characters that would end the parameter early are escaped, not passed.
    assert(buildUpiUri(buf, sizeof buf, "a@b", "R&D", 1.0, "x=y"));
    assert(std::strcmp(buf, "upi://pay?pa=a@b&pn=R%26D&am=1.00&cu=INR&tn=x%3Dy") == 0);

    // No payee means no QR, and a link that doesn't fit is refused rather
    // than truncated into one that pays the wrong amount.
    assert(!buildUpiUri(buf, sizeof buf, "", "x", 1.0, "x"));
    char tiny[24];
    assert(!buildUpiUri(tiny, sizeof tiny, "meter@okaxis", "BESCOM Demo", 894.89, "Bill"));

    // A closed bill's link: dated note, or a bare "Bill" before the clock was
    // set. 06:00 UTC is the same date in IST, so the host's zone can't matter.
    assert(billUpiUri(buf, sizeof buf, "meter@okaxis", "BESCOM Demo", 894.89, 1789711200UL));
    assert(std::strcmp(buf, "upi://pay?pa=meter@okaxis&pn=BESCOM%20Demo&am=894.89"
                            "&cu=INR&tn=Bill%2018-09-2026") == 0);
    assert(billUpiUri(buf, sizeof buf, "a@b", "x", 1.0, 0));
    assert(std::strcmp(buf, "upi://pay?pa=a@b&pn=x&am=1.00&cu=INR&tn=Bill") == 0);
}

static void testHomeCarousel() {
    MenuSystem m;
    m.tick(HOME_CYCLE_MS - 1);
    assert(m.homePage() == 0);
    m.tick(HOME_CYCLE_MS);
    assert(m.homePage() == 1);

    // Inside a menu the carousel must stay put, or the screen would change
    // underneath the user while they are reading it.
    m.handle(UiEvent::SELECT, HOME_CYCLE_MS);
    const uint8_t page = m.homePage();
    m.tick(HOME_CYCLE_MS * 5);
    assert(m.homePage() == page);
}

static void testMenuTimeout() {
    // Every page below HOME returns there on its own: the menu, a sub-list and
    // the leaves. Start just short of the millis() wrap to cross it on the way.
    const uint32_t t = 0xFFFFFFFFu - 5000;
    for (int depth = 1; depth <= 3; depth++) {
        MenuSystem m;
        m.handle(UiEvent::SELECT, t);
        if (depth >= 2) selectChild(m, M_BILLING, t);
        if (depth >= 3) selectChild(m, B_PAY, t);
        m.takeLayoutDirty();
        m.tick(t + MENU_TIMEOUT_MS - 1);
        assert(m.screen() != ScreenId::HOME);
        m.tick(t + MENU_TIMEOUT_MS);
        assert(m.screen() == ScreenId::HOME);
        assert(m.takeLayoutDirty());  // the display must repaint
    }

    // Any input restarts the wait, even one that does nothing on that page.
    MenuSystem m;
    m.handle(UiEvent::SELECT, 0);
    selectChild(m, M_ENERGY, 0);
    m.handle(UiEvent::SCROLL_DOWN, 15000);
    m.tick(15000 + MENU_TIMEOUT_MS - 1);
    assert(m.screen() == ScreenId::ENERGY);
    m.tick(15000 + MENU_TIMEOUT_MS);
    assert(m.screen() == ScreenId::HOME);
}

// Walk `steps` legal quadrature transitions in one direction. A physical detent
// is ENC_STEPS_PER_DETENT of these, which is exactly the thing being asserted —
// so this counts transitions and never assumes how many make a click.
static void turnSteps(int16_t &accum, uint8_t &prev, int &phase, bool forward,
                      int steps) {
    // One full quadrature cycle as (A << 1) | B: 00 -> 10 -> 11 -> 01 -> 00.
    // Every adjacent pair is a legal single-bit change.
    static const uint8_t SEQ[4] = {0x0, 0x2, 0x3, 0x1};
    for (int i = 0; i < steps; i++) {
        phase = (phase + (forward ? 1 : 3)) % 4;
        const uint8_t cur = SEQ[phase];
        accum += quadStep(prev, cur);
        prev = cur;
    }
}

// Drain the accumulator the way main.cpp drains InputManager::poll(): one
// detent per call, until there is nothing left.
static int drainDetents(int16_t &accum) {
    int n = 0;
    while (takeDetent(accum, ENC_STEPS_PER_DETENT) != 0) n++;
    return n;
}

static void testEncoder() {
    // The acceptance criterion: 20 physical detents produce exactly 20 menu
    // movements, no skips and no doubles, in both directions — for an encoder
    // whose transitions-per-click matches ENC_STEPS_PER_DETENT.
    for (int dir = 0; dir < 2; dir++) {
        int16_t accum = 0;
        uint8_t prev  = 0x0;
        int     phase = 0;
        int     moves = 0;
        for (int d = 0; d < 20; d++) {
            turnSteps(accum, prev, phase, dir == 0, ENC_STEPS_PER_DETENT);
            moves += drainDetents(accum);
        }
        assert(moves == 20);
        assert(accum == 0);  // nothing stranded, nothing owed
    }

    // Spinning fast and polling once must not lose detents — that is what the
    // drain loop in main.cpp exists for, so the accumulator has to hold them.
    {
        int16_t accum = 0;
        uint8_t prev  = 0x0;
        int     phase = 0;
        for (int d = 0; d < 20; d++)
            turnSteps(accum, prev, phase, true, ENC_STEPS_PER_DETENT);
        assert(drainDetents(accum) == 20);
    }

    // Contact bounce looks like both bits changing at once, which is
    // electrically impossible on a real quadrature turn. It must contribute
    // nothing rather than registering a phantom step.
    assert(quadStep(0x0, 0x3) == 0);
    assert(quadStep(0x3, 0x0) == 0);
    assert(quadStep(0x1, 0x2) == 0);
    assert(quadStep(0x2, 0x1) == 0);
    // A pin that did not move at all is also worth nothing.
    for (uint8_t st = 0; st < 4; st++) assert(quadStep(st, st) == 0);

    // Part of a detent is not a menu move; the sub-steps wait for the rest.
    if (ENC_STEPS_PER_DETENT > 1) {
        int16_t accum = 0;
        uint8_t prev  = 0x0;
        int     phase = 0;
        turnSteps(accum, prev, phase, true, ENC_STEPS_PER_DETENT - 1);
        assert(takeDetent(accum, ENC_STEPS_PER_DETENT) == 0);
        turnSteps(accum, prev, phase, true, 1);
        assert(takeDetent(accum, ENC_STEPS_PER_DETENT) != 0);
    }

    // The two directions are opposite signs, which is what SCROLL_UP vs
    // SCROLL_DOWN is decided from.
    {
        int16_t fwd = 0, rev = 0;
        uint8_t pf = 0x0, pr = 0x0;
        int     af = 0, ar = 0;
        turnSteps(fwd, pf, af, true,  ENC_STEPS_PER_DETENT);
        turnSteps(rev, pr, ar, false, ENC_STEPS_PER_DETENT);
        assert(takeDetent(fwd, ENC_STEPS_PER_DETENT) ==
               -takeDetent(rev, ENC_STEPS_PER_DETENT));
    }
}

static void testRtc() {
    // 2026-10-28 10:00:00 UTC, a Wednesday.
    const uint32_t t = 1793181600UL;
    uint8_t r[7];
    epochToRegs(t, r);
    assert(r[6] == 0x26 && r[5] == 0x10 && r[4] == 0x28);
    assert(r[2] == 0x10 && r[1] == 0 && r[0] == 0);
    assert(r[3] == 4);
    assert(regsToEpoch(r) == t);
    // Leap day and the last second of a year round-trip too.
    for (uint32_t s : {951782400UL, 1709164799UL, 1735689599UL, 4102444799UL}) {
        epochToRegs(s, r);
        assert(regsToEpoch(r) == s);
    }
}

static void testStaRetry() {
    // Power cut: the meter boots at once, the router only answers `routerUpAt`
    // later. Runs the same transitions NetManager::tick() makes, starting just
    // short of the millis() wrap so the rollover is crossed on the way.
    const uint32_t routerUpAt = 12 * 60000u;
    const uint32_t boot       = 0xFFFFFFFFu - 100000u;
    StaState s        = StaState::CONNECTING;
    uint32_t since    = boot;
    int      attempts = 1;
    uint32_t onlineAt = 0;
    for (uint32_t t = 0; t < 20 * 60000u; t += 100) {
        const uint32_t now = boot + t;
        // An attempt only succeeds while one is running.
        const bool up = t >= routerUpAt && (s == StaState::CONNECTING || s == StaState::CONNECTED);
        switch (staNext(s, up, elapsedMs(now, since))) {
            case StaAction::CONNECTED: s = StaState::CONNECTED; onlineAt = t; break;
            case StaAction::STOP:
                assert(elapsedMs(now, since) == STA_GIVEUP_MS);
                s = StaState::WAITING;
                break;
            case StaAction::RETRY:
                assert(elapsedMs(now, since) == STA_RETRY_MS);
                s = StaState::CONNECTING;
                since = now;
                attempts++;
                break;
            case StaAction::LOST: assert(false); break;
            case StaAction::NONE: break;
        }
    }
    // Tries at 0, 5 and 10 minutes miss; the one at 15 minutes connects.
    assert(s == StaState::CONNECTED && attempts == 4);
    assert(onlineAt >= 3 * STA_RETRY_MS && onlineAt < 3 * STA_RETRY_MS + 1000);

    // A dropped link is noticed, and no router configured means no attempts.
    assert(staNext(StaState::CONNECTED, false, 0) == StaAction::LOST);
    assert(staNext(StaState::CONNECTED, true, 0xFFFFFFFFu) == StaAction::NONE);
    assert(staNext(StaState::OFF, false, 0xFFFFFFFFu) == StaAction::NONE);
}

int main() {
    testStaRetry();
    testRtc();
    testElapsed();
    testIntegration();
    testBill();
    testUpi();
    testNavigation();
    testActions();
    testHomeCarousel();
    testMenuTimeout();
    testEncoder();
    std::printf("all checks passed\n");
    return 0;
}
