// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix-redead-ability-effects-0141 (owner 12-10: "redeads abilities have no red flash nor any effect"): our own ReDead /
// Gibdo form's scream on the REAL enemies of our game.
//
// The form plays the game's own scream (Walk:Paralysis = Redead.action.sleepparalysis.module: AS Shout + the sensor
// attack ExecuteSensorHitSetupAttack, AttackParam entry 0, power 0, element SleepParalysis). That sensor attack has one
// native taker: a real Player (his InterruptSleepParalysis 239, with its own look, sound and mash). In the forming
// player's game there is no such Player in front of the form: our own Link rides it, the other players are puppets
// (their real Links are frozen in THEIR games by the Foe copy, coop_form_copies_game.cpp Scream), and no enemy has a
// SleepParalysis reaction. So the scream played and did nothing (owner 0140-14 log.1 2748-2888: three screams, no
// other player connected, nothing frozen).
//
// Here: 0.5 s after our form's scream is taken (where the Shout arms its sensor, fix-owner5c-u9), every living real
// enemy (Enemy_*) the scream reaches (coop_form_copies.h ScreamReaches: 5.5 m, 45 degrees, one floor; RedeadParam's
// numbers) is asked its own paralysis reaction through the game's request function (main+0xc08f0), as the game asks it
// from a Deku Nut's hit: InterruptParalyze (149) first, InterruptSleepParalysis (239) if the enemy refuses that. The
// enemy's own module plays its stun (pose, look, sound, length).
//
// Round 2 (review-redead-ability-effects-0141):
// - Solo too: the enemies are found by this file's own walk of the game's actor list at the scream's sensor frame
//   (CoopFairy::WalkActors, as the forms find our Link solo), not by the co-op objects' walk, and the caller is
//   registered by the forms' own caller (coop_enemy_forms_game.cpp UseCaller, which runs with no session).
// - The red flash: each enemy that took the stun gets the game's own hit flash, the colour the AI node
//   ExecuteSetAndCountModelDamageColor sets ((1, 0, 0, 1), written the 0x2e1d200 way by CoopColors::Apply), held
//   kFlashMs and then ended with 0 (only while it is still our red: a hit's own flash meanwhile is left to the game).
//   In co-op the enemy's owner sends that colour as its look (row 349), so the others see it too.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_form_copies.h"
#include "coop_puppet.h"

namespace CoopFormScream {

inline constexpr std::int32_t kInterruptParalyze = 149;       // ActionVerb InterruptParalyze (a Deku Nut's stun)
inline constexpr std::int32_t kInterruptSleepParalysis = 239; // ActionVerb InterruptSleepParalysis (the scream's own)
inline constexpr std::uint64_t kArmDelayMs = 500;   // the Shout's sensor frame after the ask (fix-owner5c-u9)
inline constexpr std::size_t kMaxTargets = 8;       // enemies asked per scream
inline constexpr int kMaxBusy = 10;                 // frames an enemy's busy slot is asked again
inline constexpr std::uint64_t kFlashMs = 300;      // the red flash's length on a stunned enemy (guess: a hit's flash)
inline constexpr std::size_t kMaxNameBytes = 48;    // an actor name read for the walk ("Enemy_" + its kind)

// A living real enemy of this file's walk: its actor, its name stamp (the name pointer and its first 8 bytes, checked
// again in the game's frame before the ask: a freed or reused address is never asked) and its place.
struct Foe {
    std::uint64_t actor = 0;
    std::uint64_t name_at = 0;
    std::uint64_t name_word = 0;
    std::array<float, 3> at{};
};

// coop_enemy_forms_game: our own form's scream ask was taken (first ask, not a carry-on). `enemy` the kind's enemy.
void OurScream(std::string_view enemy, const std::array<float, 3>& at, const std::optional<std::array<float, 9>>& rows);

// The scream's reach over `foes` (pure): the actors it reaches, nearest first, at most kMaxTargets.
std::vector<Foe> Reached(const std::array<float, 3>& at, const std::optional<std::array<float, 9>>& rows,
                         const std::vector<Foe>& foes);

// test-owner-fix-revert-proof-0141: Reached's body, moved here unchanged so a unit test holds it; `skip(actor)` is
// the game's part (our own form, another player's Foe copy).
template <class Skip>
std::vector<Foe> ReachedBy(const std::array<float, 3>& at, const std::optional<std::array<float, 9>>& rows,
                           const std::vector<Foe>& foes, Skip&& skip) {
    std::vector<std::pair<float, Foe>> in;
    for (const Foe& f : foes) {
        if (f.actor == 0 || skip(f.actor) ||
            CoopFormCopies::ScreamReaches(at, rows, f.at) != CoopFormCopies::ScreamReach::in) {
            continue;
        }
        const float dx = f.at[0] - at[0], dz = f.at[2] - at[2];
        in.emplace_back(dx * dx + dz * dz, f);
    }
    std::stable_sort(in.begin(), in.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Foe> out;
    for (const auto& p : in) {
        if (out.size() == kMaxTargets) {
            break;
        }
        out.push_back(p.second);
    }
    return out;
}

// The svc-cave caller (CoopCallerOrders::kFormScream, registered by coop_enemy_forms_game.cpp: solo too). Times are this file's own steady clock (now_ms unused).
std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result, std::uint64_t now_ms,
                                     std::uint64_t main_base);

}  // namespace CoopFormScream
