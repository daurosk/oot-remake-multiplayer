// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): the grants that are not weapons (reports/design-rogue-levelup.md section 4.5,
// phase P3). A grant row's pick is one gift into my own game's flags, as the game's own pickup writes it
// (coop_cheat_give.h Give: the item flag, its IsGet, the ammo and capacity floors of item_grants), or one write of our
// Link's Life / magic through the LinkLife components (LinkBackedFlags: the component first, the flag its mirror).
// A run's flags are not shared (design-rogue-core: FlagWatcher::set_run), so a gift is mine alone.
// Pure (no emulator code): tests/lichii/rogue_grants_test.cpp with a fake flag store and a fake LinkLife.
//  - Rows (ids in coop_rogue_level.h kGrant*): Heart Container (17: most life +1 heart, then filled), Great Fairy's
//    magic (1: Item_FairyBless_MP, 2: Item_FairyBless_MPDouble), Great Fairy's defence (Item_FairyBless_DefenseDouble +
//    PlayerStatus.IsDefenseUP), Bow (adult) / Slingshot (child) (1: the weapon, 2/3: the medium/large quiver or bullet
//    bag), Bomb Bag (small/medium/large), Deku (child) / Hylian / Mirror (adult) Shield; fillers: heart refill
//    (Life = MaxLife), magic refill (MP = MPMax), ammo refill (every owned ammo to its capacity).
//  - What my game already holds counts as owned for the roll (HeldLevel): a shield the run kit gave is not offered.
// The queue: my pick (the module's game-thread step) queues the gift; the present frame (coop_hook) writes it on the
// next frame through the game's flag store, solo or in a session.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/flags.hpp"

namespace CoopCheatGive {
class LinkLife;
}

namespace CoopRogueGrants {

struct Result {
    bool ok = false;        // every write done (or already at its value)
    bool changed = false;   // at least one value is new
    std::string text;       // what it did ("PlayerStatus.MaxLife 12 -> 16; ..."), or why not
};

// The item flags a grant row gives at `level` (1..), in order; empty for a filler (its writes are refills) or an
// unknown row / level. Every name is an item flag of coop/host game_items (rogue_grants_test).
std::vector<std::string_view> FlagsOf(std::uint8_t id, int level);

// Gives row `id` at `level` into `store` (a LinkBackedFlags in the game: Life, MaxLife and MP go into our Link's
// components first).
Result Apply(coop::host::FlagStore& store, std::uint8_t id, int level);

// The level my inventory already has of a grant row (0: none). Heart Container: its cap at the game's most hearts.
int HeldLevel(coop::host::FlagStore& game, std::uint8_t id);
// My hearts at or below half (PlayerStatus.Life * 2 <= PlayerStatus.MaxLife; the flags mirror the Life component).
bool HeartsLow(coop::host::FlagStore& game);

// What the roll reads of my inventory (the present frame refreshes it while a run is on).
struct Held {
    bool known = false;
    bool hearts_low = false;
    std::vector<std::pair<std::uint8_t, int>> levels;   // (grant row id, level held), only rows held
};

// ---- the queue (any thread) ----
// A run's levels are on (the module's step, each frame). Off: the queue and the held view are dropped.
void SetOn(bool on);
void Queue(std::uint8_t id, int level);
Held Snapshot();
// The present frame has work: a run is on or a gift waits.
bool Wanted();
// The present frame, once per frame of the right game: gives the queued gifts into `game` (through `link`), and
// refreshes the held view. Returns the log lines ("rogue: grant ..."). A gift that wrote nothing (no Link yet, a
// load) waits for a later frame, at most kTries frames.
inline constexpr int kTries = 300;
std::vector<std::string> Frame(coop::host::FlagStore& game, CoopCheatGive::LinkLife* link);

}  // namespace CoopRogueGrants
