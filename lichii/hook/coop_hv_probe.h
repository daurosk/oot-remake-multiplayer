// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains step 0 (docs/heroes-villains.md "MVP" 0): the probe run, one game, solo, behind
// LICHII_COOP_HV_PROBE ("1": a release puts the enemy back; "kill": a release kills it as a form death would). Off
// (unset or "0"): nothing here runs. It settles U1 to U5 and U7 with log lines ("coop: hv probe: ..."):
// - our Link runs into a live enemy of a form kind (CoopHeroesVillains::Touching, held 0.2 s): its brain verb is read
//   (BSA +0x28) and set to EventAIAndHidden (62) through the game's own setter (U1, U2: it hides, asks no move, hits
//   nothing), then its form is started at our Link's place as the forms button would (U3, kill gate skipped);
// - while the form is on: every 2 s the enemy's brain verb, place, life, presence and distance from the form (U5);
//   the hidden enemy is carried to the form's place whenever they are apart (no leash, U10);
// - the form ends (the forms button, any of its leave rules) or dies: the enemy is put at the form's place (the
//   game's physics-aware setter) and its old brain verb set again (U1's resume); on a death, or any end with
//   "kill", it is then hit for its whole life through the game's hit path (U4; in a room that waits on it, U7).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace CoopHvProbe {

// One live enemy of our game's objects walk (present thread).
struct Seen {
    std::uint64_t actor = 0;
    std::string name;            // its actor name (Enemy_...)
    std::array<float, 3> at{};   // its place
    std::int32_t life = 0;       // its Life now
};

// LICHII_COOP_HV_PROBE is on (read once).
bool On() noexcept;
// The objects walk (present thread), each walk while On: the game's main base, the living enemies and our Link's
// place (none: not read).
void NoteEnemies(std::uint64_t main, std::vector<Seen> enemies, const std::array<float, 3>* link);

}  // namespace CoopHvProbe
