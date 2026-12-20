// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P2c (design-rogue-arsenal appendix A3 / A4): goddess_wrath, iron_hide, shatter; the upgrades magnet
// and swiftness (N5 GUESS).
// The rows are in coop_rogue_arsenal.h (coop_rogue_combos.h). None of them has parts:
// - goddess_wrath: its row is its one part, Din's dome on Link every 1.5 s while its own ward is up (Row::on_ward;
//   the ward every 12 s for 3 s with the NayruTrigger and FaroreTrigger looks, DinTrigger with each dome).
// - iron_hide: a scale row: our hits on an enemy at 230 %, an enemy's on our Link at 40 %, every 10th dropped
//   (IronDrops) with the ChargeAttack_Splash look.
// - shatter: its row is its one part, megaton_tremor L5's tremor; its made actor's hit on a frozen enemy (Frozen,
//   read each few frames by coop_rogue_effects_game.cpp while shatter or ice_arrow is owned) takes Row::frozen_pct.
//   Its partner ice_arrow is the granted Ice Arrow item (a pick gives it), a scale row: our Link's own hits on a frozen
//   enemy at its pct.
// - magnet / swiftness: Pull / Stride (coop_rogue_combos.cpp), written by coop_rogue_effects_game.cpp, which logs
//   whether the game kept the write: `rogue: magnet (N5 guess): ...`, `rogue: swiftness (N5 guess): ...`.
#include "coop_rogue_combos.h"

namespace CoopRogueCombos {

std::span<const Part> PartsC(std::string_view /*id*/) {
    return {};
}

}  // namespace CoopRogueCombos
