// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "coop_ganon_helpers.h"
#include "coop_gohma_brood.h"
#include "coop/protocol/spawn_guard.hpp"

using namespace CoopGanonHelpers;

namespace {
float Flat(const Point& a, const Point& b) { return std::hypot(a[0] - b[0], a[2] - b[2]); }

// One game of the fight: he stands in the middle, `players` in a circle round him; what is asked for is there at once.
struct Fight {
    Helpers h;
    Look look;
    std::vector<Helpers::Seen> seen;
    std::map<std::uint64_t, std::uint64_t> live;
    std::vector<std::pair<std::uint64_t, Kind>> came;  // when, what
    std::uint64_t now = 100'000;
    unsigned drops = 0, goes = 0, anew = 0;
    bool obey = true;    // one told to go is gone
    bool follow = true;  // they walk at the first player

    explicit Fight(unsigned players) {
        look.on = look.ours = look.here = look.fresh = true;
        look.body = 77;
        Players(players);
        // They have walked the arena before.
        for (float x = -24.0f; x <= 24.0f; x += 1.5f) {
            for (float z = -24.0f; z <= 24.0f; z += 1.5f) ground.push_back({x, 0.0f, z});
        }
    }
    std::vector<Point> ground;
    void Players(unsigned n) {
        look.players = n;
        look.up.clear();
        for (unsigned i = 0; i < n; ++i) {
            const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(n);
            look.up.push_back({6.0f * std::cos(a), 0.0f, 6.0f * std::sin(a)});
        }
        look.all = look.up;
    }
    unsigned Count(Kind k) const {
        return static_cast<unsigned>(std::count_if(seen.begin(), seen.end(), [k](const auto& s) { return s.kind == k; }));
    }
    Helpers::Did Step(std::uint64_t ms = 100) {
        now += ms;
        const auto did = h.Walk(look, seen, now, now);
        goes += static_cast<unsigned>(did.go.size());
        anew += static_cast<unsigned>(did.anew.size());
        if (obey) {
            for (const auto a : did.go) std::erase_if(seen, [a](const auto& s) { return s.address == a; });
        }
        for (const auto& m : h.All()) {
            if (m.address != 0) continue;
            CHECK(Flat(m.at, look.at) >= kNumbers.clear_least_m);
            for (const auto& p : look.all) CHECK(Flat(m.at, p) >= kNumbers.clear_least_m);
            live[m.key] = 1000 + m.key;
            seen.push_back({1000 + m.key, m.kind, m.at, false, true});
            came.push_back({now, m.kind});
            drops += m.drops ? 1u : 0u;
        }
        h.Bind(live);
        std::vector<std::uint64_t> actors;
        for (const auto& s : seen) actors.push_back(s.address);
        h.Keep(actors);
        if (follow && !look.up.empty()) {
            for (auto& s : seen) s.at = look.up.front();
        }
        return did;
    }
    void Run(std::uint64_t ms) {
        for (std::uint64_t t = 0; t < ms; t += 100) Step();
    }
    // The players walk about, then his first down comes and goes.
    // The ground is known, the fight not open yet.
    void WalkAbout() {
        const auto up = look.up;
        const bool event = std::exchange(look.event, true);
        for (const Point& p : ground) {
            look.up = {p};
            Step(10);
        }
        look.up = up;
        look.event = event;
        CHECK(came.empty());
    }
    void Begin() {
        WalkAbout();
        look.closed = false;
        Run(5'000);
        CHECK(came.empty());
        look.closed = true;
    }
};
}  // namespace

TEST_CASE("ganon helpers: how many by the players, and none for one player or with the option off") {
    for (const Stage s : {Stage::tail, Stage::arms, Stage::eye}) {
        CHECK(For(true, 1, s) == Amounts{});
        CHECK(For(false, 4, s) == Amounts{});
        CHECK(For(true, 40, s) == For(true, 16, s));
        for (unsigned p = 2; p <= 16; ++p) {
            const Amounts a = For(true, p, s), less = For(true, p - 1, s);
            CHECK(a.stalfos + a.redead + a.keese <= kMostAlive);
            CHECK(a.stalfos >= less.stalfos);
            CHECK(a.redead >= less.redead);
            CHECK(a.keese >= less.keese);
        }
    }
    CHECK(For(true, 2, Stage::tail) == Amounts{0, 0, 6});
    CHECK(For(true, 4, Stage::tail) == Amounts{0, 0, 9});
    CHECK(For(true, 8, Stage::tail) == Amounts{0, 0, 14});
    CHECK(For(true, 16, Stage::tail) == Amounts{0, 0, 22});
    CHECK(For(true, 2, Stage::arms) == Amounts{3, 0, 0});
    CHECK(For(true, 4, Stage::arms) == Amounts{4, 0, 0});
    CHECK(For(true, 8, Stage::arms) == Amounts{8, 0, 0});
    CHECK(For(true, 16, Stage::arms) == Amounts{14, 0, 0});
    CHECK(For(true, 2, Stage::eye) == Amounts{2, 1, 4});
    CHECK(For(true, 4, Stage::eye) == Amounts{3, 2, 6});
    CHECK(For(true, 8, Stage::eye) == Amounts{6, 3, 10});
    CHECK(For(true, 16, Stage::eye) == Amounts{12, 4, 10});
    // The server lets one game have that many alive outside a Trial.
    CHECK(coop::protocol::spawn_guard::LimitsFor(coop::protocol::spawn_guard::Kind::enemy, false).live > kMostAlive);
}

TEST_CASE("ganon helpers: tail stage: Keese after his first down, the next wave 15 s after the last of one is gone") {
    for (const unsigned players : {2u, 4u, 16u}) {
        CAPTURE(players);
        const unsigned all = For(true, players, Stage::tail).keese;
        Fight f(players);
        f.Begin();
        f.Run(1'500);
        CHECK(f.came.empty());  // (he is only just up)
        f.Run(25'000);
        CHECK(f.Count(Kind::keese) == all);
        CHECK(f.seen.size() == all);
        CHECK(f.drops == 1);
        // Not filled up while one of them is there.
        f.seen.resize(1);
        f.came.clear();
        f.Run(60'000);
        CHECK(f.came.empty());
        // The last one is gone: 15 s for the light arrows, then all of them.
        f.seen.clear();
        f.Run(kNumbers.keese_gap_ms - 200);
        CHECK(f.came.empty());
        f.Run(25'000);
        CHECK(f.Count(Kind::keese) == all);
        CHECK(f.drops == 2);
    }
}

TEST_CASE("ganon helpers: a wave due while he is down comes once he is up") {
    Fight f(2);
    f.Begin();
    f.Run(20'000);
    f.seen.clear();
    f.look.closed = false;
    f.came.clear();
    f.Run(100'000);
    CHECK(f.came.empty());
    f.look.closed = true;
    f.Run(1'500);
    CHECK(f.came.empty());
    f.Run(12'000);
    CHECK(f.Count(Kind::keese) == 6);
}

TEST_CASE("ganon helpers: arms stage: Stalfos only, filled up every 70 s, the Keese go and leave nothing") {
    Fight f(4);
    f.Begin();
    f.Run(20'000);
    CHECK(f.Count(Kind::keese) == 9);
    f.came.clear();
    f.obey = false;
    f.look.body = 79;
    f.look.fresh = false;
    f.look.stage = Stage::arms;
    f.Step();
    for (const auto& s : f.seen) CHECK(f.h.Told(s.address));
    f.obey = true;
    f.Run(kNumbers.second_half_ms - 500);
    CHECK(f.seen.empty());
    CHECK(f.came.empty());
    f.Run(8'000);
    CHECK(f.Count(Kind::stalfos) == 4);
    CHECK(f.seen.size() == 4);
    f.seen.resize(2);
    f.came.clear();
    f.Run(40'000);
    CHECK(f.came.empty());
    f.Run(40'000);
    CHECK(f.Count(Kind::stalfos) == 4);
    CHECK(f.seen.size() == 4);
}

TEST_CASE("ganon helpers: his sword moment brings the Stalfos at once") {
    Fight f(2);
    f.Begin();
    f.Run(20'000);
    f.look.fresh = false;
    f.look.stage = Stage::arms;
    f.Run(30'000);
    f.seen.clear();
    f.came.clear();
    f.Run(5'000);
    CHECK(f.came.empty());  // (the next ones are due 70 s after the last)
    f.look.rush = true;
    f.Run(5'000);
    CHECK(f.Count(Kind::stalfos) == For(true, 2, Stage::arms).stalfos);
}

TEST_CASE("ganon helpers: eye stage: all three as it begins, a fresh wave after each down, what is missing every 35 s") {
    Fight f(4);
    f.Begin();
    f.seen.clear();
    f.look.body = 79;
    f.look.fresh = false;
    f.look.stage = Stage::arms;
    f.Run(20'000);
    CHECK(f.Count(Kind::stalfos) == 4);
    f.look.stage = Stage::eye;
    f.Run(25'000);
    CHECK(f.Count(Kind::stalfos) == 4);  // (one more than this stage brings: it stays)
    CHECK(f.Count(Kind::redead) == 2);
    CHECK(f.Count(Kind::keese) == 6);
    for (int down = 0; down < 2; ++down) {
        f.look.stage = Stage::arms;  // (his phase not read for a moment: no new stage)
        f.Step();
        f.look.stage = Stage::eye;
        f.seen.clear();
        f.came.clear();
        f.Run(36'000);
        CHECK_FALSE(f.came.empty());
        f.Run(20'000);
        CHECK(f.Count(Kind::stalfos) == 3);
        CHECK(f.Count(Kind::redead) == 2);
        CHECK(f.Count(Kind::keese) == 6);
        f.came.clear();
        f.Run(100'000);
        CHECK(f.came.empty());  // (none is missing)
        f.seen.clear();
        f.look.closed = false;
        f.Run(7'000);
        CHECK(f.came.empty());
        f.look.closed = true;
        f.Run(25'000);
        CHECK(f.Count(Kind::stalfos) == 3);
        CHECK(f.Count(Kind::redead) == 2);
        CHECK(f.Count(Kind::keese) == 6);
    }
}

TEST_CASE("ganon helpers: all go when he dies, when the option goes off and when one player is left") {
    for (int why = 0; why < 3; ++why) {
        CAPTURE(why);
        Fight f(2);
        f.Begin();
        f.Run(50'000);
        CHECK(f.seen.size() == 6);
        if (why == 0) {
            f.look.here = false;
            f.look.dead = true;
        } else if (why == 1) {
            f.look.on = false;
        } else {
            f.Players(1);
        }
        f.Run(4'000);
        CHECK(f.seen.empty());
        CHECK(f.h.Over());
        f.came.clear();
        f.Run(100'000);
        CHECK(f.came.empty());
    }
}

TEST_CASE("ganon helpers: a new try starts the clock again, his second half does not") {
    Fight f(2);
    f.Begin();
    f.Run(20'000);
    CHECK(f.seen.size() == 6);
    f.seen.clear();
    f.came.clear();
    f.look.body = 78;  // a new try: none before the fight is open a while
    f.Run(kNumbers.first_ms - 200);
    CHECK(f.came.empty());
    f.Begin();
    f.Run(20'000);
    f.seen.clear();
    f.look.body = 79;
    f.look.fresh = false;
    f.look.stage = Stage::arms;
    f.came.clear();
    f.Run(30'000);
    CHECK(f.came.size() == 3);
    // And the next try has its Keese again, not at once.
    f.seen.clear();
    f.look.body = 80;
    f.look.fresh = true;
    f.look.stage = Stage::tail;
    f.came.clear();
    f.Run(kNumbers.first_ms - 200);
    CHECK(f.came.empty());
    f.Run(20'000);
    CHECK(f.Count(Kind::keese) == 6);
}

TEST_CASE("ganon helpers: the first Keese come 10 s after the fight is open, without any down") {
    Fight f(2);
    f.look.closed = true;
    f.WalkAbout();
    f.look.event = true;  // his intro
    f.Run(60'000);
    CHECK(f.came.empty());
    f.look.event = false;
    f.Run(kNumbers.first_ms - 200);
    CHECK(f.came.empty());
    f.Run(20'000);
    CHECK(f.Count(Kind::keese) == 6);
    // One player alone in between: the time starts again with the second one.
    Fight g(2);
    g.look.closed = true;
    g.WalkAbout();
    g.Players(1);
    g.Run(60'000);
    g.Players(2);
    g.Run(kNumbers.first_ms - 200);
    CHECK(g.came.empty());
    g.Run(20'000);
    CHECK(g.Count(Kind::keese) == 6);
}

TEST_CASE("ganon helpers: a game that first sees his second half, with no opening, has its waves") {
    for (const Stage stage : {Stage::arms, Stage::eye}) {
        CAPTURE(static_cast<int>(stage));
        Fight f(2);
        f.look.closed = true;
        f.look.fresh = false;
        f.WalkAbout();
        f.look.stage = stage;
        f.Run(30'000);
        CHECK(f.Count(Kind::stalfos) == For(true, 2, stage).stalfos);
    }
}

TEST_CASE("ganon helpers: a new try with him at the same address starts the clock again") {
    Fight f(2);
    f.Begin();
    f.Run(20'000);
    CHECK(f.seen.size() == 6);
    f.look.here = false;
    f.seen.clear();
    f.Run(3'000);
    f.look.here = true;
    f.came.clear();
    f.Run(kNumbers.first_ms - 200);
    CHECK(f.came.empty());  // (the clock started again)
    f.Run(20'000);
    CHECK_FALSE(f.came.empty());
    f.seen.clear();
    f.came.clear();
    f.look.closed = false;
    f.Run(5'000);
    f.look.closed = true;
    f.Run(12'000);  // (15 s after the last Keese)
    CHECK_FALSE(f.came.empty());
}

TEST_CASE("ganon helpers: another game's helpers keep our clock, so a new owner makes no wave twice") {
    Fight a(2), b(2);
    b.look.ours = false;
    a.Begin();
    b.Begin();
    b.look.fresh = false;
    for (int i = 0; i < 300; ++i) {
        a.Step();
        b.seen = a.seen;
        for (auto& s : b.seen) s.ours = false;
        b.Step();
    }
    CHECK(a.seen.size() == 6);
    CHECK(b.h.All().empty());
    // The owner is gone: ours now.
    b.look.ours = true;
    for (auto& s : b.seen) s.ours = true;
    b.came.clear();
    b.Run(3'000);
    CHECK(b.came.empty());
    b.Run(60'000);
    CHECK(b.came.empty());
    b.seen.clear();
    b.Run(14'000);
    CHECK(b.came.empty());
    b.Run(12'000);
    CHECK(b.Count(Kind::keese) == 6);
}

TEST_CASE("ganon helpers: a Keese that reaches nobody is given another player, then it goes") {
    Fight f(2);
    f.Begin();
    f.Run(50'000);
    REQUIRE(f.Count(Kind::keese) == 6);
    f.follow = false;
    for (auto& s : f.seen) s.at = {40.0f, 2.0f, 40.0f};
    f.goes = f.anew = 0;
    f.Run(8'500);
    CHECK(f.anew == 6);
    CHECK(f.goes == 0);
    f.Run(10'500);
    CHECK(f.goes >= 6);
}

TEST_CASE("ganon helpers: one told to go that stays is told again, and leaves nothing") {
    Fight f(2);
    f.Begin();
    f.Run(20'000);
    REQUIRE(f.seen.size() == 6);
    f.obey = false;
    f.goes = 0;
    f.look.on = false;
    f.Step();
    CHECK(f.goes == 6);
    CHECK(f.h.Told(f.seen[0].address));
    CHECK_FALSE(f.h.ToldAgain(f.seen[0].address));
    f.Run(1'000);
    CHECK(f.goes == 6);
    f.Run(1'500);
    CHECK(f.goes == 12);
    CHECK(f.h.ToldAgain(f.seen[0].address));  // (its life is taken off now, not by a hit)
}

TEST_CASE("ganon helpers: at most three Keese for each player who is up, none with nobody up") {
    Fight f(4);
    f.Begin();
    f.Run(50'000);
    CHECK(f.Count(Kind::keese) == 9);
    f.look.up.resize(1);
    f.Run(1'000);
    CHECK(f.Count(Kind::keese) == 3);
    f.look.up.clear();
    f.seen.clear();
    f.came.clear();
    f.Run(100'000);
    CHECK(f.came.empty());
}

TEST_CASE("ganon helpers: no known ground, no helper, and none in a ring") {
    Fight f(2);
    f.look.closed = false;
    f.Run(1'000);
    f.look.closed = true;
    f.Run(30'000);
    CHECK(f.came.empty());  // (the players never left their places: nothing is 5 m from them)

    Fight g(2);
    g.look.rings = {{20.0f, 0.0f, 0.0f}};
    g.Begin();
    bool in = false;
    for (int i = 0; i < 1'000; ++i) {
        g.Step();
        for (const auto& m : g.h.All()) in = in || Flat(m.at, g.look.rings[0]) < kNumbers.ring_m;
    }
    CHECK_FALSE(g.came.empty());
    CHECK_FALSE(in);
}

TEST_CASE("ganon helpers: sixteen players get the whole table") {
    Fight f(16);
    f.Begin();
    f.seen.clear();
    f.look.fresh = false;
    f.look.stage = Stage::eye;
    f.Run(60'000);
    CHECK(f.Count(Kind::stalfos) == 12);
    CHECK(f.Count(Kind::redead) == 4);
    CHECK(f.Count(Kind::keese) == 10);
}

TEST_CASE("ganon helpers: a second Keese's dive at the same player waits a second, a dive that runs goes on") {
    constexpr std::int32_t kFly = 1, kDive = Dives::kDive;
    Dives d;
    CHECK_FALSE(d.Any());
    CHECK_FALSE(d.Holds(11, kDive, kFly, 900));
    std::vector<Dives::Keese> keese{{1, 11, std::uint8_t{1}, true, false},
                                    {2, 12, std::uint8_t{1}, true, false},
                                    {3, 13, std::uint8_t{2}, true, false},
                                    {4, 14, std::nullopt, true, false},
                                    {5, 15, std::uint8_t{2}, false, false}};
    d.Walk(keese, 1'000);
    CHECK(d.Any());
    CHECK_FALSE(d.Holds(11, kDive, kFly, 1'000));
    CHECK(d.Holds(12, kDive, kFly, 1'000));
    CHECK_FALSE(d.Holds(13, kDive, kFly, 1'000));    // another player
    CHECK_FALSE(d.Holds(14, kDive, kFly, 1'000));    // nobody known
    CHECK_FALSE(d.Holds(12, kFly, kFly, 1'000));     // no dive
    CHECK_FALSE(d.Holds(11, kDive, kDive, 1'500));   // it runs: asked on every frame
    CHECK(d.Holds(12, kDive, kFly, 1'999));
    CHECK_FALSE(d.Holds(12, kDive, kFly, 2'000));    // counted from the start of the first
    CHECK(d.Holds(11, kDive, kFly, 2'500));
    CHECK(d.Held() == 3);
    // One another game runs dives at player 2: ours waits, from the moment it is seen, however long it dives.
    keese[4].diving = true;
    d.Walk(keese, 5'000);
    d.Walk(keese, 5'500);
    CHECK(d.Holds(13, kDive, kFly, 5'900));
    CHECK_FALSE(d.Holds(15, kDive, kFly, 5'900));    // not ours: its own game judges it
    CHECK_FALSE(d.Holds(13, kDive, kFly, 6'000));
    // It is given another player, and the fight ends.
    keese[2].player = std::uint8_t{1};
    d.Walk(keese, 6'100);
    CHECK_FALSE(d.Holds(11, kDive, kFly, 6'200));
    CHECK(d.Holds(13, kDive, kFly, 6'300));
    d.Walk({}, 6'400);
    CHECK_FALSE(d.Any());
    CHECK_FALSE(d.Holds(13, kDive, kFly, 6'500));
}

namespace {
// Another game of the same fight: it sees what `a` has, all of it the other's.
struct Other {
    Fight b;
    explicit Other(const Fight& a) : b(a.look.players) {
        b.look.ours = false;
        b.Begin();
    }
    void Copy(const Fight& a) {
        b.seen = a.seen;
        for (auto& s : b.seen) s.ours = false;
    }
};
}  // namespace

TEST_CASE("ganon helpers: one another game takes off for its leash leaves nothing here either, one beaten by a hit may") {
    Fight a(2);
    a.Begin();
    Other o(a);
    a.Run(50'000);
    REQUIRE(a.Count(Kind::keese) == 6);
    a.follow = o.b.follow = false;
    a.look.closed = o.b.look.closed = false;  // (no wave comes in the middle)
    for (auto& s : a.seen) s.at = a.look.up.front();
    const std::uint64_t near = a.seen[0].address, far = a.seen[1].address;
    a.seen[1].at = {40.0f, 2.0f, 40.0f};
    bool went = false;
    for (int i = 0; i < 400 && !went; ++i) {
        o.Copy(a);
        o.b.Step();
        CHECK_FALSE(o.b.h.Told(near));
        if (i < 100) CHECK_FALSE(o.b.h.Told(far));  // (long before it is due)
        a.Step();
        went = std::none_of(a.seen.begin(), a.seen.end(), [far](const auto& s) { return s.address == far; });
    }
    REQUIRE(went);
    // Here it lies dead now: known since before it died, and as long as it is there.
    for (auto& s : o.b.seen) s.dead = s.address == far || s.address == near;
    for (int i = 0; i < 20; ++i) o.b.Step();
    CHECK(o.b.h.Told(far));
    CHECK_FALSE(o.b.h.Told(near));  // (a player beat it)
    std::erase_if(o.b.seen, [far](const auto& s) { return s.address == far; });
    o.b.Step();
    CHECK_FALSE(o.b.h.Told(far));
}

TEST_CASE("ganon helpers: at the end of the fight another game's leave nothing here, also when they die in the same walk") {
    for (const bool same_walk : {false, true}) {
        CAPTURE(same_walk);
        Fight a(2);
        a.Begin();
        Other o(a);
        a.Run(20'000);
        REQUIRE(a.seen.size() == 6);
        o.Copy(a);
        o.b.Step();
        CHECK_FALSE(o.b.h.Told(a.seen[0].address));
        o.b.look.here = false;
        o.b.look.dead = true;
        for (auto& s : o.b.seen) s.dead = same_walk;
        o.b.Step();
        CHECK(o.b.h.Told(a.seen[0].address));
        CHECK(o.b.h.Told(a.seen[1].address));
        CHECK(o.b.goes == 0);  // (theirs to take off)
    }
}

TEST_CASE("ganon helpers: a Keese too many after a player went down leaves nothing in the other games") {
    Fight a(4);
    a.Begin();
    Other o(a);
    a.Run(50'000);
    REQUIRE(a.Count(Kind::keese) == 9);
    o.Copy(a);
    o.b.Step();
    std::vector<std::uint64_t> keese;
    for (const auto& s : a.seen) {
        if (s.kind == Kind::keese) keese.push_back(s.address);
    }
    for (const auto k : keese) CHECK_FALSE(o.b.h.Told(k));
    o.b.look.up.resize(1);
    const auto few = [&](std::uint64_t a) { return std::find(keese.begin(), keese.begin() + 6, a) != keese.begin() + 6; };
    for (auto& s : o.b.seen) s.dead = few(s.address);  // (both words in one walk)
    o.b.Step();
    CHECK(o.b.h.Told(keese[0]));
    CHECK(o.b.h.Told(keese[1]));
    o.b.Step();
    CHECK(o.b.h.Told(keese[0]));        // (they still lie there)
    CHECK_FALSE(o.b.h.Told(keese[6]));  // three are left: these stay, and may be beaten
}

TEST_CASE("ganon helpers: who a ReDead holds is the player at its attack") {
    const std::vector<std::pair<std::uint8_t, Point>> players{{0, {0, 0, 0}}, {2, {1.0f, 0, 0}}, {3, {9.0f, 0, 0}}, {40, {0, 0, 0}}};
    CHECK(Held({}, players) == 0);
    CHECK(Held({{1.5f, 0, 0}}, players) == 0b101u);
    CHECK(Held({{10.0f, 0, 0}}, players) == 0b1000u);
    CHECK(Held({{5.0f, 0, 0}}, players) == 0);
    CHECK(Held({{9.0f, 6.0f, 0}}, players) == 0);
}

TEST_CASE("ganon helpers: a game that never met him ends nobody's, its own neither (fix-ganon-intro-guest-black-0152)") {
    Fight a(2);
    a.Begin();
    a.Run(20'000);
    REQUIRE(a.seen.size() == 6);
    // The other game is in his intro: no Ganon on its walk. It sees the helpers, then is given them.
    Fight b(2);
    b.look.on = b.look.ours = b.look.here = b.look.fresh = false;
    b.seen = a.seen;
    for (auto& s : b.seen) s.ours = false;
    b.Run(5'000);
    CHECK_FALSE(b.h.Over());
    CHECK_FALSE(b.h.Told(a.seen[0].address));
    for (auto& s : b.seen) s.ours = true;
    b.Run(60'000);
    CHECK(b.goes == 0);
    CHECK(b.seen.size() == 6);
    // His fight begins here too, and he falls: now it ends them.
    b.look.on = b.look.here = true;
    b.Run(1'000);
    CHECK(b.goes == 0);
    b.look.here = false;
    b.look.dead = true;
    b.Run(1'000);
    CHECK(b.goes == 6);
}

TEST_CASE("ganon helpers: a new try's intro does not end those of the others who are in it already") {
    Fight b(2);
    b.Begin();
    b.look.on = b.look.here = false;  // a Game Over: he is gone, and stays so in the intro
    b.Run(8'000);
    b.goes = 0;
    b.seen.push_back({5'000, Kind::stalfos, b.look.up.front(), false, false});
    b.Run(3'000);
    CHECK_FALSE(b.h.Told(5'000));
    b.seen.back().ours = true;
    b.Run(3'000);
    CHECK(b.goes == 0);
    // Alone in there: they go, as before.
    b.Players(1);
    b.Run(4'000);
    CHECK(b.goes == 1);
}

TEST_CASE("ganon helpers: they walk at 120% in a multiplayer fight only, dash and everything else as the game's own") {
    CHECK(WalkPct(true, 2) == 120);
    CHECK(WalkPct(true, 16) == 120);
    CHECK(WalkPct(true, 1) == 100);
    CHECK(WalkPct(false, 4) == 100);

    namespace B = CoopGohmaBrood;
    std::map<std::uint64_t, std::uint8_t> bytes;
    const auto read = [&bytes](std::uint64_t at, void* out, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) static_cast<std::uint8_t*>(out)[i] = bytes[at + i];
        return true;
    };
    const auto put = [&bytes](std::uint64_t at, float v) {
        const auto b = std::bit_cast<std::array<std::uint8_t, 4>>(v);
        for (std::size_t i = 0; i < 4; ++i) bytes[at + i] = b[i];
        return true;
    };
    const auto get = [&read](std::uint64_t at) {
        float v = 0;
        read(at, &v, sizeof v);
        return v;
    };
    constexpr std::uint64_t object = 0x1000;
    for (const B::Field& f : B::kSpeedFields) {
        put(object + f.value, 5.0f);
        bytes[object + f.set] = 1;
    }
    B::Scaler scaler;
    CHECK(scaler.Scale(object, B::kSpeedFields.data(), kWalkFields, WalkPct(true, 2), read, put));
    CHECK_FALSE(scaler.Scale(object, B::kSpeedFields.data(), kWalkFields, 120, read, put));  // (not twice)
    for (std::size_t i = 0; i < 3; ++i) CHECK(get(object + B::kSpeedFields[i].value) == doctest::Approx(6.0f));
    CHECK(get(object + B::kSpeedFields[3].value) == 5.0f);  // DashSpeed
    CHECK(scaler.Restore(read, put) == 1);
    CHECK(get(object + B::kSpeedFields[0].value) == 5.0f);
}

TEST_CASE("ganon helpers: a Stalfos and a Keese attack at 120% in a multiplayer fight only, once") {
    CHECK(AttackPct(true, 2) == 120);
    CHECK(AttackPct(true, 16) == 120);
    CHECK(AttackPct(true, 1) == 100);
    CHECK(AttackPct(false, 4) == 100);
    CHECK(WaitPct(120) == 83);
    CHECK(WaitPct(100) == 100);
    CHECK(AttacksFaster(Kind::stalfos));
    CHECK(AttacksFaster(Kind::keese));
    CHECK_FALSE(AttacksFaster(Kind::redead));
    for (const char* attack : {"WeaponAttackChance", "WeaponTripleAttackChance", "JumpAttack", "Attack_Start", "Attack_Loop",
                               "Attack_End"}) {
        CHECK(HelperRate(attack, 1.0f, 120) == 1.2f);
        CHECK_FALSE(HelperRate(attack, 1.2f, 120));  // the owner's rate on a copy: not raised again
        CHECK_FALSE(HelperRate(attack, 1.0f, 100));
    }
    // the jump's flight (it could land short), the opening after an attack, walking, hurt
    for (const char* other : {"JumpAttack_St", "JumpAttack_Lp", "Chance", "Walk", "Run", "Chase", "Damage", "Die", ""}) {
        CHECK_FALSE(HelperRate(other, 1.0f, 120));
    }
    FastHelpers fast;
    std::map<std::uint64_t, std::uint16_t> all;
    for (std::uint64_t i = 1; i <= FastHelpers::kMost; ++i) all[i << 8] = 120;
    CHECK(fast.Set(all));
    for (const auto& [actor, pct] : all) CHECK(fast.Of(actor) == pct);
    CHECK(fast.Set({}));
    CHECK_FALSE(fast.Any());
    CHECK(fast.Of(1 << 8) == 0);
}

TEST_CASE("ganon helpers: the walk percent is for the players of this walk") {
    Look look;
    look.here = look.on = true;
    const std::vector<Player> two{{Point{1, 0, 0}, true, false}, {Point{2, 0, 0}, false, false}};
    CHECK(CountPlayers(look, two) == WalkPct(true, 2));
    CHECK(WalkPct(true, 2) == 120);
    CHECK(look.players == 2);
    CHECK(look.all.size() == 2);
    CHECK(look.up.size() == 1);
    Look alone;
    alone.here = alone.on = true;
    CHECK(CountPlayers(alone, {{Point{}, true, false}, {Point{}, false, true}}) == 100);  // the other one is out
    CHECK(alone.players == 1);
}

