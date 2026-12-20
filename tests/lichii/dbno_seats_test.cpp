// Tests for down but not out's split-screen seats (lichii/hook/coop_dbno_seats.h; design-trial-seats-0145 S1).
#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_dbno.h"
#include "coop_dbno_seats.h"

namespace proto = coop::protocol;
using CoopDbno::Event;
using CoopDbno::Fallen;
using CoopDbno::Guard;
using CoopDbno::Input;
using CoopDbno::LocalMember;
using CoopDbno::Machine;
using CoopDbno::Output;
using CoopDbno::Rules;
using CoopDbno::Seat;
using CoopDbno::SeatIn;
using CoopDbno::SeatOut;
using CoopDbno::State;
using CoopDbno::Teammate;
using CoopDbno::Vec3;

namespace {

constexpr std::uint64_t kS = 1'000'000;
constexpr std::uint64_t kFrame = 50'000;

// One PC with player 1 (roster 1) and seat 1 (roster 2), no session, in a run. The Life step is played by hand:
// whatever the Seat asks of it is what the game's step does to the life.
struct Pc {
    Seat seat;
    Machine first;
    std::uint64_t now = 10 * kS;
    Rules rules = CoopDbno::RunRules(Rules{}, true);
    std::int32_t seat_life = 12;
    std::int32_t first_life = 12;
    State first_state = State::up;
    std::optional<std::string> scene = "arena";
    Input::Run run{true, false, false};
    bool third = false;   // S2: seat 2 (roster 3) up beside them

    std::vector<LocalMember> Members() const {
        std::vector<LocalMember> members;
        members.push_back(LocalMember{1, first_state, Vec3{0, 0, 0}});
        members.push_back(LocalMember{2, seat.Now(), Vec3{1, 0, 0}});
        if (third) members.push_back(LocalMember{3, State::up, Vec3{1, 0, 0.5f}});
        return members;
    }
    // The game's Life step on the seat: `sum` asked, the Seat's answer taken.
    void Hit(std::int32_t sum) { seat_life -= seat.LifeStep(seat_life, sum); }
    SeatOut SeatStep() {
        now += kFrame;
        const auto members = Members();
        const std::vector<Teammate> team = CoopDbno::LocalTeam(members, 2, scene);
        SeatIn in;
        in.now_us = now;
        in.rules = rules;
        in.guard_live = true;
        in.life = seat_life;
        in.max_life = 40;
        in.scene = scene;
        in.position = Vec3{1, 0, 0};
        in.team = team;
        in.run = run;
        SeatOut out = seat.Frame(in);
        if (out.write) seat_life = *out.write;
        Hit(0);   // (the step each frame: a lowering or a raise asked is taken here)
        return out;
    }
    Output FirstStep(bool lethal = false) {
        const auto members = Members();
        const std::vector<Teammate> team = CoopDbno::LocalTeam(members, 1, scene);
        Input in;
        in.now_us = now;
        in.rules = rules;
        in.connected = true;   // (a teammate on this PC: design S1 (4))
        in.guard_live = true;
        in.lethal = lethal;
        in.life = first_life;
        in.max_life = 40;
        in.scene = scene;
        in.team = team;
        in.run = run;
        const Output out = first.Frame(in);
        first_state = out.state;
        return out;
    }
    // Both, one frame; the wave start and revive-all are one frame's.
    void Frame(bool first_lethal = false) {
        SeatStep();
        FirstStep(first_lethal);
        run.wave_start = false;
    }
};

}  // namespace

TEST_CASE("dbno seats: a lethal hit on a seat leaves a quarter heart, downs it and shields it") {
    Pc pc;
    pc.Frame();
    pc.Hit(20);   // (more than its life)
    CHECK(pc.seat_life == CoopDbno::kDownedLife);
    pc.Hit(5);    // (the same frame: shielded at once)
    CHECK(pc.seat_life == CoopDbno::kDownedLife);
    const SeatOut out = pc.SeatStep();
    CHECK(out.lethal);
    CHECK(out.out.state == State::downed);
    CHECK(out.out.guard == Guard::shielded);
    CHECK(pc.seat.Now() == State::downed);
    pc.Hit(5);
    CHECK(pc.seat_life == CoopDbno::kDownedLife);
}

TEST_CASE("dbno seats: player 1 down with a seat up is no all down, both down is player 1's all down after the grace") {
    Pc pc;
    pc.Frame();
    pc.first_life = CoopDbno::kDownedLife;
    pc.Frame(true);
    CHECK(pc.first_state == State::downed);
    Output o;
    for (std::uint64_t t = 0; t < CoopDbno::kWipeGraceUs + kS; t += kFrame) {
        pc.SeatStep();
        o = pc.FirstStep();
    }
    CHECK_FALSE(o.all_down);   // (the seat stands)
    pc.Hit(20);
    bool all_down = false;
    for (std::uint64_t t = 0; t < CoopDbno::kWipeGraceUs + kS && !all_down; t += kFrame) {
        pc.SeatStep();
        all_down = pc.FirstStep().all_down;
    }
    CHECK(pc.seat.Now() == State::downed);
    CHECK(all_down);
}

TEST_CASE("dbno seats: bled out, a seat lies until the wave start, then is up in place with the rules' hearts") {
    Pc pc;
    pc.Frame();
    pc.Hit(20);
    pc.Frame();
    REQUIRE(pc.seat.Now() == State::downed);
    for (std::uint64_t t = 0; t < pc.rules.BleedUs() + kS; t += kFrame) pc.Frame();
    CHECK(pc.seat.Now() == State::spectating);
    for (int i = 0; i < 100; i++) pc.Frame();   // (no quiet rule in a run: it waits for the wave)
    CHECK(pc.seat.Now() == State::spectating);
    CHECK(pc.seat_life == CoopDbno::kDownedLife);
    pc.run.wave_start = true;
    pc.Frame();   // (the move beside player 1: answered done the next frame, no trip)
    pc.Frame();
    CHECK(pc.seat.Now() == State::up);
    CHECK(pc.seat_life == pc.rules.revive_life);
}

TEST_CASE("dbno seats: the run's result raises a downed seat") {
    Pc pc;
    pc.Frame();
    pc.Hit(20);
    pc.Frame();
    REQUIRE(pc.seat.Now() == State::downed);
    pc.run.revive_all = true;
    pc.Frame();
    CHECK(pc.seat.Now() == State::up);
    CHECK(pc.seat_life == pc.rules.revive_life);
}

TEST_CASE("dbno seats: a Seat reset (no run, the seat left) holds nothing back: the game's own sum") {
    Pc pc;
    pc.Frame();
    pc.seat.Reset();
    CHECK(pc.seat.LifeStep(4, 6) == 6);
    CHECK(pc.seat.LifeStep(4, -2) == -2);
    CHECK(pc.seat.Now() == State::up);
}

TEST_CASE("dbno seats: roster numbers") {
    using CoopDbno::RosterNumber;
    CHECK(RosterNumber(false, 0, 0, std::nullopt) == 1);
    CHECK(RosterNumber(false, 0, 1, std::nullopt) == 2);
    CHECK(RosterNumber(false, 7, 3, std::uint8_t{9}) == 4);   // (no session: the session's number is no one's)
    CHECK(RosterNumber(true, 5, 0, std::nullopt) == 5);
    CHECK(RosterNumber(true, 5, 2, std::uint8_t{6}) == 6);
    CHECK(RosterNumber(true, 5, 2, std::nullopt) == proto::kMaxPlayers + 2);
    CHECK(RosterNumber(true, 5, 3, std::nullopt) == CoopDbno::kMostNumber);
}

TEST_CASE("dbno seats: the local team is everyone else of the PC, in our scene, never watched, never out of the run") {
    const std::vector<LocalMember> members{{1, State::up, Vec3{0, 0, 0}}, {2, State::downed, Vec3{1, 0, 0}},
                                           {3, State::up, std::nullopt}};
    const std::vector<Teammate> team = CoopDbno::LocalTeam(members, 2, std::string("arena"));
    REQUIRE(team.size() == 2);
    CHECK(team[0].number == 1);
    CHECK(team[0].in_game);
    CHECK(team[0].scene == std::optional<std::string>("arena"));
    CHECK(team[0].here);   // (S2, P5: the game draws it where it stands)
    CHECK_FALSE(team[0].out_of_run);
    CHECK(CoopDbno::Standing(team[0]));
    CHECK(team[1].number == 3);
    CHECK_FALSE(team[1].in_game);   // (no Link read)
    CHECK_FALSE(team[1].here);
    CHECK(CoopDbno::LocalTeam(members, 1, std::string("arena")).size() == 2);
}

TEST_CASE("dbno seats: the run's party counts this PC's seats, in the arena with player 1") {
    using CoopDbno::PartyCount;
    using CoopDbno::WithSeats;
    CHECK(WithSeats({1, 1}, 0, true) == PartyCount{1, 1});
    CHECK(WithSeats({1, 1}, 2, true) == PartyCount{3, 3});
    CHECK(WithSeats({1, 0}, 2, false) == PartyCount{3, 0});
    CHECK(WithSeats({3, 2}, 1, true) == PartyCount{4, 3});
    CoopDbno::SetSeatsInPlay(2);
    CHECK(CoopDbno::SeatsInPlay() == 2);
    CoopDbno::SetSeatsInPlay(0);
}

// --- design-trial-seats-0145 S2: revive on one PC (holds straight into the Machine) ---

namespace {
// Holds by `from` on the seat each frame for `us`; whether it was revived, and by whom.
std::pair<bool, std::uint8_t> HoldSeatFor(Pc& pc, std::uint64_t us, std::vector<std::uint8_t> from) {
    for (std::uint64_t t = 0; t < us; t += kFrame) {
        for (const std::uint8_t f : from) pc.seat.Hold(f, true, pc.now);
        const SeatOut o = pc.SeatStep();
        pc.FirstStep();
        for (const Event e : o.out.events) {
            if (e == Event::revived) return {true, o.out.by};
        }
    }
    return {false, 0};
}
}  // namespace

TEST_CASE("dbno seats S2: player 1 holding beside a downed seat revives it (by player 1's number), let go starts again") {
    Pc pc;
    pc.Frame();
    pc.Hit(20);
    pc.Frame();
    REQUIRE(pc.seat.Now() == State::downed);
    const std::uint64_t hold = pc.rules.ReviveUs();
    CHECK_FALSE(HoldSeatFor(pc, hold / 2, {1}).first);
    CHECK(pc.SeatStep().out.reviver == 1);
    pc.seat.Hold(1, false, pc.now);
    CHECK(pc.SeatStep().out.reviver == 0);   // (let go: the count is gone)
    CHECK_FALSE(HoldSeatFor(pc, hold / 2 + kFrame, {1}).first);   // (half again is not the whole hold)
    const auto [revived, by] = HoldSeatFor(pc, hold, {1});
    CHECK(revived);
    CHECK(by == 1);
    CHECK(pc.seat.Now() == State::up);
    CHECK(pc.seat_life == pc.rules.revive_life);
}

TEST_CASE("dbno seats S2: a seat's hold on player 1 counts in player 1's Machine (by the seat's number)") {
    Pc pc;
    pc.Frame();
    pc.first_life = CoopDbno::kDownedLife;
    pc.Frame(true);
    REQUIRE(pc.first_state == State::downed);
    bool revived = false;
    std::uint8_t by = 0;
    for (std::uint64_t t = 0; t < pc.rules.ReviveUs() + kS && !revived; t += kFrame) {
        pc.first.Hold(2, true, pc.now);
        pc.SeatStep();
        const Output o = pc.FirstStep();
        for (const Event e : o.events) {
            if (e == Event::revived) revived = true, by = o.by;
        }
    }
    CHECK(revived);
    CHECK(by == 2);
    CHECK(pc.first_state == State::up);
}

TEST_CASE("dbno seats S2: two holders on one seat: whoever began goes on, one reviver") {
    Pc pc;
    pc.third = true;
    pc.Frame();
    pc.Hit(20);
    pc.Frame();
    REQUIRE(pc.seat.Now() == State::downed);
    CHECK_FALSE(HoldSeatFor(pc, 4 * kFrame, {3}).first);
    CHECK(pc.SeatStep().out.reviver == 3);
    const auto [revived, by] = HoldSeatFor(pc, pc.rules.ReviveUs() + kS, {3, 1});
    CHECK(revived);
    CHECK(by == 3);
}

TEST_CASE("dbno seats S2: the fallen a player of this PC may revive: the others downed, read, in our scene") {
    const std::vector<LocalMember> members{{1, State::up, Vec3{0, 0, 0}},
                                           {2, State::downed, Vec3{1, 0, 0}},
                                           {3, State::spectating, Vec3{2, 0, 0}},
                                           {4, State::downed, std::nullopt}};
    const std::vector<Fallen> fallen = CoopDbno::LocalFallen(members, 1, std::string("arena"));
    REQUIRE(fallen.size() == 1);
    CHECK(fallen[0].number == 2);
    CHECK(fallen[0].scene == std::optional<std::string>("arena"));
    CHECK(fallen[0].position == Vec3{1, 0, 0});
    CHECK(CoopDbno::LocalFallen(members, 2, std::string("arena")).empty());   // (never itself)
    CHECK(CoopDbno::LocalFallen(members, 1, std::nullopt).empty());
}

TEST_CASE("dbno seats S3: a DBNO_REVIVE that reached this game counts in the Machine its target names") {
    const std::vector<std::uint8_t> seats{5, 7};
    CHECK(CoopDbno::RouteHold(5, seats) == CoopDbno::HoldFor::seat);
    CHECK(CoopDbno::RouteHold(7, seats) == CoopDbno::HoldFor::seat);
    CHECK(CoopDbno::RouteHold(2, seats) == CoopDbno::HoldFor::first);   // our own number: player 1's, as before S3
    CHECK(CoopDbno::RouteHold(0, seats) == CoopDbno::HoldFor::first);
    CHECK(CoopDbno::RouteHold(5, {}) == CoopDbno::HoldFor::first);      // no seat in the session: every byte as today
}

TEST_CASE("dbno seats S3: a seat's hold goes to player 1, a seat of this PC, or the wire for another PC's player") {
    const std::vector<LocalMember> members{{4, State::up, Vec3{}}, {5, State::up, Vec3{}}, {7, State::downed, Vec3{}}};
    CHECK(CoopDbno::SeatHoldTo(4, members) == CoopDbno::HoldTo::first);
    CHECK(CoopDbno::SeatHoldTo(7, members) == CoopDbno::HoldTo::seat);
    CHECK(CoopDbno::SeatHoldTo(2, members) == CoopDbno::HoldTo::wire);
}

TEST_CASE("dbno seats S3: a downed seat tells its state, and never waits for an answer (an old server drops it)") {
    Pc pc;
    pc.Frame();
    pc.Hit(20);
    bool told = false;
    State s = State::up;
    // Nobody answers the seat's DBNO_STATE (a 0.14.4 server drops the envelope): it bleeds out on its own clock.
    for (std::uint64_t t = 0; t < (pc.rules.bleed_s + 2) * kS; t += kFrame) {
        const SeatOut o = pc.SeatStep();
        told = told || (o.out.send && o.out.send->state == proto::DbnoState::downed);
        s = o.out.state;
        pc.FirstStep();
    }
    CHECK(told);
    CHECK(s == State::spectating);
    pc.run.wave_start = true;   // the next wave start raises it, with no message either
    pc.Frame();
    for (int i = 0; i < 10; i++) pc.Frame();
    CHECK(pc.seat.Now() == State::up);
}
