// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-weak-points-all-players-0153: the rules of coop_weak_point.h.
#include <doctest/doctest.h>

#include <limits>

#include "coop_weak_point.h"

using namespace CoopWeakPoint;

TEST_CASE("weak point: only an inhaling King Dodongo sucks bombs in") {
    CHECK(EatsBombs("Enemy_DungeonBoss_Dodongo"));
    CHECK_FALSE(EatsBombs("Enemy_Dodongo"));
    CHECK(Inhales("Inhale_Start"));
    CHECK(Inhales("Inhale"));
    CHECK(Inhales("Inhale_Loop"));
    CHECK_FALSE(Inhales("Inhale_End"));
    CHECK_FALSE(Inhales("Attack_Fire_Start"));
    CHECK_FALSE(Inhales(""));
}

TEST_CASE("weak point: a bomb is taken only in front of his mouth") {
    const Mouth m{{10.0f, 70.0f, 10.0f}, {0.0f, 0.0f, 1.0f}};
    CHECK(InFront(m, {10.0f, 71.0f, 16.0f}));
    CHECK(InFront(m, {14.0f, 71.0f, 16.0f}));         // ~34 degrees off
    CHECK_FALSE(InFront(m, {16.0f, 71.0f, 13.0f}));   // ~63 degrees off
    CHECK_FALSE(InFront(m, {10.0f, 71.0f, 4.0f}));    // behind him
    CHECK_FALSE(InFront(m, {10.0f, 71.0f, 20.5f}));   // too far
    CHECK_FALSE(InFront(m, {10.0f, 77.0f, 14.0f}));   // over him
    CHECK_FALSE(InFront(m, {10.0f, 67.0f, 14.0f}));   // under the floor
    CHECK_FALSE(InFront(Mouth{m.at, {}}, {10.0f, 71.0f, 16.0f}));  // no facing read
    CHECK_FALSE(InFront(m, {std::numeric_limits<float>::quiet_NaN(), 71.0f, 16.0f}));
}

TEST_CASE("weak point: the mouth is known only while it was read lately") {
    MouthBoard board;
    CHECK_FALSE(board.Now(1'000'000));
    board.Note(Mouth{{1, 2, 3}, {0, 0, 1}}, 1'000'000);
    CHECK(board.Now(1'000'000));
    CHECK(board.Now(1'000'000 + MouthBoard::kFreshUs));
    CHECK_FALSE(board.Now(1'000'001 + MouthBoard::kFreshUs));
    board.Note(std::nullopt, 1'100'000);
    CHECK_FALSE(board.Now(1'100'000));
}

TEST_CASE("weak point: a shot is matched to where the bone was, and moved by its travel since") {
    BoneTrack t;
    CHECK_FALSE(t.Hit({0, 0, 0}, 1'000'000, 500'000));  // nothing read
    t.Note({0, 10, 0}, 1'000'000);
    t.Note({3, 10, 0}, 1'200'000);
    t.Note({6, 10, 0}, 1'400'000);
    const auto hit = t.Hit({0.5f, 10, 0}, 1'400'000, 500'000);
    REQUIRE(hit);
    CHECK(hit->at[0] == doctest::Approx(6.5f));
    CHECK(hit->off == doctest::Approx(0.5f));
    CHECK(hit->ago_us == 400'000);
    CHECK_FALSE(t.Hit({0.5f, 10, 0}, 1'400'000, 300'000));  // it had left there longer ago than the shooter's lag
    CHECK_FALSE(t.Hit({6, 12, 0}, 1'400'000, 500'000));     // a hit beside it (a wall, her body)
    CHECK_FALSE(t.Hit({6, 10, 0}, 1'700'000, 500'000));     // not read any more
}

TEST_CASE("weak point: one hit, not two, either way round") {
    CHECK(SameHit(1'000'000, 1'400'000));
    CHECK(SameHit(1'400'000, 1'000'000));
    CHECK_FALSE(SameHit(1'000'000, 1'400'001));
    CHECK_FALSE(SameHit(0, 100));
}

TEST_CASE("weak point: a direction only from a shot that moved, and the keys") {
    const auto way = Unit({0, 0, -20});
    REQUIRE(way);
    CHECK((*way)[2] == doctest::Approx(-1.0f));
    CHECK_FALSE(Unit({0, 0, 0}));
    CHECK(KeyOn(nullptr));
    CHECK(KeyOn("1"));
    CHECK_FALSE(KeyOn("0"));
    CHECK_FALSE(KeyOn("off"));
    CHECK(WeakBone("Enemy_DungeonBoss_Gohma") == "Eyelid_Down");
    CHECK(WeakBone("Enemy_DungeonBoss_Gohma_Egg").empty());
}
