// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's bad-condition types whose start by our request is PROVEN in game (design-rogue-item-upgrades-0144 U10 /
// U1; ingame-proofs-0144-3 PROOF COND0 / COND1 / COND6 (design-rogue-conditions-0144 proof steps 2 / 1 / 3): `/rogue cond <type>` near an enemy, its
// `rogue: cond type=<t> on <enemy> act1=.. act5=1` line and the burning / freezing / stun look seen). ONE switch
// per type: a PASS turns that type on here (one line), and with it every item row of that condition
// (coop_rogue_arsenal.h CondLive: live, offered by the level-up roll) and, for Burning, its look's sync to the copies
// (coop_status.h kTable; the stun look on copies is StunLooks'). A type not proven stays off: its rows are trial rows (the dev command
// `/rogue item <id>` only, never offered) and its look is not sent. Pure: no includes, no game memory.
#pragma once

namespace CoopCondProofs {

// The game's BadConditionType numbers (design-rogue-conditions-0144 fact 5: 0 Burning, 1 Frozen, 6 LightShock = the
// nut's stun). ElectricShock (2) is not here: only Link's own settings take it (fact 4 / 8), so the storm rows ask for
// the stun.
inline constexpr int kBurning = 0, kFrozen = 1, kStun = 6;

// PROOF COND0 PASS 12-20 03:3x UTC (ingame-proofs-0144-44, exe 4e3f9f06 + module c2bba91d4: the burn look on, its copy
// synced 'why=sync'). PROOF COND2 (ElectricShock 2) FAILED in the same run: "no enemy here takes type 2" in Sacred Forest
// Meadow, Hyrule Field and Gerudo Valley (the game's own ConditionParam refuses it), so no row asks for type 2: the
// storm rows ask for the stun (kStun, COND6 PASS) as before.
inline constexpr bool kBurningLive = true;
inline constexpr bool kFrozenLive = true;          // PROOF COND1 PASS 12-17 11:20 UTC (ingame-proofs-0144-5: Wolfos act5=1 total=240, ice; CONDCOPY PASS)
// PROOF COND6 PASS (design-rogue-stun-burn-0145 S1, read from ingame-proofs-0144 logs): act5=1 on all three tries near
// a Moblin, Stun_St / Stun_Lp / Stun_Ed and the blue glow (shots 2.6 s in, gone at 5.9 s), its timer ran down from 267
// over about 4.5 s; the copy played the stun too. "act1=0" was our probe reading in the start's own call (fixed there).
inline constexpr bool kStunLive = true;

// design-rogue-item-upgrades-0144 U2 (P4): a hit the game counts 0 (the hook's tip, a nut's flash, a strike on the raised
// shield, one Nayru's Love takes) is a new take of the Life step's copy with the game's sum 0
// (CoopRogueItems::ZeroTakes). PROOF ZERO: `rogue: zero take <enemy> by hookshot|nuts` once per hook / nut hit and
// `rogue: zero take on our Link by <enemy> (shield|nayrus_love)` per guarded strike in the owner's log. Until it
// passes, every row on such a hit (blast_hook, storm_hook, frost_hook, thunder_nut, frost_guard, nayrus_rebuke) stays
// a trial row whatever its condition type (coop_rogue_arsenal.h ZeroLive).
inline constexpr bool kZeroTakeLive = false;

// design-trial-cool-abilities-0152 P1 (the AREA carrier, design F2): a bare PlayerShockWave (the hammer's ground wave) or
// ExpandFireField (Din's Fire's dome) made by name has nothing that drives it (no AIInfoRef, no shooter start state).
// While false, every make of one is carried by the area instead (coop_rogue_arsenal.h CarrierOf): the wave as Item_Bomb
// set off at the foes round the fire + the stun, the dome as the burn on them. true puts the bare actor back: only
// after the owner's N1 hand check (the 0.15.2 owner test) passes.
inline constexpr bool kBareShootableLive = false;

// Whether a type's condition rows may be live (offered) and its look synced.
constexpr bool Live(int type) {
    return (type == kBurning && kBurningLive) || (type == kFrozen && kFrozenLive) ||
           (type == kStun && kStunLive);
}

}  // namespace CoopCondProofs
