// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-boss-door-entry-0142 phase 1 (reports/design-boss-door-entry-0142.md, docs/dungeons-boss.md "Boss doors"):
// a Link brought into a boss fight whose own game has not made the boss (an event-appear boss: CoopBoss::MayMoveIn
// says no) goes in through the boss door by the door's own event, instead of being told to walk in. The move alone
// put him past the one event that makes the boss (row 361); this plays that event:
// - our Link is put kStandM in front of the door (outside, kSideM sideways per player number: StandFor);
// - the door placement's own event (its ShutterEvent, CoopLiveEvents::BossDoors()) is asked of our game through the
//   live-event requester with a starter actor, every kAskEveryUs after the manager refused it, at most kAsks asks;
// - the game's event then walks him in, shuts the door and makes the boss; his late intro is skipped (CoopBossScenes).
// Never taken, the door not found, or taken but no boss made: one log line and today's chat line ("walk in through
// the boss door"), never a move into a room with no boss. Per player: never through the shared played-event path.
// Pure: CoopBossScenes::Director runs an Entry per fight; coop_boss_game.cpp does the move, finds the door actor
// and hands the ask to the requester. Tested in tests/lichii/boss_door_test.cpp.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "coop_boss.h"
#include "coop_live_events.h"

namespace CoopBossDoor {

using Vec = CoopBoss::Vec;

inline constexpr float kStandM = 1.5f;                     // in front of the door, outside
inline constexpr float kSideM = 0.8f;                      // sideways, per player number
inline constexpr std::uint64_t kSettleUs = 300'000;        // after the stand move, before the first ask
inline constexpr std::uint64_t kAskEveryUs = 250'000;      // a refused ask is asked again this much later
inline constexpr unsigned kAsks = 10;                      // at most
inline constexpr std::uint64_t kAnswerUs = 8'000'000;      // no request of it seen this long: timed out
inline constexpr std::uint64_t kInsideUs = 60'000'000;     // taken: the boss made by then (the event's length)
inline constexpr std::uint64_t kFindUs = 3'000'000;        // the door actor unread this long: not found

// The boss door of a room (CoopBoss::Rooms() index) that takes a door entry, or null. Phase 2: every event-appear
// room (not Gohma: placed, never unmade). Jabu-Jabu's door asks the appear setting itself; the other doors ask the
// common walk-through and the room's own asker makes the boss once Link is in. A room switched off (SetRoomsOff,
// LICHII_COOP_BOSS_DOOR_OFF=<scene,...>) keeps the walk-in rule.
const CoopLiveEvents::BossDoor* RowFor(std::uint8_t room);
// Rooms switched off for the door entry, a bit per CoopBoss::Rooms() index (the design's "per room off").
void SetRoomsOff(std::uint8_t mask);
// The bit of a room named by its scene in a comma list ("ForestTemple,ShadowTemple"), unknown names left out.
std::uint8_t RoomsOffOf(std::string_view list);
// The probable parts of a room's door entry not yet seen in a game (the guess rule): "" none. Logged once per entry
// as "coop: boss door guess: ...", naming the line that confirms or overturns it.
std::string_view GuessOf(std::uint8_t room);
// The event the door entry asks: the door placement's ShutterEvent, else its NomralEvent.
std::string_view EventOf(const CoopLiveEvents::BossDoor& row);
// The door actor's name (the placement's actor, docs/dungeons-boss.md "Boss doors"), "" none.
std::string_view ActorName(std::uint8_t room);
// Where our Link stands for the door entry: kStandM before the door on the side away from the room's centre (the
// placement's forward, turned round when it points out of the room: King Dodongo's door, N3), kSideM sideways by
// player number (1 in the middle, 2 right, 3 left, 4 two right, ...).
Vec StandFor(const CoopLiveEvents::BossDoor& row, std::uint8_t number);

enum class Outcome : std::uint8_t { taken, refused, walked_in, timed_out, no_door, not_inside, left, locked };
const char* OutcomeName(Outcome outcome);  // "taken", "refused", "walked in", "timed out", ...

// One door entry (one per fight). Present thread.
class Entry {
public:
    struct In {
        std::uint64_t now_us = 0;
        bool free = false;                   // no event runs in our game
        bool here = false;                   // our Link is in the boss's area, in its room's scene
        std::optional<bool> made;            // our game has the boss (CoopBoss::MayMoveIn's `made`)
        std::optional<bool> door_found;      // the door actor is on the actor list (nothing: not read yet)
        // The door's boss lock open in our game (IsChainLockDoorOpen.<door>: the lock removes itself as its room
        // loads); nothing: no lock, or unread. A lock still on after kFindUs: no door entry (design N4).
        std::optional<bool> unlocked;
        std::optional<bool> answer;          // our game's request of the door event this tick: taken / refused
    };
    struct Out {
        std::optional<Vec> stand;            // put our Link here
        bool ask = false;                    // ask the door event (EventOf) with the starter
        std::optional<Outcome> outcome;      // the ask's end (one line), set once
        bool fallback = false;               // tell the player to walk in (today's chat line)
    };
    bool Started() const { return state_ != State::idle; }
    bool Over() const { return state_ == State::done; }
    unsigned Asks() const { return asks_; }
    // Starts it: `out.stand` is the place for player `number`.
    Out Start(const CoopLiveEvents::BossDoor& row, std::uint8_t number, std::uint64_t now_us);
    Out Step(const In& in);

private:
    enum class State : std::uint8_t { idle, standing, asking, taken, done };
    Out End(Outcome outcome, bool fallback);
    State state_ = State::idle;
    std::uint64_t at_ = 0;        // when the state began
    std::uint64_t asked_at_ = 0;  // the last ask
    unsigned asks_ = 0;
    bool refused_ = false;        // the last ask was refused: ask again after kAskEveryUs
};

} // namespace CoopBossDoor
