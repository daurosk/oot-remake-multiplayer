// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out for split-screen seats in a Trial of Courage run (reports/design-trial-seats-0145.md, phase S1).
// Pure: no emulator or Hookshot code (coop_dbno_seats_game.cpp is the hook's side).
//
// A seat goes down the way player 1 does, by the game's own Life step: each seat in a run has its own Seat (the
// Machine, LifeGuard, Lowering and Raising player 1 has, keyed by the seat's Life component), so a lethal hit leaves a
// quarter heart and the game never sees a dead Player (no PreDie, no Game Over for the whole screen). The seat's team
// is player 1, the other seats and the session's players; player 1's team gains the seats.
#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "coop_dbno.h"
#include "coop_dbno_body.h"
#include "coop_local_input.h"

namespace CoopDbno {

inline constexpr int kMostSeats = CoopLocalInput::kMostExtra;
static_assert(kMostNumber == proto::kMaxPlayers + kMostSeats, "a seat's own number is past every session number");

// The number a player of this PC goes by in the down rules (Teammate::number), player 1 being seat 0. No session:
// player 1 is 1, seat k is 1 + k. In a session: player 1 is its own number, a seat its session number, and
// CoopLocalGame::LocalNumber(k) (kMaxPlayers + k) until it has one.
constexpr std::uint8_t RosterNumber(bool connected, std::uint8_t self, int seat,
                                    std::optional<std::uint8_t> session_number) {
    if (!connected) return static_cast<std::uint8_t>(1 + seat);
    if (seat == 0) return self;
    return session_number.value_or(static_cast<std::uint8_t>(proto::kMaxPlayers + seat));
}

// One player of this PC as the others of this PC see them.
struct LocalMember {
    std::uint8_t number = 0;       // RosterNumber
    State state = State::up;
    std::optional<Vec3> position;  // its Link's feet; nothing: no Link read this frame
};

// The teammates `self` (a RosterNumber) has on its own PC: every other member, in our scene (one game, one scene),
// in the game while its Link is read, never out of the run. Teammate::here is in_game (design P5, S2): the game draws
// every Link of this PC where it stands (the same scene and room), so its feet are the spectating camera's place.
std::vector<Teammate> LocalTeam(std::span<const LocalMember> members, std::uint8_t self,
                                const std::optional<std::string>& scene);

// design S2 (1): the downed players of this PC that `self` may revive (Reviver's Fallen): every other member down
// (not spectating: a bled-out player waits for the wave) whose Link is read, in our scene.
std::vector<Fallen> LocalFallen(std::span<const LocalMember> members, std::uint8_t self,
                                const std::optional<std::string>& scene);

// What a seat's frame is given (the glue reads it from the seat's own Player and the frame's run).
struct SeatIn {
    std::uint64_t now_us = 0;
    Rules rules;                          // the run's: RunRules(rules, true) (a seat always has player 1)
    bool guard_live = false;              // the game's Life step asks the module (LifeGuard::Live)
    std::optional<std::int32_t> life;     // the seat's Link's life, quarter hearts; nothing: no Link read
    std::optional<std::int32_t> max_life; // the save's hearts (one game, one save)
    std::optional<std::string> scene;
    Vec3 position{};
    std::span<const Teammate> team;       // LocalTeam + the session's players
    Input::Run run;                       // the frame's one wave start / revive-all (never taken twice)
};

struct SeatOut {
    Output out;
    bool lethal = false;                  // the guard held a lethal hit back since the last frame
    std::optional<std::int32_t> write;    // write this life now (the Life step did not take it in time)
};

// One seat's down rules: player 1's classes, one set per seat in play.
class Seat {
public:
    // The frame (calc thread): the Machine with the seat's Input. A seat has no bottled fairy (the shared bottles save
    // player 1 only: design P4), no give-up, no next player, no boss rule, and no trip: a move the Machine asks (the
    // wave start's beside) is answered done the next frame (one sealed room: up in place).
    SeatOut Frame(const SeatIn& in);
    // The seat's Life step (any game thread), as player 1's LifeStep: the guard, then a lowering, then a raise.
    std::int32_t LifeStep(std::int32_t life, std::int32_t sum) noexcept;
    // The state the last frame left (any thread).
    State Now() const noexcept { return state_.load(std::memory_order_acquire); }
    // The seat left play, or the run is over: nothing held, the guard off (the game's own rules again).
    void Reset() noexcept;
    // design S2 (2): a hold by a player of this PC (`from`: its RosterNumber), straight into this Seat's Machine (the
    // calc thread, as the frame): never a message. Counted from the next frame, as a DBNO_REVIVE is.
    void Hold(std::uint8_t from, bool holding, std::uint64_t now_us) { machine_.Hold(from, holding, now_us); }
    // design S3: a newcomer to the session learns the seat's state with its next frame (as player 1's TellAgain).
    void TellAgain() { machine_.TellAgain(); }

private:
    Machine machine_;
    LifeGuard guard_;
    Lowering take_to_;
    Body::Raising raise_;
    bool move_asked_ = false;  // the frame's own
    std::atomic<State> state_{State::up};
};

// design S3 (3): a DBNO_REVIVE that reached this game counts in the Machine its target names: a seat of ours (by its
// session number, CoopLocalNet::SeatNumbers) is that Seat's; any other (our own number, every revive before S3) is
// player 1's.
enum class HoldFor : std::uint8_t { first, seat };
constexpr HoldFor RouteHold(std::uint8_t target, std::span<const std::uint8_t> seat_numbers) {
    for (const std::uint8_t n : seat_numbers) {
        if (n != 0 && n == target) return HoldFor::seat;
    }
    return HoldFor::first;
}
// design S2 (2) + S3 (3): where a seat's own hold goes: player 1 (members.front(): its Machine::Hold), another member of
// this PC (that Seat's Hold), or a player of another PC (DBNO_REVIVE in the seat's envelope).
enum class HoldTo : std::uint8_t { first, seat, wire };
constexpr HoldTo SeatHoldTo(std::uint8_t target, std::span<const LocalMember> members) {
    if (!members.empty() && target == members.front().number) return HoldTo::first;
    for (const LocalMember& m : members) {
        if (m.number == target) return HoldTo::seat;
    }
    return HoldTo::wire;
}

// design S1 (8): this PC's seats are players of the run, in its arena when player 1 is (made beside player 1).
struct PartyCount {
    int players = 1;
    int in_arena = 0;
    bool operator==(const PartyCount&) const = default;
};
// This PC's split-screen seats asked for (the seats' frame sets it each frame; the run's party reads it). Any thread.
void SetSeatsInPlay(int seats);
int SeatsInPlay();
constexpr PartyCount WithSeats(PartyCount p, int seats, bool in_arena) {
    if (seats <= 0) return p;
    return PartyCount{p.players + seats, p.in_arena + (in_arena ? seats : 0)};
}

}  // namespace CoopDbno
