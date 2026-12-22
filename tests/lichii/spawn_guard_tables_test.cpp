// SPDX-License-Identifier: GPL-3.0-or-later
// fix-spawn-grief-0144: the server's spawn guard lists (coop/protocol/spawn_guard.cpp) against the module's own tables:
// every actor the module sends as a made spawn passes the guard, so a legit shot, child or minion is never refused.
#include <doctest/doctest.h>

#include <string>

#include "coop_child_probe.h"
#include "coop_drops.h"
#include "coop_enemy_shots.h"
#include "coop_spawn.h"
#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/spawn_guard.hpp"

namespace guard = coop::protocol::spawn_guard;

TEST_CASE("fix-spawn-grief-0144: every holder child (coop_holders.inc) passes as a slot child") {
  for (const CoopChildProbe::Holder& h : CoopChildProbe::Holders()) {
    INFO(std::string(h.child));
    CHECK(guard::KindOf(h.child, true) == guard::Kind::enemy);
  }
}

TEST_CASE("fix-spawn-grief-0144: the guard's shot lists are the module's shots") {
  for (const std::string_view name : guard::PlayerShots()) {
    INFO(std::string(name));
    CHECK(CoopSpawn::IsShared(name));
    CHECK(guard::KindOf(name, false) == guard::Kind::shot);
  }
  for (const std::string_view prefix : guard::EnemyShotPrefixes()) {
    const std::string name = std::string(prefix) + "Ball";
    INFO(name);
    CHECK(CoopEnemyShots::IsEnemyShot(name));
    CHECK(guard::KindOf(name, false) == guard::Kind::shot);
  }
  // A player's shots and items the module shares that are not in the list would be refused: the module's kinds.
  for (const char* name : {"Item_Bomb", "Item_Bombchu", "Item_DekuNut", "Shootable_DekuSeed", "NormalArrow",
                           "Weapon_Boomerang", "Shootable_Hook", "Shootable_HookLong", "Weapon_Lure",
                           "Weapon_SinkingLure", "FaroreWindWarpPoint"}) {
    CHECK(CoopSpawn::IsShared(name));
  }
}

TEST_CASE("fix-spawn-grief-0144: the guard's drops are the module's (CoopDrops::IsDrop)") {
  for (const std::string_view name : guard::DropActors()) {
    INFO(std::string(name));
    CHECK(CoopDrops::IsDrop(name));
  }
  CHECK_FALSE(guard::IsDropActor("Obj_HeartContainer"));
}

TEST_CASE("hv raise: every kind a Villain may raise is a plain made enemy to the guard") {
  for (const std::string_view name : coop::protocol::kHvKinds) {
    INFO(std::string(name));
    CHECK(guard::KindOf(name, false) == guard::Kind::enemy);
  }
}
