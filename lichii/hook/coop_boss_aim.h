// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// design-boss-target-steer-0142 phase 1 (Gohma): who a steered boss goes at, and the hits it landed on another player's
// real-Player copy in its owner's game. Pure rules (tests/lichii/boss_aim_test.cpp); the hook (coop_boss_game.cpp
// AimFrame) reads the places and puts the chosen body in the boss's Target slot 0 through the game's own
// ActorLink::Set; the object walk (coop_objects_sync.cpp) carries the pick and the hits in the boss's samples
// (ObjectComponent::aim), and the hit player's own game takes each hit on its own Link (CoopObjects::HurtOurLink).
// One decision maker: only the boss OWNER's game picks; a copy's game only shows the same pick (its copy boss faces
// that player) and takes the hits aimed at its own Link. No session (Solo): nothing here is called.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace CoopBossAim {

// The nearest rule's hysteresis: the boss keeps its player until another is this much nearer (design phase 1).
inline constexpr float kHysteresisM = 2.0f;
// fix-boss-target-t1b-0151: a fit player this near the boss takes the pick at once while the current pick is farther
// than this (not held by an attack, the hitter rule or the gate). Two players both this near keep the one picked.
inline constexpr float kCloseM = 3.0f;
// A player farther from the boss than this is not in its fight (outside the boss's area: never chosen). Guess
// (logged): every boss room of the eight dungeons fits in it.
inline constexpr float kAreaM = 40.0f;
// How long one hit rides the boss's samples (they may be lost; the receiver takes each seq once), as row 230's.
inline constexpr std::uint64_t kHitShowUs = 1'500'000;

// A Target slot's ActorLink sits at slot + 0x08 (record +0x10, generation +0x18: CoopBossWatch::aim_addr). The game's
// own write of an actor into an ActorLink is ActorLink::Set main+0x2bc440 (link, actor, u16 0), as our lock-on's
// (coop_pvp_native.h kActorLinkSet; it stores [actor+0x1b0] and [actor+0x18] and lets the old actor go first).
inline constexpr std::uint64_t kSlotLink = 0x08;
inline constexpr std::uint64_t kActorLinkSet = 0x2bc440;
inline constexpr std::uint64_t kActorPosition = 0x31c;  // 3 x f32 (coop_boss_shots.h)
// The most Sets per boss per second: the game's own node may write slot 0 again (N3); we put ours back at most this
// often and say how often we had to.
inline constexpr std::uint32_t kSetsPerSecond = 4;
// Phase 2: the player who last hit the boss is gone at for this long (design: "last hitter for 4 s").
inline constexpr std::uint64_t kHitterUs = 4'000'000;

// The bosses in kSteeredBosses (their N4 rows are clean, docs/boss-multiplayer.md "Boss target steer"), and with
// all (design-boss-owner-model-0144 phase 1b, switch CoopCoreSwitches::BossSteerAll, key boss_steer_all) those in
// kSteeredAllBosses too. The one-argument form reads the switch. The server's no-turn row
// (server/boss_turns.hpp TurnRule::steered; every boss with boss_one_owner, phase 1a) is the server's own.
bool Steered(std::string_view actor, bool all);
bool Steered(std::string_view actor);
// The bosses steered so far (one added per phase 3 commit, each a clean N4 row).
inline constexpr std::string_view kSteeredBosses[] = {
    // Phase 3. N4 clean: QueryPerceptionFilterConditionIsPlayerInteracted is his bomb pick, not his target; his
    // roll corner stays in slot 1.
    "Enemy_DungeonBoss_Dodongo",
    "Enemy_DungeonBoss_Barinade",  // N4 clean; her parts with owners of their own keep their own targets
    "Enemy_DungeonBoss_Volvagia",  // N4 clean (event only)
    // N4 clean (none by name). His second half is a plain part of his group (the server reads his row) but fights
    // as its own body with its own Target slot: steered where this game's walk names it (guess, logged).
    "Enemy_DungeonBoss_Ganon",
    "Enemy_DungeonBoss_Ganon_SecondHalfBattle",
    "Enemy_DungeonBoss_Gohma",  // phase 1; N4 clean (only her event's OneShotSetOwnAsInstrumentPlayer)
};
// design-boss-owner-model-0144 phase 1b: the N4 check of every other boss (docs/boss-multiplayer.md "Boss target
// steer", phase 1b). Passes: none of its AI nodes reads a Player-only state of its TARGET that picks an attack or acts
// on a player; its target reads are place, direction, validity, sameness or defeat (they read a real-Player copy as
// well as our Link). A read of OUR Player (lens of truth, hiding hole, out of room) does not depend on the target and
// is the same steered or not.
inline constexpr std::string_view kSteeredAllBosses[] = {
    // No target state node; his flying and land attacks read the target's place only. His rally ball is each game's
    // own shot until phase 4 (the copy player returns their own game's ball, as Barinade's beam).
    "Enemy_DungeonBoss_PhantomGanon",
    // Ganondorf_Common_IsSpecialAttackForNearPlayer is a board bool his punch sets from the distance to his target.
    "Enemy_DungeonBoss_Ganondorf",
    // His body reads only QueryTargetIsValid (QueryGetPlayerStatusIsActiveGlassTruth is our own Player's lens). His
    // hands follow his pick (FollowsRoot); in the orders that take hold of the player they keep our Link
    // (HandKeepsOurLink).
    "Enemy_DungeonBoss_BongoBongo",
    "Enemy_DungeonBoss_BongoBongo_LeftHand",
    "Enemy_DungeonBoss_BongoBongo_RightHand",
    // design-boss-darklink-morpha-0144 C1: her N4 fail (QueryTargetIsSwim picks her attack from the target's swimming)
    // is met by her land filter (LandOnly: a swimming player is no candidate, so the node reads false for every pick
    // but our own Link, which the game reads itself). She keeps our Link in the Spin attack, the grab (KeepsOurLink).
    // Her tentacles keep the target of their own search (KeepsOwnTarget); steered only for their hits on a copy.
    "Enemy_DungeonBoss_Morpha",
    "Enemy_DungeonBoss_Morpha_Tentacle",
    // Mid-bosses: only the common enemy nodes (TargetIsValid / IsDefeated / IsInaccessible) and their events.
    "Enemy_MiddleBoss_BigOcto",
    // meg-wipe-0153 / fix-meg-height-0152: nothing is ever set on her (KeepsOwnTarget: a slot 0 set from outside starts
    // LandBattle anew, which waits for good for her living doubles to go). Her own search does pick other players'
    // bodies, so she is in this list for the rest of it: such a body stays at its player's place (FIGHT KEEP,
    // HoldsTargetBody) and her hits on it go to that player's game.
    "Enemy_MiddleBoss_Poe_Meg",
    "Enemy_MiddleBoss_FlareDancer",  // IsCheckPlayerAttackOnly is a param of her hookshot-hit sensor (false)
    // QueryTargetIsSameTarget (sameness) and the pair's CoopSwitch read places; ContactSurfaceMaterial is physics.
    "Enemy_MiddleBoss_Lizalfos",
    // QueryTargetIsSameTarget; ForbidAttackPermission is the game's per-target attack slot (any target);
    // QueryTargetGetIsActiveSkipASEvent only sets his own IsTargetPosLock during a large attack (a copy: no lock, the
    // swing still goes at its place).
    "Enemy_MiddleBoss_IronKnuckle_Nabooru",
};
// The bosses whose N4 check FAILED (phase 1b): they keep one owner unsteered (they go at the owner's Link). Said once
// per fight in the owner's game ('boss aim: <boss> not steered').
struct NotSteered {
    std::string_view actor;
    std::string_view why;
};
inline constexpr NotSteered kNotSteered[] = {
    {"Enemy_DungeonBoss_Twinrova", "QueryTargetGetTargetEquipedMirrorShieldAbsorbElement picks her element"},
    {"Enemy_DungeonBoss_Kotake", "QueryKotakeKoumeGetBattleTargetMirrorShieldState picks her shot"},
    {"Enemy_DungeonBoss_Koume", "QueryKotakeKoumeGetBattleTargetMirrorShieldState picks her shot"},
    {"Enemy_KotakeKoumeBattleManager", "the sisters read the target's Mirror Shield state"},
    {"Enemy_DeadHand", "his hands' grab acts on the Player (PredationEatDamageToPlayer, QueryIsPlayerChild)"},
    {"Enemy_MiddleBoss_GerudoThief", "QueryPlayerGetCurrentActionVerb / TargetIsInAttackMotionLastFrame pick her counter"},
    {"Enemy_MiddleBoss_GerudoThief_02", "QueryPlayerGetCurrentActionVerb / TargetIsInAttackMotionLastFrame pick her counter"},
    {"Enemy_MiddleBoss_GerudoThief_03", "QueryPlayerGetCurrentActionVerb / TargetIsInAttackMotionLastFrame pick her counter"},
    {"Enemy_MiddleBoss_GerudoThief_04", "QueryPlayerGetCurrentActionVerb / TargetIsInAttackMotionLastFrame pick her counter"},
    {"Enemy_MiddleBoss_DarkLink", "his mirror copy runs its own AI by design (outside the owner model)"},
};
// Why a boss is not steered (a kNotSteered row), none for a steered or unknown name.
std::optional<std::string_view> NotSteeredWhy(std::string_view actor);

// One player who may be gone at. player 0 = our own Link (the owner's), else the other player's number.
struct Candidate {
    std::uint8_t player = 0;
    coop::protocol::Vec3 at{};
    bool ok = false;  // shown as a real-Player copy (not parked, not a pack look), not downed
};
// design-boss-target-all-0151 T1: a remote player's candidate is placed by their own sampled place while their real
// Player is a body a boss may aim at (shown, or kept in place for a fight: CoopPuppet::FightCandidatePlace), not by
// reading that copy: a swap frame between their two bodies never drops them from the pick. None: unfightable (downed,
// away) or no such body (parked away for a cutscene, lift reach, a carry).
inline std::optional<Candidate> FromPlace(std::uint8_t player, bool unfightable,
                                          const std::optional<coop::protocol::Vec3>& place) {
    if (unfightable || !place) return std::nullopt;
    return Candidate{player, *place, true};
}
// Phase 2: what the owner's game knows of the boss this frame besides places (Board::MoodOf).
struct Mood {
    std::optional<std::uint8_t> hitter;  // who hit it within kHitterUs (0 = our Link)
    std::uint64_t hit_at = 0;            // when that hit was (Policy tells a new hit from an old one by it)
    std::uint64_t newest_at = 0;         // the last hit by anybody, one who waits for a turn too (0: not known)
    bool stunned = false;                // its own stun animation plays (IsStunFor): the nearest, not the hitter
    std::optional<std::uint8_t> volley;  // a boss with a ball rally: its random pick (CoopBossRally::FirstPick)
    // The final volley (bit n: player n, bit 0 our Link): not one of those it still waits for, so being close does not
    // take the pick from `volley`. 0 in every other volley.
    std::uint32_t not_close = 0;
};
enum class Why : std::uint8_t { nearest, hitter, stunned, volley };
struct Pick {
    std::uint8_t player = 0;
    float metres = 0.0f;
    bool changed = false;  // another player than the frame before (or the first pick)
    Why why = Why::nearest;
    bool close = false;  // T1b: the close rule took this pick (within kCloseM, the last pick farther): the gate lets it in at once
    // A helper's changed pick, why (its log line): its first; whoever hit it; the player it had may not be chosen now (in
    // an event, loading, down, away, no body here); that player is past kAreaM; one move to the player with fewer.
    enum class Moved : std::uint8_t { none, first, hit, out, far, even };
    Moved moved = Moved::none;
    bool hit_new = false;  // a helper's: whoever it goes at has just hit it (it may have gone at them already)
};
std::string_view WhyName(Why why);
std::string_view MovedName(Pick::Moved moved);

// The owner's rule, per boss: the nearest player in the area, kept until another is kHysteresisM nearer.
class Policy {
public:
    // Phase 2: stunned -> the nearest; else a hitter who may be chosen (ok, in the area) -> the hitter; else the
    // nearest with hysteresis. Phantom Ganon and Ganondorf (kSteeredAllBosses, phase 1b): mood.volley comes before
    // the hitter and the nearest, so the first ball of a volley goes at a random player.
    // hold (design-boss-darklink-morpha-0144 C1, AttackHold): the pick of the frame before stays while it may still
    // be chosen (ok, in the area), whoever is nearer or hit last; it is chosen anew only between attacks.
    // fix-boss-target-t1b-0151: before all of these, the nearest within kCloseM takes the pick while the kept one is
    // not close (or there is none).
    // fix-boss-aim-close-player-0152: close = came within kCloseM and has not gone past kCloseM + kHysteresisM since.
    // A close kept player and a hitter or volley pick farther off do not trade the pick every frame: the later event
    // has it. A hit takes it from the close player until kHitterUs after the last hit; a player who comes close after
    // the hit takes it until the next hit. A random volley pick never takes it from a close player.
    std::optional<Pick> Choose(std::uint64_t boss, const coop::protocol::Vec3& boss_at,
                               std::span<const Candidate> candidates, const Mood& mood = {}, bool hold = false,
                               float margin = kHysteresisM);
    // PickTurns: the pick is the player slot 0 holds (a change the gate did not let in is given up).
    void Adopt(std::uint64_t boss, std::uint8_t player) { state_[boss].player = player; }
    void Keep(std::span<const std::uint64_t> bosses);  // bosses not listed are forgotten
    void Forget() { state_.clear(); }

private:
    struct State {
        std::optional<std::uint8_t> player;  // the pick of the frame before
        std::uint32_t close = 0;             // bit n: player n is close
        std::optional<std::pair<std::uint8_t, std::uint64_t>> hit;  // the last hit seen (who, Mood::hit_at)
        bool hit_leads = false;  // that hit came after the last player who took the pick by coming close
        std::uint64_t came_after = 0;  // Mood::newest_at when that player came close
    };
    std::map<std::uint64_t, State> state_;
};

float Distance(const coop::protocol::Vec3& a, const coop::protocol::Vec3& b);

// larvae-targets: the small enemies a boss makes in its fight (parts of its group, all run by the boss's owner). Their
// own search takes the first Link it sees and keeps them, so a whole brood goes at one player. The owner's game
// shares them out among the players in the fight (HelperShare) and puts each one's player in its Target slot 0 as a
// steered boss's (same gate, same ActorLink::Set, same samples for the pick and the hits). They are no steered boss:
// no keeper, no refill, no fight place, no watch lines. Only with another player here: alone the game's own choice.
// N4 (docs/boss-multiplayer.md): both read their target's place, distance and validity only (the baby's
// IsPlayerInteracted is its bomb pick, as King Dodongo's). Barinade's jellyfish and arms and Big Octo's bubbles have
// no Target slot in their AI, Meg's dummies use theirs to go round with her: nothing to share out.
// The babies of King Dodongo's own fight are Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo (run NEXT2-193: they dig out,
// run and bite); Enemy_BabyDodongo is the same small enemy of the rooms, listed for a fight that has one.
inline constexpr std::string_view kSharedHelpers[] = {"Enemy_Gohma_Larva", "Enemy_BabyDodongo",
                                                     "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo"};
bool SharedHelper(std::string_view actor);

// Who each helper goes at: whoever hit it within kHitterUs; else the player it has, while they may be chosen (ok, within
// kAreaM); else the one with the fewest helpers, the nearest of those. When two players' numbers differ by 2 or more
// (a player came back, a hit is old) one helper a frame moves to the player with fewer. A hitter's pick is `close`: the
// gate lets it in at once (the hit cut what it did, and a wait of kGateDwellUs is as long as the hit counts).
class HelperShare {
public:
    struct Helper {
        std::uint64_t key = 0;
        coop::protocol::Vec3 at{};
        std::vector<Candidate> candidates;
        std::optional<std::uint8_t> hitter;  // Mood::hitter
    };
    // One frame, every helper of ours at once; the picks in the same order (none: nobody may be chosen). A helper not
    // listed is forgotten.
    std::vector<std::optional<Pick>> Choose(std::span<const Helper> helpers);
    void Forget() {
        last_.clear();
        hit_.clear();
    }

private:
    std::map<std::uint64_t, std::uint8_t> last_;
    std::map<std::uint64_t, std::uint8_t> hit_;  // helper -> the hitter it goes at (Pick::hit_new)
};

// bongo-poison-idle (NEXT2-160 flaws 1 and 2): a boss with a stage (Bongo Bongo) gets one pick per attack, made right
// after the last attack ended. His pause between two attacks is about 4 s, as long as kGateDwellUs: a change that waited
// at the gate went in just as the next attack started, and that attack ended in the same moment. His body sways, so two
// players who stand still trade the nearest place by more than kHysteresisM: kStageMarginM for him.
// hold: the pick stays (Policy::Choose). settled: slot 0 is not set any more for this attack, and the pick is the player
// it holds. Not for a held player who may not be the target any more (StageDrops, a Candidate not ok).
inline constexpr float kStageMarginM = 4.0f;
inline constexpr std::uint64_t kTurnUs = 1'000'000;
// The turn opens only when an attack ends, and he attacks only while his own test puts slot 0's target on the drum. Ours
// (OnStage) is read from his code, so a player at the drum's edge can be on it for us and not for him: no attack starts
// and none ends. So after kNoAttackUs of waiting (his pause of 4 s and his wait of 5 s) with no attack of his own, and
// another player on the drum, the held one is `out` until his next attack: the pick and slot 0 go to another at once.
// Each next one with no attack is out too; when nobody else is left, all but the held one may be picked again.
// Only the time he really waits counts (Wait::waiting): not a stun, an event or any other move of his.
inline constexpr std::uint64_t kNoAttackUs = 10'000'000;
inline constexpr std::int32_t kStageWaitVerb = 40;  // his body's main action verb between two attacks
class PickTurns {
public:
    struct Now {
        bool hold = false;
        bool settled = false;
        std::uint32_t out = 0;  // these players are no candidates now (bit n: player n)
    };
    struct Wait {
        bool waiting = false;               // he waits in this frame
        bool own_attack = false;            // an attack of his own runs in this frame (not a reaction, nor its tail)
        std::optional<std::uint8_t> held;   // the player slot 0 holds
        std::uint32_t fit = 0;              // the players on the stage who may be the target (bit n: player n)
    };
    // attacking: the boss's own attack sequence; nothing (not read): no turns, as before.
    Now See(std::uint64_t boss, std::uint64_t now_us, std::optional<bool> attacking, const Wait& wait);
    Now See(std::uint64_t boss, std::uint64_t now_us, std::optional<bool> attacking) {
        return See(boss, now_us, attacking, Wait{});
    }
    void Changed(std::uint64_t boss);  // the pick changed: no second change in this turn
    void Keep(std::span<const std::uint64_t> bosses);  // bosses not listed are forgotten
    void Forget() { state_.clear(); }

private:
    struct State {
        bool attacking = false;
        bool changed = false;
        std::uint64_t open_at = 0;  // the last attack ended (or the boss was first seen)
        std::uint64_t seen_at = 0;
        std::uint64_t waited = 0;   // waiting since his last attack, with another player on the stage
        std::uint32_t out = 0;
    };
    std::map<std::uint64_t, State> state_;
};

// design-boss-owner-model-0144 phase 1b (Coordinator #413 20:12, a player's Ganondorf stood ~3 min hitting nobody):
// a steered boss always has someone to go at. Idle = slot 0 holds an actor but the boss's animation, brain verb and
// life have not changed and nobody hit it or was hit by it for kIdleUs: it goes at another player for kIdleAvoidUs
// (our Link too; with nobody else the same one is set again, which restarts its FrameTimeSinceTargetSet). Lost = slot
// 0 held an actor this fight and holds none for kLostUs: said once per loss (a slot that is not an actor target is
// not set from outside: its AI's own perception picks again; the take-over stuck watch is phase 1c's).
// Behind boss_steer_all with the phase 1b list.
inline constexpr std::uint64_t kIdleUs = 15'000'000;
inline constexpr std::uint64_t kIdleAvoidUs = 10'000'000;
inline constexpr std::uint64_t kIdleFlyUs = 30'000'000;  // fix-phantom-return-stall-0152 (Keeper::Seen::flies)
// fix-phantom-return-fall-r2-0152 (g173-pg B, 12 min: he waited 107, 71, 48, 32 s between attacks). 10 of his 13 waits
// were at another player's copy (never solo), so that wait ends sooner; and a put-back no attack follows (3 of 10:
// B 46471, 59522, 60799, the last two some 5 s after the stall check's re-choice) is made again after kIdleFlyAgainUs,
// not a whole kIdleFlyUs later (7 of 10 put-backs were followed by an attack within a second). Our Link's own wait
// stays kIdleFlyUs: a solo flight is judged as before.
inline constexpr std::uint64_t kIdleFlyCopyUs = 20'000'000;
inline constexpr std::uint64_t kIdleFlyAgainUs = 8'000'000;
inline constexpr std::uint64_t kLostUs = 3'000'000;
// design-boss-twinrova-ganondorf-0144 phase G1 (a player's Ganondorf stood minutes with nobody to go at): a steered boss
// in its fight never stays without an actor in slot 0. Lost for kLostUs = refill (Said::refill: Steer puts a player
// back with the game's own set-from-actor), again every kRefillUs while it lasts; judged by the slot, never by
// stillness. Not while quiet (an event, its stun). The permission risk (coop_boss_native.h KeepsLinkAsAttacker, N2):
// a second idle at the same player's copy with no act at it since the first keeps that copy out for kIdleAvoidLongUs.
// An act at a player = its sign changed or a hit while slot 0 named that player for kAimSettledUs (the walk carries
// no attack attribute here: the nearest sign of an attack start).
inline constexpr std::uint64_t kRefillUs = 3'000'000;
inline constexpr std::uint64_t kIdleAvoidLongUs = 60'000'000;
inline constexpr std::uint64_t kAimSettledUs = 1'000'000;
// A boss that moved this far from where it last acted acts too (a walk or a circle in one looping animation).
inline constexpr float kMovedM = 1.0f;
// G1: who goes back in an empty slot 0: our own Link when it is up and here (the game's attack permission is surely
// its, coop_boss_native.h KeepsLinkAsAttacker), else the policy's pick; nobody: none.
std::optional<std::uint8_t> RefillWho(bool our_link_up, const std::optional<Pick>& pick);

// G1: the game's own "this actor is the target" put into an empty slot 0, as OneShotTargetSetTargetInfoByPtr does:
// main+0x9dfe50 (slot, const slot* src) clears the slot, takes src's kind (+0x12a) and, for kind 2, tail-calls
// main+0x9df6c0, which copies src's ActorLink (+0x08, bound only while its generation holds), its id (+0x00, checked
// against the actor's +0x458) and its +0x20..+0xdf (affiliation +0xdf). Read from the main dump with capstone. Our src
// is a block of our own (the game's malloc, once): the image of a slot the game's own clear leaves (+0xa4/+0xb4/
// +0xc4 1.0f, +0xd0..+0xd7 -1, +0xdd 2, +0xde 1), affiliation 3 (Player: the clear's own value, the perception
// path's), kind 2, the actor's id at +0x00 and again at +0xd8 (the perception path writes both, main+0x88f2c8 and
// main+0x88f190; the game's "is this actor the slot's target", main+0x30612e0, compares +0xd8), an unbound link
// (generation -1), which ActorLink::Set (link, actor, 0: no hold) then binds. Two calls, two frames: Set, then SetTargetInfo. One ask at a time; each step waits for its call.
//
// fix-phantom-target-set-r7-0152 (gate run gbc7-pgA, 2026-12-24: Phantom Ganon flew 5 min with 0 attacks, no ball
// and no fall needed). Neither of our two writes was the game's set of an actor target:
// - Steer and the rally wrote the slot's ActorLink alone (ActorLink::Set on slot+0x08). The slot's id (+0x00) and its
//   +0xd8 stayed the old actor's. The game's slot update (main+0x37b140) first asks main+0x37a9e0: the link's actor
//   has +0x458 equal to the slot's +0x00. False: it only adds the frame's time to +0xc8 (main+0x37b350), for good.
//   IsTargetInfoUpToDate (main+0x2aee698) is "+0xc8 is 0", and his flight node 59 waits on it.
// - main+0x9dfe50 is a COPY of another slot's target info (its last places, +0xc8, +0xd8, +0x12c | 4), not a set; from
//   our blank block it left a slot that the lane saw never updated again (places 0 0 0, +0x12c 4).
// The game's own set, as its AI nodes call it (main+0x28c381c, 0x2b214e4, 0x88ef70) and its update itself
// (main+0x37f2d4): main+0x88efe0 (slot, const ActorLink* of the new target, const options*). It clears the slot
// (main+0x891ca0), copies the link, takes the id from the link's actor (+0x458), kind 2, +0xd0 / +0xd4 / +0xd8,
// the affiliation from the actor's own side, and runs the update once with time 0, which stores the places and
// makes +0xc8 0 (main+0x37eac0). The link must not be the slot's own: the clear unbinds that first (main+0x891dd8)
// and the set then returns with an empty slot. So the link is our block's, bound by ActorLink::Set as before.
// The options are the game's own constant its update passes (main+0x4d414a0: 00 01 00 00, u32 1, 1.0f): the +0xdd /
// +0xde of a cleared slot and bit 0 of +0x12c, as the lane read them while he attacked (+0x12c 0x1).
// Every write of slot 0 of ours goes this way now: Steer, the rally's next pick and put back, the refill.
// King Dodongo's bomb slot (coop_weak_point.h) keeps the copy: his inhale only asks that slot which bomb, and that call
// is the one seen working in the game.
inline constexpr std::uint64_t kMalloc = 0x14c6c90;          // main+, as coop_boss_native.h
inline constexpr std::uint64_t kSetFromTargetInfo = 0x9dfe50;  // main+, CoopBossWatch::aim_addr
inline constexpr std::uint64_t kSetTargetActor = 0x88efe0;    // main+: (slot, const ActorLink*, const options*)
inline constexpr std::uint64_t kSetTargetOptions = 0x4d414a0; // main+: the options the game's own update passes
inline constexpr std::uint64_t kActorId = 0x458;              // u32: the id a slot's +0x00 names (main+0x9df8d4)
inline constexpr std::uint64_t kActorGeneration = 0x18;       // u32: what a bound link's generation equals
inline constexpr std::size_t kScratchOptions = 0x130;         // in our block: our own options of the set, after the slot
inline constexpr std::size_t kScratchSize = 0x138;            // our block: one Target slot, the options (8 bytes read)
inline constexpr std::uint64_t kStepUs = 1'000'000;           // a step whose call never came back is dropped
struct RefillCall {
    std::uint64_t function = 0;  // absolute
    std::array<std::uint64_t, 3> x{};
};
// A261 (an Iron Knuckle given our Link went on striking the floor where he stood at that moment): with the follow bit
// the tick of the slots (main+0xd4680) renews the places only while a sense of the enemy has the actor: the one the
// options name, or one of the slot's others. Senses are at [[actor+0x270]+0x330]+0x40, 8 bytes each. 0 is the system
// sense, which every perception makes (main+0x2e6508c); 1 is sight, made only with UseSight (main+0x2e65094): an Iron
// Knuckle, a Lizalfos and Morpha have none, and asked for sight their place was never renewed.
// So an enemy with sight gets the game's own options (sense 1: kSetTargetOptions), one without gets sense 0, and one
// with no perception follows the actor unseen (+0xdc bit 2, the options' third byte): a place that never moves is no
// target.
inline constexpr std::uint64_t kSlotsBeforeFirst = 0x28;    // slot 0 - this: the target component; its actor at +0x18
inline constexpr std::uint64_t kOwnerActor = 0x18;
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentPerception = 0x330;
inline constexpr std::uint64_t kPerceptionSenses = 0x40;    // sense 0's pointer, then sight's (0: none)
std::array<std::uint8_t, kScratchSize> ScratchImage(std::uint32_t actor_id, bool unseen);
class Refiller {
public:
    using Read = std::function<bool(std::uint64_t, void*, std::size_t)>;
    using Write = std::function<bool(std::uint64_t, const void*, std::size_t)>;
    enum class Step : std::uint8_t { none, malloc, link, set };
    // copies: the last step is kSetFromTargetInfo from our block (King Dodongo's bomb slot), else kSetTargetActor.
    explicit Refiller(bool copies = false) : copies_(copies) {}
    // fix-crash-gohma-fight-update-0152: what an ask's boss and player are in the frame a step runs: the boss's slot 0
    // (0: it is not a live boss of this frame's reads) and the player's actor (0: none live).
    struct Now {
        std::uint64_t slot = 0, actor = 0;
    };
    using Resolve = std::function<Now(std::uint64_t boss, std::uint8_t player)>;
    // Put player's actor in slot (a boss's slot 0) for boss; replaces an ask not yet linked (never one whose call is in
    // flight: that call's answer is the old ask's).
    // True when the ask was taken.
    bool Ask(std::uint64_t boss, std::uint64_t slot, std::uint8_t player, std::uint64_t actor, std::uint64_t now_us);
    // fix-phantom-target-set-r7-0152: no ask waits and no call of one is in flight: the next Ask is the only one, so
    // the first asker of a frame keeps its turn (as the one game call a frame did before).
    bool Free() const { return !ask_ && pending_ != Step::link && pending_ != Step::set; }
    // This frame's call, or none (no ask, a call in flight). said gets a line to log, when there is one. The ask lives
    // for frames, its addresses do not: each step runs only while `resolve` gives the same slot and actor again, so a
    // scene change, the title or a save load drops it.
    std::optional<RefillCall> Next(std::uint64_t main, std::uint64_t now_us, const Resolve& resolve, const Read& read,
                                   const Write& write, std::string* said = nullptr);
    void Done(std::uint64_t result);  // the call of this frame came back (x0)
    // What the enemy whose slot 0 this is follows its target with (kPerceptionSenses).
    enum class Follow : std::uint8_t { sight, system, unseen };
    static Follow FollowOf(std::uint64_t slot, const Read& read);
    Step Pending() const { return pending_; }
    std::uint64_t AskedActor() const { return ask_ ? ask_->actor : 0; }  // 0: no ask
    std::uint64_t Block() const { return block_; }
    std::uint32_t Refilled() const { return refilled_; }
    void Forget() {  // the block stays (one per session)
        ask_.reset();
        pending_ = Step::none;
    }

private:
    struct AskOf {
        std::uint64_t boss = 0, slot = 0, actor = 0, at = 0;
        std::uint8_t player = 0;
        bool linked = false;
    };
    bool copies_ = false;
    Follow follow_ = Follow::sight;  // the linked ask's
    std::optional<AskOf> ask_;
    Step pending_ = Step::none;
    std::uint64_t pending_at_ = 0;
    std::uint64_t block_ = 0;
    std::uint32_t refilled_ = 0;
};

// A253 (an Iron Knuckle taken over from a dead player stood in 'Wait' for good): an enemy our game took over in a
// fight went at its old owner's body; when that player is down or gone its slot 0 names nobody it can fight, and its AI
// asks its wait for ever. Without a target it can fight for kLostUs while our Link is up and within kTakenNearM: our
// Link is put in slot 0 (Refiller), at most kTakenRefills times a loss. Once it held a good target for kTakenSettledUs
// it is its own AI's again: an enemy that loses sight of the players later goes home as in the game.
// A261 (an Iron Knuckle struck a dead player's body for 44 s with our Link beside it, then waited when that player
// went on): a slot 0 that names a player who cannot fight is a loss for EVERY enemy of ours in a fight, however long
// it is ours, settled or not, and as often as it goes back to the body. Once it named one, an empty slot after it (the
// player went on) counts as a loss too, until it settles on a good target.
inline constexpr float kTakenNearM = 20.0f;
inline constexpr int kTakenRefills = 3;
inline constexpr std::uint64_t kTakenSettledUs = 10'000'000;
class TakenWatch {
public:
    enum class Slot : std::uint8_t { good, nobody, unfit };  // slot 0: a live actor, none, a player who cannot fight
    // Its slot 0 this frame. `taken`: ours by a hand-over in a fight (else an enemy we had all along: only a body
    // counts). `may_ask`: the Refiller is free (else the refill waits, not counted). True: put our Link in it now.
    bool See(std::uint64_t enemy, std::uint64_t now_us, Slot slot, bool link_near, bool taken, bool may_ask);
    bool Watches(std::uint64_t enemy) const { return state_.contains(enemy); }
    void Keep(std::span<const std::uint64_t> enemies);  // enemies not listed are forgotten
    void Forget() { state_.clear(); }

private:
    struct State {
        std::uint64_t good_at = 0, lost_at = 0, refill_at = 0;  // 0: not
        int refills = 0;
        bool settled = false;
        bool body = false;  // A261: it named a player who cannot fight, and has not settled since
    };
    std::map<std::uint64_t, State> state_;
};

// NEXT2-274 case 1 (an Iron Knuckle hit from 3 m stood in 'Wait' and never struck): another player's real Player, the
// body its slot 0 names, is parked 500 m up while their donor shows an action. It is kept in place while an enemy of
// ours goes at it (CoopPuppet::SetAimedPlayers); where it must be parked all the same (within 3 m of our Link, a
// cutscene, a carry) the slot names a body no enemy can reach: as a player who cannot fight (TakenWatch::Slot::unfit).
inline constexpr float kParkedAwayM = 250.0f;
inline bool ParkedAway(const coop::protocol::Vec3& enemy, const coop::protocol::Vec3& target) {
    return target[1] - enemy[1] > kParkedAwayM;
}

// NEXT2-274 case 2 (hit from 14 m, the same Knuckle got up and went at our Link): an enemy of ours with nobody in slot
// 0 that another player's hit wakes goes at that player, as the game's enemies do at the Link who hit them. Its own AI
// takes any body it perceives first; the hitter is then put in the slot once. An enemy that had a target when the hit
// came keeps its own AI's choice. Hit: the objects walk; the rest: the aim walk (a mutex).
class WokenBy {
public:
    static constexpr std::uint64_t kWaitUs = 1'000'000;   // its AI has this long to choose by itself
    static constexpr std::uint64_t kForgetUs = 5'000'000;  // no body of the hitter to go at for this long: left alone
    void Hit(std::uint64_t enemy, std::uint8_t player, std::uint64_t now_us);
    // Its slot 0 this frame: `empty`, or the player it names (0: our Link). `may_ask`: the Refiller is free and the
    // hitter's body stands at their place. The player to put in slot 0 now, once a hit.
    std::optional<std::uint8_t> See(std::uint64_t enemy, std::uint64_t now_us, bool empty, std::uint8_t names,
                                    const std::function<bool(std::uint8_t player)>& may_ask);
    std::uint32_t Hitters() const;  // the players whose hit waits (bit n = player n): their body stays in place
    void Keep(std::span<const std::uint64_t> enemies);
    void Forget();

private:
    struct State {
        bool empty = false;       // slot 0 named nobody when last seen
        std::uint8_t hitter = 0;  // 0: no hit waits
        std::uint64_t at = 0;
    };
    mutable std::mutex mutex_;
    std::map<std::uint64_t, State> state_;
};
WokenBy& TheWokenBy();

class Keeper {
public:
    struct Seen {
        std::uint64_t sign = 0;        // its animation + brain verb + life this frame (any change = it acts)
        // It hit someone (a contact). Not a hit on it: one it does not answer is no act of its own, and a boss stuck at
        // one player would never be given another while the players hit it (a hit that takes life changes the sign).
        bool hit = false;
        bool actor_target = false;     // slot 0 holds an actor (kind 2) whose link still holds
        std::optional<std::uint8_t> aimed;  // whom the policy has it go at now
        std::uint8_t kind = 0;         // slot 0's kind byte (said with a loss)
        std::optional<coop::protocol::Vec3> at;  // its place (moved kMovedM = it acts)
        bool quiet = false;            // G1: an event runs or it is stunned: no refill (the loss clock restarts)
        // fix-phantom-return-stall-0152: its wait between attacks is a flight (Phantom Ganon's 'Fly', Ganondorf): a
        // change of place is no act, and it idles only after kIdleFlyUs (its longest flight seen was 16 s). That
        // flight waits on the game's attack permission for its target (coop_boss_native.h KeepsLinkAsAttacker); he
        // flew 6 min at one target with no attack and no idle line, as he never stood still (g5ae-pg A 37047-59940).
        bool flies = false;
    };
    struct Said {
        bool idle = false;
        std::uint64_t idle_us = 0;     // idle: the wait that was judged (kIdleUs, or a flight's: kIdleFly*)
        std::optional<std::uint8_t> avoided;  // idle: whom it stops going at for kIdleAvoidUs
        bool lost = false;
        std::uint64_t lost_us = 0;
        bool refill = false;           // G1: put a player back in slot 0 now
        bool avoid_long = false;       // G1: the avoid is kIdleAvoidLongUs (said once per player)
    };
    Said See(std::uint64_t boss, std::uint64_t now_us, const Seen& seen);
    // An avoided player is not ok while the avoid lasts, unless nobody else is ok.
    void Filter(std::uint64_t boss, std::uint64_t now_us, std::span<Candidate> candidates) const;
    // Once after an idle: set slot 0 even when it already names the pick.
    bool TakeForce(std::uint64_t boss);
    void Keep(std::span<const std::uint64_t> bosses);  // bosses not listed are forgotten
    void Forget() { state_.clear(); }

private:
    struct State {
        bool fly_pushed = false;       // fix-phantom-return-fall-r2-0152: a flight's put-back with no act since
        std::uint64_t sign = 0;
        std::uint64_t active_at = 0;
        std::optional<std::uint8_t> avoid;
        std::uint64_t avoid_until = 0;
        bool force = false;
        bool held = false;  // slot 0 held an actor this fight
        std::uint64_t lost_at = 0;
        bool lost_said = false;
        std::optional<coop::protocol::Vec3> moved_from;  // its place when it last acted or moved
        std::uint64_t refill_at = 0;  // G1: the last refill of this loss (0: none yet)
        std::optional<std::uint8_t> aimed;  // G1: whom slot 0 named, since aimed_at
        std::uint64_t aimed_at = 0;
        std::optional<std::uint8_t> idle_at;  // G1: whom the last idle was at
        bool acted_at_idle = false;  // G1: it acted at idle_at since that idle
        std::uint32_t long_said = 0;  // G1: bit n: the long avoid of player n was said
    };
    std::map<std::uint64_t, State> state_;
};

// fix-boss-owner-fight-0151: when slot 0 of a steered boss may be written. A boss AI chooses its target at its own
// decision points (between attacks) and builds its next moves on it (approach, turn, which hole or tentacle phase, its
// FrameTimeSinceTargetSet). A write between those points restarts that plan: every pick change (a hit by another
// player, a nearer player), every put-back after the game's own node chose again (up to kSetsPerSecond) and every
// idle re-set made the leader's real boss start over mid-move (Gohma spazzing, Volvagia's wrong hole, Morpha's
// endless swim, King Dodongo lost in a roll). So a write goes in only (1) while the boss is not in an attack sequence
// (its own attack read, the one its samples send), and (2) at least kGateDwellUs after slot 0 last changed, by our
// write or by the game's own choice. A game choice (slot 0 changed to an actor we did not put) is the AI's word and
// is kept for that long: we never write against it in the same moment. The first write of a fight is not held.
// fix-boss-target-t1b-0151: two ways past that. (a) A close pick (Pick::close, a new player within kCloseM) goes in at
// once, mid-attack and within the dwell. (b) Reassert: when the game's own perception writes another body over our
// pick (it puts our own Link back), our pick is set again on the next frame between attacks, at most once per
// kReassertUs (the old put-back wrote kSetsPerSecond a second against it), and counted (the fight's end line).
// bongo-poison-idle: (c) slot 0 holds a player who is off the boss's stage while another is on it (Frame::drop): the
// pick goes in at once, over the game's own write too.
inline constexpr std::uint64_t kGateDwellUs = 4'000'000;
inline constexpr std::uint64_t kReassertUs = 1'000'000;
class TargetGate {
public:
    struct Frame {
        std::uint64_t want = 0;              // the actor the pick names (0: none)
        std::uint64_t current = 0;           // the actor slot 0 holds now (0: none)
        std::optional<bool> attacking;       // the boss's own attack sequence (nothing: not read)
        bool force = false;                  // the keeper's idle: the same actor again
        bool close = false;                  // T1b: the pick is within kCloseM (Pick::close)
        bool own_target = false;             // KeepsOwnTarget: never set
        bool drop = false;                   // StageDrops: slot 0 holds a player who may not be its target
        // larvae-targets-2: a shared helper in a game that refuses its AI's choice of another player while slot 0 holds
        // ours (coop_target_hold.h). Its AI empties the slot and chooses again about once a second, so its choice neither
        // starts nor restarts the wait (else our first Set never came, and with it no hold): only our own Set does.
        bool held = false;
        bool other = false;                  // with held: slot 0 holds no player (the bomb a baby eats): left alone
    };
    // reassert: set (b) above, our pick again over the game's own write.
    enum class Verdict : std::uint8_t { none, set, held_attack, held_dwell, reassert };
    // Called once a frame per steered boss whose slot was read (it also learns the game's own choices).
    Verdict Judge(std::uint64_t boss, std::uint64_t now_us, const Frame& f);
    // The Set of want was made this frame.
    void Did(std::uint64_t boss, std::uint64_t actor, std::uint64_t now_us);
    // The game's own choices seen so far (slot 0 changed to an actor we did not put).
    std::uint32_t GameChoices() const { return game_choices_; }
    // T1b: the re-sets made over the game's own write, for one boss this fight (0: none or forgotten).
    std::uint32_t Reasserts(std::uint64_t boss) const;
    void Keep(std::span<const std::uint64_t> bosses);  // bosses not listed are forgotten
    void Forget() { state_.clear(); }

private:
    struct State {
        std::uint64_t seen = 0;        // slot 0's actor the frame before
        std::uint64_t put = 0;         // the actor of our last Set (0: none, or the game chose since)
        std::uint64_t changed_at = 0;  // slot 0 last changed (our Set or the game's choice); 0: not yet
        std::uint64_t ours = 0;        // T1b: the actor of our last Set (kept when the game writes over it)
        bool overwritten = false;      // T1b: the game wrote another body over ours since
        std::uint64_t reassert_at = 0; // T1b: our last re-set over it; 0: none yet
        std::uint32_t reasserts = 0;   // T1b: re-sets this fight
    };
    std::map<std::uint64_t, State> state_;
    std::uint32_t game_choices_ = 0;
};
std::string_view VerdictName(TargetGate::Verdict v);

// fix-gohma-retry-freeze-0152: a boss that still waits for its fight (Gohma on the ceiling: a pre-battle animation as
// CoopObjects::LastBossPreBattle reads it, and no life lost) is not steered: slot 0 is her own search's, on her owner's
// game and on every copy. Her wait watches slot 0: an actor put there from outside ends it at once with no find, so
// no Appear is asked and nobody gets her drop (gohma-1d8-run5 B15872-15873, gohma-4313-dieretry1 A31752-31759: 'slot 0
// set to P2's copy', then out of her wait in the same frames), and on a copy the same Set reads as its own AI's find
// and claims her (dieretry1 A28705-28706 and six more: her owner changed every few seconds). Not read: not waiting.
constexpr bool WaitsForFight(std::optional<bool> pre_battle, std::optional<bool> hurt) noexcept {
    return pre_battle == true && hurt != true;
}

// design-boss-darklink-morpha-0144 phase C1: Morpha and her tentacles go at every player on land.
// - LandOnly: her QueryTargetIsSwim (LandBattle actionseq.root [4]) picks her attack from her target's swimming, which a
//   friend's real-Player copy may not show. So another player is a candidate only while their own game says they are
//   not in the water: the InWater bit of their sample's as_move (kAsVarMoveBools; not sent by an older build: on land).
//   Our own Link is always a candidate (the game reads it itself); nobody else on land: our Link, as before.
// - KeepsOwnTarget (fix-morpha-stuck-0153): slot 0 of a tentacle is never set from outside. It asks for its own
//   end when its target is not valid (Tentacle.root [54], [55]: slot 0 has info but QueryTargetIsValid is false ->
//   IsDeathRequest), where a boss's body only searches again. In a two-player run all 32 tentacles whose slot 0 changed
//   while awake slept 5 to 8 frames after the change (our set is in the log beside five of them, the print limit hides
//   the others), and Morpha's attack (action verb 112) once did not end after it. That our set makes the target not
//   valid, and that 112 waits on the lost tentacle, is inferred. Its own search
//   (Tentacle.root [4] TargetSearchAndSet) finds our Link and the real-Player copies.
// - KeepsOurLink: the Spin attack is the grab (Tentacle.root [40] case 2 -> MorphaTentacleSpin, whose
//   OneShotEnemyRequestPredationEatDamageToPlayer and Ridable act on the real Link). While her NowTentacleAttack
//   (carried, CoopBrainState kKeys) is kMorphaSpin, her body goes at our Link. Not read: the body is steered.
// - AttackHold: her pick changes only between attacks: at a change of her attack keys (NowTentacleAttack,
//   NextTentacleAttack) and kAttackWindowUs after it; unchanged for kAttackHoldMaxUs (keys that do not move): not held.
inline constexpr std::string_view kMorpha = "Enemy_DungeonBoss_Morpha";
inline constexpr std::string_view kMorphaTentacle = "Enemy_DungeonBoss_Morpha_Tentacle";
// The tentacle attack enum (Enemy_DungeonBoss_Morpha_Tentacle.root.ainb [40]'s cases): 0 Slam, 2 Spin, 3 Slap
// (SlapSubFastBack), 4 Swarm, 5 SpinSub, 8 SwarmRandom.
inline constexpr std::int32_t kMorphaSpin = 2;
inline constexpr std::uint64_t kAttackWindowUs = 500'000;
inline constexpr std::uint64_t kAttackHoldMaxUs = 10'000'000;
// The bosses whose other candidates must be on land (Morpha).
bool LandOnly(std::string_view actor);
// The root whose pick a part takes (Bongo Bongo's hands: his body), none for every other actor.
std::optional<std::string_view> FollowsRoot(std::string_view actor);
// The order to pick in, as indexes into `actors`: every part that follows a root comes after all other actors, so its
// root's pick of this frame is known (the walk lists actors by address: a hand can come before its body).
std::vector<std::size_t> RootsFirst(std::span<const std::string_view> actors);
// Slot 0 is its own search's, never set by us (Morpha's tentacle, Meg).
bool KeepsOwnTarget(std::string_view actor);
// fix-meg-height-0152: a boss of ours whose own search may hold another player's real-Player copy for the whole fight:
// that copy is never lifted out of sight while she holds it (CoopPuppet::SetFightPlaces). She and her doubles stand
// around her target's place: with it parked 500 m up they fought up there, out of everybody's reach.
inline constexpr std::string_view kMeg = "Enemy_MiddleBoss_Poe_Meg";
bool HoldsTargetBody(std::string_view actor);
// Morpha's body (asked for her alone) while her NowTentacleAttack is the Spin (grab): our Link only. Not read: false.
bool KeepsOurLink(std::string_view actor, std::optional<std::int32_t> now_attack);
// Bongo Bongo's hands: the server keeps both in the body's owner's game (boss_parts_follow_root), where each hand's own
// search (Common.MinimumPerceptionSetTarget) finds only our Link. Every hand attack aims from the hand's slot 0, so the
// hand is set to the body's pick. The body orders each hand (0x34260000, StateId) and keeps the last order of each in
// its blackboard (RightHandState / LeftHandState, carried in CoopBrainState kKeys):
// - 9 (BasicAttack:NigiNigi, the clench) is the grab: OneShotEnemyRequestPredationEatDamageToPlayer and the hand's seat.
// - 3 (BasicAttack:Clap) has the same seat (QueryRidableIsRidden, ExecuteRidableChangeEnableMessageToRider) and a hit of
//   its own type while it may catch. What it does to another player's copy is not known: our Link too, unless the
//   lane's switch LICHII_COOP_BONGO_CLAP_ANY=1 (`clap_any`) lets it follow the pick.
// The order stays in the blackboard after its attack ends (no Leave resets it), so it counts only while the hand is not
// known to be between attacks; else the next punch would still go at our Link.
inline constexpr std::string_view kBongo = "Enemy_DungeonBoss_BongoBongo";
inline constexpr std::string_view kBongoLeftHand = "Enemy_DungeonBoss_BongoBongo_LeftHand";
inline constexpr std::string_view kBongoRightHand = "Enemy_DungeonBoss_BongoBongo_RightHand";
inline constexpr std::int32_t kHandClap = 3;
inline constexpr std::int32_t kHandClench = 9;
// The body's blackboard key that holds this hand's own order, none for every other actor.
std::optional<std::string_view> PartOrderKey(std::string_view part);
bool HandKeepsOurLink(std::int32_t order, std::optional<bool> attacking, bool clap_any);
// Bongo Bongo's hands only: a hand's new pick goes in past the TargetGate: the grab must never begin or go on at
// another player's copy; and between the hand's own attacks (the body's pick is already gated, a second dwell would send
// the next attack at the player before). In any other attack of the hand: the gate holds it.
bool PartPickAtOnce(bool our_link, std::optional<bool> attacking);
// LandOnly: every other player whose bit is set in `in_water` (bit n: player n) is not ok. Our Link (0) stays.
void FilterLand(std::span<Candidate> candidates, std::uint32_t in_water);
// bongo-poison-idle: a boss that attacks only a target on its stage. Bongo Bongo's selector asks each frame whether
// slot 0's target is on the drum (main+0x2b146f0: within DamageStageRadius of the middle on the floor plane, and not
// more than 1 m below it) and starts his 5 s wait again while it is not. So a target in the poison stops his attacks at
// everybody. With a player on the drum only those on it are his targets; with nobody on it nothing changes.
struct Stage {
    coop::protocol::Vec3 centre;
    float radius = 0.0f;
    float below = 0.0f;  // this far under the centre is still on it
};
std::optional<Stage> StageOf(std::string_view actor);
bool OnStage(const Stage& stage, const coop::protocol::Vec3& at);
// The ok candidates on the stage (bit n: player n, bit 0 our Link, only while `our_link_up`). When there is one, every
// other candidate is not ok; none (0): the candidates stay as they are.
std::uint32_t FilterStage(std::span<Candidate> candidates, const Stage& stage, bool our_link_up);
// FilterStage's bits: may this player be the target; and must slot 0's present one go (nothing: not a player, no).
bool StageAllows(std::uint32_t on, std::uint8_t player);
bool StageDrops(std::uint32_t on, std::optional<std::uint8_t> held);
// KeepsOurLink: only our Link stays ok.
void FilterOurLink(std::span<Candidate> candidates);
// B-GRAB (section 10, Part of #150): in the Spin the grab is real only on the Link of the game that runs the tentacle
// (OneShotEnemyRequestPredationEatDamageToPlayer, Ridable). A tentacle run in another player's game (own_owner, the
// server's part_owner) grabs that player's own Link there, so the grab happens in the grabbed game without a new
// message and without calling the predation node on a copy (N3). Her body may then pick any player whose bit is set
// in `runners` (bit n: player n runs a tentacle in their game); our Link (0) stays ok; nobody else.
void FilterGrab(std::span<Candidate> candidates, std::uint32_t runners);
// Heroes vs Villains, a boss with a ball rally: its ball is the Heroes' to send back. A Villain (bit n: player n, bit 0
// our own Link) is never its target and never waited for. The server picks a boss's owner without a look at sides, so
// our own Link may be one.
void FilterVillains(std::span<Candidate> candidates, std::uint32_t villains);
// A player sample's as_move bits say InWater (kAsVarMoveBools). No as_move: false.
bool InWaterBits(std::uint32_t as_move_bits);
class AttackHold {
public:
    // True: keep the pick. sign: her attack keys as one value (nothing: not read -> never held).
    bool Held(std::uint64_t boss, std::uint64_t now_us, std::optional<std::uint64_t> sign);
    void Keep(std::span<const std::uint64_t> bosses);  // bosses not listed are forgotten
    void Forget() { state_.clear(); }

private:
    struct State {
        std::uint64_t sign = 0;
        std::uint64_t since = 0;  // when the sign last changed (an attack boundary)
    };
    std::map<std::uint64_t, State> state_;
};

// The owner's picks and hits (calc thread) for the object walk's samples, and the copy side's received picks and
// hits for our Link (the walk's Apply). One mutex.
// Every time here is our own steady clock (CoopEvery::NowUs), never the session's server clock (the object walk's
// now_us): Steer stamps and reads with the steady one (fix-boss-aim-clock-mix-0153).
class Board {
public:
    struct Given {
        std::uint32_t seq = 0;
        std::int32_t quarters = 0;
        coop::protocol::Vec3 at{};
        coop::protocol::Vec3 from{};  // the boss's place in the owner's game
        // The owner's hit record kind words (ObjectComponent::aim_kinds); none: an older owner, the plain hurt.
        std::optional<std::array<std::uint32_t, coop::protocol::kStrikeKindWords>> kind;
    };
    // Copy side: the kind words to hurt our Link with the game's own hit (HurtOurLinkNative), or none for the plain
    // hurt (HurtOurLink): no kind sent, or its attack words are zero.
    static std::optional<std::array<std::uint32_t, coop::protocol::kStrikeKindWords>> NativeKind(const Given& given);
    // Owner side. player 0 = our own Link (sent as our number, SetSelf).
    void SetSelf(std::uint8_t self);
    std::uint8_t Self() const;
    void Own(std::uint64_t boss, std::optional<std::uint8_t> player);
    std::uint32_t Hit(std::uint64_t boss, std::uint8_t player, std::int32_t quarters, const coop::protocol::Vec3& at,
                      std::uint64_t now_us,
                      const std::optional<std::array<std::uint32_t, coop::protocol::kStrikeKindWords>>& kind =
                          std::nullopt);
    // The component for the boss's next sample (none: not steered); fresh: another pick or hit than the last asked
    // (the walk then sends at once).
    std::optional<coop::protocol::BossAim> Out(std::uint64_t boss, std::uint64_t now_us, bool* fresh);
    void KeepOwned(std::span<const std::uint64_t> bosses);
    // Phase 2 (owner side, the object walk): a hit on our boss by a player (0 = our Link), and its stun now.
    // The hitter keeps the boss for kHitterUs before another player's hit takes it over (the newest one waits): players
    // who hit in turns do not trade the pick at every hit, in the samples and so in the copies' games too.
    void HitBy(std::uint64_t boss, std::uint8_t player, std::uint64_t now_us);
    void Stunned(std::uint64_t boss, bool stunned);
    Mood MoodOf(std::uint64_t boss, std::uint64_t now_us);  // (a waiting hitter whose turn it is takes over)
    // Copy side: the owner's component on the sample of our copy at `copy`. Hits for `self` not taken yet are kept for
    // TakeOurs; the pick is kept for AimedAt.
    // `owner`: the player whose sample carried it (its seqs are that game's own: another owner starts the count anew).
    void In(std::uint64_t copy, const coop::protocol::BossAim& aim, std::uint8_t self, const coop::protocol::Vec3& from,
            std::uint8_t owner = 0);
    std::optional<std::uint8_t> AimedAt(std::uint64_t copy) const;  // a player's number (ours too)
    std::vector<Given> TakeOurs();
    void Forget();

private:
    struct Owned {
        std::optional<std::uint8_t> player;
        std::uint32_t seq = 0;
        std::vector<std::pair<std::uint64_t, coop::protocol::BossAimHit>> hits;  // (sent until, hit)
        std::uint64_t sent_key = 0;
    };
    struct Copy {
        std::uint8_t player = 0;
        std::uint32_t seq_in = 0;
        std::uint8_t owner = 0;  // whose seqs seq_in counts
    };
    mutable std::mutex mutex_;
    std::uint8_t self_ = 0;
    std::map<std::uint64_t, Owned> owned_;
    std::map<std::uint64_t, Copy> copies_;
    struct Marks {
        std::uint8_t hitter = 0;
        std::uint64_t hit_at = 0;  // 0: no hit
        std::uint64_t since = 0;   // when `hitter` took over (a whole turn from here, however long its hit waited)
        std::uint8_t next = 0;     // another player who hit it since
        std::uint64_t next_at = 0;  // 0: none waits
        bool stunned = false;
    };
    static bool Counts(std::uint64_t at, std::uint64_t now_us);  // within kHitterUs
    static bool HasTurn(const Marks& m, std::uint64_t now_us) { return Counts(std::max(m.hit_at, m.since), now_us); }
    static void TakeOver(Marks& m, std::uint64_t now_us);
    std::map<std::uint64_t, Marks> marks_;
    std::vector<Given> ours_;
    // Hit seqs rise across every boss and never restart in this game (an Owned entry is dropped whenever its boss
    // leaves the frame's reads, and a fresh count from 1 would be taken as old by the copies).
    std::uint32_t next_seq_ = 0;
};
Board& TheBoard();

}  // namespace CoopBossAim
