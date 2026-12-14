// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): the level rules (reports/design-rogue-levelup.md section 4.0; phase P0).
// Pure: no game memory, no emulator code; tests/lichii/rogue_level_test.cpp.
//  - The curve: to leave level L (from 1) a party needs base(L) = 6 + 5(L-1) + (L-1)(L-1)/2 XP (integer division),
//    times the party: need = base x (10 + 6(p-1)) / 10, p = the players in the run when the level began (1..16).
//    Overflow XP carries; several levels can fall due at once (the pick queue takes one pick per level).
//  - The roll: MY game rolls MY offers: rng = SplitMix64(run_seed ^ player x 0x9E3779B97F4A7C15 ^ level << 8 ^ reroll).
//    Eligible rows: level below max; a NEW weapon/ability needs a free slot of its kind; my age in the row's ages; a
//    grant not at its cap. Weight 10; x2 owned (an upgrade); x3 when a combo row pairs it with a row I own; grant rows
//    x2 while my hearts are at or below half. Three distinct rows without replacement; fewer than three eligible: the
//    fillers (heart refill, magic refill, ammo refill: the table's filler rows in table order) fill the rest.
//  - Auto-pick at timer 0: the offer with the highest weight, ties the first.
// The table rows here are a VIEW (ids and rules only): the one table (coop_rogue_arsenal.h kRows, plus the grant rows
// of phase 3) is turned into it by the phase that wires real level-ups (P1). P0 decisions inside the design's mechanism:
//  - filler rows are never drawn by weight, only used to fill (they are "always eligible", so drawing them would crowd
//    out real offers);
//  - a combo row is eligible only while I own both partners (a combo of rows I do not have gives nothing).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace CoopRogueLevel {

inline constexpr int kMaxParty = 16;
inline constexpr std::uint64_t kGolden = 0x9E3779B97F4A7C15ull;
inline constexpr int kOffers = 3;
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

enum class Kind : std::uint8_t { weapon, ability, upgrade, combo, grant };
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
};

// What my game knows of me (P1 fills it from the run's state).
struct Me {
    std::uint8_t age = kAgeChild;    // kAgeChild or kAgeAdult
    std::vector<std::pair<std::uint8_t, int>> owned;   // (row id, level or times taken)
    int weapon_slots = kDefaultWeaponSlots, ability_slots = kDefaultAbilitySlots;
    bool hearts_low = false;         // at or below half
    int Owned(std::uint8_t id) const;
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
std::span<const Row> Table();
const Row* Find(std::uint8_t id);              // in Table(); nullptr: unknown (an id of another version)
std::string_view ArsenalId(std::uint8_t id);   // the arsenal row's id ("bomb_bloom"); "" for a filler or unknown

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
// (row id, level); a row counts at the higher of its pick and its held level.
Me MeOf(const Picks& p, std::uint8_t age, bool hearts_low,
        std::span<const std::pair<std::uint8_t, int>> held = {});

// What one player owes (design 4.0 pick queue, 4.4 join mid-way). The first party level my game sees in a run says
// what came before me: a joiner at level L owes the picks of levels 2..L, at most kJoinMostPicks of them (the newest;
// the older are dropped, Dropped() says how many). The host sees level 1 first: nothing owed.
inline constexpr int kJoinMostPicks = 5;
class Ledger {
public:
    // The levels newly due at `party_level`, oldest first, each once.
    std::vector<int> Due(int party_level);
    int Dropped() const { return dropped_; }
    int Queued() const { return queued_; }

private:
    int queued_ = 1;
    bool seen_ = false;
    int dropped_ = 0;
};

// Design 4.4 Shield: while my pick screen is open my Link takes 0 of an enemy's hit; a player's hit (PvP) and a heal
// pass as they are.
constexpr std::int32_t ShieldTakes(std::int32_t sum, bool open, bool our_link, bool by_enemy) {
    return open && our_link && by_enemy && sum > 0 ? 0 : sum;
}

}  // namespace CoopRogueLevel
