// Puppets: a remote player shown as an actor in the local game (plan stage 1
// step 2, docs/puppet.md). No emulator code here, so it is tested on its own.
//
// Two threads:
// - the present thread (CoopHook::OnFrame) calls Publish: it decides what
//   should be shown (Planner) and hands it to the Director;
// - the game's calc thread runs the code cave once per game frame
//   (coop_svc.s). Each `svc #0xf4` from it reaches Director::Step, which
//   reads and writes guest memory directly and returns at most one game
//   function for the cave to call: malloc for a puppet's memory block, the
//   create request, the delete request.
// The pose is written straight into the actor every game frame.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <deque>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/as_vars.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop_as_vars.h"
#include "coop_char_colours.h"  // row 353: GearPiece (a parked real Player's hidden gear)
#include "coop_create_gate.h"  // fix-create-oom-crash-0144: the scene's create gate
#include "coop_elink_heap.h"  // look-donor-room: LookRetry
#include "coop_native_keep.h"  // row 405: the real Player kept on its player's place
#include "coop_native_player.h"
#include "coop_ocarina.h"
#include "coop_follow.h"
#include "coop_lift_player.h"
#include "coop_form_grab.h"  // design-form-grab step 2b: CopyRideGate
#include "coop_magic_record.h"  // owner5c U1: every real Player's magic record mirrors into PlayerStatus.MP
#include "coop_platform_carry.h"
#include "coop_puppet_body.h"
#include "coop_snap.h"
#include "coop_link_sound.h"
#include "coop_puppet_flame.h"
#include "coop_rogue_aura.h"
#include "coop_puppet_sound.h"
#include "coop_puppet_standin.h"
#include "coop_seen.h"
#include "coop_skins.h"  // design-custom-models-0145: installed custom models (MOD_DATA coop/skin)

namespace coop::protocol {
struct Equipment;
}
namespace coop::presence {
class Presence;
}
namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopPuppet {

using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>;  // x, y, z, w
using Mat3 = std::array<float, 9>;  // rows of 3, as the actor holds it

// Offsets into main of build e0f3ccfaf50065ae (docs/puppet.md).
// fix-native-adopt-freeze-cause-0144: at most this many real Players (CoopNativePlayer::IsPlayerActor: remote players'
// CoopNative_* bodies, their characters and _Pvp twins, and local co-op seats' Player_<Age>) besides our own Link. The
// game's main thread hung in the frame after the take of a 5th one while 4 were live: 5 of 5 such takes froze (owner
// logs .3:5190, .4:29870, latest:19798; second tester .1:19722, .3:50331), 665 takes with 0-3 live ran on, and
// "physics load ... real=4" ran fine. Which game table holds 5 players is not known. The Planner gives real Players to
// this many (holders first, then by number); the rest are shown by their look copy; Director never asks for more.
inline constexpr std::size_t kMaxNativeBodies = 4;

namespace addr {
inline constexpr std::uint64_t kCreate = 0x372a70;          // requestCreateActorAsync
inline constexpr std::uint64_t kActorManagerPtr = 0x4e91888;
inline constexpr std::uint64_t kMalloc = 0x14c6c90;
inline constexpr std::uint64_t kRequestDelete = 0xa6490;    // (actor, 0)
// An actor's death by reason (4 PickedUp, 10 LifeDepleted, ...): (L = [component table + 0x1c0], reason, 0, 0), as the
// game's pickup update calls it at main+0x2e89710 (coop_gs_item.h).
inline constexpr std::uint64_t kRequestDeath = 0x3a8bb0;
// What the create puts in the handle slot is a request: its low 16 bits at
// +0 are its state, +8 the actor. SeqExecuteCreateActor's check (0x32bcb30)
// waits for state 3, then takes the actor with 0x36fbd0(request, 1, 0),
// which wakes it (0x94f30) and returns it, and clears the slot. State 4 it
// hands to 0x36fde0(request); 5 and 6 are failures.
inline constexpr std::uint64_t kTakeCreated = 0x36fbd0;     // (request, 1, 0) -> actor
inline constexpr std::uint64_t kDropCreate = 0x36fde0;      // (request)
inline constexpr std::uint64_t kRequestActor = 0x08;
inline constexpr std::uint32_t kRequestReady = 3;
inline constexpr std::uint32_t kRequestDrop = 4;
// The GOT entry the preload walker reads for create argument +0x40.
inline constexpr std::uint64_t kGotCreateDefault = 0x4c7dad0;

inline constexpr std::uint64_t kActorState = 0x2c;
inline constexpr std::uint64_t kActorPosition = 0x31c;
inline constexpr std::uint64_t kActorRotation = 0x328;
// The pending transform the engine's own setter 0xc6fd60(actor, mtx34, 0)
// (the run of OneShotActorRequestSetMtx, 0x28b2050) leaves on an actor with
// no physics body: position at +0x358, rotation rows at +0x364. The actor's
// calc applies it to +0x31c and +0x328; written with them every frame.
inline constexpr std::uint64_t kActorPositionRequest = 0x358;
inline constexpr std::uint64_t kActorRotationRequest = 0x364;
inline constexpr std::uint32_t kStatePresent = 4;
// The game's suspend: off the run list while one of its suspend reasons is set (main+0x1a6608 -> 0x1a67a8: +0x2c = 5).
inline constexpr std::uint32_t kStateSuspended = 5;
// The actor's request word (u32, its step main+0x1a64ac reads it): bits 10-15 are the game's suspend reasons. One set
// on a present actor asks state 5 (main+0x1a6608 -> 0x1a67a8 writes 5 and calls vtable +0xc8); state 5 goes back
// to 4 only once all six are clear (main+0x1a66f0). The only setters are in main+0xadbe0 (0xafe84 and 0xb00a4:
// 0x400 << reason). Read for the log only (pickup-invis-fable-2), never written.
inline constexpr std::uint64_t kActorRequest = 0x30;
inline constexpr std::uint32_t kRequestSuspendReasons = 0xfc00;
// The game's own wake request for a state-5 actor with no reason left (main+0x1a66f0..0x1a6704: orr #0x200000).
inline constexpr std::uint32_t kRequestWake = 0x200000;
inline constexpr std::uint64_t kLinkHolder = 0x08;
inline constexpr std::uint64_t kLinkId = 0x10;
inline constexpr std::uint64_t kHolderActor = 0x40;
inline constexpr std::uint64_t kHolderId = 0x48;

// Animation (docs/puppet.md, Animation). The AS controller is actor +0x270,
// then +0x40, +0x18, +0x18; its slot count at +0x18, slots at +0x20 (0x48
// bytes each, the first 8 point to the slot); slot +0x10 the command name,
// +0xe8 the frame.
inline constexpr std::uint64_t kPlayAs = 0x2022a0;      // (request)
// The request's floats, as the game's own AI node ExecuteASPlayByPlug (main+0xacd500, inputs PlayRate,
// DefaultMorphFrame, ForceFadeInFrame in Node.Product.111.aidefn) fills them: +0x14 PlayRate; +0x18
// DefaultMorphFrame, when >= 0 written to the slot's +0xe8 before the play (kept by the slot; the node saves the old
// value first); +0x1c ForceFadeInFrame, handed to this one play (main+0x2028f0's s1, the slot's +0xec): -1 = the
// slot's default morph from the pose before.
inline constexpr std::uint64_t kPlayRate = 0x14, kPlayDefaultMorph = 0x18, kPlayFadeIn = 0x1c;
inline constexpr float kFadeInDefault = -1.0f;
// crawl-adult-pose: the fade-in from the pose before runs on the slot's own clock, so a play at rate 0 (a held pose:
// the downed adult's DamageLStand at frame 0) never finishes it and the body stays part way between the two (rc17j:
// a downed adult knelt, knees bent and arms out, between standing and the clip's lying frame 0). A held play is
// therefore asked with no fade-in: the clip's own frame shows at once. Every other play keeps the game's default.
constexpr float FadeInFrames(float rate) { return rate == 0.0f ? 0.0f : kFadeInDefault; }
inline constexpr std::uint64_t kSetAsFrame = 0x37b5d70; // (controller, slot, s0 = frame)
inline constexpr std::array<std::uint64_t, 4> kControllerPath{0x270, 0x40, 0x18, 0x18};
inline constexpr std::uint64_t kSlotCount = 0x18;
inline constexpr std::uint64_t kSlots = 0x20;
inline constexpr std::uint64_t kSlotName = 0x10;
// design-forms-487: on form (enemy) bodies this is NOT the clip's frame but the slot's DefaultMorphFrame (the blend
// length, kPlayDefaultMorph's note above): a constant 10.00 on all 10 form moves of the owner's 06:14 log. Its other
// readers (Frame() for Link's puppets, dbno, ride, spawn, navi probe) are unchanged; reports/forms-487.md lists them.
inline constexpr std::uint64_t kSlotFrame = 0xe8;
// design-forms-487 P1: the game's own QueryASIsCurrentCommandFinished (its work function main+0x815660, table slot
// main+0x4a60458; name main+0x3cb2f5a, used by the kinds' modules to end a start clip, Enemy_Wolfos.txt:50, 90).
// From the controller: slot S = [[C+kSlots] + 0x48 * index] (index < [C+kSlotCount]); player P = [S+kSlotPlayer];
// cur = [P+kPlayerCurrent] (0: finished); sel = s8 [P+kPlayerSelect] (negative: finished; the game reads the base
// entry for sel > 3, the module does not answer then); node = [P+kPlayerNodes + 8*sel] (0: finished), state =
// [P+kPlayerStates + 8*sel]; node != cur: a blend from the command before still runs (main+0x814cf0, not finished);
// node's virtual function +kNodeFinishedFn equal to the pointer at main+kDefaultFinishedFnSlot: finished = bit 0 of
// the byte [state+kStateFinished]; any other node type answers by virtual calls (unread here). review-0140-l n1: with
// bit 0 clear the game asks the current node's +0x48 again when the query node's parameter byte ([node+48] -> u8) is
// 1 (L_71008157e0): this read can say "not finished" where the game says finished, never the other way.
inline constexpr std::uint64_t kSlotPlayer = 0x48;
inline constexpr std::uint64_t kPlayerCurrent = 0x50;
inline constexpr std::uint64_t kPlayerSelect = 0x95;
inline constexpr std::uint64_t kPlayerNodes = 0x08;
inline constexpr std::uint64_t kPlayerStates = 0x28;
inline constexpr std::uint64_t kNodeFinishedFn = 0x50;
inline constexpr std::uint64_t kDefaultFinishedFnSlot = 0x4c97d08;
inline constexpr std::uint64_t kStateFinished = 0xa0;
// ExecuteASSyncPartialAnimation's call: 0x3abec10(actor, from slot, to slot,
// node 0, 0) plays the command of one slot on another (request skip-if-same
// 1, the source's rate) through 0x37b59c0. Link's upper body and other
// partial slots are filled this way from slot 0.
inline constexpr std::uint64_t kSyncAsSlot = 0x3abec10;
inline constexpr std::int32_t kMaxAsSlots = 8;  // slots synced from slot 0

// Gear (docs/puppet.md, Equipment): the EquipmentUser is [[actor + 0x270] +
// 0x200]; 0x2df7b20(eu, kind, &char*, state 2, -1, 1, 0) wears the named
// piece in a slot kind, as the game's own GameData path does.
inline constexpr std::uint64_t kEquip = 0x2df7b20;
// Looks G3 (review-looks-0130): the equip call writes OUR save in one place. For boots (kind 9) its
// f_7101013f20, after the piece is made, gets the global GameData manager's `PlayerStatus` struct (0x060890b0)
// member 0x8fc90019, the saved Bool 0x68a50809 (GameDataList: default true, SaveFileIndex 0), and sets it to
// true when it is false: whoever wears the boots, a puppet too. Its only reader is the armor take-off's
// f_71002147a0 (via kUnequipArmor), which then switches the belt materials Mt_Belt_C / Mt_Belt_A. No other kind,
// and none of the other gear calls (kEquipChangeState, kEquipState, kUnequipArmor, kShowHeadArmor,
// kHeadArmorHairBack) reach a GameData write. The game's get there (f_7100179f70) reads only the entry's live byte
// (+0x16), and the set is a push into the Bool queue (f_7100608a10, M + 0x30/0x38/0x40). So for a co-op actor's
// boots the Director's call carries that live byte as Call::hold_one: the runtime makes it read 1 around the game
// call itself and puts back the value it read right after (CoopCallers::HoldOne): the game's get is true, nothing
// is queued, and the saved copy (+0x17, the byte the save takes: docs/flags.md "Functions") and the save-file mask
// are never touched. Their boots are worn whatever our flag is.
inline constexpr std::uint32_t kBootsKind = 9;
// Row 529: 0.13.0-0.13.7 had 0x68a52a09 here, a hash in NO GameDataList (base game, OoT Character Select, every
// Randomizer seed), so BootsLiveByte never found it and no co-op copy wore boots. Checked against the lists
// themselves: PlayerStatus (0x060890b0) member 0x8fc90019 names Bool 0x68a50809 in each of them.
inline constexpr std::uint32_t kBootsWriteFlag = 0x68a50809;
// fix-puppet-gear-unmakeable-0152 (main.flat 1.1.1): when the equip call returns 0. Kinds 0, 1, 5 and 6 (they have a
// hand slot): the slot already holds that very piece in that state (0x2df8160), or the create below. Every other kind
// (armor, accessories, tools) skips that check (0x2df7bdc), so its 0 is always a create the game refused: 0x372a70
// left no request in the piece's cell (0x2df8c34). That create looks the name up in the actor-parameter manager
// M = [[main+0x4c7e238]] (0x2bbd90), which makes ONE record per name asked for and keeps it: a table of
// [M+0x7c] u32 name hashes (Murmur3, seed 0; 0 empty; linear probe) at [M+0x68] beside s16 record numbers at [M+0x70],
// the records ([M+0xa0] of them, 0xd8 each) at [M+0xa8]: +0x14 the name (char[0x40]), +0xc8 its ActorInfo row
// (0x5b3f2c), 0 when the table the game reads has none. A name with no row is refused every time (0x3ae7330).
inline constexpr std::uint64_t kActorParamMgr = 0x4c7e238;
inline constexpr std::uint64_t kParamHashes = 0x68;
inline constexpr std::uint64_t kParamNumbers = 0x70;
inline constexpr std::uint64_t kParamHashCount = 0x7c;
inline constexpr std::uint64_t kParamRecordCount = 0xa0;
inline constexpr std::uint64_t kParamRecords = 0xa8;
inline constexpr std::uint64_t kParamRecordStride = 0xd8;
inline constexpr std::uint64_t kParamRecordName = 0x14;
inline constexpr std::size_t kParamRecordNameSize = 0x40;
inline constexpr std::uint64_t kParamRecordRow = 0xc8;
inline constexpr std::uint64_t kActorParts = 0x270;
// [parts + 0x50]: the actor's physics (0: no body). The engine's setter main+0xc6fd60 tests it to choose between the
// body and the pending transform (kActorPositionRequest).
inline constexpr std::uint64_t kPartsPhysics = 0x50;
inline constexpr std::uint64_t kActorName = 0x260;  // -> the actor's name, a C string
inline constexpr std::uint64_t kPartsEquipmentUser = 0x200;
// Row 499 (reports/design-fix-499.md, main.flat 1.1.1): the game keeps ONE registered player's EquipmentUser.
// M = [[main+0x4c7e0d0]] (the GameData manager, x22 at 0x2df660c-0x2df6614); M+0x470 the registered EquipmentUser,
// M+0x478 [[its actor+0x270]+0x130] (the setup 0x2df6290 writes both only when +0x470 is empty: 0x2df66b8-0x2df66e0).
// The unregister 0x2df9010 zeroes both for ANY Player's EquipmentUser (0x2df908c-0x2df90d0, no "is it this one"
// check), and the menu's wear-all-from-the-save 0xf201b0 returns at once while +0x470 is 0 (0xf201b0-0xf202b4).
inline constexpr std::uint64_t kGameDataMgr = 0x4c7e0d0;
inline constexpr std::uint64_t kMgrPlayerEquip = 0x470;
inline constexpr std::uint64_t kMgrPlayerEquipAux = 0x478;
inline constexpr std::uint64_t kPartsEquipAux = 0x130;   // [parts + 0x130]: what the setup pairs into M+0x478
inline constexpr std::uint64_t kEquipUserActor = 0x18;   // [eu + 0x18]: the EquipmentUser's actor (as wrap 39 reads)
// Row 504 (reports/design-fix-504.md): u32 M+0x468, the id of the actor the game's heal and magic methods send to
// (main+0x33a84f0 reads [x0+1128], ~0 = none: c_296.cpp:19102; 0x33a8630, 0x33a8760 the same). M is the same
// [[main+0x4c7e0d0]] as row 499: the item-give caller loads it at main+0x110d470..0x110d4b8 (c_098.cpp:45533-45550)
// and the give (main+0x110d570) passes it on as x0. The id is an actor's u32 at actor + 0x18 (coop_native_guard.h).
inline constexpr std::uint64_t kMgrHealTarget = 0x468;
inline constexpr std::uint64_t kActorLinkId = 0x18;
// Row 527 (reports/design-fix-527.md 3a): what the game itself puts in M+0x468 is the Player's life receiver,
// [player+0x3e8]: the Player's setup main+0x2e6e854-0x2e6e864 (`ldr w10,[M+0x468]; cmn w10,#1; b.ne; ldr w10,[x22,
// #0x3e8]; str w10,[M+0x468]`, x22 = the Player). Any Player's setup writes it (a copy's real Player, a seat's Link).
inline constexpr std::uint64_t kPlayerLifeReceiver = 0x3e8;
// Row 522 (reports/design-fix-522.md C1): u32 M+0x480, the game's "player actor id": the same setup writes
// [player+0x18] there with no condition (main+0x2e6e868-0x2e6e86c: `ldr w10,[x22,#0x18]; str w10,[M+0x480]`) and an
// event node asks "is this actor THE player" by it (main+0x28d1904-0x28d1930: `ldr w8,[actor+0x18]; ldr w9,[M+0x480];
// cmp`). Every Player's setup overwrites it; nothing restores it.
inline constexpr std::uint64_t kMgrPlayerId = 0x480;
// Row 522 4e (a log line): PlayerStatus.EquipArmor / EquipBoot, the pause menu's choice (coop/host/src/addresses.hpp
// kEquipArmor / kEquipBoot, the hashes PlayerReader::read_equipment reads).
inline constexpr std::uint32_t kEquipArmorFlag = 0x008d7f0c;
inline constexpr std::uint32_t kEquipBootFlag = 0xd107a85d;
// In hand or put away: 0xe34c40(eu, slot, state) is the game's own change of
// an equipment slot's state (the shield node 0x2797850 calls it with slot 4,
// state 1). State 1 is in hand (0x6b6820), 2 put away on the back
// (0xe34c70, the state a piece is worn in). Each sets a bit in the slot's
// byte at EquipmentUser + 0x13bc + slot (2 in hand, 4 put away), which is how
// a call that was taken is told from one that was not. The slot's link is at
// EquipmentUser + 0x20 + 0x18 * slot (u32 id at +0x10, ~0 empty).
inline constexpr std::uint64_t kEquipChangeState = 0xe34c40;
// The game's own read of a slot's state: 0xce7ab0(eu, slot) returns 1 in
// hand, 2 put away, 0 none (read from the dump: a request in the slot's
// byte gives the rodata table at 0x3ef9474: bit 0 -> 0, bit 1 -> 1,
// bit 2 -> 2; with no request, the state the piece itself keeps). The
// puppet's own played animations can draw or put away its pieces too, so
// the director asks this now and then and changes a piece again when the
// game has it otherwise than its player (held-fix).
inline constexpr std::uint64_t kEquipState = 0xce7ab0;
// Taking armor off: 0x10aceb0(eu, index, 0) empties the EquipmentUser's
// armor link `index` (eu + 0xe0 + 0x18 * index, the same {holder, id} shape
// as a hand slot) and deletes its piece. The game's own GameData path
// (0x2df6c80) calls it this way when a PlayerStatus.Equip* armor flag is "":
// kind 7 (head) index 0, 8 (upper) 1, 9 (lower) 2, 10 (hand) 3. It returns
// 0 when there was a piece it could not take off.
inline constexpr std::uint64_t kUnequipArmor = 0x10aceb0;
// A worn head piece shown (#91). The EquipmentUser has one byte per armor
// link at +0x13c4 (link 0 the head; the hand slots' bytes are just before it,
// +0x13bc + slot), whose low two bits say whether the piece is drawn: 2
// shown, 1 not. The equip call and the GameData path leave it alone, so a
// mask worn so was made but never drawn, on the player's own Link too
// (wear-masks, 20261110-155536 and probe2 of 11-18). The game sets it where
// a mask is really put on: its ZR use (0x4b7b20: 2 and 0x4b84b0 to wear, 1
// and 0x4b8240 to take off) and the pause menu's equipment (0xa7aa60), which
// calls 0x33abfa0(owner): eu = [owner + 0x470]; byte = (byte & ~3) | 2; then
// 0x4b84b0(eu), which moves the hair texture for the mask (MaskParam's UV,
// material Mt_Hairs). The director calls it with `owner` = a cell of the
// puppet's block holding its EquipmentUser, minus 0x470.
// 0x4b8240(eu) puts the hair back (the game's take-off).
inline constexpr std::uint64_t kShowHeadArmor = 0x33abfa0;
inline constexpr std::uint64_t kShowHeadArmorEu = 0x470;   // [owner + this] = EquipmentUser
inline constexpr std::uint64_t kHeadArmorHairBack = 0x4b8240;
inline constexpr std::uint64_t kArmorShownBytes = 0x13c4;  // + armor link: low bits 2 shown, 1 not
inline constexpr std::uint32_t kArmorKindFirst = 7;   // ArmorHead
inline constexpr std::uint32_t kArmorKindLast = 10;   // ArmorHand
inline constexpr std::uint64_t kArmorLinks = 0xe0;    // kArmorLinkCount links of kEquipSlotStride
inline constexpr std::uint32_t kArmorLinkCount = 13;
inline constexpr std::uint32_t kEquipStateInHand = 1;
inline constexpr std::uint32_t kEquipStateAway = 2;
inline constexpr std::uint64_t kEquipSlots = 0x20;
inline constexpr std::uint64_t kEquipSlotStride = 0x18;
inline constexpr std::uint64_t kEquipSlotHolder = 0x08;
inline constexpr std::uint64_t kEquipSlotId = 0x10;
inline constexpr std::uint64_t kEquipSlotBits = 0x13bc;
inline constexpr std::uint8_t kEquipBitInHand = 0x2;
inline constexpr std::uint8_t kEquipBitAway = 0x4;
// The byte is a request the game clears when the change is done (seen in a
// two-player run, 2026-11-09), and a setter does nothing when the piece is in
// that state already. The user's slot records (EquipmentUser + 0x4b0, 0xa8
// each) are only logged (LICHII_COOP_DEBUG_ANIM): their byte at +0xa4 read 1
// with the sword out and put away alike (autotest, 2026-11-09), so it is not
// the state.
inline constexpr std::uint64_t kEquipRecords = 0x4b0;
inline constexpr std::uint64_t kEquipRecordStride = 0xa8;
inline constexpr std::uint64_t kEquipRecordInHand = 0xa4;
inline constexpr std::uint64_t kEquipRecordFlags = 0xa0;  // u32, logged only
// The game's own way to move an actor that has a physics body, as the AI
// node ExecuteActorForceSetMtx (run 0x2622e50): write +0x31c..+0x34b, then
// call vtable slot 0x218, which is 0x4c6580(actor, 0) for the vtable every
// actor seen has (docs/objects.md). A plain write is undone within a frame.
inline constexpr std::uint64_t kActorVtable = 0x4b25e18;
inline constexpr std::uint64_t kSetMatrix = 0x4c6580;
// Main's segments as loaded (1.1.1, coord refs main-map.md: "text 0x0, rodata 0x3c47000, data 0x484d000"; rodata's
// start is also CoopSvc::kCaveEnd / CoopGameBuild cave_end; the end is the loaded image's size, 0x4ea0000 bytes of
// the main.flat dump; the actor vtable above lies in data). A function pointer read from a game object is called
// only when it is in text and its vtable in data (Director::NativeGravity).
inline constexpr std::uint64_t kMainTextEnd = 0x3c47000;
inline constexpr std::uint64_t kMainDataStart = 0x484d000;
inline constexpr std::uint64_t kMainEnd = 0x4ea0000;
static_assert(kActorVtable >= kMainDataStart && kActorVtable < kMainEnd);
static_assert(kSetMatrix < kMainTextEnd);
}  // namespace addr

// The slot kinds the puppet wears, in Target::gear order: weapon, shield,
// head, armor, boots (reports/s2-equip-create: kinds 0, 6, 7, 8, 9), and the
// item in the hand slot (kind 5, the bow kind: 0x2df7b20 tests slot 3's link
// for it; the slingshot is a bow to the game).
//
// The rest (branch held-items-2) follows the game's own two enums, read from
// rodata. The 18 slot kinds the equip call takes (0x3ef9490): 0 Weapon,
// 1 SubWeapon, 2 ThirdWeapon, 3 Sheath, 4 Quiver, 5 Bow, 6 Shield,
// 7 ArmorHead, 8 ArmorUpper, 9 ArmorLower, 10 ArmorHand, 11 Tool, 12 SubTool,
// 13 to 16 Accessory1 to 4, 17 Extra. The 8 hand slots (0x3ef2000): 0 Weapon,
// 1 SubWeapon, 2 ThirdWeapon, 3 Bow, 4 Shield, 5 Tool, 6 SubTool, 7 Helmet.
// So the pieces after the held item are: the gauntlets (kind 10, no hand
// slot), and whatever sits in hand slots 1, 2, 5 and 6 (kinds 1, 2, 11, 12:
// which of the Deku stick, boomerang, hookshot, bottle and ocarina uses
// which is for a game run to show; all four are sent and worn the same way).
// The Ocarina (issue 152) is no hand slot: the player wears it as two
// accessories on the belt (Item_Ocarina_Fairy_Holder and Item_Ocarina_Fairy,
// or _Time; both packs have an AccessoryParam, and the player's
// EquipmentUserParam binds Accessory1 and Accessory4 to the bone Pod_B), and
// its playing animations take it in hand. The puppet wears the same two from
// PLAYER_EQUIP's ocarina, in the player's own slots: the Ocarina as
// Accessory1 (kind 13) and the holder as Accessory4 (kind 16). Seen in two
// Hookshot runs (held-ocarina-b, 2026-11-14): the player's EquipmentUser has
// the Ocarina in armor link 8 and the holder in link 12, and a puppet that
// wore them the other way round (holder kind 13, Ocarina kind 16) had the
// holder in link 8 and the Ocarina in link 12, so the link follows the kind.
// Worn swapped, the puppet's Ocarina sat in the holder's slot, and players
// saw it vanish (or something else in the hand) while it played.
inline constexpr std::size_t kGearCount = 13;
inline constexpr std::size_t kGearHead = 2;  // the mask
inline constexpr std::size_t kGearArmor = 3;  // the tunic (Armor_Adult_Goron, Armor_Adult_Zora, ...)
inline constexpr std::size_t kGearBoots = 4;
inline constexpr std::size_t kGearHeld = 5;  // index of the held item
inline constexpr std::size_t kGearHand = 6;  // the gauntlets
inline constexpr std::size_t kGearSubWeapon = 7;
inline constexpr std::size_t kGearThirdWeapon = 8;
inline constexpr std::size_t kGearTool = 9;
inline constexpr std::size_t kGearSubTool = 10;
inline constexpr std::size_t kGearOcarinaHolder = 11;
inline constexpr std::size_t kGearOcarina = 12;
using Gear = std::array<std::optional<std::string>, kGearCount>;
inline constexpr std::array<std::uint32_t, kGearCount> kGearKinds{0, 6, 7, 8, 9, 5,
                                                                  10, 1, 2, 11, 12, 16, 13};
inline constexpr std::array<const char*, kGearCount> kGearNames{
    "weapon", "shield",     "head",         "armor", "boots",   "held",
    "hand",   "sub weapon", "third weapon", "tool",  "sub tool", "ocarina holder", "ocarina"};
// The child's Goron's Bracelet comes as `hand` too (PlayerReader reads it
// from the player's own EquipmentUser), but the game wears it as an
// accessory, not as hand armor: its pack has an AccessoryParam (the adult
// gauntlets an ArmorParam), and the GameData equip path 0x2df6c80 wears
// `Armor_Child_Gauntlet_Goron` with kind 14 (Accessory2, which
// Player_Child's EquipmentUserParam binds to the bone Ph_Bangle). Worn with
// kind 10 it would go to the hand armor link, not where the player has it.
inline constexpr std::uint32_t kBraceletKind = 14;  // Accessory2
// The kind piece `i` named `name` is worn with.
constexpr std::uint32_t GearKind(std::size_t i, std::string_view name) {
    return i == kGearHand && name.starts_with(coop::protocol::kChildBraceletPrefix)
               ? kBraceletKind
               : kGearKinds[i];
}
// design-native-copies-uses-0144 U4: the live use families (CoopNativeInput::kUseCount, checked in coop_puppet.cpp).
inline constexpr std::size_t kLiveUseFamilies = 9;   // (U4 4-6, U3 7-8)
// A worn piece that carries a hit of its own when swung (read-native-copies-uses N-U3: every sword's, the hammer's and
// the Deku stick's WeaponAtk + AttackAllReceipt; the stick's WeaponChemical too), by its game name or its copies
// (_Blade<n>, _CopyGear). The boomerang hits only in flight (no family throws it) and shields are targets: not here.
constexpr bool GearHitsWhenSwung(std::string_view name) {
    return name.starts_with("Weapon_Sword_") || name.starts_with("Weapon_Hammer") ||
           name.starts_with("Weapon_DekuStick") || name.starts_with("Item_DekuStick");
}
// U4: a copy may swing live only when it holds something to swing and every such piece it wears is its harmless
// _CopyGear twin (U2): a sword twin with the game's own hammer or stick worn beside it is not harmless (their swings
// are the same CutS* commands, so the family cannot tell which piece is in hand).
template <typename Worn>
constexpr bool ArmedHarmless(const Worn& worn) {
    bool any = false;
    for (const auto& w : worn) {
        const std::string_view name(w);
        if (!GearHitsWhenSwung(name)) continue;
        if (!name.ends_with("_CopyGear")) return false;
        any = true;
    }
    return any;
}
template <typename Worn>
constexpr bool HammerWorn(const Worn& worn) {
    for (const auto& w : worn) {
        if (std::string_view(w).starts_with("Weapon_Hammer")) return true;
    }
    return false;
}
// Armor (mask, tunic, boots, gauntlets): taken off with addr::kUnequipArmor.
// The bracelet is no armor: it is taken off as the belt pieces are.
constexpr bool GearIsArmor(std::size_t i, std::string_view name) {
    return i < kGearCount && GearKind(i, name) >= addr::kArmorKindFirst &&
           GearKind(i, name) <= addr::kArmorKindLast;
}
// Pieces the game keeps elsewhere while they are put away (seen for the
// slingshot: state 6), so the left-behind check looks at them only in hand.
constexpr bool GearIsCarried(std::size_t i) {
    return i == kGearHeld || (i >= kGearSubWeapon && i <= kGearSubTool);
}
// A piece the game must not make on a puppet (issue 232, 2026-11-16). Worn on
// the puppet, `Weapon_Range_Hookshot` takes the other game down a few seconds
// later: the game's own update of that piece reads a pointer a puppet does not
// have (guest 0x7d8 on BaseProcExecutor, the same missing-Player read patch
// 0002's null page turns into 0 for the create) and the read faults. Seen
// three times in a row, on the frame after `wears held
// 'Weapon_Range_Hookshot' (returned 0x1)`, with every other piece of the same
// player worn fine, and the player never fired it: the piece is stepped by the
// game and cannot follow the puppet, parked or not. The Longshot is the same
// actor family. By name and not by slot: it is the piece the game steps,
// whichever slot sends it.
//
// Root cause (held-piece, 2026-11-16): the read is the one every held piece
// makes (f_7102dcee60 after a held-item change, the wearer's Player
// component at component table +0x358, which a puppet has not). In the
// 0.11.1 to 0.11.3 packs a puppet carries the perception's Physics in its
// component slot 10, so patch 0002's guard (armed by a Link with no slot 10)
// never armed the null page and the read faulted. The module now arms that
// page itself before its first puppet (hookshot/src/coop_null_page.h), and
// the emulator reads 0 there anyway. So such a piece is left off a puppet
// only where null reads cannot give 0 (Director::SetNullReadsZero(false));
// LICHII_COOP_PUPPET_HOOKSHOT=0 leaves it off, =1 wears it, everywhere.
constexpr bool GearIsUnsafe(std::string_view name) {
    return name.find("Hookshot") != std::string_view::npos ||
           name.find("Longshot") != std::string_view::npos;
}
// Row 198 (0.11.9): a coloured copy the puppet wears (`<item>_Look<k>`, or a
// wearer copy `<item>_Blade<n>`) that the game did not make: the piece in its
// equipment slot is another actor (`made`, the game's own item kept from
// before). The equip call returns 1 all the same: the 0.11.9 pack sized the
// copies' AnimationParam too small, the game refused every shield copy, and a
// puppet kept the game's shield, drawn in the viewer's own colours. Said once
// per piece so a refused copy is seen in the log.
constexpr bool CopyRefused(std::string_view worn, std::string_view made) {
    const bool copy = worn.find("_Look") != std::string_view::npos ||
                      worn.find("_Blade") != std::string_view::npos ||
                      worn.find("_Skin_") != std::string_view::npos ||  // (an installed model's gear copy, phase 3)
                      CoopSkins::IsGameGear(worn);  // (the game's own piece kept beside the model we wear)
    return copy && !made.empty() && made != worn;
}
// The equipment slot each of them lands in (seen in the game: the sword in
// slot 0, the shield in slot 4, the slingshot in slot 3); -1: not a piece
// that is drawn or put away.
inline constexpr std::array<int, kGearCount> kGearSlots{0, 4, -1, -1, -1, 3, -1, 1, 2, 5, 6, -1, -1};

// Row 316: player n's live fairy in our game (0: none), where their Navi's LINK_EFFECT keys play. Set by the
// fairies' glue (coop_fairy.cpp, CoopFairy::FairyActor) when it starts; none set (a test, fairies off): her keys wait
// and go stale. Any thread sets it; the calc thread calls it.
using FairyOf = std::uint64_t (*)(std::uint8_t number);
void SetFairyOf(FairyOf of);

// A puppet's memory block, from the game's malloc, kept for the whole run.

namespace block {
inline constexpr std::uint64_t kSize = 0xe00;  // (0xca0 to 0xe00: kAura, design-trial-upgrade-aura-0144 P2; 0xc60 to 0xca0: CoopPuppetFlame::block::kLook*, design-trial-weapon-looks-0144 P3; 0xbe0 to 0xc60: CoopLinkSound::block::kNaviVoice*, build-sync-net-lanes-0144; 0xb88 to 0xbe0: CoopPuppetSound::block::kLong*, design-ocarina-songs-heard; 0xab0 to 0xb88: kWalkRequest; 0xaa0 to 0xab0: kThrowFlyDir; 0xa90 to 0xaa0: kNativeStill) to 0x778: coop_puppet_flame.h's key and handle; then kDress; 0x880 to 0x980: coop_link_sound.h's effect cells (row 310: the Link's, then its held pieces'); then kNativeLook; 0x990 to 0xa10: her Navi's effect cells (row 316); 0xa10 to 0xa60: her Navi's red (CoopLinkSound::block::kNaviRed*); 0xa60 to 0xa80: the third-game hold's link and name (kThirdLink, kThirdName)
// Character Select's colours on the puppet (coop_char_colours.h: names and arguments of its calls).
inline constexpr std::uint64_t kDress = 0x780;      // CoopCharColours::kCellBytes
// Row 11 looks: a real Player's texture copier's argument (CoopNativeLook::kCellBytes).
inline constexpr std::uint64_t kNativeLook = 0x980;
// lift-model-b step 2: a carrier's real Player's actor link to the donor it holds (CoopLiftPlayer::third_hold,
// 0x18 bytes), and the const char* name its lift call is given a pointer to.
inline constexpr std::uint64_t kThirdLink = 0xa60;  // rc17r merge: after her Navi's red cells (0x990 to 0xa60, coop_link_sound.h), where it collided
inline constexpr std::uint64_t kThirdName = 0xa78;
// carry-fable S2/S3 (a copy's slot only: a real Player's kThirdLink is its Lifter's): the link cell our Link's Rider is
// given is kThirdLink too; the throw's velocity (4 x f32) the velocity call points at:
inline constexpr std::uint64_t kSeatVelocity = 0xa80;
// sweep-fix-a A2 (a real Player's slot): the zero velocity (4 x f32) a parked real Player's SetLinearVelocity is given.
inline constexpr std::uint64_t kNativeStill = 0xa90;
// throw-c (a real Player's slot, our carrier's): the flat direction (4 x f32) our thrown Link's mover is given.
inline constexpr std::uint64_t kThrowFlyDir = 0xaa0;
// hold-c (a real Player's slot): the game's own animation request a carrier's real Player is given (0xd8 bytes,
// CoopCarriedPose::WalkRequest).
inline constexpr std::uint64_t kWalkRequest = 0xab0;
// design-trial-upgrade-aura-0144 P2: the upgrade looks' cells (CoopRogueAura::Cells from here, kCellsBytes), after
// the weapon looks' room (CoopPuppetFlame::block::kLookEnd, 0xc98, design-trial-weapon-looks-0144 P3), 16-aligned.
inline constexpr std::uint64_t kAura = 0xca0;
inline constexpr std::uint64_t kCreateArg = 0x000;  // 0x100 bytes
inline constexpr std::uint64_t kName = 0x100;       // {char*, u32 capacity}
inline constexpr std::uint64_t kHandles = 0x110;    // kHandleCount slots of 8 bytes
inline constexpr std::uint64_t kHandleCount = 6;
inline constexpr std::uint64_t kNameText = 0x140;   // kNameCapacity bytes
inline constexpr std::uint32_t kNameCapacity = 0x40;
// The play request for 0x2022a0: +0 actor, +8 name, +0x10 slot, +0x14 rate,
// +0x18 and +0x1c -1.0, +0x20 skip-if-same, +0x28 node (0, as 0x2a95c4).
inline constexpr std::uint64_t kPlayRequest = 0x200;  // 0x30 bytes
// Two name buffers, used in turn: the slot may keep the pointer it was
// given, and a new name in the same buffer would look like the same one.
inline constexpr std::uint64_t kAnimText = 0x240;
inline constexpr std::uint64_t kAnimCapacity = 0x50;  // 64 characters and the 0
// One name cell per gear kind (kGearKinds order), and the char* to each that
// the equip call is given.
inline constexpr std::uint64_t kGearText = 0x300;
inline constexpr std::uint64_t kGearCapacity = 0x40;
inline constexpr std::uint64_t kGearPtr = 0x640;  // kGearCount x 8 bytes (to 0x6a8)
// The EquipmentUser, for the head show call (addr::kShowHeadArmor reads it at
// owner + 0x470: the call is given this cell's address minus 0x470).
inline constexpr std::uint64_t kHeadOwnerEu = 0x6a8;  // 8 bytes (then coop_puppet_sound.h's)
}  // namespace block

// Guest memory, as the director sees it. Failures are quiet.
class Guest {
public:
    virtual ~Guest() = default;
    virtual bool Read(std::uint64_t address, void* out, std::size_t size) = 0;
    virtual bool Write(std::uint64_t address, const void* in, std::size_t size) = 0;
    // A 32-bit word's bits set and cleared in one step, as the game's own ldset/ldclr do (new = (old | set) & ~clear),
    // so a bit the game changes in between is never lost; `before` gets the old word. This default is a plain read and
    // write (fakes, read-only guests); the game's guest (coop_svc.cpp) does it with an atomic on the word.
    virtual bool Fetch32(std::uint64_t address, std::uint32_t set, std::uint32_t clear, std::uint32_t* before) {
        std::uint32_t old = 0;
        if (!Read(address, &old, sizeof old)) {
            return false;
        }
        const std::uint32_t now = (old | set) & ~clear;
        if (now != old && !Write(address, &now, sizeof now)) {
            return false;
        }
        if (before != nullptr) {
            *before = old;
        }
        return true;
    }
};

// Row 499 (reports/design-fix-499.md): the game keeps ONE registered player's EquipmentUser (addr::kGameDataMgr
// +0x470/+0x478). Another player's real Player in our game is a second Player: its teardown (0x2df9010) zeroes the
// slot, and from then on the pause menu's equip (0xf201b0) wore nothing on our Link (or, once a copy registered while
// it was empty, aimed at the copy). The module writes back what the game's own setup writes (0x2df66c0, 0x2df66e0).
struct EquipSlotView {
    std::uint64_t eu = 0;         // our Link's EquipmentUser ([[link+0x270]+0x200], its [eu+0x18] == link)
    std::uint64_t aux = 0;        // [[link+0x270]+0x130]: what the setup pairs into +0x478
    std::uint64_t mgr = 0;        // M = [[main+0x4c7e0d0]]
    std::uint64_t cur = 0;        // [M+0x470]
    std::uint64_t cur_aux = 0;    // [M+0x478]
    std::uint64_t cur_actor = 0;  // [cur+0x18] (0: cur 0 or unreadable)
};
// Reads the slot and our Link's EquipmentUser; nothing when the Link or the manager is not readable or not set up.
inline std::optional<EquipSlotView> ReadEquipSlot(Guest& guest, std::uint64_t main_base, std::uint64_t link) {
    const auto read = [&guest](std::uint64_t a, std::uint64_t& v) { return a != 0 && guest.Read(a, &v, sizeof v); };
    EquipSlotView v;
    std::uint64_t parts = 0, eu_actor = 0, mgr_cell = 0;
    if (main_base == 0 || link == 0 || !read(link + addr::kActorParts, parts) || parts == 0 ||
        !read(parts + addr::kPartsEquipmentUser, v.eu) || v.eu == 0 || !read(v.eu + addr::kEquipUserActor, eu_actor) ||
        eu_actor != link || !read(parts + addr::kPartsEquipAux, v.aux) ||
        !read(main_base + addr::kGameDataMgr, mgr_cell) || mgr_cell == 0 || !read(mgr_cell, v.mgr) || v.mgr == 0 ||
        !read(v.mgr + addr::kMgrPlayerEquip, v.cur) || !read(v.mgr + addr::kMgrPlayerEquipAux, v.cur_aux)) {
        return std::nullopt;
    }
    if (v.cur != 0 && v.cur != v.eu && !read(v.cur + addr::kEquipUserActor, v.cur_actor)) v.cur_actor = 0;
    return v;
}
// What the slot needs from us: nothing (ours, or another actor's we leave alone: a local co-op player's Link), our
// eu (empty, or an actor `dressed` says is ours to dress: another player's copy), or only the +0x478 pair.
enum class EquipRegistration { none, was_empty, was_dressed, aux_only };
inline EquipRegistration EquipSlotNeed(const EquipSlotView& v, const std::function<bool(std::uint64_t)>& dressed) {
    if (v.cur == v.eu) return v.cur_aux == 0 && v.aux != 0 ? EquipRegistration::aux_only : EquipRegistration::none;
    if (v.cur == 0) return EquipRegistration::was_empty;
    return v.cur_actor != 0 && dressed(v.cur_actor) ? EquipRegistration::was_dressed : EquipRegistration::none;
}
// fix-host-tunic-equip-0142: an actor co-op made for another player, by its name: every one is named Coop...
// (CoopNative_<Age>[_Pvp], CoopPuppet_<Age>_<Colour>, as patches-v4 0006/0016's other_player test). The Director lists
// a copy (slot.actor, DressedByUs) only when it takes the actor from its create request, up to seconds after the
// game's Player setup ran and registered the copy's EquipmentUser in an empty M+0x470 (player log bigupload-20261209
// longshot_log.txt:158827 'M+0x470 = 0x105822ea30 (ours: no)' -> :158868 'not ours, not dressed: left' -> :158902
// 'P2: took actor' -> :158919 put back). A menu equip in that window wears the piece on the copy; ours never changes.
// The game's own actors and a local co-op player's Link are never named so.
inline bool ActorNamedCoop(Guest& guest, std::uint64_t actor) {
    std::uint64_t text = 0;
    char head[5] = {};
    return actor != 0 && guest.Read(actor + addr::kActorName, &text, sizeof text) && text != 0 &&
           guest.Read(text, head, 4) && std::string_view(head, 4) == "Coop";
}
// A copy of Link co-op dresses for another player, by its name: a real Player (CoopNative_...), or a puppet or look
// donor (CoopPuppet_...). Not an enemy form (CoopForm_...) or the stand-in (PouchPlayer_...), which we never dress, and
// not our own Link or a local co-op seat's (Player_<Age>).
inline bool ActorNamedCopyOfLink(Guest& guest, std::uint64_t actor) {
    std::uint64_t text = 0;
    char head[12] = {};
    if (actor == 0 || !guest.Read(actor + addr::kActorName, &text, sizeof text) || text == 0 ||
        !guest.Read(text, head, 11)) {
        return false;
    }
    const std::string_view name(head, 11);
    return name == "CoopNative_" || name == "CoopPuppet_";
}
// Review C1 (review-0140-n, design-fix-499 section 3a G1/G2): never write back an EquipmentUser that is being torn
// down. Our own Link's teardown zeroes the slot too; the write is allowed only when the same Link and eu (state 4,
// [parts+0x200] == eu, [eu+0x18] == link: ReadEquipSlot) and the same need were read for kFrames calc frames in a
// row, in the same known scene, with no local event of ours (loading zone, door, warp). Any change (a new Link or eu,
// a scene change or unknown scene, a local event, another need or none) sets the count to 0.
struct EquipGuard {
    static constexpr std::uint32_t kFrames = 3;
    std::uint64_t link = 0;
    std::uint64_t eu = 0;
    std::string scene;
    EquipRegistration need = EquipRegistration::none;
    std::uint32_t frames = 0;
    bool Step(std::uint64_t link_now, std::uint64_t eu_now, const std::string& scene_now, bool local_event,
              EquipRegistration need_now) {
        const bool same = link_now == link && eu_now == eu && scene_now == scene && need_now == need;
        link = link_now;
        eu = eu_now;
        scene = scene_now;
        need = need_now;
        if (link_now == 0 || eu_now == 0 || scene_now.empty() || local_event || need_now == EquipRegistration::none) {
            frames = 0;
            return false;
        }
        frames = same && frames > 0 ? frames + 1 : 1;   // this frame and the ones before it in a row
        if (frames < kFrames) return false;
        frames = 0;   // the write frame: a later need counts anew
        return true;
    }
    void Forget() { *this = EquipGuard{}; }
};
// Design 3a G3: a value WE wrote for a Link that is gone is taken out at once (the slot re-read first; +0x478 only
// while it still holds what we wrote). True when +0x470 was cleared. Only ever removes our own write.
inline bool ClearOurOldEquip(Guest& guest, std::uint64_t main_base, std::uint64_t written_eu, std::uint64_t written_aux) {
    std::uint64_t cell = 0, mgr = 0, cur = 0, cur_aux = 0;
    const std::uint64_t zero = 0;
    if (main_base == 0 || written_eu == 0 || !guest.Read(main_base + addr::kGameDataMgr, &cell, sizeof cell) ||
        cell == 0 || !guest.Read(cell, &mgr, sizeof mgr) || mgr == 0 ||
        !guest.Read(mgr + addr::kMgrPlayerEquip, &cur, sizeof cur) || cur != written_eu) {
        return false;
    }
    if (!guest.Write(mgr + addr::kMgrPlayerEquip, &zero, sizeof zero)) return false;
    if (written_aux != 0 && guest.Read(mgr + addr::kMgrPlayerEquipAux, &cur_aux, sizeof cur_aux) && cur_aux == written_aux) {
        guest.Write(mgr + addr::kMgrPlayerEquipAux, &zero, sizeof zero);
    }
    return true;
}
// Writes what EquipSlotNeed asked (the slot re-read first: written only while it still holds what `v` read).
inline bool WriteEquipSlot(Guest& guest, const EquipSlotView& v, EquipRegistration need) {
    std::uint64_t now = 0;
    if (need == EquipRegistration::none || !guest.Read(v.mgr + addr::kMgrPlayerEquip, &now, sizeof now) ||
        now != v.cur) {
        return false;
    }
    if (need == EquipRegistration::aux_only) {
        return guest.Write(v.mgr + addr::kMgrPlayerEquipAux, &v.aux, sizeof v.aux);
    }
    if (!guest.Write(v.mgr + addr::kMgrPlayerEquip, &v.eu, sizeof v.eu)) return false;
    if (v.aux != 0 && v.cur_aux != v.aux) guest.Write(v.mgr + addr::kMgrPlayerEquipAux, &v.aux, sizeof v.aux);
    return true;
}

// Row 504 (reports/design-fix-504.md + review-504 conditions 1-4): heals (recovery hearts, fairies, potions) and
// magic go to the actor whose id is in M+0x468. A copy of another player (a real Player of the game, made after our
// Link) or a local co-op player's Link may take that id: our Link then got no heal. The id is written back to our
// Link's ONLY while it names one of those (never on ~0 or any other id: solo, cutscenes and games with no copies are
// untouched); M+0x470 (row 499's EquipmentUser) is never written here.
enum class HealTargetKind { none, ours, copy, other };
struct HealTargetView {
    std::uint64_t mgr = 0;          // M = [[main+0x4c7e0d0]]
    std::uint64_t slot = addr::kMgrHealTarget;   // which one-player slot of M: +0x468 (heals) or +0x480 (player id)
    std::uint32_t cur = 0;          // [M+slot]
    std::uint32_t ours = 0;         // our Link's own value: [link+0x3e8] (+0x468) or [link+0x18] (+0x480)
    std::uint64_t equip = 0;        // [M+0x470], logged only (review-504 condition 2)
    HealTargetKind kind = HealTargetKind::none;
    std::uint64_t copy_actor = 0;   // the copy whose id `cur` is (kind copy; 0: a copy seen before, gone now)
    // Ours to take back: kind copy, or (review-504 s6 row504-far) kind none while a copy was made in this co-op
    // session (the game leaves ~0 when the copy holding the id is deleted: far / other-scene players).
    bool take = false;
};
// Reads one of M's one-player slots (`slot`: +0x468 or +0x480) and our Link's own value for it (`id_field` of our
// Link: +0x3e8 or +0x18, read fresh every call, never learned) and says whose it is; nothing when the manager or our
// Link's value is not readable (or ~0). `theirs`: the actors whose value may be taken back (another player's: copies,
// parked PvP Players, local co-op seat Links; never our Link), read at the same `id_field`; `gone_ids`: their values
// seen during this co-op session that may be gone now (a deleted copy's value left in the slot names no actor);
// `take_none`: ~0 is taken back too (never solo; M+0x468: once a copy was made in this co-op session,
// HealSession::copy_seen; M+0x480: copy_seen or a co-op session now, PlayerIdTakesNone). Any other value (an actor that is none of these) is left.
inline std::optional<HealTargetView> ReadOnePlayerSlot(Guest& guest, std::uint64_t main_base, std::uint64_t link,
                                                       std::uint64_t slot, std::uint64_t id_field,
                                                       const std::vector<std::uint64_t>& theirs,
                                                       const std::set<std::uint32_t>& gone_ids, bool take_none,
                                                       bool take_other = false) {
    HealTargetView v;
    v.slot = slot;
    std::uint64_t cell = 0;
    if (main_base == 0 || link == 0 || !guest.Read(link + id_field, &v.ours, sizeof v.ours) || v.ours == 0xffffffffu ||
        !guest.Read(main_base + addr::kGameDataMgr, &cell, sizeof cell) || cell == 0 ||
        !guest.Read(cell, &v.mgr, sizeof v.mgr) || v.mgr == 0 || !guest.Read(v.mgr + slot, &v.cur, sizeof v.cur)) {
        return std::nullopt;
    }
    if (!guest.Read(v.mgr + addr::kMgrPlayerEquip, &v.equip, sizeof v.equip)) v.equip = 0;
    if (v.cur == v.ours) {
        v.kind = HealTargetKind::ours;
    } else if (v.cur == 0xffffffffu) {
        v.kind = HealTargetKind::none;
    } else {
        v.kind = HealTargetKind::other;
        for (const std::uint64_t actor : theirs) {
            std::uint32_t id = 0;
            if (actor != 0 && actor != link && guest.Read(actor + id_field, &id, sizeof id) && id == v.cur) {
                v.kind = HealTargetKind::copy;
                v.copy_actor = actor;
                break;
            }
        }
        if (v.kind == HealTargetKind::other && gone_ids.count(v.cur) != 0) v.kind = HealTargetKind::copy;
    }
    v.take = v.kind == HealTargetKind::copy || (v.kind == HealTargetKind::none && take_none) ||
             (v.kind == HealTargetKind::other && take_other);
    return v;
}
// Row 504 / 527 (reports/design-fix-527.md 3a): the heal target M+0x468 against our Link's life receiver
// [link+0x3e8] (what the game's setup writes there, main+0x2e6e860). `players`: another player's REAL Players only
// (native copies, parked PvP Players, seat Links: the actors whose setup can write the slot); an old-style puppet or
// donor has no receiver at +0x3e8 and is never compared. Row 526's learning (HealOwnId) is gone: it learned a copy's
// value after a reload (F2) and often never learned (F3).
inline std::optional<HealTargetView> ReadHealTarget(Guest& guest, std::uint64_t main_base, std::uint64_t link,
                                                    const std::vector<std::uint64_t>& players,
                                                    const std::set<std::uint32_t>& gone_ids = {},
                                                    bool take_none = false) {
    return ReadOnePlayerSlot(guest, main_base, link, addr::kMgrHealTarget, addr::kPlayerLifeReceiver, players, gone_ids,
                             take_none);
}
// Row 522 (reports/design-fix-522.md 4b): the game's player id M+0x480 against our Link's actor id [link+0x18].
// `theirs`: every actor of another player (as the heal keeper's list); their +0x18 is the actor id the setup writes.
// fix-dpad-shortcuts: in a co-op session (take_none) ANY other id is taken back too, not only a listed one. The only
// writer of M+0x480 is a Player's setup (main+0x2e6e86c, no condition), so while our Link lives another id is always a
// wrong one; a copy whose setup ran before the Director listed it (a create request still in flight, a Pvp/carry
// Player, a copy dropped before it was bound) left "the player" on that id until our next reload (player log #530:
// 0xdbb 'names none of the other players' actors: left' for ~4000 lines): D-pad shortcuts, equip and triggers dead.
// Solo (take_none false) is untouched. M+0x468 keeps the listed-only rule (its setup write is conditional). Inside our
// own event an unlisted id is left until the event ends (PlayerIdThroughEvent).
inline std::optional<HealTargetView> ReadPlayerIdSlot(Guest& guest, std::uint64_t main_base, std::uint64_t link,
                                                      const std::vector<std::uint64_t>& theirs,
                                                      const std::set<std::uint32_t>& gone_ids = {},
                                                      bool take_none = false) {
    return ReadOnePlayerSlot(guest, main_base, link, addr::kMgrPlayerId, addr::kActorLinkId, theirs, gone_ids,
                             take_none, take_none);
}
// fix-v4-17-audit-risks (audit-v4-17-crash-risks finding 1): an UNLISTED id (kind other) is taken back only outside
// our own event. In our event a Player of the event itself (an age swap at the Master Sword, an event's own Player,
// a new Link set up while the old one still reads state 4) may be the one the event's nodes ask for by M+0x480;
// taking it back there is the #346 deadlock for an actor we do not know. A listed copy's or a gone copy's id is still
// taken back through the event (#346); an unlisted one waits for the event's end (fix-dpad-shortcuts' case: outside).
inline bool PlayerIdThroughEvent(const HealTargetView& v) { return v.kind != HealTargetKind::other; }
// Row 504 round 2 (review-504 s6 row504-far): what the heal keeper remembers for the whole co-op session (not one
// Link's life: a far player's copy is deleted, often before our Link changes scene). Cleared when the co-op session
// ends (not connected and no local seats) with no copy left; solo / co-op idle never set copy_seen.
struct HealSession {
    static constexpr std::size_t kMax = 64;   // the oldest id goes first
    std::set<std::uint32_t> gone_ids;
    std::deque<std::uint32_t> order;
    bool copy_seen = false;   // a copy (slot, parked PvP Player or local seat actor) was seen in this session
    bool coop = false;        // fix-discord-u12: this frame's `coop` (connected, or local seats asked for)
    // One calc frame: `coop`, a co-op session is connected or local seats are asked for; `any_copy`, a copy actor
    // exists now; `ids`, the readable ids of this frame's copies.
    void Frame(bool coop_now, bool any_copy, const std::vector<std::uint32_t>& ids) {
        if (!coop_now && !any_copy) {
            End();
            return;
        }
        coop = coop_now;
        copy_seen = copy_seen || any_copy;
        for (const std::uint32_t id : ids) {
            if (id == 0xffffffffu || !gone_ids.insert(id).second) continue;
            order.push_back(id);
            if (order.size() > kMax) {
                gone_ids.erase(order.front());
                order.pop_front();
            }
        }
    }
    void End() { *this = HealSession{}; }
};
// fix-discord-u12 (player log #531, 0.13.7: M+0x480 = 0xffffffff from line 254685 to 316708 and 319971 to 331272, our
// Link 0x63b7 alive the whole time and never put back; 5 of the 22 quick-switch menu openings fall there, and the R item
// choice, the D-pad shortcuts and equip act on "the player" by M+0x480). The ~0 writer is main+0xb2ed28 (and
// 0xb2ed40 for M+0x468) in 0xb2ed00, called only at +0x240 of the teardown virtual 0xb2efc0 of an actor with a player
// part, M = [main+0x4e78e28] (design-fix-522's scan read M only through the GOT main+0x4c7e0d0 and missed this direct
// cell): a copy of another player deleted at a load (far player, other scene) takes "the player" with it, and our
// Link, kept over the load, runs no setup to write its id again. patches-v4 0038 (coop.playerIdClear) skips that call
// for another player's Player; this keeper stays the second line (v3, a copy not yet listed, an unknown writer). ~0 while our Link lives in a co-op session is that teardown's, so
// M+0x480 takes ~0 back whenever the session is on (connected or local seats), not only once a copy was seen in it
// (HealSession::copy_seen, cleared by any frame that is neither connected nor with a copy). Solo: never. M+0x468 keeps
// copy_seen (its own setup writes it only when ~0; review-504 s6's "connected, no copy yet: left").
inline bool PlayerIdTakesNone(const HealSession& s) { return s.copy_seen || s.coop; }
// As EquipGuard (row 499 C1): a write only on the kFrames-th calc frame in a row with the same Link, the same copy's
// id (or ~0, HealTargetView::take) in M+0x468, the same known scene and no local event of ours (loading zone, door, warp).
// `through_event` (#346, M+0x480 only): our own event does not stop the count. The game's event nodes ask "is this
// actor THE player" by M+0x480 (main+0x28d1904), so a copy's id there during our cutscene (the Deku Tree's Emerald
// after the blue warp, an item get) is never matched and the event waits for good; waiting for the event's end was a
// deadlock. Safe there: every Player's setup stores M+0x480 with no condition (main+0x2e6e86c), so a write during a
// load is replaced by our next Link's own store. M+0x468 keeps the event gate: our setup writes it only when it is ~0
// (main+0x2e6e854), so an id written there during a load would stay.
struct HealGuard {
    static constexpr std::uint32_t kFrames = 3;
    std::uint64_t link = 0;
    std::uint32_t cur = 0;
    std::string scene;
    std::uint32_t frames = 0;
    bool Step(std::uint64_t link_now, const HealTargetView& v, const std::string& scene_now, bool local_event,
              bool through_event = false) {
        const bool same = link_now == link && v.cur == cur && scene_now == scene;
        link = link_now;
        cur = v.cur;
        scene = scene_now;
        if (link_now == 0 || scene_now.empty() || (local_event && !through_event) || !v.take) {
            frames = 0;
            return false;
        }
        frames = same && frames > 0 ? frames + 1 : 1;
        if (frames < kFrames) return false;
        frames = 0;
        return true;
    }
    void Forget() { *this = HealGuard{}; }
};
// Writes our Link's own value to the view's slot (M+0x468 or M+0x480; re-read first: only while it still holds the
// value `v` read). 4 bytes.
inline bool WriteHealTarget(Guest& guest, const HealTargetView& v) {
    std::uint32_t now = 0;
    if (!v.take || !guest.Read(v.mgr + v.slot, &now, sizeof now) || now != v.cur) {
        return false;
    }
    return guest.Write(v.mgr + v.slot, &v.ours, sizeof v.ours);
}

// Row 522 C2 (reports/design-fix-522.md 4c): whether row 499's G3 takes our written EquipmentUser out of M+0x470 this
// frame. Cleared at once when the Link is gone (0), another Link, dressed by us, or a readable view shows another eu
// (the eu may be freed). KEPT only for one unreadable frame of the same Link whose last readable view had the eu we
// wrote (Dyson's 0.13.4 log: same Link and eu before and after 'taken out'). No timer.
inline bool EquipWrittenGone(std::uint64_t link, bool dressed, std::optional<std::uint64_t> view_eu,
                             std::uint64_t written_link, std::uint64_t written_eu, std::uint64_t last_link,
                             std::uint64_t last_eu) {
    if (written_eu == 0) return false;
    if (link == 0 || dressed || link != written_link) return true;
    if (view_eu) return *view_eu != written_eu;
    return !(last_link == link && last_eu == written_eu);
}

// One game function for the cave to call.
struct Call {
    std::uint64_t function = 0;          // absolute
    std::array<std::uint64_t, 8> x{};    // x0 to x7
    std::array<std::uint64_t, 4> stack{};// what the function sees at sp
    float s0 = 0.0f;                     // the first float argument
    // The call runs a copy's own game code (its AI: the native boss sync's brain and action calls): what the game
    // creates or deletes inside it is the game's own doing, judged as any (a copy enemy's own shot or minion is
    // stopped), not the module's own (CoopActorEvents::Ours).
    bool copy_game = false;
    // Looks G3: a guest byte that must read 1 while this call runs, put back to what it was as soon as it returns
    // (CoopCallers::HoldOne, around the game call itself). 0: none.
    std::uint64_t hold_one = 0;
};

// A remote player's animation, as PLAYER_SAMPLE field 7 carries it.
struct Anim {
    std::string name;  // the AS command
    float frame = 0.0f;
    float rate = 1.0f;
};

// Whether a sample's frame follows its player's animation, given the sample before it (same slot). A playing pose
// (rate above 0) whose frame stands still from one sample to the next (same command, the same frame) is sent at a
// fixed frame: the sender does not follow the frame (an older build's carried pose of a lifted player, "Eaten",
// sent at frame 0 rate 1; this build sends none since design-carry-free-actions P3). The copy then plays on at the rate, and its frame is not set back to
// the sample's (which would snap the loop back to frame 0 on every sample). A real player's playing animation
// moves on between samples, so its frame is followed as before; a new command or the first sample is followed.
inline bool FrameFollowed(const std::string& before_name, float before_frame, const Anim& now) {
    return !(now.rate > 0.0f && !before_name.empty() && now.name == before_name && now.frame == before_frame);
}

// coop/host/scene.hpp's Visibility, for a puppet that exists.
enum class Show { show, hold, hide };

// What one puppet should show.
// The text in the "real Player parked (...)" log line: never empty. `why` is the show state's (a cutscene, riding,
// ocarina), `park_why` the planner's when that is empty; a parked Player with neither is waiting to wear its look.
inline std::string ParkReasonText(bool throw_clear, const char* why, const char* park_why) {
    if (throw_clear) return "clear of our thrown Link";
    if (why != nullptr && *why) return why;
    if (park_why != nullptr && *park_why) return park_why;
    return "waiting to wear their look";
}

// design-boss-target-all-0151 T1 (FIGHT KEEP): while a steered boss (ours or a copy of another's) is in its fight in our
// scene and a remote player is within kFightKeepAreaM of it, their real-Player copy (the only body a boss may aim at)
// is never parked 500 m up for an action: it is hidden IN PLACE at their sampled place (draw off, input off, not a
// lock-on target, gravity 0 as any park), so the boss's slot 0 always names a body standing where the player is.
// N1 fallback: within kFightKeepNearM of our Link it parks as before (our Link's place stands for theirs there).
inline constexpr float kFightKeepAreaM = 40.0f;  // = CoopBossAim::kAreaM
inline constexpr float kFightKeepNearM = 3.0f;
// fix-meg-height-0152: 'held': a boss of ours holds that copy by its own search (nothing sets another target on it, so
// our Link's place never stands for theirs, and it stands where that copy stands): kept at any distance.
inline bool FightKeep(bool in_fight, float area_m, float our_link_m, bool held = false) {
    return in_fight && (held || (area_m <= kFightKeepAreaM && our_link_m > kFightKeepNearM));
}
// larvae-targets-2-5: with small enemies in the fight a player in an action, or in lift reach, is kept in place near our Link
// too: a larva keeps its player until they are downed, gone or truly hidden, and 500 m up it could not perceive them.
// Bosses still leave such a player out (FightCandidatePlace without `helper`).
inline bool FightKeepHelpers(bool helpers, bool in_fight, float area_m) {
    return helpers && in_fight && area_m <= kFightKeepAreaM;
}
// Where a parked real Player is put: 'lift' above its place, or at its place when kept for a fight.
inline Vec3 ParkSpot(const Vec3& place, bool fight_keep, float lift) {
    Vec3 spot = place;
    if (!fight_keep) spot[1] += lift;
    return spot;
}

struct Target {
    std::uint8_t number = 0;  // the player; 0 is the debug puppet
    std::string actor;        // the actor pack name
    Vec3 position{};
    // jitter-b (coop_follow.h): how fast `position` moves, metres a second, as of
    // Input::made_ms. Unset (local players, the debug puppet): drawn where `position` is.
    std::optional<Vec3> velocity;
    // design-sync-smoothness-0152 P5 (presence's Pose::slide): what a body WE pose (a puppet, a donor) is drawn off
    // `position` after a hole in their samples, gone in ~250 ms. Never for their real Player (NativeKeep): it walks to
    // `position` by itself. Read through SlidPlace / SlidVelocity.
    Vec3 slide{};
    Vec3 slide_velocity{};
    Mat3 rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
    // jitter-3: the same rotation as a quaternion, as of Input::made_ms (remote players only):
    // followed to each game frame (coop_follow.h Turner). Unset: `rotation` as it is.
    std::optional<Quat> turn;
    Show show = Show::show;   // hold: frozen as it is; hide: parked out of sight
    const char* park_why = "";  // why their real Player is parked when `why` is empty (ParkReasonText); literals only
    const char* why = "";     // for the log when `show` changes ("our cutscene", ...); string literals only
    std::optional<Anim> anim;
    std::uint32_t anim_serial = 0;  // goes up with each received animation
    // Row 307: the player's AS variables (PLAYER_SAMPLE component 8), written into a character's puppet's AS
    // (coop_as_vars.h Writer). Unset: an older sender, nothing written.
    std::optional<coop::protocol::AsVars> as_vars;
    // What the player wears, in kGearKinds order; unset: not known yet,
    // "" nothing (not taken off yet; the puppet keeps what it has).
    Gear gear;
    // PLAYER_EQUIP's drawn bits: bit i set when the player's equipment slot i
    // is in hand (sword out, shield on the arm). Unset: not known.
    std::optional<std::uint8_t> drawn;
    // PLAYER_EQUIP's lit bits (issue 248): bit i set when the piece in their
    // slot i burns. Unset: not known (an older build), as 0.
    std::optional<std::uint8_t> lit;
    // design-trial-weapon-looks-0144 P3: PLAYER_EQUIP's look, 4 bits per slot i (bits 0-1 element: 0 none, 1 frost,
    // 2 flame, 3 storm; bit 2 Edge; bit 3 Powder: CoopPuppetFlame::LookKey) the piece in their slot i wears. Unset:
    // not known (an older build), as 0.
    std::optional<std::uint32_t> look;
    // design-carry-slot P3a: PLAYER_EQUIP's item, their own Link's current item number (-1 none). Unset: not known.
    std::optional<std::int32_t> item;
    // design-trial-upgrade-aura-0144 P2: PLAYER_EQUIP's aura, the upgrade looks their Link wears (0: none, or an older
    // sender). Kept playing on the body shown while it is heard (effects_heard).
    CoopRogueAura::Kinds aura = 0;
    // The player's colour, 0xRRGGBB (coop_colors.h): the puppet is tinted
    // with it while live. Unset: no tint.
    std::optional<std::uint32_t> color;
    // Character Select: for a character's puppet, what its colour routine is given (Director::Dress): the
    // player's Customize options (CoopLookShare::CustomOf, bits 0 to 23) and their character from bit 32.
    // 0: no character's puppet.
    std::uint64_t custom = 0;
    // The player's newest OCARINA_NOTE, played on the puppet (issue 152).
    CoopPuppetSound::Wanted ocarina;
    // LINK_SOUNDs received since the last frame, near enough to hear
    // (coop_link_sound.h): the director takes each one once.
    std::vector<CoopLinkSound::Sound> sounds;
    // design-ocarina-songs-heard: OCARINA_SOUNDs received since the last frame (the player's own slot plays them),
    // whether a start may begin (shown, within CoopLinkSound::kHearDistance) and whether sounding ones stop
    // (hidden, or past CoopPuppetSound::kLongKillDistance).
    std::vector<CoopPuppetSound::LongEvent> ocarina_sounds;
    bool ocarina_heard = false;
    bool ocarina_silence = false;
    // design-nayru-puppet: the player is heard this frame by the Planner's rule (shown and InHearing), whether a key
    // came or not: the Director then carries their held Link effects to whichever of their bodies is shown.
    bool effects_heard = false;
    // Row 11 looks (coop_native_look.h): while `actor` is the real Player_<Age>, the copy the player would have
    // without it (their tunic copy, look copy, slot colour): the Director keeps it made and parked out of sight as
    // number kDonorBase + `number`, and the real Player wears its textures. Empty: none.
    std::string donor;
    std::uint64_t look_key = 0;   // Planner::LookKey of the player, with `donor` (NativeLookFailed)
    // Row 11 animations (Planner::NativeMoves): with `donor`, the player does what only their puppet shows (a sword
    // swing, a roll, an item...): their real Player is kept, parked out of sight with no input, and the donor is
    // drawn as their puppet. Back to the real Player = show/hide only: the real Player is never deleted for it.
    bool native_parked = false;
    // design-boss-target-all-0151 T1: with native_parked, kept at their place (FightKeep), not lifted.
    bool fight_keep = false;
    // fix-meg-height-0152: a boss of ours holds it by its own search (FightHeld): fight_keep in every park but a carry.
    bool fight_held = false;
    // fix-native-player-far-fallback-0144: Remote::sample_age_ms (CoopNativeKeep::PutCounts); unset: not known.
    std::optional<std::uint64_t> sample_age_ms;
};
// THE rule for "is this target drawn" (design-form-damage D3 step 1 removed design-forms-pvp-hit P1's unseen hurt
// body: a formed player's every body is hidden, their Foe is their hit body).
inline bool TargetDrawn(const Target& t) { return t.show != Show::hide; }
// P5: where a posed body is drawn and how fast that place moves. Held (their cutscene): where the samples say.
inline Vec3 SlidPlace(const Target& t) {
    if (t.show == Show::hold) return t.position;
    return {t.position[0] + t.slide[0], t.position[1] + t.slide[1], t.position[2] + t.slide[2]};
}
inline std::optional<Vec3> SlidVelocity(const Target& t) {
    if (!t.velocity || t.show == Show::hold) return t.velocity;
    const Vec3& v = *t.velocity;
    return Vec3{v[0] + t.slide_velocity[0], v[1] + t.slide_velocity[1], v[2] + t.slide_velocity[2]};
}

// design-native-copies-default-0144 P3: equipment in hand on another player's real Player. The Director runs Hold
// (the game's change state) and the lit flame on the real Player as on a puppet; a piece counts as in hand there only
// once the game's slot byte took it (Pending::hold) and the game's own Player code does not keep putting it away
// (N-E1: two put-aways within kFightMs = a fight; that slot is not counted for kFightingMs, so a player with it drawn
// stays on their look donor). The Planner's PlainMove takes a drawn bit as plain only when it is counted here.
namespace NativeGear {
inline constexpr std::uint64_t kFightMs = 2000;
inline constexpr std::uint64_t kFightingMs = 10000;
inline constexpr std::uint64_t kLineMs = 5000;
// The slots (bits, as PLAYER_EQUIP's drawn) that are in hand on the real Player and count for the Planner.
inline std::uint8_t InHand(std::uint8_t in_hand, std::uint8_t known, std::uint8_t fighting) {
    return static_cast<std::uint8_t>(in_hand & known & ~fighting);
}
// Their drawn bits are plain for the real Player: unknown (an older sender) or every drawn piece in hand on it.
inline bool DrawnPlain(const std::optional<std::uint8_t>& drawn, std::uint8_t in_hand) {
    return !drawn || (*drawn & ~in_hand) == 0;
}
}  // namespace NativeGear

// design-form-damage D3 step 1: one player's PvP bodies at the end of a calc frame with their live Foe `foe` (0 none).
// With a Foe: it is the shown hit body (LivePvpActor) and the lock-on target (LivePvpAimActor); the _Pvp body that held
// the shown place goes to the parked ones (`parked`: CopyLives keeps holding its Life, the lock-on switches it off and
// hands a lock on it to the Foe). Without one: nothing changes.
namespace FoeBodies {
struct Swap {
    std::uint64_t parked = 0;  // the body moved out of the shown place (0 none)
};
inline Swap Apply(std::uint64_t foe, std::uint64_t& shown, std::uint64_t& parked_one, std::uint64_t& aim) {
    Swap s;
    if (foe == 0) return s;
    if (shown != 0 && shown != foe) {
        s.parked = shown;
        if (parked_one == 0) parked_one = shown;
    }
    shown = foe;
    aim = foe;
    return s;
}
}  // namespace FoeBodies
// Row 11 looks: the number of player n's parked look donor is kDonorBase + n (no player's: never a bit of a mask,
// never a protocol number, never a local player's, coop_local_game.h).
inline constexpr std::uint8_t kDonorBase = 0x40;
// Row 408: a copy's fresh spare after a lift (Director::FreshCopies) is kFreshBase + the copy's number (a donor's too:
// up to 0x80 + 0x40 + kMaxPlayers), parked as a donor is: never a player's or a donor's number.
inline constexpr std::uint8_t kFreshBase = 0x80;
// The player a slot number is for: a donor's (kDonorBase + n) is player n's, any other number its own. Every lookup of
// a player's look or shown copy by a slot's number goes through it (a donor has no look of its own).
inline constexpr std::uint8_t PlayerOf(std::uint8_t slot_number) {
    return slot_number > kDonorBase && slot_number <= kDonorBase + coop::protocol::kMaxPlayers
               ? static_cast<std::uint8_t>(slot_number - kDonorBase)
               : slot_number;
}
// design-nayru-puppet: the slot whose body plays player t's held Link effects this frame (Nayru's Love): their own
// (the real Player, or their only puppet) when `native_shown` (Director::NativeShown), else their donor standing in;
// 0 when they are not heard this frame (Target::effects_heard) or t is not a player's target.
inline std::uint8_t HeldEffectsSlot(const Target& t, bool native_shown) {
    if (!t.effects_heard || t.number < 1 || t.number > coop::protocol::kMaxPlayers) return 0;
    return native_shown ? t.number : static_cast<std::uint8_t>(kDonorBase + t.number);
}
// Row 376: whose poses a slot's actor takes in the full-body pose copy (Director::PoseFrame, and the check in
// Director::Next that lets the copy drive it). A look donor drawn as player n's puppet (kDonorBase + n, shown while
// n's real Player is parked: walking, a swing, an item...) takes player n's, as their plain puppet does; a donor
// not drawn (parked out of sight) none (0); any other slot its own number. The pose tracks are kept per player
// number (coop_pose.cpp), so a donor looked up by its own slot number found none and played the bare AS command:
// the Player's walk command ("Move") is a blend on its own speed variables, which a puppet with no input leaves
// at 0, so it slid along with no walk cycle.
inline constexpr std::uint8_t PoseNumberOf(std::uint8_t slot_number, bool drawn) {
    const std::uint8_t player = PlayerOf(slot_number);
    return player != slot_number && !drawn ? std::uint8_t{0} : player;
}

struct Input {
    std::uint64_t main_base = 0;  // 0: no game, nothing is done
    std::string scene;            // the local scene; "" not known
    // Row 448: our own cutscene runs (Plan's `local_event`: a loading zone, door, song warp, ...). The game's event
    // owns what our Link's Lifter carries then: no let-go call of ours (Director::LetGoFirst).
    bool local_event = false;
    std::vector<Target> targets;
    // When the targets were worked out (steady ms; 0 not known): the director takes
    // each place forward from then to its own game frame (coop_follow.h).
    std::uint64_t made_ms = 0;
    // The local game's drawing, from the renderer's camera (coop_camera.h).
    // A puppet created while the game loads a scene (the scene is already
    // readable) is made but never drawn, so a create waits for the drawing
    // (Director::Drawn). `camera`: a camera has been seen since start; false
    // (no camera, or a test) creates at once, as before.
    bool camera = false;
    std::uint64_t drawn_since_ms = 0;  // the current unbroken run of drawn frames; 0 none
    // A create waits until the wanted actor has stayed the same this long:
    // while the other game loads, its age reads adult for a moment, and a
    // wrong-age puppet is made and dropped. 0 (a test) creates at once.
    std::uint64_t settle_ms = 0;
    // fix-charsel-black-screen-0144: no create while the game has no Link of ours (CoopPose::FindPlayer finds none:
    // the game is making its player: Character Select's field swap, a save or area load, an age change). A create
    // then goes into the game's actor queue the player's own create waits on (his MinusMenuToMain: a fade to black,
    // a SceneTransition pause, SceneRequestCreateResidentActors with IsWaitBaseProcRequestEmpty, WaitCreateActor), and
    // a copy made then can take the very memory the new player is made in (owner 12-15 run .1: P6's copy 'took actor
    // 0x105f252650', our old Link's own address, under his fade; the new Link never came: a black screen). Set by the
    // real game (StampDrawing); a test leaves it off and creates as before.
    bool link_gate = false;
};

Mat3 QuatToMatrix(const Quat& q);  // rows; normalises q, identity if it is 0

enum class Phase { no_block, allocating, idle, creating, live, deleting };
const char* PhaseText(Phase phase);
const char* ShowText(Show show);  // "show", "hold", "hide"

// fix-epona-seat-ride-command-0144: a real Player's gravity scale (Director::NativeGravity). 0 parked out of sight or
// in the air with its player (JUMP); 1 shown, and 1 parked on the ground beside its horse copy while it waits for the
// seat (`horse_ground`: it lands by the game's own Land -> Wait before the ride call; never with the horse seat off).
constexpr float NativeGravityScale(bool parked, bool air, bool horse_ground) {
    return horse_ground ? 1.0f : parked || air ? 0.0f : 1.0f;
}

class Director {
public:
    using Log = std::function<void(const std::string&)>;
    // `verbose`: a status line per puppet every second (LICHII_COOP_DEBUG_PUPPET).
    // `anim`: a line for each animation played or frame set (LICHII_COOP_DEBUG_ANIM).
    explicit Director(Log log = {}, bool verbose = false, bool anim = false);
    // The Link puppets' director runs the pose copy (coop_pose.h); others, such
    // as the fairies', do not.
    void SetPoseCopy(bool on) { pose_copy_ = on; }
    // Row 307: the AS variables probe (coop_as_vars.h, LICHII_COOP_AS_VARS_PROBE=1, reads only).
    void SetAsVarsProbe(bool on) { as_vars_probe_on_ = on; }
    // Row 319 (LICHII_COOP_DEBUG_VOICE, reads only): each puppet's and our Link's sound user name, what the
    // puppet plays and each of the player's sounds started on it (the lines LICHII_COOP_DEBUG_ANIM also gives).
    void SetDebugVoice(bool on) { debug_voice_ = on; }
    // The sound debug lines are on (LICHII_COOP_DEBUG_ANIM or LICHII_COOP_DEBUG_VOICE).
    bool VoiceLines() const { return anim_ || debug_voice_; }
    // Character Select's colour routine (PackCharacterColours): main's offset and the 16 bytes it begins with.
    // offset 0: none, no colours on a character's puppet.
    // The sound list each puppet's row names (PackSoundLists): added to its "spawned" line.
    void SetSoundLists(std::map<std::string, std::string, std::less<>> lists) { sound_lists_ = std::move(lists); }
    void SetCharacterApply(std::uint64_t offset, const std::array<std::uint8_t, 16>& head) {
        character_apply_ = offset;
        character_apply_head_ = head;
        character_apply_state_ = 0;
        dress_not_made_ = 0;
    }
    // Move each puppet with the game's own setter as well (addr::kSetMatrix),
    // once a frame: for an actor with a physics body, such as the fairy.
    void SetMatrixCall(bool on) { matrix_call_ = on; }
    // Row 408's lift-over remake (AfterLiftFrame + FreshCopies), on by default; the fairies' director turns it
    // off (sweep-fix-a A1: a fairy is never lifted, but its slots share their player's number and so its lift state).
    void SetAfterLift(bool on) { after_lift_ = on; }
    // Tint each live puppet in its target's colour with this strength (the
    // alpha of the game's hit-flash colour, coop_colors.h); 0, the default,
    // writes no colour (the fairies' director).
    void SetTint(float strength) { tint_ = strength; }
    // Whether the game's reads through a puppet's missing components give 0
    // here (the emulator; Hookshot once its null page is armed). Without that
    // a GearIsUnsafe piece stays off the puppet (issue 232). Default: yes.
    // (Atomic: Hookshot's create hook may turn it off on another thread.)
    void SetNullReadsZero(bool on) { null_reads_zero_.store(on); }
    // design-carry-slot P2: the game's selected-item step is wrapped (patch 0066, said by Hookshot's hello): a piece
    // still taken off a real Player is unexpected, so Undressed wears it again once (not kRewearTries times).
    void SetItemStepWrapped(bool on) { item_step_wrapped_.store(on); }
    // A piece Equip leaves off the puppet: nothing is made for it, and the
    // piece its slot may still hold is neither put away nor re-worn.
    bool LeftOff(const std::string& name) const;
    // Tunic puppets (CoopPuppet_<Age>_<Colour>) found not to work: the mod is
    // a pack from before the colours (two create timeouts of that actor while
    // no tunic puppet has spawned yet), or one spawned without a Player_ model
    // (kTunicModelCheckMs). The planner uses the plain puppet for these. Any
    // thread.
    std::vector<std::string> FailedTunics() const {
        std::lock_guard lock(tunic_mutex_);
        return {tunic_failed_.begin(), tunic_failed_.end()};
    }
    // How long after a tunic puppet spawns its model is checked.
    static constexpr std::uint64_t kTunicModelCheckMs = 3000;
    // CoopPuppet_<Age>_<Colour>, not the plain CoopPuppet_<Age>.
    static bool IsTunicActor(std::string_view name) {
        constexpr std::string_view kBase = "CoopPuppet_";
        return name.substr(0, kBase.size()) == kBase &&
               name.find('_', kBase.size()) != std::string_view::npos;
    }
    // fix-character-puppet-refused-0152: a puppet with an actor of its own look: a Character Select character's
    // (CoopPuppet_<Age>_C<nnn>) or a custom model's (_Skin_<id>), its quiet copy and twins too. A tunic puppet that
    // spawned proves nothing for it: refused or timed out, it falls back whatever tunic_proven_ says (OwnLookFails).
    static bool IsOwnLookPuppet(std::string_view actor);
    static constexpr int kOwnLookTimeouts = 2;  // create timeouts in a row of one player's

    // Any thread. The next frame of the cave uses it.
    void SetInput(Input input);

    // The game's calc thread, at each `svc #0xf4`. `after_call`: the cave
    // made the call returned last time and `result` is its x0. Returns the
    // next call, or nothing for "done for this frame".
    std::optional<Call> Step(Guest& guest, bool after_call, std::uint64_t result,
                             std::uint64_t now_ms);

    struct SlotView {
        std::uint8_t number = 0;
        Phase phase = Phase::no_block;
        std::uint64_t block = 0;
        std::uint64_t actor = 0;
        std::string actor_name;
        std::string anim_name;  // what was last played on it
        std::size_t strays = 0; // actors of its player still being deleted
        bool parked = false;    // row 11 animations: a real Player parked out of sight (its input: none)
        // Row 11 first run: its strays that are real Players (CoopNative_<Age>) still in the game: until gone they
        // get a still pad (CoopPlayerInput::Wraps::SetStill), never the local pad.
        std::vector<std::uint64_t> stray_players;
        Show shown = Show::show;  // design-forms-pvp-hit: Slot::shown (poses) and Slot::seen (drawn), for tests
        Show seen = Show::show;
        // owner8 boomerang stun: their AS command now (its target's), "" none. What the body SHOWS while the pose copy
        // moves it (anim_name is cleared then) or the game runs it (a real Player): CoopColors::ShownAnim reads it first.
        std::string their_anim;
        // design-epona-p4-fail-0144 P3: a real Player bound to its horse copy's seat (mounting, riding, getting off): no
        // input, so its own ride states never steer, get off or start a ride by themselves.
        bool horse_seated = false;
    };
    std::vector<SlotView> Slots() const;  // the calc thread, or tests
    // fix-director-slots-cross-thread-0153: any thread: Slots() as they were at the start of the calc thread's last
    // frame (KeepSlotsSeen). The present thread's readers use this one: slots_ changes under them.
    std::vector<SlotView> SlotsSeen() const;
    // fix-solo-frame-leaked-totals-0153: whether a real Player asked for in this scene may still land with no slot
    // listing it: a timed-out create still watched, or one no longer watched (a load ends them all), or one asked
    // for since SlotsSeen's copy was made (the next frame's copy lists it as creating). Any thread (the
    // present thread asks it; the calc thread works it out each frame, LatePlayerNow).
    bool LatePlayerLeft() const { return late_player_left_.load(); }
    // The same: our scene with no session and no extra local players, when nothing calls SetInput any more ("" none
    // read): the last session's clean-up still sees the loads.
    void SetScene(std::string scene);
    // Every live puppet, for co-op's own Customize colours (coop_char_colours.h): its actor, its block's dress
    // cells, its player's options (Target::custom, 0 for Link) and whether it is a character's puppet that the
    // mod's own routine dresses (Dress, verified at its place). The calc thread.
    struct DressView {
        std::uint8_t number = 0;   // the slot's (a donor's: kDonorBase + n)
        std::uint8_t player = 0;   // PlayerOf(number): whose look it wears
        std::uint64_t actor = 0;
        std::uint64_t cell = 0;
        std::uint32_t custom = 0;   // (CoopCharColours::ForModel: a character puppet's parts as the mod's options)
        bool character = false;
        bool mods_routine = false;
        std::string actor_name;   // (a puppet made again as another actor starts anew)
        std::optional<std::uint32_t> eyes{};   // the player's eye colour, exact (ForModel: part 18 Link, 21 a character)
        std::optional<std::uint32_t> hair{};   // the player's hair colour (ForModel: part 19 Link, 20 a character)
    };
    std::vector<DressView> DressTargets() const;
    // Row 11 looks: each live real Player of a remote player with its look donor (Target::donor), for
    // CoopNativeLook::Copy. `donor` 0 while the donor is not live yet; `cell` the real Player's block's kNativeLook.
    struct LookView {
        std::uint8_t number = 0;
        std::uint64_t actor = 0;
        std::uint64_t donor = 0;
        std::uint64_t cell = 0;
        std::string donor_name;   // (another donor actor starts the copy anew)
        std::uint64_t look_key = 0;   // Target::look_key
        // Equipment handles (bit = handle = the slot of kGearSlots) of the carried pieces (GearIsCarried: the held
        // item, the tools) their player has none of now: CoopNativeLook::Copy's `idle_handles`.
        std::uint32_t idle_handles = 0;
        bool room_wait = false;   // look-donor-room: its donor waits for room in the effect heap (ELinkRoomWait)
    };
    std::vector<LookView> NativeLooks() const;
    // Row 11 animations: the look Dresser's word (CoopNativeLook::Dresser::Dressed): player `number`'s real Player
    // `actor` wears its player's look (0: none does). Any thread; read by the next calc frame.
    void SetNativeDressed(std::uint8_t number, std::uint64_t actor) {
        if (number >= 1 && number <= coop::protocol::kMaxPlayers) native_dressed_[number].store(actor, std::memory_order_relaxed);
    }
    // design-boss-target-steer-0142 phase 0: player `number`'s real Player that wears their look (SetNativeDressed's
    // last word), 0 none. Any thread.
    std::uint64_t NativeDressedActor(std::uint8_t number) const {
        return number >= 1 && number <= coop::protocol::kMaxPlayers ? native_dressed_[number].load(std::memory_order_relaxed)
                                                                     : 0;
    }
    // design-look-mismatch: the look Dresser's word (CoopNativeLook::Dresser::Undressed): the equipment handles
    // (bits) where player `number`'s real Player and its donor differ (0: none). Never a reason to drop the real
    // Player: Equip wears a piece the game took off again (Undressed). Any thread; read by the next calc frame.
    void SetNativeUndressed(std::uint8_t number, std::uint32_t handles) {
        if (number >= 1 && number <= coop::protocol::kMaxPlayers) native_undressed_[number].store(handles, std::memory_order_relaxed);
    }
    // Any thread: bit n set while puppet n's actor is live in this scene and
    // shown or held (not parked for a hide), as of the last calc frame. The
    // fairies follow it, so a Navi never shows without her puppet (issue 145).
    std::uint32_t LiveMask() const { return live_mask_.load(std::memory_order_relaxed); }
    // Any thread (row 469): bit n set while player n is wanted shown here (a target in our scene, not hidden), their
    // LiveMask bit is clear, and their copy will not come: the game refused it kRefusedFast times in a row (a streak
    // only a made create or their leaving ends: the tunic/native fallbacks do not), or they have been wanted and not
    // live for kNoCopyMs (a create timeout + a retry, a randomizer hold, any failure not counted as a refusal). Their
    // name tag, marker and Navi then show at their network place (scene.hpp marker_shown) instead of nothing.
    std::uint32_t NoCopyMask() const { return no_copy_mask_.load(std::memory_order_relaxed); }
    // design-no-pack-visible-players-0143 (coop_puppet_standin.h): the ages whose remote players this game shows by the
    // game's own PouchPlayer_<Age> (bit 0 child, bit 1 adult): CoopStandIn::Decide says stand-in, or the name tag only
    // once that age's stand-in failed (then the Director asks for it no more: StandInEnded). The planner names the
    // stand-in for them (Planner::SetStandInAges). Phase 1: rules (a) and (b) (SetStandInPack), and the test switch
    // LICHII_COOP_STANDIN. Any thread.
    std::uint8_t StandInAges() const;
    bool StandInEnded(bool adult) const;
    // Decide's answer and reason for an age now (the log line's why; tests).
    CoopStandIn::Out StandInWhy(bool adult) const { return StandInDecide(adult); }
    void SetStandInSwitch(CoopStandIn::Switch sw) {
        std::lock_guard lock(tunic_mutex_);
        standin_switch_ = sw;
    }
    // Rule (a), the players' Director only (CoopPuppetConfig::Configure): no puppet pack known at start (!HasPack() or
    // PackMissingWhy() not empty) and the reason in words ("" = no manifest found).
    void SetStandInPack(bool missing, std::string why) {
        std::lock_guard lock(tunic_mutex_);
        standin_pack_missing_ = missing;
        standin_missing_why_ = why.empty() ? std::string("no manifest found") : std::move(why);
    }
    // The chat's notice (CoopPackNotice::TakeLines): a stand-in was made in this run; an age ended at the name tag
    // only (rung 4); the switch is 0 (names only, as before). Any thread.
    struct StandInNoticeState {
        bool made = false;
        bool names_only = false;
        bool off = false;
        bool shown = false;  // phase 2: a stand-in is shown now (the "pack is ready" line is looked for only then)
    };
    static constexpr std::uint64_t kStandInShownMs = 2000;  // shown this lately = shown now
    // 'steady_ms': the steady clock now (SteadyMs, the same clock StandInFrame notes the shown frame by).
    StandInNoticeState StandInNotice(std::uint64_t steady_ms) const {
        StandInNoticeState s;
        s.made = standin_made_.load(std::memory_order_relaxed);
        const std::uint64_t shown_ms = standin_shown_ms_.load(std::memory_order_relaxed);
        s.shown = shown_ms != 0 && steady_ms >= shown_ms && steady_ms - shown_ms <= kStandInShownMs;
        s.names_only = standin_names_only_.load(std::memory_order_relaxed);
        std::lock_guard lock(tunic_mutex_);
        s.off = standin_switch_ == CoopStandIn::Switch::off;
        return s;
    }
    // Row 469: wanted and not live this long = no copy here (10 s create timeout + one 5 s retry).
    static constexpr std::uint64_t kNoCopyMs = 15000;
    // Any thread (native puppets phase 4, coop_pvp_native.h): player `number`'s copy actor while it is a live,
    // present `_Pvp` actor in this scene, as of the last calc frame; 0 otherwise (a plain copy, none, a load).
    // rc17 (native-pvp-0130): the body SHOWN for that player: their real Player's PvP twin while it is shown, its
    // _Pvp look donor while the twin is parked (a swing, a roll, the shield ...). Hits and replays go to this one.
    std::uint64_t LivePvpActor(std::uint8_t number) const {
        return number < live_pvp_actor_.size() ? live_pvp_actor_[number].load(std::memory_order_relaxed) : 0;
    }
    // design-form-damage D3 step 1, any thread (CoopFormCopiesGame, once a frame): each player's live Foe copy
    // (CoopFormFoe_<X>, PvP on for them), 0 none. The next calc frame makes it their LivePvpActor and
    // LivePvpAimActor (FoeBodies::Apply), so hits on it are read, replays and stuns go to it, and CopyLives holds it.
    void SetFormFoes(const std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1>& foes) {
        for (std::size_t n = 0; n < foes.size(); ++n) form_foe_[n].store(foes[n], std::memory_order_relaxed);
    }
    // rc17 (native-pvp-0130): player `number`'s other live _Pvp body, parked (the hidden twin or the hidden donor),
    // 0 otherwise. Only the copies' Life hold (CopyLives) takes it, so the body shown at the next swap is already
    // held: the swap is show/hide, a frame apart.
    std::uint64_t LivePvpParkedActor(std::uint8_t number) const {
        return number < live_pvp_parked_.size() ? live_pvp_parked_[number].load(std::memory_order_relaxed) : 0;
    }
    // Row 433 (rc13): EVERY parked live _Pvp body of player `number` (0 = an empty place), not only the one
    // LivePvpParkedActor keeps: since rows 408/423 a lift adds more of them at once (the fresh spare hidden 500 m
    // under until swapped in, the lifted copy parked there before its delete, beside the parked twin or donor).
    // The lock-on switch (CopyAim) and its hand-over read all of them, so none is left a target far away.
    static constexpr std::size_t kPvpParkedMax = 4;
    std::array<std::uint64_t, kPvpParkedMax> LivePvpParkedActors(std::uint8_t number) const {
        std::array<std::uint64_t, kPvpParkedMax> out{};
        if (number < live_pvp_parked_all_.size()) {
            for (std::size_t i = 0; i < kPvpParkedMax; ++i) {
                out[i] = live_pvp_parked_all_[number][i].load(std::memory_order_relaxed);
            }
        }
        return out;
    }
    // Row 382: player `number`'s _Pvp body that is DRAWN at their place (the shown twin, a drawn donor, or their
    // plain _Pvp puppet while it is not hidden), 0 when none is. Every other live _Pvp body of theirs (the parked
    // twin or donor, a plain puppet parked for a hide) is no target: the lock-on must never follow it away.
    std::uint64_t LivePvpAimActor(std::uint8_t number) const {
        return number < live_pvp_aim_.size() ? live_pvp_aim_[number].load(std::memory_order_relaxed) : 0;
    }
    // Any thread (row 177): player `number`'s puppet actor while it is live, shown and seen by enemies here (a
    // pack with perception, not its quiet copy), as of the last calc frame; 0 otherwise. A hit that player made
    // on an enemy of ours names it as the attacker (CoopHitReplay::ReplayAttacker).
    std::uint64_t LiveSeenActor(std::uint8_t number) const {
        return number < live_seen_actor_.size() ? live_seen_actor_[number].load(std::memory_order_relaxed) : 0;
    }
    // Any thread (gear-refused-0130, patch 0058): `actor` is one whose gear this Director wears (a puppet, a donor,
    // another player's real Player; never our own Link or a local co-op player's), as of the last calc frame. The
    // game's equip from OUR save (main+0x2df6c80) is skipped for it, so its setup cannot replace their pieces.
    bool DressedByUs(std::uint64_t actor) const {
        if (actor == 0) return false;
        for (const auto& a : dressed_actor_) {
            if (a.load(std::memory_order_relaxed) == actor) return true;
        }
        return false;
    }
    // Any thread: DressedByUs, or a copy of ours the Director has not listed yet. The game makes the actor and runs its
    // setup on its own threads, often before the Director's take: the setup's equip from OUR save then put our shield
    // (and sword) on another player who has none, and Equip takes off only pieces it wore itself, so it stayed.
    // A listed actor costs no read; any other two (its name).
    bool DressedByUsOrNew(Guest& guest, std::uint64_t actor) const {
        return DressedByUs(actor) || ActorNamedCopyOfLink(guest, actor);
    }
    // Any thread (design-carry-slot P3): the item number of the player whose real Player `actor` is (PLAYER_EQUIP
    // item, their own game's), as of the last calc frame; nullopt for any other actor (a puppet, a donor, our Link, a
    // local co-op player's) or when not known (an older sender).
    std::optional<std::int32_t> ItemOf(std::uint64_t actor) const {
        if (actor == 0) return std::nullopt;
        for (std::size_t i = 0; i < dressed_actor_.size(); ++i) {
            if (dressed_actor_[i].load(std::memory_order_acquire) != actor) continue;
            const std::int64_t item = dressed_item_[i].load(std::memory_order_acquire);
            // (the entry took another actor meanwhile: NewFrame empties it first; not known this time)
            if (item == kNoItem || dressed_actor_[i].load(std::memory_order_acquire) != actor) return std::nullopt;
            return static_cast<std::int32_t>(item);
        }
        return std::nullopt;
    }
    static constexpr std::int64_t kNoItem = INT64_MIN;   // (dressed_item_: none known)
    static constexpr std::size_t kDressedMax = 32;   // published actors (slots with an actor; more are not skipped)
    // Any thread (row 499, the bridge's 'equip_slot_ours'): 1 when the game's one registered player's EquipmentUser
    // ([[main+0x4c7e0d0]]+0x470) names our own Link's, 0 when it names another or none, -1 not known (no Link/game).
    int EquipSlotOurs() const { return equip_slot_ours_.load(std::memory_order_relaxed); }
    // The pack's puppets carry a PerceptionEmitter (PlannerSettings::perceived).
    void SetPerceived(bool on) { perceived_.store(on); }
    // The pack's actors that have a body of their own (PlannerSettings::body_actors; build.py --puppet-body,
    // and the `_Pvp` copies of --puppet-pvp): a player's copy made from one of them is moved by
    // CoopPuppetBody::Drive. None (the default): every copy is placed as before.
    void SetBodyActors(std::vector<std::string> actors) { body_actors_ = std::move(actors); }
    // Row 317 safety net (lift-create-0121-2): the pack's no-lift twins (PlannerSettings::no_lift_actors,
    // PackNoLiftActors). A young lifting copy whose create the game drops (state 4) kLiftDropsFallback times,
    // before that actor was ever taken, gets its twin from then on (FailedLifts). None: never switched.
    void SetNoLiftActors(std::vector<std::string> actors) { no_lift_actors_ = std::move(actors); }
    // Lifting actors that do not work here (their twin is used instead); any thread.
    std::vector<std::string> FailedLifts() const {
        std::lock_guard lock(tunic_mutex_);
        return {lift_failed_.begin(), lift_failed_.end()};
    }
    static constexpr int kLiftDropsFallback = 3;
    // fix-players-invisible-until-load-0144: actors whose create the game dropped (state 4) kDropsHere times in a row in
    // THIS scene, none of that name made here since. The game drops every create of some bodies for the rest of a
    // scene (owner 12-14 runs: "request ... dropped (state 4); trying again in 5 s" 12x to 26x per player, the
    // player unseen until a load); the planner shows the next body down for them (DropFallback) until our next scene
    // load, which empties the list. Any thread.
    std::vector<std::string> DroppedHere() const {
        std::lock_guard lock(tunic_mutex_);
        return {dropped_here_.begin(), dropped_here_.end()};
    }
    // The game's own stand-in may close DropFallback's chain (LICHII_COOP_STANDIN=0 turns it off). Any thread.
    bool StandInAllowed() const {
        std::lock_guard lock(tunic_mutex_);
        return standin_switch_ != CoopStandIn::Switch::off;
    }
    // fix-native-adopt-freeze-cause-0144: bit n = player n's own slot holds a real Player (creating, live or being
    // deleted), as of the last NewFrame. The Planner keeps these first under kMaxNativeBodies. Any thread.
    std::uint32_t NativeHolders() const { return native_holders_.load(std::memory_order_relaxed); }
    static constexpr int kDropsHere = 2;
    // A drop is asked again after this (5 s once the name is on DroppedHere: nothing below it is left to try).
    static constexpr std::uint64_t kDropRetryMs = 1000;
    // Once listed: the next create waits this long, so the planner (another thread) names the next body down first.
    static constexpr std::uint64_t kDropFellMs = 200;
    // Row 7 (puppet-carry-0121): the pack's carry twins (PlannerSettings::carry_actors, PackCarryActors), the young
    // copies with Ruto's carried pose. While no carry twin was ever made, the first state-4 drop of one, its
    // kCarryTimeouts-th create timeout or kRefusedFast-th refusal turns the pose off for the session (CarryOff): the
    // Planner shows the plain copies again (a carried Link plays Link's own Eaten, as 0.13.0 rc2). One log line.
    void SetCarryActors(std::vector<std::string> actors) { carry_actors_ = std::move(actors); }
    bool CarryOff() const { return carry_off_.load(); }
    // design-custom-models-0145 phase 3 (N4): the installed models with a skeleton of their own (CoopSkins::
    // OwnSkeletonActors: a pack-form model's puppets). With a Character Select character's (IsCharacterActor) they take
    // no pose copy and get their player's AS variables (row 307) instead (OwnSkeleton).
    void SetOwnSkeletonActors(std::vector<std::string> actors) { own_skeleton_actors_ = std::move(actors); }
    bool OwnSkeleton(std::string_view actor) const;
    // Whether this puppet takes its player's bone poses: Link's always, a character's at the world build
    // (CoopPose::CharacterPoseOn), a pack-form model's never.
    bool BodyTakesPose(std::string_view actor) const;
    // fix-fairy-no-pack-0142: the pack's look copies (`<actor>_Look<k>`, LookItemName: the fairies' Dm_Npc_Navi copies)
    // the game keeps refusing (kRefusedTunicFallback in a row) while none was ever made: the copies are not in the
    // actor table it reads (no pack where it reads it, an older pack). LookCopiesOff() then stays true for the session
    // and whoever names the actor (CoopFairy::FairyActorFor) asks for the game's own actor instead. One log line.
    bool LookCopiesOff() const { return look_off_.load(); }
    static bool IsLookCopy(std::string_view name) {
        const auto at = name.rfind("_Look");
        if (at == std::string_view::npos || at + 5 == name.size()) return false;
        return name.find_first_not_of("0123456789", at + 5) == std::string_view::npos;
    }
    // A pack's own actor (the puppets CoopPuppet_*, the real Players CoopNative_*, their _Pvp twins, the look copies
    // and `_Blade<n>` copies): one the game cannot make when the pack is not where it reads it.
    static bool IsPackActor(std::string_view name) {
        return name.rfind("CoopPuppet_", 0) == 0 || name.rfind("CoopNative_", 0) == 0 || IsLookCopy(name) ||
               name.find("_Blade") != std::string_view::npos;
    }
    // fix-create-oom-crash-0144: the scene's create gate (coop_create_gate.h: a state-4 drop's back-off for every create,
    // one heavy create in flight). The game's one is shared by the puppets' and the fairies' Directors
    // (CoopCreateGate::Shared()); a Director made alone (tests) has its own.
    void SetCreateGate(std::shared_ptr<CoopCreateGate::Gate> gate) {
        if (gate) create_gate_ = std::move(gate);
    }
    const CoopCreateGate::Gate& CreateGate() const { return *create_gate_; }
    // A donor's heavy body waits for its player's own heavy body to be live, at most this long after that one was wanted.
    static constexpr std::uint64_t kDonorAfterOwnMs = 30000;
    // fix-fairy-no-pack-0142: the known reason a pack actor's create is refused (CoopPackDir::PackMissingWhy: no pack
    // where the game reads it), said in place of the guess; "" none known. Any thread.
    void SetRefusedWhy(std::string why) {
        std::lock_guard lock(tunic_mutex_);
        refused_why_ = std::move(why);
    }
    static constexpr int kCarryTimeouts = 2;
    static_assert(coop::protocol::kMaxPlayers < 32, "LiveMask has one bit per player number");
    std::uint64_t Frames() const { return frames_; }
    void Note(const std::string& text) const { Say(text); }  // any thread
    // A proof line (coop_seen.h), logged as "coop: seen: ..." (no "puppet:"). Any thread.
    void Seen(const std::string& text) const {
        if (log_) log_("coop: " + text);
    }

    static constexpr int kMaxCallsPerFrame = 8;      // the cave allows 16
    static constexpr std::uint64_t kCreateTimeoutMs = 10000;
    // rc8 smoke/tours: a create's timeout also needs this many of the game's frames since the create, so a stall
    // (the game's main thread holding its core 10-12 s at a teleport or at the first real Player's load: 5-13 frames
    // in 10 s) does not drop a request the game is still making; a real failure with the game running still times
    // out after kCreateTimeoutMs. SetStallGuard(false): wall time only (tests that stand 10 s for one frame).
    static constexpr std::uint64_t kCreateTimeoutFrames = 150;
    // Row 724: a create whose actor the game made (taken) but has not run yet (state below 4, or 5) is kept and waited
    // for this long (and, with the stall guard, this many frames) before it is made again; never counted as a
    // failed create until it was held the whole kMadeWaitMs: a hold that long counts as one (kNativeTimeouts,
    // kCarryTimeouts, the tunic count; never for a proven real Player), so a pack whose actor the game makes but never
    // runs still falls back after kNativeTimeouts holds (about 2 min) instead of an unseen player for the session.
    static constexpr std::uint64_t kMadeWaitMs = 60000;
    static constexpr std::uint64_t kMadeWaitFrames = 900;
    void SetStallGuard(bool on) { stall_guard_ = on; }
    // A new session (any thread): every player's real Player create timeouts in a row start again from 0 (rc8 audit:
    // a count left from the last session made the first timeout of the next one the fallback). Bit n: player n.
    void ResetNativeTimeouts(std::uint32_t mask) { native_reset_.fetch_or(mask, std::memory_order_relaxed); }
    int NativeTimeouts(std::uint8_t number) const {
        return number < native_timeouts_.size() ? native_timeouts_[number] : 0;
    }
    // Row 11: a real Player farther than this from its player's place is put there (the game's own setter), after
    // CoopNativeKeep::kFarWaitMs past it (design-native-keep-patience-0142); put back this many times in a row with
    // no frame under kNativeFarM between them (~3 s at 600 ms each, as the 90 frames before), it does not follow its
    // player's input: that player's copy is their puppet until our next scene load (fix-native-player-far-fallback-
    // 0144: only put-backs with their input and place on time count, CoopNativeKeep::PutCounts).
    static constexpr float kNativeFarM = 1.5f;
    static constexpr std::uint32_t kNativeFarPuts = 5;
    // fix-epona-seat-ride-command-0144: a real Player waiting for its horse copy's seat stands on the ground this far
    // to the horse copy's left, this far above its place (the side and height the game's own mount starts from).
    static constexpr float kHorseGroundSideM = 1.0f;
    static constexpr float kHorseGroundLiftM = 0.1f;
    // Row 381: one frame of a real Player's settle (Slot::native_settling) from its own AS command `own` (slot 0, as
    // PlayerReader::read_animation reads the sender's: nothing = not read). A command that is not one of the Player's
    // stand-and-move ones (Planner::IsNativeMoveCommand) starts or restarts it; it ends once the command has been one
    // of those for kNativeSettleFrames frames in a row (a one-frame blend between two commands does not show it).
    // Not read: no settle (as before row 381). Returns whether it settles after this frame.
    static bool NativeSettle(bool& settling, std::uint32_t& frames, const std::optional<std::string>& own);
    static constexpr std::uint32_t kNativeSettleFrames = 4;
    // pickup-invis-fable-2/-3: a SUSPENDED real Player (state 5) with a reason still set is left as it is for fewer
    // director frames in a row than this. Ours, not a game value, and only an upper bound: the short suspend the
    // owner's log shows (cd044db67 A 12129-12207) is recognised by NativeWaking, not by a count. About a third of a
    // second at 30 frames a second.
    static constexpr std::uint32_t kNativeSuspendFrames = 10;
    // Frames with the game's own wake pending are not counted, up to this many frames off in all (ours: 2 s at 30),
    // so a wake the game never serves still ends in the stand-in.
    static constexpr std::uint32_t kNativeWakeFrames = 60;
    static bool NativeWaking(std::uint32_t state, bool have_request, std::uint32_t request);
    static bool NativeOffLong(std::uint32_t state, std::uint32_t counted, std::uint32_t all);
    static constexpr std::uint32_t kCarrierReadyFrames = CoopLiftPlayer::third_hold::kCarrierReadyFrames;
    // A create the game refuses (it returns 0: the scene is still being
    // unloaded or loaded) made nothing; it is asked again after this, not
    // after the create timeout and the 5 s wait.
    static constexpr std::uint64_t kRefusedRetryMs = 1000;
    // After this many refusals in a row (a long load or cutscene), every 5 s.
    static constexpr int kRefusedFast = 3;
    static constexpr std::uint64_t kRefusedSlowMs = 5000;
    // A tunic actor (CoopPuppet_<Age>_<Colour>) refused this many times in a
    // row, before any tunic puppet spawned, is not in the pack: the plain
    // puppet from then on (about 3 x 1 s + 3 x 5 s, longer than a load).
    static constexpr int kRefusedTunicFallback = 6;
    // A live puppet whose player drops out of the plan in the same scene
    // (a stalled or late peer fades to 0 for a moment) is kept this long
    // before it is deleted, so a hiccup does not delete and create it again.
    static constexpr std::uint64_t kLeaveGraceMs = 2000;
    // A received frame further than this from the puppet's is set on it.
    static constexpr float kFrameSlack = 3.0f;
    // Backstop (puppet-anim, player reports #36/#41): on the AS path the
    // command the puppet's own slot 0 plays is read this often; found other
    // than its player's at kBackstopMisses reads in a row (a play the game
    // dropped, or a one-shot it ended and moved on from), it is played again.
    static constexpr std::uint64_t kBackstopMs = 750;
    static constexpr int kBackstopMisses = 2;
    // A hidden puppet is moved this far down, under the floor.
    static constexpr float kHideDrop = 500.0f;
    // Row 353 (root cause): a parked REAL Player (a native copy) goes this far UP instead, gravity 0. 500 m under
    // its place it was below the scene's bottom: its own Player code took it for a void-out (the fall-out state
    // main+0x27fe410 asked for DmF_SY_FallDown through its performer, main+0x4aa890) and the scene held both games'
    // Links in a loop. Above its place it never descends (gravity 0), is in no pit's void volume or below any bottom
    // plane, and its area, receipt and attack sensors are NoHit anyway (G2): no loading zone, water, lava or ledge
    // reaches it. (A puppet or donor runs no Player code: it stays under the floor, kHideDrop.)
    static constexpr float kNativeParkLift = 500.0f;
    // Row 353: and not drawn while parked (NativeHide). The visible bits of actor+0x4ac it clears:
    static constexpr std::uint32_t kNativeHideBits = 0x800000u | 0x10000u;
    // And its shadow: alpha 0 as the game's own AI node OneShotGameModelControllerSetShadowAlpha does (execute
    // main+0x28ddd10: the GameModelController [[actor+0x270]+0x260] (main+0xc71c20), then main+0x2e1d1e0(controller,
    // s0 alpha), which, when the float at +kShadowAlpha differs, stores it and sets kShadowDirty in the u32 at
    // +kModelDirty). The alpha it had is kept and given back on show (left alone if the game changed it meanwhile).
    static constexpr std::uint64_t kModelController = 0x260;  // in the component table
    static constexpr std::uint64_t kShadowAlpha = 0x84;       // float
    static constexpr std::uint64_t kModelDirty = 0x120;       // u32
    static constexpr std::uint32_t kShadowDirty = 0x2000;
    // carry-body-0121-2: a copy with a body shown again after a park owes the game's setter this many frames on
    // its place (one call a frame, each a teleport to where it already is), so a park teleport the game took
    // late cannot leave the body and its model at the parked spot (rc3 A: weapons 'left behind 499 m').
    static constexpr std::uint8_t kBodySettleFrames = 10;
    // The setter's queue in the game: actor -> [+0x270] -> [+0x50] physics -> [+0x20] controller set; its word
    // +0x228 & 3 is a teleport still waiting; a new call while it waits REPLACES its place with ours (row 398,
    // main+0x4c6630 -> 0x4c6788; docs/native-puppets.md 'What the game's setter does').
    static constexpr std::uint64_t kSetQueueWord = 0x228;
    // sync-lag-0131-2 (row 380): Move no longer waits on that queue (carry-body-0121-3 waited up to 30 frames: the
    // body, and with it the picture on frames we did not write, stood still up to 0.5 s, then jumped). A call the
    // game drops is asked again the next frame: every frame the body is off its place owes one (Drive, body_settle).
    // The 'queue busy' line is said once a busy run and then every kSayEvery frames of it.
    static constexpr std::uint32_t kSayEvery = 300;
    static constexpr std::uint32_t kClothProbeFrames = 60;  // LICHII_COOP_DEBUG_CLOTH: one cloth line a second per copy
    // Row 375: a copy's cloth is checked every frame until 3 checks in a row found it running (the game's update
    // writes the same word from its own thread, so one write may be lost), then once a second.
    static constexpr std::uint8_t kClothSure = 3;
    static constexpr std::uint32_t kClothCheckFrames = 60;
    // A worn piece this far from its shown puppet was left behind (made while
    // the puppet was parked under the floor, seen 2026-11-09): worn again.
    static constexpr float kGearFar = 5.0f;
    // A piece set in hand or put away is checked against the game this often.
    static constexpr std::uint64_t kHoldCheckMs = 500;
    static constexpr std::uint64_t kRewearMs = 1000;  // at most once a second
    static constexpr std::uint64_t kFarForMs = 100;   // far on two readings this far apart
    static constexpr std::uint64_t kRefusedForMs = 2000;   // a copy not made on readings this far apart: said
    static constexpr std::uint8_t kRewearTries = 3;   // then given up, with one line
    static constexpr std::uint64_t kTakeOffMs = 1500;  // a slot empty this long: the piece is taken off
    // A create waits until the game has drawn this long without a break,
    // begun after the last scene change or puppet loss (a load drops the
    // camera)...
    static constexpr std::uint64_t kDrawnMs = 750;
    // ...or, when the drawing never broke, this long after it.
    static constexpr std::uint64_t kSteadyMs = 3000;
    // A stray (an actor of a puppet's player that is not its puppet any more:
    // a create that timed out while its actor still loaded, a delete that did
    // not finish) is asked to go with the game's own delete this often until
    // it is gone (owner's playtest 2026-11-14: two puppets of one player).
    static constexpr std::uint64_t kStrayDeleteMs = 1000;
    // ...at most this many times (half a minute), then let go with a log line.
    static constexpr int kStrayMaxDeletes = 30;
    // fix-puppet-stray-storm-low-memory-0152 (row 2018: 56 creates of a PvP puppet timed out and were deleted): a slot's create that fails again in a row waits twice as long: kRetryMs, 10, 20, then kRetryMs << kRetryDoublings.
    static constexpr std::uint64_t kRetryMs = 5000;
    static constexpr int kRetryDoublings = 3;
    // Low memory holds a slot's creates only after this many failures in a row: the give-ups (a real Player's, tunic's,
    // carry's, stand-in's fallback body) come at the 2nd, so a slot held after one would never show its fallback.
    static constexpr int kMemoryHoldFails = 2;

    // design-form-move P2 (4): any actor's playing animation for the forms caller (CoopEnemyFormsGame), by the same
    // readers the puppets use: its AS controller's slot-0 command (OwnCommand) and frame (Frame). None: unread.
    static std::optional<std::string> PlayingCommand(Guest& guest, std::uint64_t actor) {
        return OwnCommand(guest, actor);
    }
    static std::optional<float> PlayingFrame(Guest& guest, std::uint64_t actor) {
        const std::uint64_t controller = actor != 0 ? Controller(guest, actor) : 0;
        return controller != 0 ? Frame(guest, controller) : std::nullopt;
    }
    // design-forms-487 P1: the game's own "current command finished" answer for slot 0 (addr::kSlotPlayer's note),
    // read only. `finished` none: unread (a link did not read, sel > 3, a node of another type). The rest is for the
    // caller's one "finished read" log line.
    struct FinishedRead {
        bool player = false;          // the slot's player P read
        std::int32_t sel = -1;        // s8 [P+0x95] (-1 also when P did not read)
        bool node_default = false;    // the node's +0x50 is the game's default one
        bool cur_same = false;        // node == cur
        std::optional<std::uint8_t> flag;  // the byte [state+0xa0] (default node, node == cur)
        std::optional<bool> finished;
    };
    static FinishedRead CommandFinished(Guest& guest, std::uint64_t main_base, std::uint64_t controller);
    static FinishedRead PlayingFinished(Guest& guest, std::uint64_t main_base, std::uint64_t actor) {
        const std::uint64_t controller = actor != 0 ? Controller(guest, actor) : 0;
        return controller != 0 ? CommandFinished(guest, main_base, controller) : FinishedRead{};
    }

private:
    struct Slot {
        std::uint8_t number = 0;
        Phase phase = Phase::no_block;
        std::uint64_t block = 0;
        std::uint64_t handle = 0;   // the handle slot of the current create
        std::uint64_t handle_index = 0;
        std::uint64_t actor = 0;    // resolved this frame; 0 none
        std::uint64_t request = 0;  // what the handle slot held
        std::uint64_t taken = 0;    // the actor 0x36fbd0 gave
        std::uint64_t vtable = 0;   // its vtable then, to notice reuse
        bool take = false;          // call 0x36fbd0 next
        bool drop = false;          // call 0x36fde0 next
        std::string actor_name;     // what was created
        std::string scene;          // where it was created
        std::uint64_t since_ms = 0; // when the phase began
        std::uint64_t since_frame = 0;  // Director frame then (kCreateTimeoutFrames)
        bool made_wait_said = false;    // row 724: "made but not run ... kept and waited for" logged (kMadeWaitMs)
        std::uint64_t retry_ms = 0; // no new malloc or create before this
        int fails_in_row = 0;       // fix-puppet-stray-storm-low-memory-0152: failed creates since its last made one or load
        std::uint64_t missing_ms = 0; // when its player left the plan; 0 wanted
        std::uint64_t lost_ms = 0;    // when the engine deleted it (a load, often)
        bool wait_said = false;       // "waiting for the game to draw" logged
        // fix-crash-as-custom-param-0144 (coop_elink_heap.h): no Player-effect create before this (a wait for room in
        // the game's ELinkUserCreate heap), when the wait line was last said (0 never), and the heap's free bytes
        // read right before this slot's last such create (0 none: nothing to learn from).
        std::uint64_t elink_wait_until = 0;
        std::uint64_t elink_wait_said_ms = 0;
        std::uint64_t elink_free_before = 0;
        std::string wanted_actor;     // the actor its target asked for, last seen
        std::uint64_t wanted_since_ms = 0;  // since when (Input::settle_ms)
        std::uint64_t missing_since_ms = 0;  // wanted and not live since (a scene load starts it again); 0: live or not wanted
        int refused = 0;                    // creates refused in a row
        bool donor_wait_said = false;       // fix-create-oom-crash-0144: "waits for its player's own body" said
        std::string anim_name;        // played on it; "" none yet
        CoopOcarina::HandBind ocarina_hand;  // issue 152: Ocarina in hand while it plays
        CoopOcarina::LookLine ocarina_look;  // design-ocarina-songs-heard phase 3: the "ocarina look" line
        std::string their_anim;              // their last AS command (debug log)
        std::uint64_t seen_gear = 0;         // the tunic, boots and age last said in a seen line (0 none)
        std::uint32_t anim_serial = 0;
        std::string sample_name;     // the last sample's command and frame (FrameFollowed)
        float sample_frame = 0.0f;
        std::uint64_t anim_buffer = 0;  // which name buffer is next
        std::optional<float> frame_to_set;  // after a play
        std::optional<float> held_frame;    // while held
        std::uint64_t backstop_ms = 0;      // next backstop read (kBackstopMs)
        int backstop_misses = 0;            // reads in a row that found another command
        unsigned backstops = 0;             // times the backstop played it again (logged)
        std::string cut_refused;            // their cutscene's command the puppet lacks (this hold)
        std::uint64_t cut_verify_frame = 0; // a hold reads its play back from this frame
        CoopFollow::Follower follow;        // jitter-b: their place taken to this game frame
        CoopFollow::Steps steps;            // jitter-2: how even its drawn steps are (logged)
        CoopFollow::Follower raw_follow;    // jitter-2: the same on the raw frame time (not drawn;
        CoopFollow::Steps raw_steps;        //   the log's before number)
        CoopFollow::Turner turner;          // jitter-3: their rotation taken to this game frame
        CoopFollow::Stillness stillness;    // idle-twitch: how still it is drawn while they stand (logged)
        CoopSnap::Smoother smooth;          // issue 194: where it is drawn, jumps eased
        CoopSnap::Meter meter;              // issue 194: its place read back, snaps logged
        bool meter_skip = false;            // the next read is still the parked spot
        Show shown = Show::show;            // the last `show` acted on
        // the last show acted on for the "P n show -> hide" line, meter_skip, release_left
        Show seen = Show::show;
        bool model_checked = false;         // a tunic puppet's model (kTunicModelCheckMs)
        bool native = false;                // a real Player_<Age> (coop_native_player.h): run by the game
        std::uint32_t native_far = 0;       // its put-backs in a row, no frame under kNativeFarM between (row 11)
        // fix-native-player-far-fallback-0144: a put-back not counted was said (CoopNativeKeep::PutCounts; once a run)
        bool native_far_excused = false;
        std::uint64_t native_keep_ms = 0;   // row 405: the last frame CoopNativeKeep::Step ran (0: none yet)
        // design-native-keep-patience-0142: how long it has been past kNativeFarM (CoopNativeKeep::Keep::far_ms;
        // 0: not). Cleared with native_keep_ms, always.
        double native_far_ms = 0.0;
        CoopNativeKeep::Meter native_keep_meter;  // row 405: its proof line
        // JUMP (CoopNativeKeep::InAir): it holds something and its player is in the air: put on their whole place
        // each frame (NativeKeep), gravity 0 (NativeGravity).
        bool native_air = false;
        bool native_parked = false;         // row 11 animations: a real Player parked out of sight (NativeShown)
        // Row 381 (owner rc17s: "Link puppet sometimes does a roll walking down stairs", "puppets roll randomly"):
        // the real Player is run by the game, so it plays commands of its own. Parked 500 m up with gravity 0 it is
        // in the game's fall; shown again only while its player moves (Planner::kNativeBackMs), it landed with the
        // stick held: the game's landing roll, which their player never did. Settling: put on their place, its
        // input live, gravity 1, but not drawn while their donor stands in (NativeShown), until its own AS command
        // has been a stand-and-move one (Planner::kNativeMoveCommands) for kNativeSettleFrames (NativeSettle). Set
        // at every park; also while shown, whenever its own command leaves that list (a fall and landing of its own
        // on stairs or a ledge).
        bool native_settling = false;
        std::uint32_t native_settle_frames = 0;  // its frames in a row on a stand-and-move command while settling
        bool native_hidden = false;              // NativeHide is in force (NativeUnhide not yet called)
        // pickup-invis-fable: the game does not run this real Player (its actor state is not 'present', and not a
        // delete's): never the body shown (NativeReady), their donor stands in.
        bool native_asleep = false;
        // pickup-invis-fable-2: its frames in a row not 'present'. A short suspend (Director::kNativeSuspendFrames)
        // changes nothing: it stays the body shown and its Lifter keeps what it holds.
        std::uint32_t native_off_frames = 0;
        std::uint32_t native_off_all = 0;  // all its frames in a row not 'present' (those with its wake pending too)
        std::uint32_t native_short_said = 0;  // short suspends logged so far (the first few, then one in 200)
        std::string native_off_first;  // NativeOffWords on its first frame not 'present' (for the log)
        std::vector<std::string> native_own_said;  // its own commands that made it settle, logged once each
        // Row 11 animations: the gravity scale last given to the real Player's character controller (NativeGravity):
        // 0 while parked (it stays where it is put), 1 shown (the value the game's own resets give it); a new actor
        // starts at 1. `native_no_cct`: its controller was not found (said once; parked by re-pose only then).
        float native_gravity = 1.0f;
        static constexpr float kGravityUnknown = -1.0f;  // (no scale wanted is negative: given again)
        bool native_no_cct = false;
        bool native_drift_said = false;     // a parked real Player found off its spot (said once a park)
        // sweep-fix-a A2: its speed is owed a clear (NativeStill) after a park or a put-back: the setter is a teleport
        // that keeps the body's speed, and gravity scale 0 only stops it growing (rc0130: 20,100 put-backs).
        bool native_still_owed = false;
        bool native_still_no_said = false;  // its controller is not the proven class: said once
        std::uint64_t fireproof_shield = 0;  // the shield piece RefuseShieldFire last asked (said once a piece)
        // sync-lag-0131-2: where the park last put it (Pose). Only a move off THAT spot is a drift that wants gravity 0
        // again; their walking moves the park spot itself and is only followed (no gravity call, no line a frame).
        std::optional<Vec3> native_park_at;
        float native_gravity_said = kGravityUnknown;  // the scale last said (a repeat counts in native_gravity_again)
        std::uint32_t native_gravity_again = 0;  // gravity calls with the scale already said (the line every kSayEvery)
        std::uint32_t native_hid_bits = 0;  // row 353: the visible bits WE cleared on the parked real Player
        std::vector<CoopCharColours::GearPiece> native_hid_gear;  // row 353: its gear pieces WE hid
        bool native_hid_said = false;       // (said once a park)
        std::optional<float> native_shadow;  // row 353: the shadow alpha it had before we set 0 (none: not ours)
        CoopNativePlayer::Probe probe;      // what the game does with it, for the log
        std::uint64_t frame_set_in = 0;     // the cave frame of the last frame set
        std::string play_name;              // the play being made
        float play_frame = 0.0f;
        std::uint32_t play_serial = 0;
        std::int32_t sync_next = 0;         // next slot to sync from slot 0; 0 none
        bool carry_replay = false;          // row 399: a carry-over replay under the pose copy (UnderPose finish)
        // Row 402: after a carry the AS follows its player's commands for good (until the slot is cleared); row 400's
        // 6 s window left it on its last command after (rc7 A 9347 'stays on DamageS': frozen in that clip).
        bool carry_follow = false;
        // Row 408 (CoopLiftPlayer::AfterLift): a lift touched this copy (carried, held or let go by our Lifter, a
        // carrier's copy holding someone); once it is over for kAfterLiftQuietMs the copy is made again fresh
        // (`lift_fresh`: a hidden spare copy is made and swapped in on one frame, FreshCopies), its exact pre-lift
        // state. `fresh_frames`: on the spare, its frames live and parked (CoopLiftPlayer::FreshSwapNow).
        static constexpr std::uint64_t kAfterLiftQuietMs = 500;
        CoopLiftPlayer::AfterLift after_lift{kAfterLiftQuietMs};
        bool lift_fresh = false;
        std::uint32_t fresh_frames = 0;
        bool fresh_old = false;  // on a spare after the swap: the old actor, parked out of sight, then deleted (row 423)
        // Row 445 (owner 0.13.1: "when a player dies they go invisible for a second on the other players screen"): a
        // PvP mode change of a live copy (its player downed or up again: the _Pvp copy <-> the plain one) is made as
        // a lift's fresh copy is (FreshCopies): the wanted actor made hidden, swapped in on one frame, the old one
        // drawn until then. `kind_fresh`: that swap is under way; `kind_frames`: its frames (CoopPvpNative::
        // KindSwapGivesUp); `kind_gave_up`: the spare never came, so the copy is re-made the old way (delete, create).
        bool kind_fresh = false;
        std::uint32_t kind_frames = 0;
        bool kind_gave_up = false;
        std::uint64_t pose_log_ms = 0;      // last read-back line (debug anim)
        std::array<std::string, kGearCount> worn;    // equipped on it, by gear index
        std::size_t equip_index = 0;        // the equip being made
        std::string equip_name;
        std::string equip_raw;              // the plan's name (Target::gear) equip_name was made of
        std::uint64_t gear_log_ms = 0;      // last gear line (debug anim)
        std::uint8_t in_hand = 0;           // equipment slots asked into the hand (bits)
        std::uint8_t hold_known = 0;        // slots whose state we have set (bits)
        int hold_slot = 0;                  // the change being made
        bool hold_in_hand = false;
        std::uint64_t hold_retry_ms = 0;    // no new change before this
        std::uint64_t hold_check_ms = 0;    // no state check (kEquipState) before this
        std::size_t hold_check_next = 0;    // the gear piece the next check starts from
        std::uint8_t hold_said = 0;         // slots whose "set again" was logged and not yet held (bits)
        std::array<std::uint32_t, kGearCount> hold_id{};  // the piece each change was made for
        // design-native-copies-default-0144 P3 (a real Player only, NativeGear): the game's own Player code put a
        // piece away that their bit asks in hand.
        std::array<std::uint64_t, 8> hold_fight_ms{};  // its last put-away, by equipment slot (0 none)
        std::uint8_t hold_fighting = 0;             // slots put away twice within kFightMs: not counted in hand
        std::uint64_t hold_fighting_until_ms = 0;
        std::uint32_t hold_fights = 0;              // since the last native gear line
        std::uint64_t native_gear_ms = 0;           // last native gear line
        std::uint64_t tint_actor = 0;       // the actor the colour line was logged for
        std::uint32_t tint_color = 0;       // and its colour
        std::uint64_t rewear_ms = 0;        // no new "left behind" check before this
        std::array<std::uint64_t, kGearCount> far_since_ms{};  // first far reading of each piece; 0 near
        std::array<std::uint8_t, kGearCount> rewear_tries{};   // re-wears since the piece was last near
        // fix-puppet-gear-rewear-refused-0144: a wear the game refused (its equip returned 0 and the slot does not
        // hold the piece, MadeIn) is not worn: Dress asks for that name again kRewearMs apart, kRewearTries at most,
        // counted anew after a park (Show::hide) or a new actor. equip_tried: the name the tries count for.
        std::array<std::uint8_t, kGearCount> equip_tries{};
        std::array<std::uint64_t, kGearCount> equip_retry_ms{};
        std::array<std::string, kGearCount> equip_tried{};
        // fix-puppet-gear-unmakeable-0152: the plan's name whose piece was given up with nothing worn there: its
        // stand-in is worn (WornWant). Cleared with the tries and when the plan names another piece.
        std::array<std::string, kGearCount> stand_in_for{};
        // design-look-mismatch (Undressed): re-wears of a piece the game took off since it last matched, and no
        // new one before this time
        std::array<std::uint8_t, kGearCount> undressed_tries{};
        std::array<std::uint64_t, kGearCount> undressed_ms{};
        // design-carry-slot P2: the piece in this slot was seen made (holder actor != 0) since it was last worn;
        // Undressed acts only on a made piece now gone. Cleared on a wear, a new actor, a park.
        std::array<bool, kGearCount> undressed_made{};
        std::array<std::uint64_t, kGearCount> refused_since_ms{};  // first reading of a copy not made (CopyRefused)
        std::array<std::string, kGearCount> refused_for{};          // the worn copy that reading was for
        // gear-refused-0130: the piece worn again once for this actor because the game's own equip replaced it
        std::array<std::string, kGearCount> replaced_rewear{};
        // When each piece was last worn (Pending::equip): its slot still holds the old piece in that frame (the game
        // makes the new one later), so row 198 / row 320 take no reading before the next frame.
        std::array<std::uint64_t, kGearCount> worn_ms{};
        std::array<std::string, kGearCount> refused_said{};         // the copy whose refusal was said
        // Row 320: first reading of a worn twin (TwinName) the game did not make (another actor or none in its slot)
        std::array<std::uint64_t, kGearCount> twin_since_ms{};
        // A worn piece its player took off: armor (mask, tunic, boots,
        // gauntlets) with the game's own call (addr::kUnequipArmor); a sword
        // or a shield, for which no call is known, or armor the call
        // refused, makes the puppet again without it (Equip, issue 91).
        bool remake = false;
        std::array<std::uint64_t, kGearCount> off_since_ms{};  // its player's slot empty since (0: not)
        std::array<bool, kGearCount> unequip_refused{};        // the take-off call returned 0
        bool boots_held_said = false;   // looks G3: boots not worn while our addr::kBootsWriteFlag is not found
        // The head piece worn and not yet shown (addr::kShowHeadArmor, #91),
        // and the hair to put back after a head piece was taken off.
        bool head_show = false;
        bool head_shown = false;        // the show call was made for the head piece worn
        bool head_hair_back = false;
        std::uint64_t moved_frame = 0;      // the cave frame of the last matrix call
        // An actor with a body (SetBodyActors; coop_puppet_body.h): the rule that moves this copy's body.
        // All of it starts again with each new actor (ResetBody).
        bool body = false;                  // this slot's actor has a body and is a player's copy
        CoopPuppetBody::Drive body_drive;
        // Row 312 round 4 (coop_lift_player.h LiftYield): the game's own lift of this copy is left to the game
        // from its first frame, before the Lifter asks; lift_yield_said: the 'left to the game' line was written.
        CoopLiftPlayer::LiftYield lift_yield;
        bool lift_yield_said = false;
        // interactions-smooth P3: the last 'its game is known to refuse' reason said (LiftYield::KnownNo); none: not said.
        coop::protocol::LiftRefusal lift_known_no_said = coop::protocol::LiftRefusal::none;
        CoopLiftPlayer::HeldBy lift_held_said = CoopLiftPlayer::HeldBy::nothing;  // round 7: last logged
        CoopLiftPlayer::held_probe::Watch held_probe;  // fix-carry-npc-horizontal-0144: the held body's tilt lines
        bool as_vars_carried = false;  // fix-carry-npc-horizontal-0144-2: carried as last said (row 307 writes off)
        // carry-smooth-0121 (a): our Link threw this copy: left to the game's own throw until it lands and is handed
        // back to its samples (CoopLiftPlayer::ReleaseLeft), not put back into the hands by the late samples.
        CoopLiftPlayer::ReleaseLeft release_left;
        // lift-model (CoopLiftPlayer::LetGo): our Link's Lifter holds this copy while we would place, park or
        // delete it: the game's own let-go call is owed first (LetGoFirst, LetGoCall).
        CoopLiftPlayer::LetGo let_go;
        // lift-model-b step 2 (a real Player only): its Lifter holds the donor of the player it carries on a third
        // game (ThirdHoldCall); `third_carried`: that player's number while the hold is kept or let go (0 none).
        CoopLiftPlayer::ThirdHold third_hold;
        std::uint8_t third_carried = 0;
        CoopLiftPlayer::FallbackWatch third_gate_watch;  // the 'not held by its Lifter' line (a lasting failure only)
        bool third_last_held = false;  // its Lifter held that player's donor when last read (CarrierHolds)
        bool third_busy_said = false;  // carry-hold-rc13: its 'waits to take' line said this carry
        bool third_arming = false;     // fix-carry-npc-horizontal-0144-3: a character carrier's arms first (ThirdHoldCall)
        int third_arming_frames = 0;   // director frames of this arming
        bool third_arms_said = false;  // the arming's outcome said (once a carry)
        std::uint32_t native_live_frames = 0;  // carry-hold-rc13: frames live on its place since the last park
        std::uint32_t take_log_frames = 0;  // carry-held-grav: post-take lines still to say (TakeLog)
        std::uint32_t take_log_number = 0;  // carry-held-grav: the frame number of the next post-take line
        // Row 419: the game's throw of our real Link this carry (once); carry-fable-5: and its own steps after a no.
        CoopLiftPlayer::third_hold::SelfThrow self_throw;
        std::uint32_t self_throw_kind = 0;  // the Lifter's throw kind, as the game's reader answered (Pending::throw_kind)
        bool self_velocity_owed = false;  // throw-fable: thrown; the carrier game's velocity is given at the release
        // throw-up-fable-2 (third_hold::ThrownClear): this real Player threw our Link and is kept out from under it
        // (parked, its donor stands in) until the throw is over; throw_trace: trace lines still to say (ThrowTrace).
        bool throw_clear = false;
        std::uint32_t throw_trace = 0;
        std::uint32_t throw_trace_number = 0;
        std::optional<Vec3> throw_trace_at;  // our Link's place on the trace's last frame (its step)
        // throw-c (CoopLiftPlayer::thrown_fly): our Link thrown by this real Player flies by its own mover, given
        // the game's throw velocity's flat part every frame of the game's thrown state (ThrowFlyCall).
        CoopLiftPlayer::thrown_fly::Phase throw_fly = CoopLiftPlayer::thrown_fly::Phase::idle;
        bool throw_fly_owed = false;          // this director frame's call is owed (set once a frame: ThrowClear)
        std::uint32_t throw_fly_waited = 0;   // frames waited for the game's thrown state
        std::uint32_t throw_fly_frames = 0;   // frames flown (the log)
        float throw_fly_speed = 0;            // per frame, kept for the throw
        bool throw_fly_moved = false;         // the move is taken (the block holds its direction)
        std::uint64_t throw_fly_work = 0;     // our Link's work the mover was last given for
        // carry-fable S2 (a copy only, CoopLiftPlayer::SeatRide): our real Link rides this copy's seat while its
        // player carries us (SeatRideCall).
        CoopLiftPlayer::SeatRide seat_ride;
        CoopLiftPlayer::FallbackWatch seat_watch;
        // design-form-grab step 2b (a copy only, off by default: GrabCopyRide): this player's Link copy rides the
        // seat of the form holding them (GrabRideCall), the same steps on the same cell (kThirdLink).
        CoopLiftPlayer::SeatRide grab_ride;
        CoopFormGrab::CopyRideGate grab_gate;
        std::uint64_t grab_host = 0;  // the actor the cell was bound to (0: none)
        CoopLiftPlayer::FallbackWatch grab_watch;
        // design-epona-native-seat-0144 P3 (a copy only, LICHII_COOP_HORSE_SEAT): this player's Link copy rides its
        // horse copy (the game's own Epona, coop_ride.h) by the game's own ride call (HorseRideCall), the same steps
        // on the same cell (kThirdLink).
        CoopLiftPlayer::SeatRide horse_ride;
        std::uint64_t horse_host = 0;  // the horse the cell was bound to (0: none)
        CoopLiftPlayer::FallbackWatch horse_watch;
        // design-epona-p4-fail-0144 P3: the game's ride has it on the horse (Rider names the copy) until its unbind: it
        // is the body shown. Before that, and when the ride is given up (`gave_up`), their donor stays the body shown.
        bool horse_mounted = false;
        bool horse_gave_up = false;
        int horse_wait_frames = 0;  // frames its horse was asked for and not ready
        bool horse_stepped = false;  // its SeatRide step of this game frame is made (NewFrame clears it)
        int horse_pose_frames = -1;  // frames since it mounted, for the seat line (-1: none said now)
        // rca-epona-seat-rider-floats-0144 (HorsePoseCall): the last riding command its player sampled (CoopDbnoBody::
        // Riding; "" none yet this ride) and that sample's serial; the director frame its slot 0 was last read; the
        // times its own command was found played over it; whether its slot 0 has played a riding command since the
        // mount (HorseSeatFrame: shown only from then).
        Anim horse_command;
        std::uint32_t horse_serial = 0;
        std::uint64_t horse_read_frame = 0;
        int horse_replays = 0;
        bool horse_seen = false;
        bool horse_pose_gave_up = false;  // review-0144-is: none taken in kHorseSeenWait frames: no more plays this ride
        // warp-while-carried (third_hold::ParkOf): its park waits for its Lifter's let-go, or for our event's end.
        CoopLiftPlayer::third_hold::ParkStep park_step = CoopLiftPlayer::third_hold::ParkStep::park;
        bool third_going = false;      // (a donor) to be deleted or parked while held: the carrier lets go first
        bool third_event_said = false;  // row 448: 'no let-go until our event ends' logged for this hold
        bool third_hold_event_said = false;  // row 448: 'no carrier call until it ends' logged (ThirdHoldCall)
        // Row 414 (a real Player only, CoopLiftPlayer::object_hold): its Lifter holds our copy of what its player holds
        // (ObjectHoldCall, the same steps as third_hold); `object_actor`: that actor while held or let go (0 none).
        CoopLiftPlayer::ThirdHold object_hold;
        std::uint64_t object_actor = 0;
        CoopLiftPlayer::FallbackWatch object_gate_watch;
        bool object_last_held = false;  // its Lifter held object_actor when last read
        // Row 501 F1 (CoopLiftPlayer::object_hold::ArmsReady): wanted and not yet held: the arms are asked first.
        bool object_arming = false;
        int object_arming_frames = 0;       // director frames of this arming
        bool object_arms_said = false;      // the arming's outcome said (once a carry)
        bool carry_arms_shown = false;      // CarrierPoseCall, last frame: its walk layer shows the carry arms
        bool carry_vars_kept = false;       // CarrierPoseCall, last frame: every carry variable read back as wanted
        bool let_go_owed = false;
        bool let_go_event_said = false;  // row 448: 'the game's event keeps the carry' logged for this hold
        std::uint64_t let_go_frame = 0;  // the director frame LetGoFirst last judged (once a frame) ...
        bool let_go_now = false;         // ... and its word then
        bool body_move = false;             // the game's setter is owed for the place last written
        bool body_said = false;             // the copy's first 'body:' line (its class) was written
        std::optional<Mat3> body_rotation;  // the rotation last handed to the physics
        // sync-lag-0131-2 (row 380): the picture is their synced place every frame, as 0.12.0's body-less copy (a plain
        // write in the frame hook, drawn this frame). Only the body gives way to our Link: the setter takes the
        // give-way place from the transform, so it is written for the setter and the synced place written back
        // right after the call (Finish, Pending::move). Unset: nothing to write back.
        std::optional<Vec3> body_shown_at;
        std::optional<Mat3> body_shown_rotation;
        std::uint32_t body_shown_back = 0;  // frames the synced place was written back after the setter (body: line)
        std::uint32_t cloth_frames = 0;     // frames since the last 'cloth:' line (LICHII_COOP_DEBUG_CLOTH)
        // Row 375 (coop_cloth.h): the game's paused cloth of this slot's actor is let run.
        std::uint64_t cloth_actor = 0;      // the actor the counts below are for (a new actor starts them again)
        std::uint8_t cloth_runs = 0;        // checks in a row that found it running (kClothSure: then once a second)
        std::uint32_t cloth_tick = 0;       // frames since the last check once it is sure
        bool cloth_said = false;            // 'Pn cloth runs' written for this actor
        // Row 403 (CoopCloth::KeepMotion): the place of this slot's last setter call (Move) and its actor; a
        // call no further than a step from it keeps the cloth's motion (the setter's teleport reset undone).
        std::optional<Vec3> cloth_moved_at;
        std::uint64_t cloth_moved_actor = 0;
        bool cloth_keep = false;            // the pending setter call is a step: KeepMotion after it
        std::uint32_t cloth_kept = 0;       // calls whose reset was undone / kept since the last 'body:' line
        std::uint32_t cloth_reset = 0;
        std::uint32_t body_rest = 0;        // frames of each kind since the last 'body:' line
        std::uint32_t body_warp = 0;        // frames a place was written and the setter owed
        std::uint32_t body_set = 0;         // setter calls really made
        std::uint32_t body_yield = 0;       // frames the place gave way to our own Link
        std::uint8_t body_settle = 0;       // shown again after a park: setter calls still owed (kBodySettleFrames)
        std::uint32_t body_queued = 0;      // frames in a row the game still had a teleport queued at our setter call
        bool lift_carried = false;          // N5: last frame's place was carried by one of our lifts
        // fix-owner-dodongo-entry-pillar-0152: how the body is kept out of our motor lift, as last said, and when
        CoopPlatformCarry::Out lift_kept_out = CoopPlatformCarry::Out::no;
        std::uint64_t lift_kept_out_ms = 0;
        float body_moved_max = 0.0f;        // the furthest the game had the body from our last place
        std::optional<Vec3> body_last;      // the place last written
        std::optional<Vec3> body_parked;    // where the body was last parked (hidden); unset: shown
        CoopPuppetSound::State sound;       // the player's Ocarina on it (issue 152)
        CoopPuppetSound::LongState long_sound;  // their songs played back (design-ocarina-songs-heard)
        bool block_listed = false;          // its block is in CoopPuppetSound's list (a replay is never re-sent)
        CoopPuppetSound::StepsWatch steps_watch;  // row 510 F3: a real Player copy's footsteps line, once per copy
        CoopLinkSound::Player link_sound;   // the player's own sounds on it (issues 131, 152)
        // the player's own effects on it (row 310: spin charge, trail, Din's Fire), on its ELink user
        CoopLinkSound::Player link_effect = CoopLinkSound::EffectPlayer();
        CoopLinkSound::NayruFeed nayru;  // fix-owner6-nayru: its body's 'Nayru time left' feed (HeardCall)
        CoopLinkSound::NayruTimer nayru_timer;  // fix-owner6-nayru-3: its real Player body's Nayru timer (HeardCall)
        // design-native-copies-uses-0144 U1 (LiveOwn, LiveSounds): the use (CoopNativeInput::Use) its own command plays
        // live now (0 none), the last time one did, and the sound names it played itself meanwhile (one source).
        std::uint8_t live_use = 0;
        std::uint64_t live_sound_ms = 0;
        std::vector<std::string> live_sounds;
        CoopLinkSound::Player link_piece = CoopLinkSound::PieceEffectPlayer();  // its held pieces' (the sword trail)
        CoopLinkSound::Player link_navi = CoopLinkSound::NaviEffectPlayer();  // row 316: their Navi's, on their fairy
        // build-sync-net-lanes-0144 P3: their Navi's voice (her call), on their fairy's sound user
        CoopLinkSound::Player link_navi_voice = CoopLinkSound::NaviVoicePlayer();
        CoopLinkSound::NaviRed navi_red;  // row 316: their Navi's red (Status_Red), on their fairy
        CoopPuppetFlame::State flame;       // their lit Deku stick's flame on it (issue 248)
        CoopPuppetFlame::Looks looks;       // design-trial-weapon-looks-0144 P3: their pieces' Trial weapon looks
        CoopRogueAura::Keeper aura;         // their upgrade looks on it (design-trial-upgrade-aura-0144 P2)
        CoopAsVars::Writer as_vars;         // row 307: the player's AS variables on a character's AS
        coop::host::AsVarsMemo as_vars_memo;  // the probe's 'vars' line: its AS's handles (reads only)
        // Character Select: what the colour routine was last given for this actor (Target::custom), when,
        // and what the call under way gives it.
        std::optional<std::uint64_t> dressed;
        std::uint64_t dress_ms = 0;
        std::uint64_t dress_asked = 0;
        // Actors made for this player that are not `taken` any more (kStrayDeleteMs):
        // deleted until gone, so there is never a second puppet of one player.
        struct Stray {
            std::uint64_t actor = 0;
            std::uint64_t vtable = 0;  // as taken: a reused address is left alone
            std::string name;          // the actor made, read back when the game has it
            std::uint64_t next_ms = 0; // the next delete call
            int deletes = 0;
            std::string scene{};       // given_up only: where it was given up ("" not known)
        };
        std::vector<Stray> strays;
        // fix-solo-frame-leaked-totals-0153: strays given up on (kStrayMaxDeletes) that are real Players: no more delete
        // calls, but listed (SlotView::stray_players, a still pad) until the game has let them go.
        std::vector<Stray> given_up;
        // A create that timed out before the game gave its actor (stall 352b): its handle slot still holds the request
        // and the game may still make it. Watched until it is gone: taken when ready, then this slot's copy again when
        // it is still the one wanted here (adopted), else a stray (deleted); dropped or failed: forgotten. Its handle
        // slot is not used for a new create meanwhile. Never a second copy of one player, never one left in the game.
        struct Late {
            std::uint64_t handle = 0;
            std::uint64_t request = 0;  // last seen in the handle slot; 0 none yet
            std::string name;           // the actor asked for
            std::string scene;          // where
            std::uint64_t since_ms = 0;
        };
        std::vector<Late> late;
    };
    // Row 11: a session player's real Player (not a local co-op player's: their numbers are past kMaxPlayers).
    static bool RemoteNative(const Slot& slot);
    // Row 11 animations: the call that gives a real Player's character controller the gravity scale it wants now
    // (0 parked, 1 shown), when it differs from the one last given (Slot::native_gravity).
    std::optional<Call> NativeGravity(Slot& slot, Guest& guest);
    std::optional<Call> NativeStill(Slot& slot, Guest& guest);  // sweep-fix-a A2: a parked real Player's speed 0
    // Row 11 animations: player `number`'s real Player is live and wears its player's look (NativeDressed), so it
    // may be shown; until then their donor stands in, drawn as their puppet.
    bool NativeReady(std::uint8_t number) const;
    // Row 11 animations: whether a remote real Player is shown for `t` (else parked out of sight, no input, or
    // settling on their place, not drawn: row 381, Slot::native_settling). Their donor stands in when it is not.
    bool NativeShown(const Target& t) const;
    // Row 11 animations: whether a remote real Player is parked out of sight for `t` (their action, not dressed yet).
    bool NativeParked(const Target& t) const;
    // design-epona-p4-fail-0144 P3: player `number`'s real Player is on their horse copy by the game's ride.
    bool HorseMounted(std::uint8_t number) const;
    // P3: it waits for its horse copy's seat: parked on its player's place, not far above it, so the ride starts there.
    static bool HorseSeatWaits(const Slot& slot);
    // fix-epona-seat-ride-command-0144: while it waits (HorseSeatWaits, not bound), the ground spot beside its horse copy
    // it is parked on (gravity 1: it lands by the game's own Land -> Wait before the first ride call). Nothing: not
    // waiting, or the horse copy's place not read.
    std::optional<Vec3> HorseGroundSpot(const Slot& slot, Guest& guest);
    // P3: one frame of a real Player whose seat is bound: no place of ours; drawn once it is on the horse.
    void HorseSeatFrame(Slot& slot, Guest& guest);
    // rca-epona-seat-rider-floats-0144: while it is mounted (only then), its player's sampled horse command on its AS
    // slot 0 with Animate's own steps (PlayFollow); its own command played over it is played again the next frame.
    std::optional<Call> HorsePoseCall(Slot& slot, const Target* target, Guest& guest, std::uint64_t now_ms);
    static void ForgetHorsePose(Slot& slot);
    // Row 381: player `number`'s real Player settles (Slot::native_settling).
    bool NativeSettling(std::uint8_t number) const;
    // Row 353: a parked real Player is not drawn (500 m up it was a speck in the sky and its shadow on open
    // ground), by the game's own visibility switch, as our Link under an enemy form (coop_enemy_forms.h BodyHide):
    // ExecuteModelSetVisible (main+0x2737e50) sets/clears bit 0x800000 of actor+0x4ac, with the shown bit 0x10000
    // (coop_char_colours.h), and its gear pieces by HideGear. Each parked frame (the game may show it again);
    // NativeUnhide sets back only the bits and pieces WE turned off (one the game had off stays so).
    void NativeHide(Slot& slot, Guest& guest);
    void NativeUnhide(Slot& slot, Guest& guest);
    enum class Pending {
        none, malloc, create, take, drop, remove, play, frame, sync, equip, unequip, hold, gravity,
        hold_check, move, sound, link_sound, link_effect, link_piece, link_navi, link_navi_voice, navi_red, stray, own_state, head_show, head_hair, flame, look, dress, as_var,
        late_take, late_drop, carrier_pose, throw_kind, nayru, our_nayru, long_sound, aura
    };
    // design-ocarina-songs-heard: the player's long Ocarina sounds on their own slot (CoopPuppetSound::NextLong).
    std::optional<Call> OcarinaLongCall(Slot& slot, const Target* t, Guest& guest, std::uint64_t now_ms);
    // The slot's block in CoopPuppetSound's list before it plays an Ocarina sound (said once when all are in use).
    void ListBlock(Slot& slot);
    bool blocks_full_said_ = false;
    // A late create's next call (Slot::Late), if any is due; Finish of its take or drop.
    std::optional<Call> LateStep(Slot& slot, Guest& guest);
    void LateTaken(Slot& slot, Guest& guest, const Slot::Late& late, std::uint64_t actor, std::uint64_t now_ms);
    // The one take of an actor as the slot's copy (a create that landed in time, or a late one adopted, LateTaken):
    // the slot holds it, and the actor counts as made (lift_taken_: a later drop is a load's; carry_made_).
    void TookActor(Slot& slot, std::uint64_t actor, std::uint64_t vtable);
    // fix-puppet-stray-storm-low-memory-0152: counts a failed create of the slot; the wait before its next (FailedCreate),
    // its end (a new scene or session); the PC's memory state, once a frame (low under CoopMemProbe::kLowMb free, until
    // kRearmMb), and whether a slot whose create failed waits for it.
    std::uint64_t FailedCreate(Slot& slot);
    void EndBackOff(Slot& slot, std::uint64_t now_ms);
    void MemoryState();
    bool MemoryHold(const Slot& slot);
    // sword-3: once a frame, the game's state of one of the local Link's own
    // slots (CoopPuppetOwn::kSlots, in turn), for the sender (coop_puppet_own.h).
    std::optional<Call> OwnState(Guest& guest);
    // The slot's taken actor becomes a stray (above); the slot then has none.
    // rc14 B1: a create still pending when the scene changed: ended (the load ends it), made again at once.
    void CreateEndedByLoad(Slot& slot, Guest& guest, std::uint64_t now_ms);
    void Abandon(Slot& slot, Guest& guest, std::uint64_t now_ms, const char* why);
    // Strays gone, reused or given up are dropped; the next delete call for one, if due.
    std::string StrayCheck(const Slot::Stray& s, Guest& guest) const;
    void KeepStrays(Slot& slot, Guest& guest);
    void KeepSlotsSeen();  // SlotsSeen's copy made again, once a frame (the calc thread)
    bool LatePlayerNow() const;  // LatePlayerLeft from the slots and late_lost_ (the calc thread)
    void WatchLate(Slot& slot, std::uint64_t now_ms);  // the slot's create timed out: watched as Slot::Late
    void LateUnwatched(const Slot::Late& late);  // counted (row 953), and a real Player's scene kept (late_lost_)
    std::optional<Call> DeleteStray(Slot& slot, Guest& guest, std::uint64_t now_ms);

    void NewFrame(Guest& guest, std::uint64_t now_ms);
    void PoseFrame(Guest& guest, std::uint64_t now_ms);
    bool HolderTakesPose(const Slot& slot) const;  // rows 435/436: a real Player that holds takes its player's poses
    void AsVarsProbeFrame(Guest& guest, std::uint64_t now_ms);
    void Finish(Guest& guest, std::uint64_t result, std::uint64_t now_ms);
    std::optional<Call> Next(Slot& slot, Guest& guest, std::uint64_t now_ms);
    std::optional<Call> Create(Slot& slot, const Target& target, Guest& guest);
    // fix-crash-as-custom-param-0144: true = the Player-effect body `target` waits for room in the game's
    // ELinkUserCreate heap (asked again later); false = make it now. Says the heap line before each such create.
    bool ELinkRoomWait(Slot& slot, const Target& target, Guest& guest, std::uint64_t now_ms);
    bool CreateGateWait(Slot& slot, const Target& target, std::uint64_t now_ms);  // fix-create-oom-crash-0144
    // The same, once a slot's such body is live: what it took, and the need raised to it (CoopELinkHeap::Learn).
    void ELinkTook(Slot& slot, Guest& guest);
    int LivePlayerEffectBodies() const;
    // look-donor-room: another player's own shown body still has to be made (for at most kDonorAfterOwnMs from when it
    // was first missing), so `player`'s donor leaves it the last room.
    bool OwnBodyToCome(std::uint8_t player, std::uint64_t now_ms) const;
    // A wanted body that is not live is still given its kDonorAfterOwnMs (0: lost in this very step).
    static bool StillAwaited(const Slot& s, std::uint64_t now_ms) {
        return s.missing_since_ms == 0 || now_ms < s.missing_since_ms + kDonorAfterOwnMs;
    }
    // Once a second: a shown body waiting for room gets that of the donor of a player who is not shown here; with none
    // waiting, a player whose real Player was given up for a wait is tried again when there is room.
    void LookRoomStep(Guest& guest, std::uint64_t now_ms);
    std::uint64_t Resolve(Slot& slot, Guest& guest);
    std::optional<Call> Animate(Slot& slot, const Target& target, Guest& guest,
                                std::uint64_t now_ms);
    // The command slot `index` of `controller` plays (slot +0x10), when readable (carry-fable-5: any slot).
    static std::optional<std::string> Playing(Guest& guest, std::uint64_t controller, std::int32_t index = 0);
    // carry-fable-5 (CoopCarriedPose::WalkLayer): the Player AS's upper-body slot, read from our own Link (0: not
    // known yet).
    std::int32_t UpperSlot(Guest& guest);
    std::optional<Call> Equip(Slot& slot, const Target& target, Guest& guest,
                              std::uint64_t now_ms);
    // Character Select: the player's Customize options on a character's puppet, by that mod's own routine
    // in the game's code (cz_puppet: x0 the actor, x1 Target::custom). Called when they change, and again
    // every kDressAgainMs while any is set (a model that was not loaded yet). Never when the bytes at its
    // place are not the ones the pack names (another build of the mod, or its code is not in the game).
    std::optional<Call> Dress(Slot& slot, const Target& target, Guest& guest, std::uint64_t now_ms);
    // Row 510: a player's relayed sounds / effects on the body shown for them (a puppet or their shown real Player),
    // and their Navi's keys on their fairy (their own slot only).
    std::optional<Call> HeardCall(Slot& slot, const Target& t, Guest& guest, std::uint64_t now_ms);
    std::optional<Call> NaviKeysCall(Slot& slot, Guest& guest, std::uint64_t now_ms);
    // design-trial-upgrade-aura-0144 P2: their upgrade looks on this body (CoopRogueAura::BodyNext), shown and heard.
    std::optional<Call> AuraCall(Slot& slot, const Target& t, Guest& guest, std::uint64_t now_ms);
    void SayAura(Slot& slot);
    static constexpr std::uint64_t kDressAgainMs = 3000;
    std::optional<Call> Hold(Slot& slot, const Target& target, Guest& guest,
                             std::uint64_t now_ms);
    // design-native-copies-default-0144 P3: a real Player's pieces in hand told to the Planner (NativeInHand), its
    // fights ended, and its 5 s line.
    void NativeGearStep(Slot& slot, const Target& target, std::uint64_t now_ms);
    void LeftBehind(Slot& slot, Guest& guest, std::uint64_t now_ms);
    void RefusedCopy(Slot& slot, Guest& guest, std::size_t i, std::uint64_t piece, std::uint64_t now_ms);
    // The name of the piece the game holds in equipment slot `s` of `actor`: "" none, nullopt not read (not set up).
    std::optional<std::string> MadeIn(Guest& guest, std::uint64_t actor, int s) const;
    // design-look-mismatch: a real Player (or its donor) whose look differs from the other at an equipment handle
    // (native_undressed_) while its player wears a piece there, we believe it worn, and the game's slot is empty:
    // the game took it off (another player's real Player is a second Player in OUR game and follows OUR save: our
    // own held-item change emptied its held slot, owner rc0130 A 16767). The piece is worn again by Equip's own
    // call: at most kRewearTries in a row, kRewearMs apart, counted anew once the handle matched again.
    void Undressed(Slot& slot, const Target& target, Guest& guest, std::uint64_t now_ms);
    // gear-refused-0130: the worn piece `i`, whose slot holds `made` instead, is worn again once per actor (true)
    // before row 198 / row 320 judge it. A new actor's EquipmentUser setup (main+0x2df6290) wears OUR save's gear
    // (main+0x2df6c80) once it is ready, 0..N frames after it is made: after our first equip, our save's piece
    // replaced theirs. Patch 0058 skips that equip for our actors (DressedByUs); without it, this wears it again.
    bool GameReplaced(Slot& slot, std::size_t i, const std::string& made);
    // Row 499 (design-fix-499 section 3): once per calc frame, after dressed_actor_ is published: the game's one
    // registered player's EquipmentUser kept on our own Link (KeepEquipRegistered), so a pause-menu equip is worn.
    // Only once another player's actor was dressed during this Link's life (solo / co-op idle: never written).
    void KeepOurEquipRegistered(Guest& guest, std::uint64_t now_ms);
    // Row 504 (design-fix-504 section 3, review-504 conditions): once per calc frame, after KeepOurEquipRegistered:
    // the game's heal/magic target id (M+0x468) taken back for our Link while it names one of our copies (another
    // player's copy, donor, parked PvP Player, or a local co-op player's Link). Solo / no copies: never written.
    void KeepOurHealTarget(Guest& guest, std::uint64_t now_ms);
    // Row 522 (reports/design-fix-522.md 4b): once per calc frame, after KeepOurHealTarget: the game's player id
    // M+0x480 taken back for our Link from another player's actor (copy, parked PvP Player, seat Link) or a gone one.
    void KeepOurPlayerId(Guest& guest, std::uint64_t now_ms);
    // owner5c U1 (coop_magic_record.h): once per calc frame, after KeepOurPlayerId: every other player's real Player
    // (copy, PvP twin, parked PvP Player) keeps its magic record equal to our Link's, and a local co-op seat's change is
    // the shared value; the game mirrors each Player's record into PlayerStatus.MP, so a copy's own record made our
    // magic bar bounce. Puppets and donors are searched once and kept the same when one has a record (r2, related
    // case). Our own record is read every frame and its changes said (r2: P2's solo no-drop), nothing written
    // when no other player's actor is there.
    void KeepCopiesMagic(Guest& guest, std::uint64_t now_ms);
    // The actors of other players the one-player-slot keepers take back from (never our Link): `player` = a real
    // Player (its setup writes M+0x468 / M+0x480).
    struct TheirActor {
        std::uint64_t actor = 0;
        std::string who;
        bool player = false;
    };
    std::vector<TheirActor> OtherPlayersActors(std::uint64_t link) const;
    // Row 522 4e: the 'our Link wears ...' proof line (KeepOurPlayerId calls it).
    void SayOurWear(Guest& guest, std::uint64_t now_ms, bool id_ours);
public:
    // Row 504 round 2: whether a co-op session is connected (Publish, every frame); its end clears HealSession.
    void SetCoopSession(bool on) { heal_coop_.store(on, std::memory_order_relaxed); }
private:
    // Row 320: a worn twin the game did not make for kRefusedForMs: every puppet wears its 0.12.0 copy instead.
    void TwinCheck(Slot& slot, Guest& guest, std::uint64_t now_ms);
    // The piece a puppet wears for `want`: the 0.12.0 copy for a twin the game refused (twin_refused_).
    std::optional<std::string> Wearable(const std::optional<std::string>& want) const;
    // design-native-copies-uses-0144 U1 (build-native-copies-uses-0144-u2 '## U1'): what slot `slot` wears for
    // `want`: Wearable's, and for a remote player's real Player (not a _Pvp one) the piece's harmless
    // <item>_CopyGear twin when the pack made it (NativeGearTwin). One name, so worn / equip_name / LeftOff agree.
    // fix-puppet-gear-unmakeable-0152: a piece (gear index `i`) this game has no actor for (gear_unknown_), or one
    // given up with nothing worn (stand_in_for), is its GearStandIn first.
    std::optional<std::string> WornWant(const Slot& slot, std::size_t i, const std::optional<std::string>& want) const;
    // U1: the command NativeSettle judges for a remote real Player whose own command `own` is the use their player's
    // game confirmed (LiveUseOf) or the tail of it: "" (shown, as a move). Also tells the Planner the copy's own
    // family (the match) and whether it wears its sword's twin. Anything else: `own`.
    std::optional<std::string> LiveOwn(Slot& slot, const std::optional<std::string>& own);
    // U1: one source per sound: while their real Player plays a use live, the names its own sound user plays are
    // learned and their relayed ones of those names are not started on it (until kLiveSoundTailMs after the use).
    void LiveSounds(Slot& slot, Guest& guest, std::uint64_t user, std::uint64_t now_ms);
    static constexpr std::uint64_t kLiveSoundTailMs = 500;
    std::optional<Call> Move(Slot& slot, Guest& guest);
    // Whether the game still has a teleport queued for this actor (kSetQueueWord); false when not readable.
    bool TeleportQueued(Guest& guest, std::uint64_t actor) const;
    std::optional<Call> SetFrame(Slot& slot, std::uint64_t controller, float frame);
    // Animate's show steps for `anim` (sample `serial`) on the slot's AS slot 0: the game's play call when the name
    // is new, then its frame, the partial slots, and the frame again when a new sample finds it kFrameSlack off.
    std::optional<Call> PlayFollow(Slot& slot, const Anim& anim, std::uint32_t serial, Guest& guest,
                                   std::uint64_t controller, const std::string& who);
    static std::uint64_t Controller(Guest& guest, std::uint64_t actor);
    // Row 381: the AS command an actor plays in its slot 0 (its controller by kControllerPath, the chain
    // PlayerReader::read_animation reads our own Link by); nothing when the chain or the name is not there.
    static std::optional<std::string> OwnCommand(Guest& guest, std::uint64_t actor);
    static std::optional<float> Frame(Guest& guest, std::uint64_t controller);
    // The colour into the live puppet's model (coop_colors.h), every frame
    // it is not there yet (a new actor, or the game wrote its own).
    void Tint(Slot& slot, Guest& guest, std::uint32_t color);
    // request false (sync-lag-0131-2): the drawn transform only (+0x31c/+0x328), not the engine's pending one.
    void Pose(Slot& slot, Guest& guest, const Vec3& position, const Mat3* rotation,
              std::uint64_t now_ms, bool request = true);
    // Park the puppet under the floor with everything it holds: a held piece is an
    // actor of its own (the Hookshot's claw is bound to a bone, a bottle to the hand),
    // and moving only the puppet leaves the pieces where they were. The game keeps
    // stepping them, and one whose owner it can no longer follow crashes it
    // (0xc0000005 reading a null + 0x7d8, seen 2026-11-15 while the other player
    // changed to the Hookshot as the puppet came and went).
    void Park(Slot& slot, Guest& guest, const Vec3& position, std::uint64_t now_ms);
    // The actors the game keeps for the puppet's equipment slots (a worn piece, a
    // held one); empty when it has no EquipmentUser yet.
    struct PieceActor {
        std::uint64_t actor = 0;
        std::uint32_t state = 0;
    };
    std::vector<PieceActor> Pieces(Slot& slot, Guest& guest) const;
    // The present piece in equipment slot `s` (0 to 7), or 0.
    std::uint64_t PieceIn(Slot& slot, Guest& guest, std::uint32_t s) const;
    // fix-trial-torch-burns-shield-0153: once a frame, the shield each other player's body wears here takes no fire
    // (CoopTorchFlame::RefuseFire). Whether a Deku Shield burns up is its player's own game's to say.
    void RefuseShieldFire(Guest& guest);
    void DrawAt(Slot& slot, Guest& guest, const Target& target, std::uint64_t now_ms);
    // Native puppets phase 1 (coop_puppet_body.h).
    static void ResetBody(Slot& slot);
    std::optional<CoopPuppetBody::Capsule> OwnBody(Guest& guest);
    // Row 312 round 5: our own Link's lift from its BSA action verbs (CoopLiftPlayer::LiftOfVerbs), read once a
    // frame; nothing when its BSA could not be read. Published for the lift glue (OurLinkLift).
    std::optional<CoopLiftPlayer::OurLift> OwnLift(Guest& guest);
    bool PlayerLiftHolds(Guest& guest) const;  // LiftHoldRead
    // lift-model: true when our Link's Lifter holds this copy and the lift does not keep it (`kept`): the game's
    // own let-go is owed (LetGoCall) and the caller leaves the copy where the game has it this frame.
    bool LetGoFirst(Slot& slot, Guest& guest, bool kept, const char* what);
    // lift-model-b step 2: the carrier's real Player's Lifter holds the carried player's donor (third games).
    std::optional<Call> ThirdHoldCall(Slot& slot, Guest& guest, bool ending);
    void ThrowTrace(Slot& slot, Guest& guest);  // throw-up-fable-2: log only
    bool ThrowClear(Slot& slot, Guest& guest);  // throw-up-fable-2: kept out from under our thrown Link
    std::optional<Call> ThrowFlyCall(Slot& slot, Guest& guest);  // throw-c: our thrown Link's mover, once a frame
    // carry-fable S2: our real Link rides the seat on the copy of the player carrying it (CoopLiftPlayer::SeatRide).
    std::optional<Call> SeatRideCall(Slot& slot, Guest& guest, bool ending);
    // design-form-grab step 2b: this player's Link copy rides the seat of the form holding them (SetGrabRideHost).
    std::optional<Call> GrabRideCall(Slot& slot, Guest& guest, bool ending);
    // design-epona-native-seat-0144 P3: this player's Link copy rides its horse copy (SetHorseRideHost).
    std::optional<Call> HorseRideCall(Slot& slot, Guest& guest, bool ending);
    std::optional<Call> ObjectHoldCall(Slot& slot, Guest& guest, const Target* target, bool ending);  // row 414
    // lift-anim-0131 order 2 (CoopCarriedPose::Carriers): that carrier's real Player plays its player's sampled carry
    // (Lift*) on slot 0 while its Lifter holds the donor; its AI's own slot-0 plays are skipped meanwhile.
    std::optional<Call> CarrierPoseCall(Slot& slot, const Target* target, Guest& guest);
    void AfterLiftFrame(Slot& slot, const Target* t, std::uint64_t now_ms);  // row 408: lift over -> lift_fresh
    void FreshCopies();  // row 408: the spare copies' targets, and the one-frame swap (NewFrame)
    // Row 445: this live copy's PvP mode swap is under way (kind_fresh, made by FreshCopies): its actor stays drawn.
    bool KindSwapping(const Slot& slot) const { return after_lift_ && slot.kind_fresh; }
    // warp-while-carried: this real Player is to be parked, but its Lifter holds a player or a thing: not yet.
    bool ParkWaits(Slot& slot, const Target& t);
    bool ThirdHeld(const Slot& slot) const;  // a donor slot a carrier's Lifter holds (no place, park or setter of ours)
    bool ThirdLetGoFirst(Slot& slot, const char* what);  // a held donor to be deleted or parked: let go first
    std::optional<Call> LetGoCall(Slot& slot);
    void BodyProbe(Guest& guest, std::uint64_t actor, const std::string& who) const;
    static bool ClothProbeOn();  // LICHII_COOP_DEBUG_CLOTH=1, read once
    void ClothProbe(Guest& guest, std::uint64_t actor, const std::string& who) const;
    void ClothRun(Slot& slot, Guest& guest);  // row 375: let the copy's paused cloth run (coop_cloth.h)
    void Poll(Slot& slot, Guest& guest, std::uint64_t now_ms);
    const Target* Wanted(std::uint8_t number) const;
    bool Drawn(const Slot& slot, std::uint64_t now_ms) const;
    Slot& SlotFor(std::uint8_t number);
    void Say(const std::string& text) const;
    void Status(Guest& guest, std::uint64_t now_ms);
    // The player a slot's seen lines are for: 0 for the debug puppet and a fresh spare (no line).
    static std::uint8_t SeenPlayer(const Slot& slot) {
        return slot.number == 0 || slot.number >= kFreshBase ? 0 : PlayerOf(slot.number);
    }
    CoopSeen::Once seen_;  // the calc thread only: one seen line per event
    void SeenGear(Slot& slot);  // after an equip or unequip

    Log log_;
    bool verbose_;
    bool anim_;
    bool pose_copy_ = false;
    std::set<std::string> gear_unknown_;   // pieces this game has no ActorInfo row for (GameKnowsActor), the whole run
    std::set<std::string> twin_refused_;   // row 320: twins the game did not make (TwinCheck), for the whole run
    bool as_vars_probe_on_ = false;
    CoopAsVars::Probe as_vars_probe_;
    bool debug_voice_ = false;  // SetDebugVoice
    // The probe's 'vars' line (AsVarsProbeFrame): our Link's handles, its pace and count.
    static constexpr std::uint64_t kVarsEveryMs = 250;
    static constexpr int kVarsMaxLines = 4000;
    coop::host::AsVarsMemo as_vars_memo_ours_;
    std::uint64_t as_vars_ms_ = 0;
    int as_vars_lines_ = 0;
    std::uint64_t character_apply_ = 0;
    std::map<std::string, std::string, std::less<>> sound_lists_;
    std::array<std::uint8_t, 16> character_apply_head_{};
    int character_apply_state_ = 0;   // 0 not checked, 1 the routine is there, 2 it is not (or cannot be called)
    // Its calls in a row that the runtime could not make (a routine that is not a game function the build knows):
    // at kDressNotMade co-op's own dressing takes over (DressTargets).
    int dress_not_made_ = 0;
    static constexpr int kDressNotMade = 2;
    bool matrix_call_ = false;
    bool after_lift_ = true;  // SetAfterLift
    std::vector<std::string> body_actors_;  // SetBodyActors
    // Our own Link this frame, for CoopPuppetBody::Yield: read once a frame, when a copy with a body is drawn.
    std::uint64_t own_body_frame_ = 0;
    std::optional<CoopPuppetBody::Capsule> own_body_;
    std::uint64_t own_lift_frame_ = 0;  // OwnLift's frame and reading (0: never read)
    std::optional<CoopLiftPlayer::OurLift> own_lift_;
    std::optional<CoopLiftPlayer::OurLift> own_lift_before_;  // round 6: the reading of the director frame before
    std::optional<CoopLiftPlayer::GameHeld> own_held_;  // round 7: what our Link's Lifter holds (nothing: not read)
    std::uint64_t own_lifter_ = 0;  // lift-model: our Link's Lifter as OwnLift read it on own_lift_frame_ (0 none)
    bool own_held_read_said_ = false;
    std::optional<CoopLiftPlayer::OurLift> own_lift_said_;  // the last one logged
    bool own_lift_read_said_ = false;                       // 'verbs not read' logged
    bool own_throw_said_ = false;  // lift-throw-0131: the Lifter's throw words logged for this throw
    std::uint64_t own_throw_ms_ = 0;  // carry-smooth-0121: the steady ms our Link's main verb last said Throw; 0 never
    float tint_ = 0.0f;
    std::atomic<bool> null_reads_zero_{true};
    std::atomic<bool> item_step_wrapped_{false};   // SetItemStepWrapped
    mutable std::mutex tunic_mutex_;
    std::set<std::string> tunic_failed_;           // guarded by tunic_mutex_
    // fix-carry-refused-custom-models-0144: the characters' real Players NativeFails put on tunic_failed_, with their
    // player's failures this session (NativeStrikes); RetryNativeCharacters takes them off again. Guarded by tunic_mutex_.
    std::map<std::string, int> native_character_fails_;
    std::uint32_t native_scene_loads_ = 0;  // NativeSceneLoads() last seen (the director's frame)
    std::map<std::string, int> tunic_timeouts_;    // by actor name
    bool tunic_proven_ = false;  // a tunic puppet spawned with its model: the pack has them
    // Per player number: their real Player's create timeouts in a row (reset when it spawns; kNativeTimeouts).
    std::array<int, coop::protocol::kMaxPlayers + 1> native_timeouts_{};
    // fix-native-adopt-freeze-cause-0144: NativeHolders (NewFrame), and the slots told once that their real Player
    // waits for room (NativeBodies >= kMaxNativeBodies; cleared when one is made).
    std::atomic<std::uint32_t> native_holders_{0};
    std::set<std::uint8_t> native_cap_said_;
    // Every real Player of ours in the game or asked for: slots creating, live or deleting one, strays and late
    // creates of one (an old body counts until the game has deleted it: state 7).
    std::size_t NativeBodies() const;
    // Row 724: per player number, the real Players of theirs that spawned this session (NativeProofKey: "" for Link's,
    // either age or its PvP twin; a character's own name): that actor's later create timeouts never end it (cleared
    // with native_timeouts_ by ResetNativeTimeouts). Per actor (round 2 review): Link's real Player spawning proves
    // nothing for a Character Select character the pack may not make, nor the other way round.
    std::array<std::set<std::string>, coop::protocol::kMaxPlayers + 1> native_proven_{};
    static std::string NativeProofKey(const std::string& actor);
    bool NativeProven(const Slot& slot) const;
    std::atomic<std::uint32_t> native_reset_{0};   // ResetNativeTimeouts: taken by the next frame
    bool stall_guard_ = true;                      // SetStallGuard
    std::size_t late_index_ = 0;                   // the Slot::late entry a Pending::late_take/late_drop is for
    static constexpr int kNativeTimeouts = 2;
    void TunicFails(const std::string& actor, const std::string& why);
    // An own-look puppet (IsOwnLookPuppet) the game refuses or does not make: on tunic_failed_ (the planner's next body
    // down) until our next zone load, the kNativeStrikes-th time for the session (RetryNativeCharacters);
    // never for the session once the game made that actor (lift_taken_).
    void OwnLookFails(const Slot& slot, const std::string& why);
    // Refusals in a row that are its failure: kRefusedTunicFallback, kRefusedFast once it failed this session.
    int OwnLookRefusals(const std::string& actor) const;
    std::map<std::string, int> own_look_fails_;  // by actor name, this session; guarded by tunic_mutex_
    std::map<std::pair<std::string, unsigned>, int> own_look_timeouts_;  // (actor, player number): in a row
    // A remote real Player failed: a character's (CoopNative_<Age>_C<nnn>) only drops that copy, Link's only that
    // player's real Player (NativeFailed); both are tried again at our next zone load.
    void NativeFails(const Slot& slot, const std::string& why);
    // Since player n's last input frames came (NativeInputHeard), on our clock; unset: none came yet.
    std::optional<std::uint64_t> NativeInputAge(std::uint8_t number, std::uint64_t now_ms);
    std::array<std::uint32_t, coop::protocol::kMaxPlayers + 1> input_heard_{};     // NativeInputAge's last count
    std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1> input_heard_ms_{};  // ... and when it changed
    // fix-carry-refused-custom-models-0144: the failed characters' real Players are tried again: `all` (a new session)
    // every one, else (our zone loaded) those whose player failed fewer than kNativeStrikes times this session.
    void RetryNativeCharacters(bool all);
    // Row 405: a live real Player kept on its player's place each frame (coop_native_keep.h).
    void NativeKeep(Slot& slot, Guest& guest, const Vec3& at, const Target& t, std::uint64_t now_ms);
    std::vector<std::string> no_lift_actors_;      // SetNoLiftActors (sorted)
    std::set<std::string> lift_failed_;            // guarded by tunic_mutex_
    std::map<std::string, int> lift_drops_;        // by actor name: state-4 drops before it was ever taken
    std::map<std::string, int> drops_here_;        // by actor name: state-4 drops in a row in this scene (calc thread)
    std::set<std::string> dropped_here_;           // DroppedHere; guarded by tunic_mutex_
    std::set<std::string> lift_taken_;             // actors taken once: their drops are a load's, never the pack's
    void LiftDropped(const std::string& actor, const std::string& who);
    // fix-players-invisible-until-load-0144: counts a state-4 drop in this scene; true when it put `actor` on DroppedHere.
    bool DroppedInScene(const std::string& actor, const std::string& who);
    std::vector<std::string> carry_actors_;        // SetCarryActors (sorted)
    std::vector<std::string> own_skeleton_actors_;  // SetOwnSkeletonActors (sorted)
    std::uint64_t pose_fits_ = 0;  // bit n: player n's character body takes their poses (PoseFrame, CoopPose::Fits)
    std::atomic<bool> carry_off_{false};
    bool carry_made_ = false;                      // a carry twin was taken once: the game makes them
    std::map<std::string, int> carry_timeouts_;    // by actor name: create timeouts before one was made
    void CarryFails(const std::string& actor, const std::string& who, const std::string& why);
    std::atomic<bool> look_off_{false};            // LookCopiesOff
    bool look_made_ = false;                       // a look copy spawned once: the game makes them
    std::string refused_why_;                      // SetRefusedWhy; guarded by tunic_mutex_
    std::set<std::pair<unsigned, std::string>> refused_said_;  // (slot number, actor): its refusal line said

    mutable std::mutex input_mutex_;
    Input next_input_;  // guarded

    mutable std::mutex seen_slots_mutex_;  // held for the copy or the swap only, never across a game call
    std::vector<SlotView> seen_slots_{};   // guarded: SlotsSeen()

    // The calc thread only.
    Input input_;
    CoopFollow::Cadence cadence_;  // jitter-2: the game frames' time made even (coop_follow.h)
    std::vector<Slot> slots_;
    std::uint64_t look_room_ms_ = 0;      // look-donor-room: LookRoomStep's last run
    std::array<CoopELinkHeap::LookRetry, 32> look_retry_{};
    std::uint64_t elink_need_ = 0;        // fix-crash-as-custom-param-0144: one Player user's room (0: kNeedDefault)
    std::uint64_t elink_said_ms_ = 0;     // the last heap line before a create (kELinkLineMs apart)
    std::shared_ptr<CoopCreateGate::Gate> create_gate_ = std::make_shared<CoopCreateGate::Gate>();  // SetCreateGate
    bool elink_unknown_said_ = false;     // "not readable" said once a run
    std::string NativeOffWords(const Slot& slot, Guest& guest, std::uint32_t state) const;
    CoopLinkSound::Budget sound_budget_;  // every puppet's sound starts together
    CoopLinkSound::Budget effect_budget_;  // every puppet's effect starts together (row 310)
    std::uint64_t our_user_named_ = 0;    // debug: our Link's sound user last logged (row 319)
    Pending pending_ = Pending::none;
    std::uint8_t pending_slot_ = 0;
    std::atomic<bool> late_player_left_{false};  // LatePlayerLeft()
    std::vector<std::string> late_lost_{};  // the scenes with a real Player's create no longer watched (LatePlayerLeft)
    std::uint64_t stray_actor_ = 0;  // the stray a Pending::stray call deletes
    std::uint64_t stray_frame_ = ~std::uint64_t{0};  // the frame of the last stray delete
    int calls_ = 0;  // this frame
    bool own_asked_ = false;      // OwnState asked this frame
    // fix-ocarina-puppet-upside-down-0143: our own Ocarina's hand line (NewFrame), read every kOwnHandMs.
    static constexpr std::uint64_t kOwnHandMs = 250;
    CoopOcarina::OwnHand own_hand_;
    std::uint64_t own_hand_ms_ = 0;
    bool our_nayru_asked_ = false;  // fix-owner6-nayru-4: OurNayruNext asked this frame
    CoopLinkSound::OurNayru our_nayru_;  // fix-owner6-nayru-4: our Link's Nayru timer across remakes
    std::size_t own_next_ = 0;    // the CoopPuppetOwn::kSlots index asked next
    std::size_t own_index_ = 0;   // the one a Pending::own_state call asks
    std::size_t first_slot_ = 0;  // where this frame's Step starts (round robin)
    std::uint64_t frames_ = 0;
    std::atomic<std::uint32_t> live_mask_{0};  // LiveMask(); written by the calc thread
    // Row 469: NoCopyMask() (calc thread writes); per player number, since when they are wanted and not live (0: not
    // so), their creates refused in a row (reset only by a made create or their leaving) and whether the line was said.
    void NoCopyFrame(std::uint32_t live, std::uint64_t now_ms);
    std::atomic<std::uint32_t> no_copy_mask_{0};
    bool held_said_ = false;  // the 'bodies held' line said (once a run)
    bool memory_low_ = false;  // fix-puppet-stray-storm-low-memory-0152: under kLowMb free, not yet back over kRearmMb
    bool memory_hold_said_ = false;  // its one 'creates wait for memory' line said (per low spell)
    bool link_wait_said_ = false;  // fix-charsel-black-screen-0144: the 'creates wait for our Link' line said (per wait)
    std::array<std::uint64_t, 32> not_live_since_ms_{};
    std::array<int, 32> refused_streak_{};
    // design-no-pack-visible-players-0143: the stand-in's switch and per-age counts (tunic_mutex_: StandInAges is read by
    // the planner), its probe meter per player number and the last body said per player (0xff: none yet).
    CoopStandIn::Switch standin_switch_ = CoopStandIn::SwitchFromEnv();
    std::array<CoopStandIn::Age, 2> standin_age_{};
    bool standin_pack_missing_ = false;    // rule (a) (SetStandInPack)
    std::string standin_missing_why_;
    std::atomic<bool> standin_made_{false};        // StandInNotice
    std::atomic<bool> standin_names_only_{false};
    std::atomic<std::uint64_t> standin_shown_ms_{0};  // SteadyMs() of the last frame a stand-in was shown (phase 2)
    std::array<CoopStandIn::Meter, 32> standin_meter_{};
    std::array<std::uint8_t, 32> body_said_ = [] {
        std::array<std::uint8_t, 32> a{};
        a.fill(0xff);
        return a;
    }();
    CoopStandIn::Out StandInDecide(bool adult) const;  // (takes tunic_mutex_)
    // The one log line per body change of a player: 'P<n>: body <old> -> <new> (<actor>): <why>'.
    void NoteBody(std::uint8_t number, CoopStandIn::Body body, const std::string& actor, const std::string& why);
    // A stand-in's frame: the place, the turn and the hide park only (the plain puppet's writes), and the meter.
    void StandInFrame(Slot& slot, Guest& guest, const Target& t, std::uint64_t now_ms);
    // A stand-in's calls: only its delete when its player goes, changes body or scene.
    std::optional<Call> StandInNext(Slot& slot, const Target* t, std::uint64_t now_ms);
    // A stand-in create the game refused or that timed out (rung 4 after kStandInRefused / kStandInTimeouts).
    void StandInFailed(Slot& slot, bool timed_out);
    std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> native_dressed_{};  // SetNativeDressed
    std::array<std::atomic<std::uint32_t>, coop::protocol::kMaxPlayers + 1> native_undressed_{};  // SetNativeUndressed
    std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> live_pvp_actor_{};  // LivePvpActor()
    std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> form_foe_{};  // SetFormFoes (D3)
    std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> live_pvp_parked_{};  // LivePvpParkedActor()
    std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> live_pvp_aim_{};  // LivePvpAimActor()
    std::array<std::array<std::atomic<std::uint64_t>, kPvpParkedMax>, coop::protocol::kMaxPlayers + 1>
        live_pvp_parked_all_{};  // LivePvpParkedActors() (row 433)
    std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> live_seen_actor_{};  // LiveSeenActor()
    std::array<std::atomic<std::uint64_t>, kDressedMax> dressed_actor_{};  // DressedByUs()
    std::array<std::atomic<std::int64_t>, kDressedMax> dressed_item_{};    // ItemOf(): beside dressed_actor_
    std::uint64_t equip_coop_link_ = 0;   // row 499: our Link while another player's actor was dressed in its life
    EquipGuard equip_guard_;              // row 499 / review C1: no write back of a Link being torn down
    std::uint64_t equip_written_link_ = 0;   // design 3a G3: the Link, eu and pair of our last write (0: none)
    std::uint64_t equip_written_eu_ = 0;
    std::uint64_t equip_written_aux_ = 0;
    std::uint64_t equip_left_said_ = 0;      // N1: the last "not ours, not dressed: left" actor said
    std::uint64_t equip_said_ms_ = 0;     // row 499: the last "registered again" line (rate limit)
    std::uint32_t equip_fixes_ = 0;       // row 499: re-registrations not yet said
    HealGuard heal_guard_;                // row 504: no write while loading or on a moving value
    std::uint64_t heal_link_said_ = 0;    // row 527: the Link whose 'our Link's receiver' line was said
    struct MagicHome {
        std::uint64_t at = 0;        // the record value's address (0: not found)
        std::uint64_t tried_ms = 0;  // when it was last looked for
    };
    std::map<std::uint64_t, MagicHome> magic_homes_;   // owner5c U1: actor -> its magic record (KeepCopiesMagic)
    std::set<std::uint64_t> magic_said_;               // owner5c U1: actors whose record line was said
    CoopMagicRecord::Agreed magic_agreed_;             // owner5c U1: the value all records hold
    std::uint64_t magic_missing_said_ = 0;             // owner5c U1: the Link whose "not found" line was said
    std::uint64_t magic_said_ms_ = 0;                  // owner5c U1: the last write line (rate limit)
    std::uint32_t magic_unsaid_ = 0;                   // owner5c U1: writes not yet said
    CoopMagicRecord::RecordWatch magic_watch_;         // fix-owner5c-u1-r2: our Link's own record's changes
    std::uint64_t magic_watched_ = 0;                  // fix-owner5c-u1-r2: the Link magic_watch_ reads
    std::uint64_t equip_view_link_ = 0;   // row 522 C2: the Link and eu of the last readable equip view
    std::uint64_t equip_view_eu_ = 0;
    HealGuard id_guard_;                  // row 522: as heal_guard_, for M+0x480
    HealSession id_session_;              // row 522: gone +0x18 ids of other players' actors, for the whole session
    std::uint32_t id_seen_ = 0;           // row 522: the M+0x480 value last said
    bool id_seen_valid_ = false;
    std::uint64_t id_said_ms_ = 0;        // row 522: the last 'player id slot' line (rate limit)
    std::uint32_t id_unsaid_ = 0;
    std::uint32_t id_left_said_ = 0xffffffffu;   // row 522: the last "none of these: left" value said
    std::uint32_t id_kept_said_ = 0;      // fix-discord-u12: the last M+0x480 value whose "not put back: why" was said
    std::uint64_t wear_read_ms_ = 0;      // row 522 4e: the last read of our Link's armor links
    std::string wear_said_;               // row 522 4e: links|EquipArmor|EquipBoot last said
    HealSession heal_session_;            // row 504 round 2: gone copy ids + copy seen, for the whole co-op session
    std::atomic<bool> heal_coop_{false};  // row 504 round 2: connected to a co-op session (SetCoopSession)
    std::uint32_t heal_seen_ = 0;         // row 504: the M+0x468 value last said
    bool heal_seen_valid_ = false;
    std::uint64_t heal_said_ms_ = 0;      // row 504: the last line (rate limit)
    std::uint32_t heal_unsaid_ = 0;       // row 504: changes / write-backs not yet said
    std::uint64_t equip_slot_seen_ = ~0ull;      // row 499: the last M+0x470 logged ('equip slot:' line per change)
    std::atomic<int> equip_slot_ours_{-1};       // EquipSlotOurs()
    std::atomic<bool> perceived_{false};  // SetPerceived
    std::uint64_t frames_at_status_ = 0;
    std::uint64_t status_ms_ = 0;
    std::string scene_;               // input_.scene as last seen
    std::uint64_t scene_since_ms_ = 0;
};

// The present thread's side: what to show this frame.
// A player's PLAYER_EQUIP as the puppet's pieces, in kGearKinds order.
Gear GearOf(const coop::protocol::Equipment& equipment);

struct Remote {
    std::uint8_t number = 0;
    std::optional<std::string> scene;
    Vec3 position{};
    std::optional<Vec3> velocity;  // presence's, metres a second
    Vec3 slide{};                  // as Target::slide
    Vec3 slide_velocity{};
    std::optional<Quat> rotation;
    float fade = 1.0f;
    std::uint8_t status = 0;  // PLAYER_STATUS flags
    bool adult = false;
    // Presence says child. Age not known: false (and adult false: a lift waits for a known age).
    bool young = false;
    std::optional<Anim> anim;
    std::uint32_t anim_serial = 0;
    std::optional<coop::protocol::AsVars> as_vars;  // as Target::as_vars
    Gear gear;  // as Target::gear
    std::optional<std::uint8_t> drawn;               // as Target::drawn
    std::optional<std::uint8_t> lit;                 // as Target::lit
    std::optional<std::uint32_t> look;               // as Target::look
    std::optional<std::int32_t> item;                // as Target::item
    CoopRogueAura::Kinds aura = 0;                   // as Target::aura
    // PLAYER_EQUIP's colour; unset: the player chose none, and Plan gives the
    // player's slot colour (coop::protocol::slot_color).
    std::optional<std::uint32_t> color;
    // 0.11.9: the tunic copy given to this player (SetTunicCopies: "Red".."Black", "" the plain puppet), repainted
    // live in their exact colour; none: the copy nearest their colour, as before.
    std::optional<std::string> tunic_copy;
    CoopPuppetSound::Wanted ocarina;                 // as Target::ocarina
    std::vector<CoopLinkSound::Sound> sounds;        // received since the last TakeSounds (Publish); Collect: none
    std::vector<CoopPuppetSound::LongEvent> ocarina_sounds;  // OCARINA_SOUND, the same way
    // The item copy painted in the player's gear colours
    // (CoopLookShare::CopyOf): their puppet wears it.
    std::optional<std::size_t> look_copy;
    // The character they picked in the Character Select mod
    // (CoopLookShare::CharacterOf): 0 is Link.
    std::uint16_t character = 0;
    // ... and their Customize options there (CoopLookShare::CustomOf): 0 is none set.
    std::uint32_t custom = 0;
    // design-custom-models-0145: the custom model they wear (MOD_DATA coop/skin, CoopSkins::Decode); none: Link.
    std::optional<CoopSkins::Value> skin;
    // Issue 86: their DBNO state is not up (SetDownedPlayers; Publish fills it). Their crawl is then DBNO's, shown;
    // otherwise a crawl is a crawlspace and their copy is hidden (coop::host::visibility).
    bool downed = false;
    // fix-native-player-far-fallback-0144: how old their newest place sample is (server now - its time); unset: none.
    std::optional<std::uint64_t> sample_age_ms;
};

struct PlannerSettings {
    // The actor pack; "" picks CoopPuppet_Child or CoopPuppet_Adult by the
    // player's age (LICHII_COOP_PUPPET_ACTOR overrides it).
    std::string actor;
    bool debug_anim = false;      // LICHII_COOP_DEBUG_ANIM
    bool as_vars_probe = false;   // LICHII_COOP_AS_VARS_PROBE (row 307, reads only)
    bool debug_voice = false;     // LICHII_COOP_DEBUG_VOICE (row 319, reads only)
    // Each player's tunic in their colour (docs/puppet.md, "Colour"): the
    // puppet pack's CoopPuppet_<Age>_<Colour>. LICHII_COOP_TUNICS=0: off.
    bool tunics = true;
    // The pack has the green puppets (CoopPuppetConfig): the plain puppet's
    // model is your own Link's (the kit's colour-agree copy, whatever colour
    // you wear), so it would wear your tunic; a green player, and any puppet
    // whose colour is off or failed, gets CoopPuppet_<Age>_Green instead.
    bool green_puppet = false;
    // LICHII_COOP_NATIVE_PLAYER (on unless 0/off from 0.13.2, row 438; coop_native_player.h; this struct's own
    // default stays false for the planner tests, the kit's From() sets it): the other
    // player is the game's own Player_<Age>, made and then left alone.
    bool native_player = false;
    // design-native-copies-default-0144 P1: LICHII_COOP_NATIVE_BODY (on unless 0/off; coop_puppet_config.cpp reads it):
    // a player in plain move (Planner::PlainMove) is shown by their real Player also while their poses come. Off: the
    // row-431 rule (their look donor whenever their poses come). A kill switch for one release (P5 removes it).
    bool native_body = true;
    // design-boss-target-all-0151 T1: LICHII_COOP_FIGHT_KEEP (on unless 0/off): FightKeep. Off: today's park, for
    // comparison only.
    bool fight_keep = true;
    // design-native-copies-uses-0144 U1: LICHII_COOP_LIVE_USES (on unless 0/off; CoopNativeInput::LiveUsesSwitch): a
    // use their own game confirmed (roll, guard, sword with its harmless twin) is played by their real Player itself
    // (Planner::LiveUse). Off: every use is their look donor's, as before. Removed in U5.
    bool live_uses = true;
    bool debug = false;           // LICHII_COOP_TEST_PUPPET: one more, beside you,
                                  // wearing your own gear
    std::uint64_t debug_delay_ms = 3000;  // after the scene is known
    Vec3 debug_offset{2.0f, 0.0f, 0.0f};  // from you, in game units (about metres)
    // Gear colours on the puppets (docs/puppet.md, "Gear colours on the
    // puppets"): the items the pack has copies of, and how many copies
    // (PackLookItems). None: every puppet wears the game's items.
    std::vector<std::string> look_items;
    std::size_t look_copies = 0;
    std::size_t look_neutral = 0;   // (row 198: LookItems::neutral; 0 none)
    // Wearer copies (coop_puppet.json "blade_items", look_items.is_wearer_item):
    // the items the pack has one copy of per player number (every player item
    // with the game's weapon component: swords, hammer, Deku Stick, bottles,
    // fishing rod), and how many numbers. That component writes the model's
    // shader values from the wearer every frame (a sword's blade), into the
    // model resource every actor of one name shares, so a puppet in the
    // game's own sword showed its blade only while our own sword was out. A
    // puppet with no ready Look copy wears `<item>_Blade<its number>`
    // (DressInBlades): a resource of its own, on every runtime, for every
    // player number. LICHII_COOP_BLADE_COPIES=0: none.
    std::vector<std::string> blade_items;
    std::size_t blade_copies = 0;
    // Row 320 (coop_puppet.json look_items/blade_items "twins"): the items whose copies have a twin in the item's
    // own model project (`<copy>_A`, tools/puppet_pack/look_items.py twin_name), so the game's clips move them (the
    // child's Hylian Shield on the back). A puppet wears the twin; the Director falls back to the copy (TwinCheck).
    std::vector<std::string> look_twins;
    std::vector<std::string> blade_twins;
    // Scenes with stealth guards (coop_puppet.json "quiet_scenes",
    // tools/puppet_pack/build.py guard_scenes): there each puppet is its
    // quiet copy (QuietActor), which no perception sees, so a guard of this
    // game never takes another player's puppet for our Link (issue 150).
    std::vector<std::string> quiet_scenes;
    // Every scene, not only quiet_scenes: the runtime cannot make the reads of
    // a perceived puppet's missing Player component give 0 (Hookshot's null
    // page cannot be armed, hookshot/src/coop_null_page.h), so no puppet
    // carries the perception's Physics.
    bool quiet_everywhere = false;
    // Reads through a puppet's missing components give 0 (the emulator, or
    // Hookshot's null page armable): Director::SetNullReadsZero.
    bool null_reads_zero = true;
    // The puppets the pack has for the characters of the Character Select mod
    // (PackCharacterActors, sorted): a player who picked one is shown as
    // CharacterActor(their age, the pack's file of their character) when it is
    // among them.
    std::vector<std::string> character_actors;
    // The pack's map of the mod's stored character numbers to its model files
    // (PackCharacterNumbers): a number it does not list shows the colour puppet.
    std::map<std::uint16_t, std::uint16_t> character_files;
    // G4: the characters' real Players the pack made (CoopNativePlayer::PackNativeCharacters, sorted): with the
    // real Player on, a player who picked one is shown as NativeCharacterFor(their age, its file).
    std::vector<std::string> native_characters;
    // The sound list each puppet's ActorInfo row names (PackSoundLists): said when the puppet is made.
    std::map<std::string, std::string, std::less<>> sound_lists;
    // That mod's colour routine for a puppet (PackCharacterColours): main's offset (0: none) and the
    // 16 bytes it begins with.
    std::uint64_t character_apply = 0;
    std::array<std::uint8_t, 16> character_apply_head{};
    // The pack was built with perception (PackPerception): its plain (not quiet) puppets are seen by enemies.
    bool perceived = false;
    // The pack's actors with a body (CoopPuppetBody::PackBodyActors): native puppets phase 1.
    std::vector<std::string> body_actors;
    // The pack's no-lift twins (PackNoLiftActors, sorted): Director::SetNoLiftActors.
    std::vector<std::string> no_lift_actors;
    // The pack's carry twins (PackCarryActors, sorted): the Planner's carried pose, Director::SetCarryActors.
    std::vector<std::string> carry_actors;
    // design-custom-models-0145: the custom models this pack has (CoopSkins::PackSkins of each coop_puppet.json); a
    // player who wears one with the same hash is shown in it, before a character or a colour. Empty: none installed,
    // or LICHII_COOP_SKINS=0 (off).
    std::vector<CoopSkins::PackSkin> skins;
    // Phase 3: their real Player copies the pack lists (CoopNativePlayer::PackNativeSkins, sorted), and how many distinct
    // models are shown at once (N2, LICHII_COOP_SKINS_MAX).
    std::vector<std::string> native_skins;
    std::size_t skins_cap = CoopSkins::kShownCap;
    // design-model-folder-weapons-0152 phase 3: the pieces the model WE wear changed for this whole game, each with the
    // game's own under a kept name (PackSkin::game_gear). Also with Show others' custom models off. Empty: none worn.
    std::vector<std::pair<std::string, std::string>> game_gear{};
};

// Character Select (github.com/snaildev99/OoT-Character-Select): a player there
// is one of over a hundred characters, each a player model file of that mod,
// Model/Player_<Age>_C<file>.Player_<Age>.bfres. The player's pick (the mod's
// saved Int, sent as is: the mod's own id of the character) is not the file:
// the mod's characters.json maps each number to its file, and tools/puppet_pack
// writes that map into coop_puppet.json ("characters": {"numbers": {file:
// number}}). The pack makes a puppet per file (CoopPuppet_<Age>_C<file>: the
// plain puppet with that model project, as a tunic colour's), which the game
// loads from the mod's own file. The numbers are mapped with the VIEWER's pack,
// so another version of the mod that numbers a character the same shows it,
// and one it does not know shows the colour puppet.
// "CoopPuppet_Adult_C007" for (true, 7); "" past C999.
std::string CharacterActor(bool adult, std::uint16_t file);
// The pack's stored number -> file map ("characters": {"numbers": {...}}): empty for a pack without characters.
std::map<std::uint16_t, std::uint16_t> PackCharacterNumbers(std::string_view manifest);
// `actor` is a character's puppet (its quiet copy too).
bool IsCharacterActor(std::string_view actor);
// The character puppets a pack's coop_puppet.json lists, sorted.
std::vector<std::string> PackCharacterActors(std::string_view manifest);
// The sound list each puppet's ActorInfo row names, as a pack made with the Character Select mod's voices lists them
// ("sound_lists": {"<puppet>": "<list>", ...}, tools/puppet_pack character_voices): a puppet with a voice names its
// character's Player_<Age>_V<NN>, any other CoopPuppet_<Age>. Empty for a pack without them (every puppet names the
// player's list, Player_<Age>, which that mod's hook gives the viewer's own pick).
std::map<std::string, std::string, std::less<>> PackSoundLists(std::string_view manifest);
// The mod's colour routine as a pack's coop_puppet.json names it ("colours": {"offset": n, "head": "32 hex
// digits"}): main's offset and its first 16 bytes; nothing when the manifest has none or it does not read.
std::optional<std::pair<std::uint64_t, std::array<std::uint8_t, 16>>> PackCharacterColours(std::string_view manifest);

// The puppet pack's item copies (coop_puppet.json "look_items",
// tools/puppet_pack/look_items.py): the items and the copy count (two per
// slot). Nothing for a pack without them.
struct LookItems {
    std::vector<std::string> actors;
    std::size_t copies = 0;
    // Row 198: the neutral copy's number ("neutral": the game's colours, marked, never painted), worn by a puppet with
    // no slot of its own; 0 for a pack made before it.
    std::size_t neutral = 0;
    // Row 320: the items whose copies have twins ("twins"; none for a pack made before them).
    std::vector<std::string> twins;
};
// `key`: "look_items", or "blade_items" (the same shape, "copies" per player number).
LookItems PackLookItems(std::string_view manifest, std::string_view key = "look_items");

// The pack's "quiet_scenes" (a list of scene names; none for a pack made
// before them, or without perception).
std::vector<std::string> PackQuietScenes(std::string_view manifest);
// The pack was built with perception (coop_puppet.json "perception": true):
// its puppets are seen by enemies and each has a quiet copy.
bool PackPerception(std::string_view manifest);
// Row 177: a puppet actor enemies see (a pack with perception): a CoopPuppet_ actor that is not a quiet copy.
bool SeenPuppetActor(std::string_view actor, bool perceived);
// A puppet's quiet copy: CoopPuppet_Child -> CoopPuppet_ChildQuiet,
// CoopPuppet_Adult_Red -> CoopPuppet_AdultQuiet_Red; any other name as it is.
std::string QuietActor(std::string_view actor);
// A lifting young copy's no-lift twin (build.py nolift_name, liftable=None): "_NoLift" before a trailing "_Pvp",
// else at the end: CoopPuppet_Child_Red -> CoopPuppet_Child_Red_NoLift, CoopPuppet_Child_Pvp ->
// CoopPuppet_Child_NoLift_Pvp. A twin's name as it is.
std::string NoLiftActor(std::string_view actor);
bool IsNoLiftActor(std::string_view actor);
// The no-lift twins a manifest names (build.py "actors" entries), sorted.
std::vector<std::string> PackNoLiftActors(std::string_view manifest);
// Row 7: a lifting young copy's carry twin (build.py carry_name, Ruto's carried pose): "_Carry" before a trailing
// "_Pvp", else at the end: CoopPuppet_Child_Red -> CoopPuppet_Child_Red_Carry, CoopPuppet_Child_Pvp ->
// CoopPuppet_Child_Carry_Pvp. A twin's name as it is.
std::string CarryActor(std::string_view actor);
bool IsCarryActor(std::string_view actor);
// fix-players-invisible-until-load-0144: the body shown for `actor` while the game drops its create in this scene
// (`dropped`: Director::DroppedHere). One step at a time, each only while the name it reaches is on `dropped` too:
// a carry or no-lift twin -> the copy itself; a real Player (CoopNative_*) -> `donor` (its look donor's copy; the
// plain puppet when none); a colour, character or green copy -> the plain CoopPuppet_<Age> (quiet kept, _Pvp kept);
// the plain one -> the game's own stand-in when `standin_ok`. A name not on `dropped` comes back as it is.
std::string DropFallback(const std::string& actor, const std::string& donor, bool adult,
                         const std::vector<std::string>& dropped, bool standin_ok);
// The carry twins a manifest names (build.py "actors" entries), sorted.
std::vector<std::string> PackCarryActors(std::string_view manifest);

// A copy of an item: "Weapon_Shield_Hylian", 2 -> "..._Look2".
std::string LookItemName(std::string_view item, std::size_t copy);
// Every piece of `gear` the pack has a copy of becomes that copy.
void DressInLook(Gear& gear, std::size_t copy, const std::vector<std::string>& items);
// A blade copy: "Weapon_Sword_Kokiri", 5 -> "Weapon_Sword_Kokiri_Blade5".
std::string BladeItemName(std::string_view item, std::size_t number);
// Every piece of `gear` that is still one of `items` (a Look copy is left
// as it is) becomes player `number`'s blade copy, if the pack has that many.
void DressInBlades(Gear& gear, std::size_t number, const std::vector<std::string>& items, std::size_t copies);
// Row 320: a copy's twin, "Weapon_Shield_Hylian_Look1" -> "Weapon_Shield_Hylian_Look1_A".
inline constexpr std::string_view kTwinSuffix = "_A";
std::string TwinName(std::string_view copy);
// A twin's copy ("..._Look1_A" -> "..._Look1"); any other name: nothing.
std::optional<std::string> TwinOf(std::string_view name);
// fix-puppet-gear-unmakeable-0152. Whether the game's ActorInfo has `name`, from the record its last create of that
// name left (addr::kActorParamMgr); nothing when the game never asked for it or the table does not read.
std::optional<bool> GameKnowsActor(Guest& guest, std::uint64_t main_base, std::string_view name);
// The piece worn at gear index `i` in place of `name` when the game cannot make it: a pack copy's own item
// (`_Look1_A` -> `_Look1` -> the item), else (another mod's item) the game's plain sword, shield or adult tunic; ""
// when there is none (the other kinds; the child's plain clothes are no worn piece) or `name` is that piece itself.
std::string GearStandIn(std::size_t i, std::string_view name, bool adult);
// Every piece of `gear` that is a Look copy of one of `look` or a blade copy of one of `blade` becomes its twin.
void DressInTwins(Gear& gear, const std::vector<std::string>& look, const std::vector<std::string>& blade);

// A puppet pack's coop_puppet.json lists both green puppets
// (CoopPuppet_Child_Green, CoopPuppet_Adult_Green): only then may
// PlannerSettings::green_puppet ask for them. An older pack has neither, and a
// green player would wait for an actor ActorInfo does not know.
bool PackHasGreenPuppets(std::string_view manifest);

// A puppet pack's coop_puppet.json lists at least one tunic puppet
// (CoopPuppet_Child_<Colour> or CoopPuppet_Adult_<Colour>). A pack made
// before the tunics (or with --tunics none) lists only the plain ones; the
// game refuses an actor its ActorInfo does not have, so with such a pack every
// puppet must be the plain one (Hookshot proof 3: no puppet at all).
bool PackHasTunicPuppets(std::string_view manifest);

class Planner {
public:
    explicit Planner(PlannerSettings settings = {}) : settings_(std::move(settings)) {}
    // `local_event`: our own cutscene runs (it hides every puppet;
    // coop::host::local_event_hides). Each remote's case is
    // coop::host::visibility, with its animation (riding shows it, issue 199).
    Input Plan(std::uint64_t main_base, const std::optional<std::string>& scene,
               const std::optional<Vec3>& position, bool local_event,
               const std::vector<Remote>& remotes, std::uint64_t now_ms,
               const Gear& own_gear = {},
               std::optional<std::uint8_t> own_drawn = {},
               std::optional<std::uint32_t> own_color = {});
    // The actor for a player of that age and colour: CoopPuppet_<Age>, or
    // CoopPuppet_<Age>_<Colour> (CoopColors::TunicOf) while tunics are on.
    // `tunic`: the tunic copy given to the player (Remote::tunic_copy); none: the one nearest `color`.
    // `native` false: never the real Player (the test puppet; a player the real Player cannot show).
    // `pvp`: PvP on for that player: a character's real Player only when its _Pvp twin is listed and works (G4 + rc17).
    // `skin`: the custom model they wear (Remote::skin): this pack's skin of the same hash first (design-custom-models-
    // 0145: skin > character > colour > Link; never the real Player, which has Link's model).
    std::string ActorFor(bool adult, std::optional<std::uint32_t> color = {}, std::uint16_t character = 0,
                         const std::optional<std::string>& tunic = std::nullopt, bool native = true,
                         bool pvp = false, const std::optional<CoopSkins::Value>& skin = std::nullopt) const;
    // Row 11: whether player `r`'s copy may be the real Player_<Age> (with the switch on): NativeAllowed() says
    // so for that number, and the real Player shows them as they are: Link (no character of their own: another
    // mesh), standing in the world (shown, not riding), not in PvP on real bodies, not held by our Link, and their
    // look not refused (NativeLookRefused: the real Player wears their colours, tunic and look copies by its
    // donor's textures, Target::donor). Every other case is the plain puppet, as in 0.12.0.
    static bool NativeShows(const Remote& r, Show show, const char* why);
    // Row 312 (lift-child-312): whether player `r` (any known age: owner 2026-12-14) is near enough to our Link
    // (`ours`) to be lifted, so their look donor (the puppet with the Lift prompt) shows instead of the real Player, which the game never
    // lifts. `lifting`: lifting is on (a connected session) and the pack lifts. In within kLiftNearM (flat) and
    // kLiftNearUpM up or down, out past kLiftLeaveM (`was`: the last answer), so the copy does not flip at the edge.
    // An age not known yet is never near (coop_lift_player.h: such a copy is never asked).
    static bool LiftNear(bool was, bool lifting, const Remote& r, const std::optional<Vec3>& ours);
    static constexpr float kLiftNearM = 2.0f;    // the game's Lift prompt needs Link about 1 m away, facing
    static constexpr float kLiftLeaveM = 2.6f;
    static constexpr float kLiftNearUpM = 1.5f;
    // rc4 tour: whether player `r` keeps its real Player at all (NativeShows without the show: a hold, our
    // cutscene or a ride only parks it, their donor stands in; no delete and create for a short event).
    static bool NativeKept(const Remote& r);
    // Row 11 looks: what the real Player's look of `r` is made from (age, colour, tunic and look copy, gear); a
    // refused look is tried again once this changes.
    static std::uint64_t LookKey(const Remote& r);
    // Row 11 animations: whether the real Player shows what player `r` does by itself. It is given only their move
    // stick (docs/native-player.md "What a copy is given": no button), so only standing and moving: their AS
    // command is one the game's Player plays by itself from the stick and the ground it stands on
    // (kNativeMoveCommands). rc17 (native-pvp-0130, owner: the native Link is the headline, walking too): the list
    // was "Wait", "Walk", "Run" (df80c980e, from coop/host/scene.hpp's note of 11-09), but the Player's AS has no
    // "Walk" or "Run" command, so every walking player was handed to their look donor (row 376). The commands are
    // read from the AS's command table (romfs AS/Player_Child and Player_Adult.root.asb: 471 commands, table at
    // header word 4 = 0x80, 0x30 bytes each, the first word the name's offset in the string pool); walking, running
    // and the dash are one blended command "Move" (seen on slot 0 in a game: reports/crawl-44-5.md, "the game played
    // 'Move'"). MoveStart / MoveEd / MoveDash are node names in its pool, not commands. Any other command (a sword swing, a roll, an item, the Ocarina, Z-targeting, the shield,
    // a crawl, an emote, an idle animation, carrying, swimming, climbing...) is shown by their puppet: the player is
    // handed to it at once and back once they have been moving for kNativeBackMs (Plan; no flicker, Director's
    // swap keeps the copy drawn). No animation known yet: moves.
    static bool NativeMoves(const Remote& r);
    // design-native-copies-default-0144 P1: PLAIN MOVE, the one test that picks the body shown for a player whose poses
    // come: their real Player (driven by their move stick at our frame rate) while they only stand and move
    // (NativeMoves) with nothing in hand (PLAYER_EQUIP drawn bits 0; unset = an older sender: nothing drawn) or, P3, only
    // pieces their real Player already holds in its hand too (NativeInHand, NativeGear::DrawnPlain), not
    // downed (DBNO), and their newest sample is fresh (sample_age_ms <= CoopNativeKeep::kFreshMs; unset = not known:
    // fresh). Anything else is an action: their look donor shows their pose. Holders, the lift ring and our carrier
    // keep their own rules (Plan).
    static bool PlainMove(const Remote& r);
    // Whether AS command `name` is one of the Player's own stand-and-move commands (kNativeMoveCommands; "" = none
    // playing counts as one). NativeMoves for the sender's command; Director::NativeSettle for the real Player's own.
    static bool IsNativeMoveCommand(std::string_view name);
    // The real Player's own stand-and-move commands (NativeMoves): its AS command table's standing ("Wait" and the
    // ground's WaitAgainst / WaitUnbalanced / WaitUnsteady; the idle animations "Wait_..." stay the puppet's), moving
    // ("Move": walk, run and dash in one blend; "Turn", "Brake", "MoveIceEd" on ice), and "Walk" / "Run", the
    // emulator-era names of coop/host/scene.hpp (no such command in the Hookshot game's AS; harmless).
    static constexpr std::string_view kNativeMoveCommands[] = {
        "Wait", "WaitAgainst", "WaitUnbalanced", "WaitUnsteady", "Move", "Turn", "Brake", "MoveIceEd", "Walk", "Run"};
    static constexpr std::uint64_t kNativeBackMs = 500;
    // design-native-copies-uses-0144 U1 (LiveUse): LIVE = PLAIN MOVE or a confirmed use. Their sampled command enters a
    // family whose press CoopNativeInput::ConfirmGate confirmed (kConfirmMs); their real Player's own command must
    // enter the same family within kLiveUseMatchMs of it, else that use is their donor's until they move plainly
    // again; kLiveUseMisses such misses of one family in kLiveUseMissWindowMs turn it off until the scene changes.
    static constexpr std::uint64_t kLiveUseMatchMs = 200;
    static constexpr std::size_t kLiveUseMisses = 3;
    static constexpr std::uint64_t kLiveUseMissWindowMs = 10000;
    void SetTunics(bool on) { settings_.tunics = on; }
    void SetGreenPuppet(bool on) { settings_.green_puppet = on; }
    // Tunic actors that do not work here (Director::FailedTunics): the plain
    // puppet for them.
    void SetFailedTunics(std::vector<std::string> names) { failed_tunics_ = std::move(names); }
    // Lifting actors whose creates the game drops (Director::FailedLifts): their no-lift twin (NoLiftActor).
    void SetFailedLifts(std::vector<std::string> names) { failed_lifts_ = std::move(names); }
    // fix-players-invisible-until-load-0144 (Director::DroppedHere, StandInAllowed): DropFallback's list.
    void SetDroppedHere(std::vector<std::string> names, bool standin_ok) {
        dropped_here_ = std::move(names);
        standin_ok_ = standin_ok;
    }
    // Row 7: the carry twins do not work here (Director::CarryOff): the plain copies.
    void SetCarryOff(bool off) { carry_off_ = off; }
    // design-no-pack-visible-players-0143 (Director::StandInAges): bit 0 child, bit 1 adult: ActorFor names the game's
    // PouchPlayer_<Age> for that age before every other rung.
    void SetStandInAges(std::uint8_t ages) { standin_ages_ = ages; }
    // fix-native-adopt-freeze-cause-0144: Director::NativeHolders, and how many local co-op seat Links (Player_<Age>,
    // CoopLocalGame::AddTargets) come beside this plan: they come first and are real, so the remote players share
    // kMaxNativeBodies minus them.
    void SetNativeHeld(std::uint32_t holders, std::size_t seat_links) {
        native_held_ = holders;
        seat_links_ = seat_links;
    }
    // The log lines the last Plan made (a player shown by its copy for the cap, or given its real Player again).
    std::vector<std::string> TakeNotes() { return std::exchange(notes_, {}); }
    const PlannerSettings& settings() const { return settings_; }

private:
    PlannerSettings settings_;
    std::vector<std::string> failed_tunics_;
    std::vector<std::string> failed_lifts_;
    std::vector<std::string> dropped_here_;  // SetDroppedHere
    CoopSkins::CopySlots sword_slots_;   // design-model-folder-weapons-0152: who holds which copy of a model's swords
    std::uint32_t sword_told_ = 0;       // bit n: P<n> said to wear the game's sword (no copy left)
    bool standin_ok_ = true;
    bool carry_off_ = false;
    std::uint8_t standin_ages_ = 0;
    std::string scene_;
    std::uint64_t scene_since_ms_ = 0;
    std::optional<Vec3> debug_spot_;
    std::uint32_t remote_bits_ = 0;  // design-nayru-puppet: bit n = player n was in the remotes (ForgetPlayer on leave)
    // Row 11 animations: per player, whether its real Player may show its moves now (NativeMoves, held), and since
    // when that was last seen different (0: never).
    struct MovesHold {
        bool native = false;
        bool seen = false;
        std::uint64_t moving_since_ms = 0;
        bool lift_near = false;  // row 312: LiftNear's last answer (its hysteresis)
        // design-native-copies-default-0144 P1: the 5 s 'native body' line (Plan): frames planned under the plain-move
        // test, frames shown live, swaps between the two bodies, plain moves dropped only for a late sample.
        std::uint64_t body_since_ms = 0;
        std::uint32_t body_frames = 0;
        std::uint32_t body_live = 0;
        std::uint32_t body_swaps = 0;
        std::uint32_t body_drops = 0;
        bool body_was_live = false;
        bool body_known = false;
        // design-native-copies-uses-0144 U1 (LiveUse): the use (CoopNativeInput::Use) their command is in, its command,
        // since when, when its press was confirmed, whether their real Player's own command matched it, and whether
        // it fell to their donor (until plain move); the families off after kMissesOff mismatches in kMissWindowMs
        // (until the scene changes), and the 5 s 'live use:' line's counts.
        std::uint8_t use = 0;
        std::string use_cmd;
        std::uint64_t use_since_ms = 0;
        std::uint64_t use_given_ms = 0;
        bool use_matched = false;
        bool use_fallback = false;
        std::uint16_t uses_off = 0;  // (bit per CoopNativeInput::Use: U3 uses bits 7-8)
        std::string use_scene;
        std::array<std::vector<std::uint64_t>, kLiveUseFamilies> use_misses{};
        std::array<std::uint32_t, kLiveUseFamilies> use_given{};
        std::uint32_t use_feel = 0;  // U4: copy feel requests refused while an armed use of theirs was live
        std::uint32_t use_dropped = 0;
        std::uint32_t use_matches = 0;
        std::uint32_t use_fallbacks = 0;
        std::uint64_t use_line_ms = 0;
        std::vector<std::string> took_said;
    };
    std::map<std::uint8_t, MovesHold> moves_hold_;
    // U1: whether player r's real Player plays their use live now (see kLiveUseMatchMs). `eligible`: the body test
    // applies to them (P1), `can_start`: their real Player is the body shown (a use never starts on their donor).
    bool LiveUse(const Remote& r, MovesHold& h, bool eligible, bool can_start, std::uint64_t now_ms);
    // fix-native-adopt-freeze-cause-0144 (CapNatives): SetNativeHeld, the players given a real Player by the last
    // plan, those shown by their copy for the cap, and the log lines (TakeNotes).
    std::uint32_t native_held_ = 0;
    std::size_t seat_links_ = 0;
    std::uint32_t native_given_ = 0;
    std::uint32_t native_capped_ = 0;
    std::vector<std::string> notes_;
    void CapNatives(Input& in);
};

// The process-wide pair the hook and the SVC handler share.
// Configure once, before the game starts (CoopSvc does it).
void Configure(PlannerSettings settings, bool verbose, Director::Log log);
Director& TheDirector();
// design-no-pack-visible-players-0143: the players' Director's stand-in state for the chat's notice (any thread; never
// configures the puppets: before Configure, {off}: names only, as before).
Director::StandInNoticeState StandInNotice();

// Native puppets phase 3 (coop_lift_player.h): lifting another player. All of it does nothing until
// WatchGamePlaces(true) (the lift switch on and connected: coop_lift_player_game.cpp Frame).
// - WatchGamePlaces: the director keeps, for each copy it draws, where it drew it last and where the game had it
//   when the director came back to it (read before its write).
// - SetGameHolds: the copy of player `number` is left to the game (our Link lifted it): the director neither
//   places, turns nor moves it with the setter while set, and keeps reading where the game has it. 0: none.
// - GamePlaces: what WatchGamePlaces kept, for the copies drawn in the last 250 ms. Any thread.
struct GamePlace {
    std::uint8_t number = 0;
    Vec3 drawn{};
    std::optional<Vec3> game;
    bool left = false;  // row 312 round 6: the director left it to the game (LiftYield or the hold) on that frame
    std::optional<bool> held;  // round 7: our Link's Lifter holds it (its actor id); nothing: not read
    std::optional<Vec3> facing;  // lift-view-0131: where the game has it face (flat); nothing: not read
};
void WatchGamePlaces(bool on);
void SetGameHolds(std::uint8_t number);
// Row 430 (owner rc0130: "name tags also don't really match"): a name tag was placed from its player's network place,
// never from where the copy is drawn here. A copy the director leaves to the game (carried in our Link's or another
// copy's hands, let go, thrown) is drawn somewhere else, so the tag floated beside the pair, at a different spot on
// each screen. ShownPlace: where the main director's drawn copy of `player` (its plain copy or its drawn look donor)
// was on its last frame: the place it wrote, or, left to the game, the place the game had it. Nothing when that copy
// was not drawn in the last kShownFreshMs (hidden, another scene, no copies): the tag keeps the network place. Any
// thread; co-op idle: always nothing.
struct ShownAt {
    Vec3 place{};
    std::uint64_t at_ms = 0;  // steady ms; 0 never
};
inline constexpr std::uint64_t kShownFreshMs = 250;  // (as GamePlaces)
inline std::optional<Vec3> FreshShown(const ShownAt& shown, std::uint64_t now_ms) {
    if (shown.at_ms == 0 || now_ms < shown.at_ms || now_ms - shown.at_ms > kShownFreshMs) return std::nullopt;
    return shown.place;
}
std::optional<Vec3> ShownPlace(std::uint8_t player);
// design-navi-target phase 2: where player `player`'s body is DRAWN here, for a Navi locked on them (coop_navi_state.h
// WithTarget, Place): their `_Pvp` body drawn at their place (Director::LivePvpAimActor: the real Player's shown twin,
// a drawn donor or the plain _Pvp puppet, the body a lock-on picks) as the main director read it on its last frame,
// else ShownPlace. Nothing when neither is fresh (kShownFreshMs). Any thread; co-op idle: always nothing.
std::optional<Vec3> ShownBodyPlace(std::uint8_t player);
// Row 312 round 4: whether our Link plays its own lift now (CoopLiftPlayer::OurLinkLifts of its main animation),
// set each frame by the lift glue; the director leaves a copy the game raises in our Link's hands to the game from
// the first frame (Slot::lift_yield), before the Lifter asks. Not said for kOurLiftStaleMs: no lift. Any thread.
void SetOurLinkLifts(bool lifts);
// Row 312 round 5: our Link's own lift as the game runs it (its action verbs: CoopLiftPlayer::OurLift), as the
// director read it on its last frame; nothing when not read or older than kOurLiftStaleMs (no director frame: the
// glue falls back to the animation gate). Any thread.
std::optional<CoopLiftPlayer::OurLift> OurLinkLift();
// Row 419: our Link's own main action verb as the director last read it (Fall 33 in the air, ...); nothing: not read
// or stale (as OurLinkLift). Any thread.
std::optional<std::int32_t> OurLinkMainVerb();
// lift-throw-0131: our Link's main action verb is the throw (CoopLiftPlayer::verb::kThrow), as the director read it on
// its last frame (not read or stale: no). Any thread.
bool OurLinkThrows();
// Row 507 B: OurLinkLift and OurLinkThrows of the SAME director read (lift unset: not read or stale; throws false then).
struct OurLinkRead {
    std::optional<CoopLiftPlayer::OurLift> lift;
    bool throws = false;
};
OurLinkRead OurLinkLiftRead();
std::uint8_t GameHolds();
// lift-model-b (third games, CoopLiftPlayer::Watcher): bit n of `lifters` = player n carries another player in our
// scene, bit n of `lifted` = player n is carried there (set each frame by the lift glue; 0, 0: none). The planner keeps
// a carried player on their liftable look donor (their real Player parked, as for our own lift) and a carrying one on
// their real Player, for the whole carry. Any thread.
void SetThirdCarries(std::uint32_t lifters, std::uint32_t lifted);
std::uint32_t ThirdLifters();
// design-carry-free-actions P2: player `player` is carried now, by the lift state (not by the animation its samples
// name: a carried player held free sends what it really plays, and a Like Like's own 'Eaten' is no carry): our Link
// lifts them (GameHolds), another carries them in our scene (SetThirdCarries lifted), or the lift glue shows them as
// carried (CoopPose::AsShown). 0: false. Any thread.
bool PlayerLifted(std::uint8_t player);
// lift-anim-0131 (CoopLiftPlayer::ShownOfLifts .our_carrier): the player carrying our Link, 0 none (set each frame by
// the lift glue). The planner shows them by their look donor for the whole carry, never their real Player: the donor
// takes their bones, the game's own Ruto carry their Link plays. Any thread.
// Row 399: for the whole carry (held, dropped, put down or thrown, until his landing) their copy's body steps aside
// and is never our Link's floor (CoopPuppetBody::FloorOk / Yield floor_ok).
void SetOurCarrier(std::uint8_t number);
// Row 419 (owner: "The character should be natively carried and thrown. No copies, no fake anything."): our Link's
// carry as the lift glue has it each frame. held: our carrier's real Player copy (SetOurCarrier) lifts and holds our
// REAL Link with its own Lifter (Director::ThirdHoldCall, the third_hold steps); thrown: that Lifter throws it by the
// game's own throw (third_hold::kThrow); none: any other end, the game's own drop (release::kLetGo). Any thread.
enum class OurCarry : std::uint8_t { none = 0, held = 1, thrown = 2 };
void SetOurCarry(OurCarry carry);
// carry-fable S3: the velocity of the throw of our Link (the carrier game's measure, LIFT_PLACE), set by the lift
// glue while thrown; given once to our Link's controller when it is off the seat (Director::SeatRideCall). Any thread.
void SetOurThrowVelocity(const std::array<float, 3>& velocity);
// interactions-smooth P5: the carrier game's let-go place of the throw (the mark's place) while thrown; nothing
// otherwise. Read with the throw vector (Throw::note, third_hold::ThrowVectorFrom). Any thread.
void SetOurThrowFrom(const std::optional<std::array<float, 3>>& from);
// carry-fable S2: thrown, our Link is off the seat now (the game's get-off done). Any thread.
bool OurLinkGotOff();
// Row 460 (design-fix-460-461): thrown, our Link's Liftable state as the director reads it in the thrown-fly block:
// 0 unseen (not read yet this throw), 1 on (the game's thrown state 6), 2 over (6 seen, then another). Reset by
// SetOurCarry whenever the carry is not thrown. The values are CoopLiftPlayer::ThrownState's. Any thread.
std::uint8_t OurLinkThrownState();
// carry-fable S2 kill switch (CoopLiftPlayer::seat::SeatOfEnv): the seat our Link rides while carried; nothing (the
// default): the seat ride is OFF, no ride call is made and a player lift is the row-419 hold. First read from
// LICHII_COOP_CARRY_SEAT; SetCarrySeat is for the tests. Any thread.
std::optional<std::int32_t> CarrySeat();
void SetCarrySeat(std::optional<std::int32_t> seat);
// design-form-grab step 2b switch (CoopFormGrab::CopyRideOfEnv): the held player's Link copy rides the holder's form
// on the holder's and third games. Off (the default; NG3 unproven, P0b): no ride call. First read from
// LICHII_COOP_GRAB_COPY_RIDE; SetGrabCopyRide is for the tests. Any thread.
bool GrabCopyRide();
void SetGrabCopyRide(bool on);
// design-form-grab step 2b (coop_form_copies_game.cpp GrabFrame, each frame): the actor whose seat that player's
// Link copy rides now, 0 none (no hold, the switch off, no session). Any thread.
void SetGrabRideHost(std::uint8_t victim, std::uint64_t host);
std::uint64_t GrabRideHost(std::uint8_t victim);
// design-epona-native-seat-0144 P3 (coop_ride.h, LICHII_COOP_HORSE_SEAT): player `player`'s horse copy while they ride
// it (0: on foot, no copy, or the switch off), set by the ride module each frame; their Link copy is seated on it by
// the game's own ride (Director::HorseRideCall). HorseSeated: bit n while player n's copy's cell is bound to their
// horse (mounting, riding or getting off): the ride module keeps that horse copy until it is let go. Any thread.
void SetHorseRideHost(std::uint8_t player, std::uint64_t horse);
// design-epona-p4-fail-0144 P3 (c): bit n while the body planned for player n is their real Player (CoopNative_<Age>,
// its characters, models and _Pvp twins): it has the Player's Rider, so it can be seated. A pack puppet has none: that
// player's horse stays the stand-in. Set by the Director each frame; any thread.
std::uint32_t HorseSeatPlayers();
// The ride call (main+0x2e9d5c0): (rider, cell, mode 1, seat 0, x4 = [main+0x4c7e618]); off: the game's get-off
// main+0x11de7d0(rider, 1, 1) (fix-epona-seat-p3-drop-0144: mode 3 is a ride kind, never a get-off).
Call HorseRideArgs(std::uint64_t main_base, std::uint64_t rider, std::uint64_t cell, bool off, std::uint64_t arg);
// fix-epona-seat-p3-drop-0144: ACTOR's Rider ([[actor+0x270]+0x3a8]) by the game's own "is riding" (main+0x11dc770:
// state [rider+0x38] 1 and the link at rider+0x20 valid, CoopLiftPlayer::seat::RidesAny). One reader for the seat,
// grab and horse rides and the two forms readers. HOST 0: riding_host stays false.
struct RiderNow {
    bool read = false;                 // the Rider read (non-zero)
    std::uint64_t rider = 0;
    std::uint32_t state = 0;           // [rider+0x38] (not read: 0)
    std::uint32_t generation = 0xffffffffu;  // [rider+0x30]
    std::uint64_t ridden = 0;          // [[rider+0x28]+0x40] while riding_any (0: not read)
    bool riding_any = false;
    bool riding_host = false;          // riding_any and ridden == host
};
RiderNow ReadRider(Guest& guest, std::uint64_t actor, std::uint64_t host);
std::uint64_t HorseRideHost(std::uint8_t player);
std::uint32_t HorseSeated();
// Step 2b: a Link copy's cell is bound to ACTOR's seat now (bind .. unbind): that actor's delete waits (A3m 1c's
// held delete, coop_form_copies_game.cpp), never a host deleted under a riding copy. Any thread.
bool GrabCopyRidesHost(std::uint64_t actor);
// Row 419: the carrier copy's Lifter held our real Link when last read (the game's own state; false once it let go).
// Any thread.
bool OurLinkLifterHeld();
// warp-held-softlock: the game's own player lifts our Link is in, as read on every step of the main director, also
// after our lift state ended: `holds` while a copy's Lifter holds our Link (or its hold steps are not done), or our
// Link's Lifter holds a copy. A copy that is gone holds nothing. `steps`: how many steps read it. Any thread.
struct LiftHold {
    bool holds = false;
    std::uint64_t steps = 0;
};
LiftHold LiftHoldRead();
// Row 511 G1 (design-fix-511 E4 (b)): what this game has of player `player` to hold our Link with: a live real Player
// whose Lifter reads (parked is fine), one whose Lifter does not read, or none (only a look donor or nothing). Set by
// the director's frame of that slot; none once it is deleted or the director stops. Any thread.
CoopLiftPlayer::CarrierHere CarrierHere(std::uint8_t player);
// interactions-smooth P3 (CoopLiftPlayer::KnownRefusal): what player `player`'s game is KNOWN to answer to a lift of
// it now (none: not known, or a yes); set each frame by the lift glue, read by the director before it leaves that
// player's copy to our Link's lift (LiftYield). Any thread.
void SetLiftKnownNo(std::uint8_t player, coop::protocol::LiftRefusal why);
coop::protocol::LiftRefusal LiftKnownNo(std::uint8_t player);
// interactions-smooth P3 (design N3): director frames our carrier's real Player waited (not CarrierReady: parked or
// just put back) while it was to take our Link in this carry; 0 when it took it at once. Any thread.
std::uint32_t OurCarrierWaitFrames();
// Row 461 (design-fix-460-461): our Link is in another player's hands now: OurCarry::held and the carrier copy's
// Lifter holds it. False when thrown, freed, set down, not connected. Any thread.
bool OurLinkHeldInHands();
// Row 461: our held Link's own PreAbyss request was answered as taken (the action-verb wrap): counted for this hold.
// The lift glue reads the count (the first-skip log line) and takes it (the count line) once the hold is over.
// Any thread.
void NoteHeldPreAbyssSkipped();
std::uint32_t HeldPreAbyssSkipped();
std::uint32_t TakeHeldPreAbyssSkipped();
std::uint32_t ThirdLifted();
// lift-model-b step 2: `held_by[n]`: the number + 1 of the player carrying player n in our scene while that carry
// is held (not thrown), 0 none (set each frame by the lift glue). Any thread.
void SetThirdHolders(const std::array<std::uint8_t, 32>& held_by);
// Row 449 (owner: "Player two has player one's name tag above their character"): a name tag sits just over its
// player's head (coop::overlay Shown::head), and a carrier holds the carried Link up over that head, so the carrier's
// tag was drawn on the carried Link (the carried player's own game: their carrier's tag on their own Link). The player
// `carrier` holds now in our scene, for its tag: 0 nobody; kTagCarriesUs our real Link (they carry us: SetOurCarrier,
// OurCarry::held); else that player's number (SetThirdHolders: held, not thrown). Any thread.
inline constexpr std::uint8_t kTagCarriesUs = 0xFF;
std::uint8_t CarriedForTag(std::uint8_t carrier);
// Row 449: the head height (world units over the feet) a player's name tag is drawn at: their own, or, while they
// hold another player up, over the carried one's head (`carried_head`); one tag line more (kTagLineRise) when the
// carried one shows a tag of its own there (another player's copy; our own Link has none), so the two do not cover
// each other.
inline constexpr float kTagLineRise = 0.45f;
inline float CarrierTagHead(float own_head, std::uint8_t carried, float carried_head) {
    if (carried == 0) return own_head;
    return own_head + carried_head + (carried == kTagCarriesUs ? 0.0f : kTagLineRise);
}
// Row 414 (CoopLiftPlayer::object_hold): `held[n]`: our actor that player n holds on its own screen (a cucco or Ruto
// copy, a pot or rock it carries; 0 none), set each pose round by the objects' pose paths. Any thread.
void SetObjectHolders(const std::array<std::uint64_t, 32>& held);
// Row 414: by player, the actor its real Player's Lifter holds for it as last read (0 none): the pose paths write
// no place to these (object_hold::Skip). Any thread.
std::array<std::uint64_t, 32> NativelyHeldObjects();
// Row 414 step 2 (bombs): `held[n]`: our bomb copy (the game's own Item_Bomb) in player n's hands (0 none), set each
// spawn director frame; an object of SetObjectHolders comes first. Any thread.
// Row 501 F3a: `in_hands` (by player): a held bomb copy of theirs is live in their hands, the stand-in too.
void SetBombHolders(const std::array<std::uint64_t, 32>& held, const std::array<std::uint64_t, 32>& in_hands);
// Row 414 step 2: player n's real Player is live here and not parked, so its Lifter can hold for it. Any thread.
bool ObjectHoldReady(std::uint8_t player);
// Row 501 F3a: player's real Player is kept shown for their bomb hold (object_hold::BombHolderReal).
bool HoldsBombAsRealPlayer(std::uint8_t player);
std::vector<GamePlace> GamePlaces();
// Native puppets phase 4 (coop_pvp_native.h, docs/native-puppets.md 5.0): bit n set = player n's copy is the
// `_Pvp` actor (CoopPvpNative::PvpActor). Set each frame by coop_pvp_native_game.cpp; 0 (the default, and with
// LICHII_COOP_PVP_NATIVE off) keeps every copy plain. Any thread.
void SetPvpCopies(std::uint32_t mask);
std::uint32_t PvpCopies();
// design-native-copies-default-0144 P3: player n's pieces in hand on their real Player (NativeGear::InHand bits; 0 none
// or no real Player). Set by the Director, read by the Planner (PlainMove).
std::uint8_t NativeInHand(std::uint8_t player);
void SetNativeInHand(std::uint8_t player, std::uint8_t bits);
// Row 11 (coop_native_player_game.cpp): bit n set = player n's copy may be the real Player_<Age> now (the input
// wraps there, no failure this session). Set each present; 0 (the default, the emulator) keeps every copy plain.
// SetNativeFail: told the first time a real Player fails here (the Director's checks). Any thread.
void SetNativeAllowed(std::uint32_t mask);
std::uint32_t NativeAllowed();
// rc17 (native-pvp-0130): the pack has CoopNative_<Age>_Pvp (CoopNativePlayer::PackNativePvpCopies), so a player
// whose copy is a _Pvp one keeps the real Player (its _Pvp twin). False (the default, an older pack): such a player is
// the puppet's _Pvp copy. Set once by CoopPuppetConfig::Configure. Any thread.
void SetNativePvpCopies(bool on);
bool NativePvpCopies();
// Row 707 phase 2: the pack's native copies have their own footstep param (CoopNativePlayer::PackNativeOwnSteps), so
// a shown copy steps by itself and Director::HeardCall starts none of its player's relayed step names on it
// (CoopLinkSound::DropOwnSteps). False (the default, --player-footsteps, an older pack): relayed, as before.
// Set once by CoopPuppetConfig::Configure. Any thread.
void SetNativeOwnSteps(bool on);
bool NativeOwnSteps();
// design-native-copies-uses-0144 U1/U2: the pack's harmless gear twins (manifest "native_gear": <item>_CopyGear names).
// Set once by CoopPuppetConfig::Configure; any thread. NativeGearTwin: whether `item`'s twin is there.
void SetNativeGear(std::vector<std::string> twins);
bool NativeGearTwin(std::string_view item);
// U1: player n's use (CoopNativeInput::Use as a byte; 0 none) their real Player plays live now (Planner), and the
// family of that real Player's own command (Director::LiveOwn; the Planner's match) and whether it wears its
// sword's _CopyGear twin (the sword family needs it). The setters are for the tests too. Any thread.
// U4: SetLiveSwordOk = ArmedHarmless of its worn pieces (every Armed family needs it); SetLiveHammerWorn: a hammer is
// worn (its swings are CutS*, so the sword family then needs the feel guard too). LiveFamilyAllowed: whether player
// n's real Player may play family `use` live by its gear and this game's feel guard (CoopNativeInput::FeelGuardOn).
std::uint8_t LiveUseOf(std::uint8_t player);
void SetLiveOwnUse(std::uint8_t player, std::uint8_t use);
void SetLiveSwordOk(std::uint8_t player, bool ok);
void SetLiveHammerWorn(std::uint8_t player, bool worn);
bool LiveFamilyAllowed(std::uint8_t player, std::uint8_t use);
// fix-discord-u12: the game's player id M+0x480 names our Link (1), another or none (0), not read yet / no Link (-1):
// the main Director's last KeepOurPlayerId frame. Any thread (the quick-switch menu's status line says it).
int PlayerIdOurs();
void SetNativeFail(void (*fail)(std::uint8_t number, const std::string& why));
void NativeFailed(std::uint8_t number, const std::string& why);
// fix-carry-refused-custom-models-0144: a real Player that fails ends only its player's (NativeAllowed masks that bit),
// and only until our next scene load (NativeLookSceneLoaded), up to kNativeStrikes failures of that player a session.
// NativeCharacterFailed: a character's real Player failed (Director::NativeFails; its puppet stands in, the bit stays):
// counted and its words kept the same way. Both return that player's failures this session. Any thread.
inline constexpr std::uint8_t kNativeStrikes = 3;
std::uint8_t NativeCharacterFailed(std::uint8_t number, const std::string& why);
std::uint8_t NativeStrikes(std::uint8_t number);
// The last failure's words of player number's real Player here ("" none or tried again): the lift refusal says it.
std::string NativeFailWhy(std::uint8_t number);
// "until our next zone load (failure n of 3 this session)" or "for the rest of the session (n failures)".
std::string NativeRetryText(std::uint8_t number);
// Goes up with each of our scene loads (NativeLookSceneLoaded): the Director retries its failed characters.
std::uint32_t NativeSceneLoads();
// A new session: no failure kept (coop_native_player_game.cpp).
void ForgetNativeFailures();
// Row 11 looks: player `number`'s real Player cannot wear their look (CoopNativeLook::Result::why: another body
// layout, another item worn, no donor made): only that player is the plain copy again, until their look changes
// (LookKey: age, colour, tunic and look copy, gear). The caller logs why (CoopNativeLook::Dresser). Key 0: none
// refused. Any thread.
// `transient` (a wait that ran out, CoopNativeLook::Dresser::Fail): refused only until the next scene load
// (NativeLookSceneLoaded), not for the look.
void NativeLookFailed(std::uint8_t number, std::uint64_t look_key, bool transient = false);
bool NativeLookRefused(std::uint8_t number, std::uint64_t look_key);
// look-donor-room: refused for a wait only (`transient`), and that refusal ended before our next scene load.
bool NativeLookWaited(std::uint8_t number);
void NativeLookRetry(std::uint8_t number);
// Player `number` left, or a new session (welcomed: every number): no refusal of theirs is kept for whoever has the
// number next. Any thread.
void ForgetNative(std::uint8_t number);
// Our scene loaded (Planner::Plan): every transient refusal is tried again.
void NativeLookSceneLoaded();
// Input frames of player n came (the network thread, CoopNativePlayerGame::OnEvent); the count, any thread.
void NativeInputHeard(std::uint8_t number);
std::uint32_t NativeInputHeardCount(std::uint8_t number);
// The calc thread: TheDirector's NativeLooks(), none while the puppets are off.
std::vector<Director::LookView> NativeLooks();
// The calc thread: TheDirector's SetNativeDressed (nothing while the puppets are off).
void NativeDressed(std::uint8_t number, std::uint64_t actor);
// The calc thread: TheDirector's SetNativeUndressed (nothing while the puppets are off).
void NativeUndressed(std::uint8_t number, std::uint32_t handles);
// design-carry-slot P2: Hookshot's hello says whether the game's selected-item step is wrapped (patch 0066);
// nothing when puppets are not configured (Director::SetItemStepWrapped).
void ItemStepWrapped(bool on);
// Any thread: TheDirector's LiveMask(), 0 while the puppets are off.
std::uint32_t LivePuppets();
// Any thread (row 469): TheDirector's NoCopyMask(), 0 while the puppets are off.
std::uint32_t NoCopyPuppets();
// Any thread (row 469, design-fix-469 step 7): the module holds every create of an actor whose name starts with
// `prefix` for now (a randomizer seed's size-table hold, coop_rando HoldPack: "Coop"; null reads not armable or no
// puppet guard in this longshot.exe: "CoopPuppet_"). While held the Director asks for no such body at all (no create,
// no refusal counted, no TunicFails / CarryFails / NativeFails, no "game does not know" line) and every wanted player
// not live is a no-copy bit at once (NoCopyMask). Cleared (held false): those creates start at once. `why` and
// `prefix`: string literals only.
void SetCreatesHeld(bool held, const char* why = "", const char* prefix = "Coop");
// Any thread: whether a create of `actor` is held now (SetCreatesHeld), and why ("" when not held).
bool CreateHeld(std::string_view actor);
bool CreatesHeld();
const char* CreatesHeldWhy();
// design-no-pack-visible-players-0143 N3 probe: the pause menu's model actors this frame (Hookshot, while its menu is up:
// CoopPauseTab::MenuActors); the stand-in meter says whether one of them is a stand-in. Lichii never calls it ("n/a").
// Any thread.
void NoteMenuActors(const std::array<std::uint64_t, 4>& actors);
// Any thread: whether this game makes copies of the other players at all (the puppets are configured): LivePuppets'
// 0 then means 'no copy live', not 'no copies' (row 352: the name tags follow the live bits only then).
bool PuppetsOn();
// The calc thread: TheDirector's DressTargets() (co-op's own Customize colours), none while the puppets are off.
std::vector<Director::DressView> DressTargets();

// Every remote player presence shows at `server_now_us`, with scene, status,
// age, newest animation and gear: what Publish plans from. CoopFairy plans
// from the same list, so a Navi hides when its puppet does. Null session or
// zero time: none. It only reads (poses, animations, gear, looks): any number of callers a frame (the
// lift / ride / form / fairy / dbno / pvp glue) see the same list. The received sounds are not in it: TakeSounds.
std::vector<Remote> Collect(coop::host::Session* session, std::uint64_t server_now_us);
// Issue 86: the players whose DBNO state is not up (bit n: player n), from CoopDbno's frame. Any thread.
void SetDownedPlayers(std::uint32_t bits);
// design-boss-target-steer-0142 (design 4.4): the players no steered boss may go at (bit n: player n): downed (DBNO
// not up) or away (paused, loading, a cutscene, a menu, dead), as of the last Publish. Any thread.
std::uint32_t UnfightablePlayers();
// design-boss-target-all-0151 T1: the places of the steered bosses in their fight in our scene (ours and copies), from
// the boss aim walk once a frame (CoopBoss::AimFrame); an old word (kFightPlacesMs and 30 presents) is no fight. Any thread.
// fix-meg-height-0152: held: bit n = a boss of ours holds player n's copy as the target of its own search.
// `helpers`: small enemies that are shared out (CoopBossAim::SharedHelper) are in it too.
void SetFightPlaces(std::vector<Vec3> places, std::uint32_t held = 0, bool helpers = false);
bool FightHelpers();
// Such a boss holds player 'number''s copy now (as fresh as the places). Any thread.
bool FightHeld(std::uint8_t number);
// NEXT2-274: the players (bit n = player n) whose real Player an enemy of ours goes at (its Target slot 0) or whose hit
// just woke one: parked for an action it stays at their place as in a boss fight. From the same walk; ages the same.
void SetAimedPlayers(std::uint32_t bits);
// The nearest fight place to 'at' in metres; none: no fight here.
std::optional<float> FightAreaM(const Vec3& at);
// Player 'number''s sampled place while their real Player is a body a boss may aim at (shown, or kept in place for a
// fight: FightKeep), as of the last plan; none while it is parked away (a cutscene, lift reach, a carry...). Any thread.
// `helper`: as a small enemy's target (larvae-targets-2-5): also one kept in place near our Link (N1) or in lift reach.
std::optional<Vec3> FightCandidatePlace(std::uint8_t number, bool helper = false);
// Why the last plan had no place for them (its park's or show's own word). Any thread; a literal.
const char* FightOutWhy(std::uint8_t number);
// Kept by the plan, but the put parked it away (a throw, a horse): why FightCandidatePlace has nothing (a log line's).
bool FightNotPut(std::uint8_t number);
// The put's word: how far a kept real Player stood from its put spot (the 'fight keep' line's max). Any thread.
void NoteFightKeepOff(std::uint8_t number, float metres);
// The put's word (review B1): the plan kept player 'number' but the put parked it away (a throw, a horse): no candidate.
void NoteFightKeepPut(std::uint8_t number, bool not_put);
// Collect from a presence the caller holds (its lock taken); the same list.
std::vector<Remote> CollectFrom(coop::presence::Presence& presence, std::uint64_t server_now_us);
// Publish only (the one owner of the hand-out): moves each remote's received sounds (LINK_SOUND / LINK_EFFECT, kept
// since the last call) into its Remote::sounds, so each is played once on its puppet. A player with no pose this
// frame keeps its queue.
void TakeSounds(std::vector<Remote>& remotes);
// The receive path (OnEvent; any thread): one received sound or effect for player `number` (1..kMaxPlayers).
void QueueSound(std::uint8_t number, CoopLinkSound::Sound sound);

// The present thread: fills `input`'s camera, drawn_since_ms and settle_ms
// from the renderer's camera (coop_camera.h), so a create waits until the
// game draws again after a load. Publish does it for the puppets; CoopFairy
// does it for the fairies, whose creates were refused or never drawn while a
// scene loaded (issue 93).
void StampDrawing(Input& input, std::uint64_t now_ms);

// design-forms-native-463 P1 (b): a player shown as the enemy of their form (CoopFormCopiesGame::HideLinkOf: their
// form's copy is live here) has NO Link body drawn in our game. Every target of that player (PlayerOf) is hidden and,
// when it is their real Player (a donor), parked: the Director then parks the real Player out of sight and not drawn
// (NativeParked), its look donor stands in as a copy of this hidden target (hidden too), a fresh spare after a lift
// and the parked _Pvp body follow the hidden target. Returns the players hidden. Called on the puppets' plan
// (Publish) and on the fairies' (CoopFairy::Publish), so their Navi is hidden as before.
// design-form-damage D3 step 1: every target of a formed player is hidden (their real Player parked, its donor hidden),
// in the puppets' plan and the fairies' alike; with PvP on their Foe is their hit body (Director::SetFormFoes).
inline constexpr const char* kFormHiddenWhy = "their enemy form's copy is shown (design-forms-native-463)";
std::set<std::uint8_t> HideFormed(Input& input, const std::set<std::uint8_t>& formed);
// CoopHook::OnFrame, before Publish: the players HideFormed hides in the puppets' plan (CoopFormCopiesGame::
// HideLinkOf, which is empty with forms off or no session).
void SetFormed(std::set<std::uint8_t> formed);

// CoopHook::OnFrame, once per present, with no lock held. `session` may be
// null (not connected): then only the debug puppet is planned.
// `local_event`: coop::host::local_event_hides (our cutscene; not the Ocarina).
void Publish(std::uint64_t main_base, const std::optional<std::string>& scene,
             const std::optional<Vec3>& position, bool local_event,
             coop::host::Session* session, std::uint64_t server_now_us);

// The session's on_event (network thread): keeps each remote player's latest
// animation from PLAYER_SAMPLE field 7 and gear from PLAYER_EQUIP.
void OnEvent(const coop::net::Event& event);

// The colour another player chose (their PLAYER_EQUIP), unset when they chose
// none or are not known; and ours (SetOwnColor, from the settings). For the
// co-op window's names (coop_window.cpp). Any thread.
std::optional<std::uint32_t> PlayerColor(std::uint8_t number);
// fix-donor-tunic-flash-0142: whether that player's PLAYER_EQUIP came since they (or we) joined: until then
// PlayerColor knows nothing of them (unset is not yet "by player number"), so no colour of theirs is painted.
bool EquipHeard(std::uint8_t number);
// 0.11.9: the tunic copies given out (CoopColors::AssignTunicCopies, by the look worker): each player's puppet wears
// its copy, the one the worker repaints in their exact colour. Any thread.
void SetTunicCopies(std::map<std::uint8_t, std::string> copies);
std::optional<std::string> TunicCopyOf(std::uint8_t number);
// Row 387: the armor piece (the tunic: kGearArmor) player `number` wears as their last PLAYER_EQUIP said; unset when
// none or not known. Any thread.
std::optional<std::string> ArmorOf(std::uint8_t number);
void SetOwnColor(std::optional<std::uint32_t> rgb);
std::optional<std::uint32_t> OwnColor();
// The colour to show player `number` in (we are `self`): theirs (ours), else
// their slot's (coop::protocol::slot_color).
std::uint32_t NameColor(std::uint8_t number, std::uint8_t self);

} // namespace CoopPuppet
