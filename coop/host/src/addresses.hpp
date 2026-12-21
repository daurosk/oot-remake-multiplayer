#pragma once

// Every guest address and offset the host library reads, in one place.
//
// Game: main module of build e0f3ccfaf50065ae, display version 1.1.1.
// Sources (read only, never copied from game files):
//   [plan]  docs/plan.md, "Game facts we start from"
//   [map]   ..\integration\docs/player-state-map.md (Reads, Derivations, Run 1)
// "Checked" below means the map read it from the instructions; "run" means
// Run 1 of the map saw it in the live game; "inferred" means neither.
// Offsets into main are added to GameMemory::main_base(). Pointers are 8 bytes
// (the guest is AArch64), little-endian.

#include <array>
#include <cstdint>
#include <string_view>

namespace coop::host::addr {

// --- GameUI module: the player block it fills each frame ------------------
// [plan][map] Pointer to the GameUI module, at main + 0x4e7cfa8. Checked.
inline constexpr std::uint64_t kGameUiModulePtr = 0x4e7cfa8;
// [plan][map] Player position, 3 x f32, copied from actor +0x31c by 0x32a4c40.
// Checked; that it updates every frame is likely, not proven (Run 1 saw it
// change once, not follow a moving player).
inline constexpr std::uint64_t kGameUiPosition = 0x590;
// [map] u16 flags, bit 0 = the position above is valid (set by 0x32a4c40,
// cleared by 0x32a510c when the actor is not in state 4). Checked.
inline constexpr std::uint64_t kGameUiPoseFlags = 0x58a;
inline constexpr std::uint16_t kGameUiPoseValidBit = 0x1;
// [plan][map] u8 is-child, 1 for child (0x32a53f8 stores 0x4b6db0(actor),
// the same test QueryPlayerIsChild uses). Checked. 0 is taken as adult.
inline constexpr std::uint64_t kGameUiIsChild = 0x5c0;

// --- Scene module down to the player actor --------------------------------
// [map] "From the Scene module to the player", shown whole at 0x37c97c and
// the link choice at 0x37cca0. Checked. The map's peek is
// 7104e97648 0 0x1f0 0x58 0x78 0x40 8 0x40 +0x31c.
inline constexpr std::uint64_t kSceneModulePtr = 0x4e97648;
inline constexpr std::uint64_t kSceneTable = 0x1f0;          // S -> C
inline constexpr std::uint64_t kTableCount = 0x50;           // C: u32 count
inline constexpr std::uint64_t kTableArray = 0x58;           // C -> array
inline constexpr std::uint64_t kPlayerManagerSlot = 0x78;    // array[15] -> O
inline constexpr std::uint32_t kMinTableCount = 0x10;        // needs index 15
inline constexpr std::uint64_t kManagerMustBeSet = 0x30;     // O: pointer, non-zero
inline constexpr std::uint64_t kManagerLinkFirst = 0x40;     // O -> L, tried first
inline constexpr std::uint64_t kManagerLinkSecond = 0x50;    // O -> L, if not alive
inline constexpr std::uint64_t kLinkHolder = 0x08;           // L -> H
inline constexpr std::uint64_t kLinkId = 0x10;               // L: u32 id, ~0 empty
inline constexpr std::uint64_t kHolderActor = 0x40;          // H -> actor
inline constexpr std::uint64_t kHolderId = 0x48;             // H: u32, must equal L id
inline constexpr std::uint32_t kEmptyId = 0xffffffffu;
// The width of the two ids and of the count is not stated in the map; 4 bytes
// is assumed. Unconfirmed.

// --- Actor ----------------------------------------------------------------
// [map] u32 state; 4 is what GameUI requires before it copies the position,
// and is taken here as "the player is present". Checked; names unknown.
inline constexpr std::uint64_t kActorState = 0x2c;
inline constexpr std::uint32_t kActorStatePresent = 4;
// [plan][map] Position, 3 x f32. Checked.
inline constexpr std::uint64_t kActorPosition = 0x31c;
// [plan][map] Rotation, 9 x f32, three rows of three. The layout is checked;
// that it is rows (not columns) of the matrix that turns local into world is
// inferred. If a run shows the puppet turning the wrong way, flip this.
inline constexpr std::uint64_t kActorRotation = 0x328;
inline constexpr bool kActorRotationRowMajor = true;

// --- AS (animation) controller of an actor ----------------------------------
// [dump] actor +0x270 (component table) -> +0x40 -> +0x18 -> +0x18 is the AS
// controller, the same walk in 0x974b80, 0x1081f60, 0x3abebc0 and 0x2022a0.
// Checked.
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentsAs = 0x40;
inline constexpr std::uint64_t kAsComponentInner = 0x18;
inline constexpr std::uint64_t kAsInnerController = 0x18;

// --- Life of an actor (PLAYER_STATUS dead, away-status) ----------------------
// actor +0x270 (component table) -> +0x2b8 its Life component -> +0x1c10 the
// value object, the life (s32, quarter hearts) at +8: the same walk as the
// objects walk's (lichii/hook/coop_objects.cpp LifeValue, run in the game
// since issue 88; coop_hit_replay.h kComponentLife).
inline constexpr std::uint64_t kComponentLife = 0x2b8;
inline constexpr std::uint64_t kLifeValue = 0x1c10;
inline constexpr std::uint64_t kLifeValueWord = 0x8;
// [dump] Controller: s32 slot count at +0x18, slot array at +0x20, 0x48 bytes
// an entry, whose first 8 bytes point to the slot. Every reader bounds the
// index by the count (0x3abebc0, 0x37b5d70, 0x2022a0). Checked.
inline constexpr std::uint64_t kAsSlotCount = 0x18;
inline constexpr std::uint64_t kAsSlotArray = 0x20;
inline constexpr std::uint64_t kAsSlotStride = 0x48;
// [dump] Slot 0 is the default slot: the slot-name lookup 0xacd6d0 gives 0
// for an empty or unknown name. That it is Link's whole-body slot is inferred.
inline constexpr std::uint32_t kAsMainSlot = 0;
// [dump] Slot: char* to the AS command now playing, at +0x10. 0x2022a0 with
// "skip if the same" (request +0x20 = 1) compares the new name with it, and
// ExecuteASSyncPartialAnimation (0x3abec10) replays it on another slot. An
// empty string (0x3cddd43) means nothing. Checked.
inline constexpr std::uint64_t kAsSlotCommandName = 0x10;
// [dump] Slot: f32 play rate at +0xd4 (0xdf49e0; 0x3abec10 passes it as the
// rate of the replay request). Checked as a read; that it is the rate is
// inferred from the request field it fills.
inline constexpr std::uint64_t kAsSlotRate = 0xd4;
// [dump] Slot: f32 current frame at +0xe8 (0x3abebc0). Checked as a read;
// that it is the frame is inferred (the ASFrame plug, see docs/puppet.md).
inline constexpr std::uint64_t kAsSlotFrame = 0xe8;

// --- Equipment ---------------------------------------------------------------
// [items] What the player has equipped: String64 flags holding actor names,
// docs/items.md. Hash = Murmur3 x86 32, seed 0, of the name (checked against
// protocol::flag_hash in tests/host/reader_test.cpp). Checked in the flag
// list. Run (2026-11-09): EquipWeapon, EquipShield and EquipOcarina follow
// the menu (Hylian <-> Deku shield seen live); armor, boots and masks were
// not changed in that run. Before a save is loaded they read as "".
inline constexpr std::uint32_t kEquipWeapon = 0xa95a3521;     // PlayerStatus.EquipWeapon
inline constexpr std::uint32_t kEquipShield = 0xee463235;     // PlayerStatus.EquipShield
inline constexpr std::uint32_t kEquipArmor = 0x008d7f0c;      // PlayerStatus.EquipArmor
inline constexpr std::uint32_t kEquipBoot = 0xd107a85d;       // PlayerStatus.EquipBoot
inline constexpr std::uint32_t kEquipHeadArmor = 0x59d9c7b3;  // PlayerStatus.EquipHeadArmor
inline constexpr std::uint32_t kEquipHandArmor = 0x7ce1cb81;  // PlayerStatus.EquipHandArmor
inline constexpr std::uint32_t kEquipOcarina = 0xb72cd3fc;    // PlayerStatus.EquipOcarina
inline constexpr std::uint32_t kEquipArrow = 0x3615e379;      // PlayerStatus.EquipArrow
// [dump] The actor's EquipmentUser component: component table +0x200, as
// 0x7f7690 reads it (QueryEquipmentUserIsEquipStateDrawnAny, 0x29f1f90).
// Checked.
inline constexpr std::uint64_t kComponentsEquipmentUser = 0x200;
// [dump] design-carry-slot P3a: the Player component (component table +0x358, the one a puppet has not) holds the
// item object at +0x7c0 (main+0x30150a0's x0, hookshot/src/hos_coop_item_step.h); its +0x10 is the current item
// (s32), set from the save's selected item (main+0x17b6e0) by that step.
inline constexpr std::uint64_t kComponentsPlayer = 0x358;
inline constexpr std::uint64_t kPlayerItemObject = 0x7c0;
inline constexpr std::uint64_t kItemObjectItem = 0x10;
// [dump] EquipmentUser +0x13a0: a u32 whose bit 5 is the game's guard (QueryTargetIsGuarding, main+0x2af2b30 ->
// 0x2d0aae0), set each frame by the EquipmentUser step (main+0x20f5e8) from the shield in hand and a guard command in
// any AS slot (reports/pvp-guard.md). The same word lichii's CoopObjects::OurLinkGuardWords packs (kGuardEuWord).
inline constexpr std::uint64_t kEquipmentUserGuardWord = 0x13a0;
inline constexpr std::uint32_t kEquipmentUserGuarding = 1u << 5;
// [dump] EquipmentUser: 8 dynamic equipment slots at +0x20, 0x18 bytes each,
// holding a link to the equipment actor (holder pointer +0x8, u32 id +0x10,
// ~0 empty; the holder as in the player link above). A byte per slot at
// +0x13bc, bit 1 = drawn. 0x4a33c0 walks them so, skipping a slot whose
// actor is in state 7 to 11 (gone). Checked.
// The byte is a request, not the state (two-player run, 2026-11-09: a drawn
// sword showed bit 1 for about 40 ms only). The setters write it and the
// game clears it when the change is done: 0x6b6820 (in hand) writes 2,
// 0xe34c70 (put away, also when a piece is created) writes 4, 0x2dfdee0
// writes 1; 0xce7ab0 reads the state from the piece itself once the byte is
// 0. So the reader takes the requests as they pass and remembers the last
// one (PlayerReader::read_drawn); a piece made anew starts put away.
// The slot records (+0x4b0, 0xa8 bytes each) are not the state: the byte at
// +0xa4 read 1 with the sword out and put away alike (autotest, 2026-11-09).
inline constexpr std::uint8_t kEquipRequestNone = 0x1;
inline constexpr std::uint8_t kEquipRequestAway = 0x4;
inline constexpr std::uint64_t kEquipSlots = 0x20;
inline constexpr std::uint64_t kEquipSlotStride = 0x18;
inline constexpr std::uint32_t kEquipSlotCount = 8;
inline constexpr std::uint64_t kEquipSlotHolder = 0x08;
inline constexpr std::uint64_t kEquipSlotId = 0x10;
inline constexpr std::uint64_t kEquipSlotState = 0x13bc;
inline constexpr std::uint8_t kEquipSlotDrawnBit = 0x2;
// Run (2026-11-09), child Link: slot 0 holds the sword, slot 4 the shield
// (its actor and id change on every shield change), slot 3 a held item.
// Slots 1, 2, 5, 6 and 7 stayed empty.
inline constexpr std::uint32_t kEquipSlotSword = 0;
inline constexpr std::uint32_t kEquipSlotHeldItem = 3;
inline constexpr std::uint32_t kEquipSlotShield = 4;
// [dump] The game's own names for the eight slots, an enum's names in rodata
// at 0x3ef2000: Weapon, SubWeapon, ThirdWeapon, Bow, Shield, Tool, SubTool,
// Helmet. (The 18 slot kinds of the equip call are another enum, 0x3ef9490.)
inline constexpr std::uint32_t kEquipSlotSubWeapon = 1;
inline constexpr std::uint32_t kEquipSlotThirdWeapon = 2;
inline constexpr std::uint32_t kEquipSlotTool = 5;
inline constexpr std::uint32_t kEquipSlotSubTool = 6;
// A carried piece (the held item and slots 1, 2, 5, 6; not the sword,
// the shield or the helmet) put away is kept elsewhere by the game, its actor
// in state 6 (the slingshot, autotest 2026-11-09). That is the piece's own
// state, so it stands even when the put-away request byte was missed
// (held-fix: a slingshot stayed in the puppet's hand after the sword came out).
// Both ways: a carried piece in state 4 (kActorStatePresent) with no request
// in flight is out (the pose code takes state 4 as out for these slots too).
inline constexpr std::uint32_t kActorStateKeptAway = 6;
constexpr bool equip_slot_carried(std::uint32_t slot) {
  return slot == kEquipSlotSubWeapon || slot == kEquipSlotThirdWeapon ||
         slot == kEquipSlotHeldItem || slot == kEquipSlotTool || slot == kEquipSlotSubTool;
}
// The EquipmentUser's armor links follow the eight hand slots, the same
// {holder, id} shape (eu + 0xe0 + 0x18 * index; 0x10aceb0 empties link
// kind - 7 for the armor kinds 7 to 10). [dump] The game's GameData equip
// path 0x2df6c80 wears the child's Goron's Bracelet as `Armor_Child_Gauntlet_Goron`
// with kind 14 (Accessory2; Player_Child's EquipmentUserParam binds
// Accessory2 to the bone Ph_Bangle), not through PlayerStatus.EquipHandArmor,
// which stays "" for the child. Hookshot runs (held-ocarina-b, 2026-11-14)
// saw the bracelet in armor link 9 of the player's own EquipmentUser.
inline constexpr std::uint64_t kArmorLinks = 0xe0;
inline constexpr std::uint32_t kArmorLinkCount = 13;
inline constexpr std::uint32_t kArmorLinkBracelet = 9;
// [dump] 0x2df7b20 (the equip call) tests slot 3's link (+0x70, +0x78) for
// slot kind 5, the bow kind: slot 3 is the bow slot. Autotest logs
// (2026-11-09): a child with the slingshot has `Weapon_Range_SlingShot`
// there, in state 6 while it is put away.
// [objects] An actor's name: a char* at +0x260 (docs/objects.md).
inline constexpr std::uint64_t kActorName = 0x260;
// [dump] Issue 248, a lit Deku stick. A piece's effects (ELink) user: its
// XLink component [[actor + 0x270] + 0x68], the ELink user at +0x70 (as the
// AI node OneShotXLinkSearchAndEmit, main+0x295b740, and OneShotXLinkFadeByKey,
// main+0x295af30, find it). What the user plays now is a list: head at
// user + 0x28, first link at +0x30, the event at link - s32 [user + 0x3c],
// the key of the call it plays at [[event + 0x30]], the next link at
// [link + 8] (the walk of 0x37416c0, the find FadeByKey runs before its kill).
// A burning stick plays `Chemical_Fire` (Item_DekuStick's ELink user, read
// from the romfs's ELink2 file: Chemical_FireStart, Chemical_Fire with the
// flame, heat haze and smoke, Sheathed_Extinguish, Death_Burned).
inline constexpr std::uint64_t kComponentsXLink = 0x68;
inline constexpr std::uint64_t kXLinkEffectUser = 0x70;
inline constexpr std::uint64_t kUserEvents = 0x28;
inline constexpr std::uint64_t kUserFirstLink = 0x30;
inline constexpr std::uint64_t kUserLinkOffset = 0x3c;  // s32
inline constexpr std::uint64_t kLinkNext = 0x08;
inline constexpr std::uint64_t kEventCall = 0x30;       // -> {char* key, ...}
inline constexpr std::uint32_t kMaxUserEvents = 64;     // a walk gives up after so many
inline constexpr char kBurnKey[] = "Chemical_Fire";
// design-trial-weapon-looks-0144 P3: the Trial weapon looks the pack adds to each weapon's ELink user. PLAYER_EQUIP
// look, 4 bits a slot: index 0-2 + 1 is the element's 2 bits (1 frost, 2 flame, 3 storm), index 3 Edge = bit 2,
// index 4 Powder = bit 3 (lichii/hook/coop_puppet_flame.h LookKey, the same names).
inline constexpr std::array<std::string_view, 5> kLookKeys = {"Coop_Look_Frost", "Coop_Look_Flame", "Coop_Look_Storm",
                                                              "Coop_Look_Edge", "Coop_Look_Powder"};
inline constexpr std::uint32_t kActorStateGoneFirst = 7;
inline constexpr std::uint32_t kActorStateGoneLast = 11;

// --- Banc module: the current scene ---------------------------------------
// [plan][map] Banc module pointer. Checked (actor-map.md).
inline constexpr std::uint64_t kBancModulePtr = 0x4e919d0;
// [map] 0x58aac0 gives no name when B +0x38 is null. Checked.
inline constexpr std::uint64_t kBancMustBeSet = 0x38;
// [plan][map] Pointer to the path string and its capacity (u64 assumed).
// Checked. 0x58aac0 cuts it after the last '/' or '\' and at the first '.'.
// It has an earlier branch (B +0x38 -> +0x150 -> +0x1a8) that was not read,
// so in some states this may not be the name. Likely, not sure.
inline constexpr std::uint64_t kBancPathPtr = 0x40;
inline constexpr std::uint64_t kBancPathCapacity = 0x48;

// --- Event manager ----------------------------------------------------------
// [plan][map] Event manager pointer; IsEventRunning (0xbcc100) is +0x68 != 0.
// Checked, and seen in Run 1 (set in the opening movie and timeline). 8 bytes,
// as the map's peek reads.
inline constexpr std::uint64_t kEventManagerPtr = 0x4e94840;
inline constexpr std::uint64_t kEventRunning = 0x68;
// Row 97 / G1: that word stays 0 in a Deku Scrub's talk and AttackedEvent (scrub-sale-a's runs).
// Whether our Link is in an event is the game's own member test (QueryEventMemberIsEventMemver
// 0x29f3770, as lichii/hook/coop_event_member.h): M = [[actor + kActorComponents] + 0x88], its
// record L = [M + 0x18] (0: in no event), four slots of 0x38 bytes from L + 0x10; a member when a
// slot holds an event pointer (not 0) and bit 0 of its byte at +8. Read in the offline run
// fable-g1-events: our Link is a member of every event of its own.
inline constexpr std::uint64_t kEventMemberSlot = 0x88;
inline constexpr std::uint64_t kMemberRecord = 0x18;
inline constexpr std::uint64_t kRecordSlots = 0x10;
inline constexpr std::uint64_t kMemberSlotSize = 0x38;
inline constexpr std::uint64_t kMemberSlots = 4;
inline constexpr std::uint64_t kSlotFlags = 0x8;

}  // namespace coop::host::addr
