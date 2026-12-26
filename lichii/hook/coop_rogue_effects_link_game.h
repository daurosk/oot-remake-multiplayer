// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), phase P1a: the Link-side rows (coop_rogue_effects_link.h) in the game. Hidden
// like P0a: only the dev command (LICHII_COOP_ROGUE_DEV=1, /rogue effect <id> [level], /rogue wave) owns rows; mode
// off nothing here is constructed and the Life step's hook stays one atomic load (coop_rogue_effects_game.cpp).
//
// The four blocks of design section 2, each the game's own thing:
// - key (fact 6-7): a look started on our Link's own effect user ([[[link + 0x270] + 0x68] + 0x70]) with the game's
//   search (main+0x43db00) and emit (main+0x440630), as the puppets' looks are; the emit wrap sends it to the other
//   games as LINK_EFFECT (coop_link_sound.h), its end when our handle is killed (main+0x7cc120). Nayru's Ward also
//   runs the game's own spell timer on our Link's Player part (main+0x2e77f90 start, set to the ward's time, main+
//   0x2e78050 stop: coop_link_sound.h fix-owner6-nayru-3), since the NayruLove asset draws its crystal only from the
//   Player code's feed of that timer. A key the user does not have is said once; the row works without its look.
// - scale (fact 8): the Life step's sum, after Difficulty and P0a's own row percent: on our Link, 0 while a ward is up,
//   else an enemy's hit at Hylian Fortitude's percent (carried); on anything else, a hit whose record names our Link
//   (or one of the Runner's made actors) at Goron's Might's percent. With PvP on only an enemy's (Difficulty's marks).
// - vitals (fact 10): our Link's Life component words (now +0x1c10, most +0x1c18, each entry's +8) and his magic record
//   (coop_magic_record.h), written on the calc thread; the HUD gauges asked to show them (coop_life_gauge.h).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "coop_rogue_effects.h"
#include "coop_rogue_effects_link.h"

namespace CoopPuppet {
class Guest;
struct Call;
}  // namespace CoopPuppet

namespace CoopRogueEffectsLinkGame {

using Armed = CoopRogueEffectsLink::Loadout::Armed;

// The chat's thread.
Armed Arm(std::string_view id, int level);
void Disarm();
void Disarm(std::string_view id);  // P2: one row (a combo replaces its partners)
void Wave();
// Any thread (P2 combos): our ward is up now; the hits a ward took so far (the Runner's on_ward / on_ward_hit rows).
bool WardUp();
std::uint64_t WardedHits();
// P1b: a one-shot look on our Link's effect user (a make row's Row::look at its fire); started with the next Step.
void Look(std::string_view key);
// design-trial-powers-0152 P1b: a sound of our Link's sound user, the same way (the others hear it as LINK_SOUND).
void Sound(std::string_view key);
std::string Show();   // the rows owned (empty: none)
// design-trial-upgrade-aura-0144 P3 (4.5 "grant:"): a run's pick of a grant row (coop_rogue_level.h kGrant*) at
// `level`: its kinds (CoopRogueAura::KindsOfGrant) join our Link's upgrade looks until Disarm() (the run's end).
void OwnGrant(std::uint8_t id, int level);
// Any thread.
bool Busy();
CoopRogueEffectsLink::Mods Mods();
// The present thread: the game data's most magic (PlayerStatus.MPMax), none when not read.
void SetMagicMost(std::optional<std::int32_t> most);
// design-trial-six-merge-0153: a source's Bonus on our Link's numbers, from the next Mods().
void SetBonus(CoopRogueEffectsLink::Source source, const CoopRogueEffectsLink::Bonus& bonus);
// design-trial-momentum-0153: our Link wears the stride look (the wisps at his heels) while his Momentum is over 0; the
// others see it as every upgrade look (PLAYER_EQUIP component 20).
void SetMomentumLook(bool on);
// The enemy hits that took life from our Link since the last call (a hit the ward, Farore's Step or Iron Knuckle's Hide
// took is none, nor is another player's in PvP, a fall or our own bomb).
std::uint32_t TakeHits();

// The calc thread, inside the rogue caller: once a frame (Step), then After for each call made.
struct Here {
    std::uint64_t main = 0;  // 0: no game
    std::uint64_t link = 0;  // our Link's actor (0: none now)
    CoopRogueEffects::Hold hold;
    bool rearm = false;      // a scene swap this frame
    std::uint64_t now_ms = 0;
};
std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, const Here& here);
std::optional<CoopPuppet::Call> After(CoopPuppet::Guest& guest, std::uint64_t result);

// Any thread: a row raises our own hits now (Goron's Might, Ice Arrows): the items' walk reads our shots and pieces.
bool RaisesHits();
// The Life step (any thread), after P0a's own judgement: `ours`: the record's attacker is one of the Runner's made
// actors (P0a scaled or dropped it already).
std::int32_t OnOurLink(std::int32_t sum, std::uint64_t attacker, bool ours);
// `frozen`: `life`'s enemy is frozen now (P2c: ice_arrow's percent on our Link's own hits).
std::int32_t OnOther(std::uint64_t life, std::int32_t sum, std::uint64_t attacker, bool ours, bool frozen = false);

}  // namespace CoopRogueEffectsLinkGame
