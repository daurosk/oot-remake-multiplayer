// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shots fired by enemies and bosses (Octorok rocks, Deku Scrub nuts, the
// bosses' *_Bullet_*): one shot on every screen (docs/objects.md, "Enemy
// shots"). No emulator code: tested in tests/lichii/enemy_shots_test.cpp.
//
// Every game runs the AI of its copy of a shared enemy, and a copy plays the
// owner's animations, so each game's copy fires its own shot (often on the
// same frame, but aimed at its own Link). The rule: the game that owns the
// enemy fires. A new enemy shot on our list is given to the shared enemy
// that fired it (the nearest one of the shot's maker's name):
//   - ours: it is sent like a player's projectile (OBJECT_SPAWN, samples,
//     OBJECT_REMOVE), and the others show it as the game's own actor, flown
//     on the owner's path; it can hit their Link where it meets him;
//   - another player's: ours is a copy's shot and is deleted (the owner's
//     comes as a copy);
//   - no owner known, or no maker found: left alone (each game its own, as
//     before), never sent.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/base.hpp"

namespace CoopEnemyShots {

using coop::protocol::Vec3;

// The actor names of enemy and boss shots that are shared.
bool IsEnemyShot(std::string_view name);
// Beams, breath and auras: they last and follow their maker, so each game keeps its own (never a shot, never a
// shared object or boss part: CoopObjects::IsShared). Exact names (Pack/Actor).
bool IsLastingBeam(std::string_view name);
// A split shot (docs/boss-multiplayer.md): an attack that is real in every game. Each game keeps the one its own
// copy of the boss fires (never stopped, never deleted) and the owner's is not sent (Decide says keep), so it
// hits every player as it would alone. Phantom Ganon's stage 1 thunder bolt and its four shockwaves.
// LICHII_COOP_SPLIT_SHOTS=0: off (one bolt, the owner's, as before).
bool IsSplitShot(std::string_view name);
bool SplitOn();
// Row 211 (shot-reflect-211-4): a boss ball that a player sends back with a sword and its maker answers (Ganondorf's
// light ball and charge ball, Phantom Ganon's): his volley (Parry) and the stun that ends a rally won are the same
// attack as the shot. While one flies in a game, its maker's attack there goes on (CoopObjects AttackWithRally), so
// a boss turn never hands him on mid-rally. design-boss-rally-0151 P-A: never a split shot (IsShooterBall).
bool IsRallyBall(std::string_view name);
// LICHII_COOP_BOSS_RALLY=0: the rally balls are split shots again (each game its own ball), only to compare: the
// copy's own answer to a ball sent back in its game is gone (design-boss-rally-0151 P-A).
bool RallyOn();
// design-boss-rally-0151 P-A: a ball every game's copy boss makes from the owner's Shooter calls
// (coop_boss_shooter_table.h): never split, never sent or deleted by the spawn sync (Decide keeps it, StopAtCreate
// leaves it). The rally balls while RallyOn.
bool IsShooterBall(std::string_view name);
// fix-shield-nut-not-back-0152: a shot a shield sends back (ShootableParam IsGuardReflect): an Octorok's rock, a Deku
// Scrub's nut. A shooter ball too: a copy placed on the owner's path touches nothing (no hit on our Link, no guard),
// so every game's copy enemy makes the owner's shot with its own Shooter and our Link's shield sends a real one back.
// Not ScrubForestStage_DekuNut: that show is each game's own already. Exact names (a seed's clones stay spawned).
// LICHII_COOP_GUARD_SHOTS=0: placed copies again, only to compare.
bool IsGuardBall(std::string_view name);
// An enemy that fires one (its base's name, for a custom enemy): its Shooter calls go out in its samples.
bool FiresGuardBall(std::string_view enemy);
// What its maker's name starts with ("Enemy_Octorok" for Octorok_Bullet),
// one or more; empty for a name that is no enemy shot.
std::vector<std::string_view> MakersOf(std::string_view shot);
// How far from its maker a shot is first seen at most (metres): bosses are
// big and fire from far off their root.
float MakerRange(std::string_view shot);

enum class Owner : std::uint8_t { unknown, ours, theirs };

// A shared enemy of the objects sync's last walk.
struct Shooter {
    std::string name;
    Vec3 position{};
    Owner owner = Owner::unknown;
    std::uint64_t address = 0;  // the actor (for StopAtCreate's shooter); 0 when not known
};

enum class Verdict : std::uint8_t {
    send,  // our enemy fired it: shared
    hide,  // another player's enemy fired it here: deleted
    keep,  // not known: left alone, not sent
};

Verdict Decide(std::string_view shot, const Vec3& at, std::span<const Shooter> shooters);
const char* NameOf(Verdict verdict);

// The objects sync (coop_objects) notes the shooters after each of its walks;
// the spawn sync reads them. Older than kFreshUs: none.
static constexpr std::uint64_t kFreshUs = 1'500'000;
void NoteShooters(std::vector<Shooter> shooters, std::uint64_t now_us);
std::vector<Shooter> Shooters(std::uint64_t now_us);

// Hookshot with patch 0007: the game's create request asks this on its own
// thread before it makes the actor. True: `shot` at `at` is a copy enemy's
// own shot (Decide says hide from the shooters last noted, not older than
// kFreshUs on this PC's clock), so the game is made to refuse the create
// and the shot never exists here; the owner's comes as a copy. Never waits:
// with the shooters' list busy it answers false, and the walk's rule deletes
// the shot as before. A place of all zeros (not read) is never stopped.
// `shooter`: the actor the game's own shoot code makes the shot for (patch
// 0007's SHOOT_FROM), 0 when not known. A noted shooter at that address
// decides by its owner alone, with no guess by place; an actor that is not
// in the list falls back to the place. Also asked inside the native boss
// sync's calls on a copy (the owner's shoot action put in: CoopPuppet::Call::
// copy_game), so the shot has one maker, the owner's game (issue 189).
bool StopAtCreate(std::string_view shot, const Vec3& at, std::uint64_t shooter = 0);
std::uint64_t StoppedAtCreate();  // how many so far
// LICHII_COOP_ENEMY_SHOTS_STOP=0: never stopped at the create (deleted by the
// walk's rule, as on the emulator).
bool StopOn();

// LICHII_COOP_ENEMY_SHOTS=0: enemy shots are not shared at all (each game its
// own, as before). LICHII_COOP_ENEMY_SHOTS_HIDE=0: shared, but a copy's own
// shots are not deleted (to compare in a test).
bool On();
bool HideOn();

// fix-dmt-rocks-0144 (issue 84): Death Mountain Trail's rolling rocks. Its spawners (RollingRockSpawnActor_
// DeathMountainTrail, _Large) make an Obj_RollingRock_A_02 or _A_03 every SpawnTime 7.5 s, timed from when that game
// loaded the trail, and each rock rolls by its own physics around that game's own Link (SafetySpawnDist,
// InFrontPlayerAngle): no timer word was found to line up (design-looping-movers P0 line 4), and two games' rocks can
// never roll alike. So they go the enemy shots' way with one maker for the whole trail: the rock owner, the lowest
// player number on the trail by fresh samples (the objects sync's SceneDecider, our own included). The owner's game
// makes its rocks and sends them (OBJECT_SPAWN, samples, OBJECT_REMOVE); any other game's own spawner is held (its
// rock refused at the create request on Hookshot, StopAtCreate; deleted by the walk on the emulator) and shows the
// owner's rocks, made by the copy director and flown on the owner's path. A rock spawn from a player who is not our
// rock owner is not shown (two games that both thought they owned it for a moment keep their own).
// Placed rolling rocks (a placement hash) are never these: the world sync's movables (CoopWorld::IsRoller).
bool IsTrailRock(std::string_view name);
// DeathMountainTrail_Adult / _Child.
bool IsRockScene(std::string_view scene);
// The objects sync, after each walk: our player number and the rock owner (0: not on the trail, or not known).
void NoteRockOwner(std::uint8_t self, std::uint8_t owner, std::uint64_t now_us);
// The noted rock owner, 0 when none or older than kFreshUs (server time, as Shooters).
std::uint8_t RockOwner(std::uint64_t now_us);
// Our own new rock: send (we own the trail's rocks), hide (another player does), keep (no owner known: each game
// its own, as before).
Verdict DecideRock(std::uint8_t self, std::uint8_t owner);
// LICHII_COOP_TRAIL_ROCKS=0: each game its own rocks again (as before 0.15.0).
bool RocksOn();

} // namespace CoopEnemyShots
