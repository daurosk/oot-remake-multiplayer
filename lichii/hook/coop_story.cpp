// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_story.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/game_items.hpp"

#ifdef LICHII_COOP
#include "common/logging.h"
#endif

namespace CoopStory {
namespace {

// Read from the game's romfs, every name checked against
// GameData/GameDataList (Bool table, ResetTypeValue 8, the saved type).
// Hash = Murmur3 x86 32, seed 0, of the name. docs/flags.md, "Story and
// cutscenes", has the rules; in short:
//
// scene: `HavePlayedEvent.Dm_<area>_*` for the overworld's story scenes
//   (Kokiri, Deku_0000, HrlField, HrlCastle, LostWood, SacredForest, LonLon,
//   Kakariko, Graveyard, DeathMtTrail, DeathMtCrater, Goron, Zora, ZoraRiver,
//   ZoraFountain, LakeHrl, Gerudo, GerudoValley, DesertColossus, MelodyGet,
//   FairyFountain), and the story events of the stones' quests, the "go to"
//   prompts and the Door of Time scenes in Hyrule Field.
//   Left out: the opening of a new game (Dm_Kokiri_0000 to _0030: a new save
//   must still wake up; leaving its house, 0045/0050, is shared), time travel
//   (Dm_TimeTemple_*: a child who has not pulled the sword must still be able
//   to), the Chamber of Sages (Dm_SageRoom_*, SageRoom_*, the sages'
//   awakenings Dm_Awake_*: the first sword pull and the scenes after an adult
//   temple's blue warp; the Chamber has no walking exit, the scene moves Link
//   out; the medallions are shared items), system scenes (Dm_SY_*, DmF_*: item gets, Game Over), the title,
//   credits and ending, Ganon's Castle and the final battle, every scene in a
//   dungeon (Dm_<dungeon>_*, Demo_*; a dungeon's own state is
//   coop_dungeon.cpp's; Dm_WaterTemple_0000 is Lake Hylia's and is shared,
//   below), bosses (their beaten state stays each game's own,
//   docs/sync-coverage.md D9), and Navi, talks, hints, minigames, arrivals.
// owl: `HaveTalked_Special.Npc_Kaepora_*`.
// world: named flags that an overworld placement's `Presence` tests (Banc),
//   one by one: the Kokiri who blocks the forest exit and the invisible wall
//   with it (KokiriForest_Npc_Kokiri_007_Child_Blocker_00), Mido's blockers,
//   Jabu-Jabu's mouth, Zora's River waterfall, Kakariko's ladder and well
//   water, Lake Hylia's ice,
//   the royal tomb, the Death Mountain gate guard, Talon and Malon, the
//   Gerudo carpenters, the light prelude, the owl at Lake Hylia.
//   The carpenters' rescue (player report 99): each cell's logic
//   (Logic/GerudoFortress_Common_Level_CarpenterSet_0N_*, cell N holds
//   Npc_Hylia_01(2+N)_Adult) makes the jail guard only while
//   AppearGerudoThief && !DestroyGerudoThief, gates the carpenter's thank-you
//   talk on Destroy and drops the cell key on Destroy && !IsGet_SmallKey0N.
//   Destroy alone was shared, so a guest whose host beat the guard first had
//   no guard, the thank-you talk, a free cell key and a carpenter left in the
//   cell. Now the whole rescue is shared progress: Destroy, the key taken,
//   Saved_* (the cell opened: Common_Dungeon_OpenDoorChainLockMove; the chain
//   lock itself is a shared world break), IsAfterHelpCarpenter_* and
//   WarpPoint0N_ClearEvent (Dm_Gerudo_0020, the carpenter gone; Dm_Gerudo_0025,
//   the card, reads all four). Each game's own: Found_*, AppearGerudoThief_*,
//   CloseShutter_* and the carpenter's per-visit state, so a player who gets
//   there before the guard is beaten still gets the fight in their game.
//   What a player leaves done outside the dungeons (0.15.2, the flag census):
//   walls and rocks blown open, Darunia's and his son's doors, the grotto and
//   block-puzzle chests that appeared, enemies whose end opens something, the
//   gravestone and pots moved, the bean in the Lost Woods, the letter's bottle
//   taken out of Lake Hylia, the cured Skulltula family. Each is saved, and the game only
//   raises it (but the gravestone's, see kOneWays).
//   Left out: minigames, the scarecrow, Gossip Stone fairies, where one
//   player is (IsEntered, ArriveFrom), weather and age (Sequence_IsChildhood).
//   Saved room results no list named (design-sync-holes-sweep phase 3, each
//   checked ResetTypeValue 8 and read from its Logic module): the Desert
//   Colossus oasis filled by the Song of Storms (DessertClossus_IsStormSongPlayed,
//   Logic/DesertColossus_Common_89ff; the water group's flag, kGroupFlags) and its
//   seven fairies (DesertColossus_IsStormSongPlayed_01, set later in the same event,
//   makes them once the water has moved; without it a game that got the first flag
//   could never have them: that flag deletes the song spot and sets _02, which ends
//   the event before it sets _01), the Hyrule Field hole's chest that its four timed torches reveal
//   (LakeHylia_secretHole_appearTreasureBox, HidingHole_Level_Hole_30: set when
//   the chest event ends, read as the chest module's Clear),
//   the Goron City torch that stays lit (GoronCity_CandleStickNearGoron_IsOn:
//   set by its Burning, read as its Burn/ForceControl) and the Hyrule Field tree
//   that gives one rupee (HrlField_IsGetRupeeFromTree: set by the tree's IsShake,
//   swaps it for the empty tree). Left out of the same sweep, each a player's
//   own: SubEvent_GetScarecrow_ScarecrowMarker_Appear (the scarecrow: your own
//   song), HidingHole_DisappearFairy and HidingHole_EnteredFairySpring
//   (ResetTypeValue 9, not saved: a fountain's fairies per visit), and
//   Gimmick_RedIce_Melted (written by Gimmick_RedIce_Any_01 as the ice melts,
//   read by no room graph, event flow or actor pack; the ice itself is a shared
//   world breakable). DesertColossus_IsStormSongPlayed_02 is not listed: each game
//   sets it from the shared flag.
//   Two results of the saved-flag census (audit-census-flags-dungeons): the
//   Royal Family's Tomb room 00 (RoyalFamilyTomb_Room00_Cleared: its two
//   shutters are locked by this flag alone, Logic/RoyalFamilyTomb_Common_eea8,
//   and set by the all-Keese-dead event, which a game that was not in the
//   fight never plays), and the scene
//   HavePlayedEvent.Dm_WaterTemple_0000, played by the crystal at the bottom of
//   Lake Hylia (Logic/HyruleField_LakeHylia_Common_Prefab_6a9d): the gate to the
//   Water Temple opens from its played flag and the crystal stays lit by it.
//   Its other half, WaterTemple_EmitGatePillar, was shared already.
//   The event of the meeting with Zelda itself (design-census-families-rest
//   phase 11), HavePlayedEvent.HyruleCastle_Goto_HyruleCastle_MeetZelda: its
//   scenes Dm_HrlCastle_0030 to _0060 are shared and the quest catches up, so a
//   player who was not there never plays the event, and every bed asks for its
//   flag AND Market_Adult_GetLightPrelude before it gives the dream world
//   (Logic/Common_LinkBedSet_dd50, Land_Kokiri_House_A_Prefab_9406, flow
//   LinkSleepInBed): it never came for that player. Nothing else in the romfs
//   reads it, so it takes no scene and no gift from anyone.
//   One event inside a dungeon: the meeting with Ruto in Jabu-Jabu,
//   HavePlayedEvent.Get_StoneOfWater_MeetRuto. Its three trigger areas and an
//   air wall at the hole go away on this flag alone, read live
//   (Logic/InsideJabuJabuBelly_Level_Room_02_Prefab_d81f nodes 2 to 5 and 11).
//   The event waits for Ruto's own AI (coop_story_requests.inc, class npc), so
//   a second player who walked in there while Ruto was the first player's copy
//   could hang in it. All it sets is shared (the hole, the light, the quest
//   step) or given by the effects (Meet_Ruto_First, Room 02's map step). Here
//   and not in coop_dungeon.cpp: a played flag there is held until our Link
//   leaves the dungeon (CoopDungeon::HeldIn), and its event is told to the
//   others to play (EventOf), which is the hang again.
// talk: a talk Alex's play-test asked to be shared (2026-11-12): the Kokiri
//   Shop keeper's first talk and her Deku Shield talk. Other talks stay each
//   player's own.
constexpr std::array kFlags = std::to_array<Flag>({
    {0x007d38a2u, Kind::scene, "HavePlayedEvent.Dm_LostWood_0010"},
    {0x00a58feeu, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Fire"},
    {0x01a718c3u, Kind::scene, "HavePlayedEvent.Dm_LonLon_0010"},
    {0x042c604bu, Kind::world, "RoyalFamilyTomb_Room00_Cleared"},  // census-flags-dungeons: the tomb's Keese room, both shutters
    {0x069c4cc7u, Kind::scene, "HavePlayedEvent.Dm_Kakariko_0030"},
    {0x06d7f245u, Kind::world, "GerudoFortress_IsAfterHelpCarpenter_Npc_Hylia_014_Adult"},  // player report 99
    {0x079b10a1u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_01"},
    {0x0895a9ffu, Kind::world, "Market_Adult_GetLightPrelude"},
    {0x0b450ae4u, Kind::scene, "HavePlayedEvent.Dm_Goron_0010"},
    {0x0b6b12d4u, Kind::world, "DesertColossus_IsStormSongPlayed_01"},  // sync-holes sweep p3: the oasis's fairies
    {0x0bc2dc95u, Kind::world, "GoronCity_secretHole_AppearTreasureBox_clear"},
    {0x0bc9161fu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0080"},
    {0x0bf7ce9du, Kind::world, "KakarikoVillage_LeaveKakariko_Npc_Hylia_Talon_Adult"},
    {0x0d333dbau, Kind::world, "Gerudo_phantomdesert_gate"},
    {0x0db0556fu, Kind::world, "GerudoFortress_Saved_Npc_Hylia_013_Adult"},  // player report 99
    {0x0e18ee0du, Kind::world, "GerudoFortress_WarpPoint03_ClearEvent"},  // player report 99
    {0x0fba19e9u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0072"},
    {0x132f347cu, Kind::scene, "HavePlayedEvent.Dm_ZoraFountain_0030"},
    {0x1330a253u, Kind::scene, "HavePlayedEvent.Dm_FairyFountain_Courage"},
    {0x13e870d1u, Kind::scene, "HavePlayedEvent.GoTo_DeathMountainCrater"},
    {0x13f3c149u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0073"},
    {0x14024ac2u, Kind::world, "DessertClossus_IsStormSongPlayed"},  // sync-holes sweep p3: the Colossus oasis (kGroupFlags)
    // Issue 193: the Threads of Time tab is masked until this is set, and only
    // the owl's Goto_HyruleCastle event (Dm_HrlField_0010, shared) sets it.
    {0x1450c74fu, Kind::scene, "UI_IsFinishChallengeMenuOpenEvent"},
    {0x14b2d7bcu, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_10"},
    {0x14d6db1eu, Kind::scene, "HavePlayedEvent.Dm_LostWood_0000"},
    {0x16f7f759u, Kind::scene, "HavePlayedEvent.Dm_Kakariko_0050"},
    {0x17072dbcu, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0035"},
    {0x17750982u, Kind::world, "WallCrack_Broke_DesertColossus_FairyFountain"},
    {0x17ecec75u, Kind::scene, "HavePlayedEvent.Dm_Zora_0020"},
    {0x18d08485u, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0006"},
    {0x19898d14u, Kind::world, "Npc_Hylia_Soldier_003_GateOpen"},
    {0x1c3ca514u, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0010"},
    {0x1db3a87eu, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0040"},
    {0x1ee8e249u, Kind::world, "IsGet_SmallKey_GerudoFortress.SmallKey02"},  // player report 99
    {0x2239acb8u, Kind::world, "Unlocked_ZoraDomain_00"},
    {0x22d6ff6fu, Kind::talk, "HaveTalked.Npc_Kokiri_001_Shop_Child"},  // Alex's play-test 2026-11-12 (issue 173)
    {0x231f663au, Kind::world, "GerudoFortress_WarpPoint02_ClearEvent"},  // player report 99
    {0x24465762u, Kind::world, "HaveReadHrlField_Note12_Enemy"},
    {0x249e026eu, Kind::scene, "HavePlayedEvent.Dm_GerudoValley_0000"},
    {0x26d2802cu, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0035"},
    {0x273a73e9u, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0010"},
    {0x27bcb659u, Kind::world, "GerudoFortress_DestroyGerudoThief_Npc_Hylia_015_Adult"},
    {0x2815a352u, Kind::world, "IsGet_SmallKey_GerudoFortress.SmallKey03"},  // player report 99
    {0x288291b3u, Kind::world, "GerudoFortress_Saved_Npc_Hylia_015_Adult"},  // player report 99
    {0x29076b06u, Kind::scene, "HavePlayedEvent.Dm_GerudoValley_0010"},
    {0x291f87b2u, Kind::world, "IsMalonAppear_Market"},
    {0x2adcc032u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0160"},
    {0x2b24842au, Kind::world, "GerudoFortress_DestroyGerudoThief_Npc_Hylia_013_Adult"},
    {0x2be7fcf9u, Kind::scene, "HavePlayedEvent.Dm_DesertColossus_0030"},
    {0x2cd669e8u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Zelda"},
    {0x2e7db943u, Kind::scene, "HavePlayedEvent.Dm_ZoraRiver_0010"},
    {0x3238c43eu, Kind::scene, "HavePlayedEvent.Dm_Kakariko_0060"},
    {0x3452914au, Kind::scene, "HavePlayedEvent.Dm_DesertColossus_0020"},
    {0x348ec6f4u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_06"},
    {0x35307febu, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Saria"},
    {0x356bd37bu, Kind::world, "Get_StoneOfForest_Complete_Mido_TalkEnd"},
    {0x35925fb8u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun"},
    {0x3690868du, Kind::scene, "HavePlayedEvent.Dm_HrlField_0071"},
    {0x3725522fu, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0000"},
    {0x38f16559u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0110"},
    {0x392b86fbu, Kind::scene, "HavePlayedEvent.Dm_WaterTemple_0000"},  // census-flags-dungeons: Lake Hylia's gate to the Water Temple
    {0x397957cau, Kind::world, "IsGet_SmallKey_GerudoFortress.SmallKey04"},  // player report 99
    {0x3b320c55u, Kind::world, "KokiriForest_Npc_Kokiri_Mido_Adult_Blocker"},
    {0x3cd8eff5u, Kind::scene, "HavePlayedEvent.Dm_Goron_0040"},
    {0x3eac8adau, Kind::world, "GraveYard_RoyalFamilyTomb_Breaked"},
    {0x3ebcaeb2u, Kind::world, "DesertColossus_IsSecretHole_TreasureBoxAppear"},
    {0x4113dad1u, Kind::scene, "HavePlayedEvent.Dm_ZoraFountain_0010"},
    {0x437624edu, Kind::scene, "HavePlayedEvent.Get_StoneOfFire_GetBombBag"},
    {0x43b1c877u, Kind::world, "GraveYard_Field_Sharp_Dead"},
    {0x453e571bu, Kind::world, "IsZeldaLullabyPlayed_DaruniaEntrance"},
    {0x47603088u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0090"},
    {0x48e3cec0u, Kind::world, "DarniaDoor_Opened"},
    {0x4a44dfecu, Kind::scene, "HavePlayedEvent.Get_StoneOfFire_EmitLight"},
    {0x4a7376bbu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0158"},
    {0x4c85aed3u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Shadow"},
    {0x4da1e16au, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0025"},
    {0x4fb5bc83u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0145"},
    {0x50044004u, Kind::scene, "HavePlayedEvent.Dm_Graveyard_0000"},
    {0x502f6ceau, Kind::world, "KokiriForest_Npc_Kokiri_Mido_Child_Blocker"},
    {0x503a54cfu, Kind::world, "SageOfWater_Icedelete"},
    {0x505bbf4cu, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_04"},
    {0x507ccf17u, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0035"},
    {0x507d99c9u, Kind::scene, "HavePlayedEvent.Get_StoneOfFire_MeetDarnia"},
    {0x516ed011u, Kind::scene, "HavePlayedEvent.Get_StoneOfFire_DodongoCavernOpne"},
    {0x520f5421u, Kind::scene, "HavePlayedEvent.Dm_Deku_0000"},
    {0x527656c4u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0175"},
    {0x53efe6f6u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0020"},
    {0x56432857u, Kind::scene, "HavePlayedEvent.KokiriForest_WarpFromInsideTheDekuTree"},
    {0x56f40096u, Kind::world, "SageOfFire_Step02_DoorOpen"},
    {0x5882c2e3u, Kind::world, "Npc_Kaepora_LakeHrl_Appeared_FromValley"},
    {0x5a4adf3fu, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Forest"},
    {0x5ab867ffu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0075"},
    {0x5ba9783eu, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0020"},
    {0x603cc0d0u, Kind::scene, "HavePlayedEvent.Dm_DeathMtCrater_0000"},
    {0x60992704u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0060"},
    {0x6127c9cfu, Kind::world, "GerudoFortress_Saved_Npc_Hylia_016_Adult"},  // player report 99
    {0x61960b30u, Kind::world, "KakarikoVillage_Npc_Hylia_009_Child_DeleteWaterPlane"},
    {0x61f46481u, Kind::scene, "HavePlayedEvent.Get_StoneOfWater_DiscoveryStone"},
    {0x6240e02cu, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0040"},
    {0x62e6144cu, Kind::scene, "HavePlayedEvent.GoTo_DeathMountainCrater_FromGoronCity"},
    {0x6359aec6u, Kind::scene, "HavePlayedEvent.Dm_ZoraRiver_0000"},
    {0x64a8681cu, Kind::scene, "HavePlayedEvent.Goto_LakeHylia"},
    {0x64d3877fu, Kind::scene, "HavePlayedEvent.Get_StoneOfWater_MeetRuto"},  // its trigger areas and wall go by it, live
    {0x65135953u, Kind::world, "HountedWasteland_TreasureBoxAppear"},
    {0x6768c297u, Kind::world, "GatheringTokenGold_Father_BacktoHuman"},
    {0x67f2941fu, Kind::scene, "HavePlayedEvent.Dm_Kakariko_0010"},
    {0x6a38e2acu, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0005"},
    {0x6c054b8eu, Kind::scene, "HavePlayedEvent.Dm_Kakariko_0025"},
    {0x6c4c8438u, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0000"},
    {0x6c679d7fu, Kind::scene, "HavePlayedEvent.Dm_LostWood_0020"},
    {0x6d033b74u, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0000"},
    {0x6d0523e3u, Kind::scene, "HavePlayedEvent.Dm_FairyFountain_Din"},
    {0x712fffd5u, Kind::scene, "HavePlayedEvent.Goto_SacredForest"},
    {0x71fb94e3u, Kind::scene, "HavePlayedEvent.Goto_ZoraDomain"},
    {0x723c2fafu, Kind::world, "HyruleCastle_IsBoxMoveCorrectPos"},
    {0x7275f781u, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0027"},
    {0x72984c4fu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0050"},  // Alex's play-test 2026-11-12 (issue 173)
    {0x73dce2fau, Kind::world, "GerudoFortress_IsAfterHelpCarpenter_Npc_Hylia_016_Adult"},  // player report 99
    {0x7416e5c6u, Kind::world, "GoronCity_secretHole_AppearTreasureBox_faild"},
    {0x754f6228u, Kind::scene, "HavePlayedEvent.Meet_FourCarpenter_ClearEvent"},
    {0x75b6f007u, Kind::scene, "HavePlayedEvent.Dm_FairyFountain_Nayru"},
    {0x7607c748u, Kind::scene, "HavePlayedEvent.Dm_DesertColossus_0000"},
    {0x778a19e4u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0100"},
    {0x77a28a9eu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0060"},
    {0x77dc0488u, Kind::world, "Get_StoneOfWater_GetRutoLetter"},
    {0x78525c68u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0063"},
    {0x78a420f6u, Kind::scene, "HavePlayedEvent.HyruleField_DoorOfTime_GetOcarinaOfTime"},
    {0x7be282fbu, Kind::scene, "HavePlayedEvent.Dm_Goron_0025"},
    {0x7d010dc8u, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0007"},
    {0x7d51f8ebu, Kind::scene, "HavePlayedEvent.Dm_DesertColossus_0040"},
    {0x7fa71be2u, Kind::scene, "HavePlayedEvent.Dm_LostWood_0021"},
    {0x816983e3u, Kind::scene, "HavePlayedEvent.Goto_ZoraRiver"},
    {0x81924fa3u, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0003"},
    {0x81f4c6b5u, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0020"},
    {0x82935a4bu, Kind::world, "MountainTrail_FairyRockBreak"},
    {0x843da2aau, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0170"},
    {0x86f8511au, Kind::world, "DeathMountainCrater_OpenTresureBox"},
    {0x87e9149du, Kind::world, "SacredForestMeadow_Field_WolfosDefeat_01"},
    {0x880a2efau, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_09"},
    {0x88163dffu, Kind::scene, "HavePlayedEvent.Dm_LonLon_0040"},
    {0x88bb5813u, Kind::world, "GerudoFortress_DestroyGerudoThief_Npc_Hylia_014_Adult"},
    {0x89c70062u, Kind::world, "GerudoFortress_WarpPoint01_ClearEvent"},  // player report 99
    {0x89fc39f9u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_07"},
    {0x8ab78984u, Kind::scene, "HavePlayedEvent.Dm_Goron_0000"},
    {0x8b591e04u, Kind::scene, "HavePlayedEvent.Goto_KakarikoWells"},
    {0x8bb76427u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0045"},  // Alex's play-test 2026-11-12 (issue 173)
    {0x8bb7f3ceu, Kind::world, "LakeHylia_secretHole_appearTreasureBox"},  // sync-holes sweep p3: the hole's timed-torch chest
    {0x8c9a392fu, Kind::scene, "HavePlayedEvent.Dm_HrlField_0080"},
    {0x8e15ffd6u, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0060"},
    {0x8f02a43bu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0162"},
    {0x8f360c8cu, Kind::world, "GerudoFortress_Saved_Npc_Hylia_014_Adult"},  // player report 99
    {0x8fa2608eu, Kind::scene, "HavePlayedEvent.Dm_FairyFountain_Power"},
    {0x9312137cu, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0030"},
    {0x97137664u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0070"},
    {0x98bf10c1u, Kind::scene, "HavePlayedEvent.HyruleField_Goto_HyruleCastle_Kaepora"},
    {0x992fb436u, Kind::owl, "HaveTalked_Special.Npc_Kaepora_DeathMountainTrail_Talk_Event2"},
    {0x9a400d41u, Kind::scene, "HavePlayedEvent.Dm_ZoraRiver_0005"},
    {0x9a60a460u, Kind::world, "KokiriForest_Meet_DekuTree_OpenDekuTreeMouth"},  // Alex's play-test 2026-11-12 (issue 173)
    {0x9b1b27d2u, Kind::world, "KokiriForest_LinkHouseDoor_Open"},  // Alex's play-test 2026-11-12 (issue 173)
    {0x9cc98b79u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0050"},
    {0x9dae4eb7u, Kind::scene, "HavePlayedEvent.SageOfFire_CityIn"},
    {0x9dfb0473u, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0045"},
    {0x9e1efba1u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Storm"},
    {0xa0c96073u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_08"},
    {0xa1d82e4fu, Kind::scene, "HavePlayedEvent.Dm_HrlField_0005"},
    {0xa1eb22e6u, Kind::world, "LostWood_Npc_Kokiri_Blocker"},
    // Zora's River waterfall, opened by Zelda's Lullaby (issue 61): the flow
    // StoneOfWater_WaterfallSplit sets it, then plays Dm_ZoraRiver_0010 (a
    // shared scene); Logic/ZoraRiver_Common_39bb opens the falls from it (and
    // from its _Adult twin, for the adult river).
    {0xa426db4bu, Kind::world, "Zorariver_TheWaterfallsplits_Adult"},
    {0xa49cb68cu, Kind::world, "JabJabOpenedMouth"},
    {0xa4b1efb9u, Kind::world, "GerudoFortress_WarpPoint04_ClearEvent"},  // player report 99
    {0xa5d8b51du, Kind::scene, "HavePlayedEvent.Dm_LonLon_0030"},
    {0xa61c116du, Kind::world, "GoronCity_LostWood_WallCrack_Broke"},
    {0xa66e1d49u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0120"},
    {0xa6b0c301u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0070"},
    {0xa7bb21fbu, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Spilit"},
    {0xa8bf4fddu, Kind::scene, "HavePlayedEvent.Dm_Graveyard_0010"},
    {0xa9413095u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_03"},
    {0xa9661432u, Kind::world, "GraveYard_Field_Flat_Dead"},
    {0xaa5f401au, Kind::scene, "HavePlayedEvent.Dm_Graveyard_0030"},
    {0xac5d3561u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Shine"},
    {0xadbfc26au, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0005"},
    {0xb307eda1u, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0030"},
    {0xb3585160u, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0010"},
    {0xb38319abu, Kind::scene, "HavePlayedEvent.Dm_ZoraFountain_0000"},
    {0xb416bd13u, Kind::owl, "HaveTalked_Special.Npc_Kaepora_DeathMountainTrail_Talk_Event1"},
    {0xb4fc61d8u, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0011"},
    {0xb5fbb015u, Kind::scene, "HavePlayedEvent.HyruleField_DoorOfTime_SendOff"},
    {0xb649379fu, Kind::scene, "HavePlayedEvent.Goto_HyruleCastle_EntryMarket"},
    {0xb68eb220u, Kind::scene, "HavePlayedEvent.Dm_LostWood_0015"},
    {0xb6df0bf3u, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0023"},
    {0xb85d902bu, Kind::scene, "HavePlayedEvent.Dm_HrlField_0040"},
    {0xb8cf4439u, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0025"},
    {0xb972f383u, Kind::scene, "HavePlayedEvent.Dm_ZoraFountain_0020"},
    {0xb9d7d709u, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0020"},
    {0xba23b4eeu, Kind::scene, "HavePlayedEvent.Dm_Goron_0020"},
    {0xbba5040bu, Kind::scene, "HavePlayedEvent.Dm_DesertColossus_0025"},
    {0xbca9167bu, Kind::scene, "HavePlayedEvent.SageOfWater_KingZora_IsMelted_Ice"},
    {0xbd081d54u, Kind::scene, "HavePlayedEvent.Dm_LostWood_0030"},
    {0xbdbf9ba5u, Kind::world, "KakarikoVillage_Gimmick_IsReDeadDestroyed"},
    {0xbee7359bu, Kind::scene, "HavePlayedEvent.Dm_HrlField_0030"},
    {0xbf9dfc7eu, Kind::scene, "HavePlayedEvent.Dm_Zora_0010"},
    {0xbfc69399u, Kind::talk, "HaveTalked_Npc_Kokiri_001_Shop_Child_PresentDekuShield"},  // Alex's play-test 2026-11-12 (issue 173)
    {0xc06dceb8u, Kind::scene, "HavePlayedEvent.Dm_Zora_0000"},
    {0xc2f17358u, Kind::scene, "HavePlayedEvent.Get_StoneOfWater_Complete"},
    {0xc3cc0e0eu, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0020"},
    {0xc416e4ecu, Kind::scene, "HavePlayedEvent.Get_StoneOfFire_Complete"},
    {0xc4c18138u, Kind::world, "Npc_Zora_011_IsRedIce"},
    {0xc4cef662u, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0070"},
    {0xc6724c2eu, Kind::world, "KokiriForest_Npc_Kokiri_Blocker"},
    {0xc9f273bau, Kind::world, "SageOfFire_Step01_DaruniaJr_BombHit"},
    {0xca320c10u, Kind::scene, "HavePlayedEvent.Dm_FairyFountain_Frore"},
    {0xca55fa8bu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0095"},
    {0xcb7ab930u, Kind::scene, "HavePlayedEvent.Dm_DeathMtCrater_0000_FromTop"},
    {0xccdeb2acu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0130"},
    {0xce759dddu, Kind::scene, "HavePlayedEvent.Dm_SacredForest_0000"},
    {0xcf7dad5cu, Kind::world, "GraveYard_RoyalFamilyTomb_Open"},
    {0xcfc0e03bu, Kind::world, "DesertColossus_Tbox_On"},
    {0xcff5a7dfu, Kind::scene, "HavePlayedEvent.SageOfFire_CityIn_CrackWall"},
    {0xd0c73a0cu, Kind::world, "Zorariver_BrokenRock_Broken"},
    {0xd0cc4702u, Kind::world, "GraveYard_Hylia_Dampe_002_Tombstone_Save"},
    {0xd21c4627u, Kind::scene, "HavePlayedEvent.KokiriForest_ArriveLostWood"},
    {0xd35d3f12u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0000"},
    {0xd3643df1u, Kind::scene, "HavePlayedEvent.Dm_Goron_0028"},
    {0xd4ef7853u, Kind::scene, "HavePlayedEvent.Dm_HrlField_0010"},
    {0xd55d9221u, Kind::world, "LonLonRanch_ClearBlockPuzzle"},
    {0xd711a296u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0150"},
    {0xd78d5af7u, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0155"},
    {0xdb8433f7u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Epona"},
    {0xdbb40c10u, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0050"},
    {0xdc0010f6u, Kind::world, "IsGet_SmallKey_GerudoFortress.SmallKey01"},  // player report 99
    {0xdcf49939u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Sun_05"},
    {0xe0fc0275u, Kind::scene, "HavePlayedEvent.Dm_LostWood_0025"},
    {0xe2c6b142u, Kind::scene, "HavePlayedEvent.Dm_Kakariko_0040"},
    {0xe2e01efdu, Kind::scene, "HavePlayedEvent.Dm_LostWood_0000_GoronCity"},
    {0xe36744cfu, Kind::scene, "HavePlayedEvent.Dm_FairyFountain_Wisdom"},
    {0xe389ac83u, Kind::owl, "HaveTalked_Special.Npc_Kaepora_DeathMountainTrail_Talk_Event46"},
    {0xe4938d0eu, Kind::scene, "HavePlayedEvent.HyruleCastle_Goto_HyruleCastle_MeetZelda"},  // the beds' dream world, above
    {0xe54e7505u, Kind::scene, "HavePlayedEvent.Dm_DeathMtTrail_0030"},
    {0xe563c15bu, Kind::scene, "HavePlayedEvent.Dm_LostWood_0040"},
    {0xe5dc5674u, Kind::world, "KokiriForest_Npc_Kokiri_007_Child_Blocker_00"},
    {0xe618c0f1u, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0050"},
    {0xe6a9843du, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Water"},
    {0xe7cfb651u, Kind::scene, "HavePlayedEvent.Dm_LakeHrl_0005"},
    {0xe819f010u, Kind::scene, "HavePlayedEvent.Dm_GerudoValley_0020"},
    {0xe88f015eu, Kind::scene, "HavePlayedEvent.Dm_Goron_0030"},
    {0xe8ec37e2u, Kind::scene, "HavePlayedEvent.KokiriForest_Get_StoneOfForest_Completed_Event"},
    {0xe93c9183u, Kind::world, "SacredForestMeadow_Field_WolfosDefeat_02"},
    {0xe9bffa9au, Kind::world, "GoronCity_CandleStickNearGoron_IsOn"},  // sync-holes sweep p3: the torch stays lit
    {0xea8d5887u, Kind::scene, "HavePlayedEvent.Dm_ZoraFountain_0040"},
    {0xebaec07fu, Kind::scene, "HavePlayedEvent.Dm_Kokiri_0140"},
    {0xed6f23f4u, Kind::world, "Gimmick_MagicBeanSoil_KokiriForest_LostWood"},
    {0xedfe9d87u, Kind::world, "GerudoFortress_DestroyGerudoThief_Npc_Hylia_016_Adult"},
    {0xee47df95u, Kind::scene, "HavePlayedEvent.Dm_MelodyGet_Time"},
    {0xee842b73u, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0022"},
    {0xeecaa92au, Kind::world, "KakarikoVillage_DeleteDummyLadder"},
    {0xef3af41eu, Kind::scene, "HavePlayedEvent.Get_StoneOfForest_GetSword"},
    {0xef6ebecfu, Kind::scene, "HavePlayedEvent.Dm_Gerudo_0021"},
    {0xef98d829u, Kind::scene, "HavePlayedEvent.KokiriForest_Meet_DekuTree_MeetDekuTree_01"},
    {0xf07a3be3u, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0030"},
    {0xf0fde374u, Kind::world, "KokiriForest_Npc_Kokiri_007_Child_Blocker"},
    {0xf13fb5a7u, Kind::world, "KakarikoVillage_GatheringTokenGold_CleanUp"},
    {0xf16a3d82u, Kind::world, "Zorariver_TheWaterfallsplits"},  // issue 61, above
    {0xf1826d42u, Kind::scene, "HavePlayedEvent.Dm_LonLon_0020"},
    {0xf1eb5977u, Kind::world, "GerudoFortress_IsAfterHelpCarpenter_Npc_Hylia_013_Adult"},  // player report 99
    {0xf23dea14u, Kind::world, "HrlField_IsGetRupeeFromTree"},  // sync-holes sweep p3: the tree's one rupee
    {0xf38be607u, Kind::scene, "HavePlayedEvent.Dm_Kakariko_0000"},
    {0xf495670cu, Kind::world, "GoronLargePot_isMoving"},
    {0xf5be8a94u, Kind::world, "Npc_Hylia_009_Child_IsStormSongPlayed"},
    {0xf66ceb94u, Kind::scene, "HavePlayedEvent.Dm_Goron_0045"},
    {0xf717e3dau, Kind::world, "GerudoFortress_IsAfterHelpCarpenter_Npc_Hylia_015_Adult"},  // player report 99
    {0xf84339cbu, Kind::scene, "HavePlayedEvent.Dm_DeathMtCrater_0010"},
    {0xfd1b310eu, Kind::world, "IsMalonAppear_HyruleCastleSecondTime"},
    {0xfd925132u, Kind::scene, "HavePlayedEvent.Dm_HrlCastle_0000"},
    {0xfed23f8bu, Kind::world, "Unlocked_ZoraDomain_01"},
});

bool EnvOff(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return false;
    }
    const bool off = std::string_view(value) == "0";
    std::free(value);
    return off;
#else
    const char* value = std::getenv(name);
    return value != nullptr && std::string_view(value) == "0";
#endif
}

} // namespace

std::span<const Flag> Flags() {
    return kFlags;
}

const Flag* Find(std::uint32_t hash) {
    const auto it = std::lower_bound(kFlags.begin(), kFlags.end(), hash,
                                     [](const Flag& f, std::uint32_t h) { return f.hash < h; });
    return it != kFlags.end() && it->hash == hash ? &*it : nullptr;
}

std::size_t Merge(std::optional<coop::host::SharedFlags>& shared, bool on) {
    if (!on) {
        return 0;
    }
    std::vector<coop::host::FlagKey> keys;
    if (shared) {
        keys = shared->keys();
    }
    const std::size_t before = shared ? shared->size() : 0;
    for (const Flag& f : kFlags) {
        keys.push_back(coop::host::FlagKey(f.hash, std::uint16_t{0}));
    }
    shared = coop::host::SharedFlags(std::move(keys));  // sorts, drops repeats
    return shared->size() - before;
}

namespace {

// Meet_DekuTree's steps in order; 0 for NotReady or a value we do not know.
int Rank(std::uint32_t v) {
    switch (v) {
    case quest::kReady:
        return 1;
    case quest::kStep01:
        return 2;
    case quest::kStep02:
        return 3;
    case quest::kStep03:
        return 4;
    case quest::kComplete:
        return 5;
    default:
        return 0;
    }
}

} // namespace

std::optional<std::uint32_t> QuestCatchUp(std::optional<std::uint32_t> step,
                                          std::optional<bool> mido_blocker,
                                          std::optional<bool> met_deku_tree) {
    if (!step || Rank(*step) == 0) {
        return std::nullopt;
    }
    std::uint32_t target = 0;
    if (met_deku_tree == true) {
        target = quest::kComplete;
    } else if (mido_blocker == false) {
        target = quest::kStep03;
    } else {
        return std::nullopt;
    }
    if (Rank(target) <= Rank(*step)) {
        return std::nullopt;
    }
    return target;
}

bool MidoBlockerMend(std::optional<std::uint32_t> step, std::optional<bool> mido_blocker,
                     std::optional<bool> met_deku_tree) {
    if (mido_blocker != true) {
        return false;  // already out of the way, or unread
    }
    return met_deku_tree == true || (step && Rank(*step) >= Rank(quest::kStep03));
}

bool DekuTreeMouthMend(std::optional<std::uint32_t> step, std::optional<bool> mouth) {
    return mouth == false && step == quest::kComplete;
}

namespace {

// Read from the romfs (GameDataList defaults; every EventTriggerSetGameDataBool
// in Event/EventFlow/*.bfevfl and TriggerGameDataSetBool* in Logic/*.ainb).
// Only flags that gate a path are here. Left out on purpose: the two
// IsMalonAppear flags and the Kokiri/Lost Woods blockers the area logic sets
// both ways; one-way flags that gate no path (the owl, Talon, talks, the light
// prelude, the Gerudo carpenters); and the scene flags: a "seen" kept over a
// fresh host save would spread to it and could skip a scene that gives an
// item there, while a scene seen 0 again only plays again.
constexpr std::array kOneWays = std::to_array<OneWay>({
    // Mido at the Deku Tree path (Npc_Kokiri_Mido_Child: his sword and shield talk).
    {quest::kMidoBlocker, Way::down, "KokiriForest_Npc_Kokiri_Mido_Child_Blocker"},
    // Adult Mido in the Lost Woods (SageOfForest: Saria's Song for him).
    {0x3b320c55u, Way::down, "KokiriForest_Npc_Kokiri_Mido_Adult_Blocker"},
    // The Kokiri at the forest exit (Npc_Kokiri_007_Child, once the Emerald is won).
    {0xe5dc5674u, Way::down, "KokiriForest_Npc_Kokiri_007_Child_Blocker_00"},
    // The Deku Tree's mouth (Dm_Kokiri_0075).
    {quest::kDekuTreeMouth, Way::up, "KokiriForest_Meet_DekuTree_OpenDekuTreeMouth"},
    // Link's house door (Dm_Kokiri_0045).
    {0x9b1b27d2u, Way::up, "KokiriForest_LinkHouseDoor_Open"},
    // The royal tomb (Dm_Graveyard_0010, Zelda's Lullaby on the Triforce).
    {0xcf7dad5cu, Way::up, "GraveYard_RoyalFamilyTomb_Open"},
    {0x3eac8adau, Way::up, "GraveYard_RoyalFamilyTomb_Breaked"},
    // Its Keese room's shutters (RoyalFamilyTomb_00_EnemyAnnihilation_Clear).
    {0x042c604bu, Way::up, "RoyalFamilyTomb_Room00_Cleared"},
    // Zora's River waterfall (Dm_ZoraRiver_0010, Get_StoneOfWater); the adult
    // one has no writer in flows or logic and is only ever read.
    {0xf16a3d82u, Way::up, "Zorariver_TheWaterfallsplits"},
    {0xa426db4bu, Way::up, "Zorariver_TheWaterfallsplits_Adult"},
    // Jabu-Jabu's mouth (no writer in flows or logic; only ever read).
    {0xa49cb68cu, Way::up, "JabJabOpenedMouth"},
    // Kakariko's well drained (Dm_Kakariko_0050, the windmill man's talk).
    {0x61960b30u, Way::up, "KakarikoVillage_Npc_Hylia_009_Child_DeleteWaterPlane"},
    {0xeecaa92au, Way::up, "KakarikoVillage_DeleteDummyLadder"},
    {0xf5be8a94u, Way::up, "Npc_Hylia_009_Child_IsStormSongPlayed"},
    // The Death Mountain gate (Dm_Kakariko_0010, the guard's talk).
    {0x19898d14u, Way::up, "Npc_Hylia_Soldier_003_GateOpen"},
    // Lake Hylia after the Water Temple (Dm_SY_BancChange_EscapeDungeon).
    {0x503a54cfu, Way::up, "SageOfWater_Icedelete"},
    // Census of the overworld flags (0.15.2): doors, walls and rocks opened once.
    {0x48e3cec0u, Way::up, "DarniaDoor_Opened"},
    {0x56f40096u, Way::up, "SageOfFire_Step02_DoorOpen"},
    {0xa61c116du, Way::up, "GoronCity_LostWood_WallCrack_Broke"},
    {0x82935a4bu, Way::up, "MountainTrail_FairyRockBreak"},
    {0x17750982u, Way::up, "WallCrack_Broke_DesertColossus_FairyFountain"},
    {0xd0c73a0cu, Way::up, "Zorariver_BrokenRock_Broken"},
    {0x0d333dbau, Way::up, "Gerudo_phantomdesert_gate"},
    // The gravestone Dampe's grave hides under. Its graph writes 0 while the stone is still
    // being put back at a load, then 1: that 0 must not reach the other games.
    {0xd0cc4702u, Way::up, "GraveYard_Hylia_Dampe_002_Tombstone_Save"},
});

bool MidoDue(std::optional<std::uint32_t> step, std::optional<bool> now, std::optional<bool> met_deku_tree) {
    return MidoBlockerMend(step, now, met_deku_tree);
}

bool MouthDue(std::optional<std::uint32_t> step, std::optional<bool> now, std::optional<bool>) {
    return DekuTreeMouthMend(step, now);
}

constexpr std::array<Mend, kMends> kMendList{{
    {quest::kMidoBlocker, false, "Mido's blocker was 1 in a game past him", MidoDue},
    {quest::kDekuTreeMouth, true, "the Deku Tree's mouth was shut in a game whose quest is Complete", MouthDue},
}};

} // namespace

std::span<const OneWay> OneWays() {
    return kOneWays;
}

std::span<const Mend, kMends> Mends() {
    return kMendList;
}

bool ZeldaMetMend(std::optional<bool> last_scene, std::optional<bool> met) {
    return last_scene == true && met == false;
}

bool NaviGuideMend(bool in_session, std::optional<bool> arrival, std::optional<bool> guide) {
    return in_session && arrival == true && guide == false;
}

bool RutoMetMend(std::optional<bool> hole_open, std::optional<std::uint32_t> step, std::optional<bool> met) {
    // Get_StoneOfWater from the step the meeting sets: Step10, 11, 12, 13, 13_01, 14, Complete.
    constexpr std::array<std::uint32_t, 7> kFromMeeting{0x0be69809u, 0x02428c32u, 0xc25a29d8u,
                                                        0x2f0ed242u, 0xa6447454u, 0x84be6ff1u,
                                                        0x4c0a63f4u};
    return hole_open == true && met == false && step &&
           std::find(kFromMeeting.begin(), kFromMeeting.end(), *step) != kFromMeeting.end();
}

bool MegStartMend(std::string_view scene, std::optional<bool> started, std::optional<bool> beaten,
                  std::optional<bool> played, bool start_waits) {
    return scene == meg::kScene && started == true && beaten == false && played == false && !start_waits;
}

namespace {

// Row 145, read from the romfs (coop_story.h StepFloor): Ready to Step06 of
// Get_StoneOfWater = the letter mends' list of steps King Zora waits at,
// after NotReady (one list for both, game_items.hpp letters::kKingWaits).
namespace letters = ::coop::host::letters;
constexpr auto kZoraBack = std::span<const std::uint32_t>(letters::kKingWaits).subspan(1);
constexpr std::array<std::uint32_t, 1> kWaterBack{0x21d6fa38u};  // Step06
constexpr std::array<StepFloor, kStepFloors> kStepFloorList{{
    {0x5bca02a6u,         // Step_Get_StoneOfWater
     letters::kKingRead,  // HavePlayedEvent.Dm_Zora_0010: King Zora read Ruto's Letter and stepped aside
     letters::kKingMoved[0],  // Step07
     kZoraBack, "King Zora was back in front of the fountain after he read Ruto's Letter"},
    // SageOfWater: WaterTemple_Arrival writes Step06 only, so that is the one
    // step raised from. Highest first.
    {0x560a64afu,  // Step_SageOfWater
     0x4a9f3392u,  // HavePlayedEvent.Demo_SageOfWater_BossDefeat (SageOfWater_BossDefeat sets Step08)
     0xa594ed54u,  // Step08
     kWaterBack, "the Water Temple door set SageOfWater back after Morpha was beaten", 5},
    {0x560a64afu,
     0x713abc8fu,  // HavePlayedEvent.Demo_SageOfWater_BossAppears (SageOfWater_BossAppears sets Step07_2)
     0xb6355e0cu,  // Step07_2
     kWaterBack, "the Water Temple door set SageOfWater back after Morpha's intro", 5},
    {0x560a64afu,
     0x8341428au,  // WaterTemple_DarkLink_Death (Room 22's logic sets Step07_1 at his death)
     0x23c23c52u,  // Step07_1
     kWaterBack, "the Water Temple door set SageOfWater back after Dark Link (Room 23 shut)"},
    {0x560a64afu,
     0xb8226750u,  // HavePlayedEvent.Demo_WaterTemple_MeetAgainRutoEvent (WaterTemple_RutoDemo sets Step07)
     0xee867c27u,  // Step07
     kWaterBack, "the Water Temple door set SageOfWater back after Ruto's scene in the temple"},
}};

} // namespace

std::span<const StepFloor, kStepFloors> StepFloors() {
    return kStepFloorList;
}

std::optional<std::uint32_t> StepFloorDue(const StepFloor& floor, std::optional<std::uint32_t> step,
                                          std::optional<bool> proof, bool boss_moved) {
    if (boss_moved && floor.boss >= 0) return std::nullopt;  // fought behind another dungeon's door
    if (proof != true || !step) return std::nullopt;
    if (std::find(floor.back.begin(), floor.back.end(), *step) == floor.back.end()) return std::nullopt;
    return floor.floor;
}

namespace {
#include "coop_story_effects.inc"
} // namespace

std::span<const Effect> Effects() {
    return kEffects;
}

namespace {
// Saria's gift (rows 195/204): the setting and both scenes it plays.
constexpr std::uint32_t kSariaPlayed[] = {
    0xd21c4627u,  // HavePlayedEvent.KokiriForest_ArriveLostWood
    0xd711a296u,  // HavePlayedEvent.Dm_Kokiri_0150
    0xd78d5af7u,  // HavePlayedEvent.Dm_Kokiri_0155
};
constexpr std::uint32_t kOcarinaHeld[] = {
    0xb7df60f1u,  // PouchData.Item_Ocarina_Fairy.StockNum
    0x54e2a3d1u,  // PouchData.Item_Ocarina_Time.StockNum
};
// The Ocarina of Time (DoorOfTime flow, entry DoorOfTime_GetOcarinaOfTime): its pouch get is in the setting's own
// flow and the setting is not co-watched, but its played flag is a shared story flag: one that came in before the
// item (a getter cut off mid-scene) took the scene from a game with no Ocarina of Time.
constexpr std::uint32_t kTimePlayed[] = {
    0x78a420f6u,  // HavePlayedEvent.HyruleField_DoorOfTime_GetOcarinaOfTime
};
constexpr std::uint32_t kTimeHeld[] = {
    0x54e2a3d1u,  // PouchData.Item_Ocarina_Time.StockNum
};
constexpr Gift kGifts[] = {
    {kSariaPlayed, 0xb7df60f1u, kOcarinaHeld, "Item_Ocarina_Fairy", "Saria's gift on the bridge", true,
     "LW Gift from Saria"},
    {kTimePlayed, 0x54e2a3d1u, kTimeHeld, "Item_Ocarina_Time", "the Ocarina of Time in the moat", false,
     "HF Ocarina of Time Item"},
};
std::atomic<std::uint32_t> g_gifts_shuffled{0};  // bit i: Gifts()[i] is shuffled (row 237)
} // namespace

void SetGiftShuffled(std::size_t gift, bool shuffled) {
    if (gift >= kGiftsMax) return;
    const std::uint32_t bit = 1u << gift;
    if (shuffled) {
        g_gifts_shuffled.fetch_or(bit, std::memory_order_relaxed);
    } else {
        g_gifts_shuffled.fetch_and(~bit, std::memory_order_relaxed);
    }
}

bool GiftShuffled(std::size_t gift) {
    return gift < kGiftsMax && (g_gifts_shuffled.load(std::memory_order_relaxed) & (1u << gift)) != 0;
}

bool GiftKeepsVanilla(std::optional<std::string_view> placement) {
    return !placement || *placement == "Ocarina";
}

std::span<const Gift> Gifts() {
    return kGifts;
}

std::optional<std::size_t> GiftOf(std::uint32_t hash) {
    for (std::size_t i = 0; i < std::size(kGifts); ++i) {
        for (const std::uint32_t p : kGifts[i].played) {
            if (p == hash) return i;
        }
    }
    return std::nullopt;
}

bool GiftHolds(std::uint32_t hash, const std::array<bool, kGiftsMax>& held) {
    const auto i = GiftOf(hash);
    return i && *i < kGiftsMax && !held[*i] && !GiftShuffled(*i);
}

EffectsGiven::Verdict EffectsGiven::Take(const Effect& due) {
    const auto has = [&](const std::vector<std::uint32_t>& v) {
        return std::find(v.begin(), v.end(), due.flag) != v.end();
    };
    if (!has(given_)) {
        return Verdict::give;  // recorded by Given() once set
    }
    if (has(said_)) {
        return Verdict::quiet;
    }
    said_.push_back(due.flag);
    return Verdict::set_back;
}

void EffectsGiven::Given(const Effect& due) {
    if (std::find(given_.begin(), given_.end(), due.flag) == given_.end()) given_.push_back(due.flag);
}

void EffectsGiven::NewLoad() {
    given_.clear();
    said_.clear();
}

bool On() {
    return !EnvOff("LICHII_COOP_STORY");
}

void AddShared(std::optional<coop::host::SharedFlags>& shared) {
    const bool on = On();
    const std::size_t added = Merge(shared, on);
#ifdef LICHII_COOP
    LOG_INFO(Core, "coop: story: sharing {} story flags{}", added,
             on ? "" : " (off: LICHII_COOP_STORY=0)");
#else
    (void)added;
#endif
}

} // namespace CoopStory
