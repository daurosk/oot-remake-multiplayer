#pragma once

// Mode messages: PvP, difficulty, down but not out, bombs, lifts, forms, Heroes vs Villains.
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
#include "coop/protocol/difficulty_values.hpp"
#include "coop/protocol/messages/objects.hpp"

namespace coop::protocol {

// PvP (protocol 10; docs/protocol.md, "PvP"). Off unless the host turns it
// on; the server's value (set by the host) is the whole session's.

// Most life one PvP hit may take, and most life a PVP_HURT may report:
// quarter hearts (20 hearts).
inline constexpr std::int32_t kMaxPvpLife = 80;

// PVP_MODE: whether players hurt each other in this session. From the server
// to each player when it joins and to everyone on a change: `set_by` is 0
// when the server's start decided it (coop_server --pvp), else the player
// (the host) who changed it. From a player: the host asks for a change
// (`set_by` 0; the server ignores it from anyone but the host).
struct PvpMode {
  std::uint8_t set_by = 0;  // 0 the server, 1 to 4 a player
  bool on = false;
  bool operator==(const PvpMode&) const = default;
};

// PARTY_WAIT_MODE (protocol 19; docs/party-wait.md): whether a player is told to wait for the party before a boss
// door, a locked combat room or a big chest. Off unless the host turns it on. The same rules as PVP_MODE: from the
// server to each player when it joins (only while on) and to everyone on a change, `set_by` 0 when the server's start
// decided it, else the host who changed it; from a player, the host asks for a change (others are ignored).
struct PartyWaitMode {
  std::uint8_t set_by = 0;  // 0 the server, else a player
  bool on = false;
  bool operator==(const PartyWaitMode&) const = default;
};

// DIFFICULTY (protocol 11): how hard the enemies are in this session
// (difficulty.hpp). From the server to each player when it joins and to
// everyone whenever the values in force change: `values` are in force, and
// `set_by` is 0 while nobody has chosen, else the host who chose. From a
// player: the host's choice (`set_by` 0; `custom` holds the sliders, read
// only with the custom level; `values` are not read); the server ignores it
// from anyone but the host and answers with what is in force.
struct Difficulty {
  std::uint8_t set_by = 0;  // 0 nobody, else a player
  bool auto_scale = true;   // the level is multiplied by the player-count factor
  DifficultyPreset preset = DifficultyPreset::normal;  // the level
  DifficultyValues values;  // in force, each within its ends
  DifficultyValues custom{};  // the host's Custom level, chosen or not
  bool operator==(const Difficulty&) const = default;
};

// BOSS_DIFFICULTY (protocol 22): a boss fight's values, fixed from the players
// in the boss room when the boss took its first hit. From the server to a
// player in that room: `players` counted (1 to 16) and the boss values to use
// instead of DIFFICULTY's; `players` 0: DIFFICULTY's again. From a player
// (all else at its default): a boss took a hit in its game.
struct BossDifficulty {
  std::uint8_t players = 0;
  std::uint16_t boss_hp_pct = 100;
  std::uint16_t boss_damage_pct = 100;
  bool operator==(const BossDifficulty&) const = default;
};

// PVP_HIT: the sender's attack reached another player's Link on the sender's
// screen. The server passes it to the victim only, and only while PvP is on;
// the victim's game decides whether it hurts (PVP_HURT).
struct PvpHit {
  std::uint8_t player_number = kPlayerSelf;  // the attacker
  std::uint8_t victim = 0;                   // 1 to 4, not the attacker
  std::uint8_t cause = 0;                    // DamageCause; others kept
  std::int32_t amount = 0;                   // quarter hearts, 1 to kMaxPvpLife
  Vec3 at{};    // where the blow landed
  Vec3 from{};  // where the attacker stood
  bool operator==(const PvpHit&) const = default;
};

// PVP_HURT flags.
namespace pvp_hurt {
inline constexpr std::uint8_t died = 1;     // the hit took the last of the life
inline constexpr std::uint8_t guarded = 2;  // not taken (amount 0): a cutscene, a menu, ...
inline constexpr std::uint8_t known = died | guarded;
}  // namespace pvp_hurt

// PVP_HURT: what a PVP_HIT did in the victim's game (the victim decides).
// Relayed to everyone else, so the attacker's screen shows it.
struct PvpHurt {
  std::uint8_t player_number = kPlayerSelf;  // the victim
  std::uint8_t attacker = 0;                 // 1 to 4, not the victim
  std::int32_t amount = 0;                   // taken: 0 to kMaxPvpLife
  std::int32_t life = 0;                     // left after it: 0 to kMaxPvpLife
  std::uint8_t flags = 0;                    // pvp_hurt; other bits refused
  bool operator==(const PvpHurt&) const = default;
};

// DUNGEON_EVENT (protocol 10, deku-dungeon-2, issues 176 and 196): a room
// gimmick's event (a switch's cutscene, as InsideTheDekuTree_Gimmick_RoomD_PlatformUp)
// started in the sender's game. The others in that scene start the same
// event at once, so its result (platforms up, a ladder down) runs at the same
// time in every game, not only after the sender's cutscene ended and its
// played flag came (docs/dungeon.md, "Live events"). Relayed to the scene,
// never kept.
inline constexpr std::size_t kMaxEventNameChars = 96;

// PLATFORM_CLOCK (protocol 10, branch platforms-b, issues 196 and 194): the
// clock word of each moving platform's driver the sender owns, read at
// `server_time_us` (server time). The others put value + rate x (their
// server time now - server_time_us) into their own word, looped by `cycle`
// when it is over 0 (docs/objects.md, "Moving platforms"). On channel 4 like
// WORLD_MOVE, unreliable: the next one comes a second later. Relayed to the
// sender's scene, never kept.
inline constexpr std::size_t kMaxPlatformTicks = 16;
inline constexpr std::uint64_t kPlatformAsFrameRegion = 0xffff;  // key region: the AS slot 0 frame
// #196: key regions of a mover's GroundControl node (lichii/hook/coop_platforms.h, GroundNode): the wave
// controller's and the rotate controller's, offset kPlatformNodeFrom .. kPlatformNodeTo in the node.
inline constexpr std::uint64_t kPlatformWaveNodeRegion = 0xfffe;
inline constexpr std::uint64_t kPlatformRotateNodeRegion = 0xfffd;
inline constexpr std::uint64_t kPlatformNodeFrom = 0xc0;
inline constexpr std::uint64_t kPlatformNodeTo = 0x140;
inline constexpr std::uint64_t kPlatformActorBytes = 0x600;
inline constexpr std::uint64_t kPlatformComponentBytes = 0x200;
inline constexpr std::uint64_t kPlatformComponents = 0x300 / 8;  // table entries
inline constexpr float kMaxPlatformRate = 10000.0f;
inline constexpr float kMaxPlatformValue = 1.0e7f;

// Down but not out (protocol 11; docs/protocol.md, "Down but not out"): a
// player whose hearts run out is downed, not dead, and a teammate can revive
// them. On unless the host turns it off.

// The host's rules, as DBNO_MODE carries them. The limits are the codec's.
inline constexpr std::uint8_t kDbnoMinBleedS = 10;       // bleed-out time, seconds
inline constexpr std::uint8_t kDbnoMaxBleedS = 240;
inline constexpr std::uint8_t kDbnoMinReviveTenths = 5;  // how long a revive is held, tenths of a second
inline constexpr std::uint8_t kDbnoMaxReviveTenths = 100;
inline constexpr std::uint8_t kDbnoMinReviveLife = 1;    // life a revived player gets, quarter hearts
inline constexpr std::uint8_t kDbnoMaxReviveLife = 80;
// Protocol 26 (design-dbno-boss-revive-grow-0142): in a boss fight each earlier down of the same player makes the
// revive hold this many percent longer (0 off; the server starts with kDbnoBossGrowDefault).
inline constexpr std::uint8_t kDbnoMaxBossGrow = 100;
inline constexpr std::uint8_t kDbnoBossGrowDefault = 25;

// DBNO_MODE: the session's rules. From the server to each player when it
// joins and to everyone on a change: `set_by` is 0 when the server's start
// decided them, else the player (the host) who changed them. From a player:
// the host asks for a change (`set_by` 0; the server takes it from nobody
// but the host).
struct DbnoMode {
  std::uint8_t set_by = 0;         // 0 the server, 1 to kMaxPlayers a player
  bool on = true;
  std::uint8_t bleed_s = 45;       // kDbnoMinBleedS to kDbnoMaxBleedS
  std::uint8_t revive_tenths = 50; // kDbnoMinReviveTenths to kDbnoMaxReviveTenths
  std::uint8_t revive_life = 12;   // kDbnoMinReviveLife to kDbnoMaxReviveLife
  std::uint8_t boss_grow = kDbnoBossGrowDefault;  // 0 to kDbnoMaxBossGrow (protocol 26)
  bool operator==(const DbnoMode&) const = default;
};

// DBNO_STATE states.
enum class DbnoState : std::uint8_t {
  up = 0,
  downed = 1,  // crawling, bleeding out, can be revived
  out = 2,     // nobody was left standing: the game's own death (Game Over) runs
  // Not revived in time: watches a player still up until no enemy is near
  // the players still up, then comes back beside the one watched.
  spectating = 3,
};

// Most bleed-out time a DBNO_STATE may carry, tenths of a second.
inline constexpr std::uint16_t kDbnoMaxLeftTenths = 10 * kDbnoMaxBleedS;

// DBNO_STATE: the sender's own state, as its game decided it. Relayed to
// everyone else; the server keeps the state for its own rules (a downed
// player's enemies go to a player still up) and nothing else.
struct DbnoStatus {
  std::uint8_t player_number = kPlayerSelf;
  DbnoState state = DbnoState::up;
  std::uint16_t left_tenths = 0;  // downed: bleed-out time left; else 0
  std::uint8_t reviver = 0;       // downed: who is reviving (1 to kMaxPlayers, not the player); 0 nobody
  std::uint8_t progress = 0;      // downed with a reviver: 0 to 255 of the revive; else 0
  // Protocol 26: downed: the revive hold the sender's game counts, tenths of a second (kDbnoMinReviveTenths to
  // kDbnoMaxReviveTenths; longer than DBNO_MODE's in a boss fight); else 0. The reviver's ring runs at this pace.
  std::uint8_t hold_tenths = 0;
  bool operator==(const DbnoStatus&) const = default;
};

// DBNO_REVIVE: the sender holds (or let go of) the revive button beside a
// downed player on the sender's screen. The server passes it to that player
// only, and only while the mode is on; the downed player's game decides.
struct DbnoRevive {
  std::uint8_t player_number = kPlayerSelf;  // the reviver
  std::uint8_t target = 0;                   // 1 to kMaxPlayers, not the reviver
  bool holding = false;
  bool operator==(const DbnoRevive&) const = default;
};

// DBNO_THREAT: whether an enemy is near the sender's Link, as the sender's
// own game sees its enemies. Sent by a player who is up, when it changes and
// again every few seconds; relayed to everyone else. A spectating player
// comes back when every player still up says "none near" (or the one it
// watches does, when the others are elsewhere).
struct DbnoThreat {
  std::uint8_t player_number = kPlayerSelf;
  bool enemy_near = false;
  bool operator==(const DbnoThreat&) const = default;
};

// Native puppets phase 2 (docs/native-puppets.md, "Lift a bomb, and stash
// it"; docs/protocol.md, "Bomb hand-over"). BOMB_TAKE (client only): our Link
// lifted the copy of another player's made bomb; give it to us. The server
// asks its owner (HANDOVER_ASK); a yes reaches us as HANDOVER_STATE (the fuse
// left in it), a no as BOMB_ANSWER.
struct BombTake {
  ObjectId id;
  std::uint16_t epoch = 0;  // the owner's epoch as we last had it
  bool operator==(const BombTake&) const = default;
};

// BOMB_ANSWER (server only): why a BOMB_TAKE was refused. Sent only to the
// asker.
enum class BombRefusal : std::uint8_t {
  busy = 1,        // another player's take (or a hand-over) is in flight
  not_a_bomb = 2,  // unknown, not a made Item_Bomb, another scene, or ours already
  stale = 3,       // the epoch is not the owner's now
  kept = 4,        // the owner did not answer (its game keeps the bomb)
};
inline constexpr std::uint8_t kBombRefusalMax = 4;
// BOMB_SHARE (client only): our game takes part in the bomb hand-over (its
// switch is on). Sent after WELCOME and every few seconds; the server asks an
// owner for its bomb, and hands on a bomb whose owner left, only with games
// that said so.
struct BombShare {
  bool on = true;
  bool operator==(const BombShare&) const = default;
};

struct BombAnswer {
  ObjectId id;
  std::uint16_t epoch = 0;  // the owner's epoch now
  BombRefusal refusal = BombRefusal::busy;
  bool operator==(const BombAnswer&) const = default;
};

// PvP on real bodies (native puppets phase 4; docs/native-puppets.md section 5,
// docs/protocol.md "PvP on real bodies"). Sent only by games with
// LICHII_COOP_PVP_NATIVE=1 (off by default). The victim's game decides.
//
// The words of a hit's kind as the game keeps them in its incoming hit record
// (Life +0x250 up to +0x27c, CoopHitReplay::kRecKind..kRecKindEnd): plain
// values, never pointers. In PVP_STRIKE and PVP_RESULT the last word (the
// record's +0x278, 0 in the game's own records) carries the record's strength
// word (+0x2d0: the attack's intensity and knock-back; CoopPvpNative::
// kKindStrength), 0 when the sender had none.
inline constexpr std::size_t kPvpKindWords = 11;
using PvpKind = std::array<std::uint32_t, kPvpKindWords>;
static_assert(kStrikeKindWords == kPvpKindWords);  // the same words of a hit (row 230's ObjectStrike)

// What dealt a strike (PVP_STRIKE's source).
enum class PvpSource : std::uint8_t {
  sword = 1,  // a sword, a stick, the hammer, the body
  shot = 2,   // an arrow, a seed, the hookshot, the boomerang, a nut
  blast = 3,  // a bomb's or bombchu's blast, Din's Fire
  other = 4,
};
inline constexpr std::uint8_t kPvpSourceMax = 4;

// PVP_STRIKE: the sender's game took a hit of its own Link (or of a shot or
// blast it made) on `victim`'s copy, by the game's own collision. To the
// victim only, and only while PvP is on between two PVP_NATIVE games.
struct PvpStrike {
  std::uint8_t player_number = kPlayerSelf;  // the attacker
  std::uint8_t victim = 0;                   // 1 to 16, not the attacker
  std::uint32_t seq = 0;                     // the attacker's own count
  std::uint64_t seen_us = 0;                 // server time of the victim's sample the copy showed
  PvpKind kind{};
  std::int32_t amount = 0;                   // quarter hearts the attacker's game counted (compared, never used)
  PvpSource source = PvpSource::sword;
  ObjectId object{};  // a shot or blast: the attacker's made object; else all zero
  Vec3 at{};      // where the hit landed
  Vec3 copy_at{}; // where the attacker's game showed the victim
  Vec3 from{};    // where the attacker stood
  bool operator==(const PvpStrike&) const = default;
};

// HORSE_HIT (anim-sync-all P3, docs/protocol.md "Horse hits"): the sender's own game hit `owner`'s Epona as its
// copy (CoopRide_Epona, with her hit sensor and a Life its game never lets die). To the owner only; the owner's
// game replays the hit on its real Epona, and her reaction (rearing, running off, throwing her rider) is its own.
// record: the hit as the sender's game took it on the copy (as DAMAGE's protocol 14 tail: the attacker pointer,
// words 0 and 1, and the present word 3 are zero). amount: what the sender's game counted on the copy (Life
// +0x228), so the owner's damage step is given the same hit (as DAMAGE's amount).
struct HorseHit {
  std::uint8_t player_number = kPlayerSelf;  // the hitter: 0 from a client, 1 to 16 relayed
  std::uint8_t owner = 0;                    // the horse's player, 1 to 16, not the hitter
  std::uint32_t seq = 0;                     // the hitter's own count
  std::int32_t amount = 0;                   // 0 or more
  HitRecord record{};
  Vec3 at{};    // where the hit landed (finite)
  Vec3 from{};  // where the hitter stood (finite)
  bool operator==(const HorseHit&) const = default;
};

// The victim's word on a strike (PVP_RESULT's result).
enum class PvpOutcome : std::uint8_t {
  taken = 0,
  guarded = 1,
  guard_broken = 2,
  invincible = 3,     // the game's invincible frames refused it
  late = 4,           // seen_us too old
  out_of_reach = 5,   // not where the victim was at seen_us
  kept_off = 6,       // an event, a menu, a load, another scene, down or dead
};
inline constexpr std::uint8_t kPvpOutcomeMax = 6;

// PVP_RESULT: the victim's game's word on one strike. To every game in the
// victim's scene: the attacker plays a guard's recoil, the others replay the
// kind on their copy of the victim.
struct PvpResult {
  std::uint8_t player_number = kPlayerSelf;  // the victim
  std::uint8_t attacker = 0;                 // 1 to 16, not the victim
  std::uint32_t seq = 0;                     // the strike's
  PvpOutcome outcome = PvpOutcome::taken;
  std::int32_t amount = 0;                   // taken, 0 to kMaxPvpLife
  std::int32_t life = 0;                     // left, 0 to kMaxPvpLife
  PvpKind kind{};
  Vec3 at{};
  bool operator==(const PvpResult&) const = default;
};

// PVP_NATIVE: the sender's game runs PvP on real bodies. Sent after WELCOME
// and every few seconds; relayed to everyone.
struct PvpNative {
  std::uint8_t player_number = kPlayerSelf;
  bool on = true;
  bool operator==(const PvpNative&) const = default;
};

// PLAYER_FORM (row 342 P3, docs/enemy-forms.md "Co-op"): the sender's player is in an enemy form (its game's own
// CoopForm_* actor, its Link hidden on the form's place) or back to Link. `epoch` is the sender's form count, from
// 1, rising at each form start, so a late or repeated message never brings back an old form. On: `kind` is the
// game's enemy name (e.g. Enemy_Stalchild) and `scene` the scene the form is in, both 1 to 64 characters. Off: kind
// empty (scene may be empty). Sent on each change, every kPlayerFormRepeatMs while on, and after a player joins
// (channel 0, reliable). Same player field rules as PLAYER_STATUS. An older reader skips the type and keeps showing
// that player's Link copy at the form's place.
inline constexpr std::uint64_t kPlayerFormRepeatMs = 5000;
struct PlayerForm {
  std::uint8_t player_number = kPlayerSelf;
  std::uint32_t epoch = 0;  // 0 refused
  bool on = false;
  std::string kind;
  std::string scene;
  bool operator==(const PlayerForm&) const = default;
};

// FORM_MOVES (row 342 P3): the moves the sender's driver asked its form (the game's request action verb, as
// OBJECT_SAMPLE component 20's actions), so every other game asks them again on its copy of the form. `seq` counts
// the moves of this epoch, from 1 (0: none yet); `recent` holds the newest kMaxBossChanges, oldest first, seqs
// rising, none 0 and none above seq, every float finite. Sent at each new move and about five times a second while
// the form is on (channel 3, unreliable: a lost message loses no move). Same player field rules.
// design-form-actions-all P2: `variant` is the move's variation (the request's plug name: the game runs the command
// '<verb's name>:<variant>', as BossVariant::name), empty for the plain command; ValidVariantName (printable ASCII, at
// most kMaxBossVariantChars). Written after the action in every record (no per-record length, so an older decoder
// cannot skip it): changed inside protocol 20, which was never released (v0.13.x are protocol 19).
struct FormMove {
  std::uint32_t seq = 0;
  BossAction action;
  std::string variant;
  bool operator==(const FormMove&) const = default;
};
struct FormMoves {
  std::uint8_t player_number = kPlayerSelf;
  std::uint32_t epoch = 0;  // the PLAYER_FORM epoch these belong to; 0 refused
  std::uint32_t seq = 0;
  std::vector<FormMove> recent;
  bool operator==(const FormMoves&) const = default;
};

// KILL_CREDIT (row 342 P3, the kill gate's co-op half): the sender's game owns an enemy that another player's hit
// (their DAMAGE) took from life above 0 to 0, so the death ran in the sender's game and only its own kill record
// went up. `killer` (1 to kMaxPlayers, not the sender) gets the kill: their game raises its own record for `enemy`
// (the dead enemy's actor name, 1 to 64 characters; that game folds a variant to the kind it counts). Channel 0;
// relayed to everyone, read only by the killer's game. Same player field rules. An older reader skips the type.
struct KillCredit {
  std::uint8_t player_number = kPlayerSelf;
  std::uint8_t killer = 0;
  std::string enemy;
  bool operator==(const KillCredit&) const = default;
};

// GRAB_STATE (573, design-form-grab phase 2): the sender's Link is held by `holder`'s enemy form (their game's ReDead /
// Gibdo / Like Like, our game's Foe copy of it: the game's own grab, the sender's game owns the hold) or that hold ended.
// `epoch` is the holder's PLAYER_FORM epoch the hold belongs to (not 0); `seq` counts the sender's holds' changes (a
// later seq wins; the same seq again is a repeat). `flags` bit 0: on; bits 1 to 3: why it ended (GrabEnd, 0 while on);
// bits 4 to 7: 0. Sent at each change, every kGrabRepeatMs while on and once at off (channel 0); relayed to everyone
// else. A receiver that hears no repeat for kGrabLostMs takes the hold as over. An older reader skips the type.
inline constexpr std::uint64_t kGrabRepeatMs = 500;
inline constexpr std::uint64_t kGrabLostMs = 1500;
inline constexpr std::uint8_t kGrabOn = 0x01;
enum class GrabEnd : std::uint8_t {
  none = 0,         // (on)
  released = 1,     // the game's own end: the mash, its time, the throw
  holder_gone = 2,  // the holder's form or Foe copy went (swap, death, left, PvP off)
  ended_here = 3,   // our side ended it (event, downed, scene, no session)
};
struct GrabState {
  std::uint8_t player_number = kPlayerSelf;  // the held player (the sender)
  std::uint8_t holder = 0;                   // 1 to kMaxPlayers, not the held player
  std::uint32_t epoch = 0;
  std::uint16_t seq = 0;
  std::uint8_t flags = 0;
  bool On() const { return (flags & kGrabOn) != 0; }
  GrabEnd End() const { return static_cast<GrabEnd>((flags >> 1) & 0x7); }
  bool operator==(const GrabState&) const = default;
};

// Heroes vs Villains (docs/heroes-villains.md). Sides: 0 Hero, 1 Villain.
enum class HvSide : std::uint8_t { hero = 0, villain = 1 };
inline constexpr std::uint8_t kHvSideOther = 2;  // SIDE_PICK only: the side the player is not on

// SIDE_PICK (580): a player asks for a side (the Side row or /side): 0 Hero, 1 Villain, kHvSideOther. Channel 0,
// client only, never relayed; the server answers with SIDE_STATE.
struct SidePick {
  std::uint8_t side = 0;
  bool operator==(const SidePick&) const = default;
};

// Why a player is on the side SIDE_STATE gives.
enum class SideReason : std::uint8_t {
  taken = 0,          // asked for, or joined as a Hero
  villains_full = 1,  // asked for Villain past the host's number: still a Hero
  mode_off = 2,       // the mode is off: everyone a Hero
  downed = 3,         // a downed Hero asked: switches once up
  lowered = 4,        // the host lowered the number: the newest Villains became Heroes
  round_running = 5,  // asked while a round runs: switches when it ends
  host_picks = 6,     // asked while the host assigns the sides: refused
  infected = 7,       // Infection: a Hero taken out in a round, a Villain until it ends
};

struct ScoreEntry {
  std::uint8_t player = 1;     // 1 to kMaxPlayers
  std::uint8_t banished = 0;   // enemies a Villain was in that this player beat
  std::uint8_t taken_out = 0;  // times this player was taken out as a Hero
  bool operator==(const ScoreEntry&) const = default;
};

// HV_SCORE (588): a round's score, from the server to all after its end. Only the players with something to count.
struct HvScore {
  std::vector<ScoreEntry> players;
  bool operator==(const HvScore&) const = default;
};

// SIDE_SET (585): the host puts a player on a side (hv_sides "host"; /side <name> hero|villain, the host's player
// rows). Channel 0, from the host only, never relayed; the server answers with SIDE_STATE.
struct SideSet {
  std::uint8_t player = 1;  // whom: 1 to kMaxPlayers
  std::uint8_t side = 0;    // 0 Hero, 1 Villain, kHvSideOther
  bool operator==(const SideSet&) const = default;
};

// Heroes vs Villains setup (design-hv-setup-menu-0144, protocol 27): the host stages the mode (heroes_villains on),
// the server checks every player (HV_PREFLIGHT) and the host's Start (HV_SETUP) puts it in force.
enum class HvStage : std::uint8_t { off = 0, staged = 1, started = 2 };

// HV_READY (586): what this game's puppet pack holds for the mode (coop_puppet.json "hv"). Client only, channel 0, never
// relayed; after WELCOME and on change. bits: kHvReadySpirit, kHvReadyKinds (coop/protocol/heroes_villains.hpp).
struct HvReady {
  std::uint8_t bits = 0;
  std::uint8_t kinds_missing = 0;  // kHvKinds the pack has not made
  bool operator==(const HvReady&) const = default;
};

struct HvPlayerCheck {
  std::uint8_t player = 1;  // 1 to kMaxPlayers
  std::uint16_t bits = 0;   // kHvCheck* (heroes_villains.hpp): what fails for this player; 0 ready
  bool operator==(const HvPlayerCheck&) const = default;
};

// HV_PREFLIGHT (587): the server's check of a staged or started setup. Server only, channel 0, to all on a change and
// to a joiner. session: kHvSession* bits; at most kMaxPlayers players, each once.
struct HvPreflight {
  std::uint8_t session = 0;
  std::vector<HvPlayerCheck> players;
  bool operator==(const HvPreflight&) const = default;
};

// HV_SETUP (589), channel 0. From the host: stage started = Start, staged = Stop (the rest not read; from anyone else
// dropped). From the server to all on an accepted start or stop and to a joiner: the stage, the setup number, the flags
// of the start and its place (empty: the whole world; design Phase 2).
struct HvSetup {
  HvStage stage = HvStage::off;
  std::uint32_t number = 0;
  std::uint8_t flags = 0;  // kHvSetupTestAlone
  std::string scene;       // 0 to kMaxActorNameChars
  std::string start;       // 0 to kMaxActorNameChars
  bool operator==(const HvSetup&) const = default;
};

struct SideEntry {
  std::uint8_t player = 1;  // 1 to kMaxPlayers
  HvSide side = HvSide::hero;
  SideReason reason = SideReason::taken;
  bool operator==(const SideEntry&) const = default;
};

// SIDE_STATE (581): every player's side, the session's truth. Server only, channel 0, to all on each change and to a
// player at join. At most kMaxPlayers entries, each player once.
struct SideState {
  std::vector<SideEntry> players;
  bool operator==(const SideState&) const = default;
};

// POSSESS_ASK (582): a Villain's spirit touched an enemy and asks to take it. `kind` its actor name (1 to 64), `at` its
// place (finite), `life` its Life at the take. Client only, channel 0; the server answers with POSSESS_STATE.
struct PossessAsk {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::string kind;
  Vec3 at{};
  std::uint16_t life = 0;
  bool operator==(const PossessAsk&) const = default;
};

enum class PossessStatus : std::uint8_t { released = 0, possessed = 1, died = 2, refused = 3 };

// Why a take was refused or a possession released (0 when neither).
enum class PossessReason : std::uint8_t {
  none = 0,
  not_villain = 1,
  mode_off = 2,
  cooldown = 3,
  kind = 4,
  boss_or_group = 5,
  taken = 6,
  dead_or_gone = 7,
  range = 8,
  event_or_boss_room = 9,
  leash = 10,  // released: too far from the take place
  lives_spent = 11,  // refused: the Villain has no life left
  near_hero = 12,    // refused: the enemy is too near a Hero (hv_near_m)
  engaged = 13,      // refused: the enemy is in a fight or has noticed a Hero
  // Released, from the Villain's game: the game made it leave (a door, a loading zone, a ladder, a crawl, a talk,
  // deep water, a void out, an event). Taken at once, even just after a hit; `none` is the Villain's own press.
  forced = 14,
  no_malice = 15,  // MALICE_STATE only: a raise refused, not enough Malice for one
};
inline constexpr std::uint8_t kMaxRaiseReason = 15;
inline constexpr std::uint8_t kMaxPossessReason = 14;  // POSSESS_STATE's; MALICE_STATE's is kMaxRaiseReason

// POSSESS_STATE (583): a possession began, ended or was refused. `player_number` is the Villain. From the server to
// all on a take (possessed) and to the asker on a refusal; from the Villain's game on a release or a death (killer: the
// Hero, 1 to kMaxPlayers; else 0), relayed to all. `epoch` the object's owner epoch after the take. `cooldown_tenths`
// the Villain's wait before the next take. `revealed` (possessed only): a hit has landed between this Villain and a
// Hero, either way; the server sends the state again when it first does. Channel 0.
struct PossessState {
  std::uint8_t player_number = kPlayerSelf;
  ObjectId id;
  std::uint16_t epoch = 0;
  PossessStatus status = PossessStatus::released;
  PossessReason reason = PossessReason::none;
  std::uint8_t killer = 0;
  std::uint16_t cooldown_tenths = 0;
  bool revealed = false;
  bool operator==(const PossessState&) const = default;
};

// MALICE_STATE (600, protocol 30): a Villain's Malice meter, to that Villain only: when it becomes a Villain, at a
// round's start, when its number of whole raises changes, and as each RAISE_ASK's answer. `ask` 0: the meter alone
// (reason none); else the number of the RAISE_ASK it answers: reason none is allowed (the points are paid), any other
// refused. Server only, channel 0.
inline constexpr std::uint16_t kMaxMalicePoints = 300;
struct MaliceState {
  std::uint8_t player_number = 1;  // the Villain
  std::uint16_t points = 0;        // 0 to kMaxMalicePoints
  std::uint8_t ask = 0;
  PossessReason reason = PossessReason::none;
  bool operator==(const MaliceState&) const = default;
};

// RAISE_ASK (601, protocol 30): a Villain asks to raise one more enemy. `ask` the game's own counter (1 to 255, then 1
// again), `kind` the enemy's actor name (1 to 64), `at` where it is to stand (finite). Client only, channel 0; the
// server answers with MALICE_STATE.
struct RaiseAsk {
  std::uint8_t player_number = kPlayerSelf;
  std::uint8_t ask = 1;
  std::string kind;
  Vec3 at{};
  bool operator==(const RaiseAsk&) const = default;
};

enum class RoundPhase : std::uint8_t { none = 0, running = 1, ended = 2 };
enum class RoundWinner : std::uint8_t { none = 0, heroes = 1, villains = 2 };
enum class RoundGoal : std::uint8_t { survive = 0, banish = 1 };
inline constexpr std::uint16_t kMaxRoundSeconds = 3600;
inline constexpr std::uint8_t kRoundUnlimited = 255;  // RoundEntry::left: no limit

struct RoundEntry {
  std::uint8_t player = 1;               // 1 to kMaxPlayers
  std::uint8_t left = kRoundUnlimited;   // Hero respawns or Villain lives left
  bool operator==(const RoundEntry&) const = default;
};

// ROUND_STATE (584): the round. From the server to all on start, each count change, the end and every 10 s while it
// runs, and to a player at join. From a client (the host only; the server refuses others): phase running starts a
// round, none stops it; the rest is not read. Channel 0, never relayed as sent.
struct RoundState {
  RoundPhase phase = RoundPhase::none;
  RoundWinner winner = RoundWinner::none;
  RoundGoal goal = RoundGoal::survive;
  std::uint16_t seconds_left = 0;  // 0 to kMaxRoundSeconds
  std::vector<RoundEntry> players;
  bool operator==(const RoundState&) const = default;
};

}  // namespace coop::protocol
