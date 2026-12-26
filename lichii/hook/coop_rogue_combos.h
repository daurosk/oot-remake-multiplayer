// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), phase P2 (design-rogue-arsenal "Phase P2", appendix A4 combos; A3 magnet and
// swiftness): the combos' own rules. A combo is a row of the ONE table (coop_rogue_arsenal.h, kind combo, one level)
// performed with the same four blocks; nothing here is a new block.
// - Parts: a make combo may make more than one of the game's actors a fire, each with its own aim and delay
//   (mountain_roar: a tremor then a ring of blasts). Its parts are listed in coop_rogue_combos_a/b/c.cpp (by phase);
//   a make combo with no parts is its own one part. Orders turns a fire into the director's create orders (the
//   Runner's CoopRogueEffects::Orders per part), at most `most` actors (LiveCap), the parts in their order.
// - Ready: appendix A4 "both partners at max level -> the next level-up offers the fusion" (the levelup roll's rule,
//   coop_rogue_level.cpp Weight, through the levels-only form).
// - Frozen (P2c shatter): an enemy is frozen while one of its action slots holds the game's InterruptFrozen verb, or
//   the game's Frozen condition is on it (P3: what our own freezes start, and a copy wears). Stunned (P3 thunderclap):
//   the stun condition is on it, or its model shows the game's blue stun look (a copy wears its owner's).
// - Embrace (P2b): once per wave a killing blow leaves our Link at kEmbraceQuarters.
// - IronDrops (P2c): iron_hide drops every nth enemy hit on our Link.
// - Pull / Stride (P2c, N5 GUESS): what magnet and swiftness put where; whether the game keeps it is logged.
// No emulator code: tests/lichii/rogue_combos_test.cpp.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "coop_cond_proofs.h"
#include "coop_rogue_arsenal.h"
#include "coop_rogue_effects.h"

namespace CoopRogueCombos {

using Row = CoopRogueArsenal::Row;
using Aim = CoopRogueArsenal::Aim;
using Vec3 = CoopRogueEffects::Vec3;

struct Part {
    std::string_view thing{};       // the game's actor
    Aim aim = Aim::at_link;
    std::uint32_t count = 1;
    std::uint32_t delay_ms = 0;     // after the fire
    std::uint32_t stagger_ms = 0;   // the k-th of this part k * this later
    std::uint32_t lift_dm = 0;
    bool set_off = false;           // life 0 on its first live frame (the game's own explosion)
};

// Each phase's file (empty: not one of its combos).
std::span<const Part> PartsA(std::string_view id);
std::span<const Part> PartsB(std::string_view id);
std::span<const Part> PartsC(std::string_view id);
// Any phase's (empty: the row is its own one part).
std::span<const Part> Parts(std::string_view id);
// Every part's count (the row's own count when it has none).
std::uint32_t Count(const Row& row);

struct PartOrder {
    CoopRogueEffects::MakeOrder order;
    std::string_view thing{};
    bool set_off = false;
    bool fuse = false;  // design-trial-cool-abilities-0152 P1: a chu the Runner's fuse sets off (CoopRogueEffects::ChuFuse)
};
// A fire of `row` (a make row, combo or not) as create orders. `most`: the fire's count (the Runner's: the row's count
// with Kokiri Bloom, cut to the room under LiveCap): a row without parts makes that many; parts make theirs, cut to it.
// design-trial-cool-abilities-0152 P1: each part (or the row) goes through its carrier (CoopRogueArsenal::Carrier /
// CarrierOf): a carried thing at the foes is made in front of each enemy of its area (one each, at most its count x
// kAreaFoesPerActor; with a stagger its count is rings, on the nearest kAreaFoesPerActor each), a condition-only carrier
// makes nothing.
std::vector<PartOrder> Orders(const Row& row, const Vec3& link, std::optional<float> facing_yaw,
                              const std::vector<Vec3>& foes, std::uint32_t most, int level = 1);
// P1: the conditions a fire of `row` at `level` starts on the enemies round its centre: one per condition type (its
// parts' carriers merged: the widest reach, the most enemies). `of_pct`: the scale of the owned effect rows of `row`
// (CoopRogueItems::OfPct), on a condition-only carrier's power.
struct Area {
    int cond = -1;
    std::uint32_t radius_dm = 0;
    std::uint32_t most = 0;
};
std::vector<Area> Areas(const Row& row, int level, std::uint32_t of_pct = 100);

// Appendix A4: the combo may be offered (`level_a` / `level_b`: the levels I own of its partners).
bool Ready(const Row& combo, int level_a, int level_b);
// The same rule on levels alone (`max_a` / `max_b`: the partners' max levels), for the levelup roll's own view rows.
constexpr bool Ready(int level_a, int max_a, int level_b, int max_b) {
    return max_a >= 1 && max_b >= 1 && level_a >= max_a && level_b >= max_b;
}

// P2c shatter: the game's ActionVerb InterruptFrozen (enum order, coop_enemy_forms_game.h kInterruptVerbs' note: 148),
// the reaction an enemy plays while it is frozen (an Ice Arrow's hit). `verbs`: its action slots' verbs this frame
// (BSA +0x54, CoopBossNative::addr::ActionVerbAt). The slot that holds it (-1: not frozen).
inline constexpr std::int32_t kInterruptFrozen = 148;
constexpr int FrozenSlot(std::span<const std::int32_t> verbs) {
    for (std::size_t i = 0; i < verbs.size(); ++i) {
        if (verbs[i] == kInterruptFrozen) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// design-trial-cool-abilities-0152 P3: 'active' is its Condition component's word (CoopStatus::Condition::active; 0:
// none), 'stun_look' its model's stun ratio (CoopColors::Stun::ratio; 0: none).
constexpr bool Frozen(std::span<const std::int32_t> verbs, std::uint32_t active) {
    return FrozenSlot(verbs) >= 0 || (active & 1u << CoopCondProofs::kFrozen) != 0;
}
constexpr bool Stunned(std::uint32_t active, float stun_look) {
    return (active & 1u << CoopCondProofs::kStun) != 0 || stun_look > 0.0f;
}

// P2b embrace: a hit that takes `took` from our Link's `life` (quarters) and would leave none leaves him at
// kEmbraceQuarters (at or below that: the hit is dropped; the ward and the fill follow, coop_rogue_effects_link.cpp).
inline constexpr std::int32_t kEmbraceQuarters = 12;  // appendix A4: 3 hearts
struct Saved {
    std::int32_t took = 0;
    bool saved = false;
};
Saved Embrace(std::int32_t life, std::int32_t took);

// P2c iron_hide: whether the `n`-th (1-based) enemy hit on our Link is dropped.
bool IronDrops(std::uint64_t n, std::uint32_t every);
inline constexpr std::string_view kIronKey = "Coop_Power_Block";    // the pack's shield spark (design-trial-powers-0152)
inline constexpr std::string_view kIronSound = "Guard_Player";

// P2c magnet (N5 GUESS): a drop at `drop` within `reach_m` of Link (and further than kMagnetNearM) is put
// `step_m` nearer him; none: left where it is.
inline constexpr float kMagnetNearM = 0.3f;    // CHOICE: under Link's feet the game's own pickup takes it
inline constexpr float kMagnetStepM = 0.15f;   // CHOICE: 4.5 m/s at 30 frames a second
std::optional<Vec3> Pull(const Vec3& drop, const Vec3& link, float reach_m, float step_m = kMagnetStepM);
// P2c swiftness (N5 GUESS): the extra to put on Link's place after his own move `before` -> `now` this frame, at
// `pct` (105 = 5 % more). Only along the ground (x, z), only for a move of kStrideLeastM .. kStrideMostM a frame
// (standing, a warp or a load is left alone).
inline constexpr float kStrideLeastM = 0.005f;
inline constexpr float kStrideMostM = 0.6f;
Vec3 Stride(const Vec3& before, const Vec3& now, std::uint32_t pct);

}  // namespace CoopRogueCombos
