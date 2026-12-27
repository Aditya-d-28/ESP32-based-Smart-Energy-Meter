#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <TFT_eSPI.h>
#include "MenuSystem.h"
#include "UiState.h"
#include "config.h"

// =============================================================================
//  DisplayManager — everything the ILI9341 knows about.
//
//  Rendering rule: the screen is only cleared when the LAYOUT changes. On every
//  other refresh each numeric field is formatted to a string, compared with the
//  string already on screen, and repainted through a sprite only if it differs.
//  That is what keeps the live pages flicker-free — and comparing formatted
//  strings sidesteps floating-point equality entirely, since what the user
//  actually sees is the string.
// =============================================================================

class DisplayManager {
public:
    // False if the panel did not come up as expected. main.cpp carries on
    // measuring and logging over Serial either way — a dead TFT must not take
    // the meter down with it.
    bool begin();

    // Splash is drawn once here; tick() simply refuses to paint over it until
    // SPLASH_MS has elapsed, so nothing blocks.
    void splash();

    void tick(uint32_t now_ms, MenuSystem &menu, const UiState &st);

    // Any UiEvent restores full brightness and restarts the idle timer.
    void wake(uint32_t now_ms);

    void nudgeBrightness(int16_t delta);
    uint8_t brightness() const { return brightness_; }

private:
    void applyBacklight(uint8_t level);
    void serviceBacklight(uint32_t now_ms);

    // Everything that is fixed while a page is up: header, cards, labels.
    void drawChrome(MenuSystem &menu, const UiState &st);
    void drawValues(uint32_t now_ms, MenuSystem &menu, const UiState &st);
    void drawHeader(const UiState &st);
    void drawFooter(uint32_t now_ms, MenuSystem &menu, const UiState &st);
    void drawListRow(MenuSystem &menu, uint8_t i);
    void drawList(MenuSystem &menu);
    void drawRows(const char *const *labels, uint8_t count);
    void drawGauge(float watts);
    void drawPay(const UiState &st);

    void card(int16_t x, int16_t y, int16_t w, int16_t h);
    // Fixed text, straight to the panel. Datum is one of TFT_eSPI's *_DATUM.
    void label(int16_t x, int16_t y, const char *txt, const uint8_t *font,
               uint16_t colour, uint16_t bg, uint8_t datum);

    // Text that changes. x, y, w, h is the box it owns; the text is centred
    // vertically in it and aligned across it by `datum` (ML, MC or MR).
    void field(uint8_t slot, int16_t x, int16_t y, int16_t w, int16_t h,
               const char *txt, const uint8_t *font, uint16_t colour, uint16_t bg,
               uint8_t datum);
    // The value on the right of row `i` of a drawRows() page.
    void rowValue(uint8_t i, const char *txt, uint16_t colour);
    void invalidate();

    // Resize the scratch sprite. Only ever called after a value has actually
    // changed, so a page sitting still costs nothing.
    bool useSprite(int16_t w, int16_t h);

    TFT_eSPI    tft_;
    TFT_eSprite spr_{&tft_};
    Preferences prefs_;

    static constexpr uint8_t MAX_FIELDS = 10;
    static constexpr uint8_t FIELD_LEN  = 40;
    char     cache_[MAX_FIELDS][FIELD_LEN] = {};
    uint16_t cacheColour_[MAX_FIELDS]      = {};

    int16_t sprW_ = 0, sprH_ = 0;   // current sprite geometry

    // The font each target has loaded. Loading parses the glyph table, so it is
    // skipped when the font has not changed.
    const uint8_t *tftFont_ = nullptr;
    const uint8_t *sprFont_ = nullptr;

    int16_t  gaugeDeg_    = -1;     // sweep on screen now, -1 = not drawn yet
    uint16_t gaugeColour_ = 0;
    uint8_t  lastCursor_  = 0;

    const MenuNode *lastNode_     = nullptr;
    uint8_t         lastHomePage_ = 0;

    uint8_t  brightness_ = BACKLIGHT_DEFAULT;
    bool     dimmed_     = false;
    bool     ok_         = false;
    bool     splashUp_   = true;
    uint32_t lastInputMs_   = 0;
    uint32_t lastRefreshMs_ = 0;
};
