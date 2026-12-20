// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P2b (design-rogue-arsenal appendix A4): chu_stampede, fairy_fountain, embrace.
// The rows are in coop_rogue_arsenal.h (coop_rogue_combos.h). None of them has parts:
// - chu_stampede: its row is its one part, 5 Bombchus toward the nearest enemies every 4 s (the Runner's toward_foe
//   aim spreads them sideways: the fan).
// - fairy_fountain: a Link-side row (coop_rogue_effects_link.cpp): 1 quarter heart every 4 s, a 0.5 s ward with every
//   heal.
// - embrace: a Link-side row; its rule is Embrace (coop_rogue_combos.cpp), the Life step's half in
//   coop_rogue_effects_link_game.cpp. CHOICE: the Heart Vessel's hearts it replaces stay (amount 6, Heart Vessel L5),
//   so the fusion never takes hearts away.
#include "coop_rogue_combos.h"

namespace CoopRogueCombos {

std::span<const Part> PartsB(std::string_view /*id*/) {
    return {};
}

}  // namespace CoopRogueCombos
