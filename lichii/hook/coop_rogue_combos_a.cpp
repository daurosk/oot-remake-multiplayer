// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P2a (design-rogue-arsenal appendix A4): mountain_roar, sunburst, ward_breaker, forest_ambush.
// The rows are in coop_rogue_arsenal.h; here the make combos' parts (coop_rogue_combos.h). Every number is a CHOICE.
#include "coop_rogue_combos.h"

#include <array>

namespace CoopRogueCombos {
namespace {

using CoopRogueArsenal::Aim;

// mountain_roar: "a tremor, then 6 blasts walking outward in a ring (0.15 s apart), pct 200". CHOICE: the blasts go
// round the 2 m ring (the Runner's ring aim), one every 150 ms from 150 ms on.
constexpr std::array kMountainRoar{
    Part{.thing = "PlayerShockWave", .aim = Aim::at_link, .count = 1},
    Part{.thing = "Item_Bomb", .aim = Aim::ring, .count = 6, .delay_ms = 150, .stagger_ms = 150, .set_off = true},
};
// sunburst: "the flash first; 0.5 s later the dome, pct 250". CHOICE: the nut is made 1 m over Link's feet (P0b's
// lift) so it lands and flashes there.
constexpr std::array kSunburst{
    Part{.thing = "Item_DekuNut", .aim = Aim::at_link, .count = 1, .lift_dm = 10},
    Part{.thing = "ExpandFireField", .aim = Aim::at_link, .count = 1, .delay_ms = 500},
};
// forest_ambush: "each nut flash is followed by a blast on the same spot". CHOICE: 5 nuts on the ring (nut_burst L5)
// and 5 bombs on the same ring places 700 ms later (a nut made 1 m up lands in about 0.45 s).
constexpr std::array kForestAmbush{
    Part{.thing = "Item_DekuNut", .aim = Aim::ring, .count = 5, .lift_dm = 10},
    Part{.thing = "Item_Bomb", .aim = Aim::ring, .count = 5, .delay_ms = 700, .set_off = true},
};
// ward_breaker has no parts: one tremor (its row) each time the ward takes a hit or goes down (Row::on_ward_hit).

}  // namespace

std::span<const Part> PartsA(std::string_view id) {
    if (id == "mountain_roar") {
        return kMountainRoar;
    }
    if (id == "sunburst") {
        return kSunburst;
    }
    if (id == "forest_ambush") {
        return kForestAmbush;
    }
    return {};
}

}  // namespace CoopRogueCombos

