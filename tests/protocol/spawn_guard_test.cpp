// SPDX-License-Identifier: GPL-3.0-or-later
// fix-spawn-grief-0144: coop/protocol/spawn_guard.hpp.
#include <doctest/doctest.h>

#include <string>

#include "coop/protocol/spawn_guard.hpp"

using namespace coop::protocol::spawn_guard;

TEST_CASE("spawn guard: the kinds of a made actor") {
  CHECK(KindOf("Item_Bomb", false) == Kind::shot);
  CHECK(KindOf("FaroreWindWarpPoint", false) == Kind::shot);
  CHECK(KindOf("Obj_BombFlower_Fruit_00", false) == Kind::shot);
  CHECK(KindOf("Twinrova_Bullet_Fire", false) == Kind::shot);
  CHECK(KindOf("Ganondorf_Bullet_LightBall_MirrorShieldReflect", false) == Kind::refused);
  CHECK(KindOf("Enemy_Stalchild", false) == Kind::enemy);
  CHECK(KindOf("Enemy_IronKnuckle_White", false) == Kind::enemy);
  CHECK(KindOf("Enemy_DungeonBoss_Gohma_Egg", false) == Kind::enemy);
  CHECK(KindOf("Enemy_MiddleBoss_Poe_Meg_Dummy", false) == Kind::enemy);
  CHECK(KindOf("Enemy_DungeonBoss_Ganon", false) == Kind::refused);
  CHECK(KindOf("Enemy_DungeonBoss_Ganon", true) == Kind::refused);
  CHECK(KindOf("Enemy_MiddleBoss_BigOcto", false) == Kind::trial_boss);  // design-rogue-bosses
  CHECK(KindOf("Enemy_MiddleBoss_FlareDancer", true) == Kind::trial_boss);
  CHECK(KindOf("Enemy_MiddleBoss_DarkLink", false) == Kind::refused);
  CHECK(KindOf("Enemy_MiddleBoss_GerudoThief", false) == Kind::refused);
  CHECK(KindOf("Enemy_MiddleBoss_FlareDancer_FireBody", false) == Kind::refused);
  CHECK(KindOf("Enemy_DungeonBoss_Morpha_Tentacle", false) == Kind::refused);
  CHECK(KindOf("Enemy_DungeonBoss_Morpha_Tentacle", true) == Kind::enemy);
  CHECK(KindOf("WorldMgrThunderMgr", true) == Kind::enemy);
  CHECK(KindOf("WorldMgrThunderMgr", false) == Kind::refused);
  CHECK(KindOf("Enemy_Stalchild_Dictionary", false) == Kind::refused);
  CHECK(KindOf("Npc_Malon", false) == Kind::refused);
  CHECK(KindOf("Npc_Malon", true) == Kind::refused);
  CHECK(KindOf("", false) == Kind::refused);
  CHECK(KindOf(std::string(65, 'E'), false) == Kind::refused);
}

TEST_CASE("spawn guard: what a Gold Skulltula leaves (fix-rando-owed-token-item-0152)") {
  for (const char* n : {"Obj_Token_Gold", "Obj_Bomb_GS", "Obj_Rupee_Red_GH"}) {
    CHECK_MESSAGE(IsSkulltulaDropActor(n), n);
    CHECK_FALSE_MESSAGE(IsDropActor(n), n);
  }
  for (const char* n : {"", "Obj_GS", "Obj_Token_Gold_Fall", "Obj__GS/..", "Obj_a b_GS", "Enemy_Moblin_GS", "Obj_Heart", "Item_Bomb"}) {
    CHECK_FALSE_MESSAGE(IsSkulltulaDropActor(n), n);
  }
}

TEST_CASE("fix-dmt-rocks-spawn-guard-0152: exactly the trail's two rocks pass, at five spawners' pace") {
  CHECK(KindOf("Obj_RollingRock_A_02", false) == Kind::trail_rock);
  CHECK(KindOf("Obj_RollingRock_A_03", false) == Kind::trail_rock);
  for (const char* other : {"Obj_RollingRock_A_01", "Obj_RollingRock_A_04", "Obj_RollingRock_A_02_Big",
                            "Obj_Kokiri_RollingRock_A_01", "RollingRockSpawnActor_DeathMountainTrail", "Obj_Chest"}) {
    INFO(std::string(other));
    CHECK(KindOf(other, false) == Kind::refused);
    CHECK(KindOf(other, true) == Kind::refused);
  }
  CHECK(IsTrailRockScene("DeathMountainTrail_Adult"));
  CHECK(IsTrailRockScene("DeathMountainTrail_Child"));
  CHECK_FALSE(IsTrailRockScene("DeathMountainCrater_Adult"));
  CHECK_FALSE(ReachJudged(Kind::trail_rock, "Obj_RollingRock_A_02"));  // a spawner may be far from its Link
  // Five spawners, one rock each 7.5 s, all in one moment, for ten minutes: none refused.
  Budget b;
  std::uint64_t now = 1'000'000;
  for (int round = 0; round < 80; ++round, now += 7'500'000) {
    for (int spawner = 0; spawner < 5; ++spawner) CHECK(b.Take(Kind::trail_rock, false, 20, now) == Verdict::ok);
  }
  // A flood: ten at once, and never more than 40 alive. The enemies' budget is untouched.
  for (int i = 0; i < 10; ++i) CHECK(b.Take(Kind::trail_rock, false, 0, now) == Verdict::ok);
  CHECK(b.Take(Kind::trail_rock, false, 0, now) == Verdict::fast);
  CHECK(b.Take(Kind::trail_rock, false, 40, now + 60'000'000) == Verdict::many);
  CHECK(b.Take(Kind::enemy, false, 0, now) == Verdict::ok);
}

TEST_CASE("spawn guard: a maker's budget (burst, refill, live, trial)") {
  Budget b;
  std::uint64_t now = 1'000'000;
  for (int i = 0; i < 32; ++i) CHECK(b.Take(Kind::enemy, false, 0, now) == Verdict::ok);
  CHECK(b.Take(Kind::enemy, false, 0, now) == Verdict::fast);
  now += 125'000;
  CHECK(b.Take(Kind::enemy, false, 0, now) == Verdict::ok);
  CHECK(b.Take(Kind::enemy, false, 0, now) == Verdict::fast);
  // Shots have their own budget.
  CHECK(b.Take(Kind::shot, false, 0, now) == Verdict::ok);
  CHECK(b.Take(Kind::enemy, false, 24, now + 60'000'000) == Verdict::many);
  CHECK(b.Take(Kind::enemy, true, 24, now + 60'000'000) == Verdict::ok);
  CHECK(b.Take(Kind::enemy, true, 64, now + 60'000'000) == Verdict::many);
  CHECK(b.Take(Kind::refused, true, 0, now) == Verdict::actor);
  CHECK(Text(Verdict::many) == "too many alive");
}

TEST_CASE("fix-stalchild-spawn-rate-0152: the night spawner's fastest minute in the player logs is all taken") {
  // One game's Stalchildren in Hyrule Field at night, its Link on the move: 19 in the first second, 53 in 5 s, 91 in
  // 10 s, 174 in 30 s, 261 in 60 s (each window's peak, here all from the same start).
  struct Step {
    std::uint64_t until_us;
    int total;
  };
  constexpr Step kPeaks[] = {{1'000'000, 19}, {5'000'000, 53}, {10'000'000, 91}, {30'000'000, 174}, {60'000'000, 261}};
  Budget b;
  const std::uint64_t start = 1'000'000;
  std::uint64_t from = 0;
  int made = 0;
  for (const Step& s : kPeaks) {
    const int count = s.total - made;
    for (int i = 0; i < count; ++i) {
      const std::uint64_t at = start + from + (s.until_us - from) * static_cast<std::uint64_t>(i) /
                                                  static_cast<std::uint64_t>(count);
      CHECK(b.Take(Kind::enemy, false, 12, at) == Verdict::ok);
    }
    made = s.total;
    from = s.until_us;
  }
  // A game that makes them without end is still held to 8 a second.
  Budget flood;
  int taken = 0;
  for (int ms = 0; ms < 10'000; ms += 10) {
    taken += flood.Take(Kind::enemy, false, 0, start + static_cast<std::uint64_t>(ms) * 1000) == Verdict::ok ? 1 : 0;
  }
  CHECK(taken <= 32 + 80);
}

TEST_CASE("fix-regress-hookshot-0144: WORLD_MOVE is judged per moving object") {
  MoveBudget b;
  std::uint64_t now = 1'000'000;
  // kWorldMovers objects moving at once, each at its game's 20 a second, for 5 s: all taken.
  std::size_t refused = 0;
  for (int tick = 0; tick < 100; ++tick, now += 50'000) {
    for (std::uint64_t o = 1; o <= kWorldMovers; ++o) refused += b.Take(o, now) ? 0 : 1;
  }
  CHECK(refused == 0);
  // One more object while they all move: refused; once one has been still for kWorldMoverIdleUs, taken.
  CHECK_FALSE(b.Take(1000, now));
  for (int tick = 0; tick < 41; ++tick, now += 50'000) {
    for (std::uint64_t o = 2; o <= kWorldMovers; ++o) CHECK(b.Take(o, now));
  }
  CHECK(b.Take(1000, now));
  // A flood of one object: kWorldMoveBurst at once, then one each kWorldMoveRefillUs.
  MoveBudget f;
  for (std::uint32_t i = 0; i < kWorldMoveBurst; ++i) CHECK(f.Take(7, now));
  CHECK_FALSE(f.Take(7, now));
  CHECK(f.Take(7, now + kWorldMoveRefillUs));
}

TEST_CASE("design-trial-six-merge-0153: a Trial run's chests and pots only with the host's run on, 16 alive") {
  CHECK(KindOf("Obj_Pot_A_01", false) == Kind::trial_prop);
  CHECK(KindOf("Obj_TBox_A_02", false) == Kind::trial_prop);
  CHECK(KindOf("Obj_TBox_A_06", false) == Kind::refused);
  CHECK_FALSE(ReachJudged(Kind::trial_prop, "Obj_Pot_A_01"));  // its place is the arena's, not its maker's Link's
  Budget b;
  const std::uint64_t now = 1'000'000;
  CHECK(b.Take(Kind::trial_prop, false, 0, now) == Verdict::actor);  // story play: never
  for (std::size_t i = 0; i < 16; ++i) CHECK(b.Take(Kind::trial_prop, true, i, now) == Verdict::ok);
  CHECK(b.Take(Kind::trial_prop, true, 16, now) == Verdict::many);
  CHECK(b.Take(Kind::trial_prop, true, 0, now) == Verdict::fast);
  CHECK(b.Take(Kind::enemy, true, 0, now) == Verdict::ok);  // its own rate
}

TEST_CASE("design-rogue-bosses B0: a Trial boss only with the host's run on, two alive, then one each 30 s") {
  Budget b;
  std::uint64_t now = 1'000'000;
  CHECK(b.Take(Kind::trial_boss, false, 0, now) == Verdict::actor);  // story play: never
  CHECK(b.Take(Kind::trial_boss, true, 0, now) == Verdict::ok);
  CHECK(b.Take(Kind::trial_boss, true, 1, now) == Verdict::ok);  // a pair
  CHECK(b.Take(Kind::trial_boss, true, 2, now) == Verdict::many);
  CHECK(b.Take(Kind::trial_boss, true, 1, now + 1'000'000) == Verdict::fast);
  CHECK(b.Take(Kind::trial_boss, true, 1, now + 30'000'000) == Verdict::ok);
  // Its own rate: the enemies' budget is untouched.
  for (int i = 0; i < 32; ++i) CHECK(b.Take(Kind::enemy, true, 0, now) == Verdict::ok);
  CHECK(IsTrialBoss("Enemy_MiddleBoss_Lizalfos"));
  CHECK(IsTrialBoss("Enemy_DungeonBoss_Barinade"));  // B3
  CHECK_FALSE(IsTrialBoss("Enemy_DungeonBoss_Ganon"));
  CHECK_FALSE(IsTrialBoss("Enemy_DungeonBoss_Barinade_Arm"));
}
