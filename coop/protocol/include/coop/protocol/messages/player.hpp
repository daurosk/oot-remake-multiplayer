#pragma once

// Player messages: samples, animation, equipment, pose, look, sounds, ocarina, emote, voice.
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

namespace coop::protocol {

// PLAYER_SAMPLE component ids.
enum class SampleComponent : std::uint16_t {
  time = 1,
  position = 2,
  velocity = 3,
  rotation = 4,
  scene = 5,
  age = 6,
  animation = 7,
  as_vars = 8,  // row 307: AsVars (older builds skip it as unknown)
  as_ints = 9,  // row 324: AsVars::ints, s32 each (older builds skip it as unknown)
  as_move = 10,  // row 380: AsVars::move, u8 count + f32 each + u32 bits (older builds skip it as unknown)
  shield_state = 11,  // fix-twinrova-0140: u32, the Link's Mirror Shield state (older builds skip it as unknown)
  guard_state = 12,  // build-pvp-shield-block-p1: u8, the Link's guard (kGuardState* bits; older builds skip it as unknown)
  status = 13,  // design-enemy-status-looks P1 (protocol 27): StatusLook, the sender's shown body's bad condition
};

// PLAYER_EQUIP component ids. 1 to 8 are the game's equipped actor names
// (PlayerStatus.Equip*), 9 the drawn bits, 10 the actor name of the item in
// the hand slot (slingshot, bow; read from the piece itself).
enum class EquipComponent : std::uint16_t {
  weapon = 1,
  shield = 2,
  armor = 3,
  boots = 4,
  head = 5,
  hand = 6,
  ocarina = 7,
  arrow = 8,
  drawn = 9,
  held = 10,
  // The actor in each other hand slot of the game's EquipmentUser, by name,
  // as `held` is for slot 3 (docs/puppet.md, "The other hand slots").
  weapon_slot = 11,   // slot 0, Weapon: the sword, or a Deku stick in its place
  sub_weapon = 12,    // slot 1, SubWeapon
  third_weapon = 13,  // slot 2, ThirdWeapon
  tool = 14,          // slot 5, Tool
  sub_tool = 15,      // slot 6, SubTool
  // The player's colour (coop-options.ini `color`): 3 bytes, red, green,
  // blue. Others tint that player's puppet with it (docs/puppet.md, "Colour").
  color = 16,
  // Bit i set: the piece in equipment slot i burns (a lit Deku stick), as
  // the owner's game shows it. Others play the piece's own flame effect on
  // their puppet's piece, as a picture only (docs/puppet.md, "A lit Deku stick").
  lit = 17,
  // design-carry-slot P3a: the sender's own Link's current item (its item object +0x10: what its game derived from
  // its save's selected item), s32, -1 none. Another player's real Player on a receiver keeps it (not ours).
  item = 18,
  // design-trial-weapon-looks-0144 P3 (+ noelem addendum): u32, 4 bits per slot i (bits 4i..4i+3): the Trial weapon
  // looks the piece in drawn slot i wears: bits 0-1 the element, 0 none, 1 frost, 2 flame, 3 storm; bit 2 Edge;
  // bit 3 Powder (the pack's Coop_Look_Frost / _Flame / _Storm / _Edge / _Powder key playing on its ELink user). Others start the same key on their copy's piece, as a picture only. (The design named it
  // 18; 18 was already item.)
  look = 19,
  // design-trial-upgrade-aura-0144 P2: the upgrade looks the sender's own Link wears, u16, bit k = kind k
  // (CoopRogueAura::Kind). Others keep the same leaves playing on that player's body.
  aura = 20,
};

// Longest equipped actor name: the game keeps each in a String64 flag.
inline constexpr std::size_t kMaxEquipNameChars = 64;

// PLAYER_STATUS flag bits. Unknown bits are kept, not refused.
namespace status {
inline constexpr std::uint8_t paused = 1u << 0;
inline constexpr std::uint8_t loading = 1u << 1;
inline constexpr std::uint8_t in_cutscene = 1u << 2;
inline constexpr std::uint8_t in_menu = 1u << 3;
inline constexpr std::uint8_t dead = 1u << 4;
// Row 341 (0.13.0): the player has the chat box open with text in it. Shown to the others as a typing mark (name
// tag, party HUD, Players page); never part of `away`. A 0.12.0 game or server keeps and relays the bit unread
// (every reader masks the bits it names), so it just shows nothing there.
inline constexpr std::uint8_t typing = 1u << 5;
// Not really here: a player who cannot fight or be fought now (PvP never hits them, and with the
// puppets perceived no enemy picks their puppet: coop_pvp.cpp Guarded, coop_dbno_body.h UnseenWhy).
inline constexpr std::uint8_t away = paused | loading | in_cutscene | in_menu | dead;
}  // namespace status

struct PlayerStatus {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;
  bool operator==(const PlayerStatus&) const = default;
};

// PLAYER_LIFE (protocol 10): a player's hearts, in quarter hearts as the game
// keeps them (4 = one heart): life now and the most it can be. Sent reliably
// on every change and again when another player joins; the others draw it
// under their own hearts (docs/overlay.md). Same player field rules as
// PLAYER_STATUS. max_life 0: not known (the game's Link is not loaded).
struct PlayerLife {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint16_t life = 0;
  std::uint16_t max_life = 0;
  bool operator==(const PlayerLife&) const = default;
};

// The most quarter hearts PLAYER_LIFE carries: 20 hearts, with room for a
// game that allows more.
inline constexpr std::uint16_t kMaxLifeQuarters = 4 * 40;

// PLAYER_RIDE (protocol 10, issue 199): the horse a player rides, sent with
// its samples (channel 3) while it rides, and once with riding off when it
// gets down. The others draw a copy of the horse under the rider's puppet:
// at the puppet's place plus `offset` (the horse's place minus the rider's,
// metres), turned `rotation`, playing `animation` (the horse's AS slot 0).
// Same player field rules as PLAYER_STATUS. Floats must be finite.
// Protocol 18 (epona-sync): kRideFree, the player's own Epona while nobody
// rides her (called with her song, waiting where the rider got off): the copy
// is at `place` (the world, metres) turned `rotation` (the world), `offset`
// zero. Never with kRideRiding. `place` is zero without kRideFree.
inline constexpr std::uint8_t kRideRiding = 0x01;
inline constexpr std::uint8_t kRideFree = 0x02;
inline constexpr float kMaxRideOffset = 10.0f;  // each axis
inline constexpr float kMaxRidePlace = 100000.0f;  // each axis
inline constexpr std::size_t kMaxRideHorseChars = 64;
struct PlayerRide {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;                     // kRideRiding or kRideFree; other bits refused
  std::string horse;                          // the horse's actor name; empty when off
  Vec3 offset{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
  std::optional<Animation> animation;
  Vec3 place{};                               // kRideFree only: the horse's place in the world
  bool operator==(const PlayerRide&) const = default;
};

// NAVI_SAMPLE (row 316, 0.13.0): where a player's own fairy (its game's Npc_Navi) is, sent with its samples
// (channel 3, unreliable) about 30 times a second while she moves, about 7 while she sits still. The others put
// their copy of that player's fairy at the player's puppet plus `offset` (her place minus her Link's, metres,
// turned back by her Link's turn: her Link's own frame), turned `rotation` (her turn relative to her Link's).
// With kNaviShown off the player has no fairy out (a cutscene, the C-up view, child Link before Navi, adult
// Navi hidden): the others hide theirs; offset and rotation are then zero and identity. Same player field rules
// as PLAYER_STATUS. Floats must be finite. Relayed like PLAYER_RIDE; an older reader skips the type.
inline constexpr std::uint8_t kNaviShown = 0x01;
inline constexpr float kMaxNaviOffset = 50.0f;  // each axis: she flies to what her Link Z-targets
struct NaviSample {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;                     // kNaviShown; other bits refused
  Vec3 offset{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
  bool operator==(const NaviSample&) const = default;
};

// NAVI_STATE (0.13.2, design-navi-target): the XLink properties a player's own Navi's effects pick her look by
// (her AttentionType and her locking-on / hidden bools, which her AI sets), so the others set the same on their
// copy of that player's fairy and the game shows her own target colour and lock ring. Sent on the samples channel
// (unreliable) at once on a change, then every 500 ms (with every NAVI_SAMPLE while `target` is not 0). `target`
// is the player she is locked on (1 to 16, never the sender's own number; 0 none) and `rel` her place minus that
// player's body's place (world axes, metres, each within kMaxNaviOffset; zero when target is 0). `type` is the
// game's enum (kNaviAttentionNone 0 to kNaviAttentionAsEnemyGimmick 4). Same player field rules as PLAYER_STATUS.
// Floats must be finite. Relayed like NAVI_SAMPLE, never kept; a 0.13.0 reader and server ignore the type.
inline constexpr std::uint8_t kNaviAttentionNone = 0;
inline constexpr std::uint8_t kNaviAttentionNpc = 1;
inline constexpr std::uint8_t kNaviAttentionGimmick = 2;
inline constexpr std::uint8_t kNaviAttentionEnemy = 3;
inline constexpr std::uint8_t kNaviAttentionAsEnemyGimmick = 4;
inline constexpr std::uint8_t kNaviLockingOn = 0x01;  // ロックオン中か
inline constexpr std::uint8_t kNaviHidden = 0x02;     // 隠れているか
struct NaviState {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t type = kNaviAttentionNone;
  std::uint8_t flags = 0;                     // kNaviLockingOn, kNaviHidden; other bits refused
  std::uint8_t target = 0;                    // 0 none, 1 to 16 a player (never the sender)
  Vec3 rel{};
  bool operator==(const NaviState&) const = default;
};

// MIRROR_BODY (design-boss-darklink-morpha-0144 B2, protocol 27 unchanged): the sender's game's own mirror boss (Dark
// Link, who copies the sender's Link: design-150-darklink-mirror-0141) where it is and what its AS slot 0 plays, so
// every other game in that place shows it on a body that gives and takes no hit (lichii/hook/coop_mirror_bodies.h).
// On (kMirrorOn): about 10 a second on the samples channel (unreliable) while it lives; off: once on the session
// channel (reliable) at its end. `epoch` counts the sender's mirrors (from 1); a later epoch replaces an earlier one.
// `yaw` is its facing in radians (atan2 of its rotation's forward x, z), `frame` its slot-0 frame. On: scene and
// animation not empty; off: animation empty and place, yaw, frame zero. Same player field rules as PLAYER_STATUS. The
// server relays it like NAVI_SAMPLE (the sender's place only), never kept; an older reader skips the type.
inline constexpr std::uint8_t kMirrorOn = 0x01;
inline constexpr float kMaxMirrorPlace = 100000.0f;  // metres, each axis
inline constexpr float kMaxMirrorYaw = 6.2831853f;
inline constexpr float kMaxMirrorFrame = 100000.0f;
inline constexpr std::size_t kMaxMirrorAnimationChars = 63;  // (fits a 0x40 name cell with its end)
struct MirrorBody {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t epoch = 0;                    // not 0
  std::uint8_t flags = 0;                     // kMirrorOn; other bits refused
  std::string scene;
  Vec3 place{};
  float yaw = 0.0f;
  std::string animation;
  float frame = 0.0f;
  bool operator==(const MirrorBody&) const = default;
};

// PLAYER_INPUT (row 11, 0.13.0; docs/native-player.md): the buttons and sticks the sender's own Link read, game
// frame by game frame, for the others' real Player_<Age> of that player (LICHII_COOP_NATIVE_PLAYER). Samples
// channel (unreliable): each message repeats the frames of the one before, and `sequence` (the sender's game-frame
// count of the first frame) lets the reader drop the ones it already gave. `frames` is the batch of
// lichii/hook/coop_player_input.h (EncodeBatch): [u8 runs, 1 to kMaxPlayerInputRuns] then runs x ([u8 repeat, 1 to
// 255][21 bytes of one frame]). `view` is the sender's camera on the ground (right x, z; forward x, z; all zero:
// no camera), so the move stick is put back into the reader's camera. Same player field rules as PLAYER_STATUS.
// Relayed like NAVI_SAMPLE, never kept; an older reader skips the type.
inline constexpr std::size_t kMaxPlayerInputRuns = 32;
inline constexpr std::size_t kPlayerInputFrameBytes = 21;
struct PlayerInput {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t sequence = 0;
  std::array<float, 4> view{};
  std::vector<std::uint8_t> frames;
  bool operator==(const PlayerInput&) const = default;
};

// PLAYER_SAMPLE. The time component is always sent; the others only when the
// sender has them. Floats must be finite.
// Row 307 (a character's puppet runs like a fast walk): the sender's own AS variables that the player's
// code writes each frame and the 'Move' command's walk/run blend reads; nothing writes them on a puppet, so
// the receiver writes these into the puppet's AS (coop_as_vars.h). Floats must be finite; `bits` is kept raw
// (a newer build's bit still arrives, an unknown one is ignored).
inline constexpr std::uint8_t kAsVarLeftStickInput = 0x01;  // IsLeftStickInput
inline constexpr std::uint8_t kAsVarDash = 0x02;            // IsDash
// Row 324 (a character's idle animations not shown to others): the idle ('Wait') blend's state bools, which only the
// player's own code sets. Older builds send these bits 0 and ignore them (the byte is kept raw).
inline constexpr std::uint8_t kAsVarServiceWait = 0x04;     // ServiceWait (the idle fidget)
inline constexpr std::uint8_t kAsVarBattleMode = 0x08;      // BattleMode
inline constexpr std::uint8_t kAsVarCaution = 0x10;         // IsCaution
inline constexpr std::uint8_t kAsVarCautionLife = 0x20;     // IsCautionLife (low life)
inline constexpr std::uint8_t kAsVarInHotPlace = 0x40;      // IsInHotPlace
inline constexpr std::uint8_t kAsVarInRain = 0x80;          // IsInRain
// The ONE table of AsVars' names (the game's own AS variable names: main's name tables, f32 0x3ee5990 + offsets at
// +0x6a0, bool 0x3ee5400 + offsets at +0x474, reports/puppet-run-307-4.md and -5.md). The sender reads them
// (coop/host/as_vars.hpp), the receiver writes them (lichii/hook/coop_as_vars.h Writer): both use this table.
inline constexpr std::array<std::string_view, 3> kAsVarFloatNames{"LeftStickLength", "LinearVelXZ", "XZSpeed"};
struct AsVarBool {
  std::string_view name;
  std::uint8_t bit;
};
inline constexpr std::array<AsVarBool, 8> kAsVarBools{{{"IsLeftStickInput", kAsVarLeftStickInput},
                                                       {"IsDash", kAsVarDash},
                                                       {"ServiceWait", kAsVarServiceWait},
                                                       {"BattleMode", kAsVarBattleMode},
                                                       {"IsCaution", kAsVarCaution},
                                                       {"IsCautionLife", kAsVarCautionLife},
                                                       {"IsInHotPlace", kAsVarInHotPlace},
                                                       {"IsInRain", kAsVarInRain}}};
// Row 324: the s32 AS variables, in this order (main's s32 name table: AS/Player_Child.root.asb variable 16).
// WaitServiceType picks which idle fidget the 'Wait' blend plays (Wait_Service_LookAround, _Stretch, _TapFloor,
// _Rain, _Hot, _Cold, _SwordSpin, _RetightBelt clips in the player's AS); only the player's own code sets it, so a
// puppet without it stands in the plain wait. Sent as component as_ints: one s32 per name; a receiver reads the
// names it knows and skips any more (a newer build's), and a sample without it leaves the puppet's values alone.
// carry-walk-fable-4 (owner rc0130 cd044db67: "gliding while carrying persists"): what the game's own carry reads.
// LiftableType is the kind of thing held (the held actor's Liftable parameter, main+0x2d0c610: 0 Rock, 1 RockM,
// 3 Pod, 4 Bomb, 5 Cucco, 6 Plant, 7 Ruto, 12 BombChu, 14 Box; 8 = nothing held): the 'CommonUpper' command's tree
// (root node 12097 > UsingItem and WeaponType at their defaults > 13394 > 13396) picks Pose_<Type>, blended with
// Pose_<Type>_Run by LinearVelXZ, and 'Wait' and 'Move' pick their carry legs by it (nodes 808, 1370, 2637).
// UsingItem and WeaponType are the two switches above it in that tree: UsingItem is written with it on a real Player
// that holds (as sampled, never a value of ours), and WeaponType too since row 501 (design-fix-501 F4a). An older sender sends WaitServiceType only: the others then arrive as kAsVarIntUnsent and
// are not written.
inline constexpr std::array<std::string_view, 4> kAsVarIntNames{"WaitServiceType", "LiftableType", "UsingItem",
                                                                "WeaponType"};
inline constexpr std::int32_t kAsVarIntUnsent = INT32_MIN;
// Row 380 (a character's puppet stands still in its full-stick run while its half-stick jog animates): the rest of
// what the game's 'Move' command reads (AS/Player_Child.root.asb, the same in Player_Adult's: the command's tree, its
// value references and blackboard indices, reports/jog-anim-380.md). The full-stick run's frame controller plays
// Move_Run at a rate from LeftStickLengthClampMin, which only the player's code writes: on a puppet it stayed 0. The
// others pick Move's clip the same way: the turn (RadDiffDirAndLeftStick: the _Curve_ clips), slopes (PerimeterGrade,
// PerimeterGradeSide: _U30/_D30/_LU30/_RU30), ground (sand, ice, grass, water, lava, a narrow ledge, poison water).
// Sent as component as_move: a count, one f32 per name, then a u32 with bit i for kAsVarMoveBools[i]. A receiver reads
// the names it knows and skips any more (a newer build's); a sample without it leaves the puppet's values alone.
inline constexpr std::array<std::string_view, 11> kAsVarMoveFloatNames{
    "LeftStickLengthClampMin", "RadDiffDirAndLeftStick", "PerimeterGrade", "PerimeterGradeSide",
    "Strain", "RadDiffDirAndForwardDir", "DriftingSandRate", "MoveOnIceRate",
    "WaterSurfaceVel", "RadDiffDirAndWaterSurfaceVel", "TouchGrassHeight"};
// Row 501 (design-fix-501 F4b): EquipShield, the switch of the 'CommonUpper' tree between WeaponType and LiftableType
// (FALSE is the branch that plays Pose_<Type>); a receiver writes it on a real Player ONLY while it holds a thing for
// its player (lichii/hook/coop_as_vars.h IsCarryOnlyVar). The bits have no 'unsent': an older sender's bit 7 arrives
// as 0 (false), the value the carry needs anyway, so it is never written outside a carry.
inline constexpr std::array<std::string_view, 8> kAsVarMoveBools{
    "InAir", "InWater", "IsMoveOnLava", "IsEnableGuardAnim", "IsOnNarrowGround", "IsTouchPoisonBogWater", "IsIce",
    "EquipShield"};
struct AsMove {
  std::array<float, kAsVarMoveFloatNames.size()> f{};
  std::uint32_t bits = 0;  // bit i: kAsVarMoveBools[i]; kept raw (a newer build's bit still arrives)
  bool operator==(const AsMove&) const = default;
};
struct AsVars {
  float left_stick_length = 0.0f;  // LeftStickLength
  float linear_vel_xz = 0.0f;      // LinearVelXZ
  float xz_speed = 0.0f;           // XZSpeed
  std::uint8_t bits = 0;
  std::optional<std::array<std::int32_t, kAsVarIntNames.size()>> ints;  // row 324; nothing: an older sender
  std::optional<AsMove> move;  // row 380; nothing: an older sender (or a read that failed)
  bool operator==(const AsVars&) const = default;
};

// PLAYER_SAMPLE component 12's bits (build-pvp-shield-block-p1).
inline constexpr std::uint8_t kGuardStateGuarding = 1u << 0;  // the game's guard bit (EquipmentUser +0x13a0 bit 5)
inline constexpr std::uint8_t kGuardStateLockOn = 1u << 1;    // Z-targeting (a lock-on AS): the guard's narrower angle
inline constexpr std::uint8_t kGuardStateBits = kGuardStateGuarding | kGuardStateLockOn;

struct PlayerSample {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  SampleTime time;
  std::optional<Vec3> position;
  std::optional<Vec3> velocity;  // metres a second
  std::optional<Quat> rotation;
  std::optional<std::string> scene;
  std::optional<Age> age;
  std::optional<Animation> animation;
  std::optional<AsVars> as_vars;
  // fix-twinrova-0140 (component 11, no bump): the sender's Link's Mirror Shield state, as the game's main+0x3062350
  // returns it (coop/host/mirror_shield.hpp; 0 with no shield). Nothing: an older sender or a failed read.
  std::optional<std::uint32_t> shield_state;
  // build-pvp-shield-block-p1 (component 12, no bump): the sender's Link's guard as its game has it, kGuardState* bits
  // (bit 0 the game's guard bit, EquipmentUser +0x13a0 bit 5; bit 1 the Z-target stance). Other bits: never written, dropped on read.
  // Nothing: an older sender or a failed read.
  std::optional<std::uint8_t> guard_state;
  // design-enemy-status-looks P2 (component 13, protocol 27): the sender's shown body's bad condition (its Link, or
  // its form's actor), StatusLook. Nothing: none on (or an older sender).
  std::optional<StatusLook> status;
  bool operator==(const PlayerSample&) const = default;
};

// The child's Goron's Bracelet, sent as `hand`: the game wears it as an
// accessory (kind 14), not as hand armor (docs/puppet.md).
inline constexpr std::string_view kChildBraceletPrefix = "Armor_Child_Gauntlet_";

// The only head pieces a puppet wears: the masks, `Armor_Child_Mask_*` (the
// game's ten; there are no adult masks, and the base `Armor_Mask_Base` is none).
// PlayerStatus.EquipHeadArmor also names the Lens of Truth once a player has
// it: `Armor_GlassTruth`, the age-less base actor whose model is the ADULT
// glasses with no animation or physics for their hanging lenses. The game
// never draws that name on Link (it wears Armor_Child_/Adult_GlassTruth only
// while the Lens is in use). Worn and shown on a puppet it drew the adult
// glasses' unposed mesh as orange spikes from the head and shoulders and a
// long streak along the ground on every puppet (row 197; 0.11.6 to 0.11.8).
constexpr bool is_drawn_head(std::string_view name) {
  constexpr std::string_view kPrefix = "Armor_Child_Mask_";
  return name.size() > kPrefix.size() && name.starts_with(kPrefix);
}

// What a player wears and holds (docs/puppet.md, "Equipment"). Each name is
// the game's actor name of that piece, for example "Weapon_Sword_Kokiri" or
// "Armor_Adult_Goron"; an empty name is nothing in that slot. A field that is
// not set is unknown: the sender could not read it, and the receiver keeps
// what it had.
struct Equipment {
  std::optional<std::string> weapon;   // sword
  std::optional<std::string> shield;
  std::optional<std::string> armor;    // tunic
  std::optional<std::string> boots;
  std::optional<std::string> head;     // mask (child), or head armor
  std::optional<std::string> hand;     // gauntlets, or the child's bracelet
  std::optional<std::string> ocarina;
  std::optional<std::string> arrow;    // arrow kind for the bow
  // Bit i set: the game's equipment slot i is drawn (in hand), not sheathed.
  // Slots 0 to 7; see docs/puppet.md for which slot is which.
  std::optional<std::uint8_t> drawn;
  // The item in the game's equipment slot 3 (slingshot, bow), by the name of
  // its actor; "" when the slot is empty. In hand when bit 3 of drawn is set.
  std::optional<std::string> held;
  // The same for the other hand slots: 0 (what is really in the sword hand),
  // 1, 2, 5 and 6. In hand when that slot's bit of drawn is set.
  std::optional<std::string> weapon_slot;
  std::optional<std::string> sub_weapon;
  std::optional<std::string> third_weapon;
  std::optional<std::string> tool;
  std::optional<std::string> sub_tool;
  // The player's colour, 0xRRGGBB. Unset: the player chose none (a receiver
  // uses its slot's colour, coop::protocol::slot_color).
  std::optional<std::uint32_t> color;
  // Bit i set: the piece in slot i burns (its ELink user plays Chemical_Fire,
  // the flame the game's chemistry starts on a lit Deku stick). 0 when none.
  std::optional<std::uint8_t> lit;
  // design-carry-slot P3a: the player's own Link's current item number, as its game holds it (the item object
  // +0x10 of its Player component); -1 none. Unset: not known (an older sender).
  std::optional<std::int32_t> item;
  // design-trial-weapon-looks-0144 P3: 4 bits per slot, the weapon looks its piece wears (EquipComponent::look).
  // Unset: not known (an older sender), as none.
  std::optional<std::uint32_t> look;
  // design-trial-upgrade-aura-0144 P2: the upgrade looks (kinds) the player's own Link wears now, a bit a kind; 0 with
  // no Trial run or in an enemy form. Unset: not known (an older sender), as 0.
  std::optional<std::uint16_t> aura;
  bool operator==(const Equipment&) const = default;
};

// `now` with each field it does not carry taken from `before`: what a
// receiver keeps after a PLAYER_EQUIP, and what a sender sends after a read
// that failed for one frame.
inline Equipment merge_equipment(const Equipment& before, const Equipment& now) {
  Equipment e = now;
  auto keep = [](auto& field, const auto& old) {
    if (!field) field = old;
  };
  keep(e.weapon, before.weapon);
  keep(e.shield, before.shield);
  keep(e.armor, before.armor);
  keep(e.boots, before.boots);
  keep(e.head, before.head);
  keep(e.hand, before.hand);
  keep(e.ocarina, before.ocarina);
  keep(e.arrow, before.arrow);
  keep(e.drawn, before.drawn);
  keep(e.held, before.held);
  keep(e.weapon_slot, before.weapon_slot);
  keep(e.sub_weapon, before.sub_weapon);
  keep(e.third_weapon, before.third_weapon);
  keep(e.tool, before.tool);
  keep(e.sub_tool, before.sub_tool);
  keep(e.color, before.color);
  keep(e.lit, before.lit);
  keep(e.item, before.item);
  keep(e.look, before.look);
  keep(e.aura, before.aura);
  return e;
}

// The colour of a player who chose none: one per player number (1 to 4),
// far apart on the colour wheel. 0 (and anything above 4) gets white.
inline constexpr std::uint32_t slot_color(std::uint8_t player_number) {
  switch (player_number) {
    case 1: return 0x3070FF;  // blue
    case 2: return 0xFF3030;  // red
    case 3: return 0x30D040;  // green
    case 4: return 0xFFC020;  // yellow
    // Protocol 11: up to 16 players, each its own colour.
    case 5: return 0xA040FF;   // purple
    case 6: return 0xFF7A20;   // orange
    case 7: return 0x20D0E0;   // cyan
    case 8: return 0xFF60B0;   // pink
    case 9: return 0xA0FF40;   // lime
    case 10: return 0x20A080;  // teal
    case 11: return 0x9A6030;  // brown
    case 12: return 0x2040A0;  // navy
    case 13: return 0xA02040;  // crimson
    case 14: return 0x909020;  // olive
    case 15: return 0xB0B0B0;  // silver
    case 16: return 0x404040;  // charcoal
    default: return 0xFFFFFF;
  }
}

// PLAYER_EQUIP: a player's equipment, sent reliably on every change and again
// when another player joins. Same player field rules as PLAYER_SAMPLE.
struct PlayerEquip {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  Equipment equipment;
  bool operator==(const PlayerEquip&) const = default;
};

// PLAYER_POSE: the sender's Link skeleton after its animation, for the
// puppet to copy bone by bone (docs/puppet.md, "Pose"). Only the bones that
// move are listed, in increasing bone order, each with the parts it carries:
// the local rotation (one u32, "smallest three": bits 31-30 the left-out largest
// part, then three 10-bit parts over +-1/sqrt2, each at most 1022; protocol 26), translation
// and scale (both scaled by kPoseUnit, so +-4). flags is the game's own bone
// flag byte, passed on unread. skeleton names the skeleton (bone count and a
// check of its layout); a puppet with another skeleton ignores the message.
// A piece in Link's hands (the slingshot, the bow) goes as a pose of its own
// skeleton, every bone, and is written onto the piece of that skeleton.
inline constexpr std::size_t kMaxPoseBones = 512;
inline constexpr float kPoseUnit = 8192.0f;
// A PoseBone rotation's three 10-bit parts are each at most this; 1023 is refused.
inline constexpr std::uint32_t kPoseRotationTop = 1022;
constexpr bool valid_pose_rotation(std::uint32_t r) {
  return ((r >> 20) & 0x3ffu) <= kPoseRotationTop && ((r >> 10) & 0x3ffu) <= kPoseRotationTop &&
         (r & 0x3ffu) <= kPoseRotationTop;
}

namespace pose_part {
inline constexpr std::uint8_t rotation = 1u << 0;
inline constexpr std::uint8_t translation = 1u << 1;
inline constexpr std::uint8_t scale = 1u << 2;
}  // namespace pose_part

struct PoseBone {
  std::uint16_t bone = 0;
  std::uint8_t flags = 0;
  std::optional<std::uint32_t> rotation;
  std::optional<std::array<std::int16_t, 3>> translation;
  std::optional<std::array<std::int16_t, 3>> scale;
  bool operator==(const PoseBone&) const = default;
};

struct PlayerPose {
  std::uint8_t player_number = kPlayerSelf;
  SampleTime time;
  std::uint32_t skeleton = 0;
  std::vector<PoseBone> bones;
  bool operator==(const PlayerPose&) const = default;
};

// OCARINA_NOTE (issue 152): a note the sender's Link starts or stops on the
// Ocarina, relayed to everyone else, who play it on that player's puppet.
// `note` 0: the note held so far was let go; 1 to kOcarinaNotes: the game's
// own note table (OcarinaMgr + 0x40, the SLink assets Ocarina_LowB ...
// Ocarina_HighF in that order), plus one.
inline constexpr std::uint8_t kOcarinaNotes = 19;
struct OcarinaNote {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t note = 0;                     // 0 to kOcarinaNotes
  bool operator==(const OcarinaNote&) const = default;
};

// OCARINA_SOUND (141, design-ocarina-songs-heard): a long Ocarina sound the
// sender's own game started (a song played back, later the "song correct"
// jingle), caught in the emit wrap, never guessed. `id`: the module's fixed
// table (coop_ocarina_sound.h kOcarinaSounds), never a note: 32 to 43 the
// twelve song playbacks, 48 to 63 kept for the jingle. `what`: 1 start, 2
// stop (it left the sender's user), 3 stop all (id 0: the sender's session
// closed). `seq` goes up by one per message (wraps). An older game skips
// the type (unknown_type): nothing is heard there, nothing breaks.
inline constexpr std::uint8_t kOcarinaSoundFirst = 32;
inline constexpr std::uint8_t kOcarinaSoundLast = 63;
namespace ocarina_sound {
inline constexpr std::uint8_t start = 1;
inline constexpr std::uint8_t stop = 2;
inline constexpr std::uint8_t stop_all = 3;
}  // namespace ocarina_sound
struct OcarinaSound {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t id = 0;                       // kOcarinaSoundFirst..Last; 0 with stop_all
  std::uint8_t what = ocarina_sound::start;
  std::uint8_t seq = 0;
  bool operator==(const OcarinaSound&) const = default;
};

// OCARINA_BEND (142, design-ocarina-songs-heard phase 4): the pitch bend and
// vibrato of the note the sender's Link holds, read from the sender's own game
// (OcarinaMgr bytes +0x238 / +0x239, 128 = rest, which the game takes from the
// stick), never from the pad. `pitch` = byte 0x238 - 128 (the game's bend is
// pitch / 128, +/- 2 semitones); `vibrato` = max(0, byte 0x239 - 128), 0 to
// kOcarinaVibratoMost (its depth is vibrato / 128, +/- 12.5 cents). Sent only
// on change, at most 15 a second, and 0/0 at note end; every OCARINA_NOTE puts
// the receiver back at rest. An older game skips the type (unknown_type).
inline constexpr std::uint8_t kOcarinaVibratoMost = 127;
struct OcarinaBend {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::int8_t pitch = 0;
  std::uint8_t vibrato = 0;                  // 0 to kOcarinaVibratoMost
  bool operator==(const OcarinaBend&) const = default;
};

// LINK_SOUND (500, issues 131 and 152): a sound the game itself started on the
// sender's own Link (its SLink user), by the asset's name ("Pl_Voice_Attack",
// "Ocarina_D"), relayed to everyone else, who start the same asset on that
// player's Link with the game's own call. The name is the game's: letters,
// digits and '_', 1 to kMaxLinkSoundChars.
inline constexpr std::size_t kMaxLinkSoundChars = 55;
// PLAYER_LOOK (430): the colours a player chose for the parts of its Link
// (docs/protocol.md, "Looks"; hookshot/src/coop_look.h numbers the parts),
// sent when it changes and again when a player joins; relayed to everyone
// else. Only the set parts are listed, each once, by number (0 to
// kMaxLookParts - 1: a part a build does not know is passed over by it).
inline constexpr std::size_t kMaxLookParts = 64;
struct LookPart {
  std::uint8_t part = 0;
  std::uint32_t colour = 0;   // 0xRRGGBB
  bool operator==(const LookPart&) const = default;
};
struct PlayerLook {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::vector<LookPart> parts;
  bool operator==(const PlayerLook&) const = default;
};

// build-sync-net-lanes-0144 (protocol 27): `piece` 0 the sender's Link's SLink user; kLinkEffectNavi her own Navi's
// sound user (her voice, the game's call: "Voice_*" names), played on that player's fairy. Any other piece is refused.
struct LinkSound {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::string name;                          // the asset's name
  std::uint8_t piece = 0;                    // 0 the Link; kLinkEffectNavi (declared below) her Navi's voice
  bool operator==(const LinkSound&) const = default;
};
// LINK_EFFECT (501, row 310): an effect the game itself started on the
// sender's own Link (its ELink user: the spin charge, the sword trail, Din's
// Fire, Nayru's Love), by its key, relayed to everyone else, who start the same
// key on that player's puppet with the game's own call. kLinkEffectEnd: the
// sender's game no longer plays it (a held loop let go): the others stop it.
// The key follows the LINK_SOUND name rule. `piece`: whose ELink user it is on,
// 0 the Link's own, 1 to kLinkEffectPieces a held piece's (its equipment slot + 1:
// the sword trail `Blur_Default` is the sword's own user's key, not the Link's),
// kLinkEffectNavi (row 316) the sender's own Navi's (her lock-on, attention and
// talk effects), played on that player's fairy. A build before it refuses piece
// kLinkEffectNavi as bad_value: it drops that one message, nothing else.
inline constexpr std::uint8_t kLinkEffectEnd = 0x01;
inline constexpr std::uint8_t kLinkEffectFlags = kLinkEffectEnd;  // every flag this build knows
inline constexpr std::uint8_t kLinkEffectPieces = 8;              // the EquipmentUser's held slots
inline constexpr std::uint8_t kLinkEffectNavi = kLinkEffectPieces + 1;  // her own Navi's ELink user
struct LinkEffect {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t flags = 0;                    // kLinkEffectEnd
  std::string name;                          // the effect's key
  std::uint8_t piece = 0;                    // 0 the Link; 1 to kLinkEffectPieces a held slot + 1; kLinkEffectNavi
  bool operator==(const LinkEffect&) const = default;
};
inline bool valid_link_sound_name(std::string_view name) {
  if (name.empty() || name.size() > kMaxLinkSoundChars) return false;
  for (const char ch : name) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
    if (!ok) return false;
  }
  return true;
}

// ROGUE_WAVE (503, design-element-fx-0152 phase 3): the sender's element sword threw its element at the enemy it is
// locked on (Trial of Courage). A picture only: each other game in its place flies the same band from start to end; the
// enemy's condition goes its own way. An element this build does not know is ignored; an older game skips the type.
inline constexpr std::uint8_t kWaveStorm = 1, kWaveFrost = 2, kWaveFlame = 3;
inline constexpr float kMaxWavePlace = 100000.0f;  // metres from the scene's origin, each axis
struct RogueWave {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t element = kWaveStorm;         // not 0
  std::uint8_t serial = 0;                   // the sender's count of its waves
  Vec3 start{};
  Vec3 end{};
  std::uint8_t lean = 0;  // how the band leans, as the blade did: 1 to 255 for -90 to 90 degrees; 0: not known
  bool operator==(const RogueWave&) const = default;
};

struct Emote {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint8_t id = 0;                       // 1 to kMaxEmoteId
  bool operator==(const Emote&) const = default;
};

// VOICE_FRAME (protocol 11, branch proximity-voip): 20 ms of the sender's
// microphone as one Opus packet (48 kHz mono), or an empty packet with
// voice::end that closes a talk spurt (the gate closed). Channel 5,
// unreliable. The server writes the sender's number and relays it to the
// players in the sender's scene whose Link is within the voice range of the
// sender's (docs/protocol.md, "Voice"); never kept.
// A ceiling, not the size: at 24 kbit/s a frame is about 60 bytes.
inline constexpr std::size_t kMaxVoiceBytes = 400;
namespace voice {
inline constexpr std::uint8_t end = 1u << 0;  // the talk spurt ends here; no audio
}  // namespace voice

struct VoiceFrame {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, the sender relayed
  std::uint16_t sequence = 0;                // +1 per 20 ms frame, wraps
  std::uint8_t flags = 0;                    // voice::end
  std::vector<std::uint8_t> opus;            // 1 to kMaxVoiceBytes; empty with voice::end
  bool operator==(const VoiceFrame&) const = default;
};

// Native puppets phase 3 (docs/native-puppets.md, "Lifting another player";
// docs/protocol.md, "Player lift"). The lifted player's game decides; the
// server only passes each message to the one player it names, and only
// between games that sent LIFT_SHARE.
//
// LIFT_ASK: our Link lifted `lifted`'s copy (the game's own lift). To the
// lifted player only; it answers with LIFT_ANSWER.
//
// `lift` (lift-model, all three messages): the lift's number: each claim on a carried thing is
// numbered. The lifter's game counts its asks
// from 1 (0 is never sent); the lifted game echoes it in every LIFT_ANSWER and
// takes only the LIFT_PLACEs of the lift it took; the lifter takes only the
// answers of its last ask. A late `freed` or `landed` of an older lift (they go
// on two channels) never ends the next one. 0: not numbered (matches any).
struct LiftAsk {
  std::uint8_t player_number = kPlayerSelf;  // the lifter
  std::uint8_t lifted = 0;                   // 1 to 4, not the lifter
  std::uint16_t lift = 0;                    // the lift's number (above)
  bool operator==(const LiftAsk&) const = default;
};

// Why a lift was refused or ended (LIFT_ANSWER).
enum class LiftRefusal : std::uint8_t {
  none = 0,         // taken: the lifter's game drives our place from now on
  busy = 1,         // already lifted, or lifting someone ourselves
  event = 2,        // our Link is in an event (a talk, a cutscene), a load or a menu
  down = 3,         // dead, or down but not out
  not_sharing = 4,  // (the server) the lifted game did not say LIFT_SHARE
  freed = 5,        // (after a yes) the lifted game took its place back
  too_far = 6,      // the lifter's Link is not near ours
  // Our Link's age is not read (0.15.0, owner 2026-12-14: every age is lifted; the name is kept for the wire);
  // after a yes, our age stopped being read while lifted (freed the same way). Builds before 0.15.0 sent it for an
  // adult Link (only a young Link was lifted then).
  not_young = 7,
};
inline constexpr std::uint8_t kLiftRefusalMax = 7;

// LIFT_ANSWER: the lifted game's word on a LIFT_ASK (refusal none = yes), or
// `freed` when a lift it took ends on its side. To the lifter only.
// `player_number` is the lifted player (the server writes it, or names the
// asked player in its own not_sharing answer).
struct LiftAnswer {
  std::uint8_t player_number = kPlayerSelf;  // the lifted
  std::uint8_t lifter = 0;                   // 1 to 4, not the lifted
  LiftRefusal refusal = LiftRefusal::none;
  std::uint16_t lift = 0;                    // the asked lift's number (LiftAsk::lift)
  bool operator==(const LiftAnswer&) const = default;
};

// Where the lifter's game has the lifted player (LIFT_PLACE's phase).
enum class LiftPhase : std::uint8_t {
  held = 1,    // in the lifter's hands
  flying = 2,  // thrown (or set down), not at rest yet
  landed = 3,  // at rest: the lifted game owns its place again (a lift's last place)
};
inline constexpr std::uint8_t kLiftPhaseMax = 3;

// lift-view-0131 (row 382): where the lifter's game has the lifted copy in the
// lifter's own frame: `offset` from the lifter's Link along its right, up and
// forward (metres), and the copy's facing in that frame (flat: right, 0,
// forward; unit). Both read on the lifter's frame of the place.
struct LiftHold {
  Vec3 offset{};
  Vec3 facing{0.0f, 0.0f, 1.0f};
  bool operator==(const LiftHold&) const = default;
};

// LIFT_PLACE: the lifted player's place as the lifter's game shows it, each
// frame of a taken lift; to the lifted player only.
struct LiftPlace {
  std::uint8_t player_number = kPlayerSelf;  // the lifter
  std::uint8_t lifted = 0;                   // 1 to 4, not the lifter
  LiftPhase phase = LiftPhase::held;
  Vec3 position{};
  std::uint16_t lift = 0;                    // the taken lift's number (LiftAsk::lift)
  // lift-throw-0131-2 / row 419: a throw's first flying place carries this
  // field as the throw's MARK (sent as zero; its value is never used): the
  // lifted game's Link is thrown by the game's own throw (the carrier's real
  // Player copy's Lifter there) and flies by its own fall until it lands; no
  // more places follow. Nothing: a plain place. Sent only after `lift`.
  std::optional<Vec3> velocity;
  // lift-view-0131 (row 382): a held place in the lifter's own frame, so the
  // lifted game puts its Link in the hands of the lifter's copy as IT draws
  // that copy (its shown pose lags the lifter's own game by the show delay).
  // Only on a held place; nothing: put at `position` (as every game before).
  std::optional<LiftHold> hold;
  bool operator==(const LiftPlace&) const = default;
};

// LIFT_SHARE (client only): our game takes part in player lifts (its switch
// is on). Sent after WELCOME and every few seconds, as BOMB_SHARE.
struct LiftShare {
  bool on = true;
  bool operator==(const LiftShare&) const = default;
};

}  // namespace coop::protocol
