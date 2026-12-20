// SPDX-License-Identifier: GPL-3.0-or-later
// build-rush-end-p1-0144 (design-rush-no-end-0144 P1): a boss rush stage's end our game did not ask itself.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_rush_end.h"

using CoopRushEnd::In;
using CoopRushEnd::Out;
using CoopRushEnd::RushEnd;

namespace {

constexpr const char* kEnd = "DreamBossStage_TimeCountStop_DarkLink";
constexpr std::uint64_t kS = 1'000'000;

In At(std::uint64_t now_us, bool here, bool dead, std::string scene = "DarkLinkStage", bool session = true) {
    In in;
    in.scene = std::move(scene);
    in.session = session;
    in.here = here;
    in.dead = dead;
    in.now_us = now_us;
    return in;
}

// He is fought alive, dies, and his actor goes at 3 s.
void Dies(RushEnd& r, std::uint64_t from = 0) {
    CHECK_FALSE(r.Step(At(from + 1 * kS, true, false)).ask);
    CHECK_FALSE(r.Step(At(from + 2 * kS, true, true)).ask);
    CHECK_FALSE(r.Step(At(from + 3 * kS, false, false)).ask);
}

} // namespace

TEST_CASE("rush end (d): dead and gone 2 s, not asked by our game: asked once") {
    RushEnd r;
    Dies(r);
    CHECK_FALSE(r.Step(At(4 * kS, false, false)).ask);  // gone 1 s
    const Out out = r.Step(At(5 * kS, false, false));   // gone 2 s
    REQUIRE(out.ask);
    CHECK(*out.ask == kEnd);
    REQUIRE(out.log.size() == 1);
    CHECK(out.log[0] == "rush end: Dark Link is dead and our game did not ask for the end: asked");
    CHECK_FALSE(r.Step(At(6 * kS, false, false)).ask);  // waits for its answer
    In taken = At(7 * kS, false, false);
    taken.game_asks.push_back({kEnd, true});
    const Out t = r.Step(taken);
    CHECK_FALSE(t.ask);
    REQUIRE(t.log.size() == 1);
    CHECK(t.log[0].find("(taken)") != std::string::npos);
    CHECK_FALSE(r.Step(At(200 * kS, false, false)).ask);  // done for this stage load
}

TEST_CASE("rush end (e): our game asked the end itself: nothing") {
    RushEnd r;
    CHECK_FALSE(r.Step(At(1 * kS, true, false)).ask);
    In own = At(2 * kS, true, true);
    own.game_asks.push_back({kEnd, true});
    CHECK_FALSE(r.Step(own).ask);
    CHECK_FALSE(r.Step(At(3 * kS, false, false)).ask);
    CHECK_FALSE(r.Step(At(10 * kS, false, false)).ask);
    CHECK_FALSE(r.Step(At(100 * kS, false, false)).ask);
    // Another event's ask is no answer.
    RushEnd o;
    Dies(o);
    In other = At(4 * kS, false, false);
    other.game_asks.push_back({"DreamBossStage_WarpFromBattle", true});
    CHECK_FALSE(o.Step(other).ask);
    CHECK(o.Step(At(5 * kS, false, false)).ask);
}

TEST_CASE("rush end (f): alive, another scene, no session or a Trial run: nothing") {
    RushEnd alive;
    CHECK_FALSE(alive.Step(At(1 * kS, true, false)).ask);
    CHECK_FALSE(alive.Step(At(2 * kS, false, false)).ask);  // gone alive (never dead)
    CHECK_FALSE(alive.Step(At(10 * kS, false, false)).ask);

    RushEnd never;  // never in our walk
    CHECK_FALSE(never.Step(At(10 * kS, false, false)).ask);

    for (const char* scene : {"EnemyMuseum", "GohmaStage", "WaterTemple"}) {
        RushEnd r;
        CHECK_FALSE(r.Step(At(1 * kS, true, false, scene)).ask);
        CHECK_FALSE(r.Step(At(2 * kS, true, true, scene)).ask);
        CHECK_FALSE(r.Step(At(3 * kS, false, false, scene)).ask);
        CHECK_FALSE(r.Step(At(10 * kS, false, false, scene)).ask);
    }

    RushEnd solo;
    CHECK_FALSE(solo.Step(At(1 * kS, true, false, "DarkLinkStage", false)).ask);
    CHECK_FALSE(solo.Step(At(2 * kS, true, true, "DarkLinkStage", false)).ask);
    CHECK_FALSE(solo.Step(At(3 * kS, false, false, "DarkLinkStage", false)).ask);
    const Out s = solo.Step(At(10 * kS, false, false, "DarkLinkStage", false));
    CHECK_FALSE(s.ask);
    CHECK(s.log.empty());

    RushEnd trial;
    In t = At(1 * kS, true, true);
    t.trial = true;
    CHECK_FALSE(trial.Step(t).ask);
    t = At(10 * kS, false, false);
    t.trial = true;
    CHECK_FALSE(trial.Step(t).ask);
}

TEST_CASE("rush end (g): not taken: asked again, at most 3 times") {
    RushEnd r;
    Dies(r);
    int asks = 0;
    std::uint64_t last_ask = 0;
    for (std::uint64_t now = 5 * kS; now < 60 * kS; now += kS) {
        if (!r.Step(At(now, false, false)).ask) {
            continue;
        }
        ++asks;
        CHECK((last_ask == 0 || now - last_ask >= 2 * kS));  // never into the refusal's own frame
        last_ask = now;
        In refused = At(now + kS / 2, false, false);
        refused.game_asks.push_back({kEnd, false});
        CHECK_FALSE(r.Step(refused).ask);
    }
    CHECK(asks == 3);
    // No answer at all: asked again after kMaxAgeUs, still at most 3.
    RushEnd silent;
    Dies(silent);
    int n = 0;
    for (std::uint64_t t = 5 * kS; t < 5 * kS + 5 * CoopRushEnd::kMaxAgeUs; t += kS) {
        n += silent.Step(At(t, false, false)).ask ? 1 : 0;
    }
    CHECK(n == 3);
}

TEST_CASE("rush end (h): a second rematch (a new stage load) starts fresh") {
    RushEnd r;
    Dies(r);
    REQUIRE(r.Step(At(5 * kS, false, false)).ask);
    In taken = At(6 * kS, false, false);
    taken.game_asks.push_back({kEnd, true});
    CHECK_FALSE(r.Step(taken).ask);
    In load = At(7 * kS, false, false);
    load.scene.reset();  // the load out
    CHECK_FALSE(r.Step(load).ask);
    CHECK_FALSE(r.Step(At(8 * kS, false, false, "EnemyMuseum")).ask);
    // Back in: alive at the start (nothing of the last one kept), then the same once more.
    CHECK_FALSE(r.Step(At(20 * kS, false, false)).ask);  // not made yet: nothing
    CHECK_FALSE(r.Step(At(30 * kS, false, false)).ask);
    Dies(r, 30 * kS);
    CHECK(r.Step(At(35 * kS, false, false)).ask);
}
