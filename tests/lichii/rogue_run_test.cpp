// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the run (lichii/hook/coop_rogue_run.h; reports/design-rogue-core.md 4.1, P1a): every transition
// of 4.1 by table, the StartProblem table, trial_run / trial_me round trips + bad bytes, the clock run on from a stale
// value, and trial_run's send rule.
#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "coop_rogue_run.h"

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
        {[](StartAsk& a) { a.split_seat = true; }, "Not with a split-screen player in."},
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

TEST_CASE("rogue run: trial_me round trip and bad bytes") {
    const MeInfo m{Phase::in_arena, 513, 3, 2};
    const Bytes b = PackMe(m);
    REQUIRE(b.size() == kMeWireSize);
    CHECK(b == Bytes{1, 2, 0x01, 0x02, 3, 2, 0, 0});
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
    CHECK(w.xp_need == 6);   // NeedFor(1, 1), set when the countdown began
    r.Sent(T0 + kCountdownMs);
    CHECK(r.AddXp(5, 1) == 0);
    CHECK(r.Now(T0 + kCountdownMs).xp == 5);
    CHECK(r.AddXp(0, 1) == 0);
    CHECK(r.AddXp(1 + 11 + 3, 1) == 2);   // 6 to leave L1, 11 to leave L2: level 3 with 3 over
    const RunInfo n = r.Now(T0 + kCountdownMs);
    CHECK(n.party_level == 3);
    CHECK(n.xp == 3);
    CHECK(n.xp_need == 18);
    CHECK(r.AddXp(18, 2) == 1);           // a second player now: level 4 begins with 2
    const RunInfo f = r.Now(T0 + kCountdownMs);
    CHECK(f.party_level == 4);
    CHECK(f.xp == 3);
    CHECK(f.party_size == 2);             // (the players when level 4 began)
    CHECK(f.xp_need == 40);               // NeedFor(4, 2) = 25 x 16 / 10
    CHECK(r.SendDue(T0 + kCountdownMs + kSendGapMs));   // (a level change goes out at once)
    Run g = At(S::gather);
    CHECK(g.AddXp(100, 1) == 0);
    Run o = At(S::over);
    CHECK(o.AddXp(100, 1) == 0);
    Run m;
    RunInfo in = w;
    m.Mirror(in, T0);
    CHECK(m.AddXp(100, 1) == 0);          // (a guest's game never adds)
}
