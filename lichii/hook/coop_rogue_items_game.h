// SPDX-License-Identifier: GPL-3.0-or-later
//
// Item upgrades in the game (design-rogue-item-upgrades-0144 P1a; the pure rules are coop_rogue_items.h). The Effect
// Runner's game side (coop_rogue_effects_game.cpp) calls in at three places:
//   - its Life step, after its Judge said the hit is none of the Runner's made actors, on a body that is not our Link:
//     OnHit attributes the hit to one of our items, answers the SCALE rows' sum and hands the strike to the calc thread;
//   - its calc caller (Next, under its lock): Step reads the enemies, our shots (solo) and the pieces our Link holds,
//     turns each strike into MAKE orders (Item_Bomb set off at the hit place, the Runner's own make path: attribution,
//     self-hit drop, LiveCap, the spawn sync's effect bit) and COND starts (CoopStatus' start request, own enemies);
//   - its chat (dev switch): /rogue item <id> [level], /rogue item off, /rogue cond <type>.
// Mode off: nothing is armed, OnHit returns on its first load and the chat refuses without LICHII_COOP_ROGUE_DEV=1.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_items.h"

namespace CoopPuppet {
class Guest;
}

namespace CoopRogueItemsGame {

// Any thread.
bool Armed();   // an item row is owned
bool Busy();    // a dev cond or a condition's proof lines are still to come, or Goron's Might reads IsOurs
// fix-trial-powers-0152: a hit record's attacker is one of our own things: a shot, bomb or cast of ours, or a piece our
// Link holds. Those name their own actor, not our Link (Goron's Might and Ice Arrows raise "your hits").
bool IsOurs(std::uint64_t attacker);
// A pick (the Runner's ArmRow, dev false) or the dev command (dev true: trial rows too). The chat's line.
std::string Arm(std::string_view id, int level, bool dev);
void Disarm();
std::string Show();  // "razor_boomerang 2, bomb_arrows 1" (none: empty)
// design-trial-weapon-looks-0144 Q + P2: the look bits our owned rows give exactly 'item' (CoopWeaponLook: bits 0-1
// the element, bit 2 Edge, bit 3 Powder; 0: no row). A named sword's rows sit on its own item (worn only by that sword).
std::uint8_t LookBits(CoopRogueArsenal::Item item);
// Phase 5: the look bits our effect rows (Item::effect) give what their parent row 'parent' makes (bomb_bloom's
// bombs, chu_pack's bombchus; CoopWeaponLook::MadeKind); 0: none.
std::uint8_t MadeLookBits(std::string_view parent);

// The Life step (any game thread). 'life': the struck body's Life component; 'sum' after Difficulty; 'attacker' the
// record's attacker (0: none); 'word()' reads the record's strength word (Life + 0x2d0), called only when an owned row
// covering the hit is spin_only / finisher_only (design-rogue-weapon-upgrades-0144). The sum after the item's SCALE
// rows (unchanged when the hit is none of our items).
// rca-frost-real-hit-0144: our Link's hit on an enemy (no shot of ours named) reads 'word()' once to tell his arrow,
// seed or nut from his blade, and 'kind()' (the record's kind words at Life + 0x250, kind0 low; may be empty) for the
// boomerang; only while armed.
std::int32_t OnHit(std::uint64_t life, std::int32_t sum, std::uint64_t attacker,
                   const std::function<std::uint32_t()>& word, const std::function<std::uint64_t()>& kind = {});

// design-rogue-weapon-upgrades-0144 W2: the Life step's hit of an actor the Runner made, which its Judge counted as
// an enemy hit of the weapon row 'of' (the fire's row id; an item row's own blast is never one: no chains). The sum
// after the owned effect rows of 'of' (SCALE, after the row's own pct, before Might); their MAKE goes to the calc
// thread keyed by 'attacker' (the made actor: once per bomb), rolled once per bomb (seeded by 'attacker' and its
// 'fire', so every enemy the bomb hits rolls the same).
std::int32_t OnMadeHit(std::uint64_t life, std::int32_t sum, std::uint64_t attacker, std::string_view of,
                       std::uint64_t fire);

// design-rogue-item-upgrades-0144 P4 (U2; any thread, one load): an owned row acts on a hit the game counts 0
// (hookshot, nuts, shield, Nayru's Love). Only then the Life step hook hands its steps to SeeTake.
bool WatchesZero();
// The game's Life step (any game thread), every step of a body while WatchesZero, before anything changes the sum:
// 'life' its Life component, 'sum' the game's own sum, 'print' the Fingerprint of the step's copy of the record it took
// last (Life+0x1b20, CoopHitReplay::ReadTakenCopy), 'replay' that take was a replay of ours. A new take the game counts
// 0 (CoopRogueItems::ZeroTakes) is attributed (AttributeZero: our hook / nut on an enemy, an enemy's strike on our
// Link's shield or Nayru's Love) and handed to the calc thread like OnHit's strikes: the hook and nut rows act on the
// struck enemy, the shield and Nayru rows (on_attacker) on the enemy that struck. 'attacker()' and 'word()' (the
// record's strength word) are read only for such a take.
void SeeTake(std::uint64_t life, std::int32_t sum, std::uint64_t print, bool replay,
             const std::function<std::uint64_t()>& attacker, const std::function<std::uint32_t()>& word);

// /rogue item ... and /rogue cond ... (the effects' OnChat asks first; the dev switch is its check). Nothing: not ours.
std::optional<std::string> OnChat(std::string_view text);

// One actor of a MAKE for the Runner's make path.
struct MakeOrder {
    std::string_view row;    // the item row's id (the table's own text)
    int level = 1;
    std::string_view thing;  // the actor's name (the table's own text)
    bool set_off = false;
    std::array<float, 3> at{};
    std::uint32_t delay_ms = 0;
};
// The calc thread (the Runner's Next, its lock held). 'link': our Link's actor (0: none or held); 'room': the made
// actors LiveCap still allows. The make orders of this frame's strikes.
std::vector<MakeOrder> Step(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::size_t players,
                            std::size_t room, std::uint64_t now_ms);
// design-rogue-item-upgrades-0144 P2 (the objects walk, any thread): what made our hit on the body whose Life
// component is 'life', when a cond row of ours covers it (taken once; both empty: none). 'cause' (an item's
// DamageCause) rides in our DAMAGE to the enemy's owner (whose game rolls our cond rows) or, on an enemy we own, goes to
// CoopRogueItemsOwner::Note; 'of' (W3: a made actor of that weapon row, cause 0) only to our own owner path.
struct HitCause {
    std::uint8_t cause = 0;
    std::string_view of{};   // (the table's own text)
};
HitCause TakeHitCause(std::uint64_t life);

// A scene swap: strikes, cooldowns, spins and the enemy reads forgotten (the owned rows stay).
void Clear();
// design-trial-cool-abilities-0152 P1 (the calc thread: the Runner's fire): the AREA carrier's condition 'type' started
// on 'actors' (the enemies of the fire's area, nearest first) for 'row', as an item row's cond (CondFor, the Gate,
// CoopStatus' start request, its proof lines); in a session an enemy another player owns is asked of its owner's game
// (CoopObjects::AskAreaCond). Returns the starts in our game and the asks.
std::size_t AreaCond(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link,
                     std::span<const std::uint64_t> actors, int type, std::string_view row, std::size_t players,
                     std::uint64_t now_ms);
// design-element-fx-0152 phase 3 (any thread): what our sword held as 'weapon' throws (CoopRogueItems::WaveOf).
std::optional<CoopRogueItems::SwordWave> WaveOf(std::uint32_t weapon);
// design-cool-abilities-owner-request-0152 3 (any thread): our owned effect rows' scale for weapon row 'of' in percent
// (CoopRogueItems::OfPct; 100: none), for the power of an area that makes nothing.
std::uint32_t OfPct(std::string_view of);

}  // namespace CoopRogueItemsGame
