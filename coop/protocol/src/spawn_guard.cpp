// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/protocol/spawn_guard.hpp"

#include <algorithm>
#include <array>

#include "coop/protocol/messages/objects.hpp"

namespace coop::protocol::spawn_guard {

namespace {

constexpr std::size_t kMaxActorChars = 64;

// coop_spawn.cpp kKinds (a player's shots and thrown items; FaroreWindWarpPoint rides as a projectile).
constexpr std::array<std::string_view, 11> kPlayerShots{{
    "Item_Bomb", "Item_Bombchu", "Item_DekuNut", "Shootable_DekuSeed", "NormalArrow", "Weapon_Boomerang",
    "Shootable_Hook", "Shootable_HookLong", "Weapon_Lure", "Weapon_SinkingLure", "FaroreWindWarpPoint",
}};
// coop_enemy_shots.cpp kShots + kBossShots (prefixes).
constexpr std::array<std::string_view, 17> kEnemyShotPrefixes{{
    "Octorok_Bullet", "Dodongo_Bullet_", "DungeonBossDodongo_Bullet_", "ScrubDeku_DekuNut", "ScrubForestStage_DekuNut",
    "SkullKid_Bullet", "PoeHyrule_Bullet_", "FlareDancer_Bullet_", "DungeonBossGanondrof_Bullet_",
    "DungeonBossPhantomGanon_Bullet_", "PhantomGanon_Bullet_", "Enemy_MoblinClub_ShockWave", "Twinrova_Bullet_",
    "KotakeKoumeTwinrova_Bullet_", "Ganon_Bullet_", "Ganondorf_Bullet_", "DungeonBossGanon_Bullet_",
}};
// coop_holders.inc children (a made child named by its maker slot).
constexpr std::array<std::string_view, 38> kSlotChildren{{
    "Enemy_Biri", "Enemy_DeadHand_Hand", "Enemy_Dekubaba_DekuStickDrop", "Enemy_Dekubaba_Withered_DekuStickDrop",
    "Enemy_Dodongo_Attention", "Enemy_DungeonBoss_Barinade_Arm", "Enemy_DungeonBoss_Barinade_Attention",
    "Enemy_DungeonBoss_Barinade_Jellyfish", "Enemy_DungeonBoss_BongoBongo_LeftHand",
    "Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter",
    "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "Enemy_DungeonBoss_Dodongo_Attention",
    "Enemy_DungeonBoss_Ganon_Attention", "WorldMgrThunderMgr", "Enemy_DungeonBoss_Ganon_LegAttention",
    "Enemy_DungeonBoss_Gohma_Egg", "Enemy_Gohma_Larva", "Enemy_DungeonBoss_Morpha_Attention",
    "Enemy_DungeonBoss_Morpha_Attention_Spin", "Enemy_DungeonBoss_Morpha_Tentacle", "Enemy_PhantomGanonHorse",
    "DungeonBossVolvagia_Appear_Sign", "Enemy_Floormaster_Little", "Enemy_Floormaster_Little_Truth",
    "Enemy_GhostPicturePerformer_PhantomGanonHorse", "Enemy_GhostPicturePerformer_PhantomGanonHorse_Imitation",
    "Enemy_Leever", "Enemy_Shabom_BigOctoChild", "Enemy_MiddleBoss_BigOcto_Attention",
    "Enemy_MiddleBoss_FlareDancer_FireBody", "Enemy_MiddleBoss_Poe_Meg_Dummy", "Weapon_PoeSisters_Meg_Torch",
    "Weapon_PoeCantera", "Weapon_PoeBigCantera", "Enemy_Tailpasaran_Attention", "Enemy_Scrub_Business_Seed",
    "Enemy_Gohma_Egg",
}};
// coop_objects_sync.cpp MinionMaker (made by a boss in its fight, shared by the boss's owner).
constexpr std::array<std::string_view, 6> kBossMinions{{
    "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "Enemy_Shabom_BigOctoChild", "Enemy_DungeonBoss_Gohma_Egg",
    "Enemy_BabyDodongo", "Enemy_MiddleBoss_Poe_Meg_Dummy", "Enemy_Gohma_Larva",
}};

// design-rogue-bosses B0: the candidates (coord reports/design-rogue-bosses.md section 2 "Kinds"). The module's boss
// wave table (CoopRogueWaves::kBossKinds) makes only these (tests/lichii/spawn_guard_tables_test.cpp).
// B3 (optional, the host's LICHII_COOP_TRIAL_ARENA_BOSS, off by default): the two arenas' own dungeon bosses.
constexpr std::array<std::string_view, 6> kTrialBosses{{
    "Enemy_MiddleBoss_Lizalfos", "Enemy_MiddleBoss_FlareDancer", "Enemy_MiddleBoss_Poe_Meg",
    "Enemy_MiddleBoss_BigOcto", "Enemy_DungeonBoss_Barinade", "Enemy_DungeonBoss_Ganondorf",
}};

// The rocks of RollingRockSpawnActor_DeathMountainTrail and _Large (player logs: `rock made: Obj_RollingRock_A_02`, _A_03).
constexpr std::array<std::string_view, 2> kTrailRocks{{"Obj_RollingRock_A_02", "Obj_RollingRock_A_03"}};

// design-trial-six-merge-0153 section 3 (lichii/hook/coop_rogue_prop.h kChestSmall, kChestBig, kPot).
constexpr std::array<std::string_view, 3> kTrialProps{{"Obj_TBox_A_01", "Obj_TBox_A_02", "Obj_Pot_A_01"}};

bool In(std::span<const std::string_view> list, std::string_view name) {
  return std::find(list.begin(), list.end(), name) != list.end();
}

}  // namespace

std::span<const std::string_view> PlayerShots() { return kPlayerShots; }
std::span<const std::string_view> EnemyShotPrefixes() { return kEnemyShotPrefixes; }
std::span<const std::string_view> SlotChildren() { return kSlotChildren; }
std::span<const std::string_view> BossMinions() { return kBossMinions; }
std::span<const std::string_view> TrialBosses() { return kTrialBosses; }
bool IsTrialBoss(std::string_view actor) { return In(kTrialBosses, actor); }
std::span<const std::string_view> TrialProps() { return kTrialProps; }
bool IsTrialProp(std::string_view actor) { return In(kTrialProps, actor); }
std::span<const std::string_view> TrailRocks() { return kTrailRocks; }
bool IsTrailRock(std::string_view actor) { return In(kTrailRocks, actor); }
bool IsTrailRockScene(std::string_view scene) {
  return scene == "DeathMountainTrail_Adult" || scene == "DeathMountainTrail_Child";
}

Kind KindOf(std::string_view actor, bool by_slot) {
  if (actor.empty() || actor.size() > kMaxActorChars) return Kind::refused;
  if (In(kPlayerShots, actor)) return Kind::shot;
  if (actor.starts_with("Obj_BombFlower_A_0") || actor.starts_with("Obj_BombFlower_Fruit")) return Kind::shot;
  if (!actor.ends_with("_MirrorShieldReflect")) {
    for (const std::string_view p : kEnemyShotPrefixes) {
      if (actor.starts_with(p)) return Kind::shot;
    }
  }
  // Death Mountain Trail's rocks (Session::spawn_allowed: only from a player on the trail).
  if (IsTrailRock(actor)) return Kind::trail_rock;
  // A Trial run's chests and pots (Budget::Take: only with the host's run on).
  if (IsTrialProp(actor)) return Kind::trial_prop;
  // A boss part or an object a maker holds: only as its maker's slot child (without one, the rules below).
  if (by_slot && In(kSlotChildren, actor)) return Kind::enemy;
  if (In(kBossMinions, actor)) return Kind::enemy;
  if (!actor.starts_with("Enemy_")) return Kind::refused;  // an NPC, an object, a horse: never made for the others
  if (actor.find("_Dictionary") != std::string_view::npos) return Kind::refused;  // the picture book's
  // design-rogue-bosses: a Trial run's boss wave mini-boss (Budget::Take: only with the host's run on).
  if (In(kTrialBosses, actor)) return Kind::trial_boss;
  // Any other boss or mini-boss body, its battle manager: the boss sync's own, never a made spawn.
  if (actor.starts_with("Enemy_DungeonBoss_") || actor.starts_with("Enemy_MiddleBoss_") ||
      actor == "Enemy_KotakeKoumeBattleManager") {
    return Kind::refused;
  }
  return Kind::enemy;
}

bool ReachJudged(Kind kind, std::string_view actor, std::uint8_t flags) {
  if (kind == Kind::trial_boss) return true;
  if (kind != Kind::shot) return false;  // (an enemy: where its spawner or maker is; refused: refused anyway)
  if (actor == "FaroreWindWarpPoint" && (flags & (object_spawn::settled | object_spawn::arrived)) != 0) return false;
  return In(kPlayerShots, actor) || actor.starts_with("Obj_BombFlower_A_0") || actor.starts_with("Obj_BombFlower_Fruit");
}

Limits LimitsFor(Kind kind, bool trial) {
  switch (kind) {
    case Kind::shot:
      return {64, 48, 50'000};  // a bomb chain, a boss barrage: 20 a second after a burst of 48
    case Kind::enemy:
      // Normal play: a roller's night horde (CoopDifficulty::Horde::kMostAlive 18) and a scene's run-time spawns.
      // A Trial run: its waves (field arena caps, two /rogue make lines of 24).
      // fix-stalchild-spawn-rate-0152: one rate for both. Hyrule Field's own night spawner makes Stalchildren around a
      // Link on the move and takes them away again (half within 1.5 s), each a new made enemy: up to 19 in 1 s, 53 in
      // 5 s, 91 in 10 s, 174 in 30 s and 261 in 60 s from one game (player logs from before the guard). 16 at once then
      // two a second refused a third of them, and a refused one is never sent again (unseen by the others). What a
      // lying game can make in another game stays bounded by the live cap.
      return {trial ? std::size_t{64} : std::size_t{24}, 32, 125'000};
    case Kind::trial_boss:
      // design-rogue-bosses B0: only in a Trial run, two alive at once per maker (a pair), then one each 30 s.
      return trial ? Limits{2, 2, 30'000'000} : Limits{};
    case Kind::trial_prop:
      // A chest and 8 pots stand at most (CoopRogueProp::CapOf), and the hand test's 2 chests and 4 pots beside them; a
      // refill makes 8 at once.
      return trial ? Limits{16, 16, 500'000} : Limits{};
    case Kind::trail_rock:
      // One rock per spawner each 7.5 s (SpawnTime), 5 spawners at most: two rounds at once, then one a second.
      return {40, 10, 1'000'000};
    case Kind::refused:
      break;
  }
  return {};
}

// coop_drops.cpp kDrops.
constexpr std::array<std::string_view, 21> kDrops{{
    "Obj_Rupee_Green", "Obj_Rupee_Blue", "Obj_Rupee_Red", "Obj_Rupee_Purple", "Obj_Rupee_Silver", "Obj_Rupee_Gold",
    "Obj_Heart", "Obj_Heart_InWater", "Obj_Heart_Shootable", "Obj_MagicJar_Small", "Obj_MagicJar_Large",
    "Obj_ArrowBundle_Small", "Obj_ArrowBundle_Medium", "Obj_ArrowBundle_Large", "Obj_Bomb", "Obj_Bombchu",
    "Obj_DekuNut", "Obj_DekuSeed", "Obj_DekuStick", "Obj_Arrow_Fire", "Obj_Fairy",
}};

bool IsDropActor(std::string_view actor) { return In(kDrops, actor); }
std::span<const std::string_view> DropActors() { return kDrops; }

bool IsSkulltulaDropActor(std::string_view actor) {
  if (actor == "Obj_Token_Gold") return true;
  if (actor.size() <= 7 || !actor.starts_with("Obj_") || !(actor.ends_with("_GS") || actor.ends_with("_GH"))) return false;
  for (const char c : actor) {
    const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    if (!plain) return false;
  }
  return true;
}

bool Rate::Take(std::uint64_t now_us, std::uint32_t burst, std::uint64_t refill_us) {
  if (burst == 0) return false;
  const std::uint64_t from = std::max(due_us_, now_us);
  if (from - now_us > refill_us * (burst - 1)) return false;
  due_us_ = from + refill_us;
  return true;
}

std::string_view Text(Verdict v) {
  switch (v) {
    case Verdict::ok:
      return "ok";
    case Verdict::actor:
      return "actor not allowed";
    case Verdict::many:
      return "too many alive";
    case Verdict::fast:
      return "too fast";
  }
  return "?";
}

bool MoveBudget::Take(std::uint64_t hash, std::uint64_t now_us) {
  Mover* mover = nullptr;
  Mover* idle = nullptr;
  for (Mover& m : movers_) {
    if (m.hash == hash) {
      mover = &m;
      break;
    }
    if (now_us - m.last_us >= kWorldMoverIdleUs) idle = &m;
  }
  if (mover == nullptr) {
    if (idle != nullptr) {
      *idle = Mover{hash, now_us, {}};
      mover = idle;
    } else if (movers_.size() < kWorldMovers) {
      mover = &movers_.emplace_back(Mover{hash, now_us, {}});
    } else {
      return false;  // more objects moving at once than one Link can move
    }
  }
  mover->last_us = now_us;
  return mover->rate.Take(now_us, kWorldMoveBurst, kWorldMoveRefillUs);
}

Verdict Budget::Take(Kind kind, bool trial, std::size_t live, std::uint64_t now_us) {
  if (kind == Kind::refused) return Verdict::actor;
  // Story play: a made boss, chest or pot is never legit.
  if ((kind == Kind::trial_boss || kind == Kind::trial_prop) && !trial) return Verdict::actor;
  const Limits l = LimitsFor(kind, trial);
  if (live >= l.live) return Verdict::many;
  Rate& rate = kind == Kind::shot         ? shots_
               : kind == Kind::trial_boss ? bosses_
               : kind == Kind::trail_rock ? rocks_
               : kind == Kind::trial_prop ? props_
                                          : enemies_;
  return rate.Take(now_us, l.burst, l.refill_us) ? Verdict::ok : Verdict::fast;
}

}  // namespace coop::protocol::spawn_guard
