#include "MenuSystem.h"
#include "EnergyStore.h"  // elapsedMs()
#include "Icons.h"

// =============================================================================
//  The tree. This table IS the menu — see the header for why.
//
//   A list shows at most 5 rows (DisplayManager::drawList), so a sixth item
//   goes into a sub-list rather than off the bottom of the screen.
//
//   idx  label             screen          parent firstChild count  long press, icon
// =============================================================================
static const MenuNode MENU_NODES[] = {
    /*  0 */ {"Home",          ScreenId::HOME,          -1,  1, 1, MenuAction::NONE, ICON_METER},
    /*  1 */ {"Menu",          ScreenId::MENU,           0,  2, 5, MenuAction::NONE, ICON_SETTINGS},
    /*  2 */ {"Live Readings", ScreenId::HOME,           1, -1, 0, MenuAction::NONE, ICON_BOLT},
    /*  3 */ {"Energy",        ScreenId::ENERGY,         1, -1, 0, MenuAction::NONE, ICON_METER},
    /*  4 */ {"Billing",       ScreenId::MENU,           1,  7, 2, MenuAction::NONE, ICON_BILL},
    /*  5 */ {"Statistics",    ScreenId::STATS,          1, -1, 0, MenuAction::NONE, ICON_CHART},
    /*  6 */ {"Settings",      ScreenId::SETTINGS,       1,  9, 4, MenuAction::NONE, ICON_SETTINGS},
    /*  7 */ {"Current Bill",  ScreenId::BILL,           4, -1, 0, MenuAction::CLOSE_CYCLE, ICON_BILL},
    /*  8 */ {"Pay Last Bill", ScreenId::PAY,            4, -1, 0, MenuAction::NONE, ICON_QR},
    /*  9 */ {"Reset Session", ScreenId::RESET_SESSION,  6, -1, 0, MenuAction::RESET_SESSION, ICON_RESET},
    /* 10 */ {"Backlight",     ScreenId::BRIGHTNESS,     6, -1, 0, MenuAction::NONE, ICON_BRIGHTNESS},
    /* 11 */ {"Network",       ScreenId::NETWORK,        6, -1, 0, MenuAction::NONE, ICON_WIFI},
    /* 12 */ {"About",         ScreenId::ABOUT,          6, -1, 0, MenuAction::NONE, ICON_INFO},
};

static constexpr int8_t NODE_HOME = 0;

const MenuNode &MenuSystem::node() const { return MENU_NODES[cur_]; }

const MenuNode &MenuSystem::child(uint8_t i) const {
    return MENU_NODES[node().firstChild + i];
}

bool MenuSystem::takeLayoutDirty() {
    const bool d = layoutDirty_;
    layoutDirty_ = false;
    return d;
}

void MenuSystem::goTo(int8_t idx, uint32_t now_ms) {
    const int8_t from = cur_;
    cur_               = idx;
    layoutDirty_       = true;
    lastCycleMs_       = now_ms;
    // A "done" acknowledgement belongs to the screen it happened on.
    confirmedAtMs_     = 0;

    // Walking back up: park the cursor on the row we just came out of, rather
    // than dumping the user at the top of the list every time.
    const MenuNode &n = MENU_NODES[cur_];
    cursor_ = 0;
    if (n.childCount > 0 && from >= n.firstChild && from < n.firstChild + n.childCount) {
        cursor_ = (uint8_t)(from - n.firstChild);
    }
}

void MenuSystem::tick(uint32_t now_ms) {
    if (node().screen != ScreenId::HOME) {
        if (elapsedMs(now_ms, lastInputMs_) >= MENU_TIMEOUT_MS) goTo(NODE_HOME, now_ms);
        return;
    }
    if (elapsedMs(now_ms, lastCycleMs_) < HOME_CYCLE_MS) return;
    lastCycleMs_ = now_ms;
    homePage_    = (uint8_t)((homePage_ + 1) % HOME_PAGES);
    layoutDirty_ = true;
}

MenuAction MenuSystem::handle(UiEvent e, uint32_t now_ms) {
    const MenuNode &n = node();
    lastInputMs_ = now_ms;  // any input at all restarts the return-to-HOME timer

    // ---- HOME: a carousel, not a list ---------------------------------------
    if (n.screen == ScreenId::HOME) {
        switch (e) {
            case UiEvent::SCROLL_DOWN:
                homePage_    = (uint8_t)((homePage_ + 1) % HOME_PAGES);
                lastCycleMs_ = now_ms;  // manual paging defers the auto-cycle
                layoutDirty_ = true;
                break;
            case UiEvent::SCROLL_UP:
                homePage_    = (uint8_t)((homePage_ + HOME_PAGES - 1) % HOME_PAGES);
                lastCycleMs_ = now_ms;
                layoutDirty_ = true;
                break;
            case UiEvent::SELECT:
                goTo(n.firstChild, now_ms);
                break;
            default:
                break;  // BACK from HOME is deliberately a no-op
        }
        return MenuAction::NONE;
    }

    // ---- Leaves that consume events before the generic handling -------------
    if (n.screen == ScreenId::BRIGHTNESS) {
        // layoutDirty_ so the percentage and bar track the encoder immediately
        // rather than waiting up to a refresh interval, which feels laggy on a
        // control the user is actively turning.
        if (e == UiEvent::SCROLL_UP)   { layoutDirty_ = true; return MenuAction::BRIGHTNESS_UP; }
        if (e == UiEvent::SCROLL_DOWN) { layoutDirty_ = true; return MenuAction::BRIGHTNESS_DOWN; }
    }
    if (e == UiEvent::SELECT_LONG && n.onLongPress != MenuAction::NONE) {
        confirmedAtMs_ = now_ms;
        layoutDirty_   = true;
        return n.onLongPress;
    }

    // ---- Generic tree navigation --------------------------------------------
    if (e == UiEvent::BACK) {
        if (n.parent >= 0) goTo(n.parent, now_ms);
        return MenuAction::NONE;
    }

    if (n.childCount == 0) return MenuAction::NONE;  // leaf: nothing else to do

    switch (e) {
        case UiEvent::SCROLL_DOWN:
            cursor_      = (uint8_t)((cursor_ + 1) % n.childCount);
            layoutDirty_ = true;
            break;
        case UiEvent::SCROLL_UP:
            cursor_      = (uint8_t)((cursor_ + n.childCount - 1) % n.childCount);
            layoutDirty_ = true;
            break;
        case UiEvent::SELECT: {
            const int8_t target = (int8_t)(n.firstChild + cursor_);
            // A row whose screen is HOME means "leave the menu" — that is a
            // property of the table, not a special case in the navigation.
            goTo(MENU_NODES[target].screen == ScreenId::HOME ? NODE_HOME : target, now_ms);
            break;
        }
        default:
            break;
    }
    return MenuAction::NONE;
}
