#include "DisplayManager.h"
#include "EnergyStore.h"  // elapsedMs()
#include <math.h>
#include <qrcode.h>       // ESP-IDF's QR encoder, already in the Arduino core
#include <string.h>
#include <time.h>

// =============================================================================
//  Layout and palette
// =============================================================================
namespace {

constexpr int16_t SCR_W   = 320;
constexpr int16_t SCR_H   = 240;
constexpr int16_t TITLE_H = 24;
constexpr int16_t FOOT_Y  = 214;

// White on near-black is the normal state. Cyan marks the one number this whole
// project exists to produce. Red and amber are deliberately left unspent — a
// later phase needs them for overload alerts, and a palette that already shouts
// has nothing left to shout with.
constexpr uint16_t COL_BG    = TFT_BLACK;
constexpr uint16_t COL_BAR   = 0x18E3;  // title bar, dark slate
constexpr uint16_t COL_TEXT  = TFT_WHITE;
constexpr uint16_t COL_LABEL = 0x8C71;  // mid grey
constexpr uint16_t COL_PRIME = 0x07FF;  // cyan
constexpr uint16_t COL_SEL   = 0x0335;  // selected menu row

// Field slots. Caches are wiped on every layout change, so pages may reuse them.
enum : uint8_t { F0, F1, F2, F3, F4, F5, F6, F7 };

// Current Bill page: six small rows, then the total, then one line of hint.
constexpr int16_t BILL_Y0      = 30;
constexpr int16_t BILL_PITCH   = 22;
constexpr int16_t BILL_TOTAL_Y = 164;
constexpr int16_t BILL_HINT_Y  = 196;

// Pay page: QR on the left, the bill it pays on the right.
constexpr int16_t QR_X   = 8;
constexpr int16_t QR_Y   = 30;
constexpr int16_t QR_MAX = 180;   // px; keeps the code clear of the comms banner
constexpr int16_t PAY_X  = 196;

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

void fmtRs(char *buf, size_t n, double rupees) { snprintf(buf, n, "Rs %.2f", rupees); }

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

    // With MISO unwired (GPIO19 is reserved for touch) the panel cannot be read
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
    tft_.setTextDatum(MC_DATUM);
    tft_.setTextColor(COL_PRIME, COL_BG);
    tft_.drawString(FW_NAME, SCR_W / 2, 92, 4);
    tft_.setTextColor(COL_LABEL, COL_BG);
    tft_.drawString(FW_VERSION, SCR_W / 2, 130, 2);
    tft_.drawString("Phase 2  -  measure, bill, connect", SCR_W / 2, 154, 2);
    tft_.setTextDatum(TL_DATUM);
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
//  Field plumbing
// =============================================================================

void DisplayManager::invalidateFields() {
    memset(cache_, 0, sizeof(cache_));
    // A control character can never equal a formatted value, so every field is
    // guaranteed to repaint on the next pass.
    for (uint8_t i = 0; i < MAX_FIELDS; i++) cache_[i][0] = '\x01';
}

void DisplayManager::useSprite(int16_t w, int16_t h) {
    if (w == sprW_ && h == sprH_ && spr_.created()) return;
    spr_.deleteSprite();
    spr_.setColorDepth(16);
    spr_.createSprite(w, h);
    sprW_ = w;
    sprH_ = h;
}

void DisplayManager::field(uint8_t slot, int16_t x, int16_t y, const char *txt,
                           uint8_t font, uint16_t colour, bool rightAlign) {
    if (!ok_ || slot >= MAX_FIELDS) return;

    char t[FIELD_LEN];
    snprintf(t, sizeof t, "%s", txt);
    if (strcmp(cache_[slot], t) == 0) return;  // on screen already: touch nothing
    strcpy(cache_[slot], t);

    // Resized only when a value actually changed, so pages that mix a 48 px hero
    // with 30 px rows cost nothing extra while they sit still.
    useSprite(fieldW_, fieldH_);
    if (!spr_.created()) {
        // Out of heap for a sprite: fall back to padded direct text, which still
        // erases the previous value even if it can tear slightly.
        tft_.setTextPadding(fieldW_);
        tft_.setTextColor(colour, COL_BG);
        tft_.setTextDatum(rightAlign ? TR_DATUM : TL_DATUM);
        tft_.drawString(t, rightAlign ? x + fieldW_ : x, y, font);
        tft_.setTextPadding(0);
        tft_.setTextDatum(TL_DATUM);
        return;
    }

    spr_.fillSprite(COL_BG);
    spr_.setTextColor(colour, COL_BG);
    spr_.setTextDatum(rightAlign ? TR_DATUM : TL_DATUM);
    spr_.drawString(t, rightAlign ? fieldW_ - 2 : 2, 0, font);
    spr_.pushSprite(x, y);
}

// =============================================================================
//  Chrome
// =============================================================================

void DisplayManager::drawTitle(const char *text) {
    tft_.fillRect(0, 0, SCR_W, TITLE_H, COL_BAR);
    tft_.setTextDatum(ML_DATUM);
    tft_.setTextColor(COL_TEXT, COL_BAR);
    tft_.drawString(text, 8, TITLE_H / 2, 2);
    tft_.setTextDatum(TL_DATUM);
}

void DisplayManager::drawList(MenuSystem &menu) {
    if (!ok_) return;
    const uint8_t n = menu.childCount();
    // 36 px pitch fits five rows above the comms banner; MENU_NODES keeps every
    // list to five.
    for (uint8_t i = 0; i < n; i++) {
        const int16_t  y   = 36 + i * 36;
        const bool     sel = (i == menu.cursor());
        tft_.fillRect(8, y, SCR_W - 16, 32, sel ? COL_SEL : COL_BG);
        tft_.setTextDatum(ML_DATUM);
        tft_.setTextColor(sel ? COL_TEXT : COL_LABEL, sel ? COL_SEL : COL_BG);
        tft_.drawString(menu.child(i).label, 20, y + 16, 4);
        tft_.setTextDatum(TL_DATUM);
    }
}

// Static labels for a two-column "label ....... value" page.
void DisplayManager::drawRowLabels(const char *const *labels, uint8_t count,
                                   int16_t firstY, int16_t pitch) {
    tft_.setTextDatum(ML_DATUM);
    tft_.setTextColor(COL_LABEL, COL_BG);
    for (uint8_t i = 0; i < count; i++) {
        tft_.drawString(labels[i], 10, firstY + i * pitch + 15, 2);
    }
    tft_.setTextDatum(TL_DATUM);
}

void DisplayManager::drawChrome(MenuSystem &menu, const UiState &st) {
    static const char *LIVE_LABELS[]  = {"Voltage", "Current", "Power",
                                         "Power factor", "Frequency"};
    static const char *NET_LABELS[]   = {"Hotspot", "Dashboard", "Router",
                                         "Router IP", "Clock (IST)"};
    static const char *STATUS_LABELS[] = {"Uptime", "PZEM comms", "Last NVS save",
                                          "Free heap"};
    static const char *STATS_LABELS[]  = {"Peak power", "Average power",
                                          "Minimum voltage", "Maximum voltage",
                                          "Session runtime"};

    switch (menu.screen()) {
        case ScreenId::HOME:
            switch (menu.homePage()) {
                case 0:
                    drawTitle("LIVE READINGS");
                    drawRowLabels(LIVE_LABELS, 5, 34, 36);
                    break;
                case 1:
                    drawTitle("ENERGY");
                    tft_.setTextColor(COL_LABEL, COL_BG);
                    tft_.drawString("TOTAL  -  OUR METER", 10, 32, 2);
                    tft_.setTextColor(COL_LABEL, COL_BG);
                    tft_.drawString("kWh", 262, 74, 4);
                    tft_.drawString("PZEM module", 10, 116, 2);
                    tft_.drawString("This session", 10, 158, 2);
                    break;
                default:
                    drawTitle("STATUS");
                    drawRowLabels(STATUS_LABELS, 4, 34, 40);
                    break;
            }
            break;

        case ScreenId::MENU:
        case ScreenId::SETTINGS:
            drawTitle(menu.node().label);
            drawList(menu);
            break;

        case ScreenId::ENERGY:
            drawTitle("ENERGY  -  BOTH COUNTERS");
            tft_.setTextColor(COL_LABEL, COL_BG);
            tft_.drawString("OUR ACCUMULATOR", 10, 34, 2);
            tft_.drawString("PZEM COUNTER", 168, 34, 2);
            tft_.drawString("SESSION", 10, 112, 2);
            tft_.drawString("DIFFERENCE", 168, 112, 2);
            tft_.drawString("All values in kWh.", 10, 190, 2);
            break;

        case ScreenId::STATS:
            drawTitle("STATISTICS");
            drawRowLabels(STATS_LABELS, 5, 34, 36);
            break;

        case ScreenId::RESET_SESSION:
            drawTitle("RESET SESSION ENERGY");
            tft_.setTextColor(COL_LABEL, COL_BG);
            tft_.drawString("Session energy", 10, 34, 2);
            tft_.drawString("kWh", 262, 74, 4);
            tft_.setTextColor(COL_TEXT, COL_BG);
            tft_.drawString("Hold SELECT for 1 second to clear.", 10, 138, 2);
            tft_.setTextColor(COL_LABEL, COL_BG);
            tft_.drawString("The lifetime total is not affected.", 10, 160, 2);
            break;

        case ScreenId::BRIGHTNESS:
            drawTitle("BACKLIGHT BRIGHTNESS");
            tft_.setTextColor(COL_LABEL, COL_BG);
            tft_.drawString("%", 224, 74, 4);
            tft_.drawString("Turn the encoder to adjust.", 10, 180, 2);
            tft_.drawRect(10, 138, 300, 22, COL_LABEL);
            break;

        case ScreenId::ABOUT:
            drawTitle("ABOUT");
            tft_.setTextColor(COL_TEXT, COL_BG);
            tft_.drawString(FW_NAME, 10, 40, 4);
            tft_.setTextColor(COL_LABEL, COL_BG);
            tft_.drawString("Firmware  " FW_VERSION, 10, 78, 2);
            tft_.drawString("Built     " __DATE__, 10, 100, 2);
            tft_.drawString("Phase 2: measure, bill, connect.", 10, 130, 2);
            tft_.drawString("BESCOM LT-1 tariff, FY2026-27.", 10, 152, 2);
            tft_.drawString("Uptime", 10, 182, 2);
            break;

        case ScreenId::BILL: {
            drawTitle("CURRENT BILL");
            char tax[16];
            snprintf(tax, sizeof tax, "Tax (%.0f%%)", TARIFF.taxRate * 100.0);
            const char *labels[] = {"Cycle since", "Units (kWh)", "Energy charge",
                                    "Fixed charge", "Surcharges", tax};
            tft_.setTextColor(COL_LABEL, COL_BG);
            for (uint8_t i = 0; i < 6; i++) {
                tft_.drawString(labels[i], 10, BILL_Y0 + i * BILL_PITCH, 2);
            }
            tft_.drawFastHLine(10, BILL_TOTAL_Y - 6, SCR_W - 20, COL_LABEL);
            tft_.setTextColor(COL_TEXT, COL_BG);
            tft_.drawString("TOTAL", 10, BILL_TOTAL_Y + 5, 2);
            break;
        }

        case ScreenId::PAY:
            drawTitle("PAY LAST BILL");
            drawPay(st);
            break;

        case ScreenId::NETWORK:
            drawTitle("NETWORK");
            drawRowLabels(NET_LABELS, 5, 34, 36);
            break;
    }
}

// Drawn once per visit: the last bill cannot change while this screen is up,
// since closing a cycle happens on a different screen.
void DisplayManager::drawPay(const UiState &st) {
    if (!st.hasLastBill) {
        tft_.setTextColor(COL_TEXT, COL_BG);
        tft_.drawString("No bill closed yet.", 10, 44, 4);
        tft_.setTextColor(COL_LABEL, COL_BG);
        tft_.drawString("Close one from Billing > Current Bill", 10, 88, 2);
        tft_.drawString("by holding SELECT for 1 second.", 10, 108, 2);
        return;
    }

    char buf[FIELD_LEN];
    tft_.setTextColor(COL_LABEL, COL_BG);
    tft_.drawString("Amount (Rs)", PAY_X, 34, 2);
    tft_.drawString("Units", PAY_X, 92, 2);
    tft_.drawString("Billed", PAY_X, 132, 2);
    tft_.setTextColor(COL_PRIME, COL_BG);
    fmtDouble(buf, sizeof buf, st.lastBill.total, 2, "");
    tft_.drawString(buf, PAY_X, 52, 4);
    tft_.setTextColor(COL_TEXT, COL_BG);
    fmtDouble(buf, sizeof buf, st.lastBill.units, 3, "kWh");
    tft_.drawString(buf, PAY_X, 108, 2);
    fmtTime(buf, sizeof buf, st.lastBillEpoch, "%d-%m-%Y", "date unknown");
    tft_.drawString(buf, PAY_X, 148, 2);

    // Kept short on purpose: every character past ~106 bytes pushes the code up
    // a QR version, and each version shrinks the modules on a 180 px square.
    char note[4 + FIELD_LEN], uri[200];
    fmtTime(buf, sizeof buf, st.lastBillEpoch, " %d-%m-%Y", "");
    snprintf(note, sizeof note, "Bill%s", buf);
    if (!buildUpiUri(uri, sizeof uri, UPI_VPA, UPI_PAYEE_NAME, st.lastBill.total, note)) {
        tft_.setTextColor(COL_LABEL, COL_BG);
        tft_.drawString("UPI not set up.", 10, 44, 2);
        tft_.drawString("Put your UPI ID in", 10, 70, 2);
        tft_.drawString("UPI_VPA in secrets.h", 10, 90, 2);
        tft_.drawString("and re-flash.", 10, 110, 2);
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
        tft_.setTextColor(COL_LABEL, COL_BG);
        tft_.drawString("QR too long to draw.", 10, 44, 2);
        tft_.drawString("Shorten UPI_PAYEE_NAME.", 10, 64, 2);
        return;
    }
    tft_.setTextColor(COL_LABEL, COL_BG);
    tft_.drawString("Scan with any", PAY_X, 176, 2);
    tft_.drawString("UPI app", PAY_X, 192, 2);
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

    switch (menu.screen()) {
        case ScreenId::HOME:
            if (menu.homePage() == 0) {
                setFieldSize(200, 30);
                fmtNum(buf, sizeof buf, v, 1, "V");   field(F0, 108, 34, buf, 4, COL_TEXT);
                fmtNum(buf, sizeof buf, i, 3, "A");   field(F1, 108, 70, buf, 4, COL_TEXT);
                fmtNum(buf, sizeof buf, p, 1, "W");   field(F2, 108, 106, buf, 4, COL_PRIME);
                fmtNum(buf, sizeof buf, pf, 2, "");   field(F3, 108, 142, buf, 4, COL_TEXT);
                fmtNum(buf, sizeof buf, f, 2, "Hz");  field(F4, 108, 178, buf, 4, COL_TEXT);
            } else if (menu.homePage() == 1) {
                setFieldSize(240, 48);
                fmtDouble(buf, sizeof buf, st.totalWh / 1000.0, 3, "");
                field(F0, 10, 52, buf, 6, COL_PRIME);
                setFieldSize(180, 30);
                fmtNum(buf, sizeof buf, ok ? r.energy_kWh : NAN, 3, "kWh");
                field(F1, 130, 112, buf, 4, COL_TEXT);
                fmtDouble(buf, sizeof buf, st.sessionWh / 1000.0, 3, "kWh");
                field(F2, 130, 154, buf, 4, COL_TEXT);
            } else {
                setFieldSize(190, 30);
                fmtHms(buf, sizeof buf, now_ms);
                field(F0, 120, 34, buf, 4, COL_TEXT);
                if (ok) snprintf(buf, sizeof buf, "OK");
                else    snprintf(buf, sizeof buf, "FAIL %u", (unsigned)st.failCount);
                field(F1, 120, 74, buf, 4, ok ? COL_TEXT : COL_PRIME);
                if (st.everSaved) {
                    snprintf(buf, sizeof buf, "%us ago",
                             (unsigned)(elapsedMs(now_ms, st.lastSaveMs) / 1000));
                } else {
                    snprintf(buf, sizeof buf, "never");
                }
                field(F2, 120, 114, buf, 4, COL_TEXT);
                snprintf(buf, sizeof buf, "%u B", (unsigned)ESP.getFreeHeap());
                field(F3, 120, 154, buf, 4, COL_TEXT);
            }
            break;

        case ScreenId::ENERGY:
            setFieldSize(145, 34);
            fmtDouble(buf, sizeof buf, st.totalWh / 1000.0, 3, "");
            field(F0, 10, 56, buf, 4, COL_PRIME, false);
            fmtNum(buf, sizeof buf, ok ? r.energy_kWh : NAN, 3, "");
            field(F1, 168, 56, buf, 4, COL_TEXT, false);
            fmtDouble(buf, sizeof buf, st.sessionWh / 1000.0, 3, "");
            field(F2, 10, 134, buf, 4, COL_TEXT, false);
            if (ok && !isnan(r.energy_kWh)) {
                fmtDouble(buf, sizeof buf, st.totalWh / 1000.0 - r.energy_kWh, 3, "");
            } else {
                snprintf(buf, sizeof buf, "---");
            }
            field(F3, 168, 134, buf, 4, COL_TEXT, false);
            break;

        case ScreenId::STATS:
            // x=160, not 120: "Minimum voltage" is the longest label on any page
            // and would sit under the sprite, getting clipped every repaint.
            setFieldSize(150, 30);
            fmtNum(buf, sizeof buf, s.peakW, 1, "W");  field(F0, 160, 34, buf, 4, COL_TEXT);
            fmtNum(buf, sizeof buf, s.avgW(), 1, "W"); field(F1, 160, 70, buf, 4, COL_TEXT);
            fmtNum(buf, sizeof buf, s.minV, 1, "V");   field(F2, 160, 106, buf, 4, COL_TEXT);
            fmtNum(buf, sizeof buf, s.maxV, 1, "V");   field(F3, 160, 142, buf, 4, COL_TEXT);
            fmtHms(buf, sizeof buf, elapsedMs(now_ms, s.startMs));
            field(F4, 160, 178, buf, 4, COL_TEXT);
            break;

        case ScreenId::RESET_SESSION: {
            setFieldSize(240, 48);
            fmtDouble(buf, sizeof buf, st.sessionWh / 1000.0, 3, "");
            field(F0, 10, 52, buf, 6, COL_PRIME);
            setFieldSize(300, 30);
            const uint32_t at = menu.confirmedAtMs();
            const bool     recent = at != 0 && elapsedMs(now_ms, at) < CONFIRM_MSG_MS;
            field(F1, 10, 182, recent ? "SESSION CLEARED" : "", 4, COL_PRIME, false);
            break;
        }

        case ScreenId::BRIGHTNESS: {
            const uint8_t pct = (uint8_t)((brightness_ * 100U) / BACKLIGHT_MAX);
            setFieldSize(200, 48);
            snprintf(buf, sizeof buf, "%u", (unsigned)pct);
            field(F0, 10, 52, buf, 6, COL_PRIME);
            // A solid overwrite of a rectangle cannot tear, so the bar is drawn
            // directly rather than through a sprite.
            const int16_t fillW = (int16_t)((296L * pct) / 100);
            tft_.fillRect(12, 140, fillW, 18, COL_PRIME);
            tft_.fillRect(12 + fillW, 140, 296 - fillW, 18, COL_BG);
            break;
        }

        case ScreenId::ABOUT:
            setFieldSize(180, 30);
            fmtHms(buf, sizeof buf, now_ms);
            field(F0, 90, 178, buf, 2, COL_TEXT, false);
            break;

        case ScreenId::BILL: {
            const Bill &b = st.cycleBill;
            setFieldSize(170, 18);
            fmtTime(buf, sizeof buf, st.hasLastBill ? st.lastBillEpoch : 0, "%d-%m-%Y",
                    st.hasLastBill ? "date unknown" : "installation");
            field(F0, 140, BILL_Y0, buf, 2, COL_TEXT);
            fmtDouble(buf, sizeof buf, b.units, 3, "");
            field(F1, 140, BILL_Y0 + BILL_PITCH, buf, 2, COL_TEXT);
            fmtRs(buf, sizeof buf, b.energy);
            field(F2, 140, BILL_Y0 + 2 * BILL_PITCH, buf, 2, COL_TEXT);
            fmtRs(buf, sizeof buf, b.fixed);
            field(F3, 140, BILL_Y0 + 3 * BILL_PITCH, buf, 2, COL_TEXT);
            fmtRs(buf, sizeof buf, b.surcharge);
            field(F4, 140, BILL_Y0 + 4 * BILL_PITCH, buf, 2, COL_TEXT);
            fmtRs(buf, sizeof buf, b.tax);
            field(F5, 140, BILL_Y0 + 5 * BILL_PITCH, buf, 2, COL_TEXT);
            setFieldSize(200, 28);
            fmtRs(buf, sizeof buf, b.total);
            field(F6, 110, BILL_TOTAL_Y, buf, 4, COL_PRIME);

            const uint32_t at     = menu.confirmedAtMs();
            const bool     recent = at != 0 && elapsedMs(now_ms, at) < CONFIRM_MSG_MS;
            setFieldSize(300, 18);
            field(F7, 10, BILL_HINT_Y,
                  recent ? "Bill closed - see Pay Last Bill" : "Hold SELECT 1 s to close this bill",
                  2, recent ? COL_PRIME : COL_LABEL, false);
            break;
        }

        case ScreenId::NETWORK: {
            if (!st.net) break;
            const NetStatus &n = *st.net;
            // Font 2 in a 30 px row: +7 centres it on the label beside it.
            setFieldSize(190, 18);
            field(F0, 120, 34 + 7, WIFI_AP_SSID, 2, COL_TEXT, false);
            snprintf(buf, sizeof buf, "http://%s", n.apIp);
            field(F1, 120, 70 + 7, buf, 2, COL_PRIME, false);
            const char *sta = "not set up";
            if (n.sta == StaState::CONNECTING) sta = "connecting...";
            if (n.sta == StaState::CONNECTED)  sta = WIFI_STA_SSID;
            if (n.sta == StaState::GAVE_UP)    sta = "not found - gave up";
            field(F2, 120, 106 + 7, sta, 2, COL_TEXT, false);
            field(F3, 120, 142 + 7, n.staIp[0] ? n.staIp : "---", 2, COL_TEXT, false);
            fmtTime(buf, sizeof buf, n.epoch, "%d-%m-%Y %H:%M:%S", "not synced");
            field(F4, 120, 178 + 7, buf, 2, COL_TEXT, false);
            break;
        }

        case ScreenId::PAY:
        case ScreenId::MENU:
        case ScreenId::SETTINGS:
            break;  // static, nothing to refresh
    }
}

// =============================================================================
//  Comms banner
// =============================================================================

void DisplayManager::drawBanner(bool show) {
    if (show == bannerUp_) return;
    bannerUp_ = show;
    if (!show) {
        tft_.fillRect(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, COL_BG);
        return;
    }
    // Inverted rather than red: red belongs to the overload alerts a later phase
    // needs, and black-on-white is just as impossible to miss.
    tft_.fillRect(0, FOOT_Y, SCR_W, SCR_H - FOOT_Y, TFT_WHITE);
    tft_.setTextDatum(MC_DATUM);
    tft_.setTextColor(TFT_BLACK, TFT_WHITE);
    tft_.drawString("PZEM COMMS FAIL  -  CHECK UART WIRING", SCR_W / 2,
                    FOOT_Y + (SCR_H - FOOT_Y) / 2, 2);
    tft_.setTextDatum(TL_DATUM);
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
        invalidateFields();
        bannerUp_     = false;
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
            invalidateFields();
            bannerUp_ = false;
            drawChrome(menu, st);
        } else if (menu.screen() == ScreenId::MENU ||
                   menu.screen() == ScreenId::SETTINGS) {
            drawList(menu);
        }
    } else if (elapsedMs(now_ms, lastRefreshMs_) < DISPLAY_REFRESH_MS) {
        serviceBacklight(now_ms);
        return;
    }

    lastRefreshMs_ = now_ms;
    drawValues(now_ms, menu, st);
    drawBanner(!st.commsOk);
    serviceBacklight(now_ms);
}
