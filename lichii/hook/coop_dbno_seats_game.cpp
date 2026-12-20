// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out for split-screen seats, the hook's side (coop_dbno_seats.h has the rules;
// reports/design-trial-seats-0145.md phase S1). In a run, each seat in play has its Seat, keyed by its Player's Life
// component, which the game's own Life step (Hookshot patch 0007) asks through CoopDbno::LifeStep; the frame
// (coop_dbno_game.cpp Frame, with its one wave start) reads each seat's life and place and steps it. No run, no seat:
// no Seat, and the Life step's test is player 1's alone.

#include "coop_dbno_game.h"
#include "coop_dbno_seats.h"

#include <array>
#include <atomic>
#include <string>

#include "common/logging.h"
#include "coop_boss_native.h"
#include "coop_dbno_body.h"
#include "coop_local_game.h"
#include "coop_local_net.h"
#include "coop_puppet.h"
#include "coop_runtime.h"

namespace CoopDbno {
namespace {

struct SeatsGlue {
    std::array<Seat, kMostSeats> seats;
    // The game's threads: each live Seat's Life component (0 while its life cannot be read) and BSA.
    std::array<std::atomic<std::uint64_t>, kMostSeats> life{};
    std::array<std::atomic<std::uint64_t>, kMostSeats> bsa{};
    std::array<std::atomic<std::int32_t>, kMostSeats> life_now{};    // the last life read (the PreDie line)
    std::array<std::atomic<bool>, kMostSeats> predie_said{};         // once a fall
    std::atomic<bool> any{false};   // a Seat is live: with none, the one test of the Life step and the verb wrap
    // The frame's own.
    std::array<bool, kMostSeats> on{};
    std::array<State, kMostSeats> said{};
    std::array<std::optional<std::int32_t>, kMostSeats> last_life{};
    std::array<std::uint8_t, kMostSeats> number{};      // each live Seat's RosterNumber (HoldSeat)
    std::array<Reviver, kMostSeats> reviver;             // design S2 (1): each seat's own revive hold
    std::array<bool, kMostSeats> holding_said{};
    bool bodies = false;                                 // the Crawl was given a seat list (named up until let go)
    std::atomic<bool> adult{false};                      // the seats' age, last in a run (their stand-up after it)
};

SeatsGlue& TheSeatsGlue() {
    static SeatsGlue glue;
    return glue;
}

std::size_t Index(int seat) {
    return static_cast<std::size_t>(seat - 1);
}

const char* SeatStateName(State s) {
    switch (s) {
    case State::up:
        return "up";
    case State::downed:
        return "downed";
    case State::spectating:
        return "spectating";
    case State::out:
        return "out";
    }
    return "?";
}

// A seat's Player as the objects walk reads player 1's: [actor+0x270] is its component table (Life +0x2b8, BSA
// +0x188); the life value is the int32 at [Life + kLifeValueEntry] + 8.
struct SeatRead {
    std::uint64_t life_component = 0;
    std::uint64_t bsa = 0;
    std::uint64_t life_value = 0;  // where the int32 life is (+ 8)
    std::uint64_t emitter = 0;     // its PerceptionEmitter (+0x328: design S2, the unseen key)
    std::optional<std::int32_t> life;
    std::optional<Vec3> position;
};

SeatRead ReadSeat(std::uint64_t actor) {
    namespace a = CoopBossNative::addr;
    SeatRead s;
    std::uint64_t table = 0;
    if (actor == 0 || !CoopRuntime::Read(actor + a::kActorComponents, &table, sizeof table) || table == 0) return s;
    if (!CoopRuntime::Read(table + a::kComponentLife, &s.life_component, sizeof s.life_component)) s.life_component = 0;
    if (!CoopRuntime::Read(table + a::kComponentBsa, &s.bsa, sizeof s.bsa)) s.bsa = 0;
    if (!CoopRuntime::Read(table + Body::addr::kComponentEmitter, &s.emitter, sizeof s.emitter)) s.emitter = 0;
    std::int32_t life = 0;
    if (s.life_component != 0 &&
        CoopRuntime::Read(s.life_component + kLifeValueEntry, &s.life_value, sizeof s.life_value) &&
        s.life_value != 0 && CoopRuntime::Read(s.life_value + 8, &life, sizeof life)) {
        s.life = life;
    }
    Vec3 at{};
    if (CoopRuntime::Read(actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) s.position = at;
    return s;
}

void Drop(SeatsGlue& g, int seat, const char* why) {
    const std::size_t i = Index(seat);
    g.life[i].store(0, std::memory_order_release);
    g.bsa[i].store(0, std::memory_order_release);
    g.seats[i].Reset();
    g.reviver[i].Reset();
    g.number[i] = 0;
    g.holding_said[i] = false;
    g.on[i] = false;
    g.last_life[i].reset();
    CoopLocalGame::SetStill(seat, false);
    LOG_INFO(Core, "coop: dbno: local seat {}: guard off ({})", seat, why);
}

}  // namespace

SeatsOut SeatsFrame(const SeatsFrameIn& in) {
    SeatsGlue& g = TheSeatsGlue();
    if (in.run) g.adult.store(in.adult, std::memory_order_relaxed);
    const std::vector<CoopLocalGame::SeatNow> now = CoopLocalGame::Seats();
    SetSeatsInPlay(static_cast<int>(now.size()));
    // A seat keeps its Seat while it is asked for in a run, also through a frame its Player is being made (no life
    // read: the Machine's own "no Link" rule, as player 1's through a load).
    std::array<const CoopLocalGame::SeatNow*, kMostSeats> kept{};
    if (in.run) {
        for (const auto& s : now) {
            if (s.player >= 1 && s.player <= kMostSeats) kept[Index(s.player)] = &s;
        }
    }
    bool any = false;
    for (int k = 1; k <= kMostSeats; k++) {
        if (g.on[Index(k)] && kept[Index(k)] == nullptr) Drop(g, k, in.run ? "it left play" : "no run");
        any = any || kept[Index(k)] != nullptr;
    }
    if (!any) {
        g.any.store(false, std::memory_order_release);
        if (g.bodies) {
            // The run is over (or the seats left play): a seat still in play may still lie with our keys in its living
            // Player's components (shield, unseen, the held pose). It is named up until the Crawl has let all go, then
            // the list ends; a seat that left play is not named (its components went with its Player).
            std::vector<Body::Crawl::SeatBody> up;
            for (const auto& s : now) {
                if (s.player < 1 || s.player > kMostSeats) continue;
                const SeatRead read = ReadSeat(s.actor);
                up.push_back({s.player, 0, s.actor, read.life ? read.life_component : 0, read.emitter,
                              g.adult.load(std::memory_order_relaxed), false});
            }
            Body::TheCrawl().WantSeats(up);
            if (up.empty() || !Body::TheCrawl().SeatsHeld()) {
                Body::TheCrawl().WantSeats({});
                g.bodies = false;
            }
        }
        return {};
    }

    struct Live {
        int seat = 0;
        SeatRead read;
    };
    std::vector<Live> live;
    std::vector<LocalMember> members;
    members.push_back({RosterNumber(in.connected, in.self, 0, std::nullopt), in.first_state, in.first});
    for (int k = 1; k <= kMostSeats; k++) {
        const CoopLocalGame::SeatNow* s = kept[Index(k)];
        if (s == nullptr) continue;
        const std::uint8_t number =
            RosterNumber(in.connected, in.self, k, in.connected ? CoopLocalNet::SeatNumber(k) : std::nullopt);
        live.push_back({k, ReadSeat(s->actor)});
        members.push_back({number, g.seats[Index(k)].Now(), live.back().read.position});
        g.number[Index(k)] = number;
        if (!g.on[Index(k)]) {
            g.seats[Index(k)].Reset();
            g.on[Index(k)] = true;
            g.said[Index(k)] = State::up;
            LOG_INFO(Core, "coop: dbno: local seat {}: guard on (roster number {})", k, number);
        }
    }
    g.any.store(true, std::memory_order_release);

    SeatsOut result;
    std::vector<SeatOut> outs(live.size());
    for (std::size_t m = 0; m < live.size(); m++) {
        const int k = live[m].seat;
        const std::size_t i = Index(k);
        const SeatRead& read = live[m].read;
        LocalMember& self = members[m + 1];
        g.life[i].store(read.life ? read.life_component : 0, std::memory_order_release);
        g.bsa[i].store(read.bsa, std::memory_order_release);

        std::vector<Teammate> team = LocalTeam(members, self.number, in.scene);
        for (const Teammate& r : in.remotes) {   // (a seat of ours in the session's list: its Seat's entry only)
            bool ours = false;
            for (const LocalMember& m : members) ours = ours || m.number == r.number;
            if (!ours) team.push_back(r);
        }
        if (in.tell_again) g.seats[i].TellAgain();   // (S3: a newcomer learns the seat's state)
        SeatIn s;
        s.now_us = in.now_us;
        s.rules = in.rules;
        s.guard_live = in.guard_live;
        s.life = read.life;
        s.max_life = in.max_life;
        s.scene = in.scene;
        s.position = read.position.value_or(Vec3{});
        s.team = team;
        s.run = in.run_now;
        const SeatOut o = outs[m] = g.seats[i].Frame(s);
        // design S3 (3): the seat's DBNO_STATE goes out in its envelope (in a session; an older server drops it and
        // nothing here waits on an answer).
        if (o.out.send) result.wire.emplace_back(k, proto::Message{*o.out.send});
        if (o.lethal) {
            LOG_INFO(Core, "coop: dbno: local seat {}: lethal hit held (life {} -> {}): downed", k,
                     g.last_life[i].value_or(-1), read.life.value_or(-1));
        }
        for (const Event e : o.out.events) {
            if (e == Event::revived) LOG_INFO(Core, "coop: dbno: local seat {}: revived by P{}", k, o.out.by);
        }
        if (o.out.state != g.said[i]) {
            g.said[i] = o.out.state;
            LOG_INFO(Core, "coop: dbno: local seat {} is {}", k, SeatStateName(o.out.state));
        }
        if (o.write && read.life_value != 0) {
            const std::int32_t to = *o.write;
            if (CoopRuntime::Write(read.life_value + 8, &to, sizeof to)) {
                LOG_INFO(Core, "coop: dbno: local seat {}: life {} -> {}: written (the Life step did not take it)", k,
                         read.life.value_or(-1), to);
            }
        }
        self.state = o.out.state;
        if (read.life && *read.life > 0) g.predie_said[i].store(false, std::memory_order_relaxed);
        g.life_now[i].store(read.life.value_or(-1), std::memory_order_relaxed);
        g.last_life[i] = read.life;
    }

    // design S2 (1) + (2): a seat up beside a downed player of this PC holds B on its own controller (the game's held
    // word, no pad hook): a hold on a seat goes into that Seat's Machine, on player 1 into player 1's (first_holds),
    // never a message. Then its body (S2 (3)) and what player 1's screen names.
    std::vector<Body::Crawl::SeatBody> bodies;
    for (std::size_t m = 0; m < live.size(); m++) {
        const int k = live[m].seat;
        const std::size_t i = Index(k);
        const SeatRead& read = live[m].read;
        const std::uint8_t number = members[m + 1].number;
        const State state = outs[m].out.state;
        const bool able = in.run && state == State::up && read.life.has_value() && read.position.has_value();
        const bool button = (CoopLocalGame::HeldButtons(k) & pad::revive) != 0;
        // design S3 (3): and the session's downed players in reach (another PC's), by the wire.
        std::vector<Fallen> fallen = LocalFallen(members, number, in.scene);
        for (const Fallen& f : in.remote_fallen) {
            if (SeatHoldTo(f.number, members) == HoldTo::wire) fallen.push_back(f);
        }
        const Reviver::Out rev =
            g.reviver[i].Frame(in.now_us, able, button, read.position.value_or(Vec3{}), in.scene, fallen);
        if (rev.send) {
            switch (SeatHoldTo(rev.send->target, members)) {
            case HoldTo::first:
                result.first_holds.emplace_back(number, rev.send->holding);
                break;
            case HoldTo::seat:
                HoldSeat(rev.send->target, number, rev.send->holding, in.now_us);
                break;
            case HoldTo::wire:   // (a DBNO_REVIVE in the seat's envelope; the downed game counts it)
                result.wire.emplace_back(k, proto::Message{*rev.send});
                break;
            }
        }
        if (rev.holding != g.holding_said[i]) {
            g.holding_said[i] = rev.holding;
            LOG_INFO(Core, "coop: dbno: local seat {}: {} (B on its own controller; reach: P{})", k,
                     rev.holding ? "holds the revive" : "let go of the revive", rev.target);
        }
        // Not up, or holding B: nothing of its pad reaches its Link (the Player's input-off check, wrap 18), so B is
        // the revive's alone and it stays beside the one it revives.
        CoopLocalGame::SetStill(k, state != State::up || rev.holding);
        bodies.push_back({k, number, kept[i]->actor, read.life ? read.life_component : 0, read.emitter, in.adult,
                          state != State::up});
        const auto& now_seat = *kept[i];
        result.seats.push_back(
            {number, now_seat.name, state, outs[m].out.reviver, outs[m].out.progress, outs[m].out.left_us});
    }
    Body::TheCrawl().WantSeats(bodies);
    g.bodies = true;
    result.team = LocalTeam(members, members.front().number, in.scene);
    return result;
}

bool HoldSeat(std::uint8_t number, std::uint8_t from, bool holding, std::uint64_t now_us) {
    SeatsGlue& g = TheSeatsGlue();
    if (number == 0 || !g.any.load(std::memory_order_acquire)) return false;
    for (std::size_t i = 0; i < g.number.size(); i++) {
        if (g.on[i] && g.number[i] == number) {
            g.seats[i].Hold(from, holding, now_us);
            return true;
        }
    }
    return false;
}

bool GuardedComponent(std::uint64_t component) {
    if (component == 0) return false;
    if (component == OurLifeComponent()) return true;
    SeatsGlue& g = TheSeatsGlue();
    if (!g.any.load(std::memory_order_acquire)) return false;
    for (const auto& life : g.life) {
        if (life.load(std::memory_order_acquire) == component) return true;
    }
    return false;
}

std::int32_t SeatLifeStep(std::uint64_t component, std::int32_t life, std::int32_t sum) {
    SeatsGlue& g = TheSeatsGlue();
    if (component == 0 || !g.any.load(std::memory_order_acquire)) return sum;
    for (std::size_t i = 0; i < g.life.size(); i++) {
        if (g.life[i].load(std::memory_order_acquire) == component) return g.seats[i].LifeStep(life, sum);
    }
    return sum;
}

int SeatOfBsa(std::uint64_t bsa) {
    SeatsGlue& g = TheSeatsGlue();
    if (bsa == 0 || !g.any.load(std::memory_order_acquire)) return 0;
    for (std::size_t i = 0; i < g.bsa.size(); i++) {
        if (g.bsa[i].load(std::memory_order_acquire) == bsa) return static_cast<int>(i) + 1;
    }
    return 0;
}

void NoteSeatPreDie(int seat) {
    if (seat < 1 || seat > kMostSeats) return;
    SeatsGlue& g = TheSeatsGlue();
    if (g.predie_said[Index(seat)].exchange(true, std::memory_order_relaxed)) return;
    LOG_INFO(Core, "coop: dbno: local seat {}: PreDie (life {}): the game's Game Over asked", seat,
             g.life_now[Index(seat)].load(std::memory_order_relaxed));
}

}  // namespace CoopDbno
