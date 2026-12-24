// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-weak-points-all-players-0153: the rules of coop_weak_point.h.
#include <doctest/doctest.h>

#include <limits>

#include <cstring>
#include <map>

#include "coop_boss_aim.h"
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

// ---- fix-king-dodongo-bomb-eaten-0152: his bomb slot

TEST_CASE("weak point: his bomb slot is the Target slot his inhale's own code reads") {
    // main+0x268f2e4..: [[boss+0x270]+0x418] + 0x618 with its kind at +0x742 (ExecuteDodongoVacuumBomb).
    CHECK(BombSlotAt(0x1000) == 0x1000 + 0x618);
    CHECK(BombSlotAt(0x1000) + 0x12a == 0x1000 + 0x742);
}

TEST_CASE("weak point: a taken bomb goes in his bomb slot only while that names no live actor") {
    const std::vector<MouthBomb> bombs{{0x9000, 0x41, false}, {0x9100, 0x42, true}};
    const auto pick = PickForSlot(0, bombs);
    REQUIRE(pick);
    CHECK(pick->actor == 0x9100);                   // the one that is ours first
    CHECK_FALSE(PickForSlot(0x7000, bombs));        // his brain's own pick (the owner's own bomb) stays
    CHECK_FALSE(PickForSlot(0x9100, bombs));        // ours is in it already
    CHECK_FALSE(PickForSlot(0, {}));                // nothing taken: nothing written (the owner's throw, solo)
    const auto asked = PickForSlot(0, {{0x9000, 0x41, false}});
    REQUIRE(asked);
    CHECK(asked->actor == 0x9000);                  // still asked for: his slot is ready when it is ours
    CHECK_FALSE(PickForSlot(0, {{0, 0x41, true}})); // no actor here yet
    CHECK(SlotIsHis(0x7000, 0x9100));               // his brain picked while ours was on its way: ours is dropped
    CHECK_FALSE(SlotIsHis(0, 0x9100));
    CHECK_FALSE(SlotIsHis(0x9100, 0x9100));
}

TEST_CASE("weak point: the taken bombs are known only while the spawn walk noted them lately") {
    MouthBombs board;
    CHECK(board.Now(1'000'000).empty());
    board.Note({{0x9000, 0x41, true}}, 1'000'000);
    CHECK(board.Now(1'000'000 + MouthBombs::kFreshUs).size() == 1);
    CHECK(board.Now(1'000'001 + MouthBombs::kFreshUs).empty());
    board.Note({}, 2'000'000);
    CHECK(board.Now(2'000'000).empty());
}

TEST_CASE("weak point: what his bomb slot holds is said when it changes, by whose pick it is") {
    BombSlotLog log;
    const std::vector<MouthBomb> bombs{{0x9000, 0x41, true}};
    const auto none = log.Step(0, 0, bombs);
    REQUIRE(none);
    CHECK(none->find("no live actor") != std::string::npos);
    CHECK_FALSE(log.Step(0, 0, bombs));
    const auto own = log.Step(2, 0x7000, bombs);
    REQUIRE(own);
    CHECK(own->find("his brain's own pick") != std::string::npos);
    const auto taken = log.Step(2, 0x9000, bombs);
    REQUIRE(taken);
    CHECK(taken->find("the taken bomb #0x41 (ours)") != std::string::npos);
    CHECK_FALSE(log.Step(2, 0x9000, bombs));
}

TEST_CASE("weak point: the taken bomb is put in his bomb slot by the game's own link and target calls") {
    namespace aim = CoopBossAim;
    std::map<std::uint64_t, std::uint8_t> memory;
    const auto read = [&memory](std::uint64_t at, void* out, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) static_cast<std::uint8_t*>(out)[i] = memory[at + i];
        return true;
    };
    const auto write = [&memory](std::uint64_t at, const void* in, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) memory[at + i] = static_cast<const std::uint8_t*>(in)[i];
        return true;
    };
    const std::uint64_t main = 0x8000000, boss = 0x5000, target = 0x6000, bomb = 0x9000, block = 0xa000;
    const std::uint32_t id = 77, generation = 5;
    write(bomb + aim::kActorId, &id, 4);
    write(bomb + aim::kActorGeneration, &generation, 4);
    const std::uint64_t slot = BombSlotAt(target);
    bool bomb_live = true;
    aim::Refiller refill(true);
    const auto resolve = [&](std::uint64_t b, std::uint8_t) {
        return aim::Refiller::Now{b == boss ? slot : 0, bomb_live ? refill.AskedActor() : 0};
    };
    CHECK(refill.AskedActor() == 0);
    refill.Ask(boss, slot, 0, bomb, 1'000);
    CHECK(refill.AskedActor() == bomb);
    auto step = refill.Next(main, 1'000, resolve, read, write);
    REQUIRE(step);
    CHECK(step->function == main + aim::kMalloc);
    refill.Done(block);
    step = refill.Next(main, 2'000, resolve, read, write);
    REQUIRE(step);
    CHECK(step->function == main + aim::kActorLinkSet);
    CHECK(step->x[0] == block + aim::kSlotLink);
    CHECK(step->x[1] == bomb);
    std::uint32_t named = 0;
    read(block, &named, 4);
    CHECK(named == id);            // the id SetTargetInfo checks against the bomb's +0x458
    read(block + 0xd8, &named, 4);
    CHECK(named == id);            // the id his inhale compares with the bomb's +0x458 (main+0x3061338)
    CHECK(memory[block + 0x12a] == 2);  // an actor target: the kind his inhale asks for
    write(block + 0x18, &generation, 4);  // (ActorLink::Set bound it)
    refill.Done(0);
    step = refill.Next(main, 3'000, resolve, read, write);
    REQUIRE(step);
    CHECK(step->function == main + aim::kSetFromTargetInfo);
    CHECK(step->x[0] == target + 0x618);  // his bomb slot, not slot 0
    CHECK(step->x[1] == block);
    refill.Done(0);
    CHECK(refill.Refilled() == 1);
    CHECK(refill.AskedActor() == 0);
    // The bomb went off before its step: nothing is called for a dead actor.
    refill.Ask(boss, slot, 0, bomb, 4'000);
    bomb_live = false;
    CHECK_FALSE(refill.Next(main, 4'000, resolve, read, write));
    CHECK(refill.AskedActor() == 0);
}
