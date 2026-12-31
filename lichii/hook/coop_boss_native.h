// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native boss sync on Hookshot (docs/dungeons-boss.md, "Native boss
// sync"). No emulator code: tested in tests/lichii/boss_native_test.cpp.
//
// A boss is an enemy with the engine's BSA component (brain, sequence,
// action). Its brain AI picks a brain verb (the phase: Gohma's land battle,
// ceiling battle, wander) and asks for action verbs (walk, climb, attack,
// chance time, spawn), each through one game function:
//   set brain verb       main+0x6733b0 (x0 BSA, w1 verb, w2 force, x3 node)
//   request action verb  main+0xc08f0  (x0 BSA, x1 request, w2 changed)
// Both are wrapped (Hookshot's hook table, ids in hos_coop_bosses.h).
//
// The owner's game runs the boss: each change it makes is kept here and sent
// in the boss's samples (OBJECT_SAMPLE component 20, coop::protocol::BossBsa).
// A copy (another player's boss) gets the owner's changes through the same
// two functions, called by our caller on the game's calc thread; its own
// brain's changes are skipped at the wrap (the function does not run), once
// the owner's first state has come. So every game runs the same phases and
// action sequences: the game's own animations, movement and attacks.
//
// Except where the copy's own game must run it (boss-fix, issues of player
// reports #30/#31): while our game runs an event (the intro, the death; the
// set brain verb's callers include the game's events) and while it dies, the
// copy's own changes run and the owner's wait. Its own changes skipped just
// before (the event is seen up to a few frames late) are made then, late.
// Afterwards the copy starts again from the owner's state.
// design-enemy-sync phase 6 (one rule for bosses and plain enemies): that is
// all of a copy's own time. Our hit, our shot, its own stun here and a new
// mid-boss's start run none of its own: its stun's DAMAGE 0 hands it to us and
// the asks its AI made since our hit are made late then (NoteOwnHit); its start
// is held from the owner's first state (phase 2). (The one listed exception,
// a rally ball sent back to a copy's maker, is gone: design-boss-rally-0151
// P-A, the rally ball is one shared ball and only its owner's boss answers
// it.) The owner keeps nothing of its own events (their verbs belong
// to its cutscene, not the fight) and sends its brain verb as a change once
// the event is over.
#pragma once

#include "coop/protocol/animation_words.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <cstdint>
#include <deque>
#include <map>
#include <tuple>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/messages/objects.hpp"
#include "coop_boss_mirror.h"
#include "coop_caller_orders.h"
#include "coop_puppet.h"

namespace CoopBossNative {

using coop::protocol::BossAction;
using coop::protocol::BossBsa;
using coop::protocol::BossBrain;
using coop::protocol::BossChange;
using coop::protocol::BossVariant;
using coop::protocol::BossVariants;

namespace addr {
inline constexpr std::uint64_t kActorComponents = 0x270;  // actor -> component table
inline constexpr std::uint64_t kComponentBsa = 0x188;     // table -> BSA component
// Row 178: where the game keeps "this actor takes no hit now" (HitGuard). The Life component (table + 0x2b8)
// holds two lists of invincibility names (ExecuteInvincible / OneShotLifeSetInvincible push and pop them):
// counts at +0x1c70 and +0x1c38; its damage step (main+0x3a9984) refuses a hit while either is > 0 unless
// bit 6 of +0x1d18 is set. QueryIsInvincibleAny (main+0x2a32460) reads the same two counts.
inline constexpr std::uint64_t kComponentLife = 0x2b8;
inline constexpr std::uint64_t kLifeInvincibleNames = 0x1c70;  // s32
inline constexpr std::uint64_t kLifeInvincibleOther = 0x1c38;  // s32
inline constexpr std::uint64_t kLifeFlags = 0x1d18;            // u32, bit 6: hit through invincibility
// OneshotChangeForceNoHitMode (main+0x295f0d0) marks each of the actor's rigid bodies in a map at table +
// 0x240 (keys u64 body at +0x20, values u32 at +0x28, slots s32 at +0x34; a value != 0 = that body takes
// no hit, and the game turns its contact off), so a hit cannot reach it at all.
inline constexpr std::uint64_t kComponentNoHit = 0x240;
inline constexpr std::uint64_t kNoHitKeys = 0x20;
inline constexpr std::uint64_t kNoHitValues = 0x28;
inline constexpr std::uint64_t kNoHitSlots = 0x34;
inline constexpr std::int32_t kNoHitMaxSlots = 1024;  // (a sanity bound for the read)
// The rider part of an actor (main+0x11dc750 reads it for OneShotRiderGetOff): it sits on a mount while the s32 at +0x38
// is 1 (main+0x2ea0420); s32 +0x30: the mount's id, -1: none.
inline constexpr std::uint64_t kComponentRider = 0x3a8;
inline constexpr std::uint64_t kRiderMount = 0x30;
inline constexpr std::uint64_t kRiderState = 0x38;
inline constexpr std::uint64_t kBsaBrainVerb = 0x28;      // s32, the current brain verb
// Boss turns (0.11.8): the attributes of the BSA's current action verbs, as the game's own "has action verb
// attribute" reads them (main+0x507be0, called by QueryBSAIsLastFrameActionVerbAttributeOn and the other action
// queries): five s32 action verbs at +0x54 (one per action slot: main, sub, SP, SP2, SP3), each looked up in the
// action verb table at +0x1a40 (16-byte entries, 282 verbs: the entry of a verb below 282, else the first), the
// u64 at entry +8; the five words OR-ed. Attribute i is bit i in the order of the actor's
// ActionVerbAttributesSetting (Attack, murmur3 4009472201, is bit 0: AttributeFlag 1 on every verb whose
// Attributes list Attack). (The table at +0x1650, 63 entries indexed by the brain verb at +0x28, is the brain
// verb's: its bit 0 is Battle, murmur3 82424555; lane run 20261120-141109 read that one and held "attacking" on
// for the whole fight.)
inline constexpr std::uint64_t kBsaActionVerbs = 0x54;
inline constexpr std::size_t kBsaActionSlots = 5;
// fix-enemy-heal-hold-verb40-0144 (read in the image, main+0xc08f0 / main+0xcb9c0): each action slot's record is the
// u64 at BSA +0x1c0 + 8 * slot; its byte +0x7c bit 1 is "took a request since the BSA's last update" (set with bit 3
// by the request function's accept path, main+0xc1100; with it set every request is answered 3, busy, main+0xc0f18).
// Only the BSA update main+0xcb9c0 clears it (main+0xcbd1c, all five records), at the start of an update that runs;
// when its actor (BSA +0x18) has any of bits 0xC4 in its request mask (u32 +0x464, the OR of its requests' masks)
// the update skips that part and only writes 2 to BSA +0x44 (1 after a full update, main+0xcc3e8). A request taken
// before such a gate keeps the slot's verb at +0x54 unchanged until the actor updates again.
inline constexpr std::uint64_t kBsaActor = 0x18;
inline constexpr std::uint64_t kBsaUpdateKind = 0x44;          // u32: 1 a full update, 2 a gated one
inline constexpr std::uint64_t kBsaActionRecords = 0x1c0;
inline constexpr std::uint64_t kRecordResult = 0x78;           // u32: 2 or 3 the slot's move has ended by itself
inline constexpr std::uint64_t kRecordFlags = 0x7c;            // u8
inline constexpr std::uint8_t kRecordTookRequest = 1u << 1;
inline constexpr std::uint64_t kActorState = 0x2c;  // u32: 3 made and kept, 4 present (updated), 6 asleep
inline constexpr std::uint64_t kActorRequestMask = 0x464;      // u32
inline constexpr std::uint32_t kActorUpdateGate = 0xC4;
// fix-enemy-verb233-cause-0153: with either bit the actor's calc (main+0x2c1d740, test at 0x2c1d77c) takes its short
// path, with no BSA update at all: the far-distance calc skip (request key 0x248e9a85, mask 0x1 or 0x201).
inline constexpr std::uint32_t kActorCalcSkip = 0x3;
inline constexpr std::uint64_t kBsaActionAttributes = 0x1a40;
inline constexpr std::uint64_t kBsaAttributeStride = 0x10;
inline constexpr std::uint64_t kBsaAttributeBits = 0x8;
inline constexpr std::uint32_t kActionVerbCount = 282;
// fix-enemy-verb233-cause-0153: action verb 233 is "ModelOnlyLOD" (the verb names, main+0x4b4abc8, 282 pointers by
// verb; 40 "Wait", 93 "Dive"): the far-distance stand-in. No AI asks it: its one request is static (main+0x4e29170,
// node 0) and its one asker the actor's own pre-calc (main+0x2c1bbb0, the ask at 0x2c1cea8), once each time THAT game
// starts to show the actor as a model only (actor +0x6a4 bit 18), for its own Link's distance and view. It clears the
// slot-0 record's took-request bit first, so its ask always goes in. Leaving it asks nothing: the AI's next move does.
inline constexpr std::int32_t kVerbModelOnlyLod = 233;
// The hit reactions InterruptSmallHit and InterruptMediumHit (ganondorf-hang-0153, CoopObjects::SwordHitHangs).
inline constexpr std::int32_t kVerbSmallHit = 134;
inline constexpr std::int32_t kVerbMediumHit = 135;
// InterruptHugeHit 136 to 140, before InterruptDie 141: the bigger hit reactions, a boss's downs among them.
inline constexpr std::int32_t kVerbDownFirst = 136;
inline constexpr std::int32_t kVerbDownLast = 140;
// Provoke: Ganondorf's and Twinrova's own taunt; its module ends when the animation 'Provoke' has played.
inline constexpr std::int32_t kVerbProvoke = 80;
inline constexpr std::int32_t kLodSlot = 0;  // that request's action slot
inline constexpr std::uint64_t kAttributeAttack = 1u << 0;
// Where action slot `slot`'s verb is, and where the attribute bits of action verb `verb` are. A verb outside 0..281
// (an empty slot) maps to the first entry, exactly as main+0x507be0 does (its csel picks the table's start), so our
// read ORs the same bits the game's own queries see (review-charsel-0118 m1).
constexpr std::uint64_t ActionVerbAt(std::uint64_t bsa, std::size_t slot) { return bsa + kBsaActionVerbs + 4 * slot; }
constexpr std::uint64_t ActionAttributesAt(std::uint64_t bsa, std::int32_t verb) {
    const auto i = static_cast<std::uint32_t>(verb);
    return bsa + kBsaActionAttributes + (i < kActionVerbCount ? i * kBsaAttributeStride : 0) + kBsaAttributeBits;
}
// Interrupt (murmur3 4112727460) is attribute 1: the reaction moves (a hit, a stun's start) that cut a move.
inline constexpr std::uint64_t kAttributeInterrupt = 1u << 1;
// fix-morpha-stuck-0153: attribute 14 of a player's action verbs is the game's "swims": QueryTargetIsSwim
// (main+0x2af5550) asks main+0x507be0 for bit 14 of its target's BSA, all five slots OR-ed.
inline constexpr std::uint64_t kAttributeSwim = 1u << 14;
constexpr bool IsSwim(std::uint64_t bits) { return (bits & kAttributeSwim) != 0; }
// An attack, or a reaction that cut one (Interrupt): one frame's reading, with no memory.
constexpr bool IsAttack(std::uint64_t bits) { return (bits & (kAttributeAttack | kAttributeInterrupt)) != 0; }
// Boss turns: a boss's attack sequence over the frames, as its samples send it (object_state::attacking). A turn
// passes only where this falls, and it falls only where an attack ENDS BY ITSELF (the Attack attribute falls into
// a plain move: Phantom Ganon's RideJumpAttack 115 into 96, each good turn of run 20261120-184021).
// A reaction (Interrupt) cuts the sequence: the plain move after it is the reaction's own tail, not a choice of
// the boss's AI, and the game hands it nothing to end it with in another game. Phantom Ganon hit into verb 134
// went on into 'Run' (verb 40, attributes 0: his retreat into a painting); handed over there (run
// 20261120-184021, and at the reaction's start in 20261120-180245) the new owner's game started that Run over
// and nothing ever ended it. So after a reaction the sequence stays on until the boss's own next attack, and the
// turn passes at THAT attack's end. `cut` is that memory, kept per actor by the walk.
// Only a boss (`latch`): a plain enemy's turn may also end on the idle rule (server/boss_turns.hpp idle_us),
// which needs its quiet time read as quiet.
struct AttackSequence {
    bool cut = false;  // a reaction ran since its last attack
};
constexpr bool InAttackSequence(AttackSequence& s, std::uint64_t bits, bool latch) {
    if ((bits & kAttributeAttack) != 0) {
        s.cut = false;  // its own next attack: the sequence ends where this attack does
        return true;
    }
    if ((bits & kAttributeInterrupt) != 0) {
        s.cut = latch;
        return true;
    }
    return s.cut;
}
inline constexpr std::uint64_t kSetBrainVerb = 0x6733b0;       // main+
// rca-brain-root-null-c9a58-0144: the brain verbs a set of OURS may put. 0 is None (no verb yet: a root's selector
// in it takes its "any other verb" child, a node the game never builds, and the walker writes through null at
// main+0xc9a58, rows 523/1821). Every set we make (a copy's owner verb, a resync, a put-back, a re-choice, a form
// copy's restore) of a verb below 1 is refused; the game's own sets are never touched.
inline constexpr bool BrainVerbSettable(std::int32_t verb) { return verb > 0; }
inline constexpr std::uint64_t kRequestActionVerb = 0xc08f0;   // main+
inline constexpr std::uint64_t kMalloc = 0x14c6c90;            // main+, as coop_puppet.h
// What kRequestActionVerb returns for a request it took (its main path,
// main+0xc10f4). A skipped request answers the same. Its two other answers
// (row 190, the lifted function): the BSA keeps one record per slot
// ([bsa + 0x1c0 + 8 * slot], slots 0-4); 2 = the slot has no record
// (main+0xc0edc); 3 = the record already took a request since the BSA's last
// update (bit 1 of its byte +0x7c, set by the accept path, cleared by
// main+0xcb9c0), whatever the verb: one request per slot a frame.
inline constexpr std::uint64_t kActionTaken = 0;
inline constexpr std::uint64_t kActionNoSlot = 2;
inline constexpr std::uint64_t kActionSlotBusy = 3;

// The action request (0x60 bytes, built on the asker's stack).
inline constexpr std::size_t kRequestSize = 0x60;
inline constexpr std::size_t kReqPlaces = 0x00;   // 3 x Vec3; the first float NaN: no place
inline constexpr std::size_t kReqKind = 0x24;     // u32 4 (checked by the game)
inline constexpr std::size_t kReqKind2 = 0x28;    // u32 0x11a (checked)
inline constexpr std::size_t kReqExtra = 0x2c;    // 2 x f32, NaN: none
inline constexpr std::size_t kReqKind3 = 0x34;    // u32 the places' kind: default 0x10, each asking node its own (row 222)
inline constexpr std::size_t kReqPlug = 0x38;     // a plug pointer, used when the byte at 0x40 is 1
inline constexpr std::size_t kReqHasPlug = 0x40;
inline constexpr std::size_t kReqSlot = 0x48;     // s32
inline constexpr std::size_t kReqVerb = 0x4c;     // s32
inline constexpr std::size_t kReqFlags = 0x50;    // u16
// Flags bit the request function reads as a new move (main+0xc0f4c: the same verb then counts as another, the
// move starts over from its start, its module's own sub-state with it).
inline constexpr std::uint16_t kReqStartOver = 0x100;
// fix-phantom-return-fall-r3-0152: flags bit 0 is the game's interrupt ask. Only ExecuteBSASetInterruptActionVerb and
// ...WithArgs set it (their vtable slot 42, main+0x262c9b0 / 0x262e800, returns 1; every other asking node's returns
// 0, main+0x262c430; main+0xc0730 puts it in the request). For slot 0 the request function then ends the running
// action sequence and marks the slot interrupted (main+0xc0ecc..0xc0ef8, 0xc1320: BSA +0x3c50 -> +0x3c58, byte
// +0x3ce8 = 1), and the BSA update runs no action sequence while that byte is 1 or 2 (main+0xcbe7c). That is how
// EnemyCommon.interruptseq.root (node 12) starts a hit reaction that its AI's every-frame ask cannot replace. We
// never set it; an ask of the game's that carries it is its own reaction and is never held.
inline constexpr std::uint16_t kReqInterrupt = 0x1;
// fix-phantom-ganon-rally-0152: ActionVerb InterruptWeakPointHit (the game's enum): the fall of Phantom Ganon
// ('DownTimeReaction_*') and Ganondorf ('LightBallDamage_*') when a returned ball hits them.
inline constexpr std::int32_t kInterruptWeakPointHit = 139;
inline constexpr std::int32_t kInterruptDie = 141;  // its death's move: never held for a knock-down
inline constexpr std::size_t kReqNode = 0x58;     // the asking AI node
// Row 222 part 2: our request block holds the request, then a pool of the owner's variation names (plug strings,
// each written once into its own slot and never moved: the game may keep a plug pointer past the request).
inline constexpr std::size_t kVariantSlots = 16;
inline constexpr std::size_t kVariantSlotSize = 40;  // kMaxBossVariantChars + its end, rounded up
static_assert(kVariantSlotSize > coop::protocol::kMaxBossVariantChars);
inline constexpr std::size_t kPoolSize = kVariantSlots * kVariantSlotSize;  // one pool of names
inline constexpr std::size_t kBlockSize = kRequestSize + kPoolSize;        // the request, then the first pool
// Pools full: another kPoolSize from the game's heap (the game's plug names are a bounded set), at most this many.
inline constexpr std::size_t kMaxVariantPools = 16;
inline constexpr std::uint32_t kKind = 4;
inline constexpr std::uint32_t kKind2 = 0x11a;
inline constexpr std::uint32_t kKind3 = 0x10;
// design-copy-no-node-ask-0142: the asking node of the game's own node-less ask (main+0xc3290 loops the action slots
// and calls main+0xc08f0 with node 0 and flags 0; c08f0 only stores the node in the slot, slot+0x58). A copy whose
// own AI names no node asks the owner's move with it. Same value as CoopEnemyFormsGame::kNoNode (static_assert there).
inline constexpr std::uint64_t kNoNode = 0;
} // namespace addr

using Request = std::array<std::uint8_t, addr::kRequestSize>;

// The protocol's action from a request as the game made it; nothing when its
// checked words are not the game's. `plug` says the request named its places
// through a plug (those are not sent: the copy then has its own places).
std::optional<BossAction> ActionFromRequest(const Request& r, bool* plug = nullptr);
// A request for the game from the owner's action, asked by `node` (the copy's
// own AI node that asks this move, or addr::kNoNode when its AI named none: the
// game's own node-less ask, main+0xc3290, asks with node 0 too).
Request RequestFromAction(const BossAction& a, std::uint64_t node);
// ganondorf-hang-0153: a hit reaction's request as the boss's own Provoke: no plug, no place, no start-over (the rest
// as the game made it: slot, kinds, asking node).
Request ProvokeInstead(const Request& reaction);

// Row 177 (Phantom Ganon never seen out of his painting on a copy, so never hit there): what the copy's own AI
// names when it asks a move itself, its asking node and its plug. The game's request function (main+0xc08f0)
// keeps the asking node in the move's slot and, for the same verb asked again with its "changed" argument,
// compares that node's name with the request's plug name (main+0xbe070); a mismatch starts the move over. The
// owner's game always names the node that asks that move; a copy that named whichever node of its own asked last
// (another move's) had its move started over by the owner's every ask: PhantomGanon.action.appear waits one step
// (ExecuteGenericDummyAction) before its fade-in (EnemyCommon.OneShotAppearOrDisappear, which also ends his
// forced no-hit), so he stayed unseen and unhittable on every copy while the owner's Disappear (no wait) worked.
struct OwnAsk {
    std::uint64_t node = 0;
    std::uint64_t plug = 0;
    bool has_plug = false;
    bool named = false;  // row 222: `plug` is the owner's variation by name (Table::WithVariant), not our AI's own
    std::uint32_t kind = addr::kKind3;  // row 222: the places' kind its own AI asked this move with (kReqKind3)
    bool operator==(const OwnAsk&) const = default;
};
// The request for the owner's action as the copy's own AI would ask it: `ask`'s node, and its plug when it is the
// owner's variation by name (`named`, with the owner's places: an ask by plug names its places too, Twinrova's
// 'Ice' the Link it aims at), or our own AI's plug when the owner's action names no place (an older owner).
Request RequestFromAction(const BossAction& a, const OwnAsk& ask, std::uint32_t kind = addr::kKind3);
// Row 222 (run 20261124-011531): the places' kind (kReqKind3) to put the owner's action in with. The game's request
// function (main+0xc09f0) keeps the request's kind with the move's places, and each asking node sets its own:
// Twinrova's 121 node 0 (Link and a point off him), another of her nodes 0x10 (Link and a point 0.8 above him). The
// owner's places put in with the default 0x10 where the owner's node asked 0 gave the copy no FireBullet and no
// IceBullet (with no place at all, the node aimed by itself and shot). So: the owner's kind (component 24), else the
// kind the copy's own AI asked this same move with, else the game's default.
std::uint32_t KindFor(const std::optional<std::uint32_t>& owner,
                      const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk>& by_move, const BossAction& a);
// A request's places (a place whose first float is NaN, or any not finite: none). Row 222 (diag run
// 20261123-160338): an ask by plug names them too (Twinrova's 'Ice': the Link it aims at and a second point); bsa's
// action leaves them out for such an ask (an older copy puts its own plug in only for an action with no place), so
// an owner sends them with the ask's variation (BossVariant::places, component 24).
std::array<std::optional<coop::protocol::Vec3>, 3> PlacesOf(const Request& r);
// The copy's own ask to name for `a` from what its own AI asked: the same slot and verb, else the slot's last,
// else its last ask of all (`last`). Nothing when it never asked (no node yet).
std::optional<OwnAsk> AskFor(const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk>& by_move,
                             const std::map<std::int32_t, OwnAsk>& by_slot, std::uint64_t last, const BossAction& a);
// Row 222 (diag run 20261123-160338): an AI node keeps its own choice of a move's variation. The copy's own 121
// node, whose own AI had just asked the plain (Fire) shot, played the owner's 'Ice' put in through it (Attack_L)
// but shot nothing; the same 'Ice' put in through another node (its StartBattle node) shot ice. Each node's own
// last choice of each move it asked (node, slot, verb): its variation ("" plain, the plug's name, "?" a plug not
// read as a name). Kept per move, not only a node's last ask (review-01112-h): a node that chose Fire and then
// asked another move still holds its Fire.
struct OwnVariants {
    std::map<std::tuple<std::uint64_t, std::int32_t, std::int32_t>, std::string> choices;  // at most kMaxOwnAsks
};
// Which node AskFor named (the put-in log, the LANE1 proof): its own node of the move, the slot's last, its last
// node, another node of its own, or the move's own though it chose another variation (every node conflicts).
enum class AskRule { own, slot, last, other, all_conflict };
std::string_view AskRuleName(AskRule rule);
// AskFor for the owner's move in its variation `variant` (nothing: not known, plain AskFor): never a node whose own
// choice of this same move is ANOTHER variation (its own choice would undo ours); the slot's last node, the last
// node, or another node of its own then, in that order; only when every node it has conflicts, the move's own.
// `rule` (when given) says which.
std::optional<OwnAsk> AskFor(const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk>& by_move,
                             const std::map<std::int32_t, OwnAsk>& by_slot, std::uint64_t last, const BossAction& a,
                             const OwnVariants& own, const std::optional<std::string>& variant,
                             AskRule* rule = nullptr);
// The variation of a copy's own ask (OwnVariants): "" plain, the plug's name, "?" a plug not read as a name.
std::string OwnAskVariant(const Request& r, const std::optional<std::string>& plug_name);
// B3 (design-b3-skulltula 3.1): the game's AI asks its current move again every frame with "changed" 0; the request
// function starts another move only for changed 1 (a plug-name mismatch) or kReqStartOver (h: kReqStartOver), so such
// a repeat is not a change: the owner does not record it, a copy does not put it in. True when `now` is not changed,
// has no kReqStartOver, and its slot, verb, flags, places, extra and variation equal `last`'s (`last.changed` is not
// read).
constexpr bool IsRepeat(const BossAction& last, const std::optional<std::string>& last_variant, const BossAction& now,
                        const std::optional<std::string>& now_variant) {
    return !now.changed && (now.flags & addr::kReqStartOver) == 0 && now.slot == last.slot && now.verb == last.verb &&
           now.flags == last.flags && now.places == last.places && now.extra == last.extra &&
           now_variant == last_variant;
}
// repeat-window: `now` asks `last`'s move again (IsRepeat), but its places or extra pair may have moved (the AI aims at
// a player who walks), and `last` may be the start (kReqStartOver). A change (the copies need the newest place), but
// only the newest such ask of a move counts: it replaces the one before in BossBsa::recent (Table::OnActionVerb).
constexpr bool IsMovedRepeat(const BossAction& last, const std::optional<std::string>& last_variant,
                             const BossAction& now, const std::optional<std::string>& now_variant) {
    BossAction there = last;
    there.flags = static_cast<std::uint16_t>(there.flags & ~addr::kReqStartOver);
    there.places = now.places;
    there.extra = now.extra;
    return IsRepeat(there, last_variant, now, now_variant);
}

// Row 222 part 2 (component 24): a boss move's variation is its request's plug name. The game runs the command
// '<verb's name>:<plug>' (no plug: the plain command; main+0xbe070): Twinrova's ranged attack is plain for Fire and
// 'Ice', '1FeintFire', ... for the others; every boss move asked by plug likewise ('StartBattle', ...). The plug is
// a const char*. VariantName reads it: the name when it is 1 to kMaxBossVariantChars printable characters ending in
// a 0 (ValidVariantName), else nothing (not a name we can send). `read` is bool(std::uint64_t address, void* out,
// std::size_t size), the guest reader; a bulk read that fails (a page's end) is read again byte by byte.
template <class Read>
std::optional<std::string> VariantName(Read&& read, std::uint64_t plug) {
    if (plug == 0) {
        return std::nullopt;
    }
    std::array<char, coop::protocol::kMaxBossVariantChars + 1> b{};
    const bool bulk = read(plug, b.data(), b.size());
    std::string name;
    for (std::size_t i = 0; i < b.size(); ++i) {
        if (!bulk && !read(plug + i, &b[i], 1)) {
            return std::nullopt;
        }
        if (b[i] == '\0') {
            if (name.empty() || !coop::protocol::ValidVariantName(name)) {
                return std::nullopt;
            }
            return name;
        }
        name.push_back(b[i]);
    }
    return std::nullopt;  // no end within kMaxBossVariantChars: not a name
}
// The owner's variation of its action change `seq` (nothing: not known; an older owner, or a name it could not read).
std::optional<std::string> VariantOf(const std::optional<BossVariants>& v, std::uint32_t seq);
// The variation of `state.action` (a resync's move): its newest action change in recent, else (all of recent brain
// changes) the newest entry older than recent, which the owner sends for its action now (Table::OwnerState).
std::optional<std::string> ActionVariantOf(const BossBsa& state, const std::optional<BossVariants>& v);
// Twinrova hand-over (0.12.0): a new owner's first state `theirs` goes on from the chain we held at the hand-over
// (`ours`: our own state as its old owner, or the old owner's last state as a copy). A new owner counts on from the
// last state it had of the old owner, so its change at our newest seq is ours (the same change) when it had all of
// ours; then every change after it is new and is made in order, not collapsed into a resync. Any change both hold
// that differs (it had not had all of ours): not this chain. repeat-window: our newest change may be gone from theirs
// when it was a move asked again and the old owner replaced it by a newer one (IsMovedRepeat).
bool ContinuesChain(const BossBsa& ours, const BossBsa& theirs);

enum class Role : std::uint8_t { owner, copy };
// Twinrova hand-over (tw-handover-3): a boss whose copy holds its own AI's starts of a move other than the owner's
// (Table::OnActionVerb, answered busy) so its AI asks the owner's move when the owner's put-in comes. Twinrova only.
bool HoldsOwnStarts(std::string_view name);
// build-twinrova-sisters-idle-0144: Kotake or Koume, the two her battle manager orders (not merged Twinrova).
bool IsTwinrovaSister(std::string_view name);
// review-0144-jt (fix-twinrova-takeover-wait-idle-0144 R3): an animation a sister's own Fly move plays (verb 4:
// 'Fly_Start', 'Fly', 'Fly_OneTime', 'Fly_Smile', 'Fly_Provoke', 'Fly_Turn', 'Move_Attack_Charge'; keep-ip36 B:12351,
// A:12330-12581). Made ours in one of them she flies already: no fly-wait watch (natively 'Fly' runs up to 41 s).
inline bool IsSisterFlyMoveAnimation(std::string_view animation) {
    return animation.starts_with("Fly") || animation == "Move_Attack_Charge";
}

// Whether a plain enemy's death runs here now: its life is 0 in our game, or its owner's died.
bool PlainDeath(std::optional<std::int32_t> life, bool owner_dead);

// Row 149's stall check (Table::kStallSteps) judges only a fight move: an animation read, a life above 0, and
// neither a death animation (coop::protocol::anim::IsDeath) nor a cutscene's (anim::IsEvent). Every boss and every
// part (Twinrova's sisters, Bongo Bongo's hands, Ganon) is judged by its own animation and life.
// fix-deadhand-wait-stall-0141: nor a wait its AI chose. `attacking` is Boss::attacking, the game's own Attack and
// Interrupt attributes of its current action verbs (addr::InAttackSequence: a reaction's tail stays on): false is a
// move that is neither an attack nor a reaction's tail, a wait the game leaves on a player's act (Dead Hand's
// 'Wait_UnderGround' until a hand has caught someone), however long the players keep away. Not read: judged.
// fix-boss-stall-waits-0143: `own_attack` is Boss::own_attack, the Attack or Interrupt attribute of its current action
// verbs in this frame (addr::IsAttack: a reaction running now stays judged as before), not the carried sequence (Boss::attacking stays on after a reaction until its next attack: a Bongo Bongo
// hand stunned in 'DamageLp', verb 13, or his body in 'Attack', verb 40, read as attacking for the whole wait).
// fix-crash-barinade-tentacle-unbind-0152: nor Barinade's 'Body_All_Material_Anime', her look and no move.
// fix-phantom-return-stall-0152: the animations of the knock-down a returned ball gives (addr::kInterruptWeakPointHit):
// Phantom Ganon's 'DownTimeReaction_*' and 'Down_Fall*', Ganondorf's 'LightBallDamage_*' (their AS files, as
// CoopObjects' IsStunAnimation reads them), and the protocol's stun words.
inline bool KnockDownAnimation(std::string_view animation) {
    return animation.starts_with("DownTimeReaction") || animation.starts_with("LightBallDamage") ||
           coop::protocol::anim::IsStun(animation);
}
// fix-phantom-return-fall-r3-0152: the last animation of that knock-down (PhantomGanon.actioninterruptfalldown node 14
// EndASName, Ganondorf's LightBallDamage_End): the fall's module ends with it and plays nothing after, so his
// animation never leaves it by itself.
inline bool KnockDownLastAnimation(std::string_view animation) {
    return animation == "DownTimeReaction_End" || animation == "LightBallDamage_End";
}
// Which of its AI's asks for slot 0 reach the game while his asked knock-down plays: the knock-down's own verb, his
// death, and the game's own reaction (addr::kReqInterrupt). Every other one would replace the fall.
constexpr bool KnockFallPasses(std::int32_t verb, std::uint16_t flags) {
    return verb == addr::kInterruptWeakPointHit || verb == addr::kInterruptDie || (flags & addr::kReqInterrupt) != 0;
}
// fix-phantom-only-flies-r4-0152: the ask that runs his asked knock-down on for one frame: its own verb again for slot
// 0, asked by `node` (the node the taken ask named), with no kReqStartOver and no place. The game runs a move's
// module ONLY inside its request function, when the slot's own verb is asked again (main+0xc0f44 same verb ->
// 0xc0f60 -> 0xc100c: bl main+0xc2090, the module's update with the frame's times BSA +0x38/+0x3c); the BSA's update
// asks a default for slots 1-4 only (main+0xce0bc: from slot 1). The game's own reaction does just that: its node
// (EnemyCommon.interruptseq.root node 12, in the selector's Update) asks the reaction's verb every frame.
Request KnockFallRepeat(std::uint64_t node);
// fix-phantom-guest-invisible-0152: a copy of Phantom Ganon stayed unseen and without a hit body in his ball half. What
// shows him is the SECOND update of his Appear (PhantomGanon.action.appear.module [11]: a step that does nothing, then
// EnemyCommon.OneShotAppearOrDisappear: the fade-in and his no-hit bodies' end), and the game updates a move only when
// its verb is asked again (above). A copy gets the owner's verb once; its own AI's asks are skipped unless it happens
// to ask that same verb. So his copy's Appear could stand at its first step, and nothing in the ball half (Fly, the
// throws, his fall) shows him: his Disappear and his hurt move hid him, his brain's start does too (a late joiner).
// So: the owner's Appear is asked on for kShowRepeats frames on the copy (changed 0), and a copy that is in the ball
// half (the owner's Fly) and was not shown there yet gets his Appear once, then the owner's move again.
// Without a hit body a guest's sword finds nothing either (g445-pgB: no hit record on the copy, 6 swings).
inline constexpr std::int32_t kAppearVerb = 95;
inline constexpr std::int32_t kSkyFlyVerb = 7;  // Phantom Ganon asks it in his ball half only
inline constexpr int kShowRepeats = 4;          // two updates are needed; the rest is spare
inline constexpr int kShowBusyAsks = 30;        // frames the slot may answer busy before a show is given up
inline constexpr int kShowFails = 3;            // shows given up before the copy is left as it is
constexpr bool ShownByAppear(std::string_view name) { return name == "Enemy_DungeonBoss_PhantomGanon"; }
// The moves of his painting half: each one may leave him hidden or his bodies without a hit again. Not verb 40: he asks
// it for a frame or two between two flights of his ball half too (g445-pgB, 7 -> 40 -> 112), where it hides nothing: he
// would fade in again in the middle of the fight.
constexpr bool PaintingHalfMove(std::int32_t verb) {
    return verb == 4 || verb == kAppearVerb || verb == 96 || verb == 115 || verb == 134;
}
// fix-boss-hits-one-player-0153: a boss that opens in its own stun opened only in the game whose AI ran that stun. What
// opens it is steps of the stun's module (King Dodongo: DungeonBossDodongo.action.interruptweakpointhit [85] [28] [23]
// [48], at an event of 'BombEat' and as 'Down' starts; Volvagia: DungeonBossVolvagia.action.interruptsmallhit [61]..[74],
// at an event of her stun; Bongo Bongo: Enemy_DungeonBoss_BongoBongo.action.smallDamage [59] -> [54], his eyebrow off
// his eye after 50 frames), and the game updates a move only when its verb is asked again (as kAppearVerb's note). A
// copy got the owner's stun once, its own AI, not stunned, asked other moves (skipped), and it lay there closed: its
// player's sword struck the armour while the player who made the stun hit the weak point. So the owner's stun is asked on
// here (changed 0), once a frame, until it was open for StunOpenMs or the owner's stun is over; a frame its own AI asks
// it is left to that ask. It stops before the module's own chance time runs out (DungeonBossCommonParam
// ChanceTimeParameters, the shorter of Before- and AfterFirstDamage, 30 a second, less half a second): the owner's may be longer, and a module at
// its end would close the copy early. Not asked on, it stays as it is until the owner's next move ends it. The owner's
// game judges every hit, so nothing counts on a boss that is closed there.
// Not here: Gohma (stunned, every player hits her; her eye before it is no stun), Barinade and Morpha (nothing wrong
// seen), Phantom Ganon and the others whose stuns move their body.
constexpr std::uint64_t StunOpenMs(std::string_view name, std::int32_t verb) {
    if (name == "Enemy_DungeonBoss_Dodongo" && verb == addr::kInterruptWeakPointHit) {
        return 3800;  // 180, 130
    }
    if (name == "Enemy_DungeonBoss_Volvagia" && verb == addr::kVerbSmallHit) {
        return 3500;  // 120, 130
    }
    if (name == "Enemy_DungeonBoss_BongoBongo" && verb == addr::kVerbSmallHit) {
        return 3000;  // 105, 196
    }
    return 0;
}
// fix-phantom-ganon-paintings-0153: the same rule in his ride back into a painting. His Disappear (verb 96,
// PhantomGanon.action.disappear [7]) counts 37 frames (30 a second) and only then hides him and ends his hits ([5]). A
// copy whose own AI asked another move ran its first update only: he stayed in sight there, rode through the wall and on
// to the next painting with his owner's place, while his owner's was hidden and took no hit (guest logs of
// rc-selftest-0152, 66 rides that began in sight: 19 kept their hit bodies, gb2a-pgB A 18118-18675; 45 lost them only by
// CoopBossGuard's hold, g173-pg A 19409-19508). So the owner's Disappear is asked on for kHideRunMs, and
// his 'Run' (verb 40), which would end it, waits here until then: the owner's ends at 37 frames too, so it can come a
// frame early. Only the plain one: its other variations ('First', 'BackwardsMove') are other modules with no such count.
inline constexpr std::int32_t kDisappearVerb = 96;
inline constexpr std::int32_t kPaintingRunVerb = 40;
inline constexpr std::uint64_t kHideRunMs = 1400;
constexpr bool HidesLate(std::string_view name, std::int32_t slot, std::int32_t verb, std::string_view variant) {
    return ShownByAppear(name) && slot == 0 && verb == kDisappearVerb && variant.empty();
}
inline constexpr std::uint64_t kStunBeginMs = 6000;  // its down's first animation by then ('BombEat' comes before it)
// fix-phantom-owner-floor-0152: Phantom Ganon fell through the floor in every fall, in a game that had held him as a copy
// when he left the paintings (rc-selftest-0152 gb2a-pgB: A 4 of 4 falls, B, whose own game ran that move, 0 of 3). His
// controller's own rigid body had its contact off. His hurt move (134) turns it off at its start and in its Disappear
// (PhantomGanon.action.interruptsmalldamage [3], [31], [33]: OneshotChangeForceNoHitMode, IsNoHit 1,
// IgnoreCharactorCtrl 0; disappearbackwards [11], [13] too), and in his whole AI only that move's PhaseChange step gives
// it back ([5], IsNoHit 0, IgnoreCharactorCtrl 0): his Appear leaves that body out (OneShotAppearOrDisappear [5],
// IgnoreCharactorCtrl 1). A copy runs one update of the hurt move, so [5] never came: nothing held him in his fall's
// state 1 (the module's own floor test is a ray: 'DownTimeReaction_Landing' played, then he went on down). A copy is
// placed by us, so it showed only once that game owned him, and for the rest of the fight. So in the ball half's Fly
// (its brain verb, as his utility.root [5] tests it, and Fly in slot 0: no part of the hurt move or of his rush's sweep)
// that body has its contact, whoever owns him and however he came there (CoopBossGuard, Want::floor).
inline constexpr std::int32_t kSkyBrainVerb = 14;
constexpr bool FloorBodyDue(std::string_view name, std::int32_t brain_verb, std::int32_t slot0_verb) {
    return ShownByAppear(name) && brain_verb == kSkyBrainVerb && slot0_verb == kSkyFlyVerb;
}
bool StallJudged(std::string_view animation, std::optional<std::int32_t> life,
                 std::optional<bool> own_attack = std::nullopt);
// design-boss-owner-model-0144 P1c idle watch (Table::StillWatch, out of a take-over's window): it judges a fight move
// with its own Attack or Interrupt attribute (Boss::own_attack), and a wait its AI chose only for these bosses.
// Ganondorf's 'Wait' (verb 103, attributes 0x0) after his AI lost its target is such a wait (bubba000 12-15). Every
// other boss's no-attack phase waits on the players: Gohma on the ceiling, Barinade's jellyfish, Phantom Ganon in his
// paintings, Volvagia burrowed, Morpha in her water, Bongo Bongo's hands, Twinrova in the air, Dead Hand under the
// ground (fix-deadhand-wait-stall-0141, fix-boss-stall-waits-0143): never re-chosen there.
bool IdleWaitJudged(std::string_view name);

// meg-wipe-0153: the brain verb a re-choice sets on a boss of ours in brain verb `own`. Every boss: that verb again.
// Meg: her fight (12, LandBattle) started again while her doubles live waits for good for them to go (verb 40): only
// a hit or her own message ends them, and nobody sends it. Her way home (16) sends it, so it goes in instead. It
// finds no target by itself: kMegHomeSteps later, when she is still in it, her fight goes in, whose start searches one
// (Entry::home_until). One that left it by herself fights with new doubles: a later re-choice is her way home again.
inline constexpr std::int32_t kMegFightVerb = 12;
inline constexpr std::int32_t kMegHomeVerb = 16;
inline constexpr std::uint64_t kMegHomeSteps = 180;  // 3 s: her doubles' own disappear
// fix-meg-no-start-0152: her fight with no target leaves for 16 on the next frame, and 16 is a dead end for her: its
// search runs only once her way home's moves are over, and their last one (40, waiting unseen) does not end. (Made ours
// before her fight, after a Try Again: our own search never ran, so 12 fell back to 16 and nobody woke her.) Ours and
// home like that this long, she goes back to the wait she starts in (kBrainWait): it looks for a player every frame and
// sets her fight itself, as after a load.
inline constexpr std::int32_t kMegHomeMove = 40;
inline constexpr std::uint64_t kMegHomeIdleSteps = 60;
constexpr bool IsMegHomeIdle(std::string_view name, std::int32_t brain, std::int32_t move) {
    return name == "Enemy_MiddleBoss_Poe_Meg" && brain == kMegHomeVerb && move == kMegHomeMove;
}
std::int32_t RechooseVerb(std::string_view name, std::int32_t own);

// fix-boss-stall-waits-0143: the group a boss member belongs to whose members order each other by the game's own
// actor messages (docs/dungeons-boss.md "Bongo Bongo's messages", read-bpt-5: the body orders a hand 0x34260000 and
// waits for its action end 0x34260001; a clapping hand waits for both hands' ready flags in the body). Such a member
// holds its move (an attack verb, 112, with a wait in it) until another member acts: the stall check judges the
// group, not the member (Table::Publish). Empty: no such group (King Dodongo and his spawner, Gohma and her eggs:
// each AI chooses alone).
std::string_view OrderGroupOf(std::string_view name);

// Row 138 (2)(7), #238: whether our game's own hit on a copy took life (its life read before the hit, in the walk
// before, and after it). Such a hit is the owner's to judge: its DAMAGE goes to the owner, the server keeps the boss
// with its owner (only a hit that takes no life, a stun, hands it over), and the owner's game's reaction comes back
// as its verbs. So the copy's own brain stays skipped (Table::NoteOwnDamage). A life not read either time: unknown,
// false (the copy runs its own reaction as before).
bool OwnHitTookLife(std::optional<std::int32_t> before, std::optional<std::int32_t> after, std::int32_t kept = 0);

// One boss the Objects step saw in its walk.
// Row 178: the game's own "takes no hit now" state of an actor (addr::kLifeInvincible*, kComponentNoHit),
// as its damage step and QueryIsInvincibleAny read it. A hit its own game would refuse (an invincibility,
// or every rigid body in no-hit mode) is TakesNoHit.
struct HitGuard {
    bool read = false;             // the Life component was read (else nothing is known: not refused)
    std::int32_t invincible_names = 0;
    std::int32_t invincible_other = 0;
    std::uint32_t life_flags = 0;
    std::int32_t bodies = 0;       // rigid bodies in the no-hit map
    std::int32_t no_hit_bodies = 0;  // of them, in no-hit mode
    bool TakesNoHit() const {
        const bool invincible = (life_flags & 0x40) == 0 && (invincible_names > 0 || invincible_other > 0);
        return read && (invincible || NoContact());
    }
    // fix-boss-copy-nonleader-0151: every rigid body in no-hit mode (the game turned its contact off), the only
    // state a copy is held in (component 38's bodies_no_hit; an invincibility keeps contact: TakesNoHit only).
    bool NoContact() const { return read && bodies > 0 && no_hit_bodies == bodies; }
    // Component 38's bits (coop::protocol::object_guard).
    std::uint8_t GuardBits() const {
        return static_cast<std::uint8_t>((TakesNoHit() ? coop::protocol::object_guard::takes_no_hit : 0u) |
                                         (NoContact() ? coop::protocol::object_guard::bodies_no_hit : 0u));
    }
};

// build-enemy-copy-awake-p0a-0145 (design-enemy-copy-awake-0145 phase 0a): why the game sleeps a copy, for the asleep
// line only. Read only, copies only, by the feeder's walk (coop_objects.cpp); nothing: not read.
inline constexpr std::uint64_t kActorSleepReasons = 0x30;       // u32: low 10 bits, one per sleep reason (main+0x99230)
inline constexpr std::uint32_t kSleepReasonBits = 0x3ff;
inline constexpr std::uint64_t kActorRangeBits = 0x4a8;         // u32: bits 8-9 out of range (main+0x1a7710)
inline constexpr std::uint64_t kPlacementSleepFlags = 0x98;     // u32 at [actor +0x3d8] +0x98 (bit 6: reason 9)
inline constexpr std::uint64_t kPlacementGroupObject = 0x80;    // u64 at [actor +0x3d8] +0x80 (0: no range sleep ask)
// build-enemy-copy-awake-p2-0145: the game's level-of-detail flags, u16 [[actor+0x270]+0xb0]+0xc4 (the component at
// table +0xb0, not the BSA at +0x188: p0c read that one's +0xc4, 0x0000); its bits 1+2 and 4 are the pre-calc's two
// "far" tests (Hookshot patch 0101). And the actor's request tree (+0x468) as "key:mask" text, read when said.
inline constexpr std::uint64_t kSleepLodComponent = 0xb0;      // table -> the LOD component
inline constexpr std::uint64_t kSleepLodFlags = 0xc4;          // u16 there
struct SleepRead {
    std::optional<std::uint32_t> mask;             // +0x30 & kSleepReasonBits
    std::optional<std::uint32_t> word;             // +0x30 whole (build-enemy-copy-awake-p0c-0145)
    std::optional<std::uint16_t> lod_flags;        // [[+0x270]+0xb0]+0xc4 (p2; ReadSleep; not read: left out)
    std::optional<std::string> requests;           // the request tree, "key:mask ..." (p2; read when the line is said)
    std::optional<std::uint32_t> request_mask = std::nullopt;  // +0x464, that tree's OR (fix-enemy-verb233-cause-0153)
    std::optional<std::uint32_t> range_bits;       // +0x4a8
    std::optional<std::uint32_t> placement_flags;  // [+0x3d8]+0x98
    std::optional<bool> group_object;              // [+0x3d8]+0x80 != 0
};

struct Boss {
    std::uint64_t actor = 0;
    std::uint64_t bsa = 0;  // [[actor + 0x270] + 0x188]
    Role role = Role::owner;
    std::string name;
    std::uint8_t owner = 0;  // the owning player's number (a new one: a copy starts again)
    // Its Life component (0: not read). A copy's is held at life 1 by its own
    // Life step (HeldLifeStep) until `owner_dead`: the owner's game said it
    // died (its life 0 in the owner's samples, or its ObjectRemove dead).
    std::uint64_t life_component = 0;
    bool owner_dead = false;
    // A plain enemy (every Enemy_ that is not IsBoss: a Deku Baba, a Skulltula, a Lizalfos outside a mid-boss
    // room), on the same path as a boss: one model for every enemy (fable-g4-enemies). What differs:
    // - its Life is never held here: the Sync's own rules share its kills (issue 133), a copy dies of our hit;
    // - `own_death`: its death runs here now (its life is 0 in our game, or its owner's died): the copy runs
    //   every change of its own from then on, as a boss's named by SetDying. A boss body's too (PlainDeath, every
    //   enemy): a body that dies before its fight's outro (Twinrova's Koume and Kotake, whose own death flow starts
    //   the fusion event) runs its own death, as the owner's body does;
    // - its own brain asking for another brain verb than the owner's is told (TakeOwnWants): it wants to act
    //   on our Link (the wake and chase rules of the Sync hand it over; its AI then runs it as ours).
    bool plain = false;
    bool own_death = false;
    // Row 149 (the stall check, Table::kStallSteps): what our walk read of it now, its AS slot 0 animation and its
    // life (nothing: not read).
    std::string animation = {};
    std::optional<std::int32_t> life = std::nullopt;
    // Row 178 (the fall guard, Table::kFallBelowStart): its place in our walk (nothing: not read).
    std::optional<coop::protocol::Vec3> position = std::nullopt;
    // Boss turns: its current action verb's Attack attribute in our game (addr::IsAttack; nothing: not read).
    std::optional<bool> attacking = std::nullopt;
    // fix-boss-stall-waits-0143: its current action verbs' own Attack or Interrupt attribute this frame (addr::IsAttack;
    // no memory of a reaction; nothing: not read). The stall check's reading (StallJudged).
    std::optional<bool> own_attack = std::nullopt;
    // design-boss-softlocks-0144 P3 (Iron Knuckle throne pair; CoopObjects::Sync::ThronePartnerDead): its throne partner
    // died in this scene visit and our Link is near it (only ever set for a Black or White knuckle); whether the
    // partner's actor is on our walk now and its life (the proof line).
    bool throne_partner_dead = false;
    bool throne_partner_found = false;
    std::optional<std::int32_t> throne_partner_life = std::nullopt;
    // build-enemy-copy-asleep-0145 (rca-enemy-watch-pairs-0145 plan A): a copy our game does not update now (its actor
    // state is not 4, present: the game sleeps an actor ~25 m or more from its Link, state 6; or its request mask
    // keeps its BSA from updating, a far model: CopyAwake) is asked
    // nothing (Table::StepOne): its actor state and its distance to our Link as our walk read them, for the line
    // (nothing: not read). Read for copies only; an owner's is never consulted.
    bool awake = true;
    std::optional<std::uint32_t> actor_state = std::nullopt;
    std::optional<float> apart = std::nullopt;
    SleepRead sleep{};  // build-enemy-copy-awake-p0a-0145: why it sleeps (the line; copies only)
    // A boss copy's: its owner's newest animation (Sync::BossOwnerAnimations; "": none came), for RollIsDone.
    std::string owner_animation = {};
    // It holds our Link now (coop_friend_frees.h): not judged by the stall check.
    bool holding = false;
};

// build-enemy-copy-asleep-0145: whether our game updates a copy whose actor state (+0x2c) reads `state`: only state 4
// (present; 3 made and kept, 6 asleep are not updated, so its slots answer every ask busy). Not read: awake (as before).
// fix-enemy-verb233-cause-0153: nor is one present whose request mask (+0x464) skips its calc (addr::kActorCalcSkip: our
// game shows it as a far model) or gates its BSA update (addr::kActorUpdateGate): its slots keep what they held. A
// boss or its part ('boss') only by the calc skip: the gate alone may be a pause of a few frames, and a boss's changes
// are put in order, never dropped for the state now. A mask not read: by the state alone, as before.
constexpr bool CopyAwake(std::optional<std::uint32_t> state, std::optional<std::uint32_t> request_mask = std::nullopt,
                         bool boss = false) {
    if (state && *state != 4) {
        return false;
    }
    const std::uint32_t stops = boss ? addr::kActorCalcSkip : addr::kActorCalcSkip | addr::kActorUpdateGate;
    return (request_mask.value_or(0) & stops) == 0;
}

// The asleep line's middle: "state 6, sleep mask 0x008 (reasons 3), range bits 0x308 (actor +0x4a8), placement flags
// 0x00000040 (+0x98), group object yes ([+0x3d8]+0x80), 41 m from our Link". A part not read says "not known"; none
// read (an entry the feeder did not read): only the state and the distance, as before.
std::string AsleepHow(std::optional<std::uint32_t> state, const SleepRead& sleep, std::optional<float> apart);
// build-enemy-copy-awake-p0c-0145 (design-enemy-copy-awake-0145 phase 0c): the words of a copy PRESENT (state 4) that
// our game does not update: AsleepHow's (with the whole +0x30 word and the BSA flags when read) and its animation
// ("animation 'CeilingWait'"; none read: "animation not known"). The give-up line and the Life kept line say them.
std::string PresentHow(std::optional<std::uint32_t> state, const SleepRead& sleep, std::optional<float> apart,
                       std::string_view animation);
// The feeder's read of it (pure: get32/get64(address) give std::optional, nothing when the address is not readable).
// No placement ([+0x3d8] 0 or not readable): its flags and group object stay not known.
template <class Get32, class Get64>
SleepRead ReadSleep(std::uint64_t actor, Get32&& get32, Get64&& get64) {
    SleepRead s;
    if (const std::optional<std::uint32_t> word = get32(actor + kActorSleepReasons)) {
        s.word = *word;
        s.mask = *word & kSleepReasonBits;
    }
    s.range_bits = get32(actor + kActorRangeBits);
    s.request_mask = get32(actor + addr::kActorRequestMask);
    if (const std::optional<std::uint64_t> table = get64(actor + addr::kActorComponents); table && *table != 0) {
        if (const std::optional<std::uint64_t> lod = get64(*table + kSleepLodComponent); lod && *lod != 0) {
            if (const std::optional<std::uint32_t> flags = get32(*lod + kSleepLodFlags)) {
                s.lod_flags = static_cast<std::uint16_t>(*flags & 0xffffu);
            }
        }
    }
    const std::optional<std::uint64_t> placement = get64(actor + 0x3d8);  // (coop_boss_orders.h kActorPlacement)
    if (placement && *placement != 0) {
        s.placement_flags = get32(*placement + kPlacementSleepFlags);
        if (const std::optional<std::uint64_t> group = get64(*placement + kPlacementGroupObject)) {
            s.group_object = *group != 0;
        }
    }
    return s;
}

// design-boss-softlocks-0144 P3: the seated knuckle's 'Sit' (and its LOD names).
constexpr bool ThroneSits(std::string_view animation) {
    return animation == "Sit" || animation == "Sit_LOD" || animation == "Sit_ModelOnlyLOD";
}

// Boss turns (Session::next_turn): LICHII_COOP_BOSS_TURNS's text; on unless "0".
constexpr bool TurnsSwitch(std::string_view value) { return value != "0"; }
// design-boss-owner-model-0144 P1c (fallback key boss_takeover_watch): LICHII_COOP_BOSS_TAKEOVER_WATCH's text; on
// unless "0" or "off" (the take-over stuck watch here, the old owner's last place in CoopObjects).
constexpr bool TakeoverWatchSwitch(std::string_view value) {
    return value != "0" && value != "off" && value != "OFF" && value != "Off";
}
// design-150-darklink-mirror-0141: LICHII_COOP_DARKLINK_MIRROR's text; on unless "0" (Table::SetMirror).
constexpr bool MirrorSwitch(std::string_view value) { return CoopBossMirror::MirrorSwitch(value); }

// What a copy that becomes ours does (Table::Publish), condition (1) of the boss turns: a hand-over between moves
// must let the new owner's own brain go on from where the copy stands, not start the phase or the move over.
enum class MadeOurs : std::uint8_t {
    resume,        // its own AI goes on: nothing asked again (a turn between moves)
    restart_move,  // its move starts over as ours (row 178: made ours mid-move)
    rechoose,      // its brain verb is set again (row 149: its AI never ran its body as a copy)
    roll_on,       // row 361: made ours mid-roll: its roll goes on to its old owner's target place (carried)
};
// design-boss-takeover-stuck-0153 P0: what its last take-over did, for the 'take-over stuck' line only (nothing is
// decided from it). none: no plan ran (its death, a mirror); hit: after our own hit, its own asks made late; event: made
// ours inside our own event or its after-time.
enum class TakeoverPlan : std::uint8_t { none, hit, resume, restart, rechoose, roll_on, stun, event };
constexpr const char* TakeoverPlanName(TakeoverPlan plan) {
    switch (plan) {
    case TakeoverPlan::hit: return "hit";
    case TakeoverPlan::resume: return "resume";
    case TakeoverPlan::restart: return "restart";
    case TakeoverPlan::rechoose: return "rechoose";
    case TakeoverPlan::roll_on: return "roll_on";
    case TakeoverPlan::stun: return "stun";
    case TakeoverPlan::event: return "event";
    case TakeoverPlan::none: break;
    }
    return "none";
}
// `turns`: the switch; `attacking`: the move its body runs is an attack in our game (nothing: not read);
// `put_action`: the owner's move was put into it; `own_ask_same`: its own AI asked that same move itself (slot and
// verb: its own brain is in the move its body runs; row 361: its LAST ask in that slot, Entry::own_last_verb, not any
// move it ever asked); `own_node`: its own AI named a node for it.
// Row 325: only an ATTACK starts over (row 178: Phantom Ganon's rush, else lost). A move that is no attack (a walk, a
// turn, the tail of a reaction) is the AI's own placing between attacks: started over from where the copy stands it
// leaves the boss's own cycle (King Dodongo's turn after a roll, started over, rolled him on in his old facing to the
// far wall; his walk, started over, ended at once; his next roll, aimed at Link from there, went into the lava pit,
// where no roll ever ends). Its own AI chooses again from what its body does instead (row 149), unless it asked that
// same move itself (then it goes on).
// Twinrova hand-over (tw-handover-3, NEXT49 A 9588): `own_ask_other` (Twinrova only, HoldsOwnStarts): its own AI's
// last ask in that slot as a copy, or its own start held now, named another move (it had left the owner's move). Started over, the owner's move ran one frame here and went to
// every copy, then our own AI's next ask took the boss on: the copies played an attack the owner never made (no
// shot). Its own AI goes on instead (resume): its next ask is the move it is in.
// Row 287 (painting ride): `in_ride` (RideStartsInOwnGame): made ours in his ride's own steps, it never goes on: its
// AI chooses again, so the ride starts in our own game.
// Row 361 (`in_roll`, RollsOnToItsWall): made ours mid-roll (the owner's move put in, his body in it), it never
// chooses again nor starts over: a roll chosen or begun anew from mid-arena aims from there (at its own Link, or at
// the corner after the one the leg was heading for) and can cross the lava pit, where no wall ends it. Its roll goes
// on instead, to the place its old owner's roll was heading for (CoopBrainState: put into our Target slot in the
// frame of the hand-over, before this table's caller); the next leg goes on from the carried corner.
// fix-king-dodongo-roll-hits-0152 (`roll_done`, RollIsDone): in the turn after that roll its next corner is chosen and
// carried: gone on, our own module would choose a second one. Its AI chooses again: he stands at a wall, and his next
// roll goes to the carried corner.
// fix-kd-down-stall-0144 (`in_stun`: its body in its old owner's stun, anim::IsStun, not one of our own game: the
// callers' own-time check comes first): a boss's stun is its old owner's own AI's interrupt (King Dodongo's bomb:
// DungeonBossDodongo.action.interruptweakpointhit.module, whose chance time counter ends his 'Down' after 180 frames,
// 130 after the first hit; DungeonBossCommonParam ChanceTimeParameters). Our AI never ran it: no chance time here (no
// hit takes life), nothing ends it, and the move it was in before (the old owner's, put in) is no move its body runs.
// Neither go on nor start that move over: its AI chooses again (rows 1114 1116 1138 1139, 'Down' 25 s at one life).
constexpr MadeOurs PlanMadeOurs(bool turns, std::optional<bool> attacking, bool put_action, bool own_ask_same,
                                bool own_node, bool own_ask_other = false, bool in_ride = false,
                                bool in_roll = false, bool in_stun = false, bool roll_done = false) {
    if (roll_done) {
        return MadeOurs::rechoose;
    }
    if (put_action && in_roll) {
        return MadeOurs::roll_on;
    }
    if (in_stun) {
        return MadeOurs::rechoose;
    }
    if (turns && attacking.has_value() && !*attacking && put_action) {
        return own_ask_same && !in_ride ? MadeOurs::resume : MadeOurs::rechoose;
    }
    if (put_action && own_ask_other) {
        return MadeOurs::resume;
    }
    return put_action && own_node ? MadeOurs::restart_move : MadeOurs::rechoose;
}

// fix-enemy-frozen-until-hit-0144 (owner rc-0144-3, Trial of Courage: "some enemies are frozen until hit"): a plain
// enemy's copy whose own brain asked another phase than its owner's (its wake for our Link: the ask that claims it,
// Sync::NoteOwnBrainWant) had that ask skipped and answered as taken, so its brain counts itself in that phase while
// its body holds the owner's. Made ours "between moves" (resume), its AI went on from a phase its body never entered
// and asked nothing more: an Iron Knuckle kept 'Sit', a Moblin 'Wait', until a hit's reaction chose anew. Such a
// take-over is a re-choice (the row 149 call: its brain verb set again), never a resume. A boss is never judged here.
constexpr bool PlainBrainElsewhere(bool plain, std::optional<std::int32_t> own_brain_want, std::int32_t owner_brain) {
    return plain && own_brain_want.has_value() && *own_brain_want != owner_brain;
}

// fix-pr-511-handover-r3-0152: a dungeon boss's brain waits for a target in kWaitBrainVerb and leaves it for its fight
// verb only when its perception finds a NEW target (<boss>.brain.root: Common.MinimumPerceptionSetTarget, the branch
// NewTargetFound). Out of its territory it goes back there (King Dodongo, Volvagia, Morpha, Bongo Bongo). So the old
// owner's Link leaves the room: that wait comes with the hand-over, and the new owner's boss has our Link in its slot 0
// already: no new target, 'Wait' for good, also when that verb is set again (jv-2304 B 22169-23054, A 33467-33929).
// The value here is what that module sets. If no Link is in its territory the boss's own brain goes back to its wait.
// None: Gohma and Barinade (their brains have no such wait), Meg (her own rules: kMegFightVerb), Iron Knuckle, Dark Link.
// fix-flare-lizalfos-takeover-wait-0152: the mid-bosses with that wait too. Lizalfos, Dead Hand and the Gerudo thieves:
// Bokoblin.brain.wait.module, its verb 'BrainVerb' (the Lizalfos' 56: a sequence that ends in 12 or, for the half whose
// partner fights, 20), in 1 and in 18, where one stands that did not get home. Flare Dancer: 1 is only his wait before the
// fight; the search there asks 12 once (its one-shot setter), so a copy whose ask was skipped never asks it again.
inline constexpr std::int32_t kWaitBrainVerb = 1;
// The mid-bosses the objects walk takes for bosses: no boss room tells whether their fight has begun (SetNotBegun).
constexpr bool IsMidBoss(std::string_view name) {
    return name.starts_with("Enemy_MiddleBoss_") || name == "Enemy_DeadHand";
}
constexpr std::optional<std::int32_t> FightBrainOf(std::string_view name) {
    if (name == "Enemy_DungeonBoss_Ganondorf") {
        return 14;
    }
    if (name == "Enemy_MiddleBoss_Lizalfos") {
        return 56;
    }
    if (name == "Enemy_MiddleBoss_FlareDancer" || name == "Enemy_DeadHand" ||
        name.starts_with("Enemy_MiddleBoss_GerudoThief") || name == "Enemy_DungeonBoss_Dodongo" || name == "Enemy_DungeonBoss_PhantomGanon" ||
        name == "Enemy_DungeonBoss_Volvagia" || name == "Enemy_DungeonBoss_Morpha" ||
        name.starts_with("Enemy_DungeonBoss_BongoBongo") || name == "Enemy_DungeonBoss_Kotake" ||
        name == "Enemy_DungeonBoss_Koume" || name == "Enemy_DungeonBoss_Twinrova" ||
        name == "Enemy_DungeonBoss_Ganon" || name == "Enemy_DungeonBoss_Ganon_SecondHalfBattle" ||
        name == "Enemy_MiddleBoss_BigOcto") {
        return 12;
    }
    return std::nullopt;
}
// A brain verb of a fight that runs (12, and 14: Ganondorf's, Phantom Ganon's ball half).
constexpr bool IsFightBrain(std::int32_t verb) { return verb == 12 || verb == 14; }

// fix-scrub-brother-stays-down-0152 (Deku Tree: the last Scrub Brother stayed dug in as long as a player stood in the
// fight). An enemy's wait phase (brain verb 1) goes to its fight (12) only when its target search finds a NEW target
// (Common.MinimumPerceptionSetTarget, NewTargetFound), and only entering the wait phase clears its targets. A copy
// whose own brain had found our Link had that ask skipped, but kept the target. Made ours, setting the wait phase again
// (row 149's call: for the verb it is in, main+0x6733b0 only marks its move to start over) enters nothing, so our Link
// was never new: it waited until another player came. The brothers' manager then gave the turn to one that was not in
// the fight, never got an answer, and the one that was stayed down. Such a copy's skipped wake is made when it becomes
// ours. If our Link is no longer in the fight, its own fight phase goes back to waiting (and clears its targets).
inline constexpr std::int32_t kBrainWait = 1;
inline constexpr std::int32_t kBrainLandBattle = 12;
// fix-stalfos-stops-for-good-0152: 18, where an enemy waits when it need not or cannot walk home (Bokoblin.brain.
// returntohomeposition.module [0]: no way home found), is the same wait module (EnemyBase.brain.root, Stalfos.brain.root:
// 1 and 18 are one child), with the same way out. A Stalfos in it was handed over three times with no wake.
inline constexpr std::int32_t kBrainWander = 18;
constexpr bool IsWaitBrain(std::int32_t verb) { return verb == kBrainWait || verb == kBrainWander; }
// fix-flare-lizalfos-takeover-wait-0152: a boss in the wait only a new target ends (FightBrainOf).
constexpr bool WaitsForTarget(std::string_view name, std::int32_t brain) {
    return FightBrainOf(name).has_value() && (brain == kWaitBrainVerb || (brain == kBrainWander && IsMidBoss(name)));
}
// A mid-boss's other two fight phases: 20 (a Lizalfos whose partner fights, the Flare Dancer on foot) and 44 (its target
// cannot be reached: EnemyCommon.checkchangebraintoinaccessibletotarget).
inline constexpr std::int32_t kBrainStandby = 20;
inline constexpr std::int32_t kBrainInaccessible = 44;
// Its fight runs, or its own search just asked it.
constexpr bool IsBegunBrain(std::string_view name, std::int32_t verb) {
    return IsFightBrain(verb) || (verb != 0 && FightBrainOf(name) == verb) || (IsMidBoss(name) && verb == kBrainStandby);
}
// Kinds whose 18 is where they rest, not a standstill (their brain.root: the fight's LostSightOfEnemyBrainVerb is 18, or
// 18 is their own wander or guard phase). They go there from the fight without the walk home (16) that clears the
// targets, and a Poe keeps a player outside its territory in slot 0 there: OldTargetWatch would wake them on and on.
constexpr bool RestsInWander(std::string_view name) {
    return name.starts_with("Enemy_Poe") || name.starts_with("Enemy_Keese") || name.starts_with("Enemy_Floormaster") ||
           name.starts_with("Enemy_Stinger") || name.starts_with("Enemy_TorchSlug") || name.starts_with("Enemy_Biri") ||
           name.starts_with("Enemy_Guay_Flock") || name.starts_with("Enemy_Dodongo") || name == "Enemy_Moblin";
}
constexpr bool IsSkippedWake(bool plain, std::int32_t own_ask, std::int32_t owner_brain) {
    return plain && own_ask == kBrainLandBattle && IsWaitBrain(owner_brain);
}
// The same standstill in the game that ran the enemy all along (a Link moved out of a closed room in the fight, as a
// Teleport to a friend in the same map does): after its fight it waits in 18 while its Target slot 0 still names a
// player, who is then never new to its search. Seen so for this many frames on end: its fight verb is set, and its
// own fight goes on with that player, or leaves them and walks home. Again after kOldTargetAgainSteps at the soonest.
inline constexpr std::uint64_t kOldTargetSteps = 180;
inline constexpr std::uint64_t kOldTargetAgainSteps = 1200;
// Still in that wait after this many frames with no such target: said once per wait (what slot 0 holds).
inline constexpr std::uint64_t kLongWanderSteps = 600;

// Row 287 (painting ride, run-probe-8bf5f256): Phantom Ganon's ride after a ride-jump is his Disappear (verb 96, AS
// 'RideJumpAttack_End': PhantomGanon.action.disappear.module, whose OneShotPhantomGanonRequestSendDisappearNotification
// tells his own game's paintings he rode in) and then 'Run' in the painting (PhantomGanon.action.run.module: it ends
// only on his horse's message, SelectorRiderIsReceivedMessageFromRidable). The owner's put-in of the Disappear runs it
// in the owner's game only. Made ours there with nothing else differing, his own AI went on in 'Run' with no
// Disappear of its own: no message, 'Run' for 4+ min (game-out-A.txt:7486-7492, the stall check 3 of 3 gave up). The
// other game, made ours the same way, went on only because a blackboard value differed (row 149 re-choice:
// game-out-B.txt:6450-6476, its own 96 for 29 frames, then 'Run' ended after 261 at :6631). True: its AI must choose
// again, never go on.
// Row 361: a boss whose roll rolls straight to the place its own game set and ends at a wall (King Dodongo).
constexpr bool RollsOnToItsWall(std::string_view name, std::string_view animation) {
    return name == "Enemy_DungeonBoss_Dodongo" && coop::protocol::anim::IsRoll(animation);
}
// fix-king-dodongo-roll-hits-0152 (owner rc-0152-4: he rolled in the middle of the arena for good): such a roll is over
// for its old owner. His spinattack module is a sequence: the legs and 'Rolling_End', then the next corner's choice
// ([96]/[87]: the way round, CurrentTargetCornerNum, Target slot 1), then 'Rolling_End_Turn'. A game made his owner in
// that turn has the NEXT roll's corner carried in already, but its own module, behind (it played 'Rolling_End' again),
// chooses once more: he stands at one corner with the number of the one across, and his next roll goes over the lava
// pit, where no wall ends it. `shown`: what our game plays; `owner_shown`: his old owner's newest animation (ahead of
// what we show by the copy's delay; "": not known): in the turn, or in no roll any more, the choice is made too.
constexpr bool RollIsDone(std::string_view name, std::string_view shown, std::string_view owner_shown) {
    constexpr std::string_view turn = "Rolling_End_Turn";
    return RollsOnToItsWall(name, shown) &&
           (shown.starts_with(turn) || owner_shown.starts_with(turn) ||
            (!owner_shown.empty() && !coop::protocol::anim::IsRoll(owner_shown)));
}
// ... and a boss's guards are to be put at rest when it is made ours playing `shown` (Table::TakeBoardPuts): every actor
// of CoopBrainState::kGuards (fix-boss-guards-follow-owner-0152), King Dodongo not in his inhale.
constexpr bool GuardCloses(std::string_view name, std::string_view shown) {
    if (name == "Enemy_DungeonBoss_Dodongo") {
        return !shown.starts_with("Inhale");
    }
    return name == "Enemy_DungeonBoss_BongoBongo" || name == "Enemy_DungeonBoss_BongoBongo_LeftHand" ||
           name == "Enemy_DungeonBoss_BongoBongo_RightHand" || name == "Enemy_MiddleBoss_BigOcto";
}
// ... but not a hand of Bongo Bongo's whose own AI goes on in the move its body runs (MadeOurs::resume): that move wrote
// its guards once at its start (hidden while he lies down) and puts them back itself at its end.
constexpr bool GuardKeptByMove(std::string_view name, bool goes_on) {
    return goes_on && name.starts_with("Enemy_DungeonBoss_BongoBongo_");
}
// ... the stun whose chance time leaves it open: King Dodongo's bomb, from the eating to the end of his 'Down'; Bongo
// Bongo's 'Down', and 'Damage', which a hit in it plays.
constexpr bool GuardStunned(std::string_view name, std::string_view shown) {
    return shown.starts_with("BombEat") || coop::protocol::anim::IsStun(shown) ||
           (name == "Enemy_DungeonBoss_BongoBongo" && shown == "Damage");
}

// fix-phantom-ride-handover-0152: 'Run' in one place is his normal wait for the next painting (coop_painting_ride.h):
// judged as stuck only after kRideStillSteps, past that watch's own help.
constexpr bool WaitsForPainting(std::string_view name, std::string_view animation) {
    return name == "Enemy_DungeonBoss_PhantomGanon" && animation == "Run";
}

// ... and by the move he is in, whatever it plays: into a painting (96), in it (40: 'Run', at times 'Wait'), out of it
// (4). Not in his ball half (brain 14), where verb 40 is no ride; verb 103 plays 'Wait' too and is none.
constexpr bool RidesByMove(std::string_view name, std::optional<std::int32_t> brain, std::optional<std::int32_t> verb) {
    return name == "Enemy_DungeonBoss_PhantomGanon" && brain != 14 && (verb == 96 || verb == 40 || verb == 4);
}

constexpr bool RideStartsInOwnGame(std::string_view name, std::string_view animation) {
    return name == "Enemy_DungeonBoss_PhantomGanon" && (animation == "RideJumpAttack_End" || animation == "Run");
}

struct Counts {
    std::uint64_t owner_brain = 0;    // the owner's brain verb changes kept
    std::uint64_t owner_action = 0;   // the owner's action requests kept
    std::uint64_t plug_actions = 0;   // of those, named through a plug (places not sent)
    std::uint64_t copy_skipped = 0;   // a copy's own changes not run
    std::uint64_t copy_own_move = 0;  // row 222: a copy's own asks of the owner's move run in the game (OnActionVerb)
    std::uint64_t own_move_renamed = 0;  // row 222: ... with its plug set to the owner's variation
    std::uint64_t owner_move_left = 0;   // row 222: the owner's repeats of a move the copy's own asks run, left out
    std::uint64_t part_holds = 0;  // fix-discord-u16-b1: a copy's owner changes held while a part of it died here
    std::uint64_t part_hold_own = 0;      // fix-discord-u16-b1-3: ... ended because its own game went on
    std::uint64_t part_held_already = 0;  // fix-discord-u16-b1-3: a held brain verb its own game took (or passed) meanwhile, left out
    std::uint64_t brain_applied = 0;  // owner's brain verbs put into a copy
    std::uint64_t brain_came = 0;     // owner's brain verbs a copy took from its queue (a change, or a resync's state);
                                      // one queued and then replaced by a resync is not counted
    std::uint64_t brain_already = 0;  // of those, a resync's brain verb the copy was in already (no call made)
    std::uint64_t action_applied = 0; // owner's actions put into a copy
    std::uint64_t action_waiting = 0; // owner's actions waiting for the copy's own node (within kNoNodeGraceSteps)
    std::uint64_t action_no_node = 0; // owner's actions asked with node 0 (its own AI named none; the game's node-less ask)
    std::uint64_t resyncs = 0;        // a copy started again from the owner's state now
    std::uint64_t drift_fixes = 0;    // a copy's brain verb put back after it differed for long
    std::uint64_t minions_stopped = 0; // a copy boss's own minion not made (the owner's comes)
    std::uint64_t copy_own_run = 0;   // a copy's own change run (our event, its death)
    // fix-enemy-group-glitch-0144: entries an event in our game left running (its gate refused their pause): no own
    // time for a copy, an owner's changes still sent. Once per entry and event.
    std::uint64_t event_left_running = 0;
    // design-150-darklink-mirror-0141: a mirror copy's (Dark Link's) own brain and action changes run (it mirrors
    // our Link), the owner's states it dropped, our hits on it that took life (sent whole to the owner), and its
    // owner changes (the reasons are on the server's line).
    std::uint64_t mirror_own_steps = 0;
    std::uint64_t mirror_states_dropped = 0;
    std::uint64_t mirror_hits_sent = 0;
    std::uint64_t mirror_owner_changes = 0;
    std::uint64_t copy_own_late = 0;  // a copy's own skipped change made late (an event; made ours after our hit)
    std::uint64_t copy_life_held = 0; // a copy's own Life step that would have killed it, held at 1
    std::uint64_t copy_killed = 0;    // a copy let die by its Life step after its owner's died
    std::uint64_t copy_finished = 0;  // a dying copy's Life step that its own rules left alive, ended (#105)
    std::uint64_t copy_shot_hits = 0; // our own shot's end at a copy (NoteOwnShotEnd): its step kept (NoteOwnHit)
    std::uint64_t copy_own_returns = 0;  // a copy that ran its own AI for the shot our Link sent back (NoteOurReturn)
    std::uint64_t copy_own_stuns = 0; // a copy's own stun begun in our game (row 169): its step kept, no own time
    std::uint64_t made_ours_late = 0; // made ours soon after our hit: the asks its AI made since, made late (phase 6)
    // P7: hits of ours that opened a window, copies' own reactions run in one, owners' reactions to them left out, and
    // windows another player's hit ended.
    std::uint64_t hit_windows = 0;
    std::uint64_t hit_reactions = 0;
    std::uint64_t hit_answers_left = 0;
    std::uint64_t hit_windows_yielded = 0;
    std::uint64_t copy_hits_to_owner = 0; // our own hit on a copy that took life: the owner reacts (NoteOwnDamage)
    std::uint64_t plain_wants = 0;    // a plain enemy copy's own brain asked another brain verb than its owner's
    std::uint64_t plain_deaths = 0;   // a plain enemy copy whose death began here: its own runs
    std::uint64_t body_deaths = 0;    // a boss body copy dead here before its outro (Boss::own_death): its own runs
    std::uint64_t owner_stalls = 0;   // row 149: our boss held one move kStallSteps with no life change: re-chosen
    std::uint64_t rides_cleared = 0;  // Morpha made ours: her stale ride records cleared (coop_morpha_ride.h)
    std::uint64_t rides_kept = 0;     // the same, her old owner's ride goes on here
    std::uint64_t rides_stuck = 0;    // our Morpha waited kRideWaitMs for a ride that cannot start: re-chosen
    std::uint64_t owner_rechosen = 0; // its brain verb set again by our caller (a stall, or a copy just made ours)
    std::uint64_t owner_restarted = 0; // row 178: a copy made ours mid-move: that move started over as ours
    // fix-phantom-return-stall-0152: KnockDown's ask: its AI's asks answered busy for it, taken by the game, given up.
    std::uint64_t knock_asks_held = 0;
    // fix-phantom-guest-invisible-0152: a copy's Appear asked on to its show, shown by ours in the ball half, given up.
    std::uint64_t shows_owners = 0;
    std::uint64_t shows_ours = 0;
    std::uint64_t shows_lost = 0;
    // fix-boss-hits-one-player-0153: a copy's stuns asked on as the owner's (StunOpenMs), and those asks the game took.
    std::uint64_t stuns_run_on = 0;
    std::uint64_t stun_asks = 0;
    // fix-phantom-ganon-paintings-0153: a copy's Disappears asked on to his hide (HidesLate).
    std::uint64_t hides_run_on = 0;
    std::uint64_t knock_taken = 0;
    std::uint64_t knock_lost = 0;
    // fix-phantom-return-fall-r2-0152: KnockDown's asks the game answered busy that wait for the next frame.
    std::uint64_t knock_busy_waits = 0;
    std::uint64_t session_end_copies = 0; // boss-3p G1: copies left with a re-choice or restart at a session's end
    std::uint64_t owner_fell = 0;      // row 178: our boss fell far below its fight start (the fall guard)
    std::uint64_t moves_kept = 0;     // a resync's action the copy already runs (put in, none of its own since): not asked
    // Row 190: of our action requests (action_applied, copy_own_late, owner_restarted), the ones the game answered
    // with kActionSlotBusy (the slot had taken a request that frame) or another refusal. Counted and said. A refusal
    // is not asked again (the owner's game sends every request it makes, also one its own game answered so), and a
    // busy slot after one of our own moves taken this frame neither (the owner's second ask of a frame: its own game
    // answered it the same). Row 211 (shot-reflect-211-4): a busy slot with none of ours taken was the copy's own
    // request of that frame (a hand-over's first frame: its own AI asked before the owner's verbs came and skip it),
    // so the owner's move is asked again next frame (action_busy_again), at most kBusyAsks times.
    std::uint64_t action_slot_busy = 0;
    std::uint64_t action_busy_again = 0;
    // fix-enemy-move-not-taken-0141: a busy answer whose slot the copy's own AI took this frame by asking this same
    // move on (the game runs it: taken, not said, not asked again); and its own repeats of the put move held one frame
    // so the owner's next move for that slot, answered busy by such a repeat, goes in (OnActionVerb, OwnerMoveWaits).
    std::uint64_t action_busy_own_runs = 0;
    std::uint64_t own_repeats_held = 0;
    // ganondorf-hang-0153: our own boss's asks of a hit reaction that would never end, swapped or left out
    // (JudgeReaction; every ask counts, repeats too).
    std::uint64_t endless_reactions = 0;
    // fix-enemy-move-heal-giveup-0141: a busy answer for put_action in its state now (no new start) where the game's
    // own record says the copy's slot already runs that verb (ActionVerbAt, BSA +0x54): not said, not retried, left to
    // the heal, which reads the slot after the game's update (the request that filled the slot may be another move).
    std::uint64_t action_busy_slot_runs = 0;
    // fix-enemy-late-move-busy-0141: a copy's own move made late (copy_own_late) answered busy because its AI's ask of
    // that frame took the slot (Entry::game_asks): the same move (the game runs it: taken, not said), or another,
    // newer one (the late one stale: dropped, not said).
    std::uint64_t late_busy_own_runs = 0;
    std::uint64_t late_busy_stale = 0;
    // fix-enemy-late-move-busy-residual-0142: a late move answered busy because a request of OURS took its slot this
    // frame (several calls go out a frame and the round may serve the same enemy again: Entry::ours_took): an earlier
    // late move of the same verb runs it (late_busy_own_runs), the owner's move put in / started over / its rechosen
    // brain verb's ask is newer (late_busy_stale); another late move, or a holder we never saw, asks it again next
    // frame (late_busy_again), at most kBusyAsks times, then it is said and dropped as before.
    std::uint64_t late_busy_again = 0;
    // fix-enemy-late-move-busy-r2-0152: late moves that waited for their slot (LateHeld), each counted once.
    std::uint64_t late_held = 0;
    std::uint64_t action_refused = 0;
    // Row 222 part 2: the owner's action requests whose variation we keep to send (plain or a plug name); a copy's
    // put-ins named by the owner's variation (plain: no plug; a name: our pooled string), by its own AI's as before
    // (an older owner, or a name not read), or not named for want of room in the name pool (asked as before).
    std::uint64_t owner_variants = 0;
    std::uint64_t variant_plain = 0;
    std::uint64_t variant_named = 0;
    std::uint64_t variant_unknown = 0;
    std::uint64_t variant_pool_full = 0;
    // Row 222 (review-01112-h): owner's moves put in through another node than the move's own (that node chose another
    // variation of it), and those with no node left that did not (the move's own then: the bug still possible).
    std::uint64_t variant_node_moved = 0;
    std::uint64_t variant_node_conflict = 0;
    // Twinrova hand-over (tw-handover-3): a copy's own starts of a move other than the owner's, answered busy (held);
    // its AI's asks of a held start again (the probe: does it ask again after a busy answer?); holds that reached
    // kOwnStartHoldSteps and were answered taken after all; holds ended by the owner's move reaching the held one.
    std::uint64_t own_starts_held = 0;
    std::uint64_t own_start_reasks = 0;
    std::uint64_t own_start_holds_capped = 0;
    std::uint64_t own_start_holds_met = 0;
    // Made ours mid-move whose own AI's last ask as a copy was another move: its AI goes on (PlanMadeOurs).
    std::uint64_t made_ours_own_other = 0;
    // Row 361: made ours mid-roll: its roll went on to its old owner's target place (PlanMadeOurs roll_on).
    std::uint64_t made_ours_mid_roll = 0;
    std::uint64_t given_hits_answered = 0;  // fix-brothers-guest-hit-lost-0152: a given hit's answer made in a fight
    // fix-enemy-frozen-until-hit-0144: a plain enemy made ours between moves whose own brain had asked another phase
    // than its owner's as a copy (skipped, PlainBrainElsewhere): its AI chose again instead of going on.
    std::uint64_t made_ours_brain_elsewhere = 0;
    // fix-pr-511-handover-r3-0152: made ours in the wait its old owner's brain went to when its Link left, and the fight
    // verbs set instead of that wait (LostFight).
    std::uint64_t made_ours_lost_fight = 0;
    std::uint64_t fight_put_back = 0;
    std::uint64_t old_target_wakes = 0;  // fix-stalfos-stops-for-good-0152: ours, woken from a wait with an old target
    std::uint64_t made_ours_wakes = 0;  // fix-scrub-brother-stays-down-0152: a copy's skipped wake made as ours
    std::uint64_t takeover_stuck = 0;  // design-boss-owner-model-0144 P1c: stuck soon after its take-over: re-chosen
    // fix-twinrova-hostquit-koume-hangs-0144 F1: a sister's after-attack verb put in before her re-choice (each put);
    // F2: her copied move still held at the cap, ended by her Fly move's own start play (each hand-out).
    std::uint64_t after_attack_puts = 0;
    std::uint64_t takeover_start_plays = 0;
    std::uint64_t refused_plays_given = 0;  // a resumed boss's own refused play handed out (NoteRefusedPlay)
    std::uint64_t idle_stuck = 0;      // design-boss-owner-model-0144 P1c: still kIdleStillSteps with no hit: re-chosen
    std::uint64_t throne_stood = 0;    // design-boss-softlocks-0144 P3: a knuckle of ours seated past its partner's death: stood up
    std::uint64_t made_ours_roll_done = 0;  // fix-king-dodongo-roll-hits-0152: made ours in the turn after a roll
    std::uint64_t made_ours_mid_stun = 0;  // fix-kd-down-stall-0144: made ours in its old owner's stun: re-chosen
    // ... and of those, chosen again at the roll's end (its own AI's last ask was another move).
    std::uint64_t mid_roll_rechosen = 0;
    // B3 (design-b3-skulltula): our AI's asks of the move it is in (a repeat, IsRepeat): not recorded, not sent; an
    // owner's repeat a copy left out (an older owner still sends them); the owner's move asked again on a copy after
    // it was not taken and no change came (the heal), and copies whose heal gave up after kHealTries; early asks.
    std::uint64_t owner_repeats = 0;
    std::uint64_t owner_repeat_left = 0;
    std::uint64_t heal_asks = 0;
    std::uint64_t heal_given_up = 0;
    std::uint64_t heal_own_runs = 0;  // fix-enemy-move-not-taken-0141: no heal: its own AI asks the move on (it runs)
    std::uint64_t heal_slot_runs = 0;  // fix-enemy-move-heal-giveup-0141: no heal: its slot runs the verb (ActionVerbAt)
    // fix-enemy-move-heal-residual-0142: heals that waited for the move holding the slot (HealHeld), and holds that
    // ended with the slot's verb changing (the owner's move asked at once).
    std::uint64_t heal_held = 0;
    std::uint64_t heal_hold_ended = 0;
    // fix-enemy-move-same-verb-0143: holds where its slot runs the owner's very verb under a named variation (SlotRuns
    // cannot tell the variation: the run is its own or an earlier one, not the owner's put, which was answered busy).
    std::uint64_t heal_held_same_verb = 0;
    // fix-enemy-heal-hold-verb40-0144: holds past kHealHoldSteps whose slot still took a request before the copy's
    // last update (its game has not updated it since: the heal waits for the update, no give-up).
    std::uint64_t heal_update_held = 0;
    // build-enemy-copy-asleep-0145: owner's changes a copy asleep in our game was not asked (dropped: it takes the
    // owner's state now when it wakes), and those wakes (one resync each).
    std::uint64_t asleep_skips = 0;
    std::uint64_t wake_resyncs = 0;
    // fix-enemy-verb233-cause-0153: the game's far-distance move (addr::kVerbModelOnlyLod) asked by our game for an
    // enemy of ours (not sent) and for a copy (it runs), an owner's (an older version sends it) not put in, and the
    // owner's move asked again on a copy whose slot ran it.
    std::uint64_t lod_asks_ours = 0;
    std::uint64_t lod_asks_copy = 0;
    std::uint64_t lod_moves_dropped = 0;
    std::uint64_t wake_lod_asks = 0;
    std::uint64_t early_asks_learnt = 0;
    // enemy-sync phase 2 (held from the first frame): our bosses and enemies whose state now (the brain verb its
    // BSA is in) went out before any change of theirs was kept; copies first held from such a state.
    std::uint64_t owner_state_now = 0;
    std::uint64_t held_first = 0;
    // Rows 523/524 (design-fix-523): a held copy's own brain start run (its BSA in verb 0: the root's Enter set);
    // a copy left in verb 0 put to the owner's verb after kZeroSteps; an owner's seq that went back, taken as a
    // first state after kSeqBackStates lower states in a row.
    std::uint64_t copy_own_start = 0;
    std::uint64_t zero_fixes = 0;
    std::uint64_t brain_refused = 0;  // rca-brain-root-null-c9a58-0144: a set of ours with no node (addr::BrainVerbSettable)
    std::uint64_t seq_restarts = 0;
};

// P7: our hits on a copy (Entry::hit_window). Out here, not in Entry: clang finds an optional of a struct nested in
// Table not default constructible (its member initializers are read at the end of Table).
struct CopyHitWindow {
    std::vector<std::uint64_t> hits{};  // when each was seen, the server's clock
    std::uint64_t until = 0;
    std::size_t starts = 0;    // reactions its AI started since
    std::size_t answers = 0;   // of its owner's, left out
    std::int32_t verb = 0;     // the reaction that runs
    std::uint64_t asked = 0;   // its AI's last ask of it
    bool shows = false;        // it runs, the owner's motion waits
    bool matched = false;      // its owner is in it too
    bool yielded = false;      // another player's hit: the owner's reactions are shown again
    // Our reactions its owner has not answered yet (never more than hits).
    std::size_t Owed() const {
        const std::size_t ours = starts < hits.size() ? starts : hits.size();
        return ours > answers ? ours - answers : 0;
    }
};

class Table {
public:
    // Row 222: the frames a copy's own ask of the owner's move keeps the owner's repeats of that move out.
    static constexpr std::uint64_t kOwnMoveSteps = 30;
    // fix-enemy-late-move-busy-r2-0152: a late move waits this many steps for a slot that took a request, with no
    // sign that its game stopped updating it (a holder no wrap saw taking it every frame); then kBusyAsks, then said.
    static constexpr std::uint64_t kLateHoldSteps = 120;
    static constexpr std::uint64_t kLateHeldNotes = 8;  // the first waits said in the log (its wait and its end)
    static constexpr int kBusyAsks = 3;  // row 211: an owner's move answered busy, asked again on this many frames
    // B3 (design-b3-skulltula 3.3): a copy's put-in of the owner's move that was not taken, with no later change of
    // the owner's, is asked again every kHealSteps frames, at most kHealTries times per owner's state (wanted seq).
    static constexpr std::uint64_t kHealSteps = 30;
    static constexpr int kHealTries = 3;
    // fix-enemy-move-heal-residual-0142 (row 822): a heal answered busy while its slot runs another move and its AI
    // asks nothing there (the move holds the slot: its AI waits for it to end) is not a try spent: the heal waits for
    // that move to end (the slot's verb changes) and asks then; at most this many frames from the hold's first try.
    static constexpr std::uint64_t kHealHoldSteps = 20 * kHealSteps;
    // B3 (3.4): asks of a BSA with no entry yet (a copy's AI asks before "native boss sync on"), kept this many frames
    // for at most kMaxEarly BSAs (the oldest evicted), learnt when the entry is added as a copy. Every actor's AI asks
    // (Link, NPCs, all enemies), each its move again every frame: an ask equal to its BSA's newest only refreshes the
    // step, and kMaxEarly is room for a busy scene's askers (review-design-342 01:11).
    static constexpr std::uint64_t kEarlySteps = 30;
    static constexpr std::size_t kMaxEarly = 256;
    // design-copy-no-node-ask-0142: a copy whose own AI has named no node waits this many frames from its entry's
    // first wait (its AI may be about to ask: every boss start, B3's early asks), then asks the owner's move with
    // node 0 (addr::kNoNode), as the game's own node-less ask does. Paid once per entry.
    static constexpr std::uint64_t kNoNodeGraceSteps = 30;
    // Twinrova hand-over: the frames a copy's own start of a move other than the owner's is answered busy, at most.
    static constexpr std::uint64_t kOwnStartHoldSteps = 60;
    // Frames without another ask after which a hold is over (its AI left that start; a later one is a new hold).
    static constexpr std::uint64_t kOwnStartLapseSteps = 2 * kOwnStartHoldSteps;
    // Switches (LICHII_COOP_BOSS_NATIVE, LICHII_COOP_BOSS_ACTIONS): off -> no
    // skip, no apply, nothing kept (the old gohma-sync path alone).
    // build-enemy-copy-awake-p2-0145: how the present-not-updated line reads an actor's request tree (the walk gives
    // CoopFormAnchor::RequestList; none: the line has no requests part). Read only when the line is said.
    using RequestsReader = std::string (*)(CoopPuppet::Guest& guest, std::uint64_t actor);
    void SetRequestsReader(RequestsReader reader) { requests_reader_ = reader; }
    void SetOn(bool brain, bool actions);
    // Boss turns (LICHII_COOP_BOSS_TURNS, TurnsSwitch): a copy made ours between moves resumes (PlanMadeOurs), and
    // every boss fights the Player only (PlayerOnlyBoss names any boss of ours or a copy: every puppet unseen while
    // one is here; replayed hits name our Link): each player gets the boss in their own game by its turns. Off: only
    // FightsPlayerOnly's two (Phantom Ganon, Ganondorf), as before.
    void SetTurns(bool on);
    // The clock (ms, steady) of MorphaRide's wait; a test gives its own.
    void SetClock(std::function<std::uint64_t()> now_ms);
    bool TurnsOn() const;
    // design-boss-owner-model-0144 P1c (LICHII_COOP_BOSS_TAKEOVER_WATCH, TakeoverWatchSwitch): our boss that holds one
    // animation, does not move and takes no hit for kTakeoverStillSteps within kTakeoverWatchSteps of its take-over,
    // or kIdleStillSteps at any time, chooses again from its root brain verb (StillWatch). Off: only row 149's check.
    void SetTakeoverWatch(bool on);
    bool TakeoverWatchOn() const;
    // enemy-sync phase 2, held from the first frame (always on; tests turn it off to pin the old order): our boss
    // or brain-path enemy sends its state now (the brain verb its own BSA is in, read each Step) from the first
    // Step our game runs it, not only after its AI's first change. Before, an owner whose enemy changed nothing
    // yet (a Deku Baba waiting, a Stalchild walking its own loop) sent no state at all, and every copy's own AI
    // ran it meanwhile (Receive never came): it stood or acted on its own on the other screen. Now every copy is
    // held (its own changes skipped, the owner's made) from the owner's first sample. Off: as before.
    void SetHeldFromFirst(bool on);
    bool HeldFromFirstOn() const;
    // design-150-darklink-mirror-0141 (on by default; LICHII_COOP_DARKLINK_MIRROR=0 turns it off): a copy of the
    // mirror boss (CoopBossMirror::MirrorsOwnLink: Dark Link) runs its own AI, body, animation and place for the
    // whole fight: OwnTime and LeavesPlace hold for it, Receive drops the owner's states (nothing put in, no
    // resync, no put-back, no hand-over re-choice), its early asks are not learnt. Its life stays held (HeldLifeStep)
    // and dies with the owner's. Off: as before (every copy plays the owner's mirror).
    void SetMirror(bool on);
    bool MirrorOn() const;
    bool Mirrors(std::string_view name) const;  // on, and the mirror boss (or a part of it)
    // design-150-darklink-mirror-0141 phase 2: our Link's unfitness for the next Publish ("" fit, "downed", "form";
    // CoopObjects each walk) and the unfit gate's switch (LICHII_COOP_DARKLINK_UNFIT_GATE, on unless "0").
    void SetOurUnfit(std::string why);
    void SetUnfitGate(bool on);
    // The mirror copies held in their own slot 0 now (our Link unfit, CoopBossMirror::UnfitWatch), by actor: the
    // objects layer hands them to the copy gate with nothing passing.
    // build-rush-end-p1-0144: a copy whose death is on is never in it (its own death plays: the boss rush's end
    // reads his Dead).
    std::vector<std::uint64_t> CopiesGatedIdle() const;
    // build-rush-end-p1-0144: the mirror boss's body (CoopBossMirror::kBoss) in our walk now, and whether its death
    // is on (Entry::death_on or dying), for the rush end (coop_rush_end.h). Any role, mirror on or off.
    struct MirrorBossNow {
        bool here = false;
        bool dead = false;
    };
    MirrorBossNow MirrorBoss() const;
    bool BrainOn() const;
    bool ActionsOn() const;

    // The Objects step, after each walk (the frame thread): the bosses now.
    // A boss gone from the walk is forgotten; one whose role changed starts
    // again from its current verb.
    void Publish(const std::vector<Boss>& bosses);
    // boss-3p G1: the session ended with our game still in its scene (we left, the server dropped, the host's game
    // crashed). Every copy is made ours as a hand-over to us would (Publish): its AI goes on, its move starts over or
    // it chooses again (row 149: its own asks were skipped and answered as taken, so its brain may wait for the end of
    // a move its body never ran). Each one that needs a call is kept (released) until Step made it, then forgotten;
    // every other entry is forgotten now. Publish({}) without it dropped them with no plan: the boss stood waiting.
    // fix-boss-takeover-edges-0145 (1): returns the lock clears to deliver now (a sister made ours mid-fight, as
    // Publish's take-over queues one, plus any still queued in this session), so the queue is empty for the next
    // session; the caller hands them to the same consumer as TakeLockClears (CoopBossSisters::DeliverLockClears).
    // A sister's re-choice waits kUnlockWaitSteps for it, as in Publish.
    std::vector<std::uint64_t> EndSession();
    // meg-wipe-0153: our game left the scene with no session: its released bosses are gone, no call is made on one
    // (Meg's second one comes kMegHomeSteps after her first).
    void DropReleased();

    // The wraps, phase 0 (any game thread). own: the call is our caller's.
    // True: skip the game's function (a copy's own change). changed: the game's w2 (the verb changed), sent with
    // the owner's action and given to the copies.
    // They wait for the table: while another thread holds it (the walk's Publish, Receive, our caller's Step),
    // they once let the game run its own, so a copy's own AI moved its body against the owner's (probe 3 f-19:
    // Twinrova's copy left the owner's fire attack 121 for its own Fly_Start 4, then the owner's next changed-0
    // put-in started 121 over from PreAttack, again and again: no shot), and an owner's change went unsent. No
    // holder calls the game (Step only returns its call, made after the lock is let go; the others read and
    // write memory), so the wait is short and never on ourselves.
    // Row 523 (design-fix-523 3.1, 3.4): `now`, the brain verb the BSA is in before this set (empty: not read). A held
    // copy in verb 0 is starting its brain (the root's Enter set, e.g. OneShotBSABrainVerbSetter main+0x673320, which
    // calls main+0x6733b0): that set runs, then the owner's state is taken again. Empty keeps the rule as before.
    bool OnBrainVerb(std::uint64_t bsa, std::int32_t verb, bool force, bool own,
                     std::optional<std::int32_t> now = std::nullopt);
    // Row 222 part 2: `plug_name`, the request's plug read as a name (VariantName; the wrap reads it for every
    // request with a plug): an owner's action keeps it as its variation (component 24), "" for a plain ask.
    // Row 222 (tw-222): a copy's own repeat (changed 0) of the move the owner's last put-in named (same slot and verb;
    // its own starts, changed 1, stay skipped: only the owner's start a move, else two shots) runs in the
    // game: the move goes on frame by frame from its own AI (its own places and kind: it aims at its own Link), as
    // the owner's does, so it reaches its shot. The owner's sparse put-ins alone left the copy's move without its
    // per-frame asks: Twinrova's copy went PreAttack -> Attack_R with no Fire/IceBullet while the other game owned
    // her. When its own plug is another variation than the owner's, `renamed` gets the request with the owner's
    // (no plug for a plain ask, or its name in our pools) for the wrap to write before the game reads it; with no
    // `renamed`, or the name not in a pool yet, it is skipped as before. The owner's repeats (changed 0) of that
    // move are then left out for kOwnMoveSteps (StepOne).
    // Twinrova hand-over (tw-handover-3): `answer`, when given, gets the game's result for a skipped request (true):
    // kActionTaken, or kActionSlotBusy for a copy's own start held (HoldsOwnStarts). NEXT49: after hand-overs the
    // copy's own AI ran its move cycle out of step with the owner's; its own asks of the owner's attack never came
    // in the owner's window, so the attack ran on the owner's sparse put-ins alone and fired nothing (5 of 5 such
    // windows). Its own start (changed 1) of a move other than the owner's current one in that slot is now answered
    // busy, for kOwnStartHoldSteps at most, so its AI waits at that start and asks it again; when the owner's move
    // reaches it the start is taken (skipped as before) and its own asks of the move run (row 222). Every hold and
    // its first asks again are said (the probe: does its AI ask again after a busy answer?).
    // `brain`: the brain verb the BSA is in now (kBsaBrainVerb, read by the wrap): the own ask is learnt in it.
    bool OnActionVerb(std::uint64_t bsa, const Request& request, bool changed, bool own,
                      std::optional<std::string> plug_name = std::nullopt, std::optional<Request>* renamed = nullptr,
                      std::uint64_t* answer = nullptr, std::optional<std::int32_t> brain = std::nullopt,
                      std::optional<Request>* replaced = nullptr);
    // (`replaced`, fix-phantom-only-flies-r4-0152: when it gets a request and false is returned, the wrap writes it
    // whole over the game's request and clears the "changed" argument before the game reads either: its AI's ask of
    // another move while his asked knock-down plays becomes that knock-down's repeat, KnockFallRepeat.)

    // Our game runs an event now (the boss glue, every frame; the player
    // reader's event flag). Copies then run their own changes; the owner keeps
    // none of its event's. Every entry is held by it (tests, the emulator's build).
    void SetEvent(bool running);
    // fix-enemy-group-glitch-0144: the same, per actor. `keeps_running(actor)`: the event run's gate refused that
    // actor's pause (CoopEventRefused: the host's World runs option), so the game runs it on through the event: a copy
    // stays on its owner's changes (no own time, no ease back after), an owner goes on sending its own. Only the
    // others are held. Before, one held actor held them all (BossEventHolds: every enemy of a big fight ran its own AI
    // in any event, another player's door too, for the event and kAfterEventSteps after it, then was eased back; and
    // every owner stopped sending, so the other screens' copies stood). A copy's own time starts kEventSettleSteps
    // into the event (a refusal the walk makes a frame late keeps it on its owner's; its skipped asks are made late).
    void SetEvent(bool running, const std::function<bool(std::uint64_t actor)>& keeps_running);
    // design-pause-run-v2 phase 3: the boss and boss-part actors the table knows now.
    std::vector<std::uint64_t> Actors() const;
    // bsc-watch (design-boss-sync-complete phase 1): each copy's brain verb as its last step read it and its owner's
    // latest (only copies with both). Read only.
    struct CopyVerb {
        std::uint64_t actor = 0;
        std::int32_t ours = 0;
        std::int32_t owner = 0;
        std::uint32_t put_backs = 0;  // its drift rule's put-backs so far (rca-lizalfos-end-died-verb-drift-0144)
    };
    std::vector<CopyVerb> CopyBrainVerbs() const;
    // The enemies of ours in a fight, not dying, no event. `taken` (A253): ours since a hand-over at most kTakenSteps
    // ago, an attack within kFoughtSteps before it or any since. Else (A261): an attack in the last kFoughtSteps.
    // CoopBoss::AimFrame gives one whose target cannot fight any more a new one (not a steered boss: Steer does).
    struct OurFight {
        std::uint64_t actor = 0;
        std::string name;
        bool taken = false;
        bool fights = false;  // (OurFights: always; `taken` or an attack lately)
    };
    std::vector<OurFight> OurFights() const;
    // Every enemy of ours, not dying, no event, in a fight or not (NEXT2-274: whose body its slot 0 names).
    std::vector<OurFight> OurEnemies() const;
    static constexpr std::uint64_t kFoughtSteps = 1800;  // 30 s
    static constexpr std::uint64_t kTakenSteps = 3600;   // 60 s: later it went home as in the game, and stays there
    // fix-phantom-owner-floor-0152: the bosses, ours or copies, whose controller body must have its contact now
    // (FloorBodyDue, as each one's last step read it).
    std::vector<std::uint64_t> FloorBodies() const;
    // Our game took a hit of its own on this copy that took no life (the Objects walk: its Life's last hit id
    // moved, not to one we replayed, and OwnHitTookLife is false; or our shot ended at it; or, `stun`, its own stun
    // plays here, row 169: Sync::TakeOwnStuns, every walk while it plays). design-enemy-sync phase 6: no own time
    // (before: its own AI ran kReactSteps and the owner's state snapped back after; a stun the same with its
    // place). Only the hit's step is kept: made ours within kHitLateSteps of the last one (the stun's DAMAGE 0 hands
    // it to us), the asks its AI made since the first are made late and no row-149 re-choice cuts them (Publish).
    // by_shot: NoteOwnShotEnd's reading (counted in Counts::copy_shot_hits); stun: Counts::copy_own_stuns.
    void NoteOwnHit(std::uint64_t actor, bool by_shot = false, bool stun = false);
    // fix-shield-nut-r3-0152: the shot this plain copy fired (a Deku Scrub's nut, an Octorok's rock) flies back to it in
    // our game, sent by our Link's shield (each walk while it flies). The copy runs its own AI from now until
    // kHitLateSteps after the hit (NoteOwnHit), by when its DAMAGE 0 has handed it to us: its reaction ('SmallHit', then
    // 'Escape') is asked once and only its own AI can go on with it. Asked of a copy it was refused; the AI, answered
    // "taken" and finding no such move in its body, was in 'Found' two frames later, before the enemy was ours, and the
    // ask made late was replaced in the same frame.
    void NoteOurReturn(std::uint64_t actor);
    // Is that time running (the copy's, or still the enemy's just made ours: its own state stays, not its old owner's)?
    bool AnswersOurReturn(std::uint64_t actor) const;
    // Our game's own hit on this copy took life (OwnHitTookLife). Row 138 (2)(7), #238: it ran the copy's own
    // brain for kReactSteps too, every hit again, so with 3 or 4 players hitting a Lizalfos or King Dodongo each
    // hitter's copy ran its own AI against its own Link for much of the fight (one 0.11.4 host log: 11,230 own
    // changes run), its jump slash went another way per game, then it snapped back to the owner's state (King
    // Dodongo twitching, frozen in his roll). Now nothing of its own runs: the owner judges the hit (its DAMAGE)
    // and its reaction comes as verbs. An own time already running (a stun of ours) is left as it is. Counted.
    void NoteOwnDamage(std::uint64_t actor);
    // design-boss-copies-0152 P7 (coop_hit_window.h): our own hit on this copy, seen by the walk at `now_us` (the
    // server's clock) with `life` left here. For `window_us` its own AI's hit reaction (InterruptSmallHit / MediumHit, slot
    // 0) runs in our game at once, and its owner's reaction to the same hit is left out (Receive's `state_us` tells
    // it from another's). Nothing else of its AI runs. No window: it is in a reaction of its owner's already, its life here is
    // 0, it runs its own time, or its reaction never ends by itself (CoopObjects::ReactionNeverEnds).
    void NoteOurHit(std::uint64_t actor, std::optional<std::int32_t> life, std::uint64_t now_us, std::uint64_t window_us);
    void SetHitWindow(bool on);  // LICHII_COOP_BOSS_HIT_WINDOW; off until the game turns it on
    // fix-brothers-guest-hit-lost-0152: a hit made in another game was given to this Scrub Brother's manager here
    // (coop_scrubs.h). The manager answers any brother, in any phase, with the blackboard bools of kGivenAnswers (its
    // message 0x77440006, main+0xb32040). Only the brother's wait phase (brain verb 1) looks at them and goes to
    // kBrainGivenAnswer (Scrub_Deku_Brothers.brain.wait.module node 3), where he is stunned or runs. His fight phase
    // (12) never does: a body that is really hit gets there by the end of its hit reaction (Enemy_Scrub_Deku_Brothers.
    // brain.root node 13). A given hit has no reaction, so in the fight nobody was stunned. Ours and not waiting, that
    // same change is made here once the answer is in (for kGivenHitSteps after the give, or after our event).
    void NoteGivenHit(std::uint64_t actor);
    static constexpr std::int32_t kBrainGivenWait = 1;
    static constexpr std::int32_t kBrainGivenAnswer = 20;
    static constexpr std::uint64_t kGivenHitSteps = 240;
    static constexpr std::array<std::string_view, 2> kGivenAnswers{"ScrubDekuBrothers_IsReceivedStunRequest",
                                                                    "ScrubDekuBrothers_IsReceivedEscapeRequest"};
    // Issue 150 (boss-stun-c): our game's own shot ended where it hit or went
    // off (coop_spawn's flights of ours: a seed, arrow, nut, bomb, bombchu, with
    // the remove's place; any thread). A weak-point hit that takes no life (a
    // seed or nut in Gohma's eye, a bomb in King Dodongo's mouth, a shot at
    // Bongo Bongo's hand) never moves the Life's last hit id, so NoteOwnHit's
    // reading never saw it, the copy's own stun was skipped as its own change
    // and only the owner's game could stun the boss. The objects walk asks
    // OwnShotNear for every boss it reads and calls NoteOwnHit on a copy the
    // end lies at. Kept kShotEndKeepSteps.
    void NoteOwnShotEnd(const coop::protocol::Vec3& at);
    // One of our shots ended within kShotNearBoss of `at` (a boss actor's
    // place, or one of its parts') in the last kShotEndKeepSteps.
    bool OwnShotNear(const coop::protocol::Vec3& at) const;
    // Test only (row 287, the `verb` step): our own boss of this name runs this action verb (slot 0), asked as a move
    // started over is (restart_action), named by the node its own AI names for it. False: none of ours, dying, or its
    // AI has asked no move yet (no node to name).
    bool TestMove(std::string_view name, std::int32_t verb);
    // fix-phantom-ganon-rally-0152: our own boss runs its weak-point knock-down (InterruptWeakPointHit), asked the same
    // way: the move the game's own returned ball gives Phantom Ganon and Ganondorf. False: as TestMove.
    bool KnockDown(std::uint64_t actor);
    // Row 178: whether this actor is a boss (never a plain enemy) on the brain path: a copy of it made ours
    // goes on through its own AI here (its move started over as ours, or its AI chooses again), so the Mover's
    // issue-157 replay of the animation its AI wanted as a copy is not played over it (a boss resumed between moves
    // gets it from the Table: NoteRefusedPlay). That replay put
    // SpearAttack_Ready over Phantom Ganon's running RushAttack: its module waits for the dive's AS hold events
    // to return up, they never came, and he fell ~3 km (Geno's log). Plain enemies keep the replay (issue 157).
    bool RunsOwnMoveWhenOurs(std::uint64_t actor) const;
    // Row 178 (perception on): whether this actor is a boss of the table (never a plain enemy), brain path on or
    // off. A hit of another player replayed on it names our Link as the attacker, never their puppet
    // (CoopHitReplay::ReplayAttacker): a boss's attacks wait on the game's attack permission for its battle target
    // (QueryTargetGetTargetInfoActor's isForbidAttackPermission, read by Phantom Ganon's Fly and every Ganondorf
    // move) and the game gives that permission to the Player only, so with a puppet in its target memory
    // (EnemyCommon.BattleCommon's ExecuteMemoryPushLastAttacker) Phantom Ganon flew ~22 s without a throw.
    bool KeepsLinkAsAttacker(std::uint64_t actor) const;
    // Row 178: whether this actor is a boss of ours (its owner's game is this one) in a move its own game takes
    // no hit in (its game says so: HitGuard::TakesNoHit). Phantom Ganon's phase 2 started from another
    // player's hit replayed while he rode inside his painting ('Run'), where no real hit reaches him: in
    // LANE2 runs that start left him in Fly with no light ball in 6 of 10 (the stall check ended each), from
    // 'Appear' (hittable) 0 of 2. Such a hit goes to its Life step as life only (RouteLife), so its damage
    // reaction (his phase change) waits for a hit it can take.
    // `guard` is what its own game says right now (HitGuard, read by the caller from the actor): for every
    // boss of the table, no move list.
    bool OutOfReach(std::uint64_t actor, const HitGuard& guard) const;
    // The move (animation) of a boss of ours (owner, not plain), for the log; nullopt for any other actor.
    std::optional<std::string> OurBossMove(std::uint64_t actor) const;
    // Row 178 (Geno, Forest Temple): a boss whose own native AI (Execute*MetaAI) picks its moves for a battle
    // target that must be the Player. Its perception (PerceptionFilterPlayerOnly) takes a perceived puppet too
    // (Affiliation Player), and then that AI never picks an attack: Phantom Ganon flew his phase 2 with no light
    // ball until our stall check (LANE2: 4 of 4 runs with perceived puppets, 0 of 4 without, and normal with the
    // puppets' perception emitter off at runtime). While such a boss is here every puppet is unseen
    // (coop_dbno_body.h's unseen puppets), so its target is a real Link in every game.
    static bool FightsPlayerOnly(std::string_view name);
    // The first such boss of the table now (alive in our walk, not dying), or none.
    std::optional<std::string> PlayerOnlyBoss() const;
    // The plain enemy copies whose own brain asked for another brain verb than their owner's since the last
    // call (skipped at the wrap): their own AI wants to act here. At most kMaxWants kept.
    std::vector<std::uint64_t> TakeOwnWants();
    // fix-gohma-start-0144: the boss copies (not plain) whose own AI asked another brain verb than the owner's, or
    // started another move than the owner's put one, since the last call (skipped at the wrap). In a pre-battle
    // wait that is its own game's Link starting the fight (Gohma's look-up find: her brain perceives only the Link
    // of the game it runs in); the Sync reads it only while the owner's boss waits on its ceiling
    // (WaitsOnCeilingForLink), so a fight's own other moves claim nothing. At most kMaxWants kept.
    std::vector<std::uint64_t> TakeOwnFinds();
    // Row 178: our own bosses that fell kFallBelowStart below their fight start since the last call, each with
    // that start (its first seen place): put back there (coop_objects Place, as a copy is placed).
    std::vector<std::pair<std::uint64_t, coop::protocol::Vec3>> TakeReturns();
    // The boss's death has begun (the boss glue, every frame: the area rules'
    // fight is at its death or past it, ours or the owner's; player report
    // #105, a black screen after Gohma's death). Bodies named here are copies
    // no more: their own game runs every change of theirs (the death setting
    // our game was asked, InsideTheDekuTree_BossDie, drives our copy through
    // its own death, the blue warp and the heart container its prefab makes)
    // and their Life step is not held (it dies here of its own). The ones
    // skipped just before are made late. An empty list: none (a new fight).
    void SetDying(std::vector<std::string> bodies);
    // Row 189: the boss bodies whose fight has not begun in our game (the boss glue, every tick: the ones our game
    // is not ready to own, CoopBoss::Readiness: its intro not played here, its boss still in its wait before the
    // fight). Ours only as the server's last resort (no game there is ready): the stall check never judges that
    // wait as a stuck move (Geno's first boss run: Gohma asleep, "stuck, its AI chooses again" twice before
    // anyone was in her room). A body that lost life in our sight is in its fight whatever the list says.
    void SetNotBegun(std::vector<std::string> bodies);
    // fix-discord-u16-b1 (Barinade, a guest crash: memset through a null ModelBind from
    // ExecuteBarinadeJellyfishActionUnstick): the boss actors whose part is dying in our game now (read at life 0 here,
    // its actor still on our walk; CoopObjects Sync::BossesWithPartsDying, every walk). A copy named here takes none of
    // its owner's changes until that part is gone (its own death deletes it) or kPartHoldSteps have passed: its game
    // only goes on to the next phase once the part is gone, and the next phase's own code (her Unstick) runs over
    // every part it still lists. The owner's phase verb came 5 lines after our last jellyfish's death began.
    void SetPartsDying(std::vector<std::uint64_t> bosses);
    // fix-discord-u16-b1-3: 3 s (a jellyfish is gone ~2 s after its death; Sync names a part for kPartDyingUs at
    // most). The hold also ends at once when the copy's own game goes, from the brain verb it had when the hold
    // began, to one of the held owner's brain verbs: its game went past the part by itself (Twinrova's fusion).
    static constexpr std::uint64_t kPartHoldSteps = 180;
    // The copies SetPartsDying holds now (their blackboard keys are not put back meanwhile: CoopBrainState runs_own).
    std::vector<std::uint64_t> CopiesHeldForParts() const;
    // fix-discord-u16-b1-3: the copies whose blackboard keys stay their own now (CoopBrainState's runs_own, set by
    // CoopObjects every walk): CopiesRunningOwn and CopiesHeldForParts, each actor once.
    std::vector<std::uint64_t> CopiesKeepingOwnKeys() const;

    // The game's Life step (patch 0007, any game thread), after every other
    // change to the frame's damage `sum`: for a copy boss's Life component
    // whose owner still lives, what its game takes so its life stays at
    // least 1 (`life`: its life before the step). One death for everyone: a
    // copy never dies of its own game's hits (they still go to the owner as
    // DAMAGE); it dies when the owner's does, through this same step (the
    // owner's death comes as its life 0: CoopObjects Lower). Lock-free.
    std::int32_t HeldLifeStep(std::uint64_t component, std::int32_t life, std::int32_t sum);
    // A copy boss's Life component HeldLifeStep watches (the hook reads its life only then). Lock-free.
    bool Watches(std::uint64_t component) const;
    // A copy boss whose death is its owner's: its death has begun here (SetDying) or its owner's died (released).
    // Its Life step then goes past its own life stops (CoopActorEvents::PassStops). Lock-free.
    bool Finishes(std::uint64_t component) const;

    // A create request (any game thread): true when a boss named `maker` is a
    // copy here that takes its owner's verbs, so its own minion is not made
    // (the owner's comes as a copy; CoopObjects::MinionMaker). Waits for the table, as the wraps. design-child-ids-0142
    // phase 2: a holder child (Gohma's eggs, King Dodongo's spawner, Big Octo's bubbles, Meg's decoys) is stopped by
    // its maker found in the create's frame first (CoopChildProbe::StopsChildCreate); this stays the fallback.
    bool CopyMakes(std::string_view maker);

    // The copies that run their own changes now (our event and kAfterEventSteps after it, its death: OwnTime), by
    // actor. Row 130: the objects layer puts none of
    // their owner's place, animation or frame on them meanwhile (CoopObjects), so their own game's event or
    // reaction runs to its end. Empty while the native sync is off (the old path: the owner's motion alone).
    std::vector<std::uint64_t> CopiesRunningOwn() const;
    // Row 347: of those, the copies whose place is their own now too (our event and after it, their death), by
    // actor; the objects layer puts no owner's place on these. design-enemy-sync phase 6: a hit, a shot, its own stun and its start leave no own time at all
    // (before: the stun, start and wake released the place and it came back in one frame after).
    std::vector<std::uint64_t> CopiesLeavingPlace() const;
    // Dodongo-roll-0131 (Arc, Dodongo's Cavern): a copy of a boss named one of `names` runs its own because of our
    // event (the event, or kAfterEventSteps after it): its body is the event's (a late arrival's own intro, skipped:
    // King Dodongo at his appear place, his own AI in the intro's end), not the fight's. Such a game is not ready to
    // own that boss (coop_boss_game Readiness): a turn, the near rule, a hitter or a chase handed to it took the
    // copy as it was, its own time never planned (PlanMadeOurs needs !OwnTime), so the fight went on from the
    // event's place on every screen. False while the native sync is off.
    bool CopyInOwnEvent(std::span<const std::string_view> names) const;
    // fix-ganondorf-intro-owner-0153: the same by actor, every copy of any name: the objects layer lists the bosses and
    // mid-bosses of them as unready (Sync::SetUnreadyActors). By actor, since two mid-bosses may share a name.
    std::vector<std::uint64_t> CopiesInOwnEvent() const;

    // The owner's state to send for one of our bosses; nothing before its
    // first change was seen.
    std::optional<BossBsa> OwnerState(std::uint64_t actor) const;
    // The same, with its action changes' variations (row 222 part 2, component 24; read under one lock, so their
    // seqs match the state's): the names for its action changes in recent, and the one for its action now when that
    // is older than recent; the newest kMaxBossVariants. `variants` stays empty when none is known.
    std::optional<BossBsa> OwnerState(std::uint64_t actor, std::optional<BossVariants>* variants) const;

    // An owner's state for a copy (from its OBJECT_SAMPLE). Its changes the
    // copy has not had are queued in the owner's order and made by Step, one
    // call each. When the copy missed more than the sample holds, or the
    // owner is new (Publish), it starts from the state now. An older sample
    // than the newest had (seq not above it) is dropped.
    // `variants`: the owner's variations sent with it (component 24; none from an older owner): a put-in names the
    // owner's variation of its change, else the copy's own AI's plug (AskFor) as before.
    void Receive(std::uint64_t actor, const BossBsa& sent,
                 const std::optional<BossVariants>& sent_variants = std::nullopt,
                 std::uint64_t state_us = 0);  // P7: its owner's time of this state, the server's clock

    // The caller (coop_callers.h contract), order kCallerOrder.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call,
                                         std::uint64_t result, std::uint64_t main_base);

    Counts Totals() const;
    // Row 149 (KD proof r2 round 3): the move state its old owner left (coop_brain_state.h) was put into one of ours
    // and CHANGED it. A boss made ours between moves goes on with the move its own AI had chosen as a copy (resume),
    // chosen from its own stale blackboard: King Dodongo's walk to his stale corner, the one across the lava pit (B's
    // game reloaded: his fresh blackboard), and his next roll from inside the pit never ends. Its AI chooses again
    // (its brain verb set again) from the values put in. Only right after a resume; any other hand-over plan
    // (start-over of an attack, a re-choice) already decides after them.
    void StateChanged(std::uint64_t actor);

    // build-twinrova-sisters-idle-0144 (rca-twinrova-sisters-idle-0144, P1): Twinrova's sisters just made ours whose AI
    // chooses again (since the last call): their lock flag is to be cleared (CoopBrainState::Table::ClearLock). The
    // brain verb waits kUnlockWaitSteps for it, so the flag goes in first.
    std::vector<std::uint64_t> TakeLockClears();
    // fix-king-dodongo-roll-hits-0152: what our blackboard table puts in for a boss made ours (since the last call;
    // CoopBrainState::Table::PutAfter). `close` (GuardCloses): its guard may still stand open from its old owner's stun;
    // not in King Dodongo's inhale, whose own Leave closes him. `corner`: made ours after his old owner's roll (RollIsDone), and our own
    // roll module, ended by the re-choice, is over now (his next move plays): the corner it may have chosen is undone.
    // After an EndSession only `close` comes (no walk watches him then).
    struct BoardPut {
        std::uint64_t actor = 0;
        bool close = false;
        bool corner = false;
    };
    std::vector<BoardPut> TakeBoardPuts();
    struct StartPlay {
        std::uint64_t actor = 0;
        std::string command;
        std::int32_t slot = 0;
        std::string over{};       // only while its slot still shows this animation (the take-over watch's)
        bool given_back = false;  // a play refused or covered while it was a copy (GiveBackPlay)
    };
    // fix-twinrova-hostquit-koume-hangs-0144 F2: start plays handed out since the last call, for the
    // objects' wake path (coop_objects.cpp Mover::PlayStart: the game's own play call, skip-if-same 0).
    std::vector<StartPlay> TakeStartPlays();
    // A boss copy's own AI asked this body animation and the copy gate refused it (the objects' GateFrame). Its module
    // plays an animation once, on entering a step, and then waits for its end. Made ours between moves its AI goes on
    // in that step, so the play is handed out (TakeStartPlays): Volvagia stayed in 'InGroundWait' for good, her own
    // 'Appear' refused just before the hand-over. Only the put move's own play counts (Made clears it), and only a
    // resumed boss gets it: one whose move starts over or that chooses again plays its own (row 178). Each AS slot's
    // last one is kept (the gate refuses a boss copy's every slot). A Twinrova whose own start is held (answered busy)
    // gets none: her AI asks that start again and it plays its own; past the hold (answered taken) the put move's
    // module still runs in her body and gets it.
    // Already ours and resumed (the ask was refused before the gate was lifted, and read after Publish): given back too.
    void NoteRefusedPlay(std::uint64_t actor, std::string_view name, std::int32_t slot = 0);
    // The same for one the copy's own AI did play (ungated: our own event, no owner's sample for a moment) and the
    // owner's was then put over: lost to its AI all the same (fix-pr-511-handover-r2-0152: Volvagia back at her first
    // owner, whose AI had played 'Appear' in the room alone, stayed down too). Not one left from before the put move.
    void NoteCoveredPlay(std::uint64_t actor, std::string_view name, std::int32_t slot = 0);
    // The owner's animation on a copy's slot (the Mover, each game frame). One shown in the put move is not given back:
    // the body is past it, its AI is a step behind and comes after by itself (A 54318-54374: 'Appear' at frame 45 on
    // Volvagia, her AI's own refused play 'InGroundWait'; played, she sank again and came up a second time).
    void NoteShownPlay(std::uint64_t actor, std::string_view name, std::int32_t slot = 0);
    // P2 (coop_boss_sisters.h): this boss is alive and fighting here (its fight begun, no event on it, not dying).
    bool FightRuns(std::uint64_t actor) const;
    // P2: ours and fighting: its AI chooses again from its root brain verb, `wait` steps from now (at least
    // kUnlockWaitSteps). False: not so.
    static constexpr std::uint64_t kUnlockWaitSteps = 3;
    bool ChooseAgain(std::uint64_t actor, std::uint64_t wait = kUnlockWaitSteps);
    // A friend's hit on one of ours that holds our Link (coop_friend_frees.h): its AI chooses again, a plain
    // enemy's too, and its own leaving step lets go. False: not ours to run, dying, or not on the table.
    bool LetGo(std::uint64_t actor);
    // build-twinrova-idle-2-0144 B (rca-twinrova-idle-2-0144; coop_boss_sisters.h): attack starts of Twinrova's
    // sisters while ours (Boss::attacking off -> on, the log's "attack starts"), since the last call.
    std::uint64_t TakeSisterAttackStarts();
    // ... ours here and fighting (the net acts only in the game that owns the sisters).
    bool OwnsFight(std::uint64_t actor) const;
    // ... B2: its role, brain and action verb, animation and place as the last walk read them (the net's line).
    std::string StateLine(std::uint64_t actor) const;

    // Lines for the log since the last call (first sightings, first applies).
    std::vector<std::string> TakeNotes();
    // tooling-crash-record-boss-brains-0144 (reports/rca-crash-null-node-800e9a54-0144.md, rows 1313/1281/1296/523): the
    // table as the next crash record's note (patch-v4 0068 hos_crash_note, the record's coop_note lines): a head line
    // "bosses n=<entries> step=<steps> zero_fixes=<all>", then one line an entry, the copies first: name, role (ours or
    // copy=<owner>), bsa=, actor=, brain= (the verb its last step read; ? none), wanted= (the owner's verb we hold
    // for it; - none), starts= / skipped= (its own starts run, own sets skipped), zero= (steps read at verb 0),
    // drift_fixes=, and dying / plain / held / mirror when so. Lines are whole: one that would pass `cap` bytes is left
    // out with the rest ("+<k> more"). No ':' or '/': the record's label() would redact the line. Empty: no entry.
    std::string CrashNote(std::size_t cap) const;
    // B3 (3.4): the BSAs whose early asks are kept now (tests).
    std::size_t EarlyBsas() const;
    // Everything forgotten, the block too (tests; co-op off).
    void Reset();

    static constexpr int kCallerOrder = CoopCallerOrders::kBossTable;  // after the drops (40), before the boss rooms (50)
    // Steps a copy's brain verb may differ from the owner's (nothing queued)
    // before it is put back (about a second at the game's 60 frames).
    static constexpr int kDriftSteps = 60;
    static constexpr int kMaxDriftFixes = 5;  // put-backs per owner state the game refuses, then left alone
    // Row 523 (3.2): steps in a row a copy's brain verb may be read as 0 (None: no verb, its root would take a node
    // the game never built) with the owner's not 0 and nothing queued, before the owner's is put (counts in
    // kMaxDriftFixes). 2, not 1: a put the same step could come between the game's brain reset and the root's Enter set.
    static constexpr int kZeroSteps = 2;
    // Row 524 (3.3): an owner's states with a seq lower than the one a copy holds, in a row, before the copy takes the
    // state as a first one (the owner's game started again). A late packet is one, never 30 with no newer between.
    static constexpr int kSeqBackStates = 30;
    // (the discriminator line's verbs noted per entry, at most)
    static constexpr std::size_t kMaxVerbNotes = 8;
    // A copy's own changes skipped up to this many steps before an event or
    // its own hit was seen are made then (about 0.2 s).
    static constexpr std::uint64_t kLookBackSteps = 12;
    // fix-enemy-group-glitch-0144: steps into an event before a copy the game did not leave running takes its own
    // time (SetEvent with keeps_running; below kLookBackSteps, so its asks skipped meanwhile are made late).
    static constexpr std::uint64_t kEventSettleSteps = 2;
    // About 2 s of steps (once a copy's own answer to a rally ball sent back to it, removed by design-boss-rally-0151
    // P-A; the tests still wait this long to show a hit leaves no own time).
    static constexpr std::uint64_t kReactSteps = 120;
    // design-enemy-sync phase 6: a copy made ours within this many steps of our last own hit or stun on it (its
    // DAMAGE 0's hand-over: the server's 500 ms answer wait and the news's travel) makes the asks its AI made since
    // the first one, late (about 1 s).
    static constexpr std::uint64_t kHitLateSteps = 60;
    // Steps a copy still runs its own changes after our event ended (about
    // 2 s). An intro that began the fight here, while the owner's game has
    // not played its own (its boss still pre-battle), hands the boss to us
    // meanwhile (the server's unready rule); taking the owner's pre-battle
    // state at once would put ours back on the ceiling, and its own AI would
    // ask the intro again (boss-copy-b).
    static constexpr std::uint64_t kAfterEventSteps = 120;
    // fix-boss-takeover-edges-0145 (2): our event at most this long (a revive, 2.7-3.4 s) is a short one mid-fight: a
    // copy made ours inside it (or in its kAfterEventSteps) is planned once kAfterEventSteps after it ends
    // (PlanAfterEvent). A longer one (an intro, 77 s) ran the boss's own AI its whole fight so far: the note, no plan.
    static constexpr std::uint64_t kShortEventSteps = 600;
    // Steps a boss made ours between moves counts as just resumed (about 3 s; StateChanged). design-enemy-sync
    // phase 6: no longer a new mid-boss copy's own start (issue 62, #238): its start is held from the owner's first
    // state (phase 2), the owner's 'Appear' put in as any move.
    static constexpr std::uint64_t kStartSteps = 180;
    // A shot's end counts for a boss actor this near (metres, the actor's
    // place: Gohma's eye is about 3 m from it on the floor and on the
    // ceiling, King Dodongo's mouth about 4 m). Phase 6: it keeps the hit's
    // step only (NoteOwnHit), as any hit.
    static constexpr float kShotNearBoss = 6.0f;
    // Steps a shot's end is kept for the walks (about 0.3 s: the shot's
    // remove and the objects walk are a few frames apart).
    static constexpr std::uint64_t kShotEndKeepSteps = 20;
    static constexpr std::size_t kMaxShotEnds = 16;
    // Row 149 (King Dodongo rolling forever, unwinnable): our own boss (never a plain enemy) whose AS slot 0
    // animation, brain verb and last action verb stayed the same for this many steps (about 25 s at 60 frames)
    // with its life unchanged, while its AI kept asking actions, in an attack or a reaction's tail (StallJudged:
    // a wait its AI chose asks itself again every frame too, Dead Hand under the ground), is stuck in that move. Its brain verb is then set again (force) through the game's own
    // function by our caller: its AI leaves the held move and chooses again, every copy does the same (the
    // change is sent as any), and the log says so. No real move holds one animation that long with no hit
    // taken (King Dodongo's roll ends at a wall within a few seconds, Barinade's spin, Bongo Bongo's hands,
    // Morpha's and Volvagia's moves each change animation; Gohma waiting on the ceiling asks no actions).
    // The server frees the fight lock of such a boss on its own (boss_stall_us), so it can be handed over.
    static constexpr std::uint64_t kStallSteps = 1500;
    // fix-phantom-return-stall-0152 (Entry::knock_waits): how long its AI's asks are held for KnockDown's ask, how
    // long a taken knock-down may show no stun animation, and how long his fall may keep its AI's starts out.
    static constexpr std::uint64_t kKnockAskSteps = 30;
    static constexpr std::uint64_t kKnockNoFallSteps = 120;
    static constexpr std::uint64_t kKnockPlaySteps = 900;
    // Morpha's ride records (coop_morpha_ride.h): looked for this long after she became ours, and how long our Morpha
    // may wait for a flagged tentacle that is not ready (longer than a tentacle's whole attack, about 10 s). Real time,
    // not steps (a frame cap of 120 makes twice the steps), and only of steps in which her AI asked the ride (a host's
    // menu with the world standing still counts nothing); one step counts kRideStepMaxMs at most (a hitch, a load).
    static constexpr std::uint64_t kRideSettleSteps = 60;
    static constexpr std::uint64_t kRideWaitMs = 15000;
    static constexpr std::uint64_t kRideStepMaxMs = 100;
    static constexpr int kMaxStallRechoices = 3;  // per held move; then left (the server's hand-over is next)
    // rca-enemy-watch-pairs-0145 3.B: a body that moved more than this from where its held stretch began travels (King
    // Dodongo's 'Walk_Loop' carries the Attack attribute: 25 s of walking with no bomb read as stuck): Hold counts
    // anew from there. A move held in one place (a walk into a wall, a roll that never ends) is judged as before.
    static constexpr float kHoldTravelM = 1.0f;
    // build-sync-enemies-0144 P1: a plain enemy (never judged by kStallSteps) is judged for this long after it was
    // made ours: its body ran its old owner's moves as a copy, so a move it was handed in may be one its own AI never
    // chose and never ends. Stuck for kPlainStallSteps there: its AI chooses again, at most once per held move.
    static constexpr std::uint64_t kPlainWatchSteps = 1800;  // 30 s
    static constexpr std::uint64_t kPlainStallSteps = 480;   // 8 s
    static constexpr int kMaxPlainStallRechoices = 1;
    // design-boss-owner-model-0144 P1c (rule 2, clean take-over): a boss just made ours whose body holds one animation
    // in one place with no hit is in a move its own AI never chose (King Dodongo walking into a wall, Gohma at a wall
    // after a take-over from a copy's place): within kTakeoverWatchSteps (10 s) of the take-over, kTakeoverStillSteps
    // (180 frames) so, moved less than kTakeoverStillM, its AI chooses again; at most kMaxTakeoverRechoices times per
    // take-over. Its own stun (anim::IsStun: King Dodongo's 'Down' is 180 frames of his chance time), a death, a
    // (build-twinrova-midbeam-0144: a sister made ours mid-attack is judged by CopiedMoveWatch instead of place: the
    // copied animation held kTakeoverStillSteps with no attack of hers on, moving or not; shares the cap of 2.)
    // cutscene, a fight not begun and an order group's wait are never judged (as row 149's).
    static constexpr std::uint64_t kTakeoverWatchSteps = 600;
    static constexpr std::uint64_t kTakeoverStillSteps = 180;
    // design-boss-takeover-stuck-0153 P3: once it left the animation it was handed over in, a hold it entered as ours
    // within kTakeoverWatchSteps is judged this late (8 s), also past the watch's end: a knock-down or a wait its own
    // AI chose lasts as long as in solo play, a real hang is still freed.
    static constexpr std::uint64_t kTakeoverEnteredSteps = 480;
    static constexpr std::uint64_t kRideStillSteps = 2400;  // WaitsForPainting (40 s)
    // design-boss-softlocks-0144 P3 (ThroneWatch): our Black/White knuckle in 'Sit' this many frames with its partner
    // dead (Boss::throne_partner_dead) gets the brain verb its own brain sets when 'Sit' ends (Enemy_IronKnuckle.brain.root:
    // OneShotBSABrainVerbSetter BrainVerb 12), through the game's set (our caller's call: every copy follows); again
    // after kThroneStandEverySteps while it still sits, at most kMaxThroneStands times per entry.
    static constexpr std::int32_t kThroneStandVerb = 12;
    static constexpr std::uint64_t kThroneSitSteps = 120;
    static constexpr std::uint64_t kThroneStandEverySteps = 300;
    static constexpr int kMaxThroneStands = 5;
    static constexpr float kTakeoverStillM = 0.15f;
    static constexpr int kMaxTakeoverRechoices = 2;
    // fix-twinrova-hostquit-koume-hangs-0144 F1 (rca-twinrova-hostquit-koume-hangs-0144): a sister's attack ends
    // natively in her sequence's after-attack verb (Enemy_DungeonBoss_Kotake_LandBattle.actionseq [13], verb 40, both
    // sisters share it); her Fly move (Kotake.action.run [30] <- [29] QueryLastFrameActionVerb) plays 'Fly_Start' only
    // when the last frame's verb was not Fly. A copied attack never got that step: before her re-choice it is put into
    // slot 0 (the put path SetRestart uses), until her animation leaves the copied move, at most kAfterAttackSteps
    // puts (hostquit-game-out-B.txt:17750-17751: Kotake asked verb 40 in 2 frames, then 'Wait', verb 4, 'Fly_Start').
    static constexpr std::int32_t kSisterAfterAttackVerb = 40;
    static constexpr std::uint64_t kAfterAttackSteps = 2;
    // F2: her Fly move's own start command (Kotake.action.run [15] 'Fly_Start'), played once per round through the
    // objects' wake path (the game's play call, skip-if-same 0) when her copied move outlived every re-choice; the
    // watch then arms one more round, so at most kMaxTakeoverStartPlays per take-over (the round and one more).
    static constexpr std::string_view kSisterFlyStartPlay = "Fly_Start";
    // fix-twinrova-takeover-wait-idle-0144 R3: her Fly move's action verb (Kotake.action.run, the log's 'asks slot 0
    // verb 4'), entered from another verb with 'Fly_Start' (BusyUntilFinished).
    static constexpr std::int32_t kSisterFlyVerb = 4;
    static constexpr int kMaxTakeoverStartPlays = 2;
    // Out of a take-over's window (the whole fight): kIdleStillSteps (20 s) still with no hit is an AI that lost its
    // fight (Ganondorf in 'Wait' for minutes, bubba000 12-15); at most kMaxIdleRechoices per still stretch.
    static constexpr std::uint64_t kIdleStillSteps = 1200;
    static constexpr int kMaxIdleRechoices = 3;
    // Row 178's fall guard: our own boss (never a plain enemy, not dying, not in our event) whose place is this
    // far below its first seen place (its fight start: no boss room's floor is 40 m under its boss's start;
    // free fall covers it in under 3 s) fell out of its room: its AI chooses again once per fall (its brain
    // verb set again through the game's own function, as a stall: the change goes to every copy), the log says
    // so, at most kMaxFallRechoices times while it stays below. Row 178 again (the Forest playtest: Phantom Ganon fell
    // ~3 km, and a new AI choice does not bring a falling body back up): each time it is also put back at its fight
    // start (TakeReturns: the game's own set-matrix call the copies are placed with), then its AI chooses again.
    static constexpr float kFallBelowStart = 40.0f;
    static constexpr int kMaxFallRechoices = 3;
    // Row 287: the count is of falls in a row. A boss seen in its room for this many walks since its last fall is
    // guarded anew (tester-01111: after 3 falls the guard had left him for the rest of the fight).
    static constexpr int kFallCalmWalks = 600;
    static constexpr std::size_t kMaxShownPlays = 32;
    static constexpr std::size_t kMaxWants = 64;
    static constexpr std::size_t kMaxSkippedKept = 8;
    static constexpr std::size_t kMaxHeld = 8;  // copy bosses held at once (more: not held)
    static constexpr std::size_t kMaxOwnAsks = 64;     // moves kept per copy (AskFor)
    static constexpr std::size_t kMaxOwnBrains = 16;   // brain verbs whose own asks are kept per copy
    static constexpr std::uint64_t kReleasedSteps = 30;  // boss-3p G1: steps a released copy (EndSession) waits for its call
    static constexpr std::uint64_t kMaxStreamNotes = 240;  // row 177's action stream lines per game
    static constexpr std::uint64_t kMaxVariationNotes = 2000;  // NoteVariation's lines per game: a long fight's

private:
    struct Entry {
        std::uint64_t actor = 0;
        Role role = Role::owner;
        std::string name;
        std::uint8_t owner = 0;
        // Owner: what we send.
        BossBsa mine{};
        bool have_mine = false;
        // Copy: the owner's latest, and its changes still to make here.
        std::optional<BossBsa> wanted;
        bool floor_due = false;  // fix-phantom-owner-floor-0152: FloorBodyDue at its last step (StepOne)
        std::optional<std::int32_t> read_brain;  // bsc-watch: the brain verb its last step read (StepOne)
        std::optional<BossVariants> wanted_variants;  // row 222 part 2: the owner's, with `wanted`
        // Owner (row 222 part 2): the variations of our action changes in mine.recent, and of our action now.
        std::vector<BossVariant> mine_variants;
        std::optional<BossVariant> mine_action_variant;
        struct Due {
            BossChange change;
            bool resync = false;  // the state now, not a call the owner made: skipped when already so
            // fix-discord-u16-b1-3: waited out a part hold (HoldsForParts): a brain verb the copy's own game went
            // to meanwhile is skipped as already so (forced again it would start that phase a second time).
            bool part_held = false;
            bool counted = false; // (a brain verb: counted in brain_came once, also when asked again)
            std::optional<std::string> variant = std::nullopt;  // row 222 part 2: an action's, the owner's (nothing: not known)
            std::array<std::optional<coop::protocol::Vec3>, 3> variant_places{};  // row 222: a named ask's places
            std::optional<std::uint32_t> variant_kind = std::nullopt;  // row 222: the owner's places' kind (nothing: not known)
            // feint-test-log-0153: the seq its owner said this move with; a state's (resync) seq can be a later brain
            // verb's. Log only.
            std::optional<std::uint32_t> variant_seq = std::nullopt;
            std::uint64_t state_us = 0;  // P7: its owner's time of the state it came with (0: not known)
        };
        std::deque<Due> due;
        std::uint32_t queued_seq = 0;  // the owner's newest change queued (or made)
        int drift = 0;                 // steps the brain verb has differed with nothing queued
        int drift_fixes = 0;           // put-backs since the owner's last new state
        std::uint32_t put_backs = 0;   // every put-back (drift or zero rule) of this entry (CopyBrainVerbs)
        // Row 523 (3.2): steps in a row its brain verb was read as 0 (owner's not 0, nothing queued); its own brain
        // sets skipped and its own starts run (3.1, for the discriminator line); the verbs that line named.
        int zero_steps = 0;
        std::uint64_t zero_step = 0;  // (the frame, steps_, last counted: StepOne runs more than once a frame)
        std::uint64_t own_skipped = 0;
        std::uint64_t own_starts = 0;
        bool start_noted = false;  // (3.1's line, once per entry)
        bool refuse_noted = false;  // (rca-brain-root-null-c9a58-0144: its refused set, said once per entry)
        std::vector<std::int32_t> verbs_noted;
        // Row 524 (3.3): owner's states in a row with a seq lower than wanted's (its game started again?)
        int seq_back = 0;
        std::uint64_t own_node = 0;    // the copy's own AI node that last asked for an action
        // Row 177: the copy's own asks by move (slot, verb) and by slot (AskFor), at most kMaxOwnAsks moves.
        std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk> own_asks;
        std::map<std::int32_t, OwnAsk> own_slot_asks;
        OwnVariants own_variants;  // row 222: each node's own last ask and its variation (AskFor)
        // Twinrova hand-over: the brain verb the own asks above were learnt in, and those learnt in its other
        // brain verbs (at most kMaxOwnBrains), taken out again when the boss is back in that verb (SwitchOwnAsks).
        struct OwnAskSet {
            std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk> asks;
            std::map<std::int32_t, OwnAsk> slot_asks;
            OwnVariants variants;
        };
        std::optional<std::int32_t> own_brain;
        std::map<std::int32_t, OwnAskSet> own_by_brain;
        // Twinrova hand-over: the chain we held when the owner changed (ContinuesChain), until its first state.
        std::optional<BossBsa> handover;
        // Row 177's log: the action stream's last kind (who, slot, verb, changed, plug or node source) and its run.
        std::string stream_last;
        std::uint64_t stream_run = 0;
        // NoteVariation: verb -> plain starts since the one that has its line (a named start or a new owner ends it).
        std::map<std::int32_t, std::uint64_t> plain_runs{};
        // Copy: its own changes skipped lately (step, change), and those to
        // make late; the step until which its own run (our hit); whether its
        // own ran last step (then the owner's state again).
        struct Skipped {
            std::uint64_t step = 0;
            std::variant<BossBrain, BossAction> what;
        };
        std::deque<Skipped> skipped;
        std::deque<std::variant<BossBrain, BossAction>> own_late;
        // The front change of `due` or `own_late` is in the call Step asked last: it leaves its queue only once
        // that call is made (Step's after_call); a call not made asks it again. A queue cleared meanwhile: none.
        enum class Asking : std::uint8_t { none, due, late } asking = Asking::none;
        // Row 211: the step one of our owner's moves was taken here (none busy after it is asked again), the step its
        // front move was answered busy (not asked again in that step) and how often in a row.
        std::uint64_t taken_step = ~std::uint64_t{0};
        std::uint64_t busy_step = ~std::uint64_t{0};
        int busy_asks = 0;
        // fix-phantom-ganon-rally-0152: the node its own AI last asked a move with as ours (own_node is learnt as a copy
        // alone, so a boss that was ours from the start had none). KnockDown names it.
        std::uint64_t owner_node = 0;
        // design-enemy-sync phase 6: until when its own time runs after our event ended or after it came back from
        // life 0 (kAfterEventSteps); its place is its own then too (CopiesLeavingPlace).
        std::uint64_t own_until = 0;
        // P7: our hits on this copy whose reaction is its own (NoteOurHit). Steps are this table's.
        using HitWindow = CopyHitWindow;
        std::optional<HitWindow> hit_window{};
        bool hit_unasked_said = false;  // (once: a hit of ours whose reaction its AI never asked)
        // fix-shield-nut-r3-0152: until when its own time is our Link's returned shot's (NoteOurReturn).
        std::uint64_t return_until = 0;
        // Our own hits and stuns on the copy (NoteOwnHit): the first step of the last run of them (each within
        // kHitLateSteps of the one before) and the last one. Made ours within kHitLateSteps of the last: its asks
        // since the first are made late (phase 4 step 2, for bosses too).
        std::optional<std::uint64_t> own_hit_first;
        std::optional<std::uint64_t> own_hit_last;
        // Dodongo-roll-0131: until when its own time is our event's (kAfterEventSteps after it ended); a hit's
        // reaction or a start is not (CopyInOwnEvent).
        std::uint64_t event_until = 0;
        // fix-enemy-group-glitch-0144: our event holds this actor now (SetEvent): the event's own changes are its,
        // not the fight's. False for an actor the event leaves running (keeps_running) and with no event.
        bool event_held = false;
        bool left_running_counted = false;  // (Counts::event_left_running, once per event)
        std::uint64_t seen_since = 0;   // the step it was first seen in our walk
        bool held = false;
        bool held_noted = false;  // enemy-sync phase 2: 'held from the owner's first state' said (once per copy)
        // Owner: our event ended: send our brain verb as a change.
        bool record_after_event = false;
        std::uint64_t life_component = 0;  // (Publish's, for SetDying's release)
        bool dying = false;                // its death has begun (SetDying, or Boss::own_death): its own game runs it
        bool body_dead = false;            // a boss body's Boss::own_death (kept through SetDying)
        bool plain = false;                // (Boss::plain)
        bool mirror = false;               // design-150-darklink-mirror-0141: Dark Link with the mirror on (SetMirror)
        bool mirror_said = false;          // ... "a copy mirrors its own Link" said (once per entry)
        CoopBossMirror::UnfitWatch unfit;  // ... phase 2: our Link unfit (gated idle, the "copy attacks?" log)
        // build-rush-end-p1-0144: its death is on now (its owner's died, its life 0 here, its own death or its outro
        // begun): never held idle by the unfit gate (CopiesGatedIdle), so its own death plays and gives Dead.
        bool death_on = false;
        bool death_free_said = false;  // ... "its death is on: not held" said (once per entry)
        std::uint64_t part_hold_since = 0;  // fix-discord-u16-b1: the step its hold began (0: none)
        bool part_hold_spent = false;       // ... held kPartHoldSteps: not again until no part of it is dying
        std::optional<std::int32_t> part_hold_verb;  // fix-discord-u16-b1-3: its brain verb when the hold began
        // Owner (row 149): the move it holds now (animation, brain verb, last action verb, life), since which
        // step, the action requests its AI made since, and how often it was re-chosen in this move. `rechoose`:
        // Step sets its brain verb again (a stall, or a copy just made ours whose AI did not run its body).
        std::optional<std::int32_t> top_life;  // the most life read of it; `hit`: it read less since (row 189)
        bool hit = false;
        std::string hold_animation;
        std::int32_t hold_brain = 0;
        std::optional<std::int32_t> hold_action;
        std::optional<std::int32_t> hold_life;
        std::uint64_t hold_since = 0;
        std::optional<std::uint64_t> attacked_at;  // A253: the last step its body was in an attack, ours or a copy's
        std::uint64_t made_ours_at = 0;  // build-sync-enemies-0144 P1: the step a copy became ours (0: not)
        // fix-boss-takeover-edges-0145 (2): made ours inside our own event or its after-time (OwnTime held every plan
        // then): PlanAfterEvent decides once it is over. Cleared at every role change.
        bool event_plan = false;
        // rca-enemy-watch-pairs-0145 3.B: where its held stretch began (Hold: kHoldTravelM).
        std::optional<coop::protocol::Vec3> hold_at;
        std::uint64_t hold_asks = 0;
        int hold_rechoices = 0;
        bool rechoose = false;
        std::uint64_t ride_settle_until = 0;  // Morpha made ours: her ride records are looked at until this step (0: no)
        std::optional<std::int32_t> ride_owner_verb;  // the action verb her old owner was in then
        std::optional<std::int32_t> phantom_verb;  // our Phantom Ganon's main action verb as the last step read it
        std::uint64_t ride_waited_ms = 0;  // ours, asking a ride that cannot start, for this long
        // fix-enemy-frozen-until-hit-0144: a plain copy's own brain's last ask of a phase other than its owner's (skipped
        // and told, OnBrainVerb's plain_wants); none once it asks the owner's phase again or its role changes.
        std::optional<std::int32_t> own_brain_want;
        // fix-pr-511-handover-r3-0152: its fight has begun (its brain was in a fight verb, or its own AI asked one).
        bool fought = false;
        // fix-scrub-brother-stays-down-0152 (IsSkippedWake): a copy's own last brain ask was its wake, skipped, and no
        // other phase was put in since; and, made ours, that wake is still to be made (with `rechoose`).
        bool own_wake = false;
        bool wake_due = false;
        // fix-stalfos-stops-for-good-0152 (OldTargetWatch), as ours in its wait after a fight: since when it waits, since
        // when slot 0 names a player on end, when it was last woken from it, and the long wait's line said.
        std::uint64_t wander_since = 0;
        std::uint64_t old_target_since = 0;
        std::uint64_t old_target_woken = 0;
        bool wander_said = false;
        std::uint64_t unlock_until = 0;  // build-twinrova-sisters-idle-0144: `rechoose` waits until this step
        // Row 149: made ours between moves (resume) at this step, its old owner's move state not yet put in (StateChanged).
        std::optional<std::uint64_t> resumed_at;
        // The move last re-chosen as stuck, and how often. The re-choice itself makes its AI ask another move
        // for a moment before it falls back into the stuck one (Phantom Ganon: 'Run' verb 40, then 96 for 22
        // frames, then 40 again; run 20261120-184021), which read as a new move and started the count over: "1
        // of 3" four times, 100 s, and the server's hand-over (after kMaxStallRechoices) never came. Back in this
        // same move at the same life, the count goes on. A hit that took life forgets it.
        std::string stall_animation;
        std::int32_t stall_brain = 0;
        std::optional<std::int32_t> stall_action;
        std::optional<std::int32_t> stall_life;
        int stall_rechoices = 0;
        // design-boss-owner-model-0144 P1c (TakeoverWatch): the still stretch it is in (animation, place, life) since
        // which step (0: none), and its re-choices since its take-over.
        std::uint64_t still_since = 0;
        std::string still_animation;
        std::optional<coop::protocol::Vec3> still_at;
        std::optional<std::int32_t> still_life;
        int takeover_rechoices = 0;
        int idle_rechoices = 0;
        // fix-twinrova-watch-cuts-beam-0144: an attack its own AI started as ours since its take-over (Boss::attacking
        // off -> on while ours, the log's "attack starts"): its AI runs it, the take-over watch ends (StillWatch).
        bool takeover_alive = false;
        // design-boss-takeover-stuck-0153 P3: as ours it left the animation it was handed over in (takeover_animation).
        bool takeover_left = false;
        // design-boss-takeover-stuck-0153 P0 (TakeoverProof, the 'take-over stuck' line; takeover_animation: P3 too):
        // its last take-over's plan, how many of its own asks were made late, the animation it was handed over in, its
        // own AI's last brain ask as a copy and its old owner's brain verb then. own_brain_last: that ask, kept as a copy.
        TakeoverPlan takeover_plan = TakeoverPlan::none;
        std::size_t takeover_late = 0;
        std::string takeover_animation{};
        std::uint64_t home_until = 0;  // meg-wipe-0153: Meg sent home by us: her fight goes in at this step (0: no)
        std::uint64_t home_idle_since = 0;  // fix-meg-no-start-0152: home with no fight since (IsMegHomeIdle; 0: no)
        bool home_wait = false;             // ... long enough: the re-choice now due is her start wait
        std::uint64_t fight_check_until = 0;  // ... a released Meg is kept until here, to see that her fight took
        std::array<std::int32_t, 2> meg_verbs{-1, -1};  // her brain and action verb last frame (WatchMegVerbs)
        std::optional<std::int32_t> takeover_brain_own = std::nullopt;
        std::optional<std::int32_t> takeover_brain_owner = std::nullopt;
        std::optional<std::int32_t> own_brain_last = std::nullopt;
        // build-twinrova-midbeam-0144 (CopiedMoveWatch): the animation a sister was made ours in by the mid-attack plan
        // (empty: none, or over for this take-over), and the step its count of frames held in it runs from.
        std::string copied_move;
        std::uint64_t copied_since = 0;
        // fix-twinrova-takeover-wait-idle-0144 R3: a sister made ours in a move of her cycle (row 325, between moves):
        // the animation she was made ours in (empty once she leaves it), whether her own AI asked her Fly since, the
        // step it was armed, and the copied move above is judged from that ask only.
        std::string fly_wait_anim;
        bool fly_wait_asked = false;
        bool copied_fly = false;
        // fix-twinrova-hostquit-koume-hangs-0144 F1: a sister's after-attack verb due before her re-choice ('rechoose'
        // waits): armed at that step (0: none), the copied animation it ends, the take-over's attack verb (-1: none:
        // a watch's restart; her own AI asking it = her own attack, nothing put), her own AI's first slot-0 ask since
        // it was armed, and the steps of its first and last put (one a frame). F2: start plays in this take-over.
        std::uint64_t after_attack_at = 0;
        std::string after_attack_anim;
        std::int32_t after_attack_beam = -1;
        std::optional<std::int32_t> after_attack_own;
        std::uint64_t after_attack_first = 0;
        std::uint64_t after_attack_last = 0;
        int takeover_start_plays = 0;
        // design-boss-softlocks-0144 P3 (ThroneWatch): the step its 'Sit' began (none: not in it), its proof line said
        // for this Sit, the step of its last stand-up and how many, and one due (Step sets brain verb 12).
        std::optional<std::uint64_t> sit_since;
        bool sit_said = false;
        std::optional<std::uint64_t> stand_at;
        int stand_tries = 0;
        bool stand_due = false;
        std::optional<std::uint64_t> given_hit{};  // the step of a given hit not answered yet (NoteGivenHit)
        // Row 178: a copy made ours in the middle of a move (put_action) whose AI did not run its body: that move
        // asked again as ours with kReqStartOver, naming the node its own AI names for it (restart_ask), so its
        // module runs it from its start in our game (its own sub-state, physics and animation events) and its AI
        // gets the move's end. Taken instead of `rechoose` (setting the brain verb again leaves the move's
        // module where the copy's body was: Phantom Ganon in RushAttack's dive with his rigid body forced no-hit).
        std::optional<BossAction> restart_action;
        OwnAsk restart_ask;
        // fix-phantom-ball-wrong-player-0152: this restart is KnockDown's: not recorded and not sent. Sent as any ask
        // of ours, every copy played the fall at once while our own boss's AI kept its move (pg-f424b: the copy's
        // 'attack starts (action verbs 139' and DownTimeReaction_Start, ours stayed in Wait): the games disagreed.
        // The copies show his fall when ours plays it, by his animation.
        bool restart_unsent = false;
        // fix-phantom-return-stall-0152: KnockDown's ask must reach a free slot. Its AI asks its slot's move again every
        // frame, before our caller's turn, so the game answered ours busy every time and he never fell (g5ae-pg A
        // 36594, 36642: 'not taken by the game (3: its slot had taken a request this frame)', then 'RALLY LOST'; the
        // test verb at 47798-47800 the same). While the ask waits (knock_waits, at most kKnockAskSteps) its AI's own
        // asks of that slot are answered busy and not given to the game, and a busy answer of ours is asked again
        // (knock_busy, kBusyAsks). Once taken (knock_taken) his fall plays: its AI's asks of other moves (round 3:
        // knock_fall_held) are answered busy until his stun animation was seen and is over
        // (knock_fell), kKnockNoFallSteps with none, or kKnockPlaySteps; then the move its AI asks starts over as ours.
        bool knock_waits = false;
        std::uint64_t knock_since = 0;
        int knock_busy = 0;
        std::uint64_t knock_taken = 0;
        bool knock_fell = false;
        // fix-phantom-return-fall-r3-0152: the taken knock-down ran ONE frame and was replaced (gpg-B owner log 36073
        // 'attack starts (action verbs 139', 36075 'ours asks slot 0 verb 7 (changed 0)', 36076 anim 'Fly'; 32626 ->
        // 32801 IsCompletedFirstRally 0 -> 1, the fall module's first step, with no DownTimeReaction animation). The
        // game's request function puts ANY other verb in the slot, whatever its "changed" argument (main+0xc0f44:
        // another verb -> 0xc120c, a new move); "changed" only matters for the same verb. So its AI's repeat of Fly
        // (changed 0), which round 1 let through as "changing nothing", was what cut the fall. In the game's own hit
        // reaction that ask never comes (addr::kReqInterrupt). Now every ask of its AI for slot 0 is kept from the
        // game while his fall plays, but KnockFallPasses; its AI's next ask goes through when his knock-down
        // animation is over or at its last one (KnockDownLastAnimation). The count of asks kept, for the log.
        int knock_fall_held = 0;
        // fix-phantom-only-flies-r4-0152: round 3 kept EVERY ask of slot 0 from the game while his fall played, so
        // nothing asked verb 139 again and its module stood at its first step: 581b5f208 B owner, 901 asks kept, only
        // 'DownTimeReaction_Start' (no _Fall, _Landing, _Loop, _End), Coop_PhysicsCctMoveState 2 throughout, his
        // place 4.1 m above the floor in 26 of 26 looks, ended by kKnockPlaySteps. Now each ask of its AI for
        // another move is given to the game AS the fall's own repeat (KnockFallRepeat, `replaced`, changed 0): one
        // request a frame, inside the BSA's update, as the game's reaction node asks it. knock_fall_held counts
        // them. The node the taken ask named (ArmKnock).
        std::uint64_t knock_node = 0;
        // fix-phantom-return-fall-r2-0152: the game takes ONE request per slot between two updates of the BSA
        // (kActionSlotBusy), and KnockDown is armed after its AI's ask of that frame went to the game: ours of the
        // arming frame is always answered busy. The first round asked again at once (our caller's next call of the
        // SAME frame, Step's round), so its three busy asks were spent in the frame whose slot was taken and the
        // knock-down was given up before its AI's ask was ever held (g173-pg B 55405-55407: 'asked', 'refused by the
        // game (3) after 3 busy answers' with no frame between, 8 of 8). Now a busy answer waits for the next frame
        // (knock_busy_step), where its AI's ask is held first. Only a busy answer in a frame whose AI's ask WAS held
        // (knock_ai_held: a holder our wrap did not see) counts against kBusyAsks; all within kKnockAskSteps.
        std::uint64_t knock_busy_step = ~std::uint64_t{0};
        bool knock_ai_held = false;           // its AI's ask of the slot was held since our last ask
        std::uint64_t knock_held_step = 0;    // ... the step of the last one held (0: none), and its verb
        std::int32_t knock_held_verb = 0;
        int knock_asks = 0;                   // our asks of this knock-down the game answered
        std::optional<std::string> restart_variant;  // row 222 part 2: put_variant's, named in its restart
        std::array<std::optional<coop::protocol::Vec3>, 3> restart_variant_places{};  // row 222: put_variant_places'
        std::optional<std::uint32_t> restart_variant_kind = std::nullopt;  // row 222: put_variant_kind
        // Row 178's fall guard: its first seen height, and its falls rechosen while below.
        std::optional<float> start_y;
        std::optional<coop::protocol::Vec3> start;  // (its first seen place, for the put back)
        int fall_rechoices = 0;
        int fall_calm = 0;  // walks in its room since its last fall (kFallCalmWalks)
        bool fallen = false;
        // Copy (row 149): the owner's action last put into it, and whether its own AI ran an action of its own
        // since (our event, our hit, its start). A resync whose action is the one put in, with none of its own
        // since, asks nothing: the copy runs that move already (asking it again started King Dodongo's roll
        // over after every sword hit, on every hitter's screen).
        std::optional<BossAction> put_action;
        std::map<std::int32_t, std::string> refused_plays;  // AS slot -> its own AI's last refused play in the put move
        // fix-pr-511-handover-r2-0152: its own AI was in the put move already when it was put in (its module goes on),
        // else the body's animation then (NoteCoveredPlay: left from the move before); the slot-0 play given back in
        // this take-over (StillWatch plays it once more if the body never left the animation it was handed over in).
        // shown_plays: the owner's animations its slots showed in the put move (NoteShownPlay).
        std::vector<std::pair<std::int32_t, std::string>> shown_plays{};
        bool put_continues = false;
        std::string put_over{};
        std::string given_play{};
        // fix-phantom-guest-invisible-0152 (kAppearVerb, the header above): the show under way on a copy (owners: the
        // owner's Appear asked on; start, run: ours in the ball half), its asks left, and whether the copy was shown
        // in this ball half. show_ask: the node (and plug) its start named, which each repeat must name too.
        enum class Show : std::uint8_t { off, owners, start, run } show = Show::off;
        bool shown = false;
        int show_left = 0;
        int show_busy = 0;
        int show_fails = 0;
        std::uint64_t show_step = ~std::uint64_t{0};  // the step of its last ask: one a frame
        OwnAsk show_ask{};
        // fix-boss-hits-one-player-0153 (StunOpenMs): the owner's stun put in here is asked on; its down was seen here;
        // how long since the start or that; the asks taken; the step of the last ask (one a frame).
        std::optional<BossAction> stun_on;
        OwnAsk stun_ask{};  // the node (and variation) its start named
        std::optional<std::uint32_t> stun_kind = std::nullopt;  // ... and its places' kind
        bool stun_shown = false;
        bool stun_hides = false;  // fix-phantom-ganon-paintings-0153: it is no stun but his Disappear (HidesLate)
        std::uint64_t stun_ms = 0;
        std::uint64_t stun_asks = 0;
        std::uint64_t stun_step = ~std::uint64_t{0};
        // fix-phantom-ganon-paintings-0153 (NoteRide): whether the copy sat on his horse when last said, and the lines.
        std::optional<bool> ride_said = std::nullopt;
        int ride_lines = 0;
        std::optional<std::string> put_variant;  // row 222 part 2: the variation it was put in with
        // Row 222 (review-01112-h): that named ask's places (bsa's action has none for it), for its restart (row 178).
        std::array<std::optional<coop::protocol::Vec3>, 3> put_variant_places{};
        std::optional<std::uint32_t> put_variant_kind = std::nullopt;  // row 222: the owner's places' kind it was put in with
        bool own_action_ran = false;
        // Row 361: made ours mid-roll (roll_on) while its own AI's last ask as a copy in that slot was another move
        // (skipped, answered as taken: its brain may wait for that move's end): it chooses again once the roll is
        // over (its animation no Rolling* any more), from the wall it stopped at.
        bool roll_rechoose = false;
        bool corner_again = false;  // fix-king-dodongo-roll-hits-0152: made ours after his roll: BoardPut::corner to come
        bool close_after_stun = false;  // ... made ours by our own hit in his stun: BoardPut::close once it is over
        // Row 222: per slot, the owner's move (verb) the copy's own AI last asked itself, and the step it did.
        std::map<std::int32_t, std::pair<std::int32_t, std::uint64_t>> own_moves;
        // fix-enemy-late-move-busy-0141: per slot, the newest ask of its own AI the game ran (verb, step): a copy's
        // with no owner's state, in its own time or the row-222 repeat, or every one of ours (not our caller's).
        std::map<std::int32_t, std::pair<std::int32_t, std::uint64_t>> game_asks;
        // fix-enemy-late-move-busy-residual-0142: per slot, the newest request of ours the game took here (verb, step,
        // and whether it was one of its own late moves): our late moves, the owner's moves put in, its move started
        // over as ours, and the ask its brain verb set by our call makes inside that call (none reach game_asks). With
        // the step a late move was answered busy (not asked again in that step) and how often in a row.
        struct OursTook {
            std::int32_t verb = 0;
            std::uint64_t step = 0;
            bool late = false;
        };
        std::map<std::int32_t, OursTook> ours_took;
        std::uint64_t late_busy_step = ~std::uint64_t{0};
        int late_busy_asks = 0;
        // fix-enemy-late-move-busy-r2-0152: the step its front late move began to wait for its slot (LateHeld).
        std::optional<std::uint64_t> late_held_since = std::nullopt;
        // Per slot, the move its own AI last asked as a copy and was not held (PlanMadeOurs's own_ask_same, every
        // boss, row 361; Twinrova hand-over: own_ask_other), and the own start held now (OnActionVerb's answer): its slot, verb, first step, asks again.
        std::map<std::int32_t, std::int32_t> own_last_verb;
        struct StartHold {
            std::int32_t slot = 0;
            std::int32_t verb = 0;
            std::uint64_t since = 0;
            std::uint64_t asked = 0;  // the step of its AI's last ask of it
            std::uint64_t asks = 0;
            bool capped = false;
        };
        std::optional<StartHold> start_hold;
        // boss-3p G1: what the walk read of it last (Publish), for EndSession's made-ours plan; `released`: kept by
        // EndSession until its one re-choice or restart is made (since `released_at`), then forgotten.
        std::string seen_animation;
        std::string owner_animation;  // a copy's: its owner's newest (Boss::owner_animation), kept for its take-over
        std::optional<bool> seen_attacking;
        std::optional<coop::protocol::Vec3> seen_position;  // build-twinrova-idle-2-0144 B2 (StateLine)
        bool released = false;
        std::uint64_t released_at = 0;
        // B3 (design-b3-skulltula 3.2): owner: our own game's last ask in each action slot since this entry became ours
        // (its move and variation; mine.action before that is the old owner's state, a move our game never asked: our
        // first ask in a slot is always a change). fix-boss-change-window-0144: per slot, as the game keeps one request
        // per slot (main+0xcb9c0): a boss running moves in two slots at once (Ganon's main + sub, action verbs
        // "41 134 0 0 0") asks both every frame; compared with the last ask of any slot each was a change, ~10 a
        // sample, more than kMaxBossChanges: its copies never joined the stream and started again every sample.
        struct SlotAsk {
            BossAction action;
            std::optional<std::string> variant;
            // repeat-window: this ask's seq in mine.recent when it is a moved repeat (IsMovedRepeat; 0: a start or our
            // first ask, never replaced): the next one replaces it, so 8 moved places do not push the start out.
            std::uint32_t moved_seq = 0;
        };
        std::map<std::int32_t, SlotAsk> mine_slot_asks;
        // ganondorf-hang-0153 (JudgeReaction): the step our boss's AI first asked its hit reaction, in a row since;
        // the last such step; whether those asks are its Provoke now; and its last bigger reaction (a down) with the step it was asked.
        std::optional<std::uint64_t> reaction_since;
        std::uint64_t reaction_last = 0;
        bool reaction_swapped = false;
        std::int32_t down_verb = 0;
        std::uint64_t down_asked = 0;
        // B3 (3.3): copy: the game took put_action (its answer); the heal's asks of it for wanted->seq heal_seq, and
        // the step it may ask next.
        bool put_taken = false;
        int heal_tries = 0;
        std::uint32_t heal_seq = 0;
        std::uint64_t heal_step = 0;
        // fix-enemy-move-heal-residual-0142: the other verb its slot ran at a heal's try, the step it was first seen
        // there, and whether the heal waits for it to end (HealHeld).
        std::int32_t heal_held_verb = -1;
        std::uint64_t heal_held_since = 0;
        bool heal_waiting = false;
        // fix-enemy-verb233-residual-0152: why HealHeld last let a try go (its give-up line says it: the logs of rows
        // 2056-2099 could not tell a free record answered busy from a hold that ended or was never seen).
        const char* heal_let_go = "not asked";
        // design-copy-no-node-ask-0142: copy: the step its owner's move first waited for a node (never reset: the
        // grace is once per entry), and whether its first node-0 ask was noted.
        std::optional<std::uint64_t> wait_since;
        bool no_node_noted = false;
        // build-enemy-copy-asleep-0145: copy: whether our game updates it (Boss::awake, Publish), its actor state and
        // distance to our Link (the line), and whether it slept since its last step awake (the wake's resync).
        bool awake = true;
        std::optional<std::uint32_t> actor_state;
        std::optional<float> apart;
        SleepRead sleep;  // build-enemy-copy-awake-p0a-0145 (the line)
        bool slept = false;
        // fix-enemy-verb233-cause-0153: its own game asked its far-distance move (addr::kVerbModelOnlyLod) and its slot
        // has not been read past it yet. A copy: the owner's move is asked again once it runs it (LodRan); with no
        // owner's move of that slot its AI's own ask runs (OnActionVerb).
        bool lod_ran = false;
    };
    void NoteLodAsk(Entry& e);  // fix-enemy-verb233-cause-0153: the game's far-distance move, its own (OnActionVerb)
    // The same, StepOne: whether the owner's put move waits for that move (its request not applied yet, or the owner's
    // move queued again because the slot runs it).
    bool LodRan(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e);
    static bool OwnerMainMove(const Entry& e);  // the owner's move now is one of that move's slot (addr::kLodSlot)
    static void QueueMoveNow(Entry& e);  // the owner's move now, in its variation and places, at the queue's end
    void EndStartHold(Entry& e, const char* why);  // (says the hold's asks again; clears it)
    void CopyAsleep(Entry& e);  // build-enemy-copy-asleep-0145: a copy our game does not update: nothing asked (StepOne)
    // design-boss-takeover-stuck-0153 P3: its take-over watch runs: within kTakeoverWatchSteps, or past them while a hold
    // it entered as ours inside them goes on.
    bool TakeoverWatched(const Entry& e) const;
    // fix-pr-511-handover-r3-0152: a boss whose fight runs, its brain (`brain`) in the wait for a new target.
    static bool LostFight(const Entry& e, std::optional<std::int32_t> brain, std::string_view animation);
    void OldTargetWatch(CoopPuppet::Guest& guest, Entry& e, std::int32_t brain);  // fix-stalfos-stops-for-good-0152
    void StillWatch(Entry& e, const Boss& b, bool member_waits, bool standby);  // P1c: the take-over and idle stuck watch (Publish)
    // design-boss-takeover-stuck-0153 P0: "; plan <name>, <n> late, ..." inside the stuck line's brackets (the reports'
    // tally leaves it out, problem_report.py fingerprint; short: a report keeps 300 characters of a line).
    std::string TakeoverProof(const Entry& e, const Boss& b, std::uint64_t held_since) const;
    void CopiedMoveWatch(Entry& e, const Boss& b);  // build-twinrova-midbeam-0144: a sister's copied move (Publish)
    // fix-twinrova-hostquit-koume-hangs-0144 F1: a sister's after-attack verb armed before her re-choice ('beam': the
    // take-over's attack verb, -1 none), ended when her animation leaves 'animation' (Publish), due this frame (Step).
    void ArmAfterAttack(Entry& e, std::string_view animation, std::int32_t beam);
    void AfterAttackWatch(Entry& e, const Boss& b);
    bool AfterAttackDue(Entry& e);
    void ThroneWatch(Entry& e, const Boss& b);  // design-boss-softlocks-0144 P3 (Publish)
    // ganondorf-hang-0153: what becomes of our own boss's ask of a hit reaction that would never end (its animation is
    // not in its table: CoopObjects::ReactionNeverEnds). Past its down it is asked as its Provoke, a move of its own
    // that ends, and so are the repeats its AI asks every frame (they would put the reaction in after it); the copies
    // are sent the Provoke. A reaction let in while the animation still named the down is swapped once it was
    // asked kReactionStuckSteps in a row with no other move between. While its down is just beginning (kDownBeginSteps),
    // or with no way to change the request, it is left out and answered taken. The hit's damage step has run by then:
    // its flash, sparks, sound and life stay. While a knock-down we asked is taken and its fall not seen yet, the ask
    // goes to the game as the fall's own repeat instead (knock_fall): left out, nothing would run his fall on.
    enum class Reaction : std::uint8_t { runs, swapped_first, swapped, left_out, knock_fall };
    static constexpr std::uint64_t kReactionStuckSteps = 180;
    static constexpr std::uint64_t kDownBeginSteps = 3;
    Reaction JudgeReaction(Entry& e, const Request& request, bool changed, bool can_swap, bool can_repeat);
    void Hold(Entry& e, const Boss& b, bool member_waits, std::uint64_t stall_steps = kStallSteps,
              int max_rechoices = kMaxStallRechoices);   // the owner's stall check (Publish)
    // build-twinrova-sisters-idle-0144 P1: a sister made ours mid-fight gets her lock clear queued (lock_clears_), her
    // re-choice waiting for it (Publish, EndSession, PlanAfterEvent: one rule).
    void GiveBackPlay(Entry& e, std::string_view name, std::uint64_t actor);  // (a resumed boss: NoteRefusedPlay)
    void QueueLockClear(Entry& e, std::string_view name, std::uint64_t actor);
    // NEXT2-158 step 3 (coop_morpha_ride.h): Morpha made ours has her ride records settled at her first Step, before
    // her AI chooses; our Morpha in a ride that cannot start is the last net's.
    void ArmRideSettle(Entry& e, std::string_view name);
    void KeepForRide(Entry& e, std::uint64_t bsa, std::map<std::uint64_t, Entry>& kept);  // EndSession: no other call left
    void MorphaRide(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e);
    // fix-boss-takeover-edges-0145 (2): Entry::event_plan's plan, once, when our event and its after-time are over.
    void PlanAfterEvent(Entry& e, const Boss& b);
    void Fall(Entry& e, const Boss& b);   // row 178's fall guard (Publish; a boss, owner or copy: its start)
    bool OwnTime(const Entry& e) const;   // the copy's own changes run now
    // fix-enemy-move-not-taken-0141: the front change is an owner's move for the slot answered busy (row 211): it goes
    // in again this frame, so the copy's own repeat of the put move waits.
    bool OwnerMoveWaits(const Entry& e, std::int32_t slot) const;
    // fix-phantom-guest-invisible-0152 (kAppearVerb): the copy's show: one ask a frame (true: `call` is made).
    bool ShowStep(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e, std::uint64_t main_base,
                  std::optional<CoopPuppet::Call>& call);
    void ShowAnswer(Entry& e, std::uint64_t result);
    void EndShow(Entry& e, bool shown);  // (the owner's move goes in again after a show of ours)
    // fix-boss-hits-one-player-0153 (StunOpenMs): the owner's stun asked on in our copy, one ask a frame.
    bool StunStep(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e, std::uint64_t main_base,
                  std::optional<CoopPuppet::Call>& call);
    void EndStun(Entry& e, std::string_view why);
    // fix-phantom-ganon-paintings-0153: read only: whether our copy still sits on his horse once the paintings are over.
    void NoteRide(CoopPuppet::Guest& guest, Entry& e, std::int32_t brain);
    // fix-enemy-move-not-taken-0141: the asked front move is put_action in its variation (no new start, or the state
    // now) and the copy's own AI asked it on this frame or the last (own_moves): the game runs it.
    bool OwnRunsDue(const Entry& e) const;
    // ... the asked front move is put_action in its variation, no new start (the part of OwnRunsDue without own_moves).
    bool PutStateDue(const Entry& e) const;
    // P7. RunsReaction: its own AI's ask runs now. HitStep: true: the owner's changes wait this step.
    bool RunsReaction(Entry& e, std::int32_t slot, std::int32_t verb, std::uint64_t node, bool changed);
    bool HitStep(Entry& e);
    void CloseHit(Entry& e);
    void KeepPlaying() const;  // (ThePlaying: only copies in this table)
    bool OwnWindow(const Entry& e) const; // ... because of an after-time (own_until), not the event/death
    bool LeavesPlace(const Entry& e) const;  // its place is its own now (our event, its death, own_until)
    static void AskMove(Entry& e, std::int32_t verb);  // TestMove, KnockDown
    void ArmKnock(Entry& e);  // fix-phantom-return-stall-0152 (Entry::knock_waits)
    // fix-phantom-return-fall-r2-0152: who holds the slot of a refused knock-down ask, for its log line.
    std::string KnockHolder(CoopPuppet::Guest& guest, std::uint64_t bsa, const Entry& e) const;
    static void EndKnock(Entry& e);  // ... over: its death, another game's now, or a move of another cause to start over
    void SetRestart(Entry& e);            // row 178: its put move starts over as ours (Publish, EndSession)
    void Keep(Entry& e, std::variant<BossBrain, BossAction> what);
    void MakeLate(Entry& e);              // its skipped ones of the last kLookBackSteps, to make
    void MakeLateSince(Entry& e, std::uint64_t since);  // phase 6: its skipped ones since `since` (kLookBackSteps)
    std::optional<CoopPuppet::Call> Ask(CoopPuppet::Guest& guest, Entry& e, std::uint64_t bsa,
                                        const std::variant<BossBrain, BossAction>& what, std::uint64_t main_base,
                                        bool* made);
    void Record(Entry& e, std::variant<BossBrain, BossAction> what);
    void Resync(Entry& e, const BossBsa& state);
    // Row 222 part 2: `ask` named with the owner's variation: not known: as it is (the copy's own AI's, AskFor);
    // "": no plug (the plain command); a name: its string in one of our name pools (written once, never moved).
    // true: every pool is full: allocate another (PoolCall) and ask again. Past kMaxVariantPools, or a write that
    // fails, leaves `ask` as it is. Counted. Needs block_.
    bool WithVariant(CoopPuppet::Guest& guest, const std::optional<std::string>& variant, OwnAsk& ask);
    std::uint64_t SlotAt(std::size_t slot) const;                       // name slot -> its address in pools_
    std::optional<CoopPuppet::Call> PoolCall(std::uint64_t main_base);  // the game's malloc for one more pool
    std::vector<std::string> pool_;     // the names in our pools, by slot (cleared with block_)
    std::vector<std::uint64_t> pools_;  // each pool's first slot: block_ + kRequestSize, then allocated ones
    Entry* Find(std::uint64_t bsa);
    Entry* FindActor(std::uint64_t actor);
    const Entry* FindActor(std::uint64_t actor) const;
    // Row 177 review: a brain change may change the action sequence whose AI nodes the kept own asks name: the
    // asks of one brain verb are not used in another (but for own_node, named when a verb has none of its own yet). A brain change puts the asks away under the verb they were
    // learnt in and takes out those of the new verb (none: the copy's next own asks fill them). Back in a verb, its
    // asks are named again: the game keeps a brain verb's nodes (lane run NEXT48: the same Attack node before and
    // after; forgetting them put the copy's next Attack_R in through another move's node, no bullet). A role change
    // keeps them (all learnt as a copy: the owner learns none; NEXT29, NEXT36b).
    // Called with the verb the game says it is in: at each step and at each own ask (OnActionVerb's `brain`), so a
    // change of the copy's own (its own time, an event, before an owner's state) counts as the owner's do.
    void SwitchOwnAsks(Entry& e, std::int32_t to);
    static void LearnOwnAsk(Entry& e, const Request& request, const std::optional<std::string>& plug_name);
    void Note(std::string line);
    // Row 177's log: one line when the stream's kind changes (the last kind's run length with it), capped.
    void Stream(Entry& e, std::string kind);
    // feint-test-log-0153: one line per move that has a named variation (a feint) and per plain start of that same move
    // after it, with the owner's seq: "variation sent" in the owner's log, "variation put in" in a copy's. The same seq
    // names the same move in both games, so two logs show whether both ran the swing or the feint. Plain starts in a
    // row have one line (the next named one says how many more came); capped (kMaxVariationNotes).
    void NoteVariation(Entry& e, std::int32_t verb, const std::string& variant, std::uint32_t seq,
                       std::string_view what);
    std::set<std::pair<std::string, std::int32_t>> named_moves_;  // (kind, verb) seen with a name
    std::uint64_t variation_notes_ = 0;
    std::uint64_t stream_notes_ = 0;
    // meg-wipe-0153: Meg's brain and action verb (her doubles have no BSA), a line per change for 10 s after each way home.
    void WatchMegVerbs(CoopPuppet::Guest& guest);
    static constexpr std::uint64_t kMegWatchSteps = 600;
    std::uint64_t meg_watch_from_ = 0;
    std::uint64_t meg_watch_until_ = 0;
    std::uint64_t meg_watch_notes_ = 0;
    std::uint64_t hold_notes_ = 0;  // the start holds' lines (at most kMaxStreamNotes)
    std::vector<std::string> lod_kinds_;     // fix-enemy-verb233-cause-0153: kinds said "not synced" once (per session)
    std::vector<std::string> asleep_kinds_;  // build-enemy-copy-asleep-0145: kinds said asleep once (per session)
    std::vector<std::string> present_kinds_;  // build-enemy-copy-awake-p0c-0145: kinds said present, not updated (same)
    RequestsReader requests_reader_ = nullptr;  // build-enemy-copy-awake-p2-0145 (SetRequestsReader)
    std::vector<std::string> update_held_kinds_;  // fix-enemy-heal-hold-verb40-0144: kinds said once

    mutable std::mutex mutex_;
    std::map<std::uint64_t, Entry> by_bsa_;
    bool brain_on_ = false;
    bool hit_window_on_ = false;  // P7
    bool actions_on_ = false;
    bool turns_ = false;
    bool takeover_watch_ = true;   // (design-boss-owner-model-0144 P1c: SetTakeoverWatch)
    bool held_from_first_ = true;  // (enemy-sync phase 2: SetHeldFromFirst)
    bool mirror_ = true;           // (design-150-darklink-mirror-0141: SetMirror)
    std::string our_unfit_;        // (phase 2: SetOurUnfit)
    bool unfit_gate_ = true;       // (phase 2: SetUnfitGate)
    // Row 524 (design-fix-523 3.3): the highest seq any entry of ours has held. A re-made entry of ours goes on above
    // it, so a copy that lived through our entry's absence never holds a higher seq of us. Never cleared (not by
    // EndSession, a new game or Reset): a seq that only rises is harmless.
    std::uint32_t seq_high_ = 0;
    bool event_ = false;           // our game runs an event (SetEvent); each entry's own: Entry::event_held
    std::uint64_t event_since_ = 0;  // the step the event began (kEventSettleSteps)
    std::uint64_t event_steps_ = 0;  // fix-boss-takeover-edges-0145 (2): how long the last event that ended ran
    std::uint64_t event_ended_ = 0;  // ... and the step it ended
    bool event_all_ = true;          // the last SetEvent held every entry (no keeps_running)
    std::vector<std::string> dying_;  // the bodies whose death has begun (SetDying)
    bool Dying(std::string_view name) const;
    static bool FightRuns(const Entry& e, bool not_begun);
    std::vector<std::uint64_t> lock_clears_;  // (TakeLockClears)
    std::vector<BoardPut> board_puts_;        // (TakeBoardPuts)
    std::vector<StartPlay> start_plays_;  // (TakeStartPlays)
    std::uint64_t sister_attacks_ = 0;        // (TakeSisterAttackStarts)
    std::vector<std::string> not_begun_;  // the bodies whose fight has not begun here (SetNotBegun)
    bool NotBegun(std::string_view name) const;
    std::vector<std::uint64_t> parts_dying_;  // fix-discord-u16-b1 (SetPartsDying)
    bool PartDying(const Entry& e) const;
    // (StepOne: true while the copy's owner changes wait; `now` its brain verb read this step, if `read`)
    bool HoldsForParts(Entry& e, bool read, std::int32_t now);
    void Release(std::uint64_t component);  // its held_life_ slot: let die
    std::uint64_t steps_ = 0;      // Step calls (game frames)
    std::function<std::uint64_t()> clock_ms_;  // SetClock (none: the steady clock)
    std::uint64_t step_at_ms_ = 0;  // when the last step was (0: none yet)
    std::uint64_t step_ms_ = 0;     // how long ago the step before this one was, kRideStepMaxMs at most
    struct ShotEnd {
        coop::protocol::Vec3 at{};
        std::uint64_t step = 0;
    };
    std::deque<ShotEnd> shot_ends_;  // NoteOwnShotEnd's, newest last
    // The copy whose call Step made last: the next Step looks from the one after it, so one copy with a change
    // every frame never keeps the others waiting (dozens of plain enemies share the one call a frame).
    std::uint64_t served_ = 0;
    std::vector<std::uint64_t> wants_;  // (TakeOwnWants)
    std::vector<std::uint64_t> finds_;  // (TakeOwnFinds)
    void NoteFind(const Entry& e);
    // rca-brain-root-null-c9a58-0144: true (counted, said once per entry) when `verb` is no verb a set of ours may put.
    bool RefuseBrain(Entry& e, std::int32_t verb, const char* what);
    std::vector<std::pair<std::uint64_t, coop::protocol::Vec3>> returns_;  // (TakeReturns)
    // One entry's turn in Step. True: Step ends with `call` (a call, or none while the block is asked).
    bool StepOne(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e, std::uint64_t main_base,
                 std::optional<CoopPuppet::Call>& call);
    Counts counts_{};
    // B3 (design-b3-skulltula 3.4): asks made for a BSA with no entry yet, in order (its brain verb as the wrap passed
    // it, the request, its plug name), with the step of the newest; fed to the entry added as a copy (Publish).
    struct EarlyAsk {
        std::optional<std::int32_t> brain;
        Request request{};
        std::optional<std::string> plug_name;
    };
    struct EarlyAsks {
        std::uint64_t step = 0;
        std::deque<EarlyAsk> asks;
    };
    std::map<std::uint64_t, EarlyAsks> early_;
    void KeepEarly(std::uint64_t bsa, const Request& request, const std::optional<std::string>& plug_name,
                   std::optional<std::int32_t> brain);
    std::vector<std::string> notes_;
    // The Life components HeldLifeStep reads (Publish writes, any thread
    // reads): a copy's held one, or its owner's died (`kReleased` bit: let die,
    // counted once). 0: free.
    static constexpr std::uint64_t kReleased = 1;
    std::array<std::atomic<std::uint64_t>, kMaxHeld> held_life_{};
    std::atomic<std::uint64_t> life_held_{0};
    std::atomic<std::uint64_t> life_killed_{0};
    std::atomic<std::uint64_t> life_finished_{0};
    // The Life components of copies whose death has begun (SetDying; kept when the owner's dead remove takes
    // the boss off the walk's owned list, until the dying list empties). Their Life step ends them: the owner's
    // death is the boss's, whatever their own game's damage rules let through (player report #105).
    std::array<std::atomic<std::uint64_t>, kMaxHeld> dying_life_{};
    void AddDyingLife(std::uint64_t component);
    // The caller's state (frame thread only).
    std::uint64_t block_ = 0;      // our request in guest memory (kRequestSize)
    std::uint64_t main_base_ = 0;  // the game the block belongs to
    bool allocating_ = false;
    enum class Pending : std::uint8_t { none, malloc, pool, brain, action, late, rechoose, restart, after_attack, show, given, stun } pending_ = Pending::none;
    // Row 190: the game's answer to an action request of ours (counted; the first few said).
    void NoteAnswer(const char* what, std::uint64_t result, bool is_action, const std::string& facts = {});
    std::uint64_t pending_bsa_ = 0;  // the copy whose change pending_ is (brain, action, late)
    bool pending_stand_ = false;     // design-boss-softlocks-0144 P3: pending_ (rechoose) is ThroneWatch's stand-up
    std::int32_t pending_verb_ = 0;  // meg-wipe-0153: the verb Pending::rechoose sets
    // pending_bsa_'s asked change: out of its queue (made) or asked again; late_ran: a late move the game ran
    // (taken, or its AI's same ask of that frame), the only kind that sets own_action_ran.
    void Made(bool made, bool late_ran = true);
    void NoteGameAsk(Entry& e, const Request& request);  // its AI's ask the game runs: game_asks
    // fix-enemy-move-heal-residual-0142: a heal's try is due: true while the move holding its slot runs on (wait).
    bool HealHeld(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e);
    // fix-enemy-late-move-busy-r2-0152: action slot `slot` took a request (addr::kRecordTookRequest) and its game does
    // not update the enemy now (CopyAwake on its actor as it is now, ours or a copy): every ask is answered busy.
    bool SlotStopped(CoopPuppet::Guest& guest, std::uint64_t bsa, std::int32_t slot) const;
    // Whether the front late move waits (nothing asked, no try of kBusyAsks spent): only the enemy's own update frees
    // its slot, and our steps go on without it (asleep, a far model, a pause of its update after a hit), so tries
    // counted in steps were all spent on one old request. Not waiting when the busy answer decides the move
    // (Pending::late: our request of this step, its AI's ask of this or the last one). No end while SlotStopped.
    bool LateHeld(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e);
    std::string HealGiveUpFacts(CoopPuppet::Guest& guest, std::uint64_t bsa, const Entry& e) const;  // (its give-up line)
};

Table& TheTable();

} // namespace CoopBossNative
