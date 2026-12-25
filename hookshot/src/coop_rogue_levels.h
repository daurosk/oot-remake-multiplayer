// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: real level-ups in a run (reports/design-rogue-levelup.md 4.0-4.4; phase P1). The party's level
// comes from the run (coop_rogue_module.h RunNow: the host's trial_run; solo ours); every level gained owes each player
// one pick of 3 from the ONE table (coop_rogue_level.h Table: the arsenal's live rows + the fillers), rolled by MY game
// for me (seed, my number, level). The pick screen is P0's CoopRoguePick_00 (coop_rogue_pick_ui.h Screen), made for the
// run's lifetime (coop_rogue_screens.h: from my arrival in the arena, unloaded at my run's end).
//  - One pick open at a time, oldest level first (a pick is rolled when it opens, so it sees what I took before);
//    15 s in a session, 30 s solo; at 0 the auto-pick. A joiner owes at most 5 picks (the older are dropped, logged).
//  - The timer stops (nothing opens) while a load, a game menu, the talk window, the forms' swap strip or an event is up.
//  - While my pick is open: the pad is the pick's (OnPad, before the forms'), and my Link takes 0 of an enemy's hit
//    (Shield, at the Life step; PvP hits still land).
//  - A pick arms its row (coop_rogue_effects_game.h ArmPicked); a filler's gift is phase 3's (logged).
//  - My picks go out as MOD_DATA coop/rogue (coop_rogue_level.h PackPicks); a watcher gets a banner notice
//    "<name> took <row> <level>" when another player's value gains a level.
//  - Run end (over, result, leaving, idle): pending picks dropped, the screen closed and unloaded, every row a pick
//    armed disarmed; my MOD_DATA value is cleared when my result card closes (else at idle).
//  - Leave run / a lost link, then Rejoin run (design-trial-midrun-players-0152 phase 4): my picks of that run (and the
//    rerolls left) are kept in this game's memory; the same run id takes them back, armed and given again in the arena,
//    and only later levels are owed (at most 5). Another run id, or the game closed: nothing kept.
//  - P2: the run HUD (coop_rogue_hud.h) lives with the pick screen; the result card (coop_rogue_result.h) is made at
//    my run's over/result once both are unloaded, A closes it (OnPad).
// Mode off (no run): Step, OnPad, Shield and Busy return in their first line; nothing is made, set or held.
// Logs (coop: family): 'rogue: level L xp X/N party P' (Owe, every game; once a level), 'rogue: offers L a,b,c', 'rogue: level L
// pick <id> lv <n> (auto|player)', 'rogue: grant <what> (phase 3)', 'rogue: shield: <n> enemy hits held while choosing
// level L', 'rogue: join: <n> old levels dropped'.
#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

#include "coop_hold_view.h"
#include "coop_native_ui.h"

namespace CoopRogueLevels {

// NativeStep (the game's thread), each frame. True when the screens' heap should be read now (a make or an unload).
bool Step(CoopNativeUi::Game& game, std::uint64_t now_ms, std::string_view build, bool solo);
// The pad chain (before the dev pick's and the forms' OnPad): as it came while no pick of a run is open.
// `raw` / `raw_x`: the read before down but not out (coop_rogue_pick.h Raw): a downed or watching player picks too.
std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms, std::uint64_t raw,
                    std::int32_t raw_x) noexcept;
// owner-trial-pick-while-downed-0152: my pick or my result card is open: its presses are its own, never a give up, next
// player or revive (CoopDbno::OnPad's `page`). The pad's thread; no run: false in its first line.
bool PageOpen() noexcept;
// The result card's screen while it is open, else 0 (what stands behind it is hidden: coop_card_cover.h). The game's thread.
std::uint64_t ResultScreen();
// owner-trial-pick-camera-zoom-0152: what the gameplay view does now (coop_hold_view.h): ours while the party's pause
// has its hold in the game (the last view before it is shown: the hold has no capture over the world as a menu has),
// other while another hold stops a run's world. No run, or no Step for kViewFreshMs: free. Any thread; one load.
CoopHoldView::Mode ViewHold() noexcept;
// The Life step (any thread), after Difficulty's and the Effect Runner's: what our Link takes while my pick is open.
std::int32_t Shield(std::uint64_t life, std::int32_t sum, const std::function<std::uint64_t()>& attacker) noexcept;
// A run's levels are on here (the dev pick trigger stays out meanwhile).
bool Busy() noexcept;

}  // namespace CoopRogueLevels
