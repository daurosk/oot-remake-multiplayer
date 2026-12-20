// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the arena rows and the play circle's rules (coop_rogue_arena.h; design-rogue-field-arena F1).
#include <doctest/doctest.h>

#include <deque>
#include <string_view>
#include <vector>

#include "coop_rogue_arena.h"
#include "coop_rogue_run.h"
#include "coop_rogue_spawn.h"

namespace ra = CoopRogueArena;

namespace {

// The game's own start points of the field (lichii/hook/coop_start_points.inc rows 65-74: the same five each age).
// Each stands at a loading zone (Market, Zora's River, Kakariko, Gerudo Valley, Lost Woods bridge): the exits a
// circle must keep away from until rogue_spots.py writes the field's exit actors from a romfs.
constexpr ra::Flat kFieldStarts[] = {
    {-0.04f, 32.16f}, {213.35f, 137.24f}, {200.44f, 19.29f}, {-306.88f, 166.41f}, {198.18f, 309.63f},
};

const ra::Row& Field() { return ra::RowOf(*ra::IdOf("HyruleField")); }

ra::Point At(float x, float z) { return {x, 150.0f, z}; }

}  // namespace

TEST_CASE("rogue arena: the rows are the run's arena ids, the field row by age, sealed rooms") {
    REQUIRE(ra::kRows.size() == CoopRogue::kArenas.size());
    for (std::size_t i = 0; i < ra::kRows.size(); ++i) {
        CHECK(ra::kRows[i].name == CoopRogue::kArenas[i]);
        CHECK(CoopRogue::ArenaId(ra::kRows[i].name) == ra::IdOf(ra::kRows[i].name));
    }
    CHECK(ra::IdOf("HyruleField") == std::optional<std::uint8_t>(3));
    CHECK(ra::RowOf(200).name == "BarinadeStage");  // (an unknown id: the first, as ArenaName)
    const ra::Row& room = ra::RowOf(0);
    CHECK_FALSE(room.Circle());
    CHECK(ra::SceneOf(room, false) == "BarinadeStage");
    CHECK(ra::SceneOf(room, true) == "BarinadeStage");
    CHECK(room.start.empty());
    const ra::Row& field = Field();
    CHECK(field.Circle());
    CHECK(field.r_m == doctest::Approx(60.0f));
    CHECK(ra::SceneOf(field, false) == "HyruleField_Child");
    CHECK(ra::SceneOf(field, true) == "HyruleField_Adult");
    CHECK(field.start == "HyruleField_FrontOfMarket");
    CHECK(ra::InScene(field, "HyruleField_Adult"));
    CHECK_FALSE(ra::InScene(field, "Market_Child"));
    // The land point is a floor the game proves inside R - 5 (the pull with no learned point lands inside).
    CHECK(ra::FromCentre(field, field.land) <= field.r_m - ra::kPullInsideM);
}

TEST_CASE("rogue arena: every exit of the field lies R + 30 m or more from the middle (both ages)") {
    CHECK(ra::ExitsClear(Field(), kFieldStarts));
    // ... and the exit actors rogue_spots.py writes from a romfs (coop_rogue_spots.inc; none in a table made without)
    std::vector<ra::Flat> exits;
    for (const CoopRogueSpawn::RogueFieldExit& e : CoopRogueSpawn::FieldExits()) {
        CHECK(ra::InScene(Field(), e.scene));
        exits.push_back({e.x, e.z});
    }
    CHECK(ra::ExitsClear(Field(), exits));
    // (the rule itself: an exit 89 m out fails, a sealed room never does)
    const ra::Flat near[] = {{100.0f + 89.0f, 100.0f}};
    CHECK_FALSE(ra::ExitsClear(Field(), near));
    CHECK(ra::ExitsClear(ra::RowOf(0), near));
}

TEST_CASE("rogue arena: the edge rule: in, the notice once, pull after 1.5 s past R+12, at once past R+25") {
    const ra::Row& f = Field();
    ra::EdgeWatch w;
    CHECK(w.Step(f, At(100, 100), 0) == ra::Edge::none);
    CHECK(w.Step(f, At(100, 159), 100) == ra::Edge::none);  // inside R
    CHECK(w.Step(f, At(100, 161), 200) == ra::Edge::warn);  // past R: the notice ...
    CHECK(w.Step(f, At(100, 165), 300) == ra::Edge::none);  // ... once
    CHECK(w.Step(f, At(100, 171), 400) == ra::Edge::none);  // ... (still under R+12)
    CHECK(w.Step(f, At(100, 173), 500) == ra::Edge::none);  // past R+12: held from here
    CHECK(w.Step(f, At(100, 174), 1999) == ra::Edge::none);
    CHECK(w.Step(f, At(100, 174), 2000) == ra::Edge::pull);  // 1.5 s held
    // Back under R+12 resets the hold; back inside R allows the notice again.
    CHECK(w.Step(f, At(100, 161), 2100) == ra::Edge::warn);  // (the pull reset it: a new walk out)
    CHECK(w.Step(f, At(100, 173), 2200) == ra::Edge::none);
    CHECK(w.Step(f, At(100, 170), 3000) == ra::Edge::none);  // under R+12: hold reset
    CHECK(w.Step(f, At(100, 173), 3100) == ra::Edge::none);
    CHECK(w.Step(f, At(100, 173), 4599) == ra::Edge::none);
    CHECK(w.Step(f, At(100, 173), 4600) == ra::Edge::pull);
    CHECK(w.Step(f, At(100, 150), 4700) == ra::Edge::none);
    CHECK(w.Step(f, At(100, 161), 4800) == ra::Edge::warn);
    // Past R+25: at once (the arrival at the Market start, 121 m out, with no notice first).
    ra::EdgeWatch arrival;
    CHECK(arrival.Step(f, At(-0.04f, 32.16f), 10) == ra::Edge::pull);
    // The height is not counted (flat distance).
    ra::EdgeWatch high;
    CHECK(high.Step(f, ra::Point{100.0f, 400.0f, 159.0f}, 10) == ra::Edge::none);
    // A sealed room: never.
    ra::EdgeWatch room;
    CHECK(room.Step(ra::RowOf(0), At(1000, 1000), 10) == ra::Edge::none);
}

TEST_CASE("rogue arena: the edge rule runs only once our trip is in the arena (build-trial-edge-gate-0144)") {
    const ra::Row& f = Field();
    // The run file's load stands in the field arena's scene with a Link the place move cannot find: off.
    CHECK_FALSE(ra::EdgeOn(true, false, f, "HyruleField_Adult", true));
    CHECK(ra::EdgeOn(true, true, f, "HyruleField_Adult", true));
    CHECK(ra::EdgeOn(true, true, f, "HyruleField_Child", true));
    CHECK_FALSE(ra::EdgeOn(false, true, f, "HyruleField_Adult", true));        // no run
    CHECK_FALSE(ra::EdgeOn(true, true, f, "Market_Day", true));                // another scene
    CHECK_FALSE(ra::EdgeOn(true, true, f, "HyruleField_Adult", false));        // no Link read
    CHECK_FALSE(ra::EdgeOn(true, true, ra::RowOf(0), "BarinadeStage", true));  // a sealed room
}

TEST_CASE("rogue arena: a pull-back that was not asked: its line once per streak, tried again 3 s later") {
    const ra::Row& f = Field();
    ra::EdgeWatch w;
    CHECK(w.MayTry(0));
    CHECK(w.Step(f, At(-0.04f, 32.16f), 1000) == ra::Edge::pull);
    CHECK(w.Failed(1000));                                 // the line, once
    CHECK_FALSE(w.MayTry(1001));
    CHECK_FALSE(w.MayTry(3999));
    CHECK(w.MayTry(4000));
    CHECK(w.Step(f, At(-0.04f, 32.16f), 4000) == ra::Edge::pull);  // (the pull's own reset keeps the streak)
    CHECK_FALSE(w.Failed(4000));                           // same streak: no second line
    CHECK_FALSE(w.MayTry(6999));
    w.Asked();                                             // a move asked ends the streak
    CHECK(w.MayTry(7000));
    CHECK(w.Failed(7000));
    w.Reset();                                             // the gate off ends it too
    CHECK(w.MayTry(7001));
    CHECK(w.Failed(7001));
}

TEST_CASE("rogue arena: the pull's target: the newest learned point inside R - 5, else the land point") {
    const ra::Row& f = Field();
    std::deque<ra::Point> learned;
    CHECK(ra::PullTarget(f, learned) == f.land);  // none learned
    learned.push_back(At(100, 120));              // inside
    learned.push_back(At(100, 150));              // 50 m: inside R - 5
    learned.push_back(At(100, 157));              // 57 m: past R - 5 (the trail out)
    learned.push_back(At(100, 170));              // outside
    CHECK(ra::PullTarget(f, learned) == At(100, 150));
    std::deque<ra::Point> out{At(100, 170), At(100, 180)};
    CHECK(ra::PullTarget(f, out) == f.land);
}

TEST_CASE("rogue arena: a roll is a run enemy only with a run on in a circle arena, Stalchild only") {
    const std::uint8_t field = *ra::IdOf("HyruleField");
    CHECK(ra::RollIsRogue(true, field, "Enemy_Stalchild"));
    CHECK_FALSE(ra::RollIsRogue(true, field, "Enemy_Stalchild_Big"));  // (not an appendix A kind)
    CHECK_FALSE(ra::RollIsRogue(true, field, "Enemy_Poe"));
    CHECK_FALSE(ra::RollIsRogue(false, field, "Enemy_Stalchild"));     // no run: the game's own
    CHECK_FALSE(ra::RollIsRogue(true, 0, "Enemy_Stalchild"));          // a sealed room
}

TEST_CASE("rogue arena: the field start refusal: the clock gate's two flags") {
    CHECK(ra::FieldReached(1, 0));
    CHECK(ra::FieldReached(1, std::nullopt));
    CHECK_FALSE(ra::FieldReached(0, 0));               // never arrived (the owl's flag 0)
    CHECK_FALSE(ra::FieldReached(std::nullopt, 0));    // (no such value: not reached)
    CHECK_FALSE(ra::FieldReached(1, 1));               // first adult arrival still ahead: the clock is pinned
    CoopRogue::StartAsk a;
    CHECK(CoopRogue::StartProblem(a).empty());
    a.field_arena = true;
    CHECK(CoopRogue::StartProblem(a).empty());
    a.field_reached = false;
    CHECK(CoopRogue::StartProblem(a) == "Hyrule Field arena: this story file has not reached Hyrule Field yet.");
    a.field_arena = false;   // (a sealed room does not ask)
    CHECK(CoopRogue::StartProblem(a).empty());
}
