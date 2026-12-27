#include "DisplayManager.h"
#include "EnergyStore.h"  // elapsedMs()
#include "Icons.h"
#include "fonts.h"
#include <math.h>
#include <qrcode.h>       // ESP-IDF's QR encoder, already in the Arduino core
#include <string.h>
#include <time.h>

// =============================================================================
//  Layout and palette
// =============================================================================
namespace {

constexpr int16_t SCR_W    = 320;
constexpr int16_t SCR_H    = 240;
constexpr int16_t HEAD_H   = 30;
constexpr int16_t FOOT_Y   = 216;
constexpr int16_t FOOT_H   = SCR_H - FOOT_Y;
constexpr int16_t MARGIN   = 8;
constexpr int16_t BODY_Y   = 34;               // first card on every page
constexpr int16_t BODY_W   = SCR_W - 2 * MARGIN;
constexpr int16_t PAD      = 10;               // text inset inside a card
constexpr int16_t RADIUS   = 6;

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Cyan marks the number a page exists to show. Green, amber and red only ever
// mean fine, attention and fault, so colour never has to be guessed at.
constexpr uint16_t COL_BG     = rgb(8, 12, 20);
constexpr uint16_t COL_CARD   = rgb(28, 36, 50);
constexpr uint16_t COL_TRACK  = rgb(48, 60, 80);     // empty gauge, dividers
constexpr uint16_t COL_SEL    = rgb(14, 98, 128);    // selected menu row
constexpr uint16_t COL_TEXT   = rgb(244, 248, 252);
constexpr uint16_t COL_LABEL  = rgb(156, 170, 190);
constexpr uint16_t COL_ACCENT = rgb(48, 212, 240);
constexpr uint16_t COL_OK     = rgb(64, 216, 140);
constexpr uint16_t COL_WARN   = rgb(255, 184, 48);
constexpr uint16_t COL_FAULT  = rgb(200, 40, 48);

// Field slots. Caches are wiped on every page change, so pages may reuse F0-F6.
enum : uint8_t { F0, F1, F2, F3, F4, F5, F6, F_CLOCK, F_NET, F_FOOT };

// Lists and label/value pages: five rows between header and footer.
constexpr int16_t ROW_H     = 32;
constexpr int16_t ROW_PITCH = 36;

// Live page: gauge on the left, four readings on the right.
constexpr int16_t  GAUGE_X     = 84;
constexpr int16_t  GAUGE_Y     = 122;
constexpr int16_t  GAUGE_R     = 76;
constexpr int16_t  GAUGE_IR    = 65;
constexpr uint16_t GAUGE_START = 45;    // degrees, clockwise from 6 o'clock
constexpr int16_t  GAUGE_SWEEP = 270;
constexpr int16_t  LIVE_X      = 172;
constexpr int16_t  LIVE_W      = SCR_W - MARGIN - LIVE_X;
constexpr int16_t  LIVE_H      = 40;
constexpr int16_t  LIVE_PITCH  = 45;

// Two-by-two card pages (Energy, Statistics).
constexpr int16_t HALF_W = (BODY_W - MARGIN) / 2;
constexpr int16_t HALF_X = MARGIN + HALF_W + MARGIN;

// Current Bill page: six lines in one card, then the total.
constexpr int16_t BILL_PITCH   = 21;
constexpr int16_t BILL_TOTAL_Y = 170;
constexpr int16_t BILL_TOTAL_H = 40;

// Pay page: QR on the left, the bill it pays on the right.
constexpr int16_t QR_X   = 8;
constexpr int16_t QR_Y   = 33;
constexpr int16_t QR_MAX = 180;   // px; keeps the code clear of the footer
constexpr int16_t PAY_X  = 198;

void fmtNum(char *buf, size_t n, float v, uint8_t dec, const char *unit) {
    // A failed read is not zero and must never be drawn as one.
    if (isnan(v)) { snprintf(buf, n, "---"); return; }
    snprintf(buf, n, "%.*f%s%s", dec, v, *unit ? " " : "", unit);
}

void fmtDouble(char *buf, size_t n, double v, uint8_t dec, const char *unit) {
    snprintf(buf, n, "%.*f%s%s", dec, v, *unit ? " " : "", unit);
}

void fmtHms(char *buf, size_t n, uint32_t ms) {
    const uint32_t s = ms / 1000;
    snprintf(buf, n, "%02u:%02u:%02u", (unsigned)(s / 3600),
             (unsigned)((s / 60) % 60), (unsigned)(s % 60));
}

void fmtRs(char *buf, size_t n, double rupees) { snprintf(buf, n, "\u20B9%.2f", rupees); }

// kWh to the watt-hour, giving up decimals only once `maxChars` runs out: the
// leading digits of a big total must never be what falls off the card.
void fmtKwh(char *buf, size_t n, double kWh, size_t maxChars) {
    for (int dec = 3; dec >= 0; dec--) {
        snprintf(buf, n, "%.*f", dec, kWh);
        if (strlen(buf) <= maxChars) return;
    }
}

// Wall-clock time in IST (NetManager sets TZ). An epoch of 0 was never known,
// so it prints `unknown` rather than 1 January 1970.
void fmtTime(char *buf, size_t n, uint32_t epoch, const char *pattern,
             const char *unknown) {
    if (epoch == 0) { snprintf(buf, n, "%s", unknown); return; }
    const time_t t = (time_t)epoch;
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(buf, n, pattern, &tmv);
}

// esp_qrcode_generate() reports through a bare callback with no user pointer,
// so where to draw is handed over here. Only ever used from drawPay().
struct QrTarget {
    TFT_eSPI *tft;
    bool      drawn;
};
QrTarget qrTarget = {nullptr, false};

void drawQrModules(esp_qrcode_handle_t qr) {
    const int n     = esp_qrcode_get_size(qr);
    const int quiet = 4;   // light border, in modules, that scanners need
    const int scale = QR_MAX / (n + 2 * quiet);
    // Below 2 px a module is too fine to scan off a TFT; say so, don't draw.
    if (scale < 2 || !qrTarget.tft) return;

    const int16_t side = (int16_t)((n + 2 * quiet) * scale);
    qrTarget.tft->fillRect(QR_X, QR_Y, side, side, TFT_WHITE);
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            if (!esp_qrcode_get_module(qr, x, y)) continue;
            qrTarget.tft->fillRect(QR_X + (quiet + x) * scale, QR_Y + (quiet + y) * scale,
                                   scale, scale, TFT_BLACK);
        }
    }
    qrTarget.drawn = true;
}

}  // namespace

// =============================================================================
//  Lifecycle
// =============================================================================

bool DisplayManager::begin() {
    prefs_.begin("display", false);
    brightness_ = prefs_.getUChar("bl", BACKLIGHT_DEFAULT);
    if (brightness_ < BACKLIGHT_MIN) brightness_ = BACKLIGHT_MIN;

    pinMode(PIN_TFT_BL, OUTPUT);
    applyBacklight(brightness_);

    tft_.init();
    // setRotation still runs: it is what sets TFT_eSPI's 320x240 bookkeeping, and
    // every layout coordinate and sprite push below depends on that. Only the
    // value it sends to the panel is wrong for this module, so we overwrite it.
    tft_.setRotation(1);  // landscape, 320x240
    tft_.writecommand(0x36);                 // MADCTL
    tft_.writedata(TFT_MADCTL_LANDSCAPE);    // see config.h for why, and how to re-derive

    // With MISO unwired (the panel is write-only) the panel cannot be read
    // back, so a dead ribbon cable is genuinely undetectable from here. What we
    // CAN catch is the common build mistake: driver macros that disagree with
    // the physical panel. Everything downstream no-ops if this fails, and
    // main.cpp keeps measuring and logging over Serial regardless.
    ok_ = (tft_.width() == SCR_W && tft_.height() == SCR_H);
    if (!ok_) return false;

    tft_.fillScreen(COL_BG);
    return true;
}

void DisplayManager::splash() {
    if (!ok_) return;
    tft_.fillScreen(COL_BG);
    tft_.fillSmoothCircle(SCR_W / 2, 84, 24, COL_CARD, COL_BG);
    label(SCR_W / 2, 84, ICON_BOLT, FONT_ICONS, COL_ACCENT, COL_CARD, MC_DATUM);
    label(SCR_W / 2, 132, FW_NAME, FONT_MEDIUM, COL_TEXT, COL_BG, MC_DATUM);
    label(SCR_W / 2, 158, "Measure, bill, connect", FONT_SMALL, COL_LABEL, COL_BG, MC_DATUM);
    label(SCR_W / 2, 218, "v" FW_VERSION, FONT_SMALL, COL_LABEL, COL_BG, MC_DATUM);
}

void DisplayManager::wake(uint32_t now_ms) {
    lastInputMs_ = now_ms;
    if (dimmed_) {
        dimmed_ = false;
        applyBacklight(brightness_);
    }
}

// =============================================================================
//  Backlight
// =============================================================================

void DisplayManager::applyBacklight(uint8_t level) {
    analogWrite(PIN_TFT_BL, level);
}

void DisplayManager::serviceBacklight(uint32_t now_ms) {
    if (dimmed_) return;
    if (elapsedMs(now_ms, lastInputMs_) < BACKLIGHT_DIM_MS) return;
    dimmed_ = true;
    // Never "dim" upward: a user who set the panel below the idle level keeps it.
    applyBacklight(brightness_ < BACKLIGHT_DIMMED ? brightness_ : BACKLIGHT_DIMMED);
}

void DisplayManager::nudgeBrightness(int16_t delta) {
    int16_t v = (int16_t)brightness_ + delta;
    if (v < BACKLIGHT_MIN) v = BACKLIGHT_MIN;
    if (v > BACKLIGHT_MAX) v = BACKLIGHT_MAX;
    brightness_ = (uint8_t)v;
    dimmed_     = false;
    applyBacklight(brightness_);
    // Written on every detent. This is a settings key the user touches a handful
    // of times in the meter's life, so NVS endurance is not a concern here the
    // way it is for the energy total.
    prefs_.putUChar("bl", brightness_);
}

// =============================================================================
//  Text plumbing
// =============================================================================

void DisplayManager::invalidate() {
    memset(cache_, 0, sizeof(cache_));
    // A control character can never equal a formatted value, so every field is
    // guaranteed to repaint on the next pass.
    for (uint8_t i = 0; i < MAX_FIELDS; i++) cache_[i][0] = '\x01';
    gaugeDeg_ = -1;
}

bool DisplayManager::useSprite(int16_t w, int16_t h) {
    if (w == sprW_ && h == sprH_ && spr_.created()) return true;
    spr_.deleteSprite();
    spr_.setColorDepth(16);
    spr_.createSprite(w, h);
    spr_.setTextWrap(false, false);
    sprW_ = w;
    sprH_ = h;
    return spr_.created();
}

void DisplayManager::label(int16_t x, int16_t y, const char *txt, const uint8_t *font,
                           uint16_t colour, uint16_t bg, uint8_t datum) {
    if (tftFont_ != font) {
        tft_.loadFont(font);
        tftFont_ = font;
    }
    tft_.setTextColor(colour, bg);
    tft_.setTextDatum(datum);
    tft_.drawString(txt, x, y);
}

void DisplayManager::field(uint8_t slot, int16_t x, int16_t y, int16_t w, int16_t h,
                           const char *txt, const uint8_t *font, uint16_t colour,
                           uint16_t bg, uint8_t datum) {
    if (!ok_ || slot >= MAX_FIELDS) return;

    char t[FIELD_LEN];
    snprintf(t, sizeof t, "%s", txt);
    // On screen already: touch nothing.
    if (strcmp(cache_[slot], t) == 0 && cacheColour_[slot] == colour) return;
    strcpy(cache_[slot], t);
    cacheColour_[slot] = colour;

    const int16_t tx = datum == MR_DATUM ? w - 1 : datum == MC_DATUM ? w / 2 : 0;
    if (!useSprite(w, h)) {
        // Out of heap for a sprite: draw straight to the panel. It may flicker,
        // but the reading is still right.
        tft_.fillRect(x, y, w, h, bg);
        label(x + tx, y + h / 2, t, font, colour, bg, datum);
        return;
    }
    if (sprFont_ != font) {
        spr_.loadFont(font);
        sprFont_ = font;
    }
    spr_.fillSprite(bg);
    spr_.setTextColor(colour, bg);
    spr_.setTextDatum(datum);
    spr_.drawString(t, tx, h / 2);
    spr_.pushSprite(x, y);
}

// =============================================================================
//  Building blocks
// =============================================================================

void DisplayManager::card(int16_t x, int16_t y, int16_t w, int16_t h) {
    tft_.fillSmoothRoundRect(x, y, w, h, RADIUS, COL_CARD, COL_BG);
}

// "label ....... value" cards, up to five. rowValue() fills in the right side.
void DisplayManager::drawRows(const char *const *labels, uint8_t count) {
    for (uint8_t i = 0; i < count; i++) {
        const int16_t y = BODY_Y + i * ROW_PITCH;
        card(MARGIN, y, BODY_W, ROW_H);
        label(MARGIN + PAD, y + ROW_H / 2, labels[i], FONT_SMALL, COL_LABEL, COL_CARD, ML_DATUM);
    }
}

void DisplayManager::rowValue(uint8_t i, const char *txt, uint16_t colour) {
    constexpr int16_t W = 176;
    // Long network names and addresses drop to the small font instead of
    // running under the label.
    const uint8_t *font = strlen(txt) > 15 ? FONT_SMALL : FONT_MEDIUM;
    field(i, MARGIN + BODY_W - PAD - W, BODY_Y + i * ROW_PITCH + 4, W, ROW_H - 8, txt,
          font, colour, COL_CARD, MR_DATUM);
}

void DisplayManager::drawListRow(MenuSystem &menu, uint8_t i) {
    const int16_t  y   = BODY_Y + i * ROW_PITCH;
    const int16_t  mid = y + ROW_H / 2;
    const bool     sel = (i == menu.cursor());
    const uint16_t bg  = sel ? COL_SEL : COL_CARD;
    const MenuNode &n  = menu.child(i);
    tft_.fillSmoothRoundRect(MARGIN, y, BODY_W, ROW_H, RADIUS, bg, COL_BG);
    label(MARGIN + 22, mid, n.icon, FONT_ICONS, sel ? COL_TEXT : COL_ACCENT, bg, MC_DATUM);
    label(MARGIN + 44, mid, n.label, FONT_MEDIUM, COL_TEXT, bg, ML_DATUM);
    label(MARGIN + BODY_W - 16, mid, ICON_CHEVRON, FONT_ICONS, sel ? COL_TEXT : COL_LABEL,
          bg, MC_DATUM);
}

void DisplayManager::drawList(MenuSystem &menu) {
    // Five rows fit above the footer; MENU_NODES keeps every list to five.
    for (uint8_t i = 0; i < menu.childCount(); i++) drawListRow(menu, i);
    lastCursor_ = menu.cursor();
}

// Power as a share of the sanctioned load. Only the slice that changed is drawn,
// so the arc moves without flickering.
void DisplayManager::drawGauge(float watts) {
    const float full = (float)(SANCTIONED_LOAD_KW * 1000.0);
    float share = isnan(watts) || watts < 0.0f ? 0.0f : watts / full;
    const uint16_t colour = share > 1.0f ? COL_WARN : COL_ACCENT;
    if (share > 1.0f) share = 1.0f;
    const int16_t deg = (int16_t)(share * GAUGE_SWEEP + 0.5f);

    const auto arc = [this](int16_t from, int16_t to, uint16_t c) {
        if (to > from) {
            tft_.drawArc(GAUGE_X, GAUGE_Y, GAUGE_R, GAUGE_IR, GAUGE_START + from,
                         GAUGE_START + to, c, COL_BG);
        }
    };
    if (gaugeDeg_ < 0 || colour != gaugeColour_) {
        arc(0, deg, colour);
        arc(deg, GAUGE_SWEEP, COL_TRACK);
    } else {
        arc(gaugeDeg_, deg, colour);     // grew
        arc(deg, gaugeDeg_, COL_TRACK);  // shrank
    }
    gaugeDeg_    = deg;
    gaugeColour_ = colour;
}

// =============================================================================
//  Header and footer
// =============================================================================

// Clock and router state, on every page. The title is part of the chrome.
void DisplayManager::drawHeader(const UiState &st) {
    if (!st.net) return;
    char buf[FIELD_LEN];
    fmtTime(buf, sizeof buf, st.net->epoch, "%H:%M", "--:--");
    field(F_CLOCK, 236, 3, 48, HEAD_H - 6, buf, FONT_SMALL, COL_LABEL, COL_BG, MR_DATUM);

    const char *icon   = ICON_HOTSPOT;   // no router set up: hotspot only
    uint16_t    colour = COL_LABEL;
    switch (st.net->sta) {
        case StaState::OFF:        break;
        case StaState::CONNECTING: icon = ICON_WIFI; break;
        case StaState::CONNECTED:  icon = ICON_WIFI;     colour = COL_OK;   break;
        case StaState::WAITING:    icon = ICON_WIFI_OFF; colour = COL_WARN; break;
    }
    field(F_NET, 288, 3, 24, HEAD_H - 6, icon, FONT_ICONS, colour, COL_BG, MC_DATUM);
}

// One line that says what the knob does here. A lost sensor or a just-finished
// long press takes it over, because either matters more than a hint.
void DisplayManager::drawFooter(uint32_t now_ms, MenuSystem &menu, const UiState &st) {
    const uint32_t at        = menu.confirmedAtMs();
    const bool     confirmed = at != 0 && elapsedMs(now_ms, at) < CONFIRM_MSG_MS;

    const char *text   = "BACK to return";
    uint16_t    colour = COL_LABEL;
    uint16_t    bg     = COL_BG;
    if (!st.commsOk) {
        text   = "No sensor data. Check PZEM wiring";
        colour = COL_TEXT;
        bg     = COL_FAULT;
    } else {
        switch (menu.screen()) {
            case ScreenId::HOME:       text = ""; break;   // page dots instead
            case ScreenId::MENU:
            case ScreenId::SETTINGS:   text = "Turn to choose, press to open"; break;
            case ScreenId::BRIGHTNESS: text = "Turn the knob to adjust"; break;
            case ScreenId::BILL:
                text = confirmed ? "Bill closed. See Pay Last Bill" : "Hold the knob 1 s to close this bill";
                break;
            case ScreenId::RESET_SESSION:
                text = confirmed ? "Session cleared" : "Hold the knob 1 s to clear";
                break;
            default: break;
        }
        if (confirmed) colour = COL_OK;
    }

    const bool repaint = strcmp(cache_[F_FOOT], text) != 0 || cacheColour_[F_FOOT] != colour;
    field(F_FOOT, 0, FOOT_Y, SCR_W, FOOT_H, text, FONT_SMALL, colour, bg, MC_DATUM);
    if (!repaint || *text) return;
    for (uint8_t i = 0; i < MenuSystem::HOME_PAGES; i++) {
        const bool    on = (i == menu.homePage());
        const int16_t x  = SCR_W / 2 + (i - MenuSystem::HOME_PAGES / 2) * 16;
        tft_.fillSmoothCircle(x, FOOT_Y + FOOT_H / 2, on ? 4 : 3, on ? COL_ACCENT : COL_TRACK, COL_BG);
    }
}

// =============================================================================
//  Chrome
// =============================================================================

void DisplayManager::drawChrome(MenuSystem &menu, const UiState &st) {
    static const char *STATUS_LABELS[] = {"Running for", "Energy sensor", "Last saved",
                                          "Wi-Fi router", "Free memory"};
    static const char *NET_LABELS[]    = {"Meter's Wi-Fi", "Dashboard", "Router",
                                          "Router IP", "Date and time"};
    static const char *ABOUT_LABELS[]  = {"Firmware", "Built", "Tariff", "Sanctioned load",
                                          "Running for"};

    const auto title = [this](const char *t) {
        label(MARGIN, HEAD_H / 2, t, FONT_MEDIUM, COL_TEXT, COL_BG, ML_DATUM);
    };
    const auto small = [this](int16_t x, int16_t y, const char *t) {
        label(x, y, t, FONT_SMALL, COL_LABEL, COL_CARD, ML_DATUM);
    };
    // Four cards, caption at the top of each. The value goes in below it.
    const auto quad = [&](const char *a, const char *b, const char *c, const char *d) {
        const char *const t[] = {a, b, c, d};
        for (uint8_t i = 0; i < 4; i++) {
            const int16_t x = i % 2 ? HALF_X : MARGIN;
            const int16_t y = BODY_Y + (i / 2) * 68;
            card(x, y, HALF_W, 62);
            small(x + PAD, y + 15, t[i]);
        }
    };

    switch (menu.screen()) {
        case ScreenId::HOME:
            switch (menu.homePage()) {
                case 0: {
                    static const char *L[] = {"Voltage", "Current", "Power factor", "Frequency"};
                    title("Live");
                    for (uint8_t i = 0; i < 4; i++) {
                        const int16_t y = BODY_Y + i * LIVE_PITCH;
                        card(LIVE_X, y, LIVE_W, LIVE_H);
                        small(LIVE_X + PAD, y + 11, L[i]);
                    }
                    label(GAUGE_X, GAUGE_Y - 34, "Power", FONT_SMALL, COL_LABEL, COL_BG, MC_DATUM);
                    char cap[24];
                    snprintf(cap, sizeof cap, "of %.3g kW load", SANCTIONED_LOAD_KW);
                    label(GAUGE_X, GAUGE_Y + 80, cap, FONT_SMALL, COL_LABEL, COL_BG, MC_DATUM);
                    break;
                }
                case 1: {
                    static const char *L[] = {"Session", "This bill", "PZEM count"};
                    title("Energy");
                    card(MARGIN, BODY_Y, BODY_W, 92);
                    small(MARGIN + PAD, BODY_Y + 18, "Total energy used");
                    label(MARGIN + BODY_W - PAD, BODY_Y + 62, "kWh", FONT_LARGE, COL_LABEL,
                          COL_CARD, MR_DATUM);
                    for (uint8_t i = 0; i < 3; i++) {
                        const int16_t x = MARGIN + i * 104;
                        card(x, 134, 96, 76);
                        small(x + PAD, 152, L[i]);
                        small(x + PAD, 196, i == 1 ? "so far" : "kWh");
                    }
                    break;
                }
                default:
                    title("Status");
                    drawRows(STATUS_LABELS, 5);
                    break;
            }
            break;

        case ScreenId::MENU:
        case ScreenId::SETTINGS:
            title(menu.node().label);
            drawList(menu);
            break;

        case ScreenId::ENERGY:
            title("Energy counters");
            quad("This meter", "PZEM module", "This session", "Difference");
            label(MARGIN, 186, "All in kWh. Difference is this meter", FONT_SMALL, COL_LABEL,
                  COL_BG, ML_DATUM);
            label(MARGIN, 203, "minus the PZEM's own counter.", FONT_SMALL, COL_LABEL,
                  COL_BG, ML_DATUM);
            break;

        case ScreenId::STATS:
            title("Session statistics");
            quad("Peak power", "Average power", "Lowest voltage", "Highest voltage");
            card(MARGIN, BODY_Y + 136, BODY_W, 40);
            small(MARGIN + PAD, BODY_Y + 156, "Session length");
            break;

        case ScreenId::RESET_SESSION:
            title("Reset session");
            card(MARGIN, BODY_Y, BODY_W, 92);
            small(MARGIN + PAD, BODY_Y + 18, "Session energy");
            label(MARGIN + BODY_W - PAD, BODY_Y + 62, "kWh", FONT_LARGE, COL_LABEL, COL_CARD,
                  MR_DATUM);
            label(MARGIN, 150, "Clears the session energy and statistics.", FONT_SMALL,
                  COL_TEXT, COL_BG, ML_DATUM);
            label(MARGIN, 172, "Your total and your bill are not affected.", FONT_SMALL,
                  COL_LABEL, COL_BG, ML_DATUM);
            break;

        case ScreenId::BRIGHTNESS:
            title("Backlight");
            card(MARGIN, BODY_Y, BODY_W, 140);
            small(MARGIN + PAD, BODY_Y + 18, "Brightness");
            break;

        case ScreenId::ABOUT:
            title("About");
            drawRows(ABOUT_LABELS, 5);
            break;

        case ScreenId::BILL: {
            title("Current bill");
            char tax[16];
            snprintf(tax, sizeof tax, "Tax (%.0f%%)", TARIFF.taxRate * 100.0);
            const char *labels[] = {"Since", "Units used", "Energy charge",
                                    "Fixed charge", "Surcharges", tax};
            card(MARGIN, BODY_Y, BODY_W, 6 * BILL_PITCH + 6);
            for (uint8_t i = 0; i < 6; i++) {
                small(MARGIN + PAD, BODY_Y + 3 + i * BILL_PITCH + BILL_PITCH / 2, labels[i]);
            }
            card(MARGIN, BILL_TOTAL_Y, BODY_W, BILL_TOTAL_H);
            label(MARGIN + PAD, BILL_TOTAL_Y + BILL_TOTAL_H / 2, "Total so far", FONT_MEDIUM,
                  COL_TEXT, COL_CARD, ML_DATUM);
            break;
        }

        case ScreenId::PAY:
            title("Pay last bill");
            drawPay(st);
            break;

        case ScreenId::NETWORK:
            title("Network");
            drawRows(NET_LABELS, 5);
            break;
    }
}

// Drawn once per visit: the last bill cannot change while this screen is up,
// since closing a cycle happens on a different screen.
void DisplayManager::drawPay(const UiState &st) {
    const auto line = [this](int16_t x, int16_t y, const char *t, uint16_t c) {
        label(x, y, t, FONT_SMALL, c, COL_BG, ML_DATUM);
    };
    if (!st.hasLastBill) {
        label(MARGIN, 58, "No bill closed yet", FONT_MEDIUM, COL_TEXT, COL_BG, ML_DATUM);
        line(MARGIN, 88, "Open Billing, then Current Bill, and hold", COL_LABEL);
        line(MARGIN, 108, "the knob for 1 second to close one.", COL_LABEL);
        return;
    }

    char buf[FIELD_LEN];
    line(PAY_X, 44, "Amount", COL_LABEL);
    fmtRs(buf, sizeof buf, st.lastBill.total);
    // The large font fits up to Rs 9999.99 beside the QR.
    label(PAY_X, 67, buf, st.lastBill.total < 10000.0 ? FONT_LARGE : FONT_MEDIUM, COL_ACCENT,
          COL_BG, ML_DATUM);
    line(PAY_X, 98, "Units", COL_LABEL);
    fmtDouble(buf, sizeof buf, st.lastBill.units, 3, "kWh");
    line(PAY_X, 115, buf, COL_TEXT);
    line(PAY_X, 141, "Closed on", COL_LABEL);
    fmtTime(buf, sizeof buf, st.lastBillEpoch, "%d-%m-%Y", "date unknown");
    line(PAY_X, 158, buf, COL_TEXT);

    char uri[200];
    if (!billUpiUri(uri, sizeof uri, UPI_VPA, UPI_PAYEE_NAME, st.lastBill.total, st.lastBillEpoch)) {
        label(MARGIN, 58, "UPI not set up", FONT_MEDIUM, COL_TEXT, COL_BG, ML_DATUM);
        line(MARGIN, 88, "Put your UPI ID in", COL_LABEL);
        line(MARGIN, 108, "UPI_VPA in secrets.h", COL_LABEL);
        line(MARGIN, 128, "and upload again.", COL_LABEL);
        return;
    }

    qrTarget = {&tft_, false};
    esp_qrcode_config_t cfg = {};
    cfg.display_func       = drawQrModules;
    cfg.max_qrcode_version = 10;
    cfg.qrcode_ecc_level   = ESP_QRCODE_ECC_LOW;  // clean screen, not a crumpled label
    const bool ok = esp_qrcode_generate(&cfg, uri) == ESP_OK && qrTarget.drawn;
    qrTarget.tft = nullptr;
    if (!ok) {
        label(MARGIN, 58, "QR too long", FONT_MEDIUM, COL_TEXT, COL_BG, ML_DATUM);
        line(MARGIN, 88, "Use a shorter", COL_LABEL);
        line(MARGIN, 108, "UPI_PAYEE_NAME.", COL_LABEL);
        return;
    }
    line(PAY_X, 186, "Scan with any", COL_LABEL);
    line(PAY_X, 203, "UPI app", COL_LABEL);
}

// =============================================================================
//  Values
// =============================================================================

void DisplayManager::drawValues(uint32_t now_ms, MenuSystem &menu,
                                const UiState &st) {
    char buf[FIELD_LEN];
    const Reading &r  = *st.reading;
    const Stats   &s  = *st.stats;
    const bool     ok = st.commsOk;

    // A failed link means we do not know the values, so we say so rather than
    // leaving the last ones sitting there looking authoritative.
    const float v  = ok ? r.voltage_V    : NAN;
    const float i  = ok ? r.current_A    : NAN;
    const float p  = ok ? r.power_W      : NAN;
    const float pf = ok ? r.powerFactor  : NAN;
    const float f  = ok ? r.frequency_Hz : NAN;

    // The value inside card n of a two-by-two page.
    const auto quadValue = [&](uint8_t n, uint16_t colour) {
        field(n, (n % 2 ? HALF_X : MARGIN) + PAD, BODY_Y + (n / 2) * 68 + 25, HALF_W - 2 * PAD,
              32, buf, FONT_LARGE, colour, COL_CARD, ML_DATUM);
    };

    switch (menu.screen()) {
        case ScreenId::HOME:
            if (menu.homePage() == 0) {
                const auto live = [&](uint8_t n) {
                    field(n, LIVE_X + PAD, BODY_Y + (n - F1) * LIVE_PITCH + 18, LIVE_W - 2 * PAD,
                          20, buf, FONT_MEDIUM, COL_TEXT, COL_CARD, ML_DATUM);
                };
                drawGauge(p);
                // Four digits fill the gauge, so tenths are dropped from 1000 W
                // and the unit changes at 10 kW.
                const bool kw = p >= 10000.0f;
                fmtNum(buf, sizeof buf, kw ? p / 1000.0f : p, kw || p < 1000.0f ? 1 : 0, "");
                field(F0, GAUGE_X - 56, GAUGE_Y - 23, 112, 46, buf, FONT_HERO, COL_TEXT, COL_BG, MC_DATUM);
                field(F5, GAUGE_X - 25, GAUGE_Y + 24, 50, 20, kw ? "kW" : "W", FONT_MEDIUM,
                      COL_LABEL, COL_BG, MC_DATUM);
                if (isnan(p)) snprintf(buf, sizeof buf, "---");
                else snprintf(buf, sizeof buf, "%.0f%%", p / (SANCTIONED_LOAD_KW * 10.0));
                field(F6, GAUGE_X - 34, GAUGE_Y + 50, 68, 22, buf, FONT_MEDIUM,
                      p > SANCTIONED_LOAD_KW * 1000.0 ? COL_WARN : COL_ACCENT, COL_BG, MC_DATUM);
                fmtNum(buf, sizeof buf, v, 1, "V");   live(F1);
                fmtNum(buf, sizeof buf, i, 3, "A");   live(F2);
                fmtNum(buf, sizeof buf, pf, 2, "");   live(F3);
                fmtNum(buf, sizeof buf, f, 2, "Hz");  live(F4);
            } else if (menu.homePage() == 1) {
                fmtDouble(buf, sizeof buf, st.totalWh / 1000.0, 3, "");
                field(F0, MARGIN + PAD, BODY_Y + 36, 220, 48, buf, FONT_HERO, COL_ACCENT,
                      COL_CARD, ML_DATUM);
                const auto third = [&](uint8_t n) {
                    field(n, MARGIN + (n - F1) * 104 + PAD, 162, 82, 24, buf, FONT_MEDIUM,
                          COL_TEXT, COL_CARD, ML_DATUM);
                };
                fmtKwh(buf, sizeof buf, st.sessionWh / 1000.0, 7);
                third(F1);
                // Paise stop fitting at four digits; Current Bill has them all.
                if (st.cycleBill.total < 1000.0) fmtRs(buf, sizeof buf, st.cycleBill.total);
                else snprintf(buf, sizeof buf, "\u20B9%.0f", st.cycleBill.total);
                third(F2);
                if (ok && !isnan(r.energy_kWh)) fmtKwh(buf, sizeof buf, r.energy_kWh, 7);
                else snprintf(buf, sizeof buf, "---");
                third(F3);
            } else {
                fmtHms(buf, sizeof buf, now_ms);
                rowValue(F0, buf, COL_TEXT);
                if (ok) snprintf(buf, sizeof buf, "OK");
                else    snprintf(buf, sizeof buf, "%u failed", (unsigned)st.failCount);
                rowValue(F1, buf, ok ? COL_OK : COL_WARN);
                if (st.everSaved) {
                    snprintf(buf, sizeof buf, "%u s ago",
                             (unsigned)(elapsedMs(now_ms, st.lastSaveMs) / 1000));
                } else {
                    snprintf(buf, sizeof buf, "not yet");
                }
                rowValue(F2, buf, COL_TEXT);
                const StaState sta = st.net ? st.net->sta : StaState::OFF;
                rowValue(F3, sta == StaState::CONNECTED  ? "connected"
                           : sta == StaState::CONNECTING ? "connecting"
                           : sta == StaState::WAITING    ? "will retry" : "not set up",
                         sta == StaState::CONNECTED ? COL_OK
                           : sta == StaState::WAITING ? COL_WARN : COL_TEXT);
                snprintf(buf, sizeof buf, "%u KB", (unsigned)(ESP.getFreeHeap() / 1024));
                rowValue(F4, buf, COL_TEXT);
            }
            break;

        case ScreenId::ENERGY: {
            const bool pzem = ok && !isnan(r.energy_kWh);
            fmtKwh(buf, sizeof buf, st.totalWh / 1000.0, 8);
            quadValue(F0, COL_ACCENT);
            if (pzem) fmtKwh(buf, sizeof buf, r.energy_kWh, 8);
            else      snprintf(buf, sizeof buf, "---");
            quadValue(F1, COL_TEXT);
            fmtKwh(buf, sizeof buf, st.sessionWh / 1000.0, 8);
            quadValue(F2, COL_TEXT);
            if (pzem) fmtKwh(buf, sizeof buf, st.totalWh / 1000.0 - r.energy_kWh, 8);
            else      snprintf(buf, sizeof buf, "---");
            quadValue(F3, COL_TEXT);
            break;
        }

        case ScreenId::STATS:
            fmtNum(buf, sizeof buf, s.peakW, 1, "W");  quadValue(F0, COL_ACCENT);
            fmtNum(buf, sizeof buf, s.avgW(), 1, "W"); quadValue(F1, COL_TEXT);
            fmtNum(buf, sizeof buf, s.minV, 1, "V");   quadValue(F2, COL_TEXT);
            fmtNum(buf, sizeof buf, s.maxV, 1, "V");   quadValue(F3, COL_TEXT);
            fmtHms(buf, sizeof buf, elapsedMs(now_ms, s.startMs));
            field(F4, MARGIN + BODY_W - PAD - 150, BODY_Y + 144, 150, 24, buf, FONT_MEDIUM,
                  COL_TEXT, COL_CARD, MR_DATUM);
            break;

        case ScreenId::RESET_SESSION:
            fmtDouble(buf, sizeof buf, st.sessionWh / 1000.0, 3, "");
            field(F0, MARGIN + PAD, BODY_Y + 36, 220, 48, buf, FONT_HERO, COL_ACCENT, COL_CARD,
                  ML_DATUM);
            break;

        case ScreenId::BRIGHTNESS: {
            const uint8_t pct = (uint8_t)((brightness_ * 100U) / BACKLIGHT_MAX);
            snprintf(buf, sizeof buf, "%u%%", (unsigned)pct);
            field(F0, MARGIN + PAD, BODY_Y + 42, 120, 34, buf, FONT_LARGE, COL_ACCENT, COL_CARD,
                  ML_DATUM);
            // A solid overwrite of a rectangle cannot tear, so the bar is drawn
            // directly rather than through a sprite.
            constexpr int16_t BAR_W = BODY_W - 2 * PAD;
            const int16_t     fillW = (int16_t)(((int32_t)BAR_W * pct) / 100);
            tft_.fillRect(MARGIN + PAD, BODY_Y + 96, fillW, 14, COL_ACCENT);
            tft_.fillRect(MARGIN + PAD + fillW, BODY_Y + 96, BAR_W - fillW, 14, COL_TRACK);
            break;
        }

        case ScreenId::ABOUT:
            rowValue(F0, FW_VERSION, COL_TEXT);
            rowValue(F1, __DATE__, COL_TEXT);
            rowValue(F2, "BESCOM LT-1, 2026-27", COL_TEXT);
            fmtDouble(buf, sizeof buf, SANCTIONED_LOAD_KW, 1, "kW");
            rowValue(F3, buf, COL_TEXT);
            fmtHms(buf, sizeof buf, now_ms);
            rowValue(F4, buf, COL_TEXT);
            break;

        case ScreenId::BILL: {
            const Bill &b = st.cycleBill;
            const auto line = [&](uint8_t n) {
                field(n, MARGIN + BODY_W - PAD - 170, BODY_Y + 3 + n * BILL_PITCH + 1, 170,
                      BILL_PITCH - 2, buf, FONT_SMALL, COL_TEXT, COL_CARD, MR_DATUM);
            };
            fmtTime(buf, sizeof buf, st.hasLastBill ? st.lastBillEpoch : 0, "%d-%m-%Y",
                    st.hasLastBill ? "date unknown" : "installation");
            line(F0);
            fmtDouble(buf, sizeof buf, b.units, 3, "kWh");  line(F1);
            fmtRs(buf, sizeof buf, b.energy);               line(F2);
            fmtRs(buf, sizeof buf, b.fixed);                line(F3);
            fmtRs(buf, sizeof buf, b.surcharge);            line(F4);
            fmtRs(buf, sizeof buf, b.tax);                  line(F5);
            fmtRs(buf, sizeof buf, b.total);
            field(F6, MARGIN + BODY_W - PAD - 170, BILL_TOTAL_Y + 4, 170, BILL_TOTAL_H - 8, buf,
                  FONT_LARGE, COL_ACCENT, COL_CARD, MR_DATUM);
            break;
        }

        case ScreenId::NETWORK: {
            if (!st.net) break;
            const NetStatus &n = *st.net;
            rowValue(F0, WIFI_AP_SSID, COL_TEXT);
            snprintf(buf, sizeof buf, "http://%s", n.apIp);
            rowValue(F1, buf, COL_ACCENT);
            const char *sta = "not set up";
            if (n.sta == StaState::CONNECTING) sta = "connecting";
            if (n.sta == StaState::CONNECTED)  sta = WIFI_STA_SSID;
            if (n.sta == StaState::WAITING)    sta = "not found, will retry";
            rowValue(F2, sta, n.sta == StaState::CONNECTED ? COL_OK
                            : n.sta == StaState::WAITING   ? COL_WARN : COL_TEXT);
            rowValue(F3, n.staIp[0] ? n.staIp : "---", COL_TEXT);
            fmtTime(buf, sizeof buf, n.epoch, "%d-%m-%Y %H:%M:%S", "not set");
            rowValue(F4, buf, COL_TEXT);
            break;
        }

        case ScreenId::PAY:
        case ScreenId::MENU:
        case ScreenId::SETTINGS:
            break;  // static, nothing to refresh
    }
}

// =============================================================================
//  Frame
// =============================================================================

void DisplayManager::tick(uint32_t now_ms, MenuSystem &menu, const UiState &st) {
    if (!ok_) return;

    // The splash is held by refusing to paint, not by delaying: the meter is
    // already sampling and accumulating during these two seconds.
    if (splashUp_) {
        if (now_ms < SPLASH_MS) return;
        splashUp_    = false;
        lastInputMs_ = now_ms;
        menu.takeLayoutDirty();  // consume, then force our own first full paint
        tft_.fillScreen(COL_BG);
        invalidate();
        lastNode_     = &menu.node();
        lastHomePage_ = menu.homePage();
        drawChrome(menu, st);
    } else if (menu.takeLayoutDirty()) {
        const bool pageChanged = (&menu.node() != lastNode_) ||
                                 (menu.homePage() != lastHomePage_);
        lastNode_     = &menu.node();
        lastHomePage_ = menu.homePage();
        if (pageChanged) {
            // Full wipe only when the layout genuinely differs. Moving the menu
            // cursor repaints two rows, not the screen — that is the difference
            // between a menu that feels solid and one that flashes.
            tft_.fillScreen(COL_BG);
            invalidate();
            drawChrome(menu, st);
        } else if ((menu.screen() == ScreenId::MENU || menu.screen() == ScreenId::SETTINGS) &&
                   menu.cursor() != lastCursor_) {
            drawListRow(menu, lastCursor_);
            drawListRow(menu, menu.cursor());
            lastCursor_ = menu.cursor();
        }
    } else if (elapsedMs(now_ms, lastRefreshMs_) < DISPLAY_REFRESH_MS) {
        serviceBacklight(now_ms);
        return;
    }

    lastRefreshMs_ = now_ms;
    drawHeader(st);
    drawValues(now_ms, menu, st);
    drawFooter(now_ms, menu, st);
    serviceBacklight(now_ms);
}
