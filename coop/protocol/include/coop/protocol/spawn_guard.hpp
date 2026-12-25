// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// fix-spawn-grief-0144: what a player's game may make for the others (OBJECT_SPAWN kind made), checked by the server
// as it comes and again by each receiving game before it creates the actor (a server may be old or modified).
//
// A made spawn is legitimate only as one of the module's own senders makes it (lichii/hook):
//   shot:  a player's shot or thrown item (coop_spawn.cpp kKinds), a lifted bomb flower, an enemy's shot
//          (coop_enemy_shots.cpp kShots/kBossShots), a Trial run's effect actor (the same item names);
//   enemy: a regular enemy the game made in play (rolls, splits, hatchlings, a boss's minions, run-time spawns, a
//          Trial run's waves) or a made child named by its maker slot (coop_holders.inc);
//   trial_boss: design-rogue-bosses B0: one of the mini-bosses a Trial of Courage boss wave makes (kTrialBosses),
//          accepted only while the host's Trial run is on, at most 2 alive per maker;
//   trail_rock: fix-dmt-rocks-0144: a rolling rock of Death Mountain Trail's spawners, sent by the trail's rock owner
//          (coop_spawn.cpp), accepted only from a player on the trail;
//   trial_prop: design-trial-six-merge-0153: a chest or a pot the owner of the host's Trial run puts into the arena
//          (kTrialProps), accepted only while that run is on.
// Anything else (a boss body, an NPC, an object, a picture-book actor) is refused. A legal kind is still capped per
// player: live count and rate (a burst, then one each refill), higher while the host's Trial of Courage run is on.
// tests/lichii/spawn_guard_tables_test.cpp keeps these lists equal to the module's tables.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace coop::protocol::spawn_guard {

enum class Kind : std::uint8_t { refused = 0, shot = 1, enemy = 2, trial_boss = 3, trail_rock = 4, trial_prop = 5 };

// The class of a made actor. by_slot: the spawn names its maker slot (ObjectState::slot, design-child-ids-0142).
Kind KindOf(std::string_view actor, bool by_slot);

// The lists KindOf reads (for the module's table test).
std::span<const std::string_view> PlayerShots();
std::span<const std::string_view> EnemyShotPrefixes();
std::span<const std::string_view> SlotChildren();
std::span<const std::string_view> BossMinions();
// design-rogue-bosses: the mini-bosses a Trial run's boss wave may make (the module's CoopRogueWaves::kBossKinds).
std::span<const std::string_view> TrialBosses();
bool IsTrialBoss(std::string_view actor);
// design-trial-six-merge-0153: the props a Trial run's owner shares (the module's CoopRogueProp chest and pot names).
std::span<const std::string_view> TrialProps();
bool IsTrialProp(std::string_view actor);
// fix-dmt-rocks-spawn-guard-0152: the two rocks Death Mountain Trail's spawners make, and the scenes they are in (the
// module's CoopEnemyShots::IsTrailRock and IsRockScene read these). Any other rolling rock is placed, never made.
std::span<const std::string_view> TrailRocks();
bool IsTrailRock(std::string_view actor);
bool IsTrailRockScene(std::string_view scene);

struct Limits {
  std::size_t live = 0;        // made objects of this kind alive at once, per maker
  std::uint32_t burst = 0;     // spawns at once ...
  std::uint64_t refill_us = 0; // ... then one each refill_us
};
// trial: the host's Trial of Courage run is on (MOD_DATA "coop" "trial_run" not empty).
Limits LimitsFor(Kind kind, bool trial);

enum class Verdict : std::uint8_t { ok = 0, actor = 1, many = 2, fast = 3 };
std::string_view Text(Verdict v);  // "ok", "actor not allowed", "too many alive", "too fast"

// DROP_SPAWN (fix-spawn-grief-0144 item 3): the pickups a game shares (coop_drops.cpp kDrops); anything else refused.
bool IsDropActor(std::string_view actor);
std::span<const std::string_view> DropActors();
// fix-rando-owed-token-item-0152: what a Gold Skulltula leaves: its token (Obj_Token_Gold) or a seed's item in
// its place (Obj_<pickup>_GS, Obj_<pickup>_GH); a falling token (Obj_Token_Gold_Fall) is a pot's. In a DROP_SPAWN only
// with a placed source, the Skulltula: it names the item for a game whose own copy left none.
bool IsSkulltulaDropActor(std::string_view actor);

// A plain rate: a burst, then one each refill_us (the theoretical arrival time of the next one). Not thread safe.
class Rate {
 public:
  bool Take(std::uint64_t now_us, std::uint32_t burst, std::uint64_t refill_us);

 private:
  std::uint64_t due_us_ = 0;
};
// DROP_SPAWN per player: a pot row, a boss's drop shower (32 at once), then 10 a second.
inline constexpr std::uint32_t kDropBurst = 32;
inline constexpr std::uint64_t kDropRefillUs = 100'000;
// DUNGEON_EVENT, SWITCH_STATE, STORY_END, STORY_RUNS per player: 40 at once, then 20 a second (a room's switches as it loads).
inline constexpr std::uint32_t kRoomEventBurst = 40;
inline constexpr std::uint64_t kRoomEventRefillUs = 50'000;

// WORLD_BREAK/PLACE/HIT, SIGN_CUT, GRASS_CUT per player: 160 at once, then 40 a second (fix-autokick-honest-world-
// changes-0151: 64 then 20 refused an honest host cutting Bottom of the Well's grass, each tuft a WORLD_BREAK besides
// its swing's GRASS_CUT; a refusal over this rate is never toward the auto-kick). WORLD_MOVE is judged per
// moving object (MoveBudget, fix-regress-hookshot-0144: one cap for all of a player's moves refused honest play with
// more than 5 objects moving): its game sends one each 50 ms per object (coop_world.h kMoveEveryUs), so each object
// 20 at once then 25 a second, and at most kWorldMovers objects moving at once per player (a game sends moves only for
// objects within 3 m of its own Link, kPusherM); one silent kWorldMoverIdleUs frees its place. Each only in the
// sender's scene (or the one it just left: a late one) and, with its Link's place known there, within kWorldReachM of
// it (an arrow's or a bomb's reach).
inline constexpr std::uint32_t kWorldBurst = 160;
inline constexpr std::uint64_t kWorldRefillUs = 25'000;
inline constexpr std::uint32_t kWorldMoveBurst = 20;
inline constexpr std::uint64_t kWorldMoveRefillUs = 40'000;
inline constexpr std::size_t kWorldMovers = 24;
inline constexpr std::uint64_t kWorldMoverIdleUs = 2'000'000;
inline constexpr float kWorldReachM = 80.0f;
inline constexpr std::uint64_t kWorldPlaceFreshUs = 3'000'000;  // a Link place older than this is not judged
// fix-regress-hookshot-0144: a world change for a scene the sender's samples have not reached yet (sent between a scene
// load and the first sample there, or by a joiner before its first sample) is held at most this long, at most this
// many per player, until its samples reach that scene; then judged as from there. Never relayed otherwise.
inline constexpr std::uint64_t kWorldHeldUs = 5'000'000;
inline constexpr std::size_t kWorldHeldMax = 256;
// A made OBJECT_SPAWN (review-0144-bj): at most this far from the sender's Link when its place is known, for the kinds
// a game makes only at its own Link (ReachJudged: a player's shot or thrown item, a Trial run's boss pair). Not a placed
// announce (fix-placed-announce-far-0144): its place is the map's, made far from its owner's Link in a large scene.
// fix-placed-announce-burst-0151: not a game-made enemy or an enemy's shot either: its game makes it where its own
// enemy or spawner is (a Guay flock and the Stalchildren of Hyrule Field at night, an Octorok's shot across Zora's
// Fountain), well over kSpawnReachM from its Link, and a refused one is never sent again (one game's enemy or shot
// unseen by the others). Those are judged by their kind's live cap and rate (LimitsFor) only.
inline constexpr float kSpawnReachM = 100.0f;
// fix-farore-point-far-0152: nor a Farore's Wind point its game says was already there (`flags`: object_spawn::settled)
// or that its Link came out of a warp at (arrived; the server's last place of that Link may be from before the warp):
// it is where it was set. One with neither (just set) is judged.
bool ReachJudged(Kind kind, std::string_view actor, std::uint8_t flags = 0);

// A placed object's first announce (OBJECT_SPAWN kind placed: a Gold Skulltula, a late encounter, a room, a boss) per
// owner: at most kPlacedAnnounceLive announced and owned in its scene, 24 first announces at once then 2 a second. An
// announce never renames an object already named (review-0144-bj: a lying game's made-up placements).
// fix-placed-announce-burst-0151: a game names every placed enemy of its scene once as it loads (IsLateEncounter) and
// never again, and a scene holds more than 24 (Kokiri Forest's scrubs, 55+): the 25th on were refused once and stayed
// unnamed for the visit (no copy for a game that lacks them, none replayed to a later comer). So both the cap and the
// burst are the larger of these and the placed objects the owner lists present in its scene (an announce is only ever
// taken for one it lists and owns), and the burst is whole again at each scene load (Session::set_scene). What a lying
// game's names can make in another game stays bounded there (Sync: kPlacedAnnounceLive + 8 copies per announcer).
inline constexpr std::size_t kPlacedAnnounceLive = 48;
inline constexpr std::uint32_t kPlacedAnnounceBurst = 24;
inline constexpr std::uint64_t kPlacedAnnounceRefillUs = 500'000;

// One player's WORLD_MOVE budget: per moving object, at most kWorldMovers objects at once. Not thread safe.
class MoveBudget {
 public:
  bool Take(std::uint64_t hash, std::uint64_t now_us);

 private:
  struct Mover {
    std::uint64_t hash = 0;
    std::uint64_t last_us = 0;
    Rate rate;
  };
  std::vector<Mover> movers_;
};

// One maker's spawn budget. Not thread safe.
class Budget {
 public:
  // live: this maker's made objects of the same kind alive now (not counting this one).
  Verdict Take(Kind kind, bool trial, std::size_t live, std::uint64_t now_us);

 private:
  Rate shots_;
  Rate enemies_;
  Rate bosses_;  // trial_boss
  Rate rocks_;   // trail_rock
  Rate props_;   // trial_prop
};

}  // namespace coop::protocol::spawn_guard
