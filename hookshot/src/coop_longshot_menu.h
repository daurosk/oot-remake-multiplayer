// SPDX-License-Identifier: GPL-3.0-or-later
// The pause menu's Longshot Settings button opens Longshot's own menu (player report 261). Two games, two ways:
// - Longshot v4 (patches-v4 0045): the game's game_insert_menu_show, found through HosCoopApi.host_sym, opens the
//   Insert menu as its key does. v4 has no hos_coop_menu tabs, so it never reads hos_coop_menu_wanted.
// - Longshot v3 (patch 0037): hos_coop_menu_wanted answers HOS_COOP_MENU_WANT_LONGSHOT at the menu's next tick.
#pragma once

namespace CoopLongshotMenu {

inline constexpr const char* kShowName = "game_insert_menu_show";
using ShowFn = void (*)();

// v4's open when the game has it (true), else v3's want (false).
inline bool Open(ShowFn show, void (*want)()) {
    if (show != nullptr) {
        show();
        return true;
    }
    want();
    return false;
}

}  // namespace CoopLongshotMenu
