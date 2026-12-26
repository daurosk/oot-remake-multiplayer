#pragma once

// Object messages: presence, ownership, samples, bosses, damage, groups, drops.
// One area of messages.hpp (docs/protocol.md): include the areas a file reads; messages.hpp holds them all
// plus MessageType and the Message variant, so a new message rebuilds only its area's readers and the codec's.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/messages/base.hpp"
#include "coop/protocol/messages/player.hpp"  // (PoseBone: OBJECT_POSE)

namespace coop::protocol {

// ---------------------------------------------------------------- objects
// Shared enemies and projectiles (docs/objects.md, docs/protocol.md "Objects").

enum class ObjectKind : std::uint8_t {
  placed = 0,  // value is the placement hash; maker is 0
  made = 1,    // value is the maker's own counter; maker is 1 to 4
};

// 10 bytes on the wire: u8 kind, u8 maker, u64 value.
struct ObjectId {
  ObjectKind kind = ObjectKind::placed;
  std::uint8_t maker = 0;
  std::uint64_t value = 0;
  auto operator<=>(const ObjectId&) const = default;
  bool operator==(const ObjectId&) const = default;
};

// OBJECT_SAMPLE component ids. 1 to 4 and 7 are laid out as in PLAYER_SAMPLE.
enum class ObjectComponent : std::uint16_t {
  time = 1,
  position = 2,
  velocity = 3,
  rotation = 4,
  animation = 7,
  life = 16,
  fuse = 17,
  state = 18,
  slots = 19,  // protocol 10, issue 150: a boss's other AS slots (below)
  bsa = 20,    // native boss sync: a boss's brain and action verbs (BossBsa below)
  hit = 21,    // protocol 14: the hit the owner's game took (ObjectHit below)
  strike = 22,  // row 230: a Redead's or Gibdo's scream that froze the owner's Link (ObjectStrike below)
  orders = 23,  // protocol 16, row 222: the battle manager's orders this enemy took (BossOrders below)
  variants = 24,  // row 222 part 2: the variation (plug name) of the owner's boss actions (BossVariants below)
  // 25-28: protocol 18, sync plan S1, keyed values (KeyedValues below) the server keeps and merges for every object
  // without knowing what they mean.
  brain = 25,   // an actor's AI blackboard keys, by the hash of the game's key name (sync plan S2: row 149 and on)
  plugs = 26,   // a room's plugs: switches, torches, block seats, held floor switches (sync plan S4)
  clocks = 27,  // a room's platform clocks: mover words on the server clock (sync plan S4)
  events = 28,  // a room's running gimmick events, with their start time (sync plan S4/S6)
  shots = 29,   // Twinrova hand-over: the owner's boss's bullets awake now (BossShots below)
  shooter = 30,  // rows 222, 286: the calls a boss part's Shooter took on its owner's game (BossShooterCalls below)
  look = 31,     // row 344: how the owner's game draws its model now (ObjectLook below)
  // design-boss-part-targets S4 (0.14.1): a group root's orders to each of its parts, in the root's samples
  // (BossPartOrders below). The first id over 31: read_object_state's seen mask is 64 bits wide.
  part_orders = 32,
  // 33 is kept for ocarina-songs-p1. design-enemy-status-looks P1 (protocol 27): its bad condition (StatusLook below).
  status = 34,
  // design-boss-target-steer-0142 phase 1: who a steered boss goes at, and its hits on other players' real-Player
  // copies in its owner's game (BossAim below). An older reader skips it by its length: no version change.
  aim = 35,
  // design-boss-event-flag-0142 P1: the owner's boss asked for a scene of its own (its rise count, BossAskMark).
  ask = 36,
  // design-child-ids-0142 phase 1: a made child's place in its maker's ActorHolder (ObjectSlot below), on its
  // OBJECT_SPAWN only. Older builds skip it by its length.
  slot = 37,
  // design-boss-owner-model-0144 P2: the owner's boss's "takes no hit now" (object_guard bits, one byte). Older builds
  // skip it by its length (no version change); an older server drops it (its copies then take hits as before).
  guard = 38,
  // design-ganon-copy-shots-0144: what a copy needs to build the params of the shooter calls (30) itself
  // (BossShooterBodies below). Older builds skip it by its length (no version change).
  shooter_body = 39,
  // design-trial-weapon-looks-0144 P5: a player's shot or thrown thing (or an effect row's made actor) wears its
  // owner's Trial weapon look: u8, bits 0-1 element (0 none, 1 frost, 2 flame, 3 storm), bit 2 Edge, bit 3 Powder
  // (as PLAYER_EQUIP 19's 4 bits a slot); others refused. Older builds skip it by its length (no version change).
  shot_look = 40,
  // design-boss-copy-smooth-0151 S1 (protocol 28): a boss's (or part's) play count per AS slot: u8 count (1 to
  // 1 + kMaxObjectSlots), then u8 each, slot 0 first, then one for each entry of component `slots` in its order. A
  // count moves when its owner's slot plays (a new name, or the same name again), so a copy plays the owner's
  // repeat of the same animation once and never one the owner did not make. Older builds skip it by its length.
  anim_plays = 41,
  // fix-boss-target-t2-0151 (protocol 28): the game's own kind of each `aim` hit (35) that has one: u8 count (1 to
  // kMaxBossAimHits), then per hit u32 seq (one of component 35's, rising) and kStrikeKindWords x u32, the hit
  // record's kind words (as `strike`). Sent only with `aim`; a hit without an entry has no kind (its game's plain
  // hurt). Older builds skip it by its length.
  aim_kinds = 42,
  // fix-twinrova-beam: where the owner's boss turns its look-IK bones (BossLookIk).
  look_ik = 45,
  // fix-brain-root-null-c9a58-0152: which enemy its owner's game has at this placed id: u32 ActorKind of its actor name
  // (never 0). A placed id is the placement's hash alone, and a game with other enemies there (a randomizer seed or a
  // mod on one side only) took this one's moves: a brain verb its own AI has no case for is a crash. A copy of another
  // kind takes nothing (CoopObjects::Sync, docs/objects.md). Older builds skip it by its length.
  actor = 43,
  // A boss's final rally volley: who has sent a ball back (ObjectState::rally_done). Older builds skip it by its
  // length (no version change).
  rally_done = 44,
  // fix-twinrova-field: the ice or fire the owner's boss's shots left on the floor (ShotFields below). 46 to 50 are
  // taken by other branches. Older builds skip it by its length (no version change).
  shot_fields = 51,
};

// Component 43's value: FNV-1a (32 bits) of the actor name, never 0.
constexpr std::uint32_t ActorKind(std::string_view name) {
  std::uint32_t h = 2166136261u;
  for (const char c : name) h = (h ^ static_cast<std::uint8_t>(c)) * 16777619u;
  return h != 0 ? h : 1;
}

struct ObjectLife {
  std::int32_t life = 0;
  std::int32_t max = 0;
  bool operator==(const ObjectLife&) const = default;
};

// design-boss-owner-model-0144 P2 (component 38): the owner's boss as its own game judges hits on it now.
namespace object_guard {
// Its game takes no hit on it now: an invincibility, or every rigid body in no-hit mode (CoopBossNative::HitGuard).
// Said only: a copy never acts on it (fix-boss-copy-nonleader-0151, below).
inline constexpr std::uint8_t takes_no_hit = 1u << 0;
// fix-boss-copy-nonleader-0151: every rigid body of it in no-hit mode (its game turned its contact off:
// CoopBossNative::HitGuard::NoContact). The one bit a copy follows (CoopBossGuard). An invincibility alone is not
// it: that game's damage step refuses the life, but its bodies still meet a reflected beam or ball, a boomerang, a
// seed in an eye, a bomb in a mouth, and that contact is what opens a boss. Copies held without contact for every
// invincibility (0.15.0) left a non-leader unable to open any boss but Dark Link. An older owner sends bit 0 only:
// its copies are then never held (as before P2).
inline constexpr std::uint8_t bodies_no_hit = 1u << 1;
}  // namespace object_guard

namespace object_state {
inline constexpr std::uint8_t in_fight = 1u << 0;
inline constexpr std::uint8_t held = 1u << 1;
inline constexpr std::uint8_t asleep = 1u << 2;
// S2 (event-owner-0116): its owner's own Link's event binds it (a talk, a
// cutscene the owner's game plays with it). A copy of an actor with its own
// game logic (an Enemy_: a Deku Scrub) then keeps that logic; only the
// event's result reaches it (its flags). An older build ignores the bit.
inline constexpr std::uint8_t in_event = 1u << 3;
// Boss turns (0.11.8): the owner's enemy is in an attack, read from its game's own action verb attribute Attack
// (the attributes of its BSA's current action verbs, as the game's own method main+0x507be0 reads them). The server
// hands the enemy to the next player at an attack end (Session::next_turn). An older build ignores the bit.
inline constexpr std::uint8_t attacking = 1u << 4;
// The sender reads attacks (the bit above means something): set on every sample of an enemy whose BSA it reads.
// Turns only for enemies whose owner sets it, so an older owner's boss keeps its one owner.
inline constexpr std::uint8_t attack_read = 1u << 5;
// design-boss-part-targets 6a (protocol 25): on a group root's samples, its owner's game has a joined order out to
// its parts (Bongo Bongo's two-hand order, the clap: both hands must run in one game). The server then gives every
// own part of that root (object_group::own_owner) to the root's owner and holds the parts' rotation until the bit is
// gone and no part is mid-attack (server/boss_parts.hpp). An older server ignores the bit (no join).
inline constexpr std::uint8_t parts_join = 1u << 6;
}  // namespace object_state

// Issue 150 (protocol 10): one more AS slot of the owner's actor than slot 0
// (Gohma's eye guard and eyelids play on their own slots). slot is 1 or more
// and below 32; no slot twice. An empty name: the slot plays nothing.
struct SlotAnimation {
  std::uint8_t slot = 1;
  Animation animation;
  bool operator==(const SlotAnimation&) const = default;
};
inline constexpr std::size_t kMaxObjectSlots = 8;
inline constexpr std::uint8_t kMaxSlotIndex = 31;

// Native boss sync (docs/dungeons-boss.md, "Native boss sync"): what the
// owner's game did to a boss's BSA component (the game's brain and action
// verbs), so the other games do the same to their copy through the game's own
// functions. An optional component: an older build skips it.
// - A change is one call of the owner's game: a brain verb set (verb, force)
//   or an action verb request. seq counts them for this boss, from 1.
// - recent holds the newest kMaxBossChanges changes, oldest first, in every
//   sample, so a lost sample loses none and a copy makes every change once,
//   in the owner's order.
//   A move asked again with only its places moved replaces the one before it
//   (a new seq, the older entry gone): a gap in the seqs is no lost change.
// - brain_verb and action are the state now (the verb the owner's boss has,
//   the last action asked): where a copy starts (it joined, the owner
//   changed, or it missed more than recent holds), and what it is put back
//   to when it differs for long.
struct BossAction {
  std::int32_t verb = 0;
  std::int32_t slot = 0;
  std::uint16_t flags = 0;
  // The request's three places (target, look-at, a third), each optional
  // (the game marks a missing one NaN), and its pair of extra values.
  std::array<std::optional<Vec3>, 3> places{};
  std::optional<std::array<float, 2>> extra;
  bool changed = true;  // the game's own "the verb changed" argument
  bool operator==(const BossAction&) const = default;
};
struct BossBrain {
  std::int32_t verb = 0;
  bool force = false;
  bool operator==(const BossBrain&) const = default;
};
struct BossChange {
  std::uint32_t seq = 0;
  std::variant<BossBrain, BossAction> what;
  bool operator==(const BossChange&) const = default;
};
inline constexpr std::size_t kMaxBossChanges = 8;
struct BossBsa {
  std::uint32_t seq = 0;  // the owner's changes so far (the newest one's seq)
  std::int32_t brain_verb = 0;
  std::optional<BossAction> action;
  // At most kMaxBossChanges, seqs rising by one or more, none above seq.
  std::vector<BossChange> recent;
  bool operator==(const BossBsa&) const = default;
};

// Protocol 14 (every hit shows on every screen): the incoming hit an enemy's Life component took, as the
// game's own damage step read it (Life +0x240..+0x2d8, 38 words: attacker, hit id, present, attack kind and
// its parameters, the hit's place at +0x27c, the attacker's place at +0x2a0). The sender zeroes the attacker
// pointer (words 0 and 1); the receiver puts its own attacker, a fresh hit id and its present flag in, so its
// game judges the same hit (weapon, element, place) through its own damage step. Passed on unread otherwise.
inline constexpr std::size_t kHitRecordWords = 38;
using HitRecord = std::array<std::uint32_t, kHitRecordWords>;

// Component 21: the newest hit the owner's game took on this object, sent in its samples for a short
// while after (they may be lost); seq is the owner's own hit count for it, from 1, so each is replayed once.
struct ObjectHit {
  std::uint32_t seq = 0;
  HitRecord record{};
  bool operator==(const ObjectHit&) const = default;
};

// Component 22 (row 230): the scream of a Redead or Gibdo that froze its owner's own Link (the game's
// Redead.action.sleepparalysis module sets up a sensor attack on its target: the owner's Link only, as a
// game's AI never targets a puppet). The kind words of the hit the owner's Link took (Life +0x250 up to the
// hit's place, as PvpKind below: plain values). Sent in its samples for a short while (they may be lost); seq
// is the owner's own count of them, from 1. Each other game whose own Link stands in the scream's reach
// (RedeadParam: within 5.5 m and 45 degrees of the enemy's front) takes that hit on its own Link once.
// An older reader skips it by its length: no version change.
inline constexpr std::size_t kStrikeKindWords = 11;
struct ObjectStrike {
  std::uint32_t seq = 0;
  std::array<std::uint32_t, kStrikeKindWords> kind{};
  bool operator==(const ObjectStrike&) const = default;
};

// Component 23 (protocol 16, row 222): the orders a boss part took from its game's battle manager, as the game's own
// message (Twinrova: Enemy_KotakeKoumeBattleManager tells Kotake and Koume the battle state through messages
// 0x70210000 and 0x70210001, read by ExecuteKotakeKoumeReceiveMessageProc). The owner's game sends the ones its
// part took; a copy game puts the same messages into its part (coop_boss_orders.h), so one manager decides for
// every game. `type` is the game's message type and `payload` its 0x16-byte payload, passed on unread. seq is the
// owner's own count for this part, from 1; recent holds the newest kMaxBossOrders, oldest first.
inline constexpr std::size_t kBossOrderPayload = 0x16;
inline constexpr std::size_t kMaxBossOrders = 6;
struct BossOrder {
  std::uint32_t seq = 0;
  std::uint32_t type = 0;
  std::array<std::uint8_t, kBossOrderPayload> payload{};
  bool operator==(const BossOrder&) const = default;
};
struct BossOrders {
  std::uint32_t seq = 0;  // the newest order's seq
  std::vector<BossOrder> recent;
  bool operator==(const BossOrders&) const = default;
};

// Component 32 (design-boss-part-targets S4, 0.14.1): the orders a group root's game gave each of its parts, sent in
// the ROOT's samples. The deciding game is the root's owner's, also for a part with a player of its own
// (object_group::own_owner), so a part's game takes them from the root's samples, not from the part's. `to` is the
// part's place in the root's fixed part-name list (lichii/hook/coop_objects_sync.h OrdersPartIndex), each at most
// once, and `orders` is as component 23 (same seqs: the root owner's own count for that part). Protocol 22: a game
// skips 32 by its length, but a protocol 21 server re-encodes the samples it relays and keeps without 32, so mixed
// versions are refused at HELLO. Ganondorf's floor tiles never ride here (his tiles entry stays in component 23).
inline constexpr std::size_t kMaxBossPartOrders = 8;
struct BossPartOrder {
  std::uint8_t to = 0;
  BossOrders orders;
  bool operator==(const BossPartOrder&) const = default;
};
struct BossPartOrders {
  std::vector<BossPartOrder> parts;  // at most kMaxBossPartOrders, each `to` once
  bool operator==(const BossPartOrders&) const = default;
};

// Component 24 (row 222 part 2, protocol 17: an older reader skips it by its length, but a protocol 16 server keeps
// only the components it knows in an object's last state, and a 0.11.12 copy runs its own variation): the variation of the owner's boss actions. The game asks a move with an optional plug name and runs
// the command '<verb's name>:<plug name>' (no plug: the verb's plain command), main+0xbe070: Twinrova's ranged
// attack is plain for Fire and 'Ice', '1FeintFire', ... for the others. The bsa component (20) carries no name, so a
// copy named its own last plug and could run another variation. One entry per action change in bsa's recent (its
// seq), the plug name or empty for a plain ask; recent holds the newest kMaxBossVariants, oldest first; names are
// 1 to kMaxBossVariantChars printable ASCII characters or empty.
inline constexpr std::size_t kMaxBossVariants = 8;
inline constexpr std::size_t kMaxBossVariantChars = 32;
struct BossVariant {
  std::uint32_t seq = 0;  // the action change's seq (bsa's recent)
  std::string name;       // its plug name; empty: asked with no plug
  // A named ask's places (row 222, diag run 20261123-160338: Twinrova's 'Ice' aims at the Link these name): bsa's
  // action leaves them out for an ask by plug, as older copies expect. Finite; none for a plain ask (bsa has them).
  std::array<std::optional<Vec3>, 3> places{};
  // The ask's place kind (its request's word at 0x34; the game's default 0x10), plain or named. Row 222 (run
  // 20261124-011531): the game keeps it with the move's places and each asking node sets its own (Twinrova's 121
  // node 0, another of her nodes 0x10); the owner's places put in under another kind gave the copy no shot.
  std::uint32_t kind = 0x10;
  bool operator==(const BossVariant&) const = default;
};
struct BossVariants {
  std::vector<BossVariant> recent;
  bool operator==(const BossVariants&) const = default;
};
// Whether a plug name may go on the wire (empty, or 1 to kMaxBossVariantChars printable ASCII characters).
bool ValidVariantName(std::string_view name);

// Component 30 (rows 222 and 286, protocol 18; 0.12.0 is the first release with it, so no bump): the calls a boss
// part's Shooter took on its owner's game, the game's own three verbs (prepare wakes a kept bullet, shoot fires it,
// sleep puts it back; hos_coop_boss_shooter.h). A copy runs the same calls through the same verbs
// (lichii/hook/coop_boss_shooter.h), so the owner's game decides every shot. `asked`: the record the caller asked
// (-1: the first free one); `index`: the record prepare took (else as asked). `tail` holds the params' plain words:
// kBossShooterPrepareTail for prepare, kBossShooterShootTail for shoot (the rest 0), none for sleep; on the wire
// only those bytes. seq is the owner's count for this part, from 1; recent holds the newest kMaxBossShooterCalls,
// oldest first, seqs rising, nonzero, at most `seq`. An empty list with any seq (also 0) is valid: it tells a copy
// its owner shares shots.
// Protocol 28 (design-boss-rally-0151 P-A): kind 4, reflect: the owner's game sent the shot of record (key, asked)
// back to its maker (Shooter::RequestChangeStateReflected: its own Link's return, or another player's rally_return
// DAMAGE it took); a copy asks the same of its own record, so the ball flies back on every screen. No tail.
inline constexpr std::size_t kBossShooterTail = 0x48;
inline constexpr std::size_t kBossShooterPrepareTail = 0x48;
inline constexpr std::size_t kBossShooterShootTail = 0x20;
inline constexpr std::size_t kMaxBossShooterCalls = 8;
enum class BossShooterKind : std::uint8_t { prepare = 1, shoot = 2, sleep = 3, reflect = 4 };
struct BossShooterCall {
  std::uint32_t seq = 0;
  BossShooterKind kind = BossShooterKind::prepare;
  std::uint32_t key = 0;
  std::int32_t asked = -1;
  std::int32_t index = -1;
  std::array<std::uint8_t, kBossShooterTail> tail{};
  bool operator==(const BossShooterCall&) const = default;
};
struct BossShooterCalls {
  std::uint32_t seq = 0;  // the newest call's seq (0: none yet)
  std::vector<BossShooterCall> recent;
  bool operator==(const BossShooterCalls&) const = default;
};
// The bytes of a call's tail that go on the wire.
constexpr std::size_t BossShooterTailOnWire(BossShooterKind kind) {
  return kind == BossShooterKind::prepare ? kBossShooterPrepareTail
       : kind == BossShooterKind::shoot   ? kBossShooterShootTail
                                          : 0;
}

// fix-twinrova-beam: a boss's look-IK slots that its AI gave a place (Koume's and Kotake's broom, Volvagia's head). The
// whole state each time, the ended ones too (active false), so a late joiner and a lost sample are right by the next.
inline constexpr std::size_t kMaxLookIkSlots = 4;
struct LookIkSlot {
  std::uint32_t controller = 0;     // the controller's name hash (not 0)
  std::uint32_t variation = 0;      // its parameter variation's name hash (0: none)
  std::uint32_t word = 0;           // the slot's plain word
  std::array<float, 3> at{};        // the place it looks at (the world)
  std::array<float, 3> offset{};    // added to it
  std::uint8_t index = 0;           // arbiter index (0 to 7)
  bool active = false;
  std::uint8_t mode = 0;            // ended: how (the game's own value)
  bool operator==(const LookIkSlot&) const = default;
};
struct BossLookIk {
  std::vector<LookIkSlot> slots;    // 1 to 4, one per controller and index
  bool operator==(const BossLookIk&) const = default;
};
bool ValidLookIkSlot(const LookIkSlot& s);

// Component 39 (design-ganon-copy-shots-0144, protocol 27): what differs from one node's params block to another's, for
// the prepare and shoot calls of component 30 (the same `seq`), so a copy builds the block itself
// (lichii/hook/coop_boss_shooter.h BuildPrepare, BuildShoot). `cls`: 0 a prepare, else the shoot params' class.
// `name`: a prepare's bone or socket ("": none). `plain`: a shoot's plain words from +0x1920 to its class's end (they
// hold the game's "none" NaNs: not checked). `list`: the block's overwrite list (the shot's own AI values).
inline constexpr std::size_t kMaxShooterBodyName = 63;
inline constexpr std::size_t kMaxShooterBodyValues = 12;
inline constexpr std::size_t kMaxShooterBodyValueName = 79;
inline constexpr std::size_t kMaxShooterBodyBytes = 1400;  // all of one sample's bodies on the wire
enum class ShooterValueType : std::uint8_t { s32 = 2, f32 = 3, boolean = 4, vec3 = 5 };  // the game's own numbers
struct ShooterValue {
  ShooterValueType type = ShooterValueType::s32;
  std::string name;
  std::array<std::uint8_t, 12> value{};  // ShooterValueBytes(type) of them, the rest 0
  bool operator==(const ShooterValue&) const = default;
};
struct BossShooterBody {
  std::uint32_t seq = 0;
  BossShooterKind kind = BossShooterKind::prepare;
  std::uint8_t cls = 0;  // 0 prepare; 1 OneShotShooterShoot's, 2 the ground shots' (coop_boss_shooter.h)
  std::string name;
  std::vector<std::uint8_t> plain;
  std::vector<ShooterValue> list;
  bool operator==(const BossShooterBody&) const = default;
};
struct BossShooterBodies {
  std::vector<BossShooterBody> recent;  // oldest first, seqs rising, at most kMaxBossShooterCalls
  bool operator==(const BossShooterBodies&) const = default;
};
constexpr std::size_t ShooterValueBytes(ShooterValueType t) {
  return t == ShooterValueType::vec3 ? 12 : t == ShooterValueType::boolean ? 1 : 4;
}
// The plain bytes of a kind and class (nothing: no such pair).
constexpr std::optional<std::size_t> ShooterPlainBytes(BossShooterKind kind, std::uint8_t cls) {
  if (kind == BossShooterKind::prepare && cls == 0) return 0;
  if (kind == BossShooterKind::shoot && cls == 1) return 0x1980 - 0x1920;
  if (kind == BossShooterKind::shoot && cls == 2) return 0x1998 - 0x1920;
  return std::nullopt;
}
// Whether a body may go on the wire (the limits above, printable names, finite floats in the list), and its bytes there.
bool ValidShooterBody(const BossShooterBody& b);
std::size_t ShooterBodyBytes(const BossShooterBody& b);

// Component 51 (fix-twinrova-field): the fields (`ChemicalArea`) that the shots of the owner's boss part left on the
// floor, newest last, so the copies' shots leave them at the same place (lichii/hook/coop_boss_fields.h). `seq` 0 and
// none: the owner sends them, none yet. `shot_key`, `shot_index`: the shot's record in the owner's Shooter; `tail`: the
// field's prepare params from +0x1930 (as component 30's); `shoot`: its shoot call (kind shoot, class 2, the same seq).
inline constexpr std::size_t kMaxShotFields = 3;
// `live`: the seqs of the fields still up in the owner's game, rising: a copy's ends when it leaves this list.
inline constexpr std::size_t kMaxLiveShotFields = 8;
inline constexpr std::size_t kShotFieldPlace = 0x198c - 0x1920;  // in shoot.plain: 3 x f32, the field's place
struct ShotField {
  std::uint32_t seq = 0;
  std::uint32_t shot_key = 0;
  std::int32_t shot_index = -1;
  std::array<std::uint8_t, kBossShooterTail> tail{};
  BossShooterBody shoot;
  bool operator==(const ShotField&) const = default;
};
struct ShotFields {
  std::uint32_t seq = 0;  // the newest field's seq
  std::vector<ShotField> recent;
  std::vector<std::uint32_t> live;
  bool operator==(const ShotFields&) const = default;
};
bool ValidShotField(const ShotField& f);

// Components 25-28 (protocol 18, sync plan S1): keyed values of an object (25 its AI blackboard; 26-28 a room's) (docs/protocol.md "Keyed
// values"). A key is an owner (u64: a placement hash, or 0 for the object itself) and a name (u32: Murmur3 of the
// game's own name for it: a blackboard key, a plug, a word, an event). The server keeps one merged list per component in the object's
// last state, so HANDOVER_STATE, a late player's OBJECT_SPAWN and a new owner all get every value: a full list
// replaces it, a delta changes only the keys it names (remove takes a key away). Keys rise (owner, then name), each
// once; a full list holds no remove; floats finite; at most kMaxKeyedValues, kept or sent.
inline constexpr std::size_t kMaxKeyedValues = 256;
struct KeyedRemove {
  bool operator==(const KeyedRemove&) const = default;
};
// Wire type: 0 remove, 1 s32 (a bool as 0 or 1), 2 f32, 3 vec3, 4 u64 time (server clock, microseconds).
using KeyedData = std::variant<KeyedRemove, std::int32_t, float, Vec3, std::uint64_t>;
struct KeyedValue {
  std::uint64_t owner = 0;
  std::uint32_t name = 0;
  KeyedData value = std::int32_t{0};
  bool operator==(const KeyedValue&) const = default;
};
struct KeyedValues {
  bool full = false;  // the whole list (replaces what is kept); false: a delta
  std::vector<KeyedValue> values;
  bool operator==(const KeyedValues&) const = default;
};
// kept (if any) changed by in, as a full list without removes. Keys a delta adds past kMaxKeyedValues are left out
// and counted in dropped.
KeyedValues MergeKeyed(const KeyedValues* kept, const KeyedValues& in, std::size_t& dropped);

// Row 344: how the owner's game draws the actor's model now, so the copies are drawn the same. Sent only while
// one value is not 0 (no component: all 0). On the wire: a u8 mask, then one f32 for each bit set, lowest bit
// first; a reader keeps the bits it knows and skips the others' f32s, so a later build can add values.
// - bit 0, stun: the model's stun look (the blue of a Deku Nut, boomerang or hookshot stun), the ratio the game's
//   own setter main+0x2e1e970 stores at model + 0x94 (the AI node ExecuteModelStunRatio sets it, fading it out
//   over the enemy's EnemyParam StunColorFadeTime by its StunColorIntensityCurve; its colour is SpecialFxParam's
//   StunFxColorHigh/Middle/Low).
// - bit 1, stun_shown: the value that setter stores at model + 0x9c (the ratio itself, or its curve's value
//   when the model's + 0x12a bit 6 is set).
// - bits 2-5, hurt (row 349): the model's hit flash colour, r g b and strength, the four floats at model + 0x20
//   (the AI node ExecuteSetAndCountModelDamageColor sets them through main+0x2e1d200: (1, 0, 0, 1) the red flash,
//   0 to end it; dirty bit 0x4). Sent (all four) while one is not 0.
// - bits 6-7, damage and damage_shown (row 349): the stun look's sibling, the damage look's ratio at model + 0x90
//   and the value drawn at + 0x98 (setter main+0x6323d0, dirty bit 0x4000). Sent (both) while one is not 0.
// The stun pair is always sent with the component. All eight bits are used: a further value needs a new component.
namespace object_look {
inline constexpr std::uint8_t stun = 1u << 0;
inline constexpr std::uint8_t stun_shown = 1u << 1;
inline constexpr std::uint8_t hurt = 0x3cu;  // bits 2-5: hurt[0..3]
inline constexpr std::uint8_t damage = 1u << 6;
inline constexpr std::uint8_t damage_shown = 1u << 7;
inline constexpr std::uint8_t known = 0xffu;
}  // namespace object_look
struct ObjectLook {
  float stun = 0.0f;
  float stun_shown = 0.0f;
  std::array<float, 4> hurt{};  // row 349: the hit flash (r, g, b, strength)
  float damage = 0.0f;          // row 349
  float damage_shown = 0.0f;    // row 349
  bool operator==(const ObjectLook&) const = default;
};
// Component 29 (Twinrova hand-over, no protocol bump: older builds skip it by its length): the owner's boss's
// bullets in flight. Twinrova's bullets are made once at room load and kept (state 3); her AI fires one by waking it
// (state 4, NEXT66), with no create. A copy's own AI wakes its bullets on its own time and after hand-overs in other
// windows than the owner's (NEXT49: 4 of 11): a copy knows the owner's shots by these (coop_boss_shots.h). Each: seq
// (the owner's game's own count of wakes, from 1, never back over hand-overs and rejoins), the bullet's name (1 to
// kMaxBossShotChars printable ASCII) and its place now.
// recent holds the bullets awake now, at most kMaxBossShots, oldest first; an empty list (sent for a while after the
// last one ends) says none is.
inline constexpr std::size_t kMaxBossShots = 8;
inline constexpr std::size_t kMaxBossShotChars = 64;
struct BossShot {
  std::uint32_t seq = 0;
  std::string name;
  Vec3 position{};
  bool operator==(const BossShot&) const = default;
};
struct BossShots {
  std::uint32_t seq = 0;  // the newest shot's seq
  std::vector<BossShot> recent;
  bool operator==(const BossShots&) const = default;
};

// Component 35 (design-boss-target-steer-0142 phase 1): the player a steered boss goes at (its owner's pick, 0 none)
// and the hits its attack landed on another player's real-Player copy in the owner's game, newest kMaxBossAimHits
// for a short while (samples may be lost); seq is the owner's own count for this boss, from 1, so each hit is taken
// once, by the game of the player it names (CoopObjects::HurtOurLink: its own shield, i-frames and fairy).
inline constexpr std::size_t kMaxBossAimHits = 4;
inline constexpr std::int32_t kMaxBossAimQuarters = 80;  // 20 hearts
struct BossAimHit {
  std::uint32_t seq = 0;
  std::uint8_t player = 0;     // 1 to kMaxPlayers
  std::int32_t quarters = 0;   // 0 to kMaxBossAimQuarters
  Vec3 at{};                   // the copy's place when it was hit (finite)
  // fix-boss-target-t2-0151: the hit record's kind words (component 42, aim_kinds); none: an older owner, or no record.
  std::optional<std::array<std::uint32_t, kStrikeKindWords>> kind;
  bool operator==(const BossAimHit&) const = default;
};
struct BossAim {
  std::uint8_t player = 0;  // 0 to kMaxPlayers
  std::vector<BossAimHit> hits;  // oldest first, seqs rising
  bool operator==(const BossAim&) const = default;
};

// Component 36 (design-boss-event-flag-0142 P1): the boss's own "I ask for a scene" flag rose in its owner's game
// (BossCommon.StartEvent's IsRequestEvent); seq counts the owner's rises of this boss, from 1. Sent for 10 s after a
// rise; a copy's game lets its copy's request of that boss's scenes through (lichii/hook/coop_boss_ask.h).
struct BossAskMark {
  std::uint32_t seq = 0;  // 1 or more
  bool operator==(const BossAskMark&) const = default;
};
// Whether a bullet name may go on the wire (1 to kMaxBossShotChars printable ASCII characters).
bool ValidShotName(std::string_view name);

// The components of OBJECT_SAMPLE, OBJECT_SPAWN and HANDOVER_STATE. time is
// always sent; the others when the sender has them. Floats must be finite.
// Component 37 (design-child-ids-0142 phase 1): a made child named by its slot in its maker: the maker's object
// id, the Murmur3 x86 32 hash of the holder's name in the maker's pack (ActorHolderParam, coop_holders.inc) and
// the item (the child's word in the maker's holder block, the same in every game for the same child place). Sent
// by the maker's owner on the child's OBJECT_SPAWN, once per child life; 15 bytes.
struct ObjectSlot {
  ObjectId maker;
  std::uint32_t holder = 0;
  std::uint8_t item = 0;
  bool operator==(const ObjectSlot&) const = default;
  auto operator<=>(const ObjectSlot&) const = default;
};

struct ObjectState {
  SampleTime time;
  std::optional<Vec3> position;
  std::optional<Vec3> velocity;  // metres a second
  std::optional<Quat> rotation;
  std::optional<Animation> animation;
  std::optional<ObjectLife> life;
  std::optional<float> fuse;          // seconds left
  std::optional<std::uint8_t> state;  // object_state bits
  std::optional<std::vector<SlotAnimation>> slots;  // issue 150: bosses only
  std::optional<BossBsa> bsa;                       // native boss sync: bosses only
  std::optional<ObjectHit> hit;                     // protocol 14: the owner's newest hit taken
  std::optional<ObjectStrike> strike;               // row 230: the owner's Link frozen by its scream
  std::optional<BossOrders> orders;                 // protocol 16: its battle manager's orders (row 222)
  std::optional<BossVariants> variants;             // row 222 part 2: its owner's action variations (protocol 17)
  std::optional<KeyedValues> brain;                 // protocol 18 (sync plan S1): keyed values, components 25-28
  std::optional<KeyedValues> plugs;
  std::optional<KeyedValues> clocks;
  std::optional<KeyedValues> events;
  std::optional<BossShots> shots;                   // Twinrova hand-over: its owner's shots (component 29, no bump)
  std::optional<BossShooterCalls> shooter;          // rows 222, 286: its Shooter's calls (component 30)
  std::optional<ObjectLook> look;                   // row 344: its model's stun look (component 31)
  std::optional<BossPartOrders> part_orders;        // design-boss-part-targets S4: a root's orders per part (32)
  std::optional<StatusLook> status;                 // design-enemy-status-looks P1: its bad condition (34)
  std::optional<BossAim> aim;                       // design-boss-target-steer-0142 P1: the boss's pick + hits (35)
  std::optional<BossAskMark> ask;                   // design-boss-event-flag-0142 P1: its owner's scene ask (36)
  std::optional<ObjectSlot> slot{};                 // design-child-ids-0142 P1: a made child's maker slot (37)
  std::optional<std::uint8_t> guard{};              // design-boss-owner-model-0144 P2: object_guard bits (38)
  std::optional<BossShooterBodies> shooter_body{};  // design-ganon-copy-shots-0144: the shooter calls' bodies (39)
  std::optional<std::uint16_t> rally_done{};        // the final rally volley: bit n - 1 player n returned a ball (44)
  std::optional<std::uint8_t> shot_look{};          // design-trial-weapon-looks-0144 P5: its Trial look bits (40)
  std::optional<std::vector<std::uint8_t>> anim_plays{};  // design-boss-copy-smooth-0151 S1: play count per slot (41)
  std::optional<BossLookIk> look_ik{};              // fix-twinrova-beam: where its look-IK bones turn (45)
  std::optional<ShotFields> shot_fields{};          // fix-twinrova-field: what its shots left on the floor (51)
  std::optional<std::uint32_t> actor{};              // fix-brain-root-null-c9a58-0152: a placed enemy's ActorKind (43)
  bool operator==(const ObjectState&) const = default;
};
// The server's keep rule for components 25-28: each of s's keyed lists merged onto kept's (MergeKeyed); a list s
// lacks stays as kept. Returns the keys left out (over kMaxKeyedValues).
std::size_t KeepKeyed(const ObjectState* kept, ObjectState& s);

namespace object_presence {
inline constexpr std::uint8_t awake = 1u << 0;
inline constexpr std::uint8_t in_fight = 1u << 1;
inline constexpr std::uint8_t targeting = 1u << 2;  // targeting our player
// A boss whose intro this game has not played: its own boss is still in its
// pre-battle phase (Gohma on the ceiling), so it must not own the boss; its AI
// would hold every game's boss there.
inline constexpr std::uint8_t unready = 1u << 3;
// Boss turns (boss-turns-older-0119): this game reads its bosses' attacks (object_state::attack_read in its
// samples when it owns one) and takes turns. An older build never sets it: the server gives it no turn, as a
// boss it owned would never send an attack end and keep its one owner for the rest of the fight.
// A game also sets it on the plain enemy kinds it lists for turns (ai-turns, CoopObjects::TurnsAsEnemy): no layout change.
inline constexpr std::uint8_t takes_turns = 1u << 4;
// Row 212 (gerudo-212): this game's own level logic made this encounter (not a copy of another game's) and answers
// its death with its own defeat event: Gerudo Fortress's cell guards (GerudoFortress_Common_Level_CarpenterSet_0N:
// SageOfSpirit_RescueCarpenter, Player_Event EventPlayerWarpToTargetActor, GerudoThiefDropKey). The server keeps
// such an object with a game that sets this bit (OBJECT_OWNER never moves it to one that does not), so the death,
// the key and the carpenter freed run in a game whose logic made the fight. An older server ignores the bit.
inline constexpr std::uint8_t own_logic = 1u << 5;
// Row 222 (Twinrova, option C): this object is a boss's battle manager (Enemy_KotakeKoumeBattleManager): its game's
// manager chooses its sisters' battle state the whole fight, from its own Link, and no other game's manager knows
// that state. The server moves such a group's root only from an unfit, unready or gone owner (Session::orders_root),
// never by distance, a nearer player, a chase or a stun hit. An older server ignores the bit.
inline constexpr std::uint8_t battle_manager = 1u << 6;
// Row 232 (Dead Hand): set on a boss's entry by a game where a summoned piece of that boss that this game owns holds
// this game's own Link (one of Dead Hand's hands, owned here, in its grab). The boss's AI answers a grab only in its
// own game (OneShotDeadHandHandSendMessage MessageAppear: he rises by the held Link), so a player grabbed in a game
// that does not own him was held with nothing rising. The server hands the boss to that game once its owner's attack
// has ended (Session::grab_owner), unless its owner is held too. An older server ignores the bit.
// Row 306: on a non-boss object the same bit says "this game's own Link holds it" (the hook's carry claim: a Cucco's
// `Lifted`, child Ruto's `Act_LiftRest`, not its owner's own carry). The server hands it to that game at once, fight
// lock or cooldown (Session::carry_owner), unless its owner holds it too. An older server ignores it there as well.
inline constexpr std::uint8_t grabbed_here = 1u << 7;
}  // namespace object_presence

struct ObjectPresence {
  ObjectId id;
  std::uint8_t flags = 0;  // object_presence bits
  bool operator==(const ObjectPresence&) const = default;
};

// Most objects in one OBJECT_PRESENT.
inline constexpr std::size_t kMaxPresentObjects = 1024;
inline constexpr std::size_t kMaxActorNameChars = 64;

// OBJECT_PRESENT: the shared objects the sender has loaded in a scene. It
// replaces the sender's previous list for that scene. No id twice.
struct ObjectPresent {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::vector<ObjectPresence> objects;
  bool operator==(const ObjectPresent&) const = default;
};

// OBJECT_OWNER (server only): who owns an object now. owner 0: nobody.
struct ObjectOwner {
  ObjectId id;
  std::uint8_t owner = 0;
  std::uint16_t epoch = 0;
  std::uint32_t group = 0;  // 0: none
  bool operator==(const ObjectOwner&) const = default;
};

// HANDOVER_ASK (server only, to the owner): let go of it to `to_player`.
struct HandoverAsk {
  ObjectId id;
  std::uint16_t epoch = 0;
  std::uint8_t to_player = 1;
  bool operator==(const HandoverAsk&) const = default;
};

// HANDOVER_STATE: the old owner's last state, relayed to the new owner.
struct HandoverState {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  ObjectState state;
  bool operator==(const HandoverState&) const = default;
};

namespace object_spawn {
inline constexpr std::uint8_t projectile = 1u << 0;
// design-farore-puppet: read only for FaroreWindWarpPoint. settled = it was
// already there (no flash; the server adds it to every spawn it sends again),
// arrived = its maker came out of a warp at it (the arrive flash). Neither =
// just set (the set flash).
inline constexpr std::uint8_t settled = 1u << 1;
inline constexpr std::uint8_t arrived = 1u << 2;
// Trial of Courage P1b (design-rogue-arsenal 3 "Wire"): a made actor of the maker's Effect Runner (a run's bomb, bombchu
// or nut that goes off by itself). Its copies are told apart from a thrown one's: a copy's hit on the Link of the game
// it is in is dropped (PvP off; design N4). An older game ignores the bit.
inline constexpr std::uint8_t effect = 1u << 3;
}  // namespace object_spawn

// OBJECT_SPAWN: the maker made it (kind made, maker = the sender's number).
// Owner is implied: the maker, epoch 0.
struct ObjectSpawn {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::string actor;  // the game's actor name, up to 64 characters
  std::uint8_t flags = 0;  // object_spawn bits
  ObjectState state;
  bool operator==(const ObjectSpawn&) const = default;
};

// OBJECT_SAMPLE, on the object samples channel.
struct ObjectSample {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  ObjectState state;
  bool operator==(const ObjectSample&) const = default;
};

// OBJECT_POSE (protocol 32, design-boss-copies-0152 P5), on the object samples channel: the bones of a boss or a boss
// part as its owner's game drew it at one moment, for the copies of it. `time` is the stamp of the OBJECT_SAMPLE of the
// same frame. Lossy: the newest by stamp wins. A bone not listed, or a part of it not listed, is as last told: the
// owner lists a changed value at least twice and every bone whole again within half a second.
struct ObjectPose {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;     // the owner's count, as OBJECT_SAMPLE's
  SampleTime time;
  std::uint32_t skeleton = 0;  // as PLAYER_POSE's
  std::uint16_t total = 0;     // how many bones the owner sends in all (1 to kMaxPoseBones): a copy waits for each once
  std::vector<PoseBone> bones;  // rising, each below `total`
  bool operator==(const ObjectPose&) const = default;
};

enum class RemoveReason : std::uint8_t {
  gone = 0,
  dead = 1,
  exploded = 2,
  hit = 3,
  picked_up = 4,
};

struct ObjectRemove {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  RemoveReason reason = RemoveReason::gone;
  Vec3 position{};
  // A Trial run's pot or chest: the player who broke it, by its owner's game (0: not known). Last and optional on the
  // wire: written only when set.
  std::uint8_t breaker = 0;
  // ... by a hit or a throw of his own, not a guess by who stood near (as DamageCause::prop_hit; only with a breaker and
  // reason dead). On the wire it is reason hit with a breaker, so a game that does not know it still reads the message.
  bool own_hit = false;
  bool operator==(const ObjectRemove&) const = default;
};

// Causes in DAMAGE. Other values are kept and passed on unchanged.
enum class DamageCause : std::uint8_t {
  unknown = 0,
  sword = 1,
  arrow = 2,
  fire_arrow = 3,
  ice_arrow = 4,
  light_arrow = 5,
  seed = 6,
  bomb = 7,
  nut = 8,
  boomerang = 9,
  hookshot = 10,
  hammer = 11,
  magic = 12,
  // The hitter's copy of an enemy whose life cannot be read died in its game (its own death
  // animation as it left): no life drop to send, so the kill itself goes (amount 1).
  killed = 13,
  // Row 177 (docs/objects.md, "Shots sent back"): the sender's Link sent the owner's shot (a made projectile,
  // an enemy's light ball, rock or nut) back on its copy, by the hit the game sends that shot back with; the
  // owner's game sends its real one back. Amount 0. Older modules take it as a hit of 0 on an unknown object.
  reflected = 14,
  // Protocol 28 (design-boss-rally-0151 P-A): the sender's Link sent a boss's rally ball back on its copy (a ball its
  // copy boss's Shooter made from the owner's shot). Amount 0; Damage::rally names the owner's shooter record. The
  // server relays it to the owner and nothing else (no hit, no stun hand-over); the owner's game decides it.
  rally_return = 15,
  // design-cool-abilities-owner-request-0152: an area ability of the sender's (Trial of Courage) reached its copy of the
  // owner's enemy: it asks the owner's game to start the game's condition on the real one (burning, frozen, stunned).
  // Amount 0, no hit record. The server relays it to the owner and nothing else (no fight mark, no stun hand-over); the
  // owner's game decides it by the sender's picks and the enemy's own setting. A game without it drops it.
  area_burn = 16,
  area_freeze = 17,
  area_stun = 18,
  // design-trial-pots-and-drops-0153 phase 2: the sender's own Link broke its copy of the owner's Trial prop (a pot) by a
  // hit or a throw of his. Any other cause on a prop: it only left near him. The owner gives a pot's power for this alone.
  prop_hit = 19,
  // fix-boss-core-hookshot-0152: the sender's hookshot holds its copy of the owner's boss or part and draws it (its place:
  // Damage::position), and hook_drop: it let go there (hit_record: the hook's hit, when read). Amount 0. The server relays
  // both to the owner and nothing else; the owner's game puts its real one there and takes the hit there.
  hook_pull = 20,
  hook_drop = 21,
  // fix-rally-ball-waits-for-player-0152: the boss's rally ball of Damage::rally ended in the sender's game and its Link
  // did not send it back (it hit them, or it missed). The owner's ball that waits at that player for this word flies on.
  // Amount 0; the server relays it to the owner and nothing else, as rally_return.
  rally_over = 22,
};
constexpr bool is_hook_cause(std::uint8_t cause) {
  return cause == static_cast<std::uint8_t>(DamageCause::hook_pull) ||
         cause == static_cast<std::uint8_t>(DamageCause::hook_drop);
}
// The causes that name a rally ball (Damage::rally): with it always, no other cause ever.
constexpr bool names_rally_ball(std::uint8_t cause) {
  return cause == static_cast<std::uint8_t>(DamageCause::rally_return) ||
         cause == static_cast<std::uint8_t>(DamageCause::rally_over);
}
// The game's BadCondition type an area cause asks for (Burning 0, Frozen 1, stun 6); -1: no area cause.
constexpr int area_cond_type(std::uint8_t cause) {
  switch (static_cast<DamageCause>(cause)) {
    case DamageCause::area_burn: return 0;
    case DamageCause::area_freeze: return 1;
    case DamageCause::area_stun: return 6;
    default: return -1;
  }
}
// The area cause that asks for condition `type` (unknown: none does).
constexpr DamageCause area_cause(int type) {
  return type == 0   ? DamageCause::area_burn
         : type == 1 ? DamageCause::area_freeze
         : type == 6 ? DamageCause::area_stun
                     : DamageCause::unknown;
}
// DAMAGE rally_return's (and rally_over's) ball (protocol 28, after hit_record on the wire; 16 bytes): the shooter key, the OWNER's
// record of it (the copy maps its own), the owner's shoot seq the sender knew (the ball's id: one return each), and
// how far the sender's Link was from the ball on its screen (metres).
struct RallyReturn {
  std::uint32_t key = 0;
  std::int32_t index = -1;
  std::uint32_t seq = 0;
  float link_distance = 0.0f;
  bool operator==(const RallyReturn&) const = default;
};

// DAMAGE: life lost on a copy, for the owner to take off. Amount 0 or more.
struct Damage {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;  // the epoch the hitter knew
  std::int32_t amount = 0;
  std::uint8_t cause = 0;  // DamageCause
  Vec3 position{};
  // Where the hit landed, from the hitter's game's own hit record (a boss copy only; boss-intro): Gohma's weak
  // point is a headshot check against her Eyelid_Down bone, so the owner's replay lands there, not at her feet.
  // Optional, after position on the wire (protocol 12).
  std::optional<Vec3> hit_at{};
  // Protocol 14: the hit as the hitter's game took it on its copy (its newest in this DAMAGE), so the owner's
  // game takes the same hit (bomb, arrow, fire, hammer ...) instead of a stand-in sword hit. Optional, after
  // hit_at (or after position when there is no hit_at) on the wire.
  std::optional<HitRecord> hit_record{};
  std::optional<RallyReturn> rally{};  // protocol 28: causes rally_return and rally_over only
  bool operator==(const Damage&) const = default;
};

// OBJECT_GROUP (client only, not relayed): which objects belong together, so
// the server keeps them with one owner (docs/objects.md "Groups"). Each entry
// names a member and its root: a boss part and the boss, a summoned enemy and
// its summoner. An entry whose root is the member itself takes the member
// out of any group; it is also how a lone object is marked a boss.
namespace object_group {
inline constexpr std::uint8_t boss = 1u << 0;  // the member is a boss: 60 s fight lock
// A boss part with a player of its own (design-boss-sync-adult1 SH5): the server's part_owner spreads such parts of
// one root over the fit players instead of making them follow the root's owner. Protocol 21: a protocol 20 reader
// refuses the bit and drops the whole OBJECT_GROUP, so the two never meet (HELLO refuses the mix).
inline constexpr std::uint8_t own_owner = 1u << 1;
}  // namespace object_group

struct ObjectGroupEntry {
  ObjectId member;
  ObjectId root;
  std::uint8_t flags = 0;  // object_group bits
  bool operator==(const ObjectGroupEntry&) const = default;
};

// FISH_LURE (client only, not relayed; issue 151, docs/objects.md "Fish and
// lures"): every fish the sender has loaded and how near the sender's own cast
// lure is to it. It replaces the sender's previous list. The server gives each
// fish to the game whose lure is nearest (a hooked fish stays with its owner),
// and a fish is never moved by the distance rule or held by a fight lock.
namespace fish_lure {
inline constexpr std::uint8_t hooked = 1u << 0;  // the sender owns it and it is on its lure
inline constexpr std::uint8_t drawn = 1u << 1;   // it swims at the sender's lure
}  // namespace fish_lure

// distance_cm when no lure of the sender's is in reach.
inline constexpr std::uint16_t kFishLureNone = 0xffff;
// Most fish in one FISH_LURE. 0 to this many, no fish twice.
inline constexpr std::size_t kMaxFishLures = 256;

struct FishLureEntry {
  ObjectId id;
  std::uint16_t distance_cm = kFishLureNone;  // fish to our nearest lure
  std::uint8_t flags = 0;                     // fish_lure bits
  bool operator==(const FishLureEntry&) const = default;
};

struct FishLure {
  std::uint8_t player_number = kPlayerSelf;
  std::vector<FishLureEntry> fish;
  bool operator==(const FishLure&) const = default;
};

// Most entries in one OBJECT_GROUP. 1 to this many, no member twice.
inline constexpr std::size_t kMaxGroupEntries = 256;

struct ObjectGroup {
  std::uint8_t player_number = kPlayerSelf;
  std::vector<ObjectGroupEntry> entries;
  bool operator==(const ObjectGroup&) const = default;
};

// Shared drops (docs/objects.md, "Drops"): the rupees, hearts and ammo an
// enemy, a pot, grass or a rock leaves. Every game announces the drops its
// own game rolls with DROP_SPAWN; where two games rolled for the same thing
// (near in place and time) the one from the owner of what dropped it stays,
// then the one from the lower player number. Relayed to everyone else.
namespace drop_spawn {
inline constexpr std::uint8_t owned = 1u << 0;  // the sender owns what dropped it
inline constexpr std::uint8_t again = 1u << 1;  // told again for a player who came later
// design-drop-owner-roll-0142 phase 1 (protocol 27): the thing that left it follows (DropSpawn::source). The server
// relays the first sourced common drop per source per scene only.
inline constexpr std::uint8_t sourced = 1u << 2;
}  // namespace drop_spawn

struct DropSpawn {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  ObjectId id;             // kind made: the game that rolled it and its counter
  std::string scene;       // 1 to 64 characters
  std::string actor;       // the game's actor name, 1 to 64 characters
  Vec3 position{};
  std::uint64_t time_us = 0;  // server time when its maker first saw it
  std::uint8_t flags = 0;     // drop_spawn bits
  ObjectId source{};          // with drop_spawn::sourced: the shared thing whose death rolled it (its roller's word)
  bool operator==(const DropSpawn&) const = default;
};

// DROP_TAKE: a drop is gone from the sender's game; every game removes it.
// The id is a made drop's, or (protocol 10) a placed one's: kind placed and
// the placement hash, for the loot a bush or grass tuft has in every game.
enum class DropTakeReason : std::uint8_t {
  picked_up = 0,  // the sender's Link collected it
  gone = 1,       // it blinked out
};

struct DropTake {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  DropTakeReason reason = DropTakeReason::picked_up;
  bool operator==(const DropTake&) const = default;
};

// DROP_ASK: the sender just came into this scene; every game there tells
// the drops it still has again (DROP_SPAWN with `again`).
struct DropAsk {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;  // 1 to 64 characters
  bool operator==(const DropAsk&) const = default;
};

// BOSS_ROOM (docs/dungeons-boss.md): where the sender stands with a dungeon's
// boss. `in_room` is sent on entering and every 2 s while there, so a game
// in the same dungeon (one that joined or respawned too) moves its player in;
// the intro's start and end let the others leave the intro together; `left`
// and `defeated` end the pull. Relayed to everyone else. `defeated` is no
// proof of a death (also sent on a guess): G2 takes BOSS_SCENE's outro.
enum class BossState : std::uint8_t {
  in_room = 1,
  intro_start = 2,
  intro_end = 3,
  left = 4,
  defeated = 5,
};
inline constexpr std::uint8_t kMaxBossRoom = 15;  // the room index in coop_boss.h's table

struct BossRoom {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;  // the dungeon, 1 to 64 characters
  std::uint8_t room = 0;  // 0 to kMaxBossRoom
  BossState state = BossState::in_room;
  bool operator==(const BossRoom&) const = default;
};

// BOSS_SCENE (boss-cutscenes, docs/dungeons-boss.md "Boss cutscenes"): the
// sender's game started or ended a boss's intro or death cutscene. Relayed to
// everyone else; each game decides whether it is in the boss's area (the
// boss room and its antechamber) and plays it too, or only says so in chat.
enum class BossSceneKind : std::uint8_t {
  intro_start = 1,  // the sender's game took the boss's intro event (it is its starter)
  intro_end = 2,    // the starter's intro ended (played out or skipped): every intro ends
  outro_start = 3,  // the sender's game took the boss's death event
  outro_end = 4,
};
inline constexpr std::uint8_t kMaxSceneBoss = 15;  // CoopBossScenes::Bosses() index

struct BossScene {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;      // the sender's scene, 1 to 64 characters
  std::uint8_t boss = 0;  // 0 to kMaxSceneBoss
  BossSceneKind kind = BossSceneKind::intro_start;
  Vec3 position{};        // the sender's Link when it sent (finite)
  // build-boss-rally-pd (protocol 28): a start's shared time: every game of the area asks it this many ms after
  // the message was sent (the receiver takes off its own round trip). 0: at once (an older game's message, absent).
  std::uint16_t start_in_ms = 0;
  bool operator==(const BossScene&) const = default;
};
// An intro_start whose start_in_ms is this asks the boss's owner to start it (the design, C2: a copy's game asked its
// boss's start first): the owner's game asks its own and starts it for the area at a shared time; others wait for it.
inline constexpr std::uint16_t kBossSceneAskOwner = 0xffff;
// An intro_start whose start_in_ms is this starts nothing: the sender's game made the boss again in a fight that is on
// and asks which of its later stages the others are past (fix-twinrova-wipe-catch-up-0153). A game with such a stage in
// it now answers with intro_end of that stage's row; every other game ignores it.
inline constexpr std::uint16_t kBossSceneAskStages = 0xfffe;

// BOSS_HEART: one shared heart container per boss. A client sends a claim
// (given false) when its own game's maximum life rose in a beaten boss's
// area; `max_life` is that new maximum. The server takes the first claim of
// each boss as the winner and sends given true, player_number the winner,
// to everyone (the sender too); a later claim of that boss is answered to
// its sender alone with the same winner and value. Every game raises its
// maximum to max_life (never lowers it), so the container gives one +1 to all.
inline constexpr std::int32_t kMaxBossHeartLife = 80;  // 20 hearts of 4 quarters

struct BossHeart {
  std::uint8_t player_number = kPlayerSelf;  // claim: the claimer; given: the winner
  std::uint8_t boss = 0;                     // 0 to kMaxSceneBoss
  bool given = false;                        // false: a claim (client); true: the server's answer
  std::int32_t max_life = 0;                 // 1 to kMaxBossHeartLife
  bool operator==(const BossHeart&) const = default;
};

// BOSS_ALIVE (row 159): the host's save load said which bosses it holds alive. The host sends it once after
// its FLAG_RESET, on the same channel (so it comes after it), when its game reads the bosses' quests again. Bit
// N of `known` is boss index N (CoopBossBeaten::Sets(): 0 to 7 the dungeon bosses, 8 Ganondorf, 9 Ganon) whose
// quest the host read; bit N of `alive` (a subset of `known`): that quest is before the boss's death in the
// host's save. A guest rewinds a boss whose quest the host does not set for it (each game's own) and that its
// own game holds just beaten. The server takes it from the host only. Older games drop the unknown type.
inline constexpr std::uint16_t kBossAliveMask = 0x03ff;  // ten bosses

struct BossAlive {
  std::uint8_t player_number = kPlayerSelf;  // the host
  std::uint16_t known = 0;                   // within kBossAliveMask
  std::uint16_t alive = 0;                   // within known
  bool operator==(const BossAlive&) const = default;
};

// EMOTE (protocol 17, branch ai-emotes, 615): one emote or ping of the sender's Link (/wave, /yes, /no, /look, /here), by its
// number in the emote table (lichii/hook/coop_emote.h). A one-shot event, never kept: the others' games play the
// emote's animation on the sender's puppet for a moment and start its sound there. The id is any 1 to
// kMaxEmoteId; a game that does not know the id ignores it, so the table can grow with no version bump.
inline constexpr std::uint8_t kMaxEmoteId = 32;

// ENEMY_SOUND (502, build-sync-net-lanes-0144, protocol 27): a sound the owner's game itself started on a shared
// enemy it owns (the enemy's SLink user), by the asset's name (the LINK_SOUND name rule); relayed to the others in
// the sender's place, whose game starts the same name on its copy of that enemy. Only the owner sends: a copy's own
// starts are never sent.
struct EnemySound {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  ObjectId id;                               // the shared enemy
  std::string name;                          // the asset's name
  bool operator==(const EnemySound&) const = default;
};

}  // namespace coop::protocol
