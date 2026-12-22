// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): the level rules (reports/design-rogue-levelup.md section 4.0; phase P0).
// Pure: no game memory, no emulator code; tests/lichii/rogue_level_test.cpp.
//  - The curve: to leave level L (from 1) a party needs base(L) = 6 + 5(L-1) + (L-1)(L-1)/2 XP (integer division),
//    times the party: need = base x (10 + 6(p-1)) / 10 x kXpNeedTenths[L] / 10, p = the players in the run when the level
//    began (1..16).
//    Overflow XP carries; several levels can fall due at once (the pick queue takes one pick per level).
//  - The roll: MY game rolls MY offers: rng = SplitMix64(run_seed ^ player x 0x9E3779B97F4A7C15 ^ level << 8 ^ reroll).
//    Eligible rows: level below max; a NEW weapon/ability needs a free slot of its kind; my age in the row's ages; a
//    grant not at its cap. Weight 10; x2 owned (an upgrade); x3 when a combo row pairs it with a row I own; grant rows
//    x2 while my hearts are at or below half. A row may have its own base weight (the weapon grants: 20). Three distinct rows without replacement; fewer than three eligible: the
//    fillers (heart refill, magic refill, ammo refill: the table's filler rows in table order) fill the rest.
//  - Auto-pick at timer 0: the offer with the highest weight, ties the first.
// The table rows here are a VIEW (ids and rules only): the one table (coop_rogue_arsenal.h kRows, plus the grant rows
// of phase 3) is turned into it by the phase that wires real level-ups (P1). P0 decisions inside the design's mechanism:
//  - filler rows are never drawn by weight, only used to fill (they are "always eligible", so drawing them would crowd
//    out real offers);
//  - a combo row is eligible only while I own both partners at their max level (design-rogue-arsenal appendix A4);
//    once I own it, it has replaced both: they are offered no more and hold no slot.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace CoopRogueLevel {

inline constexpr int kMaxParty = 16;
inline constexpr std::uint64_t kGolden = 0x9E3779B97F4A7C15ull;
inline constexpr int kOffers = 3;
// build-trial-horde-5x-0144 / review-0144-kw: a wave plans 5x the enemies, but the kills a wave can bring grow with the
// live caps, not the budget (co-op own cap 8 -> 20 a game, solo awake 18 -> 32/48: 1.8-2.7x; past them entries wait
// and drop). Need x 2 keeps level ups at least as frequent as before (owner: the horde, not slower upgrades) and
// never back to back; x 5 would have halved their pace.
// build-trial-xp-strength-0152: a kill gives cost x tier (1/2/4/6, boss 10) x LifePct(wave) (CoopRogueWaves::XpOf).
// Early waves give what they gave before (small kinds, LifePct ~100), later waves several times more (wave 10 ~5x), so
// one flat factor either slows the early level ups or speeds the late ones. The factor ramps with the level instead:
// x 2 (as before) to leave L1-L2, then up to x 10.9 from L11 on. Fitted so no wave is really slower (owner: no slower level
// ups): per wave 1-20, parties 1/2/3/4/8 and live caps 20/30/40, the average level is at most 0.5 (from wave 11 0.75) under
// the old rule's and about 1 over it; the first level up still comes in wave 1 (tests/lichii/
// rogue_level_test.cpp "the pace"): who gives the XP changes, not how fast a party levels.
inline constexpr std::array<std::uint32_t, 11> kXpNeedTenths{20, 20, 24, 26, 32, 44, 64, 78, 80, 96, 109};
// The need factor (in tenths) to leave level `level` (below 1 counts as 1; past the table its last value).
std::uint32_t NeedTenthsFor(int level);
inline constexpr int kDefaultWeaponSlots = 4, kDefaultAbilitySlots = 4;

// XP needed to leave level `level` (1..; below 1 counts as 1) with `party` players (clamped 1..kMaxParty).
std::uint32_t BaseFor(int level);
std::uint32_t NeedFor(int level, int party);

// The party's level progress (host side in P1; pure here).
struct Progress {
    int level = 1;
    std::uint32_t xp_into = 0;   // XP into this level
    int party = 1;               // players when this level began
};
// Adds `xp`; returns the levels gained (each one a pick due). `party_now` is taken for every level that begins here.
int AddXp(Progress& p, std::uint32_t xp, int party_now);

std::uint64_t SplitMix64(std::uint64_t& state);
std::uint64_t Seed(std::uint64_t run_seed, std::uint32_t player, int level, std::uint32_t reroll);

enum class Kind : std::uint8_t { weapon, ability, upgrade, combo, grant, item };
// design-rogue-item-upgrades (P1b): an item row (Kind::item) names one of my items (the arsenal's Item, as its number)
// and at most one element. It holds no weapon/ability slot. It is offered only while my inventory has its item
// (Me::items); one element per item: once I own an element row of an item (frost / flame / storm), the item's other
// element rows are offered no more. Weight 10, x2 owned (an upgrade), x2 when I own another row of the same item.
// design-rogue-weapon-upgrades-0144: both rules go by the item's FAMILY (CoopRogueArsenal::FamilyOf: a named sword's row
// and a "sword" row are one family), so sword rows build on each other and a sword has one element.
inline constexpr std::uint8_t kNoItem = 0xFF, kNoElement = 0;
inline constexpr int kMostItems = 32;   // Me::items is a 32-bit set (bit = the item's number)
inline constexpr std::uint8_t kAgeChild = 1, kAgeAdult = 2, kAgesBoth = 3;

struct Row {
    std::uint8_t id = 0;
    Kind kind = Kind::weapon;
    int max_level = 1;
    std::uint8_t ages = kAgesBoth;
    int cap = 0;                     // grant: how many times it can be taken (0: no cap)
    std::uint8_t partner_a = 0, partner_b = 0;   // combo only (row ids)
    bool filler = false;             // heart / magic / ammo refill: only fills a short roll
    std::string_view name;
    std::uint8_t item = kNoItem;     // item rows: the arsenal Item's number; kNoItem for every other row
    std::uint8_t element = kNoElement;   // item rows: 0 none, else the arsenal Element's number + 1
    std::uint32_t base_weight = 10;      // the roll's weight before its factors
    std::string_view caption{};          // what the row does, the card's line ("" none)
    // design-rogue-weapon-upgrades-0144 W2: an effect row's .of (the weapon row's id; 0 none). Offered only while I own
    // that row and no combo of mine replaced it; its element rule and "x2 same family" go by it.
    std::uint8_t of = 0;
    // A grant whose level is only what my inventory holds now, never my own takes (MeOf): the Bottled Fairy, which the
    // game's death uses up.
    bool held_only = false;
};

// What my game knows of me (P1 fills it from the run's state).
struct Me {
    std::uint8_t age = kAgeChild;    // kAgeChild or kAgeAdult
    std::vector<std::pair<std::uint8_t, int>> owned;   // (row id, level or times taken)
    int weapon_slots = kDefaultWeaponSlots, ability_slots = kDefaultAbilitySlots;
    bool hearts_low = false;         // at or below half
    std::uint32_t items = 0;         // the items my inventory has (bit = item number; coop_rogue_grants ItemsHeld)
    bool rows_full = false;          // my picks hold kMaxPickRows rows: a new row could not be stored, so none is offered
    int Owned(std::uint8_t id) const;
    bool HasItem(std::uint8_t item) const { return item < kMostItems && ((items >> item) & 1u) != 0; }
};

struct Offer {
    std::uint8_t id = 0;
    std::uint32_t weight = 0;        // 0 for a filler
    bool operator==(const Offer&) const = default;
};

// The weight of a row for me (0: not eligible). Fillers: 0 (never drawn).
std::uint32_t Weight(const Row& row, const Me& me, std::span<const Row> table);
// Three offers (fewer only when the table has too few rows and fillers).
std::vector<Offer> Roll(std::uint64_t run_seed, std::uint32_t player, int level, std::uint32_t reroll, const Me& me,
                        std::span<const Row> table);
// The auto-pick at timer 0: index of the highest weight, ties the first; -1 for none.
int AutoPick(std::span<const Offer> offers);
// Dev only (LICHII_COOP_ROGUE_DEV=1 '/rogue offer <id>', tooling-test-rogue-offer-0144): row `id` put in slot 1 of a
// rolled `offers`, the rolled others after it (a rolled copy of it dropped; the count kept, at most kOffers). The roll's
// own rules still hold: a row Weight() gives 0 for me now (age, cap or max level, a fairy held, slots, items, combos)
// is not put in. Returns "" when put in, else why not (`offers` unchanged).
std::string ForceFirst(std::vector<Offer>& offers, std::uint8_t id, const Me& me, std::span<const Row> table);

// ---- P1 (build-rogue-levelup-p1): the one table, my picks' value, what I owe, the shield ----

// The ONE table as the roll's view (design 4.0, contract C5): every live row of coop_rogue_arsenal.h kRows in its order
// (a trial row never: its proof is open), id = its index + 1, then the three fillers (ids kFiller* below; their gifts
// are phase 3's). Phase 3 adds the grant rows. The ids are the same in every game of one version (core's run start
// needs the same version). P1 decision inside the design's mechanism: an arsenal upgrade counts as neither a weapon
// nor an ability slot (the design counts slots for kind weapon/ability only).
inline constexpr std::uint8_t kFillerHeart = 0xF1, kFillerMagic = 0xF2, kFillerAmmo = 0xF3;
// Phase 3's grant rows (design 4.5; their gifts: coop_rogue_grants.h), after the arsenal's rows and the fillers:
// cap = max level (a grant is counted by times taken).
inline constexpr std::uint8_t kGrantHeart = 0xE1, kGrantMagic = 0xE2, kGrantDefence = 0xE3, kGrantBow = 0xE4,
                              kGrantSlingshot = 0xE5, kGrantBombs = 0xE6, kGrantDekuShield = 0xE7,
                              kGrantHylianShield = 0xE8, kGrantMirrorShield = 0xE9;
// P2c shatter: the Ice Arrow item the arsenal row ice_arrow's pick gives (coop_rogue_grants FlagsOf). A gift id only,
// no row of the roll's table (the row offered is the arsenal's ice_arrow).
inline constexpr std::uint8_t kGrantIceArrow = 0xEA;
// design-rogue-weapon-upgrades-0144 (W1b): the arms no run kit has, so their upgrades can come up: one each, weight
// kArmWeight until held (a new arm opens its rows). No Giant's Knife: it breaks.
inline constexpr std::uint8_t kGrantBiggoron = 0xEB, kGrantHammer = 0xEC, kGrantSticks = 0xED, kGrantBoomerang = 0xEE;
inline constexpr std::uint32_t kArmWeight = 20;
// design-rogue-core-p2-rows-0145 phase A: the Bottled Fairy, the game's own revive (a bottle's BottleItem Enum "Fairy",
// coop/host game_items.hpp kBottledFairy). Offered only while no bottle of mine holds a fairy (Row::held_only): a
// fairy the game used up (its BottleItem back to Empty) brings the card back. Weight as Heart Container.
inline constexpr std::uint8_t kGrantFairy = 0xEF;
// build-trial-child-start-0144 (owner rc-0144-3: "Trial runs should start as CHILD Link; becoming adult Link should be
// an upgrade card"): Adult Link, a child-only grant taken once (cap 1). Its gift is the adult kit's Master Sword and
// Hylian Shield, then the game's own age change (coop_rogue_grants TakeAgeUp: Sequence_IsChildhood off, the area loaded
// again). The adult rows (ages kAgeAdult: Bow, Mirror Shield, Biggoron, Hammer, the adult arsenal rows) come up only
// once our Link is adult; the child rows (Slingshot, Deku Shield, Sticks, Boomerang) only while he is a child.
inline constexpr std::uint8_t kGrantAdult = 0xF0;
std::span<const Row> Table();
const Row* Find(std::uint8_t id);              // in Table(); nullptr: unknown (an id of another version)
std::string_view ArsenalId(std::uint8_t id);   // the arsenal row's id ("bomb_bloom"); "" for a filler or unknown

// build-trial-ability-abouts-0152 (owner 12-20: "our abilities dont really have descriptions"): the pick card's line for
// `row` at the `level` the pick gives (clamped to 1..max level), English (the i18n key): what it does with that
// level's numbers, "Lv N: " first when the row has more than one level; a combo names the two rows it replaces. Never
// empty (a row with no words: its name).
std::string AboutOf(const Row& row, int level);
// The same line for the arsenal's row `index` (coop_rogue_arsenal.h kRows, trial rows too: Table() has none of them).
std::string ArsenalAbout(std::size_t index, int level);

// My picks as MOD_DATA mod "coop" key "rogue" (design 3 Wire): u8 version 1, u8 flags (bit0 choosing now), u8 the
// highest level answered, then up to 30 x (u8 row id, u8 level): at most 63 bytes.
inline constexpr std::string_view kModKey = "rogue";
inline constexpr std::size_t kMaxPickRows = 30;
inline constexpr std::uint8_t kPicksVersion = 1, kPicksChoosing = 1;
struct Picks {
    bool choosing = false;
    int answered = 1;    // the highest level answered (1: none yet; level 1 is the start)
    std::vector<std::pair<std::uint8_t, std::uint8_t>> rows;   // (row id, level), in the order first taken
    int Level(std::uint8_t id) const;   // 0: not owned
    bool operator==(const Picks&) const = default;
};
std::vector<std::uint8_t> PackPicks(const Picks& p);   // rows past kMaxPickRows are left out
// Nothing: empty (the cleared value), short, odd, version 0. A newer version is read by its known fields.
std::optional<Picks> UnpackPicks(std::span<const std::uint8_t> b);
// A pick taken: its row one level up (new: level 1, at most its max level and 255); a filler is not kept (it gives
// once, design 4.5). The row's level now (a filler or unknown id: 1). `held` (P3): the level my inventory already
// has of a grant row (coop_rogue_grants HeldLevel): the pick goes one above the higher of the two.
int Take(Picks& p, std::uint8_t id, int held = 0);
// The rows of `now` that are new or higher than in `was`, with their level now (the watchers' notices).
std::vector<std::pair<std::uint8_t, std::uint8_t>> Gained(const Picks& was, const Picks& now);
// My game's view for the roll: what I own, my age, my hearts. `held` (P3): grant rows my inventory already has
// (row id, level); a row counts at the higher of its pick and its held level. `items` (item upgrades P1b): the items
// my inventory has (coop_rogue_grants Held::items).
Me MeOf(const Picks& p, std::uint8_t age, bool hearts_low,
        std::span<const std::pair<std::uint8_t, int>> held = {}, std::uint32_t items = 0);

// What one player owes (design 4.0 pick queue, 4.4 join mid-way). The first party level my game sees in a run says
// what came before me: a joiner at level L owes the picks of levels 2..L, at most kJoinMostPicks of them (the newest;
// the older are dropped, Dropped() says how many). The host sees level 1 first: nothing owed.
inline constexpr int kJoinMostPicks = 5;
class Ledger {
public:
    Ledger() = default;
    // A rejoin with my picks kept (Kept): the levels up to `answered` are done, only later ones are owed (the same cap).
    explicit Ledger(int answered) : queued_(answered > 1 ? answered : 1) {}
    // The levels newly due at `party_level`, oldest first, each once.
    std::vector<int> Due(int party_level);
    int Dropped() const { return dropped_; }
    int Queued() const { return queued_; }

private:
    int queued_ = 1;
    bool seen_ = false;
    int dropped_ = 0;
};

// design-trial-midrun-players-0152 phase 4: a guest who left a run (Leave run, a lost link) keeps his picks for a Rejoin
// of that same run (this game's memory only; another run id: nothing kept).
struct Kept {
    std::uint32_t run_id = 0;   // 0: nothing kept
    Picks picks;
    int rerolls_left = 0;
    bool For(std::uint32_t run) const { return run_id != 0 && run_id == run; }
    // Run `run` begins for me: true = a rejoin of the run kept (the keep stays: this trip can still be given up);
    // another run drops it.
    bool Began(std::uint32_t run) {
        if (For(run)) return true;
        *this = Kept{};
        return false;
    }
};
// The gifts my picks stand for, given again into a fresh kit: each grant row's levels from 1 up (a Heart Container
// level is one more heart), in the order first taken; the ice_arrow row's Ice Arrows item. Arsenal rows are armed at
// their level by the glue, not given.
std::vector<std::pair<std::uint8_t, int>> GiftsOf(const Picks& p);

// Design 4.4 Shield: while my pick screen is open my Link takes 0 of an enemy's hit; a player's hit (PvP) and a heal
// pass as they are.
constexpr std::int32_t ShieldTakes(std::int32_t sum, bool open, bool our_link, bool by_enemy) {
    return open && our_link && by_enemy && sum > 0 ? 0 : sum;
}

}  // namespace CoopRogueLevel
