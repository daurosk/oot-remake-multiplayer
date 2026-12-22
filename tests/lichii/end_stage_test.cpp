// SPDX-License-Identifier: GPL-3.0-or-later
// design-final-castle-escape-0152 phase 2: who follows the party from Ganondorf's castle into the escape, and when.
#include <doctest/doctest.h>

#include <algorithm>
#include <string>

#include "coop_boss_beaten.h"
#include "coop_end_stage.h"
#include "coop_teleport.h"

using namespace CoopEndStage;

namespace {

constexpr std::uint64_t kS = 1'000'000;

// Downstairs in the castle, Ganondorf just proven dead by another player.
Local Downstairs() {
    Local l;
    l.scene = std::string(kCastle);
    l.free = true;
    l.ganondorf_dead = true;
    return l;
}

// Ticks four times a second in [from, to); how many asks, and when the first came (0: none).
struct Asked {
    int count = 0;
    std::uint64_t first = 0;
};
Asked Run(Follower& f, const Local& l, std::uint64_t from, std::uint64_t to) {
    Asked a;
    for (std::uint64_t t = from; t < to; t += kS / 4) {
        if (f.Tick(l, t).ask && a.count++ == 0) a.first = t;
    }
    return a;
}

} // namespace

TEST_CASE("end stage: only his castle, only once Ganondorf is dead and Ganon is not") {
    CHECK(Follow(kCastle, true, false) == Stage::escape);
    CHECK(Follow(kCastle, false, false) == Stage::none);
    CHECK(Follow(kCastle, true, true) == Stage::none);  // the end is over: a walk back in takes nobody anywhere
    for (const char* other : {"CrumblingGanonCastle", "FinalBattleField", "GanonCastle", "HyruleField_Adult",
                              "GanondorfStage", ""}) {
        CAPTURE(other);
        CHECK(Follow(other, true, false) == Stage::none);
    }
}

TEST_CASE("end stage: a player elsewhere in the castle is asked into the escape once") {
    Follower f;
    Local l = Downstairs();
    const auto step = f.Tick(l, kS);
    CHECK(step.ask);
    CHECK(step.log.find("following the party to CrumblingGanonCastle") != std::string::npos);
    l.asking = true;  // the map change holds and tries by itself
    CHECK(Run(f, l, kS + kS / 4, 60 * kS).count == 0);
    // It gave up (never taken): asked again.
    l.asking = false;
    CHECK(f.Tick(l, 60 * kS).ask);
    CHECK_FALSE(f.Tick(l, 61 * kS).ask);
}

TEST_CASE("end stage: walking into the castle later follows on arrival") {
    Follower f;
    Local l = Downstairs();
    l.scene = "GanonCastle";
    CHECK(Run(f, l, kS, 10 * kS).count == 0);
    l.scene.reset();
    CHECK_FALSE(f.Tick(l, 10 * kS).ask);
    l.scene = std::string(kCastle);
    CHECK(f.Tick(l, 11 * kS).ask);
}

TEST_CASE("end stage: solo and before the proof nothing happens") {
    Follower f;
    Local l = Downstairs();
    l.ganondorf_dead = false;
    for (std::uint64_t t = kS; t < 200 * kS; t += kS) {
        const auto step = f.Tick(l, t);
        CHECK_FALSE(step.ask);
        CHECK(step.log.empty());
    }
}

TEST_CASE("end stage: never in an event, a menu or while downed, and the long wait is said once") {
    Follower f;
    Local l = Downstairs();
    l.free = false;
    int said = 0;
    for (std::uint64_t t = kS; t < 200 * kS; t += kS) {
        const auto step = f.Tick(l, t);
        CHECK_FALSE(step.ask);
        said += step.log.empty() ? 0 : 1;
    }
    CHECK(said == 1);
    l.free = true;
    CHECK(f.Tick(l, 200 * kS).ask);
}

TEST_CASE("end stage: the final hitter's death scene is let play, at most its limit") {
    Follower f;
    Local l = Downstairs();
    l.hitter_watching = true;
    CHECK(Run(f, l, kS, 40 * kS).count == 0);
    l.hitter_watching = false;  // its end heard
    CHECK(f.Tick(l, 40 * kS).ask);
    // The hitter left the session in it: no end is ever heard.
    Follower g;
    l.hitter_watching = true;
    CHECK(Run(g, l, kS, 200 * kS).first == kS + Follower::kDeathSceneUs);
}

TEST_CASE("end stage: a game in the fight goes by its own death event") {
    Follower f;
    Local l = Downstairs();
    l.boss_here = true;
    l.death_may_run = true;  // asked, or playing
    CHECK(Run(f, l, kS, 100 * kS).count == 0);
    // The event ended, its own scene change is reserved: the few frames before the load ask nothing.
    l.death_may_run = false;
    l.death_ran = true;
    CHECK(Run(f, l, 100 * kS, 105 * kS).count == 0);
    l.scene.reset();
    CHECK_FALSE(f.Tick(l, 105 * kS).ask);
    l.scene = std::string(kEscape);
    CHECK(Run(f, l, 106 * kS, 300 * kS).count == 0);
}

TEST_CASE("end stage: our own Ganondorf that never dies here holds nobody for good") {
    Follower f;
    Local l = Downstairs();
    l.boss_here = true;  // made in our game, our Link far from him: no death of ours is asked
    CHECK(Run(f, l, kS, 100 * kS).first == kS + Follower::kOwnWayUs);
}

TEST_CASE("end stage: a death our game ran in an earlier visit is no way out of this one") {
    Follower f;
    Local l = Downstairs();
    l.death_ran = true;  // left the escape and walked back in
    CHECK(f.Tick(l, kS).ask);
    // A new fight clears it; its own death then counts.
    Follower g;
    l.ganondorf_dead = false;
    CHECK_FALSE(g.Tick(l, kS).ask);
    l.death_ran = false;
    CHECK_FALSE(g.Tick(l, 2 * kS).ask);
    l.death_ran = true;
    l.ganondorf_dead = true;
    CHECK(Run(g, l, 3 * kS, 20 * kS).count == 0);
}

TEST_CASE("end stage: the host loads a save with him alive: no more follow, a new kill starts over") {
    Follower f;
    Local l = Downstairs();
    CHECK(f.Tick(l, kS).ask);
    l.ganondorf_dead = false;
    CHECK(Run(f, l, 2 * kS, 60 * kS).count == 0);
    l.ganondorf_dead = true;
    CHECK(f.Tick(l, 60 * kS).ask);
}

TEST_CASE("end stage: the scene change is the one Ganondorf's death setting reserves") {
    // Defeat_Ganon:InsideGanonCastle_Dungeon_BossDie_1's EventReserveBancChange (start_points.py FLOW_ARRIVALS).
    CHECK(CoopTeleport::ArrivalEvent(kEscape, kEscapeStart) == "CrumblingGanonCastle_Arrive");
    CHECK(CoopTeleport::ArrivalHasStarter(kEscape, kEscapeStart));  // its entrance actor has the start's name
    CHECK(CoopTeleport::IsKnownScene(kEscape));
    CHECK(CoopBossBeaten::DeathScene(kGanondorf) == kCastle);
}
