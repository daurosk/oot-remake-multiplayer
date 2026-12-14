// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the run (lichii/hook/coop_rogue_run.h; reports/design-rogue-core.md 4.1, P1a): every transition
// of 4.1 by table, the StartProblem table, trial_run / trial_me round trips + bad bytes, the clock run on from a stale
// value, and trial_run's send rule.
#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "coop_rogue_records.h"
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

TEST_CASE("rogue run: interplay table (design 4.6)") {
    using CoopRogue::InRun;
    using CoopRogue::Mode;
    for (const Mode m : {Mode::difficulty, Mode::pvp, Mode::hv, Mode::race, Mode::pause_world, Mode::party_wait,
                         Mode::teleport, Mode::resync, Mode::form_swap}) {
        CHECK(CoopRogue::Interplay(m, false, false) == InRun::unchanged);   // no run: every mode as before
        CHECK(CoopRogue::Interplay(m, false, true) == InRun::unchanged);
    }
    CHECK(CoopRogue::Interplay(Mode::difficulty, true, true) == InRun::ignored);
    CHECK(CoopRogue::Interplay(Mode::pvp, true, true) == InRun::off);
    CHECK(CoopRogue::Interplay(Mode::hv, true, false) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::race, true, true) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::teleport, true, true) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::resync, true, true) == InRun::refused);
    CHECK(CoopRogue::Interplay(Mode::form_swap, true, false) == InRun::refused);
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
