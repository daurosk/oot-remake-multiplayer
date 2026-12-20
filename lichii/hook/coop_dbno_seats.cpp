// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out for split-screen seats (coop_dbno_seats.h).

#include "coop_dbno_seats.h"

#include <utility>

namespace CoopDbno {

namespace {
std::atomic<int> g_seats_in_play{0};
}  // namespace

void SetSeatsInPlay(int seats) {
    g_seats_in_play.store(seats, std::memory_order_relaxed);
}

int SeatsInPlay() {
    return g_seats_in_play.load(std::memory_order_relaxed);
}

std::vector<Teammate> LocalTeam(std::span<const LocalMember> members, std::uint8_t self,
                                const std::optional<std::string>& scene) {
    std::vector<Teammate> team;
    for (const LocalMember& m : members) {
        if (m.number == 0 || m.number == self) continue;
        Teammate t;
        t.number = m.number;
        t.state = m.state;
        t.in_game = m.position.has_value() && scene.has_value();
        t.scene = scene;
        t.position = m.position;
        t.here = t.in_game;    // (design P5: the game draws it where it stands)
        t.out_of_run = false;  // (a local player is in the arena with player 1)
        team.push_back(std::move(t));
    }
    return team;
}

std::vector<Fallen> LocalFallen(std::span<const LocalMember> members, std::uint8_t self,
                                const std::optional<std::string>& scene) {
    std::vector<Fallen> fallen;
    for (const LocalMember& m : members) {
        if (m.number == 0 || m.number == self || m.state != State::downed || !m.position || !scene) continue;
        fallen.push_back(Fallen{m.number, scene, *m.position});
    }
    return fallen;
}

SeatOut Seat::Frame(const SeatIn& s) {
    Input in;
    in.now_us = s.now_us;
    in.rules = s.rules;
    in.connected = true;  // (player 1 is always its teammate: the run's rules with a team)
    in.guard_live = s.guard_live;
    SeatOut r;
    r.lethal = in.lethal = guard_.TakeLethal();
    in.life = s.life;
    in.max_life = s.max_life;
    in.scene = s.scene;
    in.position = s.position;
    in.team = s.team;
    in.moved = std::exchange(move_asked_, false) ? Moved::done : Moved::none;
    in.run = s.run;
    r.out = machine_.Frame(in);
    if (r.out.move_beside != 0 || r.out.move_entrance) move_asked_ = true;
    guard_.Set(r.out.guard);
    // Both ways through the game's own Life step, as player 1's (coop_dbno_game.cpp Frame): less as its damage, more
    // (a wave start, the result) as a negative sum, its heal; not taken in time, written.
    if (r.out.write_life) {
        if (in.life && *r.out.write_life < *in.life) {
            raise_.Drop();
            r.write = take_to_.Ask(*r.out.write_life, in.now_us);
        } else if (in.life && in.guard_live) {
            take_to_.Drop();
            raise_.Start(*r.out.write_life, in.now_us);
        } else {
            take_to_.Drop();
            r.write = r.out.write_life;
        }
    } else if (r.out.state == State::up) {
        take_to_.Drop();
    }
    if (const auto late = raise_.Frame(in.life, in.now_us)) r.write = late;
    state_.store(r.out.state, std::memory_order_release);
    return r;
}

std::int32_t Seat::LifeStep(std::int32_t life, std::int32_t sum) noexcept {
    sum = guard_.Step(life, sum);
    sum = Lowered(life, sum, take_to_.Take());
    return Body::Raised(life, sum, raise_.Peek());
}

void Seat::Reset() noexcept {
    guard_.Set(Guard::off);
    guard_.TakeLethal();
    take_to_.Drop();
    raise_.Drop();
    machine_ = Machine{};
    move_asked_ = false;
    state_.store(State::up, std::memory_order_release);
}

}  // namespace CoopDbno
