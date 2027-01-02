// SPDX-License-Identifier: GPL-3.0-or-later
//
// An actor's move state goes with the actor (row 149, King Dodongo rolling in the lava; sync step S2 `brain-carry`,
// hand-over only; docs/dungeons-boss.md
// "Blackboard move state"). No emulator code: tested in tests/lichii/brain_state_test.cpp.
//
// A boss's AI keeps the state its moves are chosen from in the actor's blackboard, which is each game's own. King
// Dodongo's roll does not follow the walls by itself: it rolls STRAIGHT to a corner number kept there
// (DungeonBossDodongo_CurrentTargetCornerNum, the way round in DungeonBossDodongo_IsReverse; pack
// Enemy_DungeonBoss_Dodongo, AI/DungeonBossDodongo.action.spinattack.module.ainb: SelectNextCornerNumber,
// GetCornerPosFromNumber, OneShotTargetSetFromPosAndRot). The native boss sync (coop_boss_native.h) carried his
// verbs and the mover his place, but never that number: a copy counted corners by itself, and the game made his owner
// rolled to ITS stale corner from wherever he stood, a straight line across the lava pit, where no wall ends the
// roll (run 20261123-043946; row 325's fix removed one way in, not this cause).
//
// So the values go with the boss:
// - the owner's game reads the keys of kKeys its boss has, each frame, and sends them in the boss's samples
//   (OBJECT_SAMPLE component 25 `brain`, coop::protocol::KeyedValues, owner 0; the server keeps them for
//   HANDOVER_STATE);
// - a copy keeps the owner's last values, and a carried s32/bool key its own AI writes is put back to the owner's
//   value through the game's setters once it has differed kCopyBackFrames frames (CopyPlan; its place and verbs are
//   the owner's);
// - a game made the owner puts those values into its own blackboard first, through the game's own setters, called
//   by our caller on the game's calc thread before the boss table's caller (kBrainState < kBossTable), so its brain
//   decides from where the old owner's stood. Until they are in, it sends them on unchanged, never its stale own.
// Generic: a key is an actor's name and a blackboard key's name, and goes on the wire as the hash of the key's
// name, so any actor can be listed in kKeys. Listed now: every boss with such state (Twinrova's battle state is
// carried as orders, coop_boss_orders.h; her element streak as rows).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/objects.hpp"
#include "coop_caller_orders.h"
#include "coop_every.h"
#include "coop_ganon_parts.h"
#include "coop_move_state.h"
#include "coop_puppet.h"

namespace CoopBrainState {

// One carried value: the key's number (KeyId of its name) and 32 bits, an s32 as it is, a bool as 0 or 1.
struct BrainValue {
    std::uint32_t key = 0;
    std::int32_t value = 0;
    bool operator==(const BrainValue&) const = default;
};
// An actor's carried values, by rising key.
struct BrainState {
    std::vector<BrainValue> values;
    bool operator==(const BrainState&) const = default;
};
// No actor carries more keys than this.
inline constexpr std::size_t kMaxBrainValues = 32;

// The wire's form (component 25: keyed values, owner 0 for the actor itself, name = the key's number, type s32).
// Ours is always the full list. From the wire: the actor's own s32 values; a part's (another owner), another type
// and a remove are passed over.
coop::protocol::KeyedValues ToKeyed(const BrainState& state);
BrainState FromKeyed(const coop::protocol::KeyedValues& keyed);

namespace addr {
// Build e0f3ccfaf50065ae. An actor's blackboard: [[[actor + 0x270]] + 0x10], none when 0 or -1 (main+0xd6d110).
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kHolderBlackboard = 0x10;
// Its s32 group: name count (s32), names (char* array), value count (s32), values (s32 array).
inline constexpr std::uint64_t kS32NameCount = 0x98;
inline constexpr std::uint64_t kS32Names = 0xa0;
inline constexpr std::uint64_t kS32ValueCount = 0xa8;
inline constexpr std::uint64_t kS32Values = 0xb0;
inline constexpr std::uint64_t kS32ChangeCount = 0xf8;  // its change counters, as the bool group's below
inline constexpr std::uint64_t kS32Changes = 0x100;
// Its bool group, the same with one byte per value.
inline constexpr std::uint64_t kBoolNameCount = 0x188;
inline constexpr std::uint64_t kBoolNames = 0x190;
inline constexpr std::uint64_t kBoolValueCount = 0x198;
inline constexpr std::uint64_t kBoolValues = 0x1a0;
inline constexpr std::uint64_t kBoolChangeCount = 0x1e8;  // its change counters: count (s32), counters (u8 array), one
inline constexpr std::uint64_t kBoolChanges = 0x1f0;      // more at every set (the setter main+0xd6cbe8)
// The game's setters: x0 the blackboard, x1 a pointer to the key's name pointer, x2 a pointer to the value (s32,
// or one byte). They find the key by name, leave a locked key alone, store and count the change.
inline constexpr std::uint64_t kSetS32 = 0x264f170;  // main+
inline constexpr std::uint64_t kSetBool = 0xd6cb40;  // main+
// Our value block in guest memory (made once with the game's malloc).
inline constexpr std::uint64_t kMalloc = 0x14c6c90;  // main+, as coop_boss_native.h
inline constexpr std::size_t kValueBytes = 0x10;
// Row 287: behind the value, the node block the game's own move-state change is called with (coop_move_state.h).
inline constexpr std::size_t kNodeAt = kValueBytes;
inline constexpr std::size_t kBlockSize = kValueBytes + CoopMoveState::kBlockBytes;
// A group with more names than this is not read (a wrong pointer).
inline constexpr std::int32_t kMaxNames = 1024;
// Row 361: an actor's Target component, [[actor + 0x270] + 0x418]: 16 slots of 0x130 bytes from +0x28; a slot's
// position at +0xe0 (3 floats), its flags at +0x120 (bit 1: it has a position). Read from the game's own slot set,
// OneShotTargetSetFromPosAndRot main+0x891a00 (reports/native-bosses.md, the native bosses' component map).
inline constexpr std::uint64_t kComponentTarget = 0x418;
inline constexpr std::uint64_t kTargetSlots = 0x28;
inline constexpr std::uint64_t kTargetSlotSize = 0x130;
inline constexpr std::uint64_t kTargetSlotPos = 0xe0;
inline constexpr std::uint64_t kTargetSlotFlags = 0x120;
inline constexpr std::uint32_t kTargetHasPos = 0x2;
inline constexpr std::uint32_t kTargetSlotCount = 16;
}  // namespace addr

// boss-prebattle-0153 (row A393): what Queen Gohma's brain does once when her fight starts, for a game made her owner
// after that. Her brain root's wait puts the name 'PreBattle' in her Life's no-reaction invincibility list
// (OneShotLifeSetInvincible, run main+0x8d7520) and her InitAtCreate module takes her off the lock-on
// (OneShotAttentionSenderChangeValid false); only the start step, run when THAT game's own AI finds a target, takes the
// name out again and puts the lock-on back. A copy goes from the wait to the fight by its owner's brain verb, so the
// step never ran there, and the game that got her kept both: its damage step (main+0x3a9984) refuses every hit.
namespace start {
// Build e0f3cc.
inline constexpr std::uint64_t kSetInvincible = 0x8d75e0;  // main+, x0 the Life, w1 0 takes out, x2 a u32* name hash
inline constexpr std::uint64_t kSetAttention = 0x6b9890;   // main+, x0 the sender, w1 the reason bit, w2 1 clears it
inline constexpr std::uint64_t kComponentBsa = 0x188;      // [[actor + 0x270] + ...]
inline constexpr std::uint64_t kComponentLife = 0x2b8;     // [[actor + 0x270] + ...]
inline constexpr std::uint64_t kComponentSender = 0x160;
inline constexpr std::uint64_t kSenderReasons = 0x38;      // u32: 0 = can be locked on; bit 0 is the AI node's
inline constexpr std::uint64_t kBrainVerb = 0x28;          // BSA + s32
// The list: a ring of u32 name hashes. kSetInvincible empties ALL of it when the name it takes out is there (it writes
// 0 over the head and the count), so it is called only when ours is the one name in it.
inline constexpr std::uint64_t kNames = 0x1c60;     // Life + u32*
inline constexpr std::uint64_t kNamesRoom = 0x1c68; // s32
inline constexpr std::uint64_t kNamesHead = 0x1c6c; // s32
inline constexpr std::uint64_t kNamesCount = 0x1c70;// s32
}  // namespace start
// The name a boss's wait holds her invincible by (nothing: no such boss), and whether her brain verb is the fight's
// (Queen Gohma: 12 the ground, 15 the ceiling; 1 and 8 are her wait's and its start's). From every boss's AI files she
// is the only one whose start step alone takes such a name out.
std::optional<std::uint32_t> WaitName(std::string_view boss);
bool FightVerb(std::string_view boss, std::int32_t brain_verb);
// Whether the actor at this address still has that name (false: gone, unreadable, or another body there now).
bool StillNamed(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view name);
inline constexpr std::uint32_t kStartTries = 4;  // the start step's calls for one hand-over, both together

// The kinds carried now (all go as the wire's s32). cct_move (row 287) is no blackboard key: the index of the move
// state the actor's physics character controller is in (coop_move_probe.h's chain), put in through the game's own
// change (coop_move_state.h).
// Row 361: target_x/_y/_z are no blackboard key either: one axis of the place in one of the actor's Target slots (the
// slot its kAimSlots row names), as float bits.
enum class Kind : std::uint8_t { s32, boolean, cct_move, target_x, target_y, target_z };
constexpr bool IsTarget(Kind k) { return k == Kind::target_x || k == Kind::target_y || k == Kind::target_z; }

// A key's number on the wire (a keyed value's name): Murmur3 (x86_32, seed 0) of its name.
constexpr std::uint32_t KeyId(std::string_view name) {
    std::uint32_t h = 0;
    const std::size_t blocks = name.size() / 4;
    const auto byte = [name](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(name[i])); };
    const auto rotl = [](std::uint32_t x, int r) { return (x << r) | (x >> (32 - r)); };
    for (std::size_t b = 0; b < blocks; ++b) {
        std::uint32_t k = byte(b * 4) | (byte(b * 4 + 1) << 8) | (byte(b * 4 + 2) << 16) | (byte(b * 4 + 3) << 24);
        k *= 0xcc9e2d51u;
        k = rotl(k, 15);
        k *= 0x1b873593u;
        h ^= k;
        h = rotl(h, 13);
        h = h * 5 + 0xe6546b64u;
    }
    std::uint32_t k = 0;
    const std::size_t tail = blocks * 4;
    switch (name.size() & 3) {
    case 3:
        k ^= byte(tail + 2) << 16;
        [[fallthrough]];
    case 2:
        k ^= byte(tail + 1) << 8;
        [[fallthrough]];
    case 1:
        k ^= byte(tail);
        k *= 0xcc9e2d51u;
        k = rotl(k, 15);
        k *= 0x1b873593u;
        h ^= k;
        break;
    default:
        break;
    }
    h ^= static_cast<std::uint32_t>(name.size());
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}
static_assert(KeyId("") == 0 && KeyId("abc") == 0xb3dd93fau && KeyId("Hello, world!") == 0xc0363e43u);

// One blackboard key that is carried: of any actor, by the actor's name and the key's name.
struct Key {
    std::uint32_t id;       // KeyId(name)
    std::string_view boss;  // the actor's name
    std::string_view name;  // the key's name in its blackboard
    Kind kind;
};
constexpr Key MakeKey(std::string_view actor, std::string_view name, Kind kind) {
    return Key{KeyId(name), actor, name, kind};
}

// Row 287: every actor of the walk carries its CCT move state (an actor with no CCT carries none). A boss's moves
// change it in steps (Phantom Ganon's fall-down: 1 at its start, back to 2 only in its last step); a copy's own AI
// runs those moves cut short, so its body can be left in another state than its owner's, which shows only when
// the copy is made ours: its body then obeys that state (he fell through the floor). The name is ours, not a
// blackboard key's; an older build passes the value over (Plan: no key of its own has that number).
inline constexpr Key kCctMoveKey = MakeKey("", "Coop_PhysicsCctMoveState", Kind::cct_move);

// Row 361: King Dodongo's roll (AI/DungeonBossDodongo.action.spinattack.module.ainb) rolls straight to the place its
// OneShotTargetSetFromPosAndRot node puts in Target slot 1 (its TargetSlot input; TargetPos = the corner's place,
// QueryDungeonBossDodongoGetCornerPosFromNumber of CurrentTargetCornerNum) at a leg's start, and ends where his body
// hits a wall. That place is the old owner's game's alone: carried (its three axes), a game made his owner mid-roll
// has it put into its own slot, so his roll goes on to where it was heading (CoopBossNative MadeOurs::roll_on).
inline constexpr std::uint32_t kRollTargetSlot = 1;

// SH2 (design-boss-sync-child P2, shared by every boss design): a boss's aim. A move that fires reads its place from
// one of the boss's Target slots, and only the owner's AI (its actionseq) sets it there: a copy's slot keeps its own
// stale place, so the copy's split shot goes another way. A row names the actor, the slot and the carried keys (kKeys
// rows of Kind::target_x/_y/_z, in that order) holding the owner's place. On a copy (Table::Step) the owner's place is
// written into that slot as it is (no setter, no call: the game's slot set has no callable form), only into a slot
// that already holds a place, never while the copy runs its own changes (runs_own: our event, ...). The row 361
// hand-over put-in uses the same rows. A row only where the node that reads the slot is named:
// - King Dodongo: his fire (DungeonBossDodongo.action.basicattack [5]) aims at slot 1, the slot his roll leg sets.
// Not rows (no Target-slot place is read): Barinade's beam (Barinade.action.BasicAttack [2] QueryBSAGetActionVerbArgs
// gives the place of the ACTOR in verb TargetSlot 0, each game's own; the beam module aims at that), Phantom Ganon's
// thunder and Volvagia's hole (adult1 r4), Twinrova and Ganondorf (adult2 C6).
struct AimSlot {
    std::string_view actor;
    std::uint32_t slot = 0;
    std::array<std::uint32_t, 3> keys{};  // KeyId of the x, y, z keys
};
inline constexpr std::array kAimSlots{
    AimSlot{"Enemy_DungeonBoss_Dodongo", kRollTargetSlot,
            {KeyId("Coop_RollTargetPosX"), KeyId("Coop_RollTargetPosY"), KeyId("Coop_RollTargetPosZ")}},
};
// Where a target key's value lives: its row's slot and the axis (0 x, 1 y, 2 z). Nothing: no row has it.
struct AimAxis {
    std::uint32_t slot = 0;
    std::uint32_t axis = 0;
};
constexpr std::optional<AimAxis> AimAxisOf(std::string_view actor, std::uint32_t key) {
    for (const AimSlot& row : kAimSlots) {
        for (std::uint32_t i = 0; i < row.keys.size(); ++i) {
            if (row.actor == actor && row.keys[i] == key) return AimAxis{row.slot, i};
        }
    }
    return std::nullopt;
}

// What a boss chooses its next move from: counters, indexes, the way round, a phase, a forced next move. Not the
// one-frame triggers its actions raise from its own contacts, not what follows from its place or animation (those
// are the copy's own, from the owner's place and verbs), no actor or perception ids (each game's own).
inline constexpr std::array kKeys{
    // King Dodongo: the corner his roll goes to and the way round; a baby Dodongo spawn owed after the roll.
    MakeKey("Enemy_DungeonBoss_Dodongo", "DungeonBossDodongo_CurrentTargetCornerNum", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Dodongo", "DungeonBossDodongo_IsReverse", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Dodongo", "DungeonBossDodongo_IsAfterRollingSpawn", Kind::boolean),
    // fix-king-dodongo-roll-hits-0152: his guard (his utility root holds ExecuteInvincible while it is true). His inhale
    // opens it (basicattack [41]/[42]), and in a bomb's stun one animation event of 'BombEat' does (interruptweakpointhit
    // [6] -> [3], ASTriggerEvent 22, at the blast). A copy starts that interrupt only from its owner's hit, after the
    // blast: the event is past, so it lay 'Down' closed and refused every hit of its player (owner rc-0152-4: "only the
    // player who owns him could hit him"; 4 of 4 stuns in the log). A copy shows its owner's; made ours: HandedOver.
    MakeKey("Enemy_DungeonBoss_Dodongo", "DungeonBossDodongo_IsInvincible", Kind::boolean),
    // Row 361: the place his roll goes to (RollTargetSlot), so a game made his owner mid-roll rolls on to it.
    MakeKey("Enemy_DungeonBoss_Dodongo", "Coop_RollTargetPosX", Kind::target_x),
    MakeKey("Enemy_DungeonBoss_Dodongo", "Coop_RollTargetPosY", Kind::target_y),
    MakeKey("Enemy_DungeonBoss_Dodongo", "Coop_RollTargetPosZ", Kind::target_z),
    // Volvagia: the battle state, the hole it holds, its ground moves in a row, the forced sky attack, the turn.
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_BattleState", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_ContinuousGroundActionNum", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_HoldingAppearHoleIndex", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_ForceSkyAttackType", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_IsTurnLeft", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_IsActFirstSkyAttack", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_IsInfinitySkyAttack", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_IsAppearFromCenter", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_IsOnceAppearSign", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_IsActFallRockOnce", Kind::boolean),
    // Gohma: the egg she lays next, the life her ground mode began at, the battle she is forced into.
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_EggIndex", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_GroundModeEnterLife", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsForceLandBattle", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsForceClimb", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsForceCeilingBattle", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsClimbFromOutside", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsJumpOffImmediately", Kind::boolean),
    // design-boss-sync-child P1: the egg drop, her leave of a move and her climb's end, each written once per move edge
    // by other modules than the ones that read it, so a game made her owner goes on from the old owner's:
    // IsStartSpawnEgg: set by action.spawn [12] (state [15] Enter) and action.root [52] ([51] Leave), cleared by the
    //   CircleMoveAndSummonLarva actionseq [24]; read by that actionseq and action.root.
    // IsLeaveMove: set by interruptweakpointhit [4] and brain.landbattle [4]/[24]/[50], cleared by action.spawn [9]
    //   (Leave) and brain.hangingbattle [7].
    // IsFinishClimb: set by action.Climb [5], cleared and read by brain.hangingbattle [12].
    // Not carried: IsEnabledGuard (declared in utility.root's list only, no writer).
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsStartSpawnEgg", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsLeaveMove", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsFinishClimb", Kind::boolean),
    // Phantom Ganon: the light ball rally, the aura, his hits taken on the ground, the forced special attack.
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "Ganondorf_Common_ShootLioghtBallIndex", Kind::s32),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "Ganondorf_Common_CurrentDarknessAuraType", Kind::s32),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "DamageCountInLandBattle", Kind::s32),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "Ganondorf_Common_IsCompletedFirstRally", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "Ganondorf_Common_IsFirstAttackSecondHalfBattle", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "Ganondorf_Common_IsDoFirstAttackAfterForceSpecialAttack",
        Kind::boolean),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "Ganondorf_Common_IsForceSpecialAttack", Kind::boolean),
    // design-boss-sync-adult1 P6 (r3 writers): the battle he is in (sky or ground) and his ground fight's vanish, each
    // written once per edge by another module than the one that reads it, so a copy and a game made his owner go on
    // from the owner's:
    // IsFlyingBattleEnv: set by brain.root [56] once at start and interruptsmalldamage [56]/[57] on the PhaseChange AS
    //   event, not cleared in that module.
    // IsEstablishDisappear: set by the LandBattle actionseq [13] once on Enter and the disappear module [12] on an AS event.
    // Not carried: Ganondorf_Common_IsDamageTriggerForChanceTime, IsSpecialAttackForNearPlayer (no writer); the painting
    // he rides out of (each game's own prop, from its own boss copy's message: design r6).
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "IsFlyingBattleEnv", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "IsEstablishDisappear", Kind::boolean),
    // Ganondorf: the same common state, his own light ball index, the final phase and its attack count.
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Ganondorf_Common_ShootLioghtBallIndex", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Ganondorf_Common_CurrentDarknessAuraType", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBossGanondorf_ShootLioghtBallIndex", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBossGanondorf_FinalPhaseAttackActionNum", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Ganondorf_Common_IsCompletedFirstRally", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Ganondorf_Common_IsFirstAttackSecondHalfBattle", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Ganondorf_Common_IsDoFirstAttackAfterForceSpecialAttack",
        Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Ganondorf_Common_IsForceSpecialAttack", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganondorf_UseForceSpecialAttack", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganondorf_IsFinalPhaseStart", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganondorf_IsUnlockedBasicAttack", Kind::boolean),
    // Morpha: the half phase, its attack counters and which tentacle attack is next.
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_CheapCount", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_NextTentacleAttack", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_NowTentacleAttack", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_IsHalfPhase", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_IsHalfPhaseStart", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_IsHalfPhaseStartExecuted", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_IsFirstAttackExeced", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_IsSlamCleared", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_IsSpinCleared", Kind::boolean),
    // Bongo Bongo: the attack he is forced to next and with which hand; the order each hand got last
    // (design-boss-sync-adult2 P1): LeftHandState / RightHandState are written only by his LandBattle actionseq
    // ([53]-[58], [67], [70], [78], [81], all ExecuteBlackboardSetS32 ExecuteOnce=True), each right after his own
    // OneShotBongoBongoMessageSend of that order to the hand, and no Leave resets them: a game made his owner goes on
    // with the hands' old orders (a hand down stays down). His weak point and his look while down: kGuards. Not carried:
    // IsForceModelVisible (one writer, his own InterruptDie, sets it true; nothing sets it back, so a copy that dies has it).
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_ForceAttackCommand", Kind::s32),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_IsForceRightHand", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_IsForceLeftHand", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_IsForceWait", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_LeftHandState", Kind::s32),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_RightHandState", Kind::s32),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_IsWeakpointEnable", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_IsDownGlassTruth", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_BongoBongo_IsInvincibleEnable", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_BongoBongo_IsHideModel", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_DungeonBoss_BongoBongo_IsInvincibleEnable", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_DungeonBoss_BongoBongo_IsHideModel", Kind::boolean),
    // Twinrova: her element streak, how many shots in a row were of one element and which element the last was
    // (design-boss-sync-adult2 P2). Written only by her rangedattack module, per shot: PrevElement [13]/[14],
    // SameElementBulletContinuityNum [15]/[18]/[22]/[23] (all ExecuteBlackboardSetS32 ExecuteOnce=True, chosen by the
    // selectors [17]/[19] from the count), and no Leave resets them: a game made her owner goes on with the old owner's
    // streak (she switches element after as many shots as before the turn). Not carried (P0's fight line logs them):
    // MaxNum, MoveDir and the target place indexes (effect unproven), the EO=False and utility-root keys.
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_SameElementBulletContinuityNum", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_PrevElement", Kind::s32),
    // Ganon: his sequence, the final rush's hits, each weak point's life and whether it is broken, his charge.
    MakeKey("Enemy_DungeonBoss_Ganon", "CurrentSequenceType", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_FinalRushCurrentHitNum", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon", "LifeAtChanceWaitStart", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_RightHandWeakPointLife", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_LeftHandWeakPointLife", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_ThirdEyeWeakPointLife", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_IsBrokenRightHandWeakPoint", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_IsBrokenLeftHandWeakPoint", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_IsBrokenThirdEyeWeakPoint", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_IsForbidChargeAttack", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_CanRushAttack", Kind::boolean),
    // fix-ganon-tail-arm-phase-0153: his second half is a body of its own name, and the arms, the eye and the sequence
    // are played there: with the rows above alone nothing of it was carried. All one way (kOneWayRows). Not rows: the
    // two IsBroken*Hand flags (his brain.root [39]/[41] works them out of the lives each frame).
    MakeKey("Enemy_DungeonBoss_Ganon_SecondHalfBattle", "CurrentSequenceType", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon_SecondHalfBattle", "DungeonBossGanon_RightHandWeakPointLife", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon_SecondHalfBattle", "DungeonBossGanon_LeftHandWeakPointLife", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon_SecondHalfBattle", "DungeonBossGanon_ThirdEyeWeakPointLife", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Ganon_SecondHalfBattle", "DungeonBossGanon_IsBrokenThirdEyeWeakPoint", Kind::boolean),
    // (The game's own spelling. Its damage code raises it with the broken eye, his post-sensor AI lowers it again: it
    // starts the down. Way::never: only TakeBroken puts it.)
    MakeKey("Enemy_DungeonBoss_Ganon_SecondHalfBattle", "DungeonBossGaonon_IsDamageTriggerForChanceTime", Kind::boolean),
    // Barinade: its form and the jellyfish move; the arms left are the game's own count from her arms. RemainArmCount
    // has no ExecuteBlackboardSet* in any Barinade .ainb (the game's own arm code writes it, in every game, as her
    // arms die there), so a put-back would fight that count; IsDisableCounterAt is set and reset by InterruptSmallHit
    // alone (Enter [155] / Leave [156]), the state the copy runs itself: neither is carried (design-boss-sync-child P1).
    MakeKey("Enemy_DungeonBoss_Barinade", "CurrentFormType", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Barinade", "CurrentJellyfishActionType", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Barinade", "IsBeamAttackAfterChanceTime", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Barinade", "IsKnockBackAfterChanceTime", Kind::boolean),
    // bsc-miniboss-rows (design-boss-sync-complete phase 4; writers read in docs/boss-multiplayer.md "Mini-bosses",
    // dump coord reports/bsc-miniboss-read-tools/an.txt): a mini-boss's state its new owner cannot rebuild from place or
    // animation. Big Octo's one key is his weak point (kGuards). Not rows: his RotateFrontCount (constant Sets, no reader: NOT proven) and IsLogicRotate /
    // IsLogicReverseRotate (set again on every Run), Dark Link's IsEnabledArmor (his brain sets it every frame), the
    // Gerudo thief's IsRequestArrestEvent (a loss event of one Link: per player), Player* keys (each game's own Link).
    MakeKey("Enemy_MiddleBoss_BigOcto", "Enemy_MiddleBoss_IsWeakPointOpen", Kind::boolean),
    // Dark Link: his berserk start played once (GetAngry Update [76], utility Root [7], both once).
    MakeKey("Enemy_MiddleBoss_DarkLink", "Enemy_MiddleBoss_DarkLink_IsPlayedBerserkStartAnim", Kind::boolean),
    // Flare Dancer: the life his ride-off phase began at (utility Root [25] once := QueryActorLife, as Gohma's
    // GroundModeEnterLife) and the ride-off set-up phase flag (action Root [31], fall [16], interruptstruggle [8]).
    MakeKey("Enemy_MiddleBoss_FlareDancer", "RideOffLife", Kind::s32),
    MakeKey("Enemy_MiddleBoss_FlareDancer", "FlareDancer_IsAfterRideOffSetUp", Kind::boolean),
    // Gerudo thief (four packs, one AI): the spin attack chosen (utility Root [5] once, LandBattle actionseq [28] once).
    MakeKey("Enemy_MiddleBoss_GerudoThief", "IsRequestSpinAttack", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_GerudoThief_02", "IsRequestSpinAttack", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_GerudoThief_03", "IsRequestSpinAttack", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_GerudoThief_04", "IsRequestSpinAttack", Kind::boolean),
    // Iron Knuckle (Spirit Temple): his armor (Enemy_IronKnuckle InterruptSmallHit [10], on a hit).
    MakeKey("Enemy_MiddleBoss_IronKnuckle_Nabooru", "HasArmor", Kind::boolean),
    // Lizalfos pair (one owner for both: MiddleBossPair, lizalfos-sync-0131): the attacks in a row that missed
    // (BasicAttack [14]/[25], Jump [18], once), and the partner's call written by the other half's CoopSwitch one-shot
    // (OneShotSendEnemyCoopWriteBlackboardBoolMessage): a call not yet taken when the whole pair turns goes on in the
    // new owner's game, so the waiting half still comes in (design "## Lizalfos pair").
    MakeKey("Enemy_MiddleBoss_Lizalfos", "BasicAttackNotHitCount", Kind::s32),
    MakeKey("Enemy_MiddleBoss_Lizalfos", "IsReceivedCoopAttackMessage", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_Lizalfos", "IsReceivedCoopStandbyMessage", Kind::boolean),
    // Meg: her combo count (action Root [78] once := QueryMathAddS32) and her cry played (Cower [38] once).
    MakeKey("Enemy_MiddleBoss_Poe_Meg", "PoeSisters_ComboAttackNum", Kind::s32),
    MakeKey("Enemy_MiddleBoss_Poe_Meg", "PoeMeg_IsCried", Kind::boolean),
    // Dead Hand: the life his land battle began at (brain.landbattle [5] once on Enter := QueryGetLife).
    MakeKey("Enemy_DeadHand", "DeadHand_LandBattleBeginningLife", Kind::s32),
};

// An actor's keys stand in one run, no more than one component holds, and no two of them share a hash.
constexpr bool KeysFit() {
    std::size_t start = 0;
    for (std::size_t i = 0; i < kKeys.size(); ++i) {
        if (i != 0 && kKeys[i].boss != kKeys[i - 1].boss) start = i;
        if (i - start + 2 > kMaxBrainValues) return false;  // (+ kCctMoveKey)
        if (kKeys[i].id == kCctMoveKey.id) return false;
        for (std::size_t j = start; j < i; ++j) {
            if (kKeys[j].id == kKeys[i].id) return false;
        }
    }
    return true;
}
static_assert(KeysFit());

// fix-ganon-tail-arm-phase-0153: rows whose value goes one way only in a fight, so another game's value is put in (on a
// copy, or at a hand-over) only when it is further on than ours. His second half's sequence rises (arms 0, ... the
// eye), a part's life falls and a broken eye stays broken. Put back to an owner who is behind, a copy's sequence would
// go back to 0 and enter the arm phase anew, which makes both arms whole again (brain.root [77] Enter); and a copy's own
// hits on an arm would be undone before the arm breaks.
enum class Way : std::uint8_t {
    rises,
    falls,
    never,  // (never another game's value: the row is there for our own put, Table::TakeBroken)
};
struct OneWay {
    std::string_view actor;
    std::uint32_t key = 0;
    Way way = Way::never;
};
inline constexpr std::array kOneWayRows{
    OneWay{"Enemy_DungeonBoss_Ganon_SecondHalfBattle", KeyId("CurrentSequenceType"), Way::rises},
    OneWay{"Enemy_DungeonBoss_Ganon_SecondHalfBattle", KeyId("DungeonBossGanon_RightHandWeakPointLife"), Way::falls},
    OneWay{"Enemy_DungeonBoss_Ganon_SecondHalfBattle", KeyId("DungeonBossGanon_LeftHandWeakPointLife"), Way::falls},
    OneWay{"Enemy_DungeonBoss_Ganon_SecondHalfBattle", KeyId("DungeonBossGanon_ThirdEyeWeakPointLife"), Way::falls},
    OneWay{"Enemy_DungeonBoss_Ganon_SecondHalfBattle", KeyId("DungeonBossGanon_IsBrokenThirdEyeWeakPoint"), Way::rises},
    OneWay{"Enemy_DungeonBoss_Ganon_SecondHalfBattle", KeyId("DungeonBossGaonon_IsDamageTriggerForChanceTime"),
           Way::never},
};
// Whether `want` may be put over `have`: always, but for a one-way row only when it is further on.
// `anew`: his owner's fight began again (PartsMemory::anew): the owner's value as it is, but never a Way::never one.
constexpr bool MayPut(const Key& key, std::int32_t want, std::int32_t have, bool anew = false) {
    for (const OneWay& row : kOneWayRows) {
        if (row.key == key.id && row.actor == key.boss) {
            if (anew) return row.way != Way::never;
            return row.way == Way::rises ? want > have : row.way == Way::falls && want < have;
        }
    }
    return true;
}

// design-boss-sync-adult2 P0: keys only WATCHED, for the fight line (Table::TakeFightLines): read in each game, never
// sent, never put in or back. They are the keys the design found not to be rows (a writer with ExecuteOnce=False the
// copy runs itself, a one-shot request, a root the copy runs per game) or rows of a later phase, so two players' logs
// show whether a copy's own value drifts from its owner's (tools/boss_keys_diff.py). Writers named in
// coord reports/design-boss-sync-adult2.md 'r3 answers' C1.
inline constexpr std::array kWatchKeys{
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_IsForceModelVisible", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_BongoBongo_RightHand_ActionState", Kind::s32),
    MakeKey("Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_BongoBongo_IsInvincibleXlink", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_DungeonBoss_BongoBongo_RightHand_ActionState", Kind::s32),
    MakeKey("Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_DungeonBoss_BongoBongo_IsInvincibleXlink", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_SameElementBulletContinuityMaxNum", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_MoveDir", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_CurrentTargetPosIndex", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_PreTargetPosIndex", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_AttackChainedNum", Kind::s32),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_IsEnabledAttackElementFire", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_IsEnabledAttackElementIce", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_IsTargetUnderField", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_IsEnabledMoveRushAttack", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_IsGuardBreakDamageRequest", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganondorf_IsRequestFallBrokenFloor", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganondorf_IsRequestFallAllBrokenFloor", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_IsRequestedMiddleDemo", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganon", "DungeonBossGanon_IsStartMiddleDemoStartAction", Kind::boolean),
};

// design-boss-part-targets 6a: keys read on our own bosses only (never carried, put in, put back or logged): what the
// hook needs of its own game's AI to say something in the samples. Bongo Bongo's ActionEnd: his Attack Enter sets it
// false with the orders, each hand's action-end message (0x34260001) sets it true (docs/dungeons-boss.md, "Bongo
// Bongo's messages").
inline constexpr std::array kReadKeys{
    MakeKey("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_ActionEnd", Kind::boolean),
};

// design-boss-event-flag-0142 phase 0: each boss's own "I ask for a scene" flag, BossCommon.StartEvent's IsRequestEvent
// (its EventRequestCommon's EventRequestTrigger input is that blackboard bool; docs/boss-multiplayer.md "Who asks which
// scene"). Read every frame on every walked boss, owner and copy; never carried, put in, put back or written. Its
// changes go to Table::TakeAskRises (the boss watch's "boss ask:" lines).
inline constexpr std::array kAskKeys{
    MakeKey("Enemy_DungeonBoss_Gohma", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Dodongo", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Barinade", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_PhantomGanon", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Volvagia", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Morpha", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_BongoBongo", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Kotake", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Koume", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Twinrova", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganondorf", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Ganon", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_GerudoThief", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_GerudoThief_02", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_GerudoThief_03", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_GerudoThief_04", "IsRequestEvent", Kind::boolean),
    MakeKey("Enemy_MiddleBoss_IronKnuckle_Nabooru", "IsRequestEvent", Kind::boolean),
};

// fix-twinrova-merge-0144 (rca-twinrova-no-merge-0144 (3) P1): Koume's and Kotake's "died from a real hit" bool (both
// run Kotake's AI files: action.root node 15 sets it in InterruptDie when QueryDamageCalculatorGetDamage says yes; the
// utility root's MiddleDemo StartEvent asks SageOfSpirit_BossChange on it). A death given to the Life step (a test
// kill, our fallbacks) takes life with no hit read, so neither sister asks the merge. Never carried, read or put back:
// set true only by Table::ForceMerge, through the game's own bool setter (main+0xd6cb40: finds the key by name,
// leaves a locked one alone; a blackboard without the key is left as it is).
inline constexpr std::array kMergeKeys{
    MakeKey("Enemy_DungeonBoss_Kotake", "DungeonBossKotake_IsDamagedDie", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Koume", "DungeonBossKotake_IsDamagedDie", Kind::boolean),
};

// build-twinrova-sisters-idle-0144 (rca-twinrova-sisters-idle-0144): the flag a sister's circling move (runprovoke) sets
// and clears again. While one is set, the sisters' battle manager does not count down to its next attack order
// (main+0x27211d8 looks this key's id up in her blackboard, main+0x272125c reads the bool). A sister made ours in that
// move never runs its end here, so the flag stayed on and no order came any more. Never carried or put back: set false
// only by Table::ClearLock, through the game's own setter, as the merge key above.
inline constexpr std::array kLockKeys{
    MakeKey("Enemy_DungeonBoss_Kotake", "DungeonBossKotake_IsStateChangeLockedByAnime", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Koume", "DungeonBossKotake_IsStateChangeLockedByAnime", Kind::boolean),
};
static_assert(kLockKeys[0].id == 0xab766980u);  // (the id the manager asks for, read in the game's code)

// build-twinrova-idle-2-0144 B2 (rca-twinrova-idle-2-0144 (2)): the sisters' own state bools the idle net's line names
// (both run Kotake's AI files and blackboard table: BlackboardParamTable_Enemy_DungeonBoss_Kotake). Read only: never
// carried, put back or set.
inline constexpr std::array kSisterStateKeys{
    MakeKey("Enemy_DungeonBoss_Kotake", "DungeonBossKotake_IsMainMove", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Kotake", "DungeonBossKotake_IsPreMainMove", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Kotake", "DungeonBossKotake_IsUnderIntervalThreshold", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Kotake", "DungeonBossKotake_IsStartAttackAnime", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Koume", "DungeonBossKotake_IsMainMove", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Koume", "DungeonBossKotake_IsPreMainMove", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Koume", "DungeonBossKotake_IsUnderIntervalThreshold", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Koume", "DungeonBossKotake_IsStartAttackAnime", Kind::boolean),
};

// twinrova-blast-twice: fused Twinrova's stored blast. A beam on her guard takes no life there and then: her damage
// extension (main+0x2f86f90) stores its amount, type and element on her blackboard. While her fall holds animation event
// 68 her post-sensor AI asks for the damage (IsGuardBreakDamageRequest), and at her next Life step the extension
// (main+0x2f78a60) makes a hit by nobody of what is stored. The game never empties the store: it is alone, each blast is
// its own player's. In co-op every game plays the fall, so a game whose player had blasted her before made that old hit
// again at another player's blast and sent it to her owner. Table::SpendBlast empties the store once it is spent.
// Request first, type second; type 0 is the value of a game that never stored one: add-hit (main+0x488750) takes no hit
// of type 0.
inline constexpr std::array kBlastKeys{
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_IsGuardBreakDamageRequest", Kind::boolean),
    MakeKey("Enemy_DungeonBoss_Twinrova", "Twinrova_GuardBreakDamageType", Kind::s32),
};

// An ask key is a blackboard bool, one per actor, and no row, watched or read key of its actor.
constexpr bool AskFits() {
    for (std::size_t i = 0; i < kAskKeys.size(); ++i) {
        const Key& a = kAskKeys[i];
        if (a.kind != Kind::boolean) return false;
        for (std::size_t j = 0; j < i; ++j) {
            if (kAskKeys[j].boss == a.boss) return false;
        }
        for (const Key& o : kKeys) {
            if (o.boss == a.boss && o.id == a.id) return false;
        }
        for (const Key& o : kWatchKeys) {
            if (o.boss == a.boss && o.id == a.id) return false;
        }
        for (const Key& o : kReadKeys) {
            if (o.boss == a.boss && o.id == a.id) return false;
        }
    }
    return true;
}
static_assert(AskFits());

// A change of a boss's ask flag, as Table::Step read it (owner or copy alike).
struct AskChange {
    std::uint64_t actor = 0;
    std::string name;
    bool copy = false;
    std::uint8_t owner = 0;
    bool up = false;  // 0->1 (a rise) or 1->0
};

// A watched key is a blackboard s32 or bool and never one of its actor's rows (a row is logged as a row).
constexpr bool WatchFits() {
    for (const Key& w : kWatchKeys) {
        if (w.kind != Kind::s32 && w.kind != Kind::boolean) return false;
        for (const Key& k : kKeys) {
            if (k.boss == w.boss && k.id == w.id) return false;
        }
    }
    return true;
}
static_assert(WatchFits());

// A read key is a blackboard s32 or bool and no row or watched key of its actor.
constexpr bool ReadFits() {
    for (const Key& k : kReadKeys) {
        if (k.kind != Kind::s32 && k.kind != Kind::boolean) return false;
        for (const Key& o : kKeys) {
            if (o.boss == k.boss && o.id == k.id) return false;
        }
        for (const Key& o : kWatchKeys) {
            if (o.boss == k.boss && o.id == k.id) return false;
        }
    }
    return true;
}
static_assert(ReadFits());

// SH2: every target key of kKeys is one axis of one kAimSlots row (of its own actor, its own axis), and every row's
// keys are carried kKeys rows.
constexpr bool AimRowsFit() {
    for (const Key& k : kKeys) {
        if (!IsTarget(k.kind)) continue;
        const auto at = AimAxisOf(k.boss, k.id);
        const std::uint32_t axis = k.kind == Kind::target_x ? 0 : k.kind == Kind::target_y ? 1 : 2;
        if (!at || at->axis != axis) return false;
    }
    for (const AimSlot& row : kAimSlots) {
        if (row.slot >= addr::kTargetSlotCount) return false;
        for (const std::uint32_t id : row.keys) {
            bool found = false;
            for (const Key& k : kKeys) found = found || (k.boss == row.actor && k.id == id && IsTarget(k.kind));
            if (!found) return false;
        }
    }
    return true;
}
static_assert(AimRowsFit());

// The keys of one actor, in id order, the wire's: its blackboard keys of kKeys and kCctMoveKey.
std::vector<Key> KeysOf(std::string_view boss);
// design-boss-sync-adult2 P0: the keys of kWatchKeys of one actor (its fight line's watched keys).
std::vector<Key> WatchKeysOf(std::string_view boss);
// design-boss-event-flag-0142 phase 0: the actor's ask key of kAskKeys (none, or one).
std::vector<Key> AskKeysOf(std::string_view boss);
// fix-twinrova-merge-0144: the actor's merge key of kMergeKeys (none, or one).
std::vector<Key> MergeKeysOf(std::string_view boss);
// build-twinrova-sisters-idle-0144: the actor's lock key of kLockKeys (none, or one).
std::vector<Key> LockKeysOf(std::string_view boss);
// build-twinrova-idle-2-0144 B2: the actor's state keys of kSisterStateKeys (none, or four), in that order.
std::vector<Key> SisterStateKeysOf(std::string_view boss);
// twinrova-blast-twice: the actor's kBlastKeys (none, or two), in that order.
std::vector<Key> BlastKeysOf(std::string_view boss);
// 6a: the keys of kReadKeys of one actor.
std::vector<Key> ReadKeysOf(std::string_view boss);

// design-boss-part-targets 6a (tested): Bongo Bongo's two-hand order (the clap) is out in this game: the order
// 0x34260000 with StateId 3 went to both hands (his RightHandState and LeftHandState, carried rows, both 3) and no
// hand has ended it yet (his ActionEnd, a read key, still false). Any other actor, or a value not read: false.
inline constexpr std::int32_t kBongoClapState = 3;  // the hand's BasicAttack:Clap
bool TwoHandOrderOut(std::string_view actor, const BrainState& carried, const BrainState& read);

// One bool of an actor's blackboard by its key's name, read now (none: no blackboard, no such key, not readable). It
// walks the names each time: for a question asked for a few frames, not for one of every frame.
std::optional<bool> ActorBool(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view key);

// The planner, without game memory (tested): which of the old owner's values a game made the owner puts in, in
// order. Only keys of this boss, each once; a value our game already has is left alone (`ours`: what our blackboard
// holds now, by key id; a key not in it could not be read and is passed over). A bool goes in as 0 or 1. The CCT
// move state goes in by CoopMoveState::AtMadeOurs (never a state the game has no slot for).
std::vector<BrainValue> Plan(std::span<const Key> keys, const BrainState& theirs, const BrainState& ours,
                             bool anew = false);  // (anew: MayPut's)

enum class Role : std::uint8_t { owner, copy };

// A boss the walk saw this round (coop_objects.cpp, with the native boss list).
struct Member {
    std::uint64_t actor = 0;
    Role role = Role::owner;
    std::uint8_t owner = 0;
    std::string name;
    // A copy running its own changes now (CoopBossNative::Table::CopiesRunningOwn: our event, its reaction to our
    // own hit, a new mid-boss's start, its death): its own blackboard writes are its own then, none is put back.
    bool runs_own = false;
    // fix-shield-nut-r3-0152: made ours while its own AI answers our hit (AnswersOurReturn): its state is newer than its
    // old owner's last values, which are not put in.
    bool keeps_own = false;
};

// design-boss-sync-adult1 r8/r9 (L4): a copy's put-backs of one carried key. back: put back (N); refused: the game's
// setter left it alone (M); lag: lag pairs (L, a watched key's); catch_up: catch-ups (C, a watched key's).
// Uncancelled (U) = back - 2 * lag - catch_up.
struct KeyCounts {
    std::uint64_t back = 0;
    std::uint64_t refused = 0;
    std::uint64_t lag = 0;
    std::uint64_t catch_up = 0;
};

struct Counts {
    std::uint64_t handed = 0;    // bosses made ours whose old owner's values were looked at
    std::uint64_t put = 0;       // values put into our blackboard (they differed)
    std::uint64_t same = 0;      // values our game already had
    std::uint64_t refused = 0;   // values the game's setter left alone (a locked key)
    std::uint64_t unread = 0;    // a boss whose blackboard or keys were not found
    std::uint64_t moves = 0;     // row 287: CCT move states put in through the game's change (counted in `put` too)
    std::uint64_t targets = 0;   // row 361: target place axes written into our Target slot (counted in `put` too)
    std::uint64_t aims = 0;           // SH2: a copy's aim slot set to its owner's place (whole places, not axes)
    std::uint64_t aims_unplaced = 0;  // SH2: owner places left alone: no place in the copy's slot (it aims as its own)
    std::uint64_t copy_back = 0;     // boss-copy-sync: a copy's own value put back to its owner's (not in `put`)
    std::uint64_t guard_puts = 0;    // fix-boss-guards-follow-owner-0152: a copy's guard set to its owner's (kGuards)
    std::uint64_t copy_refused = 0;  // boss-copy-sync: ... that the game's setter left alone (a locked key)
    std::uint64_t made_ours = 0;        // fix-528 phase 1: a boss made ours (role copy -> owner)
    std::uint64_t made_ours_state = 0;  // fix-528 phase 1: ... with its old owner's move state come
    // design-boss-sync-adult1 r8 (L4): copy_back / copy_refused / lag / catch-ups by key id, over all entries since
    // Reset (tests read it; the log's summary is each entry's own, Table::SayCounts).
    std::map<std::uint32_t, KeyCounts> per_key;
};

// fix-ganon-tail-arm-phase-0153: the parts of Ganon's second half (CoopGanonParts bits) that are broken in `ours` (a
// copy's own blackboard) and not yet in `theirs` (its owner's values). 0 for any other actor, or values not read.
std::uint32_t BrokenHere(std::string_view actor, const BrainState& theirs, const BrainState& ours);

// fix-ganon-tail-arm-phase-0153 r2: what we know of those parts on one body (one blackboard). A life of 0 alone is no
// broken part: it may be read before the game has set it (the arm phase's Enter fills both arms). So a part counts as
// broken here only once this game has read it whole on this body, and an owner sends a 0 only for a part it has read
// whole or that another game broke (`known`). A known arm stays broken when our own Enter fills it after that.
struct PartsMemory {
    std::uint64_t blackboard = 0;  // the body's: another one, another body (nothing is kept)
    bool owner = false;
    bool together = true;     // everybody's hits on an arm count together (Table::SetArmsTogether)
    std::uint32_t whole = 0;  // parts read whole here, in their phase
    std::uint32_t known = 0;  // parts broken in the fight as another game knows it: his owner's values, or TakeBroken
    std::optional<std::int32_t> sequence;  // our own, as last read: it falls only when the fight begins again
    std::optional<std::int32_t> theirs;    // a copy: the furthest his owner's has been
    std::uint64_t back_since = 0;  // a copy: since when his owner's values are behind what they were (0: not)
    bool anew = false;             // ... for kAnewFrames: his fight began again there; ours follows until it is there too
    // Raid: how often each part was made whole again in this fight (Table::Heal), 8 bits a part (CoopGanonParts::HealedOf).
    // It goes with the owner's values (kHealedKey): a part's life may rise when its count did, and only then.
    std::uint32_t healed = 0;
    // A copy: how often his owner's game says so, also for a part that is broken there now (becoming his owner goes on
    // from it); each arm's life as last read, what we put in since, and what our own player's hits took off it. Three places, as
    // IndexOf has (the eye's stays unused here).
    std::uint32_t healed_there = 0;
    std::array<std::optional<std::int32_t>, 3> last{};
    std::array<std::optional<std::int32_t>, 3> put{};
    std::array<std::int32_t, 3> lost{};
    std::array<std::uint64_t, 3> hurt_at{};
    std::uint32_t heal = 0;      // parts to be made whole here now (the table puts it in and clears it)
    std::array<std::int32_t, 3> full{};  // the most life each part was read with, as CoopGanonParts::kParts
    // Raid: the arm phase's Enter writes the game's own full life into both arms, and it can run after we gave them more
    // (it runs as his intro ends; the raise comes before that). No hit: both read just that life at once.
    bool entered = false;                    // that Enter ran, or an arm was hit since (so it had run before)
    std::array<std::int32_t, 3> refilled{};  // an owner: what each arm had before it (the table puts it back; 0: nothing)
};
// Not a key of his brain: a value of ours beside them. A build that does not know it leaves it out.
inline constexpr std::uint32_t kHealedKey = KeyId("Squadala_GanonPartsHealed");
// Ganon's first half: whose light arrows count (coop_ganon_arrows.h Pack). Not one of his own values either.
inline constexpr std::uint32_t kArrowsKey = KeyId("Squadala_GanonLightArrows");
// One more value in an owner's state, in its place by key.
void PutExtra(BrainState& state, std::uint32_t key, std::int32_t value);
inline constexpr std::uint64_t kAnewFrames = 60;
// Raid: a copy's arm that is behind his owner's this long after our own player's last hit on it follows the owner's again.
inline constexpr std::uint64_t kArmFollowFrames = 60;
// The other arm broken by another player this soon after a healing: he had not seen it heal yet, so both are broken.
inline constexpr std::uint64_t kHealBackFrames = 30;
// One of the arms' lives was written by us (not a hit).
void NotePartPut(PartsMemory& m, std::uint32_t key, std::int32_t value);
// One frame of it: `ours` as read now, `theirs` a copy's owner's values (empty for an owner). Pure.
void StepParts(PartsMemory& m, bool owner, std::uint64_t blackboard, const BrainState& ours, const BrainState& theirs,
               std::uint64_t frame);
// The broken parts a copy says to his owner now.
std::uint32_t PartsToSay(const PartsMemory& m, std::string_view actor, const BrainState& theirs, const BrainState& ours);
// An owner's values as they go out: a 0 it does not know to be a break left out, a known broken arm as broken.
BrainState PartsOut(const PartsMemory& m, BrainState mine);

// fix-king-dodongo-roll-hits-0152, for every boss since fix-boss-guards-follow-owner-0152: a guard (or weak point): a key
// a copy shows its owner's value of, but never put in at a hand-over: only the action that opened it closes it (its
// Leave), and a game made the boss's owner in his 'Down' never ran that action, so he would walk and roll open. That
// game puts it at `rest` itself instead (Table::PutAfter, CoopBossNative::Table::TakeBoardPuts).
// `each_frame`: the copy's own AI may write it on every frame (ExecuteOnce=False): put back only after kCopyBackFrames,
// the two would take turns and flicker. Set to the owner's at every frame's start instead, before the AI reads it, by a
// plain store (Table::FollowGuards). NOT by the blackboard's lock byte ([board + 0x1e0], bit 0): the AI's write node
// (main+0x2643870) looks its key up once, keeps the value's address and never asks the lock again; looked up while
// locked it keeps -1 (main+0x26445c0) and never writes again, so the weak point would stay shut for good once made ours.
// A row only where a copy can miss who opens it:
// - King Dodongo: see kKeys.
// - Bongo Bongo's weak point: opened by his LandBattle actionseq [20] (both hands down), frozen [27] and smallDamage [2];
//   his utility root [3] reads it (invincible, no hit, no lock-on while false). A copy's actionseq picks its own branch,
//   and its Wait writes false ([22]/[38]). His look while down (IsDownGlassTruth: smallDamage [60] true, [62]/[63] false;
//   read by the game, main+0x265045c).
// - His hands: IsInvincibleEnable (clench, crush, punch and returnWaitHome, once each; the hand's actionseq [62] and
//   utility root [42] read it: invincible, and the glow around the hand), IsHideModel (Wait:Hide, parentInterrupt).
// - Big Octo's weak point: opened by interruptboomerang [3], read by the game with the hit's angle (main+0x2f85440).
// Not rows: Ganon's (hands: worked out each frame from the broken flags carried above; head: a held animation event),
// Gohma's IsEnabledGuard (a held animation event), Dark Link's (his brain sets it each frame), the Iron Knuckle's
// HasArmor (gone for good once off: handed over). The other bosses have no such key.
struct Guard {
    std::string_view actor;
    std::uint32_t key = 0;
    std::int32_t rest = 0;  // its value while no action of the boss opens (or hides, or shields) him
    bool each_frame = false;
};
inline constexpr std::array kGuards{
    Guard{"Enemy_DungeonBoss_Dodongo", KeyId("DungeonBossDodongo_IsInvincible"), 1, false},
    Guard{"Enemy_DungeonBoss_BongoBongo", KeyId("Enemy_DungeonBoss_BongoBongo_IsWeakpointEnable"), 0, true},
    Guard{"Enemy_DungeonBoss_BongoBongo", KeyId("Enemy_DungeonBoss_BongoBongo_IsDownGlassTruth"), 0, true},
    Guard{"Enemy_DungeonBoss_BongoBongo_LeftHand", KeyId("Enemy_DungeonBoss_BongoBongo_IsInvincibleEnable"), 0, true},
    Guard{"Enemy_DungeonBoss_BongoBongo_LeftHand", KeyId("Enemy_DungeonBoss_BongoBongo_IsHideModel"), 0, true},
    Guard{"Enemy_DungeonBoss_BongoBongo_RightHand", KeyId("Enemy_DungeonBoss_BongoBongo_IsInvincibleEnable"), 0, true},
    Guard{"Enemy_DungeonBoss_BongoBongo_RightHand", KeyId("Enemy_DungeonBoss_BongoBongo_IsHideModel"), 0, true},
    Guard{"Enemy_MiddleBoss_BigOcto", KeyId("Enemy_MiddleBoss_IsWeakPointOpen"), 0, true},
};
inline constexpr std::uint32_t kKingCorner = KeyId("DungeonBossDodongo_CurrentTargetCornerNum");
constexpr bool HandedOver(std::uint32_t key) {
    for (const Guard& g : kGuards) {
        if (g.key == key) return false;
    }
    return true;
}
// Every guard is a carried bool of its actor.
constexpr bool GuardsCarried() {
    for (const Guard& g : kGuards) {
        bool found = false;
        for (const Key& k : kKeys) {
            found = found || (k.boss == g.actor && k.id == g.key && k.kind == Kind::boolean);
        }
        if (!found) return false;
    }
    return true;
}
static_assert(GuardsCarried());

// boss-copy-sync (rows 222, 286, 287): what a COPY puts back. Its own AI runs the owner's moves (the boss table puts
// them in) but reads and writes its own blackboard: a value of a carried s32 or bool key that differs from the
// owner's newest is the copy's own write, and is put back to the owner's once it has differed kCopyBackFrames frames
// (the owner's next samples, 50 ms apart, may still bring the same change: no tug of war with them). Not the CCT move
// state and not the target place (the copy's body follows the owner's motion; its aim slot: Aim, SH2), not a key either
// side did not read. `differ`: the frame each key was first seen differing (updated: keys that agree are dropped);
// `frame` now. The values due, in key order; a bool as 0 or 1.
inline constexpr std::uint64_t kCopyBackFrames = 6;
// fix-owner-gohma-stuck-air-0152 (bubba000 + partner 12-21, v0.15.1: Gohma hung in the air at the fight start on a
// copy, synced once her owner's went to wall-climb): a copy's CCT move state put the game did not take was asked again
// only when the owner's state changed. A copy's own state never changes by itself (its brain is skipped once its
// owner's verbs came; P-B's gate refuses its own asks), so one put not taken (her landing from the ceiling) left the
// body in its old surface's state for the whole phase. The CCT move state alone is asked again every kCctRetryFrames
// while it still differs (a locked blackboard key keeps the game's own rule: review-b213-1). Its refusals are noted at
// the first and the kCctRetrySaid-th try; a body that differs from its owner's state kCctStuckFrames is noted once.
inline constexpr std::uint64_t kCctRetryFrames = 30;
inline constexpr std::uint32_t kCctRetrySaid = 10;
inline constexpr std::uint64_t kCctStuckFrames = 120;

// design-boss-sync-adult1 r7-r9 (L2/L3, logging only): the keys whose EVERY put-back and refusal is noted with its values
// (own -> owner's, frame) and a number per entry, so a fight's log shows whether a copy chose what its owner chose.
// Volvagia's held hole: airdive writes it from its own hole choice (QueryVolvagiaGetHolePosNearOrderByInputNumber [62]
// -> [65]), so a put-back that is neither half of a lag pair nor a catch-up means the copy chose another hole.
// - lag pair: a put-back within kCopyLagFrames of the last unpaired one of the key that is its exact reverse (own ==
//   its owner's, owner's == its own): the copy wrote the owner's choice before the owner's sample came (copy ahead).
// - catch-up: else, the first put-back after the owner's value of the key changed (Receive arms it), while the copy
//   still held the owner's previous value since that change (a plan reading another value disarms it): the copy had
//   not chosen yet (copy behind).
// The copy's own value is taken when the put-back is planned; with a plan pending across frames the copy may write
// again before the set lands, so a catch-up may read as uncancelled or the reverse, either way rare: the frames in the
// notes show it (review-design-boss-sync-adult1-r9 CHANGES 2).
inline constexpr std::array kCopyWatchKeys{KeyId("DungeonBossVolvagia_HoldingAppearHoleIndex")};
// The owner samples every 50 ms (3 frames at 60 fps); a lag pair closes about kCopyBackFrames + one sample + one-way
// network after its first half. 60 frames (1 s at 60 fps) covers latency up to about 0.8 s.
inline constexpr std::uint64_t kCopyLagFrames = 60;
constexpr bool CopyWatched(std::uint32_t key) {
    for (const std::uint32_t k : kCopyWatchKeys) {
        if (k == key) {
            return true;
        }
    }
    return false;
}
// fix-gohma-walls-0144: follow_move (CoopMoveState::CopyFollowsOwner) puts the CCT move state back to the owner's
// too, by the same frames (only a state the game has a slot for, CoopMoveState::AtMadeOurs' rule).
std::vector<BrainValue> CopyPlan(std::span<const Key> keys, const BrainState& theirs, const BrainState& ours,
                                 std::map<std::uint32_t, std::uint64_t>& differ, std::uint64_t frame,
                                 bool follow_move = false, bool anew = false);

// design-boss-sync-adult2 P0: one boss's fight line, every kFightLineUs while it is walked (owner and copy alike):
// "<actor> <owner|copy> p<owner>: rows <key>=<value>...; watch <key>=<value>...; back <key>=<count>..."
// rows: its carried keys (kKeys, CCT move state, target axes) as its game holds them now; watch: its kWatchKeys;
// back: per row, how often its copy's own write was put back (CopyPlan) since it was first walked. "-": none. Two
// players' lines diff with tools/boss_keys_diff.py; a row put back more than once a second leaves kKeys (SH1).
inline constexpr std::uint64_t kFightLineUs = 2'000'000;
std::string FightLine(const Member& m, std::span<const Key> keys, const BrainState& values,
                      std::span<const Key> watch, const BrainState& watched,
                      const std::map<std::uint32_t, std::uint64_t>& back);

// Test only (the bridge's act line `bossvar`): a key is held at most this many frames.
inline constexpr std::uint32_t kTestVarMaxFrames = 1200;
// Why KEY cannot be forced to VALUE on ACTOR ("": it can): KEY is an s32 or bool key of that actor in kKeys, and a
// bool takes 0 or 1.
std::string TestVarProblem(std::string_view actor, std::string_view key, std::int32_t value);

class Table {
public:
    static constexpr int kCallerOrder = CoopCallerOrders::kBrainState;

    // The walk's bosses this round. One no longer listed is forgotten. A copy made ours: the old owner's last
    // values are put in first (Step).
    void Publish(std::span<const Member> members);
    // fix-gohma-retry-freeze-0152: the boss bodies that still wait for their fight in our game (a pre-battle animation
    // and no life lost: Gohma on the ceiling after a load), told before Publish. An old owner's move state is another
    // fight's then (both players died, one game loaded first and was her copy while the other's old fight still ran:
    // gohma-4313-dieretry1 A22525-22588, 'put in: DungeonBossGohma_GroundModeEnterLife=21,
    // DungeonBossGohma_IsFinishClimb=1' into the new Gohma asleep on the ceiling): made ours, our own stays.
    void SetWaiting(std::vector<std::uint64_t> actors);

    // The owner's values from its samples or the hand-over state (coop_objects_sync.cpp BrainStateIn). For a copy
    // they are kept, and its own writes are put back to them (CopyPlan); for one of ours (a hand-over state that came
    // after the news) they are put in as well.
    void Receive(std::uint64_t actor, const BrainState& board);

    // Ours: its values for its samples. While the old owner's are still to put in: those. Nothing: no key of it is
    // carried, or none was read yet.
    std::optional<BrainState> OwnerBoard(std::uint64_t actor) const;

    // design-boss-part-targets 6a: ours, and its own game has its joined order out (TwoHandOrderOut on its values as
    // last read; object_state::parts_join in its samples). A copy, one whose old owner's values are still to put in,
    // or one not read yet: false.
    bool PartsJoin(std::uint64_t actor) const;

    // Row 287 (fall guard, CoopBossNative::Table::Fall): our boss put back at its fight start is put in its battle
    // move state too (CoopMoveState::BattleState), through the game's own change. False: not ours, no CCT, or no
    // battle state known for it. A hand-over's put-in still running goes first.
    bool PutBack(std::uint64_t actor);

    // The caller (coop_callers.h contract): reads our bosses' values; puts the old owner's into a boss made ours;
    // puts a copy's own writes back to its owner's values (CopyPlan).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base);

    // A new game process: every boss, the block and any call in flight are dropped.
    void Reset();

    Counts GetCounts() const;
    std::vector<std::string> TakeNotes();
    // design-boss-sync-adult2 P0: the fight lines made since the last call (FightLine), logged apart from the notes.
    std::vector<std::string> TakeFightLines();
    // design-boss-event-flag-0142 phase 0: the ask flags' changes since the last take (oldest first, 64 at most).
    std::vector<AskChange> TakeAskRises();
    // design-boss-event-flag-0142 P1: set this boss's own ask flag (IsRequestEvent) true through the game's own
    // setter at the next Step, so its own StartEvent asks its scene (coop_boss_ask.h Due). False: not listed, or it has
    // no ask key.
    bool ForceAsk(std::uint64_t actor);
    // fix-twinrova-merge-0144 P1: set the merge key (kMergeKeys) true on one listed actor named `name` (our owned one
    // first, else a copy) through the game's own bool setter at the next Step, so its own AI asks the merge. Returns
    // the actor, or 0: none listed by that name, or it has no merge key (nothing set).
    std::uint64_t ForceMerge(std::string_view name);
    // build-twinrova-sisters-idle-0144: set this sister's lock flag (kLockKeys) false at the next Step, before the boss
    // table's caller sets her brain verb (kBrainState < kBossTable). Already false, or no such key: no call, one note.
    // False: not listed, or an actor with no lock key.
    bool ClearLock(std::uint64_t actor);
    // fix-king-dodongo-roll-hits-0152: values put in at the next Step for a boss just made ours, besides a
    // hand-over's plan: `close`: its guards at rest (kGuards); `corner`: King Dodongo's old owner's next corner and
    // its target place once more, after our own roll module ended (its leg's Leave chooses a corner too). A session's end keeps the entry
    // for it, as for a lock clear. False: not listed, or nothing to put.
    bool PutAfter(std::uint64_t actor, bool close, bool corner);
    // fix-ganon-tail-arm-phase-0153: the copies with a part broken here and not in their owner's game (actor, BrokenHere).
    std::vector<std::pair<std::uint64_t, std::uint32_t>> Broken() const;
    // ... and one of ours: `part` broke in player `from`'s game: broken here too, through the game's own setters at the
    // next Step. False: not listed, not ours, broken already, or not in that part's phase here (asked again by its game).
    bool TakeBroken(std::uint64_t actor, std::uint32_t part, std::uint8_t from);
    // Raid: our Ganon's broken part is whole again with this percent of its full life, here and (by his values) in every
    // game. False: not ours, not broken, or not its phase.
    bool Heal(std::uint64_t actor, std::uint32_t part, unsigned percent);
    // Raid: both arms of our Ganon have this percent of the game's life, once in a fight. False: not ours, not his arm
    // phase, not filled yet, or done already (by an owner before us too).
    bool RaiseArms(std::uint64_t actor, unsigned percent);
    // Raid (coop_ganon_sword.h): ours still endures after his sword moment: on to his next phase, as his own AI would.
    bool EndureOver(std::uint64_t actor);
    // What our own player's hits took off the arms of copies since the last call, for their owner.
    struct ArmCut {
        std::uint64_t actor = 0;
        CoopGanonParts::Cut cut;
    };
    std::vector<ArmCut> TakeArmCuts();
    // Whether everybody's hits on an arm count together (Multiplayer fights on). Off: each game's arms are its own.
    void SetArmsTogether(bool on);
    // ... and one of player `from`'s on ours: taken off at the next Step.
    enum class CutTaken : std::uint8_t { no, taken, broke };
    CutTaken TakeCut(std::uint64_t actor, const CoopGanonParts::Cut& cut, std::uint8_t from);
    // boss-prebattle-0153: our session ends in her scene, told before the Publish({}) of it. Nobody is made her owner
    // then, but a copy goes on by our own AI all the same: her start step's calls are still to make. Such an entry is
    // kept alone (Step makes those calls and nothing else for it) until they are seen done, she is listed again or gone.
    void EndSession();
    // The entries kept alone whose body is no longer `name`'s (gone, or a load: always false) are forgotten.
    void KeepAlone(const std::function<bool(std::uint64_t actor, std::string_view name)>& here);
    // Test only: OUR listed boss `name` has its key held at `value` for `frames` Step frames (1 to kTestVarMaxFrames),
    // written through the game's own setter whenever it differs, at most once a frame. Its notes start "test bossvar".
    // Returns why not ("": taken). A second one for the same boss replaces the first.
    std::string ForceVar(std::string_view name, std::string_view key, std::int32_t value, std::uint32_t frames);
    // ... and the flag as the last Step read it (nothing: not read).
    std::optional<bool> LockRead(std::uint64_t actor) const;
    // Ours: one of its rows (kKeys) as the last Step read it. Nothing: a copy, no row of its, not listed or not read.
    // (A copy: Ganon's second half only, whose parts are read in every game.)
    std::optional<std::int32_t> OwnValue(std::uint64_t actor, std::string_view key) const;
    // The value of `key` (KeyId) that came last from another game that ran it.
    std::optional<std::int32_t> CameValue(std::uint64_t actor, std::uint32_t key) const;
    // build-twinrova-idle-2-0144 B2: "main=1 pre=0 interval=? start-anime=0 lock=1" as the last Step read them (?: not
    // read or not found); "not listed" for an actor not on the list.
    std::string SisterStateRead(std::uint64_t actor) const;
    // The steady clock the fight lines are timed by (tests: their own).
    void SetClock(std::uint64_t (*now_us)()) { clock_ = now_us; }
    // Bosses of ours whose hand-over put in at least one value that differed from ours (since the last call): their AI
    // may go on with a move chosen from the stale ones (CoopBossNative::Table::StateChanged).
    std::vector<std::uint64_t> TakeChanged();

private:
    struct Slot {
        Key key;
        std::uint64_t name_at = 0;  // where the group's names array holds this key's name pointer (0: not found)
        std::uint32_t index = 0;
    };
    struct TestVar {             // ForceVar's hold
        Key key;
        std::int32_t value = 0;
        std::uint32_t frames = 1;
        std::uint64_t start = 0;  // the frame of its first write
        std::uint64_t wrote = 0;  // the frame of its last write call
        bool written = false;     // the first call was made
        bool now_said = false;    // its _Now key took the value (noted once)
    };
    struct Entry {
        std::optional<TestVar> var;
        Member member;
        std::vector<Slot> slots;         // its keys (KeysOf), found in `blackboard`
        std::uint64_t blackboard = 0;    // the one the slots were found in (0: not yet)
        bool unread_said = false;
        BrainState in;                    // the owner's last values (a copy's; kept when made ours)
        bool due = false;                // ours: `in` is still to put in
        bool waits = false;              // fix-gohma-retry-freeze-0152: SetWaiting named it at the last Publish
        bool waits_said = false;         // ... and a late state left out was said (once)
        std::vector<BrainValue> todo;  // the plan being put in, front first
        bool planned = false;
        std::optional<BrainState> mine;   // ours: as last read
        std::vector<Slot> reads;         // 6a: its read keys (ReadKeysOf), found in `blackboard` as `slots` are
        std::vector<Slot> asks;          // design-boss-event-flag-0142 P0: its ask key (AskKeysOf), found as `slots` are
        std::int32_t ask_last = -1;      // its ask flag as last read (-1: not read yet)
        bool force_ask = false;          // design-boss-event-flag-0142 P1: ForceAsk, set at the next Step
        std::vector<Slot> merges;        // fix-twinrova-merge-0144: its merge key (MergeKeysOf), found as `slots` are
        bool force_merge = false;        // fix-twinrova-merge-0144: ForceMerge, set at the next Step
        std::vector<Slot> locks;         // build-twinrova-sisters-idle-0144: her lock key (LockKeysOf), found as `slots`
        bool clear_lock = false;         // ... ClearLock, kept until the call is made
        // fix-boss-takeover-edges-0145 (1): no longer listed (the session ended: Publish({})) with clear_lock still to
        // make: kept for that write only (Step does nothing else for it), then forgotten. Listed again: a new entry.
        bool lock_only = false;
        std::vector<BrainValue> after = {};  // fix-king-dodongo-roll-hits-0152: PutAfter's, front first (lock_only too)
        bool alone = false;  // boss-prebattle-0153: EndSession's (lock_only too, once no longer listed)
        std::optional<bool> lock_last;   // ... the flag as last read
        std::vector<Slot> states;        // build-twinrova-idle-2-0144 B2: her state keys (SisterStateKeysOf), found as `slots`
        std::vector<std::optional<bool>> state_last;  // ... as last read (LockOf), one per key
        std::vector<Slot> blast;         // twinrova-blast-twice: her stored blast (BlastKeysOf), found as `slots` are
        bool blast_asked = false;        // ... her AI asked for its damage at the last frame's start
        bool blast_read = false;         // ... her store was read here before (else: one from before this session is old)
        std::optional<BrainState> read_mine;  // 6a: ours: their values as last read
        std::uint32_t put = 0;           // this hand-over's counts, for its note
        std::uint32_t same = 0;
        bool board_put = false;          // a blackboard value was put in (TakeChanged; not the CCT move state)
        std::optional<std::uint32_t> back;  // row 287: the battle move state to put in after this hand-over's plan
        bool put_back = false;           // row 287: the put-in is a fall guard's (its note)
        bool back_asked = false;         // row 287: put back while ours (until a role change; Receive)
        // boss-copy-sync: a copy's put-back. `todo` then holds it (copy_todo true); `differ` as CopyPlan's; `left`:
        // values the game's setter refused (a locked key), not asked again until the owner's values change.
        bool copy_todo = false;
        std::uint32_t broke = 0;  // fix-ganon-tail-arm-phase-0153: a copy: PartsToSay as last read
        PartsMemory parts;        // ... Ganon's second half only
        std::optional<BrainState> parts_read;  // ... a copy's own values, as WatchParts last read them
        std::array<std::int32_t, 3> cut{};  // ours: what other players' hits take off each arm at the next Step
        std::array<std::uint64_t, 3> arm_healed_at{};  // ... the frame each arm was last healed (Heal)
        std::map<std::uint32_t, std::uint64_t> differ;
        std::vector<BrainValue> left;
        // review-b213-2: our own value of each refused key when the game refused it. A change of it (the game's own
        // write: the lock may be over) drops the refused entry, so a lock held only for a while is not kept for good.
        std::map<std::uint32_t, std::int32_t> left_own;
        // fix-owner-gohma-stuck-air-0152: the frame the copy's last CCT move state put was not taken, the tries since
        // one was taken; the frame its body was first seen in another state than its owner's (0: the same), noted once.
        std::uint64_t cct_left_at = 0;
        std::uint32_t cct_tries = 0;
        std::uint64_t cct_differ_since = 0;
        bool cct_stuck_said = false;
        // boss-prebattle-0153: made ours from a copy, and the start step's two changes not yet seen done here; the frame
        // one was first seen missing in the fight, and the frame of the last call.
        bool start_open = false;
        std::uint64_t start_missing_since = 0;
        std::uint64_t start_asked_at = 0;
        std::uint32_t start_tries = 0;
        // design-boss-sync-adult1 r7 (L1): the keys whose first put-back / first refusal was noted (a watched key's
        // are all noted, L2).
        std::set<std::uint32_t> copy_said;
        std::set<std::uint32_t> refused_said;
        // r8 (L4): this entry's counts by key, for its summary (SayCounts) when it is forgotten.
        std::map<std::uint32_t, KeyCounts> key_counts;
        // r8 (L3): a watched key's own value when its put-back was planned, the last watched put-back, its number.
        struct CopyWatch {
            std::uint32_t n = 0;
            std::int32_t own = 0;
            std::int32_t owner = 0;
            std::uint64_t frame = 0;
            bool paired = false;  // half of a lag pair, or a catch-up: never paired again
        };
        std::map<std::uint32_t, std::int32_t> copy_own;
        std::map<std::uint32_t, CopyWatch> last_watch;
        std::uint32_t watch_n = 0;
        // r9 (C): the owner's value of a watched key before its last change, and whether the next put-back may be a
        // catch-up. A role change clears none of these (a new fight or boss is a new Entry).
        std::map<std::uint32_t, std::int32_t> owner_prev;
        std::map<std::uint32_t, bool> catch_up_armed;
        // design-boss-sync-adult2 P0: its watched keys (WatchKeysOf), found in `blackboard` as `slots` are, and how
        // often each row's copy write was put back (by key id), for its fight line.
        std::vector<Slot> watch;
        std::map<std::uint32_t, std::uint64_t> back_by_key;
        // SH2: by aim slot, the owner's place its last note named (a note per new place of the owner's: each aim)
        std::map<std::uint32_t, std::array<std::int32_t, 3>> aim_said;
        std::uint32_t aim_notes = 0;
    };
    void Note(std::string text);
    // r8 (L4): one summary note per key of the entry with any count (mutex_ held).
    void SayCounts(const Entry& e);
    // ForceVar's hold for this entry: its write call, its end (mutex_ held).
    std::optional<CoopPuppet::Call> HoldVar(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e,
                                            std::uint64_t main_base);
    void DropGame();  // (mutex_ held)
    // Finds what the entry carries: its blackboard and its keys in it, and its CCT (false: neither now). Reads only.
    bool Find(CoopPuppet::Guest& guest, Entry& e);
    bool FindBoard(CoopPuppet::Guest& guest, Entry& e);
    // The index of the move state the actor's CCT is in (nothing: no CCT, or a link of its chain is not there).
    static std::optional<std::int32_t> MoveOf(CoopPuppet::Guest& guest, std::uint64_t actor);
    // boss-prebattle-0153: the next of the start step's calls her game still misses (nothing: none, or not now).
    std::optional<CoopPuppet::Call> StartCall(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e,
                                              std::uint64_t main_base);
    static std::optional<BrainState> ReadValues(CoopPuppet::Guest& guest, const Entry& e);
    static std::optional<BrainState> ReadValues(CoopPuppet::Guest& guest, const Entry& e, std::span<const Slot> slots);
    // design-boss-sync-adult2 P0: the entry's fight line, when its blackboard holds a row or a watched key.
    void FightLineOf(CoopPuppet::Guest& guest, Entry& e);
    // design-boss-rally-0151 P-B: the CCT gate's copies handed in (CoopCctGate), its notes.
    void GateCopies();
    void CctStuckWatch(Entry& e, const BrainState& ours);  // fix-owner-gohma-stuck-air-0152
    struct CctRefused {
        std::string name = "?";
        std::int32_t owners = -1;
        std::uint64_t count = 0;
    };
    std::unordered_map<std::uint64_t, CctRefused> cct_refused_;
    // Row 361: where the actor's Target slot `slot` holds its place (0: no component, or no place in it).
    static std::uint64_t TargetPosAt(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t slot);
    // fix-boss-guards-follow-owner-0152: a copy's each_frame guards (kGuards) set to its owner's (mutex_ held).
    void FollowGuards(CoopPuppet::Guest& guest, Entry& e);
    // twinrova-blast-twice: a stored blast emptied once it is spent, in every game, owner or copy (mutex_ held).
    void SpendBlast(CoopPuppet::Guest& guest, Entry& e);
    // fix-ganon-tail-arm-phase-0153 r2: Ganon's second half: its PartsMemory, what a copy says, what an owner keeps broken.
    void PutWhole(Entry& e, std::uint32_t part, std::int32_t life);
    // Raid: other players' hits on our arms into `after`, against the values as read this moment.
    void PutCuts(Entry& e, const BrainState& now);
    void WatchParts(CoopPuppet::Guest& guest, Entry& e);
    // SH2: a copy's aim slots (kAimSlots) set to its owner's place (mutex_ held).
    void Aim(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e);

    mutable std::mutex mutex_;
    std::map<std::uint64_t, Entry> entries_;  // by actor
    std::vector<std::uint64_t> waiting_;  // SetWaiting (actors)
    Counts counts_{};
    std::vector<std::string> notes_;
    std::vector<std::string> fight_lines_;           // (TakeFightLines)
    std::vector<AskChange> ask_changes_;             // (TakeAskRises)
    // design-boss-event-flag-0142 P0: the entry's ask flag read; a change is kept (mutex_ held).
    void AskOf(CoopPuppet::Guest& guest, Entry& e);
    void LockOf(CoopPuppet::Guest& guest, Entry& e);  // build-twinrova-sisters-idle-0144: lock_last (mutex_ held)
    CoopEvery::Every fight_every_{kFightLineUs};     // design-boss-sync-adult2 P0
    std::uint64_t (*clock_)() = CoopEvery::NowUs;
    std::vector<std::uint64_t> changed_;  // (TakeChanged)
    std::uint64_t main_base_ = 0;
    std::uint64_t block_ = 0;
    bool allocating_ = false;
    bool malloc_failed_ = false;
    enum class Pending : std::uint8_t { none, malloc, set, ask, merge, lock, var, after, start } pending_ = Pending::none;  // ask: ForceAsk's
    std::uint64_t pending_actor_ = 0;
    bool arms_together_ = true;
    std::uint64_t frame_ = 0;  // Step's frames (a call of Step with after_call false), for CopyPlan
    // boss-copy-sync: the game's setter call for one s32 or bool value (the block written first). Nothing: no slot of
    // it in this blackboard (dropped from `todo`), or the block was not written.
    std::optional<CoopPuppet::Call> SetCall(CoopPuppet::Guest& guest, std::uint64_t actor, Entry& e,
                                            std::uint64_t main_base);
};

Table& TheTable();

// design-boss-owner-model-0144 P2: the player a fight line (Table::TakeFightLines: "<name> owner pN:" in the owner's
// game, "<name> copy pN:" in a copy's, N the boss's owner) names as the boss's owner; 0 when it names none.
inline int FightLineOwner(std::string_view line) {
    for (const std::string_view role : {std::string_view(" owner p"), std::string_view(" copy p")}) {
        if (const auto at = line.find(role); at != std::string_view::npos) {
            int n = 0;
            std::size_t i = at + role.size();
            for (; i < line.size() && line[i] >= '0' && line[i] <= '9' && n < 1000; ++i) {
                n = n * 10 + (line[i] - '0');
            }
            return i < line.size() && line[i] == ':' ? n : 0;
        }
    }
    return 0;
}

}  // namespace CoopBrainState
