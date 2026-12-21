// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), phase P0a (design-rogue-arsenal "Phase P0a"): the Effect Runner in the game.
// Hidden: nothing here runs unless LICHII_COOP_ROGUE_DEV=1 and the chat's /rogue effect <id> [level] armed a row
// (solo too: the chat box takes the command with no session). Mode off: the Runner is never constructed, the Life
// step's hook is one atomic load, /rogue is ordinary chat.
//
// - The make block (design fact 1-2): each fire's actors are asked of the copy director (CoopSpawn::Director::SetRogue,
//   the game's own create, solo too) as the game's own Item_Bomb (Copy::real, never a stand-in), placed by
//   CoopRogueEffects::Places; once made, its act is explode: the director sets its life to 0 (the game's own explosion).
// - Attribution (N3 / N4): the Life step's sum whose record's attacker is one of those bombs: on an enemy it takes the
//   row's percent and is counted for its fire; on our own Link it is dropped (unless PvP is on).
// - P1a (coop_rogue_effects_link_game.h): the Link-side rows (/rogue effect nayrus_ward ..., /rogue wave) through the
//   same caller and Life step hook.
// - Logs (coop: family): 'coop: rogue: effect bomb_bloom fired, hit <n>' (per fire, once its bombs are gone), 'rogue: self hit dropped <a>',
//   'rogue: effect off'; hits near a fire that name another attacker are named once each (the N3 check).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace CoopRogueEffectsGame {

// LICHII_COOP_ROGUE_DEV=1 (read once).
bool DevOn();

// Any thread (the chat box): /rogue with the dev switch on: done here, its answer is the line returned. Nothing:
// not ours (the switch is off, or the text is not /rogue), it goes on as chat.
std::optional<std::string> OnChat(std::string_view text);

// The module frame (present thread), every frame, co-op on or off. main_base 0: no game. `players`: this game's
// party (1 solo). Returns at once while no row is armed and none of our bombs is left.
// `magic_most`: the game data's PlayerStatus.MPMax (P1a's magic rows; read only while Active).
void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu, std::size_t players,
           std::uint64_t now_ms, std::optional<std::int32_t> magic_most = std::nullopt);
// P1 (design-rogue-levelup): a run's pick owns `id` at `level` (no dev switch needed: only a run's pick calls it, and
// a run needs core's own switch). A make row is the Runner's, any other row our Link's (as /rogue effect). The line
// for the log ("rogue: effect bomb_bloom armed, level 2 ...", or why not).
std::string ArmPicked(std::string_view id, int level);
// design-trial-upgrade-aura-0144 P3: a run's pick of a grant row (coop_rogue_level.h kGrant*): one that lights a kind
// (Great Fairy's defence / Heart Container / Great Fairy's magic: CoopRogueAura::KindsOfGrant) joins our Link's upgrade
// looks and wakes the step that keeps them; the others do nothing here (the grant itself is coop_rogue_grants').
void OwnPickedGrant(std::uint8_t id, int level);
// The run's end: everything a pick owned goes.
void DisarmPicked();

// Armed, or something of ours still out (any thread; one load).
bool Active();

// The game's Life step (any thread), after Difficulty's: what the game takes of `sum` on Life component `life`.
// `attacker()` reads the hit record's attacker actor (CoopHitReplay::ResolveLifeAttacker); only called while armed.
// `strength()` reads the record's strength word (u32 at Life + 0x2d0); called only when an owned item row asks it
// (design-rogue-weapon-upgrades-0144: spin_only / finisher_only rows gate SCALE).
// `kind()` (rca-frost-real-hit-0144) reads the record's two kind words (Life + 0x250, kind0 low): the boomerang's hit,
// which names our Link; read only for our Link's armed hit whose strength byte names no shot.
std::int32_t LifeStep(std::uint64_t life, std::int32_t sum, const std::function<std::uint64_t()>& attacker,
                      const std::function<std::uint32_t()>& strength, const std::function<std::uint64_t()>& kind = {});

}  // namespace CoopRogueEffectsGame
