// SPDX-License-Identifier: GPL-3.0-or-later
// Which of the game's own screens is up, for the play-test bridge's `screen` state member (docs/playtest.md "screen"):
// a tester reads the title, the save list, the pause menu's page and the focused button from the state, not from a
// picture. The module notes each screen update it is given (hos_coop_game_screen: every menu screen's update) while
// the bridge is on; the state names the one that takes input now.
// Logic only (no game, no lock of the game's): coop_hookshot.cpp notes, coop_playtest.cpp asks;
// tests/hookshot/screen_watch_test.cpp drives it.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace CoopScreenWatch {

// A screen class's word by its vtable (main offset, build e0f3ccfaf50065ae; docs/game-ui.md "The screens co-op cares
// about"). nullptr: a class the state does not name (its updates are not noted).
const char* NameOf(std::uint64_t vtable_offset);
// Whether a screen of that word takes the pad (its focused button is worth reading): the title, the save screens, the
// pause menu's pages and panels, the questions. Not the HUD, balloons or banners.
bool TakesInput(std::string_view name);
// The pause menu's category word (the menu manager's page: 0 collection ... 6 key_items), "" for another number.
const char* CategoryWord(int category);

// One screen update as noted.
struct Seen {
    std::string name;          // NameOf
    int state = 0;             // the screen's state byte (+0x1a6): 0, 1 opening, 2 open, 3 closing
    std::string focused;       // its focused button's pane name ("" none)
    int focused_index = -1;    // that button's place in the screen's list (0 the first), -1 none
    bool ready = false;        // that button takes a choice now (CoopModScreens::Choosable)
    std::uint64_t ms = 0;      // steady clock ms of the update
    std::uint64_t frame = 0;   // the bridge's frame count then
};

// A screen still counts as up when its last update is this recent (in ms), or, with the game held by the bridge, when
// it updated at most kFreshFrames before the bridge's frame (a held game runs no screen update).
inline constexpr std::uint64_t kFreshMs = 300;
inline constexpr std::uint64_t kFreshFrames = 2;

class Watch {
public:
    // A screen's update (any game thread).
    void Note(const Seen& s);
    // The screens up now (fresh as above), the one that takes input first (Pick's order). Any thread.
    std::vector<Seen> Up(std::uint64_t now_ms, std::uint64_t frame_now, bool held) const;
    void Clear();

private:
    mutable std::mutex mutex_;
    std::vector<Seen> seen_;   // the last update of each word
};
Watch& TheWatch();

// `up` in order: the screen that takes input first (a question over the save list over the pause menu over the title),
// screens that take no input last.
void Order(std::vector<Seen>& up);

// The member's value: {"name":..., "focused":..., "focused_index":..., "ready":..., "page":..., "up":[...]}.
// name: the first of `up` that takes input; else "pause" when the pause menu's tab strip is up (the - menu's Map
// page), "game" when the HUD is up (in play), null when nothing is up (a load, or no screen update yet). page: `page`
// while the pause menu (its pages or its strip) is up, else null; "" is null too.
std::string Json(const std::vector<Seen>& up, const std::string& page);

}  // namespace CoopScreenWatch
