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
//    bag), Bomb Bag (small/medium/large), Deku (child) / Hylian / Mirror (adult) Shield; the arms (adult:
//    Biggoron's Sword, Megaton Hammer; child: Deku Sticks with the capacity filled, Boomerang); fillers: heart refill
//    (Life = MaxLife), magic refill (MP = MPMax), ammo refill (every owned ammo to its capacity); Bottled Fairy
//    (design-rogue-core-p2-rows-0145 A: the game's own bottle flags, BottleItem = Fairy in my first owned empty
//    bottle, else in the first slot I do not own, made a bottle as the game's slot unit: StockNum + IsValid; a bottle
//    holding anything else is never touched; held = a bottle of mine holds a fairy, coop::host::bottled_fairy). The
//    bottles' contents are game Enums: the present frame reads and writes them through EnumBackedFlags.
//  - What my game already holds counts as owned for the roll (HeldLevel): a shield the run kit gave is not offered.
// The queue: my pick (the module's game-thread step) queues the gift; the present frame (coop_hook) writes it on the
// next frame through the game's flag store, solo or in a session.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/flags.hpp"

namespace CoopCheatGive {
class LinkLife;
}

namespace CoopRogueGrants {

// rca-fairy-grant-not-readable-0144: a bottle's contents (PlayerStatus.AssignableItem.BottleInfo.Bottle<X>.BottleItem,
// game_items letters::kBottles[i].item) is a game Enum flag, which the game's flag store (GameFlagStore: Bool, Int and
// shared UInt items only, on purpose) neither reads nor writes. This store serves those five keys from the game's own
// Enum port (GameFlags get_enum / set_enum, as the quests and the letter bottles use it) as kind uint32, and passes
// every other key and question to `inner`. The present frame wraps the game's store in it for the grants.
class EnumBackedFlags final : public coop::host::FlagStore {
public:
    using Get = std::function<std::optional<std::uint32_t>(std::uint32_t)>;
    using Set = std::function<bool(std::uint32_t, std::uint32_t)>;
    EnumBackedFlags(coop::host::FlagStore& inner, Get get, Set set)
        : inner_(inner), get_(std::move(get)), set_(std::move(set)) {}
    std::optional<coop::protocol::FlagEntry> read(coop::host::FlagKey key) override;
    bool write(const coop::protocol::FlagEntry& entry) override;
    bool write_exact(const coop::protocol::FlagEntry& entry) override;
    bool write_load_back(const coop::protocol::FlagEntry& entry) override;
    bool is_count(coop::host::FlagKey key) override { return inner_.is_count(key); }
    bool is_max(coop::host::FlagKey key) override { return inner_.is_max(key); }
    bool holds(coop::host::FlagKey key) override { return inner_.holds(key); }
    bool holds_exact(const coop::protocol::FlagEntry& entry) override { return inner_.holds_exact(entry); }
    const char* refusal() override { return inner_.refusal(); }
    bool busy(coop::host::FlagKey key) override { return inner_.busy(key); }
    Known known(coop::host::FlagKey key) override { return inner_.known(key); }
    bool is_one_way(coop::host::FlagKey key) override { return inner_.is_one_way(key); }
    // One of the five bottles' contents keys (named, element 0).
    static bool IsBottleItem(coop::host::FlagKey key);

private:
    coop::host::FlagStore& inner_;
    Get get_;
    Set set_;
};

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
// Bottled Fairy: 0 only while FairyRoom finds room for one (the grant's own test), else 1 (held, full, unreadable).
int HeldLevel(coop::host::FlagStore& game, std::uint8_t id);
// My hearts at or below half (PlayerStatus.Life * 2 <= PlayerStatus.MaxLife; the flags mirror the Life component).
bool HeartsLow(coop::host::FlagStore& game);
// Item upgrades (design-rogue-item-upgrades P1b): the item flags that say my inventory has an arsenal Item (its number),
// any one of them enough; empty for an unknown number. Every name is an item flag of coop/host game_items.
std::vector<std::string_view> ItemFlagsOf(std::uint8_t item);
// The items my inventory has as the roll's set (bit = item number, CoopRogueLevel::Me::items).
std::uint32_t ItemsHeld(coop::host::FlagStore& game);

// What the roll reads of my inventory (the present frame refreshes it while a run is on).
struct Held {
    bool known = false;
    bool hearts_low = false;
    std::vector<std::pair<std::uint8_t, int>> levels;   // (grant row id, level held), only rows held
    std::uint32_t items = 0;   // item upgrades: ItemsHeld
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
// build-trial-child-start-0144: true once after Frame gave Adult Link (kGrantAdult): the present frame then does the
// game's own age change (Sequence_IsChildhood off, the adult kit worn, the area loaded again). Any thread.
bool TakeAgeUp();

}  // namespace CoopRogueGrants
