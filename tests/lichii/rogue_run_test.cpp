// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the run (lichii/hook/coop_rogue_run.h; reports/design-rogue-core.md 4.1, P1a): every transition
// of 4.1 by table, the StartProblem table, trial_run / trial_me round trips + bad bytes, the clock run on from a stale
// value, and trial_run's send rule.
#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "coop_game_clock.h"     // fix-trial-clock-in-hold-0145: the run's clock is the game's (hookshot/src)
#include "coop_rogue_director.h"  // (WaveAt)
#include "coop_rogue_level.h"     // (NeedFor: design-trial-midrun-players-0152 P1)
#include "coop_rogue_records.h"
#include "coop_rogue_run.h"
#include "coop_rogue_waves.h"     // (Budget)

namespace {

using namespace CoopRogue;
using S = RunState;
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint64_t T0 = 1000000;

// A run brought to the state asked, at T0 (the owner's way only).
Run At(S s) {
    Run r;
    if (s == S::idle) return r;
    REQUIRE(r.Start(T0, 7, 99, 0, kFlagSoloPause));
    if (s == S::gather) return r;
    REQUIRE(r.Tick(T0, Party{1, 1}));
    if (s == S::countdown) return r;
    REQUIRE(r.Tick(T0 + kCountdownMs, Party{1, 1}));
    if (s == S::waves) return r;
    if (s == S::leaving) {
        REQUIRE(r.End(T0 + kCountdownMs));
        return r;
    }
    REQUIRE(r.AllDown(T0 + kCountdownMs));
    if (s == S::over) return r;
    REQUIRE(r.Tick(T0 + kCountdownMs + kOverMs, Party{1, 1}));
    return r;   // result
}

}  // namespace

TEST_CASE("rogue run: every call in every state (design 4.1 table)") {
    const std::uint64_t t = T0 + kCountdownMs + kOverMs;   // (no timed step is due from here for any At())
    struct Row {
        S from;
        bool start, alldown, again, back, end, home;
    };
    // from      Start  AllDown Again  Back   End    Home
    const Row rows[] = {
        {S::idle, true, false, false, false, false, false},
        {S::gather, false, false, false, false, true, false},
        {S::countdown, false, false, false, false, true, false},
        {S::waves, false, true, false, false, true, false},
        {S::over, false, false, false, false, true, false},
        {S::result, false, false, true, true, true, false},
        {S::leaving, false, false, false, false, false, true},
    };
    const S after_start = S::gather, after_alldown = S::over, after_again = S::gather, after_back = S::leaving,
            after_end = S::leaving, after_home = S::idle;
    for (const Row& row : rows) {
        CAPTURE(StateName(row.from));
        {
            Run r = At(row.from);
            CHECK(r.Start(t, 8, 1, 0, 0) == row.start);
            CHECK(r.State() == (row.start ? after_start : row.from));
        }
        {
            Run r = At(row.from);
            CHECK(r.AllDown(t) == row.alldown);
            CHECK(r.State() == (row.alldown ? after_alldown : row.from));
        }
        {
            Run r = At(row.from);
            CHECK(r.Again(t, 8, 1) == row.again);
            CHECK(r.State() == (row.again ? after_again : row.from));
        }
        {
            Run r = At(row.from);
            CHECK(r.Back(t) == row.back);
            CHECK(r.State() == (row.back ? after_back : row.from));
        }
        {
            Run r = At(row.from);
            CHECK(r.End(t) == row.end);
            CHECK(r.State() == (row.end ? after_end : row.from));
        }
        {
            Run r = At(row.from);
            CHECK(r.Home() == row.home);
            CHECK(r.State() == (row.home ? after_home : row.from));
        }
        {
            Run r = At(row.from);
            r.Cancel();
            CHECK(r.Idle());
        }
    }
}

TEST_CASE("rogue run: the timed steps") {
    SUBCASE("gather waits for every player in the arena") {
        Run r = At(S::gather);
        CHECK_FALSE(r.Tick(T0 + 10, Party{1, 0}));
        CHECK_FALSE(r.Tick(T0 + 10, Party{3, 2}));
        CHECK(r.Tick(T0 + 20, Party{3, 3}));
        CHECK(r.State() == S::countdown);
        CHECK(r.Now(T0 + 20).party_size == 3);
    }
    SUBCASE("gather starts after 90 s with one player in, never with none") {
        Run r = At(S::gather);
        CHECK_FALSE(r.Tick(T0 + kGatherMaxMs - 1, Party{3, 1}));
        CHECK_FALSE(r.Tick(T0 + kGatherMaxMs + 5000, Party{3, 0}));
        CHECK(r.Tick(T0 + kGatherMaxMs, Party{3, 1}));
        CHECK(r.State() == S::countdown);
        CHECK(r.Now(T0 + kGatherMaxMs).party_size == 1);
    }
    SUBCASE("countdown 5 s, then wave 1 with the clock at 0") {
        Run r = At(S::countdown);
        CHECK(r.Now(T0).state_left_ms == kCountdownMs);
        CHECK(r.Now(T0 + 2000).state_left_ms == kCountdownMs - 2000);
        CHECK_FALSE(r.Tick(T0 + kCountdownMs - 1, Party{1, 1}));
        CHECK(r.Now(T0 + 4000).wave == 0);
        CHECK(r.Tick(T0 + kCountdownMs, Party{1, 1}));
        CHECK(r.State() == S::waves);
        CHECK(r.Now(T0 + kCountdownMs).wave == 1);
        CHECK(r.Now(T0 + kCountdownMs).elapsed_ms == 0);
        CHECK(r.Now(T0 + kCountdownMs + 1234).elapsed_ms == 1234);
    }
    SUBCASE("waves has no timed step, the clock stops at over, over -> result after 3 s") {
        Run r = At(S::waves);
        const std::uint64_t w = T0 + kCountdownMs;
        CHECK_FALSE(r.Tick(w + 3600000, Party{1, 1}));
        CHECK(r.AllDown(w + 60000));
        CHECK(r.Now(w + 90000).elapsed_ms == 60000);
        CHECK_FALSE(r.Tick(w + 60000 + kOverMs - 1, Party{1, 1}));
        CHECK(r.Tick(w + 60000 + kOverMs, Party{1, 1}));
        CHECK(r.State() == S::result);
        CHECK(r.Now(w + 999999).elapsed_ms == 60000);
    }
    SUBCASE("leaving and idle have no timed step") {
        Run l = At(S::leaving);
        CHECK_FALSE(l.Tick(T0 + 9999999, Party{1, 1}));
        CHECK(l.State() == S::leaving);
        Run i;
        CHECK_FALSE(i.Tick(T0 + 9999999, Party{1, 1}));
        CHECK(i.Idle());
    }
}

TEST_CASE("rogue run: waves, Again and Start values") {
    Run r = At(S::waves);
    CHECK(r.SetWave(2));
    CHECK_FALSE(r.SetWave(2));
    CHECK_FALSE(r.SetWave(1));
    CHECK(r.Now(T0).wave == 2);
    Run g = At(S::gather);
    CHECK_FALSE(g.SetWave(3));
    const RunInfo s = g.Now(T0);
    CHECK(s.run_id == 7);
    CHECK(s.seed == 99);
    CHECK(s.flags == kFlagSoloPause);
    CHECK(s.party_level == 1);
    CHECK(s.state_left_ms == 0xffff);                          // (the wire's u16: 90 s reads 65535 at first)
    CHECK(g.Now(T0 + kGatherMaxMs - 1000).state_left_ms == 1000);
    CHECK(g.Now(T0 + 20000).state_left_ms == 0xffff);
    CHECK(g.Now(T0 + 30000).state_left_ms == kGatherMaxMs - 30000);
    Run a = At(S::result);
    REQUIRE(a.Again(T0 + 50000, 8, 1234));
    const RunInfo n = a.Now(T0 + 50000);
    CHECK(n.state == S::gather);
    CHECK(n.run_id == 8);
    CHECK(n.seed == 1234);
    CHECK(n.wave == 0);
    CHECK(n.elapsed_ms == 0);
    CHECK(n.flags == kFlagSoloPause);
}

TEST_CASE("rogue run: StartProblem table (design 4.4, in its order)") {
    StartAsk ok;
    CHECK(StartProblem(ok).empty());
    StartAsk host;
    host.session = true;
    host.host = true;
    CHECK(StartProblem(host).empty());
    struct Row {
        void (*set)(StartAsk&);
        const char* line;
    };
    const Row rows[] = {
        {[](StartAsk& a) { a.run = S::waves; }, "A run is on already."},
        {[](StartAsk& a) { a.folder_switch = false; }, "Not on this version."},
        {[](StartAsk& a) { a.session = true; }, "The host starts the run."},
        {[](StartAsk& a) { a.race = true; }, "Not with Race on: one game mode at a time."},
        {[](StartAsk& a) { a.hv = true; }, "Not with Heroes vs Villains on: one game mode at a time."},
        {[](StartAsk& a) { a.rando = true; }, "Not with a randomizer seed: its shuffled items would change the kit."},
        {[](StartAsk& a) { a.needs_update = {"Player 2"}; }, "Player 2 needs the update."},
        {[](StartAsk& a) { a.needs_update = {"Player 2", "Player 3"}; }, "Player 2, Player 3 need the update."},
        {[](StartAsk& a) { a.file = false; }, "Load or save a story file first."},
        {[](StartAsk& a) { a.event_fight = true; }, "Not during an event or a boss fight."},
    };
    for (const Row& row : rows) {
        StartAsk a;
        row.set(a);
        CHECK(StartProblem(a) == row.line);
    }
    StartAsk both;   // (the first in the order wins)
    both.race = true;
    both.file = false;
    CHECK(StartProblem(both) == "Not with Race on: one game mode at a time.");
}

TEST_CASE("rogue run: trial_run round trip and bad bytes") {
    RunInfo r;
    r.state = S::waves;
    r.arena = 1;
    r.flags = kFlagSoloPause;
    r.run_id = 0x89abcdef;
    r.seed = 0x0123456789abcdefull;
    r.wave = 0x1234;
    r.party_level = 7;
    r.xp = 70000;
    r.xp_need = 90000;
    r.kills = 4242;
    r.elapsed_ms = 0xfedcba98;
    r.state_left_ms = 0xbeef;
    r.party_size = 4;
    const Bytes b = PackRun(r);
    REQUIRE(b.size() == kRunWireSize);
    CHECK(b[0] == kWireVersion);
    CHECK(b[1] == static_cast<std::uint8_t>(S::waves));
    CHECK(b[4] == 0xef);   // run id, little-endian
    CHECK(b[38] == 4);
    const auto back = UnpackRun(b);
    REQUIRE(back);
    CHECK(*back == r);
    for (std::uint8_t s = 1; s < kRunStates; ++s) {
        RunInfo x;
        x.state = static_cast<S>(s);
        CHECK(UnpackRun(PackRun(x)) == x);
    }
    CHECK(PackRun(RunInfo{}).empty());
    REQUIRE(UnpackRun(Bytes{}));
    CHECK(UnpackRun(Bytes{})->state == S::idle);
    CHECK_FALSE(UnpackRun(Bytes(b.begin(), b.end() - 1)));   // short
    Bytes longer = b;
    longer.push_back(0);
    CHECK_FALSE(UnpackRun(longer));                           // version 1 is 39 bytes exactly
    longer[0] = 2;
    REQUIRE(UnpackRun(longer));                               // a newer version: its first 39 bytes
    CHECK(UnpackRun(longer)->wave == r.wave);
    Bytes v0 = b;
    v0[0] = 0;
    CHECK_FALSE(UnpackRun(v0));
    Bytes bad = b;
    bad[1] = kRunStates;
    CHECK_FALSE(UnpackRun(bad));
    bad[1] = static_cast<std::uint8_t>(S::idle);              // (idle is the empty value, never sent with a body)
    CHECK_FALSE(UnpackRun(bad));
}

// A game with LICHII_COOP_TRIAL=0 is never taken into a host's trial_run; by default (the switch on) it is.
TEST_CASE("rogue run: a host's trial_run takes no guest in with LICHII_COOP_TRIAL=0") {
    CoopRogue::RunInfo r;
    r.state = CoopRogue::RunState::gather;
    r.run_id = 7;
    const auto heard = CoopRogue::UnpackRun(CoopRogue::PackRun(r));
    REQUIRE(heard.has_value());
    CHECK_FALSE(CoopRogue::HostRunTakesUs(false, heard, 0));
    CHECK(CoopRogue::HostRunTakesUs(true, heard, 0));
    CHECK_FALSE(CoopRogue::HostRunTakesUs(true, heard, 7));   // (the run we left)
    CHECK_FALSE(CoopRogue::HostRunTakesUs(true, std::nullopt, 0));
    r.state = CoopRogue::RunState::idle;
    CHECK_FALSE(CoopRogue::HostRunTakesUs(true, CoopRogue::UnpackRun(CoopRogue::PackRun(r)), 0));
}

TEST_CASE("trial seats S3: trial_seats round trip, bad bytes, and a player's share of the party with its seats") {
    const std::vector<std::uint8_t> seats{5, 7};
    const Bytes b = CoopRogue::PackSeats(seats);
    CHECK(b == Bytes{2, 5, 7});
    CHECK(CoopRogue::UnpackSeats(b) == seats);
    CHECK(CoopRogue::UnpackSeats(CoopRogue::PackSeats({})) == std::vector<std::uint8_t>{});
    CHECK_FALSE(CoopRogue::UnpackSeats(Bytes{}));
    CHECK_FALSE(CoopRogue::UnpackSeats(Bytes{2, 5}));            // short
    CHECK_FALSE(CoopRogue::UnpackSeats(Bytes{1, 5, 7}));         // long
    CHECK_FALSE(CoopRogue::UnpackSeats(Bytes{4, 1, 2, 3, 4}));   // more seats than a game has
    CHECK_FALSE(CoopRogue::UnpackSeats(Bytes{1, 0}));            // no player 0
    MeInfo m{Phase::travelling, 0, 0, 0, 0};
    CoopRogue::Party share = CoopRogue::PlayerShare(m, 2);
    CHECK(share.players == 3);
    CHECK(share.in_arena == 0);
    m.phase = Phase::in_arena;
    share = CoopRogue::PlayerShare(m, 2);
    CHECK(share.players == 3);
    CHECK(share.in_arena == 3);
    share = CoopRogue::PlayerShare(m, 0);   // no seats: the player alone, as before S3
    CHECK(share.players == 1);
    CHECK(share.in_arena == 1);
    CHECK(CoopRogue::SeatInArena(7, m, seats));
    CHECK_FALSE(CoopRogue::SeatInArena(6, m, seats));
    m.phase = Phase::travelling;
    CHECK_FALSE(CoopRogue::SeatInArena(7, m, seats));   // listed, its game not in the arena yet
}

TEST_CASE("rogue run: trial_me round trip and bad bytes") {
    const MeInfo m{Phase::in_arena, 513, 3, 2, 0};
    const Bytes b = PackMe(m);
    REQUIRE(b.size() == kMeWireSize);
    CHECK(b == Bytes{2, 2, 0x01, 0x02, 3, 2, 0, 0, 0});
    CHECK(UnpackMe(b) == m);
    CHECK_FALSE(UnpackMe(Bytes{}));
    CHECK_FALSE(UnpackMe(Bytes(b.begin(), b.end() - 1)));
    Bytes bad = b;
    bad[1] = kPhases;
    CHECK_FALSE(UnpackMe(bad));
    bad = b;
    bad[0] = 0;
    CHECK_FALSE(UnpackMe(bad));
}

TEST_CASE("rogue run: trial_me version 2 has the kit, versions 1 and 3 are read (design-trial-six-merge-0153)") {
    MeInfo m{Phase::in_arena, 513, 3, 2, 9};
    m.kit = 4;
    const Bytes b = PackMe(m);
    CHECK(b == Bytes{2, 2, 0x01, 0x02, 3, 2, 9, 0, 4});
    REQUIRE(UnpackMe(b));
    CHECK(UnpackMe(b)->kit == 4);
    CHECK(UnpackMe(b)->version == 2);
    // 0.15.1's value: its 8 bytes, the Starter kit, version 1
    const Bytes old{1, 2, 0x01, 0x02, 3, 2, 9, 0};
    REQUIRE(UnpackMe(old));
    CHECK(UnpackMe(old)->version == 1);
    CHECK(UnpackMe(old)->kit == 0);
    CHECK(UnpackMe(old)->out_run == 9);
    CHECK_FALSE(UnpackMe(Bytes{1, 2, 0x01, 0x02, 3, 2, 9, 0, 4}));   // (version 1 is 8 bytes)
    CHECK_FALSE(UnpackMe(Bytes{2, 2, 0x01, 0x02, 3, 2, 9, 0}));      // (version 2 is 9 at least)
    CHECK(UnpackMe(Bytes{3, 2, 0x01, 0x02, 3, 2, 9, 0, 5, 77})->kit == 5);
    // 0.15.1's own rule (its UnpackMe) takes ours: any version but its own by the first 8 bytes.
    CHECK((b.size() >= 8 && b[0] != 0 && (b[0] != 1 || b.size() == 8) && b[1] < 4));
    // trial_run is as it was
    RunInfo r;
    r.state = RunState::gather;
    CHECK(PackRun(r).size() == 39);
    CHECK(PackRun(r)[0] == 1);
}

TEST_CASE("rogue run: an older game keeps Start grey, and the props out of a run it is in") {
    MeInfo old;
    old.version = 1;
    CHECK_FALSE(MayStart(std::nullopt));
    CHECK_FALSE(MayStart(old));
    CHECK(MayStart(MeInfo{}));
    for (const Phase p : {Phase::idle, Phase::travelling, Phase::in_arena, Phase::result_seen}) {
        old.phase = p;
        // (travelling too: it says so while it waits in the arena for the next wave)
        CHECK(KnowsProps(old) == (p == Phase::idle || p == Phase::result_seen));
        MeInfo now;
        now.phase = p;
        CHECK(KnowsProps(now));
        CHECK(OnTheRun(now) == (p == Phase::travelling || p == Phase::in_arena));
    }
}

TEST_CASE("rogue run: a cancelled guest's trial_me says out of the host's run in the old spare bytes") {
    // build-trial-edge-gate-0144: no new phase (an older game's UnpackMe refuses one: 'needs an update' at Start).
    const MeInfo out{Phase::idle, 0, 0, 0, OutTag(7)};
    const Bytes b = PackMe(out);
    REQUIRE(b.size() == kMeWireSize);
    CHECK(b == Bytes{2, 0, 0, 0, 0, 0, 8, 0, 0});
    CHECK(UnpackMe(b) == out);
    CHECK(UnpackMe(Bytes{1, 0, 0, 0, 0, 0, 0, 0})->out_run == 0);   // an older game: spare 0, never out
    CHECK(OutOf(out, 7));
    CHECK_FALSE(OutOf(out, 8));
    CHECK_FALSE(OutOf(MeInfo{}, 7));
    CHECK(OutTag(0xffffu) == 1);   // (never 0: run ids past 16 bits fold)
    CHECK(OutTag(0xfffeu) == 0xffffu);
    RunInfo host;
    host.state = RunState::gather;
    host.run_id = 7;
    CHECK(OutRunOf(host, 7) == OutTag(7));
    CHECK(OutRunOf(host, 6) == 0);             // the host's next run: we are not out of it
    CHECK(OutRunOf(host, 0) == 0);
    CHECK(OutRunOf(std::nullopt, 7) == 0);
    host.state = RunState::idle;
    CHECK(OutRunOf(host, 7) == 0);             // the run is over: plain idle again
}

TEST_CASE("rogue run: a mirror runs the clock on from a stale value") {
    Run host = At(S::waves);
    const std::uint64_t w = T0 + kCountdownMs;
    const RunInfo sent = host.Now(w + 10000);   // 10 s into the waves
    REQUIRE(sent.elapsed_ms == 10000);
    Run guest;
    guest.Mirror(*UnpackRun(PackRun(sent)), 5000);   // (its own clock: any base; received 150 ms late = stale)
    CHECK_FALSE(guest.Owner());
    CHECK(guest.State() == S::waves);
    CHECK(guest.Now(5000).elapsed_ms == 10000);
    CHECK(guest.Now(5000 + 2500).elapsed_ms == 12500);   // no new value for 2.5 s: runs on
    CHECK_FALSE(guest.Tick(999999, Party{1, 1}));        // a mirror has no timed step
    CHECK_FALSE(guest.SendDue(999999));                   // nor sends
    Run c = At(S::countdown);
    Run gc;
    gc.Mirror(c.Now(T0 + 1000), 200);
    CHECK(gc.Now(200).state_left_ms == kCountdownMs - 1000);
    CHECK(gc.Now(200 + 3000).state_left_ms == kCountdownMs - 4000);
    CHECK(gc.Now(200 + 60000).state_left_ms == 0);
    CHECK(gc.Now(200 + 60000).elapsed_ms == 0);           // (no clock outside waves)
    gc.Mirror(RunInfo{}, 300);                              // the host's value cleared
    CHECK(gc.Idle());
    CHECK(gc.Owner());
}

// trial-hud-look: a guest reads the host's stored value every frame, and in a countdown the host sends nothing new
// (SendDue: on a change only). Read again, the value restarted the 5 s, so a guest saw "get ready!" until wave 1.
TEST_CASE("rogue run: a mirror that reads the same value each frame still counts down") {
    Run host = At(S::countdown);
    const RunInfo sent = *UnpackRun(PackRun(host.Now(T0 + 100)));
    REQUIRE(sent.state_left_ms == kCountdownMs - 100);
    Run guest;
    for (std::uint32_t ms = 0; ms <= 4000; ms += 50) {
        guest.Mirror(sent, 1000 + ms);
        CHECK(guest.Now(1000 + ms).state_left_ms == kCountdownMs - 100 - ms);
    }
    // A value the host sent since counts from when it came.
    const RunInfo later = *UnpackRun(PackRun(host.Now(T0 + 4500)));
    guest.Mirror(later, 5100);
    guest.Mirror(later, 5200);
    CHECK(guest.Now(5200).state_left_ms == kCountdownMs - 4600);
    // The next run's countdown, the same ms: its own start.
    RunInfo next = sent;
    next.run_id += 1;
    guest.Mirror(next, 9000);
    CHECK(guest.Now(9000).state_left_ms == sent.state_left_ms);
    // Taken over after many reads: the time left is what was left, not the whole value again.
    guest.Mirror(next, 12000);
    REQUIRE(guest.TakeOver(12000));
    CHECK(guest.Now(12000).state_left_ms == sent.state_left_ms - 3000);
}

// trial-hud-look: the same in waves, where the host sends about once a second: the clock stood still between two values.
TEST_CASE("rogue run: a mirror that reads the same value each frame runs its clock on in waves") {
    Run host = At(S::waves);
    const std::uint64_t w = T0 + kCountdownMs;
    const RunInfo sent = *UnpackRun(PackRun(host.Now(w + 10000)));
    REQUIRE(sent.elapsed_ms == 10000);
    Run guest;
    for (std::uint32_t ms = 0; ms <= 1000; ms += 50) {
        guest.Mirror(sent, 5000 + ms);
        CHECK(guest.Now(5000 + ms).elapsed_ms == 10000 + ms);
    }
    // The next value came 80 ms late: the clock does not step back (it would show a second twice).
    const RunInfo late = *UnpackRun(PackRun(host.Now(w + 11000)));
    guest.Mirror(late, 6080);
    CHECK(guest.Now(6080).elapsed_ms == 11080);
    guest.Mirror(late, 6180);
    CHECK(guest.Now(6180).elapsed_ms == 11180);
    // The host stalls (a long load holds the run for everyone): the clock waits, never far ahead of the last value.
    guest.Mirror(late, 60000);
    CHECK(guest.Now(60000).elapsed_ms == 11080 + kMirrorAheadMs);
    // The host goes on: its value counts, also when it is behind ours by more than a late value is.
    const RunInfo on = *UnpackRun(PackRun(host.Now(w + 11500)));
    guest.Mirror(on, 60100);
    CHECK(guest.Now(60100).elapsed_ms == 11500);
    // The host is lost for good: the result's time is at most that much past the last value.
    guest.Mirror(on, 90000);
    REQUIRE(guest.Orphan(90000, 90000));
    CHECK(guest.Now(95000).elapsed_ms == 11500 + kMirrorAheadMs);
}

TEST_CASE("rogue run: trial_run's send rule") {
    Run r;
    CHECK_FALSE(r.SendDue(T0));                // idle, never sent: nothing
    REQUIRE(r.Start(T0, 1, 2, 0, 0));
    CHECK(r.SendDue(T0));                      // a change
    r.Sent(T0);
    CHECK_FALSE(r.SendDue(T0 + 5000));         // gather: no change, no repeat
    REQUIRE(r.Tick(T0 + 10, Party{1, 1}));
    CHECK_FALSE(r.SendDue(T0 + 249));          // one send per 250 ms
    CHECK(r.SendDue(T0 + 250));
    r.Sent(T0 + 250);
    REQUIRE(r.Tick(T0 + 10 + kCountdownMs, Party{1, 1}));
    const std::uint64_t w = T0 + 10 + kCountdownMs;
    CHECK(r.SendDue(w));
    r.Sent(w);
    CHECK_FALSE(r.SendDue(w + 999));
    CHECK(r.SendDue(w + 1000));                // waves: every 1 s
    r.Sent(w + 1000);
    REQUIRE(r.SetWave(2));
    CHECK_FALSE(r.SendDue(w + 1100));
    CHECK(r.SendDue(w + 1250));                // the wave change, after the gap
    r.Sent(w + 1250);
    REQUIRE(r.End(w + 2000));
    CHECK(r.SendDue(w + 2000));
    r.Sent(w + 2000);
    REQUIRE(r.Home());
    CHECK(r.SendDue(w + 2250));                // the cleared value once
    r.Sent(w + 2250);
    CHECK_FALSE(r.SendDue(w + 99999));
}

TEST_CASE("rogue run: arenas by id") {
    CHECK(ArenaId("BarinadeStage") == 0);
    CHECK(ArenaId("GanondorfStage") == 1);
    CHECK_FALSE(ArenaId("KokiriForest"));
    CHECK(ArenaName(0) == "BarinadeStage");
    CHECK(ArenaName(200) == "BarinadeStage");
}

TEST_CASE("rogue run: interplay table (design 4.6)") {
    using CoopRogue::InRun;
    using CoopRogue::Mode;
    for (const Mode m : {Mode::difficulty, Mode::pvp, Mode::hv, Mode::race, Mode::pause_world, Mode::party_wait,
                         Mode::teleport, Mode::resync}) {
        CHECK(CoopRogue::Interplay(m, false, false) == InRun::unchanged);   // no run: every mode as before
        CHECK(CoopRogue::Interplay(m, false, true) == InRun::unchanged);
    }
    CHECK(CoopRogue::Interplay(Mode::difficulty, true, true) == InRun::ignored);
    CHECK(CoopRogue::Interplay(Mode::pvp, true, true) == InRun::off);
    CHECK(CoopRogue::Interplay(Mode::hv, true, false) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::race, true, true) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::teleport, true, true) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::resync, true, true) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::party_wait, true, true) == InRun::off);
    CHECK(CoopRogue::Interplay(Mode::pause_world, true, true) == InRun::forced_on);
    CHECK(CoopRogue::Interplay(Mode::pause_world, true, false) == InRun::unchanged);   // solo: the game's own pause
}

TEST_CASE("rogue run: the run-on switch") {
    CoopRogue::SetRunOn(false, false);
    CHECK_FALSE(CoopRogue::RunOn());
    CHECK_FALSE(CoopRogue::RunInSession());
    CoopRogue::SetRunOn(true, false);
    CHECK(CoopRogue::RunOn());
    CHECK_FALSE(CoopRogue::RunInSession());
    CoopRogue::SetRunOn(true, true);
    CHECK(CoopRogue::RunInSession());
    CoopRogue::SetRunOn(false, true);   // (no run: never a session's run)
    CHECK_FALSE(CoopRogue::RunOn());
    CHECK_FALSE(CoopRogue::RunInSession());
}

// ---- P1c: the records file (design 4.5) ----

TEST_CASE("rogue records: a line round trip, bad lines not read") {
    CoopRogue::Record r{"BarinadeStage", 2, 7, 245000, 31, 4, "2026-12-14"};
    CHECK(CoopRogue::FormatRecord(r) == "v1 BarinadeStage 2 7 245000 31 4 2026-12-14");
    CHECK(CoopRogue::ParseRecord(CoopRogue::FormatRecord(r)) == r);
    CHECK(CoopRogue::ParseRecord("v1 BarinadeStage 2 7 245000 31 4 2026-12-14\r") == r);
    CHECK_FALSE(CoopRogue::ParseRecord("v2 BarinadeStage 2 7 245000 31 4 2026-12-14"));
    CHECK_FALSE(CoopRogue::ParseRecord("v1 BarinadeStage 0 7 245000 31 4 2026-12-14"));   // (no players)
    CHECK_FALSE(CoopRogue::ParseRecord("v1 BarinadeStage 2 x 245000 31 4 2026-12-14"));
    CHECK_FALSE(CoopRogue::ParseRecord("v1 BarinadeStage 2 7 245000 31 4"));
    CHECK_FALSE(CoopRogue::ParseRecord("# my best runs"));
    CHECK(CoopRogue::PlayersBucket(1) == 1);
    CHECK(CoopRogue::PlayersBucket(4) == 4);
    CHECK(CoopRogue::PlayersBucket(9) == 4);
}

TEST_CASE("rogue records: best 10 per arena and players by wave then time, unknown lines kept, new record") {
    using CoopRogue::Record;
    std::string text = "# my runs\nv9 future line\n";
    // The first run of its kind is a record.
    auto a = CoopRogue::AddRecord(text, Record{"BarinadeStage", 1, 3, 90000, 5, 1, "2026-12-14"});
    CHECK(a.new_record);
    CHECK(a.kept);
    CHECK(a.text.starts_with("# my runs\nv9 future line\n"));
    // A worse one: kept, no record. A better one: a record, first in its group.
    a = CoopRogue::AddRecord(a.text, Record{"BarinadeStage", 1, 2, 30000, 2, 1, "2026-12-14"});
    CHECK_FALSE(a.new_record);
    a = CoopRogue::AddRecord(a.text, Record{"BarinadeStage", 1, 3, 80000, 6, 1, "2026-12-14"});   // (same wave, faster)
    CHECK(a.new_record);
    CHECK(a.text.find("v1 BarinadeStage 1 3 80000") < a.text.find("v1 BarinadeStage 1 3 90000"));
    // Another players count is its own group (5 players count as 4+).
    a = CoopRogue::AddRecord(a.text, Record{"BarinadeStage", 5, 1, 10000, 0, 1, "2026-12-14"});
    CHECK(a.new_record);
    a = CoopRogue::AddRecord(a.text, Record{"BarinadeStage", 4, 1, 20000, 0, 1, "2026-12-14"});
    CHECK_FALSE(a.new_record);   // (4 and 5 share a group: 5's was faster)
    // Ten kept: the worst of eleven goes.
    std::string many;
    for (int i = 0; i < 10; ++i) {
        many = CoopRogue::AddRecord(many, Record{"GanondorfStage", 2, static_cast<std::uint32_t>(10 + i), 1000, 0, 1,
                                                "2026-12-14"}).text;
    }
    const auto last = CoopRogue::AddRecord(many, Record{"GanondorfStage", 2, 1, 1000, 0, 1, "2026-12-14"});
    CHECK_FALSE(last.kept);
    CHECK_FALSE(last.new_record);
    CHECK(last.text == many);   // (the eleventh, the worst, is not kept; the ten stay as they were)
    std::size_t lines = 0;
    for (const char c : last.text) lines += c == '\n';
    CHECK(lines == 10);
}

// ---- P1d: session runs (design 4.3) ----

TEST_CASE("rogue run: a joiner's first frame per state is the host's value") {
    using CoopRogue::RunState;
    for (const RunState st : {RunState::gather, RunState::countdown, RunState::waves, RunState::over,
                              RunState::result, RunState::leaving}) {
        CoopRogue::RunInfo host;
        host.state = st;
        host.arena = 1;
        host.run_id = 77;
        host.seed = 0x1234;
        host.wave = st == RunState::waves ? 4 : 0;
        host.elapsed_ms = st == RunState::waves ? 60000 : 0;
        host.party_level = 3;
        host.state_left_ms = st == RunState::countdown ? 2000 : 0;
        CoopRogue::Run joiner;
        joiner.Mirror(host, 1000);
        const auto r = joiner.Now(1000);
        CHECK(r.state == st);
        CHECK(r.run_id == 77);
        CHECK(r.seed == 0x1234);
        CHECK(r.wave == host.wave);
        CHECK(r.elapsed_ms == host.elapsed_ms);
        CHECK(r.party_level == 3);
        CHECK_FALSE(joiner.Owner());
        CHECK_FALSE(joiner.SendDue(1000));   // (a mirror sends no trial_run)
    }
}

TEST_CASE("rogue run: host migration keeps run id, seed, wave and the clock, the new owner sends at once") {
    CoopRogue::RunInfo host;
    host.state = CoopRogue::RunState::waves;
    host.run_id = 9;
    host.seed = 42;
    host.wave = 6;
    host.elapsed_ms = 100000;
    CoopRogue::Run g;
    g.Mirror(host, 5000);
    CHECK(g.TakeOver(5500));
    CHECK(g.Owner());
    CHECK_FALSE(g.TakeOver(5600));   // (once)
    const auto r = g.Now(5500);
    CHECK(r.run_id == 9);
    CHECK(r.seed == 42);
    CHECK(r.wave == 6);
    CHECK(r.elapsed_ms == 100500);
    CHECK(g.Now(6500).elapsed_ms == 101500);   // (the clock runs on)
    CHECK(g.SendDue(5500));
    CHECK(g.AllDown(7000));                    // (the owner's calls work now)
    // A countdown taken over keeps its time left: 3 s left -> waves 3 s later, not 5.
    CoopRogue::RunInfo cd;
    cd.state = CoopRogue::RunState::countdown;
    cd.run_id = 3;
    cd.state_left_ms = 3000;
    CoopRogue::Run h;
    h.Mirror(cd, 10000);
    CHECK(h.TakeOver(10000));
    CHECK_FALSE(h.Tick(12900, CoopRogue::Party{2, 2}));
    CHECK(h.Tick(13000, CoopRogue::Party{2, 2}));
    CHECK(h.State() == CoopRogue::RunState::waves);
    // Nothing to take over when idle.
    CoopRogue::Run idle;
    CHECK_FALSE(idle.TakeOver(1));
}

TEST_CASE("rogue run: a guest with no host value for 10 s has lost it, Drop is its own trip home") {
    CoopRogue::RunInfo host;
    host.state = CoopRogue::RunState::waves;
    host.run_id = 5;
    host.wave = 2;
    CoopRogue::Run g;
    g.Mirror(host, 1000);
    CHECK_FALSE(g.HostLost(1000 + CoopRogue::kNoHostMs - 1));
    g.Mirror(host, 5000);   // (heard again)
    CHECK_FALSE(g.HostLost(1000 + CoopRogue::kNoHostMs));
    CHECK(g.HostLost(5000 + CoopRogue::kNoHostMs));
    g.Drop(16000);
    CHECK(g.State() == CoopRogue::RunState::leaving);
    CHECK(g.Owner());
    CHECK_FALSE(g.HostLost(40000));
    CHECK_FALSE(g.SendDue(16000));   // (nothing on the wire for a guest's own end)
    CHECK(g.Home());
    CHECK(g.Idle());
    // An owner never loses its host.
    CoopRogue::Run o;
    o.Start(0, 1, 1, 0, 0);
    CHECK_FALSE(o.HostLost(60000));
}

TEST_CASE("rca-guest-home-10s-0144: a guest on its way home has no host to lose, every other state still loses it") {
    for (const auto st : {CoopRogue::RunState::gather, CoopRogue::RunState::countdown, CoopRogue::RunState::waves,
                          CoopRogue::RunState::result, CoopRogue::RunState::over}) {
        CoopRogue::RunInfo host;
        host.state = st;
        host.run_id = 5;
        CoopRogue::Run g;
        g.Mirror(host, 1000);
        CHECK(g.HostLost(1000 + CoopRogue::kNoHostMs));   // (a real host loss: the disconnect, as before)
    }
    CoopRogue::RunInfo host;
    host.state = CoopRogue::RunState::leaving;
    host.run_id = 5;
    CoopRogue::Run g;
    g.Mirror(host, 1000);
    CHECK_FALSE(g.HostLost(1000 + CoopRogue::kNoHostMs));
    CHECK_FALSE(g.HostLost(1000 + 3 * CoopRogue::kNoHostMs));
}

TEST_CASE("design-trial-midrun-players-0152 P3: a mirror whose owner is gone shows its result, then goes home") {
    using RS = CoopRogue::RunState;
    CoopRogue::RunInfo host;
    host.run_id = 5;
    host.wave = 6;
    host.elapsed_ms = 100000;
    for (const auto st : {RS::countdown, RS::waves, RS::over, RS::result}) {
        host.state = st;
        CoopRogue::Run g;
        g.Mirror(host, 1000, 501000);   // (the run's clock and the wall apart)
        CHECK_FALSE(g.Orphaned());
        REQUIRE(g.Orphan(2000, 511000));
        CHECK(g.Orphaned());
        CHECK(g.State() == RS::result);
        CHECK(g.Now(9000).run_id == 5);
        CHECK(g.Now(9000).wave == 6);
        CHECK(g.Now(9000).elapsed_ms == (st == RS::waves ? 101000u : 100000u));   // (the clock stops)
        // nothing of the session moves it, nothing goes out
        CHECK_FALSE(g.Orphan(3000, 512000));
        CHECK_FALSE(g.HostLost(900000));
        CHECK_FALSE(g.HostCancelled(true));
        CHECK_FALSE(g.TakeOver(3000));
        CHECK_FALSE(g.SendDue(900000));
        CHECK_FALSE(g.OrphanDone(511000 + CoopRogue::kOrphanResultMs - 1));
        CHECK(g.OrphanDone(511000 + CoopRogue::kOrphanResultMs));
        g.Drop(20000);
        CHECK(g.State() == RS::leaving);
        CHECK_FALSE(g.Orphaned());
        CHECK_FALSE(g.OrphanDone(900000));
        CHECK_FALSE(g.SendDue(900000));
        CHECK(g.Home());
        CHECK(g.Idle());
    }
    // nothing to show yet, or home already: Drop's way
    for (const auto st : {RS::gather, RS::leaving}) {
        host.state = st;
        CoopRogue::Run g;
        g.Mirror(host, 1000);
        CHECK_FALSE(g.Orphan(2000, 2000));
        CHECK(g.State() == st);
    }
    // a new host's game that carries the run on is no orphan
    host.state = RS::waves;
    CoopRogue::Run g;
    g.Mirror(host, 1000);
    REQUIRE(g.TakeOver(2000));
    CHECK_FALSE(g.Orphan(3000, 3000));
    CHECK(g.State() == RS::waves);
    CoopRogue::Run idle;
    CHECK_FALSE(idle.Orphan(1, 1));
}

// design-trial-guest-page-0145 P2: one gate for End run (owner) and Leave run (guest), every (owner, state, step).
TEST_CASE("rogue run: LeaveGate for End run and Leave run, every owner, state and trip step") {
    using RS = CoopRogue::RunState;
    using At = CoopRogue::TripAt;
    using LA = CoopRogue::LeaveAsk;
    const RS states[] = {RS::idle, RS::gather, RS::countdown, RS::waves, RS::over, RS::result, RS::leaving};
    const At ats[] = {At::idle, At::saving, At::loading, At::busy};
    for (const bool owner : {false, true}) {
        for (const bool leave : {false, true}) {
            for (const RS s : states) {
                for (const At at : ats) {
                    CAPTURE(owner);
                    CAPTURE(leave);
                    CAPTURE(static_cast<int>(s));
                    CAPTURE(static_cast<int>(at));
                    const LA want = at == At::saving    ? LA::cancel_save
                                    : s == RS::idle      ? LA::no_run
                                    : owner == leave     ? LA::not_yours
                                    : s == RS::leaving   ? LA::already
                                    : at == At::busy     ? LA::wait
                                                         : LA::go;
                    CHECK(CoopRogue::LeaveGate(owner, leave, s, at) == want);
                }
            }
        }
    }
    // the cases the rows rest on
    CHECK(CoopRogue::LeaveGate(false, true, RS::waves, At::idle) == LA::go);       // a guest mid-wave
    CHECK(CoopRogue::LeaveGate(false, true, RS::result, At::idle) == LA::go);      // a guest's Back at the result
    CHECK(CoopRogue::LeaveGate(false, true, RS::waves, At::loading) == LA::go);    // on the title, run file in
    CHECK(CoopRogue::LeaveGate(false, true, RS::waves, At::busy) == LA::wait);     // the trip under way
    CHECK(CoopRogue::LeaveGate(false, true, RS::gather, At::saving) == LA::cancel_save);
    CHECK(CoopRogue::LeaveGate(false, false, RS::waves, At::idle) == LA::not_yours);   // a guest's End run
    CHECK(CoopRogue::LeaveGate(true, false, RS::waves, At::idle) == LA::go);       // the host's End run as before
    CHECK(CoopRogue::LeaveGate(true, false, RS::idle, At::saving) == LA::cancel_save);   // its Start's save wait
}

TEST_CASE("rogue run: a guest's Leave run is Drop (leaving, ours, nothing sent), the others' left / back edges") {
    CoopRogue::RunInfo host;
    host.state = CoopRogue::RunState::waves;
    host.run_id = 9;
    host.wave = 3;
    CoopRogue::Run g;
    g.Mirror(host, 1000);
    CHECK_FALSE(g.Owner());
    g.Drop(2000);
    CHECK(g.State() == CoopRogue::RunState::leaving);
    CHECK(g.Owner());
    CHECK_FALSE(g.SendDue(2000));
    CHECK_FALSE(g.SendDue(5000));
    // his trial_me home: idle, out of run 9
    CoopRogue::MeInfo travelling{CoopRogue::Phase::travelling};
    CoopRogue::MeInfo out;
    out.out_run = CoopRogue::OutRunOf(host, 9);
    CHECK(out.out_run == CoopRogue::OutTag(9));
    CHECK_FALSE(CoopRogue::LeftRun(false, travelling, 9));   // (on his way home: not yet)
    CHECK(CoopRogue::LeftRun(false, out, 9));
    CHECK_FALSE(CoopRogue::LeftRun(true, out, 9));            // (said once)
    CHECK_FALSE(CoopRogue::LeftRun(false, out, 10));          // (another run: not that one)
    CoopRogue::MeInfo in{CoopRogue::Phase::in_arena};
    CHECK_FALSE(CoopRogue::BackInRun(true, travelling));      // (a Rejoin's trip: not back yet)
    CHECK(CoopRogue::BackInRun(true, in));
    CHECK_FALSE(CoopRogue::BackInRun(false, in));             // (never left: nothing to say)
}

TEST_CASE("rogue run: Rejoin run is open while the run we left takes players") {
    using RS = CoopRogue::RunState;
    CoopRogue::RunInfo host;
    host.run_id = 9;
    for (const RS s : {RS::gather, RS::countdown, RS::waves}) {
        host.state = s;
        CHECK(CoopRogue::RejoinOpen(host, 9));
        CHECK_FALSE(CoopRogue::RejoinOpen(host, 8));   // (not the run we left: taken as any run)
        CHECK_FALSE(CoopRogue::RejoinOpen(host, 0));
    }
    for (const RS s : {RS::idle, RS::over, RS::result, RS::leaving}) {
        host.state = s;
        CHECK_FALSE(CoopRogue::RejoinOpen(host, 9));
    }
    CHECK_FALSE(CoopRogue::RejoinOpen(std::nullopt, 9));
}

TEST_CASE("design-trial-midrun-players-0152 P2: LateJoin and ArriveAt tables") {
    for (const S s : {S::idle, S::gather, S::countdown, S::waves, S::over, S::result, S::leaving}) {
        const bool late = s == S::countdown || s == S::waves || s == S::over || s == S::result;
        CHECK(LateJoin(true, s, false) == late);
        CHECK_FALSE(LateJoin(true, s, true));    // (there for its gather, or Join / Rejoin run)
        CHECK_FALSE(LateJoin(false, s, false));  // (in a run already)
        CHECK(ArriveAt(4, 4, s) == (s == S::gather || s == S::countdown));
        CHECK(ArriveAt(4, 5, s) == (s == S::gather || s == S::countdown || s == S::waves));
    }
    CHECK_FALSE(ArriveAt(4, 3, S::waves));
}

TEST_CASE("design-trial-midrun-players-0152 P2: LateLineDue: once, then at each of the next two waves") {
    RunInfo h;
    h.state = S::waves;
    h.wave = 7;
    CHECK(LateLineDue(0, 0, h));
    CHECK_FALSE(LateLineDue(1, 7, h));
    h.wave = 8;
    CHECK(LateLineDue(1, 7, h));
    h.wave = 9;
    CHECK(LateLineDue(2, 8, h));
    h.wave = 10;
    CHECK_FALSE(LateLineDue(3, 9, h));
    h.wave = 0;
    h.state = S::countdown;
    CHECK(LateLineDue(0, 0, h));
    CHECK_FALSE(LateLineDue(1, 0, h));
    for (const S s : {S::over, S::result, S::leaving}) {   // (nothing to join)
        h.state = s;
        CHECK_FALSE(LateLineDue(0, 0, h));
    }
}

TEST_CASE("design-trial-midrun-players-0152 P2: NewsOf: joined, left and back, each once") {
    const MeInfo idle{}, travelling{Phase::travelling}, in{Phase::in_arena};
    MeInfo out;
    out.out_run = OutTag(9);
    CHECK(JoinedRun(false, in));
    CHECK_FALSE(JoinedRun(true, in));
    CHECK_FALSE(JoinedRun(false, travelling));
    PlayerSeen late;   // comes mid-run: out, Join run, travelling, in at a wave's start, leaves, rejoins
    CHECK(NewsOf(late, idle, 9, S::waves, false) == RunNews::none);
    CHECK(NewsOf(late, out, 9, S::waves, false) == RunNews::none);
    CHECK(NewsOf(late, travelling, 9, S::waves, false) == RunNews::none);
    CHECK(NewsOf(late, in, 9, S::waves, false) == RunNews::joined);
    CHECK(NewsOf(late, in, 9, S::waves, false) == RunNews::none);
    CHECK(NewsOf(late, out, 9, S::waves, false) == RunNews::left);
    CHECK(NewsOf(late, out, 9, S::waves, false) == RunNews::none);
    CHECK(NewsOf(late, travelling, 9, S::waves, false) == RunNews::none);
    CHECK(NewsOf(late, in, 9, S::waves, false) == RunNews::back);
    PlayerSeen start;   // there from the gather: nothing to say of his coming
    CHECK(NewsOf(start, travelling, 9, S::gather, true) == RunNews::none);
    CHECK(NewsOf(start, in, 9, S::gather, false) == RunNews::none);
    CHECK(NewsOf(start, in, 9, S::waves, false) == RunNews::none);
    PlayerSeen cancelled;   // his trip was cancelled in the gather: said as before
    CHECK(NewsOf(cancelled, travelling, 9, S::gather, false) == RunNews::none);
    CHECK(NewsOf(cancelled, out, 9, S::waves, false) == RunNews::left);
    PlayerSeen before;   // in the arena before we came ourselves
    CHECK(NewsOf(before, in, 9, S::waves, true) == RunNews::none);
    CHECK(NewsOf(before, out, 9, S::waves, false) == RunNews::left);
}

TEST_CASE("fix-trial-host-cancel-wait-0145: a guest whose host cleared its value is out at once, never on its way home") {
    for (const auto st : {CoopRogue::RunState::gather, CoopRogue::RunState::countdown, CoopRogue::RunState::waves,
                          CoopRogue::RunState::result, CoopRogue::RunState::over}) {
        CoopRogue::RunInfo host;
        host.state = st;
        host.run_id = 5;
        CoopRogue::Run g;
        g.Mirror(host, 1000);
        CHECK(g.HostCancelled(true));             // (no 10 s wait)
        CHECK_FALSE(g.HostCancelled(false));      // (no word of a clear: the 10 s rule, as before)
        CHECK_FALSE(g.HostLost(1000 + CoopRogue::kNoHostMs - 1));
    }
    CoopRogue::RunInfo host;
    host.state = CoopRogue::RunState::leaving;
    host.run_id = 5;
    CoopRogue::Run g;
    g.Mirror(host, 1000);
    CHECK_FALSE(g.HostCancelled(true));           // (the host home first: our way home goes on, rca-guest-home-10s-0144)
    CoopRogue::Run idle;
    CHECK_FALSE(idle.HostCancelled(true));
    CoopRogue::Run o;                             // an owner (solo / host) has no host to cancel on it
    o.Start(0, 1, 1, 0, 0);
    CHECK_FALSE(o.HostCancelled(true));
}

TEST_CASE("rogue run: a kill adds to the party's kills and experience, in waves only (design-rogue-hordes P1)") {
    CoopRogue::Run run;
    CHECK_FALSE(run.AddKill(3));   // idle
    REQUIRE(run.Start(0, 1, 42, 0, 0));
    CHECK_FALSE(run.AddKill(3));   // gather
    run.Tick(1, CoopRogue::Party{1, 1});
    run.Tick(1 + CoopRogue::kCountdownMs, CoopRogue::Party{1, 1});
    REQUIRE(run.State() == CoopRogue::RunState::waves);
    CHECK(run.AddKill(3));
    CHECK(run.AddKill(5));
    const auto r = run.Now(2 + CoopRogue::kCountdownMs);
    CHECK(r.kills == 2);
    CHECK(r.xp == 0);   // (experience: levelup's pool entry)
    CoopRogue::Run mirror;
    mirror.Mirror(r, 0);
    CHECK_FALSE(mirror.AddKill(1));   // a mirror counts nothing
}

TEST_CASE("rogue run P1: AddXp fills the party level (design-rogue-levelup 4.0), waves and owner only") {
    Run r = At(S::waves);
    const RunInfo w = r.Now(T0 + kCountdownMs);
    CHECK(w.party_level == 1);
    CHECK(w.xp_need == 12);  // NeedFor(1, 1) (6 x 2), set when the countdown began
    r.Sent(T0 + kCountdownMs);
    CHECK(r.AddXp(5) == 0);
    CHECK(r.Now(T0 + kCountdownMs).xp == 5);
    CHECK(r.AddXp(0) == 0);
    CHECK(r.AddXp(7 + 22 + 6) == 2);     // 12 to leave L1, 22 to leave L2: level 3 with 6 over
    const RunInfo n = r.Now(T0 + kCountdownMs);
    CHECK(n.party_level == 3);
    CHECK(n.xp == 6);
    CHECK(n.xp_need == 43);                // 18 x 24 / 10 (build-trial-xp-strength-0152: the need ramps with the level)
    CHECK(r.SetParty(2));                 // a second player in the arena at a wave start
    CHECK(r.Now(T0 + kCountdownMs).xp_need == 43);   // (level 3 keeps the need it began with)
    CHECK(r.AddXp(43) == 1);              // level 4 begins with 2
    const RunInfo f = r.Now(T0 + kCountdownMs);
    CHECK(f.party_level == 4);
    CHECK(f.xp == 6);
    CHECK(f.party_size == 2);             // (the players when level 4 began)
    CHECK(f.xp_need == 104);              // NeedFor(4, 2) = 25 x 16 / 10 x 26 / 10
    CHECK(r.SendDue(T0 + kCountdownMs + kSendGapMs));   // (a level change goes out at once)
    Run g = At(S::gather);
    CHECK(g.AddXp(1000) == 0);
    CHECK_FALSE(g.SetParty(2));          // (waves only)
    Run o = At(S::over);
    CHECK(o.AddXp(1000) == 0);
    Run m;
    RunInfo in = w;
    m.Mirror(in, T0);
    CHECK(m.AddXp(1000) == 0);            // (a guest's game never adds)
    CHECK_FALSE(m.SetParty(2));
}

TEST_CASE("design-trial-midrun-players-0152 P1: the arena's head count moves at wave starts, the next level takes it") {
    // Two in the arena at the countdown; one leaves mid-wave: the next wave start counts 1.
    Run r;
    CHECK(r.Start(T0, 7, 99, 0, 0));
    CHECK(r.Tick(T0, Party{2, 2}));
    CHECK(r.Tick(T0 + kCountdownMs, Party{2, 2}));
    const RunInfo w1 = r.Now(T0 + kCountdownMs);
    CHECK(w1.party_size == 2);
    CHECK(w1.xp_need == CoopRogueLevel::NeedFor(1, 2));
    CHECK(r.SetWave(2));
    CHECK(r.SetParty(1));
    CHECK_FALSE(r.SetParty(1));          // (no change)
    CHECK(r.Now(T0 + kCountdownMs).party_size == 1);
    CHECK(r.SetParty(0) == false);       // (clamped to 1: nobody counted is still a party of 1)
    // Level 1 began with 2: its need stays the 2-player one; level 2 takes the 1 now in the arena.
    CHECK(r.AddXp(CoopRogueLevel::NeedFor(1, 2) - 1) == 0);
    CHECK(r.Now(T0 + kCountdownMs).xp_need == CoopRogueLevel::NeedFor(1, 2));
    CHECK(r.AddXp(1) == 1);
    CHECK(r.Now(T0 + kCountdownMs).xp_need == CoopRogueLevel::NeedFor(2, 1));
    // The director's budget of wave 2 is planned with the run's party_size (PublishRun's players): 1 now.
    CHECK(CoopRogueWaves::Budget(2, 1) < CoopRogueWaves::Budget(2, 2));
}

TEST_CASE("design-trial-midrun-players-0152 P1: a host change keeps the level under way's need") {
    Run r;
    CHECK(r.Start(T0, 7, 99, 0, 0));
    CHECK(r.Tick(T0, Party{3, 3}));
    CHECK(r.Tick(T0 + kCountdownMs, Party{3, 3}));
    CHECK(r.SetWave(2));
    CHECK(r.SetParty(2));                // (one left at wave 2's start; level 1 still needs the 3-player amount)
    Run m;
    m.Mirror(r.Now(T0 + kCountdownMs), T0 + kCountdownMs);
    CHECK(m.TakeOver(T0 + kCountdownMs));
    CHECK(m.AddXp(CoopRogueLevel::NeedFor(1, 3) - 1) == 0);   // (found again from xp_need: 3, not party_size 2)
    CHECK(m.AddXp(1) == 1);
    CHECK(m.Now(T0 + kCountdownMs).xp_need == CoopRogueLevel::NeedFor(2, 2));
}

TEST_CASE("rca-trial-guest-again-0144 T3: the run's safe window: result, the way home, our own trips to the title") {
    using CoopRogue::RunState;
    using CoopRogue::TripStep;
    using CoopRogue::TripSafe;
    for (const TripStep t : {TripStep::none, TripStep::kit_to_title, TripStep::again_to_title, TripStep::back_to_title}) {
        CHECK_FALSE(TripSafe(RunState::idle, t));   // no run: every byte as before (solo story play)
        CHECK(TripSafe(RunState::result, t));
        CHECK(TripSafe(RunState::leaving, t));
        for (const RunState s : {RunState::gather, RunState::countdown, RunState::waves, RunState::over}) {
            CHECK(TripSafe(s, t) == (t != TripStep::none));
        }
    }
    CoopRogue::SetTripSafe(true);
    CHECK(CoopRogue::TripSafe());
    CoopRogue::SetTripSafe(false);
    CHECK_FALSE(CoopRogue::TripSafe());
}

TEST_CASE("rca-trial-stale-run-rejoin-0144: an owner whose session names another host (OwnerUnderHost)") {
    using CoopRogue::OwnerUnderHost;
    using CoopRogue::RunInfo;
    using CoopRogue::RunState;
    using CoopRogue::UnderHost;
    using CoopRogue::kOtherHostMs;
    RunInfo ours;
    ours.state = RunState::waves;
    ours.run_id = 41;
    RunInfo other = ours;
    other.run_id = 42;
    const RunInfo cleared{};   // (the host's cleared value: idle)
    const std::optional<RunInfo> none;
    const RunState on[] = {RunState::gather, RunState::countdown, RunState::waves, RunState::over, RunState::result};
    for (const RunState s : on) {
        // reconnecting (no connection), no host known, or we host: today's rules (the run goes on)
        CHECK(OwnerUnderHost(true, s, false, 2, 1, none, 41, 99999) == UnderHost::none);
        CHECK(OwnerUnderHost(true, s, false, 2, 1, other, 41, 99999) == UnderHost::none);
        CHECK(OwnerUnderHost(true, s, true, 0, 1, none, 41, 99999) == UnderHost::none);
        CHECK(OwnerUnderHost(true, s, true, 1, 1, none, 41, 99999) == UnderHost::none);
        CHECK(OwnerUnderHost(true, s, true, 1, 1, other, 41, 99999) == UnderHost::none);
        // another host, no value (or its cleared one): wait, then our run ends
        CHECK(OwnerUnderHost(true, s, true, 2, 1, none, 41, 0) == UnderHost::wait);
        CHECK(OwnerUnderHost(true, s, true, 2, 1, none, 41, kOtherHostMs - 1) == UnderHost::wait);
        CHECK(OwnerUnderHost(true, s, true, 2, 1, none, 41, kOtherHostMs) == UnderHost::end);
        CHECK(OwnerUnderHost(true, s, true, 2, 1, cleared, 41, 0) == UnderHost::wait);
        CHECK(OwnerUnderHost(true, s, true, 2, 1, cleared, 41, kOtherHostMs) == UnderHost::end);
        // it runs our run (it took it over while we were gone): we follow; another run of its own: ours ends
        CHECK(OwnerUnderHost(true, s, true, 2, 1, ours, 41, 0) == UnderHost::follow);
        CHECK(OwnerUnderHost(true, s, true, 2, 1, other, 41, 0) == UnderHost::end);
        // a mirror (a guest's run): its own rules (the 10 s rule, migration), never this one
        CHECK(OwnerUnderHost(false, s, true, 2, 1, none, 41, 99999) == UnderHost::none);
        CHECK(OwnerUnderHost(false, s, true, 2, 1, other, 41, 0) == UnderHost::none);
    }
    // no run, or our way home already under way: nothing to end
    CHECK(OwnerUnderHost(true, RunState::idle, true, 2, 1, none, 0, 99999) == UnderHost::none);
    CHECK(OwnerUnderHost(true, RunState::idle, true, 2, 1, other, 0, 0) == UnderHost::none);
    CHECK(OwnerUnderHost(true, RunState::leaving, true, 2, 1, none, 41, 99999) == UnderHost::none);
    CHECK(OwnerUnderHost(true, RunState::leaving, true, 2, 1, other, 41, 0) == UnderHost::none);
}


// ---- fix-trial-clock-in-hold-0145: the run's clock is the owner's game clock (CoopGameClock: one step per game frame,
// at most kMostPerFrameMs), so a stall of the owner (a load, a frozen window, a held game) pauses the run for everyone;
// a guest mirrors the owner's value; the link's watches (the 10 s rule) stay on the wall. ----
namespace {

using CoopRogueDirector::WaveAt;
constexpr std::uint64_t kFrameMs = 33;   // (the game's 30 frames a second, lichii/hook/coop_frame_clock.h)

// One game: its wall and its game clock (as hookshot's CoopGameClock::NoteFrame steps it at each calc frame).
struct Game {
    std::uint64_t wall = T0;
    CoopGameClock::Clock clock;
    Game() { clock.Frame(wall); }
    std::uint64_t Run() const { return clock.Now(wall); }   // the module's RunMs()
    void Frame(std::uint64_t gap_ms) {
        wall += gap_ms;
        clock.Frame(wall);
    }
    void Play(std::uint64_t ms, std::uint64_t frame_ms = kFrameMs) {
        for (const std::uint64_t end = wall + ms; wall < end;) Frame(frame_ms);
    }
};

// An owner's run brought into its waves on the game's clock; the wall when wave 1 began.
std::uint64_t ToWaves(Game& g, Run& r) {
    REQUIRE(r.Start(g.Run(), 7, 99, 0, 0));
    REQUIRE(r.Tick(g.Run(), Party{1, 1}));
    while (r.State() == S::countdown) {
        g.Frame(kFrameMs);
        r.Tick(g.Run(), Party{1, 1});
    }
    REQUIRE(r.State() == S::waves);
    return g.wall;
}

}  // namespace

TEST_CASE("fix-trial-clock-in-hold-0145: a 3-min stall of the owner between two frames does not jump the wave") {
    Game host;
    Run r;
    ToWaves(host, r);
    host.Play(20000);   // 20 s of wave 1
    const std::uint32_t before = r.Now(host.Run()).elapsed_ms;
    CHECK(WaveAt(before) == 1);
    host.Frame(180000);   // run 18: the game held ~3 min (a long load, a frozen window: the same gap)
    const std::uint32_t after = r.Now(host.Run()).elapsed_ms;
    CHECK(after - before <= CoopGameClock::kMostPerFrameMs);   // (the stall counts as one frame)
    CHECK(WaveAt(after) == 1);                                 // was wave 7 on the wall clock
    {   // (review-0144-if: the cause, run 18: the same run fed the WALL, as the module did before, jumps the waves)
        Game w;
        Run on_wall;
        REQUIRE(on_wall.Start(w.wall, 9, 99, 0, 0));
        REQUIRE(on_wall.Tick(w.wall, Party{1, 1}));
        while (on_wall.State() == S::countdown) {
            w.Frame(kFrameMs);
            on_wall.Tick(w.wall, Party{1, 1});
        }
        w.Play(20000);
        CHECK(WaveAt(on_wall.Now(w.wall).elapsed_ms) == 1);
        w.Frame(180000);
        CHECK(WaveAt(on_wall.Now(w.wall).elapsed_ms) >= 7);   // (wave 1 -> 7: the stall counted as play)
    }
    // Its state times stand too: a countdown or the over's 3 s are not used up by a stall.
    Game h2;
    Run c;
    REQUIRE(c.Start(h2.Run(), 8, 1, 0, 0));
    REQUIRE(c.Tick(h2.Run(), Party{1, 1}));   // countdown
    h2.Frame(180000);
    CHECK_FALSE(c.Tick(h2.Run(), Party{1, 1}));
    CHECK(c.Now(h2.Run()).state_left_ms >= kCountdownMs - CoopGameClock::kMostPerFrameMs);
    // The run's time a stall leaves out: the summary's time is the game's time of the run.
    host.Play(10000);
    CHECK(r.Now(host.Run()).elapsed_ms <= 30000 + 2 * CoopGameClock::kMostPerFrameMs);
}

TEST_CASE("fix-trial-clock-in-hold-0145: a guest's stall changes nothing, it mirrors the owner's value") {
    Game host, guest;
    guest.wall = host.wall + 777777;   // (another PC: any base)
    guest.clock = CoopGameClock::Clock{};
    guest.clock.Frame(guest.wall);
    Run h, g;
    ToWaves(host, h);
    host.Play(15000);
    g.Mirror(*UnpackRun(PackRun(h.Now(host.Run()))), guest.Run(), guest.wall);
    CHECK(g.Now(guest.Run()).elapsed_ms == h.Now(host.Run()).elapsed_ms);
    // The guest's game is held 3 min while the owner plays on.
    host.Play(180000);
    guest.Frame(180000);
    // Its own view ran on one frame at most: the owner's run did not move for it.
    CHECK(g.Now(guest.Run()).elapsed_ms <= 15000 + CoopGameClock::kMostPerFrameMs + kFrameMs);
    // The owner's run is the owner's: 3 min of play went by in it (wave 7), the guest's stall changed nothing there.
    CHECK(WaveAt(h.Now(host.Run()).elapsed_ms) == WaveAt(195000));
    // Back, the guest takes the owner's value as it is (the next 1 s send).
    g.Mirror(*UnpackRun(PackRun(h.Now(host.Run()))), guest.Run(), guest.wall);
    CHECK(g.Now(guest.Run()).elapsed_ms == h.Now(host.Run()).elapsed_ms);
}

TEST_CASE("fix-trial-clock-in-hold-0145: normal play: the waves come at the same times as on the wall clock") {
    for (const std::uint64_t frame : {std::uint64_t{33}, std::uint64_t{17}, std::uint64_t{50}, std::uint64_t{100}}) {
        Game host;
        Run r;
        const std::uint64_t w0 = ToWaves(host, r);
        std::uint16_t wave = 1;
        for (int i = 0; i < 6000; ++i) {   // (at 33 ms: 200 s, waves 1-7)
            host.Frame(frame);
            const std::uint32_t e = r.Now(host.Run()).elapsed_ms;
            const std::uint64_t wall_e = host.wall - w0;
            CHECK(wall_e - e <= CoopGameClock::kMostPerFrameMs);   // (within one frame cap of the wall's count)
            if (WaveAt(e) != wave) {
                wave = WaveAt(e);
                CHECK(WaveAt(static_cast<std::uint32_t>(wall_e)) == wave);
            }
        }
        CHECK(wave >= 3);
    }
    // A host under 10 fps (200 ms frames): its run goes at its game's pace (100 ms a frame: half the wall's).
    Game slow;
    Run r;
    ToWaves(slow, r);
    slow.Play(60000, 200);
    CHECK(r.Now(slow.Run()).elapsed_ms == 30000);
}

TEST_CASE("fix-trial-clock-in-hold-0145: the 10 s rule watches the link on the wall, not the run's clock") {
    RunInfo host;
    host.state = S::waves;
    host.run_id = 5;
    host.wave = 2;
    Run g;
    g.Mirror(host, 400, 1000);   // (run clock 400, wall 1000)
    CHECK_FALSE(g.HostLost(1000 + kNoHostMs - 1));
    CHECK(g.HostLost(1000 + kNoHostMs));   // (the guest's game held: its run clock stood, the wall did not)
    g.Mirror(host, 450, 20000);   // heard again
    CHECK_FALSE(g.HostLost(20000 + kNoHostMs - 1));
    CHECK(g.Now(450).elapsed_ms == 50);   // (the same value read again: counted from when it first came)
    CHECK(g.Now(450 + 2000).elapsed_ms == 2050);   // (runs on by the run clock)
}
