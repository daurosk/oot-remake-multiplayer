// SPDX-License-Identifier: GPL-3.0-or-later
//
// Things a player makes (bombs, seeds, nuts, arrows, the boomerang, the
// hookshot tip) shown in every game (docs/spawns.md). LICHII_COOP_SPAWN: on unless =0 (coop_core_switches.h).
//
// - Sync (present thread, no emulator code): each frame it gets the made
//   actors of one walk of the actor list. A new one that is not a copy is
//   ours: OBJECT_SPAWN once, OBJECT_SAMPLE up to 30 a second while it moves,
//   OBJECT_REMOVE when it is gone (reason exploded for bombs). From the
//   others' messages it keeps the copies this game should show.
// - Director (the game's calc thread, at the puppet cave's `svc #0xf4`,
//   after the puppets): creates each copy with the game's own create
//   request, writes its place every game frame, sets a bomb's life to 0 at
//   the owner's remove (the game's own explosion), deletes the others.
#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_bomb_share.h"
#include "coop_enemy_shots.h"
#include "coop_lift_player.h"
#include "coop_pose.h"  // anim-sync-all P2: CopyTarget
#include "coop_projectiles.h"
#include "coop_puppet.h"
#include "coop_weak_point.h"

namespace Core {
class System;
}
namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopSpawn {

using coop::protocol::Vec3;

// Row 164 follow-up: a flight that comes back to its thrower (the boomerang, the hookshot's tip): it never ends where
// it hit, so its farthest point (Flight::far_at) stands for that. Shorter than kReturnShotMinFarM: never left the hand.
inline constexpr float kReturnShotMinFarM = 1.0f;
// Its turn is read while it flies, not when it is gone (it comes back up to a second or more after its hit, past a
// boss copy's 12-frame look-back for its skipped stun): it came this much nearer than its farthest, or its farthest
// stood for kReturnShotStoodSteps walks (a hookshot's tip held in a target or a boss's part).
inline constexpr float kReturnShotTurnM = 0.25f;
inline constexpr unsigned kReturnShotStoodSteps = 3;
inline bool IsReturnShot(std::string_view name) {
    return name == "Weapon_Boomerang" || name == "Shootable_Hook" || name == "Shootable_HookLong";
}

// The made actors that are shared, and whether they explode when gone.
bool IsShared(std::string_view name);
bool Explodes(std::string_view name);
bool Flies(std::string_view name);  // shot or thrown: the projectile flag
// design-farore-puppet: an actor only our own game's code makes (FaroreWindWarpPoint: our WarpMgr's point, never
// placed in a scene, never made for another player's Player). Seen at the first walk of a scene it is still ours
// (sent with object_spawn::settled or arrived), never taken for an old one.
bool OwnMade(std::string_view name);
// The ELink key a copy of an OwnMade spawn plays once, from the spawn's flags: none = just set
// (Farore_WarpMarker_Set), arrived = Farore_WarpMarker_Arrive, settled = nothing. Empty for any other actor.
std::string_view OwnMadeEffect(std::string_view actor, std::uint8_t flags);
// Row 332: a bomb flower's fruit (Obj_BombFlower_A_01..04 and the Death Mountain trail's
// Obj_BombFlower_Fruit_For_Break_*: each pack's own LiftableParam Obj_BombFlower_Fruit, AS
// Obj_BombFlower_A_01/03 with Lifted, Thrown, Bomb_Blink, Explode, Regrow). The fruit is the placed
// actor itself (AlwaysRespawn: it regrows on its plant), so it is on the list from the scene's first
// walk and no spawn rule ever sent it. Our Link's lift makes it ours and it goes out as an Item_Bomb.
bool IsBombFlower(std::string_view name);
// The end of our lifted fruit, from its own AS slot 0 command: Explode (it went off) and Regrow /
// Regrow_Bomb (back on its plant, so it went off between two walks) end it as exploded; anything
// else (Lifted, Thrown, Bomb_Wait, Bomb_Blink) keeps it ours.
std::optional<coop::protocol::RemoveReason> FlowerEnd(std::string_view animation);

// One made actor of one walk.
struct Seen {
    std::uint64_t address = 0;
    std::string name;
    Vec3 position{};
    // The actor's 3x3 at +0x328 (rows), when the walk read one.
    std::optional<CoopPuppet::Mat3> rotation;
    // Issue 169: a bomb's AS slot 0 (the fuse's Bomb_Blink), when read;
    // issue 85: a hookshot tip's too (its chain).
    std::optional<coop::protocol::Animation> animation;
    // Enemy shots (coop_enemy_shots.h): the actor's vtable, so a delete
    // later is sure it is still the same actor.
    std::uint64_t vtable = 0;
    // Row 332: a bomb flower's fruit, seen as "Item_Bomb" (name) but placed, not made.
    bool flower = false;
    // Row 390: a bomb's own actor id (+0x458, CoopLiftPlayer::held::kActorId), so our Link's Lifter's held id
    // tells whether our Link holds it (Sync::SetOurHeld). kNoId: not read.
    std::uint32_t actor_id = CoopLiftPlayer::held::kNoId;
};

// An enemy shot of a copy enemy here (CoopEnemyShots::Verdict::hide): the
// director deletes it if the actor at `address` still has `vtable`.
struct Doomed {
    std::uint64_t address = 0;
    std::uint64_t vtable = 0;
    std::uint64_t since_ms = 0;  // the director's own (first seen there)
};

// What the director should do with one copy.
// release: the copy is made and its maker knows the actor; the director
// forgets it without deleting it (drops, coop_drops.h).
enum class Act : std::uint8_t { show, explode, remove, release };

struct Copy {
    std::uint64_t key = 0;  // unique for this run
    std::string actor;
    Vec3 position{};
    Act act = Act::show;
    // Off for enemy copies (coop_objects): the Mover places them each frame.
    bool place = true;
    // Projectile copies (coop_projectiles.h): the owner's turn, written with
    // the place, and the game's own setter called after the write so the
    // physics takes the new place (as the objects' Mover does).
    std::optional<CoopPuppet::Mat3> rotation;
    bool setter = false;
    // A copy that goes by itself while still wanted (act show) is made again
    // up to this many times, Director::kRemakeDelayMs after it went. 0: never
    // (a bomb that went off is not made again). Rolled enemies (issue 124):
    // a Stalchild copy can sink into the ground by its own AI while the
    // decider's one still fights.
    std::uint8_t remakes = 0;
    // Issue 169: held in its owner's hands. Made as the held stand-in
    // (HeldStandIn: the model, no physics, placed as the puppet is), so it
    // cannot fall out of the hands between two places. A copy that stops or
    // starts being held comes with a new key: the director deletes the old
    // actor and makes the other kind.
    bool held = false;
    // The owner's animation where the copy is shown (the bomb's fuse): played
    // on the copy when its slot 0 shows another, its frame set when off.
    std::optional<coop::protocol::Animation> animation;
    // Issue 166: not empty: a key of the actor's own ELink user that the
    // director emits once on it with the game's own search and emit, where
    // it is.
    std::string effect;
    // Issue 166: not empty: a key of the actor's own SLink user, played
    // once on it the same way after `effect` (the landing sound).
    std::string sound;
    // design-trial-weapon-looks-0144 P5: the look keys (CoopWeaponLook kKey* bits) its owner's thing wears, each
    // emitted once on the copy's own ELink user the same way, before the effect (0: none).
    std::uint8_t look_keys = 0;
    // Always the game's own actor of that name, never the pack's stand-in:
    // the shootable the game makes has the effect user the key belongs to.
    bool real = false;
    // Row 308 (CoopBombShare::YieldsToLift): while our Link's Lifter holds the copy
    // (bomb-putaway-0131) or its own slot 0 plays Lifted, the director leaves its
    // place, setter and animation alone, so the game's lift goes on and the take is sent.
    bool yields_to_lift = false;
    // Row 392 (coop_follow.h, as jitter-b's copies): how fast `position` moves, metres a second, as of the
    // present it was worked out at. Set: the director follows the copy to each game frame with it (the place was
    // worked out at the present and written on later game frames a different time apart: uneven steps). Unset:
    // written where it is (an explosion's place, a copy our Link takes, enemies, drops, rides, forms).
    std::optional<Vec3> velocity;
    // design-boss-weak-points-0153, with Act::release: the speed its rigid body is given once as the director lets go of
    // it (it was moved by place writes, so its body has none), by the game's own call.
    std::optional<Vec3> launch;
    // Row 414 step 2: held (`held`) in this player's hands (CoopLiftPlayer::object_hold::kPlayers: none). The
    // director makes it as the game's own bomb when that player's real Player can hold it (object_hold::
    // HeldBombIsGameBomb) and hands it to that Lifter (CoopPuppet::SetBombHolders); no place of ours while held.
    std::uint8_t holder = std::uint8_t(CoopLiftPlayer::object_hold::kPlayers);
    // anim-sync-all P2 (coord reports/design-anim-sync-all.md "Phase 2: shot poses"): the player whose poses of this
    // copy's skeleton drive it (CoopPose::WriteCopies; 0: none): another player's hookshot tip, not held
    // (PoseStandIn: the chain). Its AS command then waits (CoopPose::DrivesCopyActor).
    std::uint8_t pose_of = 0;
    // fix-trial-prop-base-run-faults-0152: a Trial of Courage prop (coop_rogue_prop_game.h), ours or another game's: made
    // in the props' own slots (Director::kPropSlots), never waiting for the wave's enemies to leave theirs.
    bool prop = false;
    // A336: with act remove: once its actor is gone its key counts as never made, so a later show makes it again
    // (a maker's child made by name whose place the maker's own took: that one may go first).
    bool forget = false;
};

class Sync {
public:
    static constexpr std::uint64_t kSampleEveryUs = 33'000;  // 30 a second
    static constexpr std::uint64_t kStillEveryUs = 500'000;
    static constexpr std::uint64_t kAheadMaxUs = CoopProjectiles::Track::kAheadMaxUs;
    static constexpr std::uint64_t kCopyLifeUs = 20'000'000; // no remove came: dropped
    static constexpr float kClaimDistance = 1.5f;            // a fresh copy found on the list
    static constexpr std::uint64_t kAskKeptUs = 5'000'000;   // an ask no longer made: its actor may still come
    static constexpr float kAskPlaceStepM = 0.25f;           // a new place of an ask, from the one before
    static constexpr std::size_t kAskPlaces = 64;
    static constexpr unsigned kGoneWalks = 2;
    // design-farore-puppet (Not proven 4): an OwnMade point at a scene's first walk within this of our Link is
    // where we came out of a warp (arrived), farther or Link unknown: it was already there (settled).
    static constexpr float kArrivedAtLinkM = 3.0f;
    // fix-farore-point-far-0152: the game's WarpMgr makes the point again some frames after our first walk of a scene
    // we come back into, at its saved place. A cast sets it at our Link, so one first seen farther than this from our
    // Link (or with no Link) was not just set: settled.
    static constexpr float kJustSetAtLinkM = 10.0f;
    // Phase 2: walks a copy made ours is offered to the director to let go.
    static constexpr unsigned kReleaseWalks = 30;
    static constexpr std::uint64_t kExplodeMinUs = CoopProjectiles::kExplodeMinUs;

    // Network thread: OBJECT_SPAWN, OBJECT_SAMPLE, OBJECT_REMOVE (and, with
    // the bomb share on, HANDOVER_ASK, HANDOVER_STATE, OBJECT_OWNER and
    // BOMB_ANSWER). Applied on the next Tick.
    void Receive(const coop::protocol::Message& message);

    // Present thread, once per walk. `copies_live` are the actors the
    // director made (key to address). Fills `send` and `copies`.
    void Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
              const std::vector<Seen>& seen, const std::map<std::uint64_t, std::uint64_t>& copies_live,
              std::vector<coop::protocol::Message>& send, std::vector<Copy>& copies);

    void Reset();

    // Native puppets phase 2 (coop_bomb_share.h, LICHII_COOP_BOMB_SHARE=1):
    // a bomb changes hands when our Link lifts another player's. Off: none of
    // the messages below is taken in or sent, and nothing else changes. Set
    // before the first Tick (the network thread reads it).
    void SetBombShare(bool on) { bomb_share_ = on; }
    bool BombShare() const { return bomb_share_; }
    // design-boss-weak-points-0153, present thread, before Tick: our own King Dodongo inhaling (nullopt: not). Another
    // player's bomb in front of his mouth is then taken with the bomb share's own hand-over (coop_weak_point.h).
    void SetMouth(std::optional<CoopWeakPoint::Mouth> mouth) { mouth_ = std::move(mouth); }
    // fix-king-dodongo-bomb-eaten-0152, after Tick: the live bombs taken for his mouth (asked for, then ours), for
    // his bomb slot (coop_weak_point.h). A bomb our Link lifted is not one.
    std::vector<CoopWeakPoint::MouthBomb> MouthBombs() const;
    // Other players' shots that ended as a hit since the last call, each told once.
    std::vector<CoopWeakPoint::ShotEnd> TakeShotEnds() { return std::exchange(shot_ends_, {}); }
    // Present thread, before Tick: the pouch's "Bomb" count (a stash).
    void SetPouch(std::optional<int> count, std::uint64_t now_us) { pouch_.Read(count, now_us); }
    // fix-owner5b-u4, present thread, before Tick: the pouch's "Bombchu" count (a bombchu put away).
    void SetChuPouch(std::optional<int> count, std::uint64_t now_us) { chu_pouch_.Read(count, now_us); }
    // fix-owner5b-u4, present thread, before Tick: where the other players' puppets are drawn here (their number,
    // CoopPuppet::ShownPlace), for our bombchus' touch (CoopBombShare::ChuTouches). Empty: none known.
    void SetPuppetPlaces(std::vector<std::pair<std::uint8_t, Vec3>> places) { puppet_places_ = std::move(places); }
    // Present thread, before Tick (bomb-putaway-0131): the copies (Copy::key) our Link's Lifter holds now, as the
    // director read them on the game's thread (Director::LiftedByUs): the game's own word on our lift.
    void SetLiftedByUs(std::set<std::uint64_t> keys) { lifted_by_us_ = std::move(keys); }
    // Row 390, present thread, before Tick: what our Link's Lifter holds now (Director::OurHeld, the game's own
    // word, read on the game's thread). One of our bombs whose own id it holds is held (Hands); nothing: not
    // known, the box and the animation decide as before.
    void SetOurHeld(std::optional<CoopLiftPlayer::GameHeld> held) { our_held_ = held; }
    // Row 501 F3a, present thread, before Tick: the copies live as their held stand-in (Director::HeldStandInsLive).
    void SetHeldStandIns(std::set<std::uint64_t> keys) { held_stand_ins_ = std::move(keys); }
    // fix-owner5c-u6, present thread, before Tick: the pack has a usable held bombchu stand-in
    // (Director::HeldStandInReady): another player's held bombchu is made as it, else not made (HiddenWhileHeld).
    void SetHeldChuStandIn(bool has) { held_chu_stand_in_ = has; }
    // audit-minigames-coop-0152, present thread, before Tick: our own Bombchu Bowling round runs
    // (CoopBombShare::OwnBowlingRound): the other players' bombchus are stand-ins meanwhile.
    void SetOwnBowling(bool playing) { own_bowling_ = playing; }
    // Another player's bombchu is on the list (the round's step is read only then).
    bool HasBombchuCopy() const;
    // Trial of Courage P1b (design-rogue-arsenal 3 "spawn sync of runner bombs"): the addresses of the Effect Runner's
    // own made actors this walk (Director::RogueAddresses of the director's Live). One of ours that is one of them
    // is sent with the object_spawn::effect bit and is never taken for a copy of another player's; a bomb or bombchu
    // of them is removed as exploded however young (it is set off on its first live frame, and GoneReason's
    // kExplodeMinUs would say gone: every copy deleted with no blast). Empty (the default, no run): as before.
    void SetRunnerMade(std::set<std::uint64_t> addresses) { runner_made_ = std::move(addresses); }
    // design-trial-weapon-looks-0144 P5: the look bits (CoopWeaponLook: bits 0-1 element, 2 Edge, 3 Powder) our item
    // rows give each kind of our own shots (CoopProjectiles::Kind order), and the Runner's made actors' by address.
    // Sent with the object (component 40 shot_look) so its copies wear the same keys. All 0 (no run): nothing sent.
    void SetShotLooks(std::array<std::uint8_t, 8> by_kind, std::map<std::uint64_t, std::uint8_t> made) {
        shot_looks_ = by_kind;
        made_looks_ = std::move(made);
    }
    // P1b (design N4): the actors here that are live copies of another player's effect actor (its spawn had the
    // effect bit). Their hits on our own Link are dropped (CoopRogueMake, PvP off).
    std::set<std::uint64_t> EffectCopyAddresses() const;
    // Our taken bombs whose fuse ran out this Tick: the director sets their
    // life to 0 (the game's own explosion) if the actor still has `vtable`.
    const std::vector<Doomed>& BlowOwn() const { return blow_own_; }
    // What the bomb share did in the last Tick, one line each (for the log).
    const std::vector<std::string>& BombNotes() const { return bomb_notes_; }
    // design-farore-puppet: our OwnMade actors judged at a scene's first walk in the last Tick (for the log).
    const std::vector<std::string>& OwnNotes() const { return own_notes_; }

    // Projectile copies get the game's setter after each place write
    // (Copy::setter). LICHII_COOP_SHOTS_SETTER=0 turns it off.
    void SetSetter(bool on) { setter_ = on; }
    // Issue 169: our Link's place, before each Tick (nothing: not known, so
    // none of our bombs is held).
    void SetLink(std::optional<Vec3> link) { link_ = link; }
    // Enemy shots: the shared enemies and their owners (CoopEnemyShots::
    // Shooters), before each Tick. A new enemy shot is sent only when the
    // enemy that fired it is ours; another player's enemy's shot here is
    // given to the director to delete (Doomed) once it was seen on
    // kDoomWalks walks (so a copy the director just made is never taken
    // for one).
    void SetShooters(std::vector<CoopEnemyShots::Shooter> shooters) { shooters_ = std::move(shooters); }
    // fix-dmt-rocks-0144: our player number and the trail's rock owner (CoopEnemyShots::RockOwner; 0: none).
    void SetRockOwner(std::uint8_t self, std::uint8_t owner) {
        rock_self_ = self;
        rock_owner_ = owner;
    }
    void SetHide(bool on) { hide_ = on; }
    static constexpr unsigned kDoomWalks = 2;
    // The enemy shots to delete now (filled by Tick).
    const std::vector<Doomed>& Doom() const { return doom_; }
    // The enemy shots first seen in the last Tick and what was decided.
    struct Decided {
        std::string name;
        Vec3 position{};
        CoopEnemyShots::Verdict verdict = CoopEnemyShots::Verdict::keep;
    };
    const std::vector<Decided>& EnemyShotsDecided() const { return decided_; }
    // How many of our bombs are held now, and how many copies are shown held.
    std::size_t HeldMine() const;
    std::size_t HeldCopies() const;
    // A held bomb out of the hands (CoopProjectiles::InHands) for this many
    // walks in a row is let go (thrown, dropped or put down). A held or
    // animated bomb is sampled at kSampleEveryUs whether it moved or not: the
    // fuse's frames and the hands' small moves are what its copy shows.
    static constexpr unsigned kLeaveHandsWalks = 2;

    std::size_t Mine() const { return mine_.size(); }
    // Issue 151: where our own cast lures are (CoopProjectiles::IsLure), as
    // of the last walk.
    std::vector<Vec3> OwnLures() const;
    // anim-sync-all P2: our hookshot tips on the list this walk (PoseStandIn: their model is the whole chain), newest
    // first (CoopPose sends one per skeleton id: the newest, B2). No other shot: CoopPose would send all its bones
    // (never-sent first, then each refresh) though none moves.
    std::vector<std::uint64_t> PoseSources() const;
    std::size_t Copies() const { return copies_.size(); }
    // Our bombs' fuse as learnt so far (coop_projectiles.h).
    const CoopProjectiles::FuseClock& Fuse() const { return fuse_; }
    // Bomb copies blown up on the owner's fuse before its remove came.
    std::size_t BlownOnTime() const { return blown_on_time_; }
    // Issue 166: copies held where the owner's shot hit (remove reason hit,
    // CoopProjectiles::LandHoldUs) before they go.
    std::size_t Landed() const { return landed_; }
    // Issue 166: impact actors (CoopProjectiles::ImpactActors) asked for where
    // a copy landed, as it reaches the spot. LICHII_COOP_SHOT_IMPACTS=0: none.
    void SetImpacts(bool on) { impacts_on_ = on; }
    std::size_t Impacts() const { return impacts_made_; }
    // Row 343 (cast fields, CastFieldKey): before each Tick, the cast field actors of our game on the list
    // (Walk's second list). A new one within kFieldAtLinkM of our Link (SetLink) is our Link's cast (another
    // player's shows here as its stand-in, another name): its key goes out as our Link's effect start (CoopLinkSound::
    // NoteOurCastField), and its end when the actor has left the list (or our scene changes).
    void CastFields(const std::vector<Seen>& fields);
    // Cast field stand-ins asked for (another player's cast shown here) so far.
    std::size_t FieldsShown() const { return fields_made_; }
    // Issue 166, the native way: where a copy lands, the shootable's own hit
    // effect is played through the game's own emit (Copy::effect).
    // - copy (the default): on the copy itself, which is the stand-in that
    //   keeps the shootable's effect users (EffectStandIn). It has no attack,
    //   sensor or physics component, so it can hit nothing.
    // - real (LICHII_COOP_SHOT_EFFECTS=real, for a test run only): on the
    //   game's own shootable of that name, made at the spot (Copy::real; not
    //   drawn) and deleted after. No pack needed, but it is the game's real
    //   shot standing where the owner's hit: until a run shows it deals no
    //   hit and trips no switch there, it is not the default.
    // - off (LICHII_COOP_SHOT_EFFECTS=0).
    enum class HitEffectMode : std::uint8_t { off, copy, real };
    void SetHitEffects(HitEffectMode mode) { hit_effects_ = mode; }
    std::size_t HitEffects() const { return hit_effects_asked_; }

    // A shot's flight when the game's place does not show it (issue 158).
    // The seed and the arrow are made when they are nocked and sit in the
    // sling or on the string until let go. Whether their place (+0x31c)
    // moves in flight is not known (every shot seed so far went as "gone",
    // slow at its end). So the moment of the shot comes from the ammo count
    // (CoopProjectiles::AmmoWatch), and when the nocked one has not moved
    // fast kShotGraceUs later, its flight is sent for the copies: straight
    // along its turn's axis (`axis`: 0 to 2 +x +y +z, 3 to 5 -x -y -z) at
    // its kind's speed, for at most kShotFlightUs, as ordinary samples.
    static constexpr std::uint64_t kShotGraceUs = 100'000;
    static constexpr std::uint64_t kShotFlightUs = 400'000;
    static constexpr float kFlySpeed = 8.0f;  // faster: its place shows the flight
    struct ShotSettings {
        int axis = 2;
        std::optional<float> speed;  // m/s for every kind; unset: ShotSpeed(kind)
    };
    void SetShots(ShotSettings settings) { shot_settings_ = settings; }
    // Present thread, before Tick: our `actor` (Shootable_DekuSeed,
    // NormalArrow) was let go now. The newest nocked one of that name is it.
    // False when none of ours is on the list.
    bool Shot(std::string_view actor, std::uint64_t now_us);
    // Shots whose flight Tick made up since the last Tick (for the log).
    struct MadeUp {
        coop::protocol::ObjectId id;
        std::string name;
        Vec3 from{};
        Vec3 velocity{};
    };
    const std::vector<MadeUp>& MadeUpFlights() const { return made_up_; }

    // One of ours that left the list, and how it moved (issue 158: whether
    // a slingshot seed's place moves in flight, or the game keeps it at the
    // sling). For the log.
    // Row 177 (coop_shot_reflect.h). Our shots another player sent back since the last take (filled by Tick from
    // DAMAGE cause reflected): the owner's game sends each back with the game's own call.
    struct ReflectAsk {
        std::uint64_t address = 0;  // our shot's actor
        std::string name;
        std::uint8_t player = 0;    // who sent it back
    };
    std::vector<ReflectAsk> TakeReflectAsks() { return std::exchange(reflect_asks_, {}); }
    // The copies (Copy::key) our Link sent back in our game (Director::TakeReflected): one DAMAGE cause
    // reflected each to the shot's owner. Present thread, after Tick.
    void SendReflected(const std::vector<std::uint64_t>& keys, std::vector<coop::protocol::Message>& send);

    struct Flight {
        coop::protocol::ObjectId id;
        std::string name;
        std::uint64_t lived_us = 0;
        float far = 0.0f;        // the farthest from where it was first seen, metres
        float top_speed = 0.0f;  // between two walks, metres a second
        coop::protocol::RemoveReason reason = coop::protocol::RemoveReason::gone;
        bool shot = false;       // let go (its ammo count went down)
        bool made_up = false;    // its flight was sent from the shot, not its place
        unsigned bounces = 0;    // turned like a bounce (issue 166)
        Vec3 far_at{};           // where it was farthest (a boomerang's or hookshot's turn: where it hit or held)
        bool turn_seen = false;  // ReturnTurns had its turn while it flew
        // fix-pvp-copy-drop-line-0144: where it was last seen, and how high that was over our Link's feet (none: no
        // Link read), so a 'gone' line tells the floor from a body.
        Vec3 last_at{};
        std::optional<float> over_feet;
    };
    // The ones that left in the last Tick.
    const std::vector<Flight>& Flights() const { return flights_; }
    // Row 164 follow-up: our boomerangs' and hookshots' turns read in the last Tick (IsReturnShot), each once,
    // where it turned: for CoopBossNative::Table::NoteOwnShotEnd on the frame of the hit, not when the flight ends.
    const std::vector<Vec3>& ReturnTurns() const { return turns_; }

private:
    struct Own {
        coop::protocol::ObjectId id;
        std::string name;
        Vec3 position{};
        Vec3 velocity{};
        std::optional<coop::protocol::Quat> rotation;
        std::uint64_t seen_at = 0;
        Vec3 sent_position{};
        std::uint64_t sent_at = 0;
        std::uint32_t sequence = 0;
        unsigned missed = 0;
        std::uint64_t made_at = 0;
        Vec3 made_position{};
        float far = 0.0f;
        Vec3 far_at{};  // where `far` was reached
        unsigned far_stood = 0;  // walks since `far` last grew (a return shot's turn)
        bool turn_seen = false;  // its turn went to turns_
        float top_speed = 0.0f;
        // The shot (issue 158).
        std::optional<std::uint64_t> shot_at;
        float shot_top_speed = 0.0f;  // since the shot
        unsigned bounces = 0;         // issue 166: CoopProjectiles::Bounced steps
        bool made_up = false;
        Vec3 shot_from{};
        Vec3 shot_velocity{};
        // Issue 169.
        bool held = false;
        unsigned out_of_hands = 0;
        bool sent_held = false;
        std::uint32_t actor_id = CoopLiftPlayer::held::kNoId;  // row 390: Seen::actor_id
        std::optional<coop::protocol::Animation> animation;
        // Phase 2 (bomb share): the epoch we own it at (0 for our own made
        // ones), taken from another player, when it goes off (server clock;
        // none: unlit), blown once, and its vtable (a delete or a blow
        // checks it is still the same actor).
        std::uint16_t epoch = 0;
        bool taken = false;
        bool mouth = false;  // fix-king-dodongo-bomb-eaten-0152: taken for our boss's mouth (Remote::mouth)
        std::optional<std::uint64_t> blow_at;
        bool blown = false;
        std::uint64_t vtable = 0;
        bool flower = false;  // row 332: a lifted bomb flower fruit (placed: never handed on, never deleted)
        bool touched = false;  // fix-owner5b-u4: our bombchu touched a puppet and was blown (`blown` too)
        bool rogue_effect = false;  // Trial of Courage P1b: made by our Effect Runner (SetRunnerMade)
        std::uint8_t look = 0;      // weapon looks P5: its look bits as last sent (component 40)
    };
    struct Remote {
        std::uint64_t key = 0;
        std::string actor;
        CoopProjectiles::Track track;  // the owner's samples on the server clock
        std::optional<coop::protocol::Quat> rotation;
        std::uint64_t got_us = 0;     // our time of the latest message
        // #239: who sends its samples (the maker, then whoever its samples come from: a bomb handed over), whose
        // show delay it is drawn with (CoopShowDelay::Us: as late as that player's puppet).
        std::uint8_t player = 0;
        std::optional<coop::protocol::RemoveReason> removed;
        std::uint64_t address = 0;    // once the director made it
        // A bomb: when the owner's fuse runs out (server clock). Blown then
        // even if the owner's remove has not come yet.
        std::optional<std::uint64_t> blow_at;
        bool blasted = false;         // added to TheBlasts once
        bool landed = false;          // counted in landed_ once (issue 166)
        // The proof line (coop_seen.h, #85) of a boomerang or hook copy: when it was first live here, where, the
        // farthest its tip got from there, and whether the line went.
        std::uint64_t seen_live_us = 0;
        Vec3 seen_from{};
        float seen_reach = 0;
        bool seen_said = false;
        bool impacted = false;        // its impacts asked for once (issue 166)
        bool hidden_said = false;     // fix-owner5b-u4: "held, not made here" said once for this key
        bool effect_asked = false;    // its hit effect was asked for once (issue 166)
        std::string effect;           // ... and, in copy mode, the key its copy plays from then on
        std::string sound;            // ... and its landing sound's key (HitSound)
        bool live = false;            // the director had it on the list
        bool rogue_effect = false;    // Trial of Courage P1b: its spawn had object_spawn::effect
        std::uint8_t look = 0;        // weapon looks P5: its owner's look bits (component 40; 0: none)
        // Issue 169: in the owner's hands (shown as the held stand-in, along
        // `held_path` kHeldBehindUs late), and the owner's animation.
        bool held = false;
        CoopProjectiles::HeldPath held_path;
        std::optional<coop::protocol::Animation> animation;
        std::uint64_t animation_at = 0;  // server clock of its sample
        bool in_our_round = false;  // a bombchu shown as its stand-in for our bowling round (SetOwnBowling)
        // Went off while held: the bomb is made first, then blown up.
        bool explode_once_made = false;
        // Phase 2 (bomb share): the owner's epoch as last heard; our Link
        // lifted it and BOMB_TAKE is out (the director stops placing it); the
        // server made it ours (HANDOVER_STATE): adopted into mine_ once the
        // director has the game's own bomb for it.
        std::uint16_t epoch = 0;
        bool taking = false;
        // Refused (or no answer): not asked again until its animation stops
        // saying Lifted (our Link let go of it).
        bool refused = false;
        // design-boss-weak-points-0153: `taking` for our inhaling boss (not our Link's lift: never held here), and a
        // take of that kind refused (not asked again for this bomb).
        bool mouth = false;
        bool mouth_refused = false;
        std::uint64_t loose_at = 0;  // its owner's time of its first sample out of the hands (0: held)
        Vec3 way{};  // its velocity when its owner's remove came (Track::Stop clears the track's)
        std::optional<coop::protocol::HandoverState> adopt;
        Vec3 Position() const { return track.Empty() ? Vec3{} : track.Last().position; }
    };

    // fix-extra-bomb-at-throw-0152: a copy the director was asked for and has not reported yet (Live), by its key. Its
    // actor can be on the game's list some walks before the report, where it was asked for: behind its owner's newest
    // place (the show delay), so a thrown bomb's is metres away from that. Kept over a Rekey or an erase of its Remote
    // (the director still makes what it had asked the game for, then deletes it), for kAskKeptUs after the last ask.
    struct Ask {
        std::string actor;
        std::vector<Vec3> places;   // where it was asked for, oldest first (at most kAskPlaces)
        std::uint64_t asked_us = 0;
        std::uint64_t address = 0;  // the actor on the list taken for it, until the director's own word
    };
    void NoteAsk(const Copy& c, std::uint64_t now_us);
    // The director's word on the asked copies: its actors are never ours, and a wrong guess is given back.
    void SettleAsks(const std::map<std::uint64_t, std::uint64_t>& copies_live, std::uint64_t now_us);
    // A new actor `s` on the list is an asked copy not reported yet (the nearest one's): noted as such.
    bool ClaimAsked(const Seen& s);
    void ForgetGuess(std::uint64_t key, Ask& ask);

    void Apply(std::uint64_t now_us);
    // Issue 169: a copy that starts or stops being held gets a new key.
    void Rekey(Remote& r, bool held);
    // Our bomb `m` this walk: in our Link's hands or not. `first`: just
    // made, so no speed of its own yet.
    void Hands(Own& m, bool first);
    // Issue 158: the made-up flight, once the grace is over (Shot).
    void MakeUpFlight(Own& m, std::uint64_t now_us);
    Vec3 ShotPlace(const Own& m, std::uint64_t now_us) const;
    // Phase 2: the bomb share's messages (with `send`), the adoption of a
    // handed copy, and a sample of our own for an answer.
    void Bombs(std::uint8_t self, std::uint64_t now_us, std::vector<coop::protocol::Message>& send);
    void Adopt(std::uint64_t now_us);
    // design-boss-weak-points-0153: BOMB_TAKE for the copies in front of our inhaling boss.
    void MouthTakes(std::uint64_t now_us, std::vector<coop::protocol::Message>& send);
    coop::protocol::ObjectState StateOf(const Own& m, std::uint64_t now_us) const;
    std::optional<float> FuseOf(const Own& m, std::uint64_t now_us) const;

    std::string scene_;
    bool first_walk_ = true;
    std::set<std::uint64_t> old_;  // on the list at the first walk of a scene
    std::map<std::uint64_t, Own> mine_;  // by address
    std::map<coop::protocol::ObjectId, Remote> copies_;
    std::set<std::uint64_t> copy_addresses_;
    std::map<std::uint64_t, Ask> asks_;  // by key
    std::uint64_t counter_ = 0;
    std::uint64_t next_key_ = 1;
    CoopProjectiles::FuseClock fuse_;  // kept across scenes: the game's fuse
    std::size_t blown_on_time_ = 0;
    std::size_t landed_ = 0;
    // Issue 166: impact actors to show (CoopProjectiles::kImpactLifeUs each).
    struct Impact {
        std::uint64_t key = 0;
        std::string actor;
        Vec3 position{};
        std::uint64_t until_us = 0;
    };
    std::vector<Impact> impacts_;
    // Issue 166: the game's own shootables made where copies land, to play
    // their hit effect. Asked for when the owner's remove comes (the copy is
    // shown reaching the spot kBehindUs later, which gives the game time to
    // make the actor); the effect is asked at `effect_us`, and the actor goes
    // at `until_us`.
    struct Carrier {
        std::uint64_t key = 0;
        std::string actor;
        Vec3 position{};
        std::string effect;
        std::uint64_t effect_us = 0;
        std::uint64_t until_us = 0;
        std::uint64_t address = 0;  // once the director made it (never taken for a shot of ours)
    };
    std::vector<Carrier> carriers_;
    // Row 343: our cast fields on the list (address -> key), and the other players' shown here (each made where
    // their puppet stood at the start, its key played once on it, gone at the caster's end or kFieldLifeUs).
    std::map<std::uint64_t, std::string> our_fields_;
    struct Field {
        std::uint64_t key = 0;
        std::uint8_t player = 0;
        std::string cast;  // the xlink key (DinFire)
        std::string actor;  // its stand-in (CoopFx_DinFire)
        Vec3 position{};
        std::uint64_t until_us = 0;
    };
    std::vector<Field> fields_;
    std::size_t fields_made_ = 0;
    void ShowFieldCasts(std::uint64_t now_us);
    bool impacts_on_ = true;
    HitEffectMode hit_effects_ = HitEffectMode::copy;
    std::size_t hit_effects_asked_ = 0;
    std::size_t impacts_made_ = 0;
    std::vector<Flight> flights_;
    std::vector<Vec3> turns_;  // ReturnTurns
    std::vector<MadeUp> made_up_;
    // Enemy shots on our list that are not sent (verdict keep or hide), by
    // address, and how many walks each was seen.
    struct Local {
        std::string name;
        CoopEnemyShots::Verdict verdict = CoopEnemyShots::Verdict::keep;
        unsigned walks = 0;
        std::uint64_t vtable = 0;
        bool doomed = false;
    };
    std::map<std::uint64_t, Local> local_;
    std::vector<CoopEnemyShots::Shooter> shooters_;
    std::uint8_t rock_self_ = 0;   // fix-dmt-rocks-0144: SetRockOwner
    std::uint8_t rock_owner_ = 0;
    std::vector<ReflectAsk> reflect_asks_;
    bool hide_ = true;
    std::vector<Doomed> doom_;
    std::vector<Decided> decided_;
    ShotSettings shot_settings_;
    bool setter_ = true;
    std::optional<Vec3> link_;
    std::optional<Vec3> link_before_;
    std::uint64_t link_before_at_ = 0;
    Vec3 link_velocity_{};

    std::mutex inbox_mutex_;
    std::vector<coop::protocol::Message> inbox_;

    // Phase 2 (bomb share).
    std::atomic<bool> bomb_share_{false};
    std::optional<CoopWeakPoint::Mouth> mouth_;               // SetMouth
    std::uint64_t mouth_at_ = 0;                              // the last walk with one
    std::map<std::uint64_t, Vec3> launches_;                  // copy key -> Copy::launch, while in releasing_
    std::vector<CoopWeakPoint::ShotEnd> shot_ends_;           // TakeShotEnds
    std::vector<coop::protocol::Message> bomb_inbox_;  // under inbox_mutex_
    CoopBombShare::Takes takes_;
    CoopBombShare::PouchWatch pouch_;
    CoopBombShare::PouchWatch chu_pouch_;  // fix-owner5b-u4: SetChuPouch
    std::vector<std::pair<std::uint8_t, Vec3>> puppet_places_;  // fix-owner5b-u4: SetPuppetPlaces
    std::set<std::uint64_t> runner_made_;  // Trial of Courage P1b: SetRunnerMade
    std::array<std::uint8_t, 8> shot_looks_{};       // P5: SetShotLooks
    std::map<std::uint64_t, std::uint8_t> made_looks_;
    std::uint8_t LookOf(std::uint64_t address, const Own& m) const;
    std::set<std::uint64_t> lifted_by_us_;  // SetLiftedByUs
    std::optional<CoopLiftPlayer::GameHeld> our_held_;  // SetOurHeld (row 390)
    std::set<std::uint64_t> held_stand_ins_;  // SetHeldStandIns (row 501 F3a)
    bool held_chu_stand_in_ = false;          // SetHeldChuStandIn (fix-owner5c-u6)
    bool own_bowling_ = false;                // SetOwnBowling
    CoopBombShare::Announce announce_;
    std::vector<Doomed> blow_own_;
    std::vector<std::string> bomb_notes_;
    // design-farore-puppet: our OwnMade actors on a scene's first walk (address -> the spawn's settled/arrived
    // bit), used when the spawn is made.
    std::map<std::uint64_t, std::uint8_t> first_own_;
    std::vector<std::string> own_notes_;
    // Copies made ours: the director is told to let go of the actor (Act::
    // release) until it has (key to walks asked).
    std::map<std::uint64_t, unsigned> releasing_;
};

// Issue 85: the copy of another player's slingshot seed, arrow or hookshot
// tip is made from a stand-in pack of ours (tools/puppet_pack, "stand-ins"),
// not from the game's own shootable. A shootable made without a shooter
// starts in its `UsedExternally` state, and the seed's pack hides it while it
// is not shot (`IsPrepareVisibleOff`): the copies were made in the other game
// (player logs) but never seen. The stand-in is the actor's model only
// (no physics, sensor, attack or AI), so it is drawn wherever it is put, and
// it can hit nothing. Empty when the actor has none.
std::string_view StandIn(std::string_view actor);
// anim-sync-all P2: the shots whose bones go as poses (Sync::PoseSources) and whose copies take them (Copy::pose_of):
// the hookshot tips, whose model is the 128-bone chain the game animates (ChainExtend). Not the seed, arrow, lures or
// boomerang: no animation set on their stand-in and no bone shown to move, and CoopPose sends every bone of a source
// (never-sent first, all again each kBoneRefreshMs) whether it moves or not. The boomerang's spin is the copy's turn.
bool PoseStandIn(std::string_view actor);
// anim-sync-all P2: the copies in `live` (key to actor) whose key has a player in `pose_of` (Copy::pose_of), as
// CoopPose targets (Director::PoseTargets).
std::vector<CoopPose::CopyTarget> PoseTargetsOf(const std::map<std::uint64_t, std::uint8_t>& pose_of,
                                                const std::map<std::uint64_t, std::uint64_t>& live);
// Issue 151: shared actors whose copy is only ever the stand-in. A lure made
// as the game's own Weapon_Lure would be a lure the fish here can bite, so
// with no stand-in in the pack (or after it failed) no copy is made at all.
bool StandInOnly(std::string_view actor);
// Issue 169: the stand-in a held copy is made as (Item_Bomb: CoopShot_Bomb,
// its model and animations). Empty when the actor has none.
std::string_view HeldStandIn(std::string_view actor);

// Axis `axis` of a turn (0 to 2: +x +y +z columns of its matrix, 3 to 5 the
// same reversed), as a made-up shot flies along it (Sync::SetShots).
Vec3 ShotAxis(const coop::protocol::Quat& rotation, int axis);

// Issue 166: the stand-in that also keeps the shootable's own xlink users
// (its ELink and SLink params and names; still no AI, physics, sensor or
// attack), so the game's own emit can play the shootable's effects on the
// copy. Asked for first when the pack has it; after kStandInTries failures
// in a row the plain stand-in is used again. Empty for an actor with none.
std::string_view EffectStandIn(std::string_view actor);
// Issue 198 (row 8): the EffectStandIn that also plays the shootable's
// trail (CoopShotTrail_Seed: the seed's `Tail`, an AI root of one
// OneShotXLinkSearchAndEmit, tools/puppet_pack STAND_IN_EFFECTS). Asked for
// before the EffectStandIn when the pack has it; after kStandInTries
// failures in a row the EffectStandIn (no trail) is used for the session,
// said once. Empty for an actor with none.
std::string_view TrailStandIn(std::string_view actor);

// The stand-ins a puppet pack has: the CoopShot_* names its coop_puppet.json
// lists (build.py writes them under "shots"). A pack built before the
// stand-ins lists none, and a name the pack lacks is never asked for: a create
// request for an actor ActorInfo does not know has never been run.
std::set<std::string> StandInsIn(std::string_view manifest);

// Row 343 (owner 11-29: "the Great Fairy magic shows nothing but Link's animation on the other screens"): an actor
// a Link's spell makes as its own, whose effect is that actor's, not the Link's (Din's Fire: the dome is
// `ExpandFireField`, whose ELink user `ExpandFireField` holds the key `DinFire`; romfs ELink2 table, docs/puppet.md
// "Link effects"). The Link's own cast keys (DinTrigger_*, NayruLove, FaroreWind_*) go by row 310's LINK_EFFECT.
// The field goes to the others as its key, a LINK_EFFECT start/end of the caster's (no new message: an older
// game finds no such key on the puppet's user and plays nothing). There it is shown as its stand-in: the field's
// ELink user and nothing else (no AI, physics, attack, sensor or chemical: the real ExpandFireField would burn and
// hit this game's enemies a second time; the caster's game owns every hit, as for shots). Empty: no cast field.
std::string_view CastFieldKey(std::string_view actor);
// The stand-in a received cast key is shown as (DinFire: CoopFx_DinFire), empty for any other key.
std::string_view CastFieldStandIn(std::string_view key);
inline constexpr std::uint64_t kFieldLifeUs = 5'000'000;  // a lost end (DinFireParam: 20 + 20 + 30 frames)
inline constexpr std::size_t kMaxFields = 4;
inline constexpr float kFieldAtLinkM = 3.0f;  // ours when first seen this near our Link (made at its maker)
// The puppet director's side (any thread): another player's cast key received for their puppet shown at `at`.
struct FieldCast {
    std::uint8_t player = 0;
    std::string key;
    bool end = false;
    Vec3 at{};
};
void PushFieldCast(FieldCast cast);
std::vector<FieldCast> TakeFieldCasts();

// The calc thread's side. Same cave contract as CoopPuppet::Director.
class Director {
public:
    using Log = CoopPuppet::Director::Log;
    explicit Director(Log log = {}) : log_(std::move(log)) {}

    static constexpr int kMaxCallsPerFrame = 4;
    // fix-longshot-water-unmade-0144: kSlots was 16, shared by every copy kind. In a scene full of shared enemies
    // and drops their long-lived copies held all 16 for the whole stay ("16 busy: 0 being made, 16 live", v0.14.3
    // player logs), so another player's shot (a hookshot tip lives ~1 s) never got one: "seen: shot longshot of p3
    // drawn 0 ms" for every shot in a Water Temple session. Now kShotSlots of them are kept for the shot lane
    // (ShotLane: the spawn sync's own copies), and the long-lived kinds keep their 16.
    static constexpr std::size_t kShotSlots = 4;
    static constexpr std::size_t kCopySlots = 16 + kShotSlots;  // the shared enemies and the shot lane
    // fix-trial-prop-base-run-faults-0152: a Trial wave's enemies held all 16 for the whole wave, so game 2 made 45 of
    // the 90 chests and pots it was told of. The props (Copy::prop) have slots of their own, as many as one player may
    // have standing (spawn_guard's trial_prop), and take none of the others'. An empty slot costs a frame nothing.
    static constexpr std::size_t kPropSlots = 16;
    // fix-trial-powers-0152: a Trial wave's enemies of the other game held all 16 for the whole wave, so nothing the
    // powers make came in a guest's game (Spin Burst: 4 of 4 blasts "not made in 5000 ms"), and a drop, another
    // player's horse or form and our own form waited behind the same enemies. Each of these has slots of its own (LaneOf).
    //   kRunnerSlots: the Effect Runner's made actors and the others' circling ones, CoopRogueEffects::kCapAll (12)
    //                 at once, and 4 for those the game is still taking away.
    //   kBodySlots:   rides, forms and form copies: one a player (protocol kMaxPlayers).
    //   kDropSlots:   CHOICE: as many as every kind together had before.
    static constexpr std::size_t kRunnerSlots = 16;
    static constexpr std::size_t kBodySlots = 16;
    static constexpr std::size_t kDropSlots = 16;
    static constexpr std::size_t kSlots = kCopySlots + kPropSlots + kRunnerSlots + kBodySlots + kDropSlots;
    enum class Lane : std::uint8_t { shot, enemy, prop, runner, body, drop };
    static constexpr Lane LaneOf(std::uint64_t key, bool prop) {
        return prop                     ? Lane::prop
               : ShotLane(key)          ? Lane::shot
               : (key >> 63 & 1u) != 0  ? Lane::enemy
               : (key >> 62 & 1u) != 0  ? Lane::drop
               : (key >> 57) == 1       ? Lane::runner
                                        : Lane::body;
    }
    // The slots of a lane that shares none (0: the shots and the enemies, which share kCopySlots).
    static constexpr std::size_t OwnSlots(Lane lane) {
        return lane == Lane::prop     ? kPropSlots
               : lane == Lane::runner ? kRunnerSlots
               : lane == Lane::body   ? kBodySlots
               : lane == Lane::drop   ? kDropSlots
                                      : 0;
    }
    // The shot lane: the spawn sync's copies (shots, thrown bombs, lures, Farore's point, cast fields, hit carriers),
    // keyed by its own counter with no kind bit. Every other kind (enemies 63, drops 62, rides 61, forms 59, form
    // copies 58, the run's own 57, rogue enemies 56) has a key bit of 56-63 set; those never take the last
    // kShotSlots free slots.
    static constexpr bool ShotLane(std::uint64_t key) { return (key >> 56) == 0; }
    static constexpr std::uint64_t kSlotSize = 0x180;  // arg 0x100, name 0x10, handle 8, text 0x40
    // Issue 169: after the slots, one fixed cell per animation name played
    // on a copy (a played slot may keep the name's pointer, so a cell is
    // never written again with another name).
    static constexpr std::uint64_t kNameCell = 0x40;
    static constexpr std::size_t kNameCells = 32;
    static constexpr std::uint64_t kBlockSize = kSlots * kSlotSize + kNameCells * kNameCell + kSlotSize;  // (+ the tells')
    // A create the game gave no request for in this much PLAY (our Link in the world, frames a short step apart) is
    // given up (row 622: wall time ran out over a load, before our game could make any actor).
    static constexpr std::uint64_t kCreateTimeoutMs = 3000;
    // A step between two frames longer than this is not play: a load, or the main thread held its core.
    static constexpr std::uint64_t kPlayStepMs = 250;
    static constexpr std::uint64_t kRemakeDelayMs = 1000;  // see Copy::remakes
    // design-copy-giveup-retry-0141: a create that ended without an actor (no request, the game's state 5/6, a drop,
    // a take with no actor) is asked again for the same key this many times per round (kStandInTries' number), after
    // 1 s, 2 s, 4 s of play (no request) or kCreateRefusedMs (refused, dropped: the puppet's proven 5 s). A request
    // the game is still working on (state 0-2) is never given up: it is said every kLoadingSayMs of play.
    static constexpr int kCreateRetries = 3;
    static constexpr std::uint64_t kCreateRefusedMs = 5000;
    static constexpr std::uint64_t kLoadingSayMs = 30000;
    static constexpr std::uint64_t kSlotsFullSayMs = 3000;  // all slots busy this long: said once per wait

    // Present thread.
    void SetInput(std::uint64_t main_base, std::vector<Copy> copies);
    // Present thread: rolled enemies another game decided (coop_objects,
    // docs/objects.md "Rolled spawns"). Keys have the top bit set, so they
    // never meet SetInput's.
    void SetEnemies(std::uint64_t main_base, std::vector<Copy> copies);
    // Present thread: drops another game rolled (coop_drops). Keys have bit
    // 62 set.
    void SetDrops(std::uint64_t main_base, std::vector<Copy> copies);
    // Present thread: the horses other players ride (coop_ride.h, issue
    // 199), each made as its stand-in only (StandInOnly). Keys have bit 61 set.
    void SetRides(std::uint64_t main_base, std::vector<Copy> copies);
    // Present thread (row 342, coop_enemy_forms_game.h): our own enemy form, the game's own actor of the pack's
    // CoopForm_* (Copy::real), solo too. Keys have bit 59 set (kFormKeyBit).
    static constexpr std::uint64_t kFormKeyBit = 1ull << 59;
    void SetForms(std::uint64_t main_base, std::vector<Copy> copies);
    // Any thread (Trial of Courage P0a, coop_rogue_effects_game.h): the Effect Runner's own made actors (the game's
    // own Item_Bomb, Copy::real; act explode once made), solo too. Keys have bit 57 set (kRogueKeyBit).
    static constexpr std::uint64_t kRogueKeyBit = 1ull << 57;
    // P1b: the actors of `live` (Live()) whose key has kRogueKeyBit: the Runner's own made ones (Sync::SetRunnerMade).
    static std::set<std::uint64_t> RogueAddresses(const std::map<std::uint64_t, std::uint64_t>& live);
    void SetRogue(std::uint64_t main_base, std::vector<Copy> copies);
    // Present thread (row 342 P3, coop_form_copies_game.h): the copies of the other players' forms, the pack's
    // CoopFormCopy_* (Copy::real). Keys have bit 58 set (kFormCopyKeyBit).
    static constexpr std::uint64_t kFormCopyKeyBit = 1ull << 58;
    void SetFormCopies(std::uint64_t main_base, std::vector<Copy> copies);
    // Present thread (coop_story_elite.h): the game's own actors that wear a lasting effect key of their own ELink
    // user. Each is played once per body (the game's own search and emit): another actor under the same id, after a
    // load or a scene change, gets it again.
    struct Tell {
        std::uint64_t id = 0;     // its placement hash
        std::uint64_t actor = 0;  // its body now
        std::uint64_t vtable = 0;
        std::string key;
    };
    void SetTells(std::uint64_t main_base, std::vector<Tell> tells);
    // Present thread: enemy shots of copy enemies to delete (Sync::Doom).
    // Each is deleted once, with the game's delete request, only if it is
    // still on the actor list with the same vtable and is none of ours.
    void SetDoomed(std::vector<Doomed> doomed);
    // Phase 2 (bomb share): our own taken bombs whose fuse ran out. Each gets
    // its life set to 0 once (the game's own explosion, as a copy is blown)
    // if the actor still has the vtable.
    void SetBlowOwn(const std::vector<Doomed>& blow);
    std::size_t Deleted() const;  // enemy shots deleted so far
    std::map<std::uint64_t, std::uint64_t> Live() const;  // key to actor
    // True while a long-lived copy (an enemy) would wait for a slot: the test of the create step itself. A copy being
    // made counts, a prop of any game does not (its slots are its own; its key alone does not say it is a prop).
    // Any thread: the calc thread says it each frame and at each create (slots_ is its own, under no lock).
    bool EnemySlotsFull() const { return enemy_slots_full_.load(std::memory_order_relaxed); }
    // anim-sync-all P2: the live copies another player's poses drive (Copy::pose_of of the last SetInput), as
    // CoopPose targets (order: the key; Sync's keys grow, so the newest shot of one model wins, B2).
    std::vector<CoopPose::CopyTarget> PoseTargets() const;
    // Present thread: the stand-ins the installed puppet pack has
    // (StandInsIn). None (the default): every copy is the game's own actor.
    void SetStandIns(std::set<std::string> names);
    // Row 177: our Link's actor (CoopObjects::OurLinkActor; 0 none), and the keys of the shot copies it sent back
    // since the last take (CoopShotReflect::OurHit on the copy's own hit lists), each once.
    // Row 622: also whether our Link is in the world (0: a load, the title): no create is asked while he is not.
    void SetOurLink(std::uint64_t link) {
        our_link_.store(link, std::memory_order_relaxed);
        link_told_.store(true, std::memory_order_relaxed);
    }
    // rca-trial-no-enemies-0144: nobody tells our Link any more (a frame with no session and no Trial run): back to
    // "never told", so a 0 told at the last load does not shut the create gate for good (solo forms after a run).
    void ForgetOurLink() {
        link_told_.store(false, std::memory_order_relaxed);
        our_link_.store(0, std::memory_order_relaxed);
    }
    // design-copy-giveup-retry-0141 (rule E): the local scene this frame ("" = not known, no scene read). A creating
    // copy asked in one scene and not made before the told scene is another (not empty) one is ended: the load ends
    // the game's request (as CoopPuppet's CreateEndedByLoad), and the copy is asked afresh in the new scene. Present
    // thread, every frame, solo too (Glue::Frame tells it before any early return).
    void SetScene(std::string scene) {
        std::lock_guard lock(mutex_);
        scene_ = std::move(scene);
    }
    // Phase 0's word only: our Link is in an event (CoopObjects::LocalEvent).
    void SetInEvent(bool in_event) { in_event_.store(in_event, std::memory_order_relaxed); }
    // design-copy-giveup-retry-0141: where the director is with the copy of a key (any thread, as of its last frame).
    // none: not asked (or not wanted); asking: a create asked, no request seen yet; loading: the game's request is in
    // state 0-2; retrying: the create ended without an actor and is asked again; live: made; given_up:
    // kCreateRetries re-asks failed too (asked again after the next scene change or when creates are no longer held);
    // queued (fix-hv-spirit-415-0141): wanted and due, no create asked yet (every slot busy, our Link not in the world:
    // a load, or the game's actor manager unread); it is asked the frame that ends.
    enum class Making { none, asking, loading, retrying, live, given_up, queued };
    Making CreateState(std::uint64_t key) const;
    std::map<std::uint64_t, Making> CreateStates() const;  // every key not none (one lock: consumers on other threads)
    std::size_t LateFills() const;  // phase 0: requests first seen later than the frame after their create call
    // Told each copy's key when its actor is made (the calc thread, in the director's own step). Issue 337: our
    // downed child's Crawl waits for the CrawlAnchor copy to be live (coop_dbno_body.h AnchorLive). Set once at start.
    void SetOnMade(std::function<void(std::uint64_t key)> on_made) { on_made_ = std::move(on_made); }
    std::vector<std::uint64_t> TakeReflected();
    // bomb-putaway-0131: the bomb copies (Copy::key) our Link's Lifter holds this frame (its held id is the copy
    // actor's own id, CoopLiftPlayer::HeldOf): the take's trigger, and the director leaves them to the game's lift.
    std::set<std::uint64_t> LiftedByUs() const;
    // Row 501 F3a (design-fix-501 F3 a2): the copies (Copy::key) live as their held stand-in this frame.
    std::set<std::uint64_t> HeldStandInsLive() const;
    // fix-owner5c-u6: the pack has `actor`'s held stand-in (HeldStandIn) and it was not dropped kStandInTries times.
    bool HeldStandInReady(std::string_view actor) const;
    // Row 390: what our Link's Lifter held at the director's last step (its state and held actor id); nothing
    // when it could not be read (no Link yet).
    std::optional<CoopLiftPlayer::GameHeld> OurHeld() const;
    // A stand-in that failed this many times in a row (create failed, timed
    // out or dropped, or no actor taken) is not asked for again this session.
    static constexpr int kStandInTries = 3;

    // The calc thread, at each `svc #0xf4` the puppets did not take.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call,
                                         std::uint64_t result, std::uint64_t now_ms);

private:
    // waiting (design-copy-giveup-retry-0141): its create ended without an actor; asked again in this slot after
    // retry_after_ms of play.
    enum class Phase { creating, waiting, live, done };
    struct Slot {
        std::uint64_t key = 0;  // 0 free
        std::string actor;
        Phase phase = Phase::creating;
        std::uint64_t request = 0;
        std::uint64_t taken = 0;
        std::uint64_t vtable = 0;
        std::uint64_t since_ms = 0;
        std::uint64_t played_ms = 0;  // row 622: play (kPlayStepMs) since its create was asked
        bool exploded = false;
        // Made from the stand-in pack (StandIn): placed as the puppet is
        // (place and the pending transform), with no setter call.
        bool stand_in = false;
        bool effects = false;   // the EffectStandIn: it has the shootable's ELink user
        bool trail = false;     // the TrailStandIn (also `effects`)
        bool emitted = false;   // Copy::effect was played (or could not be) once
        bool sounded = false;   // Copy::sound was played (or could not be) once
        std::uint8_t looked = 0;  // Copy::look_keys emitted (or refused) once each
        std::string copy_of;  // the shared actor's name (Copy::actor)
        bool prop = false;    // Copy::prop: in the props' share
        bool reflected = false;  // row 177: our Link sent this shot copy back (said once)
        int hits_noted = 0;      // row 177: its hit lists logged (at most 3 times, when not empty)
        bool launched = false;  // Copy::launch was given (or could not be) once
        std::uint64_t let_go_since_ms = 0;  // row 414 step 2: its delete waits for a holder's Lifter to let go
        // design-copy-giveup-retry-0141
        int tries = 0;                     // create calls made for this key in this round (1: the first)
        std::uint64_t retry_played_ms = 0;  // play since its create ended (Phase::waiting)
        std::uint64_t retry_after_ms = 0;   // ... the play it waits before it is asked again
        std::string reason;                // why its last create ended without an actor
        std::uint64_t call_result = 0;     // what the create call returned
        std::string scene;                 // the local scene its create was asked in ("" not known yet)
        int frames = 0;                    // frames since the create call
        bool cell_seen = false;            // its handle cell was seen filled
        int loading_state = -1;            // the game's request state while 0-2 (-1 none seen)
        std::uint64_t loading_said_ms = 0;  // played_ms at which "still loading" is said next
        bool link_gap = false;             // our Link left the world (same scene) while it was being made
    };
    enum class Pending { none, malloc, create, take, drop, remove, search, emit, launch, tell_search, tell_emit };

    void NewFrame(CoopPuppet::Guest& guest, std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, std::uint64_t now_ms);
    // The game's setter (the actor's vtable slot 0x218) for a copy whose
    // place was written this frame. Not counted in kMaxCallsPerFrame.
    std::optional<CoopPuppet::Call> NextSetter(CoopPuppet::Guest& guest);
    // Issue 169: the copy's animation (Copy::animation). Not counted in
    // kMaxCallsPerFrame either: one play or one frame set per copy a frame.
    std::optional<CoopPuppet::Call> NextPlay(CoopPuppet::Guest& guest);
    // Issue 166: the game's own xlink search, then (EmitCall) its emit, for a
    // live copy with a Copy::effect not played yet.
    std::optional<CoopPuppet::Call> NextEmit(CoopPuppet::Guest& guest);
    std::optional<CoopPuppet::Call> EmitCall(CoopPuppet::Guest& guest, std::size_t i);
    // Copy::launch: OneShotPhysicsRigidBodySetVelocityMps's own call for the live copy of slot `i`.
    std::optional<CoopPuppet::Call> LaunchCall(CoopPuppet::Guest& guest, std::size_t i, const Vec3& speed);
    std::uint64_t NameCellOf(CoopPuppet::Guest& guest, const std::string& name);
    std::uint64_t ELinkUser(CoopPuppet::Guest& guest, std::uint64_t actor) const;
    // The SLink user (the sound's: XLink component + 0x78), or 0.
    std::uint64_t SLinkUser(CoopPuppet::Guest& guest, std::uint64_t actor) const;
    std::uint64_t XLinkUser(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t at) const;
    std::uint64_t SlotBase(std::size_t i) const { return block_ + i * kSlotSize; }
    const Copy* Wanted(std::uint64_t key) const;
    void Say(const std::string& text) const;
    // design-copy-giveup-retry-0141: the create of a slot ended without an actor for 'reason'; 'line' says so (said
    // here with the retry's words). Asked again (Phase::waiting), given up, or done as before (stand-ins, effects,
    // trails, impact actors and our own forms keep their own rules).
    void Ended(Slot& slot, const std::string& reason, std::string line, bool no_request);
    // The create call of 'copy' into slot i (its 'tries'th create), or nothing (a write failed).
    std::optional<CoopPuppet::Call> CreateIn(CoopPuppet::Guest& guest, const Copy& copy, std::size_t i,
                                             std::uint64_t manager, std::uint64_t create_default,
                                             std::uint64_t now_ms, int tries);

    std::size_t UsedCopySlots(bool shots) const;  // slots busy with a shared enemy, with or without the shot lane's
    bool LongLivedFull() const;                   // (both: the calc thread only)
    std::atomic<bool> enemy_slots_full_{false};   // EnemySlotsFull

    Log log_;
    std::function<void(std::uint64_t key)> on_made_;  // SetOnMade
    mutable std::mutex mutex_;
    std::uint64_t next_base_ = 0;  // guarded
    std::vector<Copy> next_;       // guarded
    std::uint64_t next_ms_ = 0;    // guarded: row 392: the steady ms next_'s places are for (SetInput)
    std::uint64_t next_enemy_base_ = 0;  // guarded
    std::vector<Copy> next_enemies_;     // guarded
    std::uint64_t next_drop_base_ = 0;   // guarded
    std::vector<Copy> next_drops_;       // guarded
    std::uint64_t next_ride_base_ = 0;   // guarded
    std::vector<Copy> next_rides_;       // guarded
    std::uint64_t next_form_base_ = 0;   // guarded
    std::vector<Copy> next_forms_;       // guarded
    std::uint64_t next_form_copy_base_ = 0;  // guarded
    std::vector<Copy> next_form_copies_;     // guarded
    std::uint64_t next_rogue_base_ = 0;      // guarded
    std::vector<Copy> next_rogue_;           // guarded
    std::map<std::uint64_t, std::uint64_t> live_;  // guarded
    std::uint64_t next_tell_base_ = 0;       // guarded
    std::vector<Tell> next_tells_;           // guarded
    std::vector<Tell> tells_;
    std::map<std::uint64_t, std::uint64_t> told_;  // id -> the body its tell was asked for
    std::optional<Tell> telling_;            // the search/emit under way is a tell's
    bool tell_found_ = false;
    std::optional<CoopPuppet::Call> NextTell(CoopPuppet::Guest& guest);
    std::optional<CoopPuppet::Call> TellEmit(CoopPuppet::Guest& guest);
    std::uint64_t TellBase() const { return block_ + kSlots * kSlotSize + kNameCells * kNameCell; }
    std::map<std::uint64_t, std::uint8_t> pose_of_;  // guarded: anim-sync-all P2, Copy::pose_of by key (SetInput)

    std::uint64_t base_ = 0;
    std::vector<Copy> copies_;
    // Row 392: each followed copy (Copy::velocity) drawn in even steps each game frame, by key.
    std::uint64_t copies_ms_ = 0;  // the steady ms copies_' places are for
    double frame_ms_ = 0.0;        // this game frame's time made even (cadence_)
    CoopFollow::Cadence cadence_;
    std::map<std::uint64_t, CoopFollow::Follower> follow_;
    std::set<std::uint64_t> started_;  // keys created: not twice, unless remade
    // Copies that went by themselves and are made again (Copy::remakes).
    struct Remade {
        std::uint8_t count = 0;
        std::uint64_t gone_ms = 0;
    };
    std::map<std::uint64_t, Remade> remade_;
    bool Due(const Copy& c, std::uint64_t now_ms) const;
    std::uint64_t block_ = 0;
    bool allocating_ = false;
    std::uint64_t retry_ms_ = 0;
    std::vector<Slot> slots_ = std::vector<Slot>(kSlots);
    Pending pending_ = Pending::none;
    std::size_t pending_slot_ = 0;
    int calls_ = 0;
    std::vector<std::size_t> setters_;  // slots placed this frame
    std::vector<std::size_t> plays_;    // slots with an animation this frame
    std::vector<std::size_t> emits_;    // slots with an effect to play this frame
    bool emit_found_ = false;           // the search found the key: emit next
    bool emit_sound_ = false;           // the search/emit under way is Copy::sound's (SLink user)
    bool emit_look_ = false;            // ... is one of Copy::look_keys (ELink user; weapon looks P5)
    std::uint8_t emit_look_key_ = 0;
    unsigned look_notes_ = 0;
    std::size_t sounds_done_ = 0;
    std::map<std::string, int> effect_fails_;  // EffectStandIn failures in a row, by shared actor
    std::set<std::string> no_effects_;         // ... kStandInTries times: the plain stand-in again
    std::map<std::string, int> trail_fails_;   // TrailStandIn failures in a row, by shared actor
    std::set<std::string> no_trails_;          // ... kStandInTries times: the EffectStandIn again
    std::size_t emits_done_ = 0;
    std::size_t emit_notes_ = 0;
    std::map<std::string, std::size_t> name_cells_;  // animation name to its cell
    std::set<std::string> stand_ins_;            // guarded: what the pack has
    // Shared actors whose stand-in failed kStandInTries times in a row:
    // copied as the game's own actor from then on.
    std::set<std::string> no_stand_in_;
    std::vector<Doomed> doomed_;                     // guarded
    std::vector<Doomed> blow_own_;                   // guarded
    std::vector<std::uint64_t> reflected_;           // guarded (row 177)
    std::set<std::uint64_t> lifted_by_us_;           // guarded (bomb-putaway-0131, LiftedByUs)
    std::set<std::uint64_t> held_stand_ins_;         // guarded (row 501 F3a, HeldStandInsLive)
    // Row 501 F3b: each holder's bomb candidate last frame (object_hold::KeepCandidate), the director's own.
    std::array<std::uint64_t, CoopLiftPlayer::object_hold::kPlayers> bomb_candidate_{};
    std::optional<CoopLiftPlayer::GameHeld> our_held_;  // guarded (row 390, OurHeld)
    std::set<std::uint64_t> lifted_said_;            // the director's own: logged once a hold
    bool OurLifterHolds(CoopPuppet::Guest& guest, const std::optional<CoopLiftPlayer::GameHeld>& held,
                        const Slot& slot, std::set<std::uint64_t>& lifted) const;
    std::string scene_;                         // guarded (SetScene)
    std::string scene_now_;                     // the scene told for this frame (the director's own copy)
    std::string last_scene_;                    // the last not-empty scene told (the director's own)
    bool scene_went_empty_ = false;             // phase 0: the scene went "" since last_scene_
    bool was_in_world_ = true;                  // phase 0: InWorld() at the last frame
    std::uint64_t world_wait_since_ = 0;        // rca-trial-no-enemies-0144: creates due, gate shut since (ms; 0 not)
    bool world_wait_said_ = false;              // its line said for this shut
    bool held_last_ = false;                    // CoopPuppet::CreatesHeld() at the last frame
    std::atomic<bool> in_event_{false};         // SetInEvent
    std::set<std::uint64_t> given_up_;          // keys given up this round (kept in started_)
    std::map<std::uint64_t, Making> making_;    // guarded: CreateState
    std::size_t late_fills_ = 0;                // guarded: LateFills
    std::uint64_t slots_full_since_ = 0;        // all slots busy since (ms; 0 not)
    bool slots_full_said_ = false;
    std::atomic<std::uint64_t> our_link_{0};
    std::atomic<bool> link_told_{false};  // row 622: SetOurLink was called (else our Link is taken as in the world)
    std::uint64_t last_frame_ms_ = 0;     // row 622: the last NewFrame's now_ms
    std::uint64_t frame_played_ms_ = 0;   // row 622: the play since that frame (0: a load, no Link)
    bool InWorld() const {
        return !link_told_.load(std::memory_order_relaxed) || our_link_.load(std::memory_order_relaxed) != 0;
    }
    std::map<std::uint64_t, std::uint64_t> done_doomed_;  // address to when deleted (ms)
    std::size_t deleted_ = 0;                        // guarded
    std::optional<CoopPuppet::Call> NextDoomed(CoopPuppet::Guest& guest, std::uint64_t now_ms);
    std::map<std::string, int> stand_in_fails_;  // in a row, by shared actor
};

Director& TheDirector();
// rca-trial-no-enemies-0144: what Glue::Frame tells the director of our Link on a frame it walks no actors: no scene
// (a load, the title) -> 0; a session -> nothing (its walk tells him); alone (a Trial run) -> the Link CoopObjects'
// walk noted (stale after its 1.5 s: a load still shuts the gate), else 0.
inline std::optional<std::uint64_t> LinkToTell(bool scene, bool session, std::optional<std::uint64_t> walk_link) {
    if (!scene) return std::uint64_t{0};
    if (session) return std::nullopt;
    return walk_link.value_or(0);
}
// Present thread: a frame with no session and no Trial run (LocalFrameOff): nobody tells our Link (ForgetOurLink).
void NoTeller();
// Registers the director with the svc cave once (the spawn sync and the
// shared enemies' rolled copies both use it).
void UseDirector();

// The hook: present thread, once per frame after the session's frame.
// Does nothing when LICHII_COOP_SPAWN=0 or unless puppets (the cave) are on.
void Frame(Core::System& system, coop::host::Session* session, const std::optional<std::string>& scene,
           std::uint64_t server_now_us);
// Network thread, from the session's on_event.
void OnEvent(const coop::net::Event& event);

} // namespace CoopSpawn
