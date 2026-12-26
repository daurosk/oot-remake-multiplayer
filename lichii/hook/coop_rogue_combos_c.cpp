// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P2c (design-rogue-arsenal appendix A3 / A4): goddess_wrath, iron_hide, shatter; the upgrades magnet
// and swiftness (N5 GUESS).
// The rows are in coop_rogue_arsenal.h (coop_rogue_combos.h). None of these has parts:
// - goddess_wrath: its row is its one part, Din's dome on Link every 1.5 s while its own ward is up (Row::on_ward;
//   the ward every 12 s for 3 s with the ward's cast look and FaroreTrigger, DinTrigger with each dome).
// - iron_hide: a scale row: our hits on an enemy at 230 %, an enemy's on our Link at 40 %, every 10th dropped
//   (IronDrops) with the pack's shield spark and the shield's sound (kIronKey, kIronSound).
// - shatter: its row is its one part, megaton_tremor L5's tremor; its made actor's hit on a frozen enemy (Frozen,
//   read each few frames by coop_rogue_effects_game.cpp while shatter or ice_arrow is owned) takes Row::frozen_pct.
//   Its partner ice_arrow is the granted Ice Arrow item (a pick gives it), a scale row: our Link's own hits on a frozen
//   enemy at its pct.
// - magnet / swiftness: Pull / Stride (coop_rogue_combos.cpp), written by coop_rogue_effects_game.cpp, which logs
//   whether the game kept the write: `rogue: magnet (N5 guess): ...`, `rogue: swiftness (N5 guess): ...`.
// design-trial-cool-abilities-0152 P3: avalanche and thunderclap are area rows (their condition on the enemies round Link
// at the fire) whose bombs are parts, one on each of the nearest enemies of the area:
// - avalanche: bomb_bloom L5's 2 bombs; thunderclap: megaton_tremor L5's 2 rings of 3, 0.4 s apart.
// - CHOICE: the first bomb kBlastAfterMs after the condition was asked for, so the blast finds the enemy frozen /
//   stunned (the read is every 0.1 s; an enemy another player's game runs is asked over the wire first).
#include "coop_rogue_combos.h"

namespace CoopRogueCombos {

namespace {

constexpr std::uint32_t kBlastAfterMs = 400;
constexpr std::uint32_t kRingGapMs = 400;  // (megaton_tremor's)
constexpr Part kAvalanche[]{{.thing = "Item_Bomb", .count = 2, .delay_ms = kBlastAfterMs, .set_off = true}};
constexpr Part kThunderclap[]{
    {.thing = "Item_Bomb", .count = 3, .delay_ms = kBlastAfterMs, .set_off = true},
    {.thing = "Item_Bomb", .count = 3, .delay_ms = kBlastAfterMs + kRingGapMs, .set_off = true}};

}  // namespace

std::span<const Part> PartsC(std::string_view id) {
    if (id == "avalanche") {
        return kAvalanche;
    }
    if (id == "thunderclap") {
        return kThunderclap;
    }
    return {};
}

}  // namespace CoopRogueCombos
