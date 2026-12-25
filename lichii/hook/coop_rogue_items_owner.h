// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-rogue-item-upgrades-0144 P2: COND in the ENEMY OWNER's game (design 4.1 "COND on an enemy"). A hit one of a
// player's items made on an enemy this game owns is noted here with that item's DamageCause:
//   - another player's hit on its copy: its DAMAGE, whose cause field the hitter's game fills with the item's cause
//     when it owns a cond row covering that item (CoopRogueItemsGame::TakeHitCause; else "unknown", as before);
//   - our own hit on our own enemy in a session (the objects walk's own hit, the same cause).
// The calc thread (CoopRogueItemsGame::Step) takes what is due, reads that player's picks (MOD_DATA coop/rogue; ours:
// our own loadout), rolls their covering cond rows (Conds) and starts the game's own condition on its real enemy
// through CoopStatus' one start request (never while active, kCondCooldownMs per enemy: the Gate). Its look reaches
// every copy through StatusLooks. No new wire message. Solo: the hitter's Step starts it at once (P1a), nothing here.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "coop_rogue_items.h"
#include "coop_rogue_level.h"

namespace CoopRogueItemsOwner {

inline constexpr std::size_t kMaxDue = 32;           // hits waiting for the calc thread (more: the oldest dropped)
inline constexpr std::uint64_t kDueKeepMs = 1500;    // a hit not taken by then is dropped (the calc thread is idle)

struct Due {
    std::uint8_t player = 0;   // the hitter's player number
    std::uint8_t cause = 0;    // the item's DamageCause (1..12)
    std::uint64_t actor = 0;   // our real enemy's actor
    std::uint64_t at_ms = 0;   // steady clock
    bool ours = false;         // our own hit (our loadout, not MOD_DATA)
    // W3 (ours only): a hit of an actor our weapon row 'of' made (Bomb Bloom's frost / flame rows; the table's own
    // text); cause 0. Never on the wire: a made actor's hit sends no cause (no chains, design 4.1).
    std::string_view of{};
    // design-cool-abilities-owner-request-0152: not a hit but another player's area ability on its copy (DAMAGE's area
    // cause): the condition type it asks for (cause 0); -1: a hit.
    std::int8_t area = -1;
};

// Any thread. A cause that is no item's (0, killed, reflected ...) or actor 0 is not noted; 'of' (ours only) names a
// weapon row of the table whose made actor struck (cause 0).
void Note(std::uint8_t player, std::uint8_t cause, std::uint64_t actor, bool ours, std::string_view of = {});
// Any thread: 'player's area ability asks for condition 'type' (0, 1 or 6; any other is not noted) on our enemy 'actor'.
void NoteArea(std::uint8_t player, int type, std::uint64_t actor);
namespace detail {
inline std::atomic<std::size_t> g_due{0};   // the queue's size (written under its lock)
}
// Any thread, one load (the effects' Frame asks it every frame: rca-frost-real-hit-0144 cause 2).
inline bool Pending() { return detail::g_due.load(std::memory_order_acquire) != 0; }
// The calc thread: what is due now (older than kDueKeepMs: dropped).
std::vector<Due> Take(std::uint64_t now_ms);
// The calc thread while no main is known: only the hits older than kDueKeepMs dropped (the rest wait), so a step
// that cannot take them still lets the owner sleep again once they are old.
void Expire(std::uint64_t now_ms);
void Clear();

// rca-frost-real-hit-0144 cause 2 (the sleeping owner): the owner's calc step runs while an item row is armed, a probe
// or dev ask is busy, or a hit is due (a due hit wakes it; nothing armed in the owner's game is the usual case for
// another player's hit). It takes the due hits only once the scene's main is known (a wake's first step may have
// none), so a scene swap or a wake never drops them; kDueKeepMs bounds them. With none left it sleeps again.
constexpr bool StepRuns(bool armed, bool busy, bool due) { return armed || busy || due; }
constexpr bool TakesDue(std::uint64_t main) { return main != 0; }

// ---- pure ----
// The cause a hit of ours sends in its DAMAGE: a shot its own cause, a held sword 1, the hammer 11; a stick or an
// unknown piece none (0: DamageCause has no stick; its rows act on our own enemies only).
std::uint8_t WireCause(const CoopRogueItems::Hit& h, CoopRogueItems::Item item);
// fix-trial-powers-0152: a cond the HITTER's game rolls and starts in a session, since no cause of it goes out: the
// stick's (no DamageCause: Ember Stick and Frostwood Stick did nothing in a session), and an effect row's (Frost Bloom,
// Fire Bloom) on an enemy another player owns ('anothers'; on ours its Due names the row). Another player's enemy is
// asked of its owner as an area's (AskAreaCond), whose AreaCondRow takes these rows.
constexpr bool HitterStarts(CoopRogueItems::Item item, bool anothers) {
    return item == CoopRogueItems::Item::stick || (item == CoopRogueItems::Item::effect && anothers);
}
// Whether 'owned' has a cond row (not on_attacker: P4) covering 'item' held as 'weapon' (an effect hit: of 'of'): only
// then is a cause sent.
bool HasCond(std::span<const CoopRogueItems::Owned> owned, CoopRogueItems::Item item, std::uint32_t weapon,
             std::string_view of = {});
// The item rows a player's picks own: their arsenal rows by id (CoopRogueLevel::ArsenalId; filler, grant and unknown
// ids left out), live rows only, each level clamped to its row.
std::vector<CoopRogueItems::Owned> OwnedOf(const CoopRogueLevel::Picks& picks);
// Every arsenal row a player's picks own (weapons and combos too), live rows only, each level clamped to its row.
std::vector<CoopRogueItems::Owned> AllOwnedOf(const CoopRogueLevel::Picks& picks);
// The first row of 'owned' whose area starts condition 'type' (a weapon's or combo's CoopRogueCombos::Areas, an item
// row's on-hit make through CoopRogueArsenal::CarrierOf, a stick's or an effect row's own condition: HitterStarts);
// nullptr: none, so an area ask of that player is refused.
const CoopRogueArsenal::Row* AreaCondRow(std::span<const CoopRogueItems::Owned> owned, int type);
// The cond rows of 'owned' a hit of 'cause' starts (Plan's roll by 'seed'; 'of' set: a made actor of that weapon row,
// its effect rows); never an on_attacker row (P4).
std::vector<CoopRogueItems::Strike::Cond> Conds(std::span<const CoopRogueItems::Owned> owned, std::uint8_t cause,
                                                std::uint64_t seed, std::string_view of = {});
// rca-frost-real-hit-0144 3: every cond row of 'owned' a hit of 'cause' rolls (Plan's rows and salts), with its chance
// and its roll; Conds is the rolls that came up.
struct CondRoll {
    CoopRogueItems::Strike::Cond cond;
    std::uint32_t chance = 0;
    bool hit = false;
};
std::vector<CondRoll> CondRolls(std::span<const CoopRogueItems::Owned> owned, std::uint8_t cause, std::uint64_t seed,
                                std::string_view of = {});
// What became of one due hit's row on the owner's side (its "owner roll" line): each its own word.
enum class Outcome : std::uint8_t {
    started, miss, not_living, takes_neither, already_on, cooldown, no_component, no_picks, no_row
};
const char* OutcomeWord(Outcome o);

}  // namespace CoopRogueItemsOwner
