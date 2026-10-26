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

    void drawChrome(MenuSystem &menu, const UiState &st);
    void drawValues(uint32_t now_ms, MenuSystem &menu, const UiState &st);
    void drawTitle(const char *text);
    void drawList(MenuSystem &menu);
    void drawRowLabels(const char *const *labels, uint8_t count, int16_t firstY,
                       int16_t pitch);
    void drawBanner(bool show);
    void drawPay(const UiState &st);

    // Geometry for the next field() calls. Set per page section.
    void setFieldSize(int16_t w, int16_t h) { fieldW_ = w; fieldH_ = h; }

    // Resize the scratch sprite. Only ever called from field() after a value has
    // actually changed, so a page sitting still costs nothing.
    void useSprite(int16_t w, int16_t h);
    void field(uint8_t slot, int16_t x, int16_t y, const char *txt,
               uint8_t font, uint16_t colour, bool rightAlign = true);
    void invalidateFields();

    TFT_eSPI    tft_;
    TFT_eSprite spr_{&tft_};
    Preferences prefs_;

    static constexpr uint8_t MAX_FIELDS = 8;
    static constexpr uint8_t FIELD_LEN  = 24;
    char cache_[MAX_FIELDS][FIELD_LEN] = {};

    int16_t  sprW_   = 0, sprH_   = 0;   // current sprite geometry
    int16_t  fieldW_ = 200, fieldH_ = 30; // geometry the next field() will use

    const MenuNode *lastNode_     = nullptr;
    uint8_t         lastHomePage_ = 0;

    uint8_t  brightness_ = BACKLIGHT_DEFAULT;
    bool     dimmed_     = false;
    bool     ok_         = false;
    bool     splashUp_   = true;
    bool     bannerUp_   = false;
    uint32_t lastInputMs_   = 0;
    uint32_t lastRefreshMs_ = 0;
};
