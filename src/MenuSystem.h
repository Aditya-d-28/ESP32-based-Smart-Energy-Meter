#pragma once
#include <stdint.h>
#include "config.h"
#include "InputManager.h"

// =============================================================================
//  MenuSystem — navigation as a data-driven tree.
//
//  Adding a screen (a "Wi-Fi Setup" page, say) means
//  adding a row to MENU_NODES (and a ScreenId to render it). It must never mean
//  editing handle(), which knows only about parents, children and cursors.
//
//  No Arduino types here — test/test_logic.cpp drives this on the host to prove
//  BACK always walks back to HOME.
// =============================================================================

enum class ScreenId : uint8_t {
    HOME,
    MENU,           // a plain list of child rows, titled with the node's label
    ENERGY,
    STATS,
    SETTINGS,
    RESET_SESSION,
    BRIGHTNESS,
    ABOUT,
    BILL,
    PAY,
    NETWORK,
};

// What the menu asks the application to do. The menu itself owns no hardware.
enum class MenuAction : uint8_t {
    NONE,
    RESET_SESSION,
    BRIGHTNESS_UP,
    BRIGHTNESS_DOWN,
    CLOSE_CYCLE,
};

struct MenuNode {
    const char *label;
    ScreenId    screen;
    int8_t      parent;      // -1 for the root
    int8_t      firstChild;  // -1 for a leaf; children are contiguous
    uint8_t     childCount;
    // What holding SELECT for LONG_PRESS_MS does here. Destructive actions
    // live behind a long press so a stray click can never trigger one.
    MenuAction  onLongPress;
    const char *icon;        // from Icons.h, drawn beside the label in a list
};

class MenuSystem {
public:
    // Live readings / Energy / Status, cycled on the HOME screen.
    static constexpr uint8_t HOME_PAGES = 3;

    MenuAction handle(UiEvent e, uint32_t now_ms);

    // Advances the HOME carousel, and returns any other page to HOME after
    // MENU_TIMEOUT_MS without input. Safe to call every loop.
    void tick(uint32_t now_ms);

    const MenuNode &node()  const;
    const MenuNode &child(uint8_t i) const;
    ScreenId        screen() const { return node().screen; }
    uint8_t         childCount() const { return node().childCount; }
    uint8_t         cursor()   const { return cursor_; }
    uint8_t         homePage() const { return homePage_; }

    // True once per layout change. The renderer uses it to decide between a
    // full repaint and touching only the values that moved.
    bool takeLayoutDirty();

    // Non-zero for a short while after a confirmed session reset, so the
    // confirm screen can acknowledge the long-press.
    uint32_t confirmedAtMs() const { return confirmedAtMs_; }

private:
    void goTo(int8_t idx, uint32_t now_ms);

    int8_t   cur_          = 0;  // index into MENU_NODES; 0 is HOME
    uint8_t  cursor_       = 0;
    uint8_t  homePage_     = 0;
    uint32_t lastCycleMs_  = 0;
    uint32_t lastInputMs_  = 0;
    uint32_t confirmedAtMs_ = 0;
    bool     layoutDirty_  = true;
};
