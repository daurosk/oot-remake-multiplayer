// SPDX-License-Identifier: GPL-3.0-or-later
//
// PvP: a Deku Nut's stun of our Link, the game side (design-pvp-nut-stun phase 1; the rules: coop_pvp_stun.h).
// Our Link is asked the game's own Paralyze verb through the game's request function (main+0xc08f0) from the calc
// thread's caller (Next, CoopCallerOrders::kPvpStun), held there by Skip at the action verb wrap, and asked Wait at
// the end, as the downed crawl does (coop_dbno_body.h).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "coop_boss_native.h"
#include "coop_puppet.h"
#include "coop_pvp_stun.h"

namespace CoopPvpStunGame {

// Path B (the PvP glue, any thread): a nut's stun of our Link from P`attacker`'s strike `seq`; `form`: our enemy form
// is on (phase 2: the form's input door is shut instead, nothing asked of the hidden Link). False: refused (one runs,
// or the stun mercy): the strike is answered `invincible`.
// `after_hit` (phase 4): a boomerang's stun after its hit (its flinch passes once within kPvpHitWaitMs).
// fix-owner8-form-attacks: `reaction`, the Player state the round holds (coop_pvp_stun.h RuleOf: a Foe copy's scream,
// ice or fire hit; Paralyze for the PvP strikes as before).
bool Start(std::uint8_t attacker, std::uint32_t seq, bool form = false, bool after_hit = false,
           CoopPvpStun::Reaction reaction = CoopPvpStun::Reaction::paralyze);
// Whether a new stun would be refused now (one runs, or the stun mercy).
bool Refuses();
bool On();
// Phase 2 (any thread, lock-free: the pad hook): a form round is on, the form gets no input.
bool FormHeld();
// Phase 2 (the PvP glue): a damaging strike hit our form (its flinch): a form round ends. False: none was on.
bool Struck();
// Phase 3 (the PvP glue, PVP_RESULT about player `player`, not us): `on` starts the stun look on our copy of them for
// kStunMs (a nut's stun taken), off ends it (a damaging hit landed on them). The look itself is written by Next on
// the calc thread (CoopColors::PlayerStuns: our own Link while our Link round is on, the copies for their time).
// `on_pose` (F1, a boomerang): shown only while our copy of them plays the paralysis pose.
void CopyLook(std::uint8_t player, bool on, bool on_pose = false);

// The PvP glue, once a frame: ends the round on PvP off, a scene change, our Link down, our form on (a Link round;
// a form round whose form went off goes on as a Link round), our Link lifted by another player (`carried`, gate S1: the carry owns him, no Wait); `anim` (our
// Link's main AS, when read) for the "0.5 s in" log line (N1). Logs the round's end.
void Frame(bool pvp_on, const std::optional<std::string>& scene, bool downed, bool form_on, bool carried,
           std::optional<std::string_view> anim);

// The action verb wrap (a game thread): one of the game's own requests on `bsa`. True: skip it (answer taken). Our
// Link's only (`our_link`: CoopDbno::Body::Crawl::IsOurs(bsa)); never our own call. Our Link's own asking node and slot
// are the crawl's (Crawl::LinkAsk): none is kept here.
bool Skip(std::uint64_t bsa, const CoopBossNative::Request& request, bool own, bool our_link);

// The calc thread's caller (CoopSvc::AddCaller, CoopCallerOrders::kPvpStun).
std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                     std::uint64_t now_ms, std::uint64_t main_base);

}  // namespace CoopPvpStunGame
