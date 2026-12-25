// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_dungeon.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_event_result.h"  // row 98(2): which held gimmick events are class live

#ifdef LICHII_COOP
#include "common/logging.h"
#endif

namespace CoopDungeon {
namespace {

// Read from the game's romfs (Logic/*.ainb, AI/*.ainb, Event/EventFlow) with
// the names matched against GameData/GameDataList (Bool and Int tables,
// ResetTypeValue 8). Hash = Murmur3 x86 32, seed 0, of the name.
// Also every saved `HavePlayedEvent.<event>` of a room gimmick event that a
// dungeon placement asks for (RequestEventName of an EventRequestActor, and
// the shutters' ShutterEvent, NomralEvent, OpenChainEvent and
// OpenChainShutterEvent; Banc/<Dungeon>/*.bcett.byml). An event that has
// played is the game's own record that a room's gimmick ran (the Deku Tree's
// falling ladder, issue 129); the room logic's boot-up nodes
// (ActorLogicBootUpActorIsFirstOnEventTrigger) most likely read it to put the
// room in its end state (inferred from the graphs, not seen in a run).
// Left out (docs/dungeon.md): story scenes, bosses, Navi, talks, the shared
// Common_ door events, the generic Dm_/Demo_ scenes, camera shots that are no
// one room's state (FocusOnGimmick_Basic, the Ganon's Castle barrier looks),
// and one-way rides that would leave a player on the wrong side (the Shadow
// Temple boat, the Forest Temple's room spins).
// Left out on purpose (issue 148): flags that say where ONE player is in a
// boss fight, not what the group has done. Shared, they shut the boss door on
// a player who is still outside it, and the join snapshot gives them back
// after every reload (player test, Deku Tree: both players locked out).
//   InsideTheDekuTree_BossArea_ShutIn, InsideTheDekuTree_BossArea_ChangeENVForBoss,
//   ShadowTemple_Level_StartBossBattle, InsideGanonCastle_IsEnterBossRoom,
//   DodongoCavern_BossGroundChange, FireTemple_BossGroundChange (the arena's
//   floor, warp and heart container after the boss's death: each game's own death sets it, and the beaten set
//   gives it to a game that did not see the death, coop_boss_beaten.inc).
//   IsChainLockDoorOpen.4569037702968299446 and ...14259177240930796551, Ganondorf's door
//   (Obj_InsideGanonCastle_SwitchShutter_A_03) in his castle and in the boss rush (DreamWorld): the event
//   that takes its chain off also carries the player in and plays his intro
//   (Common_Dungeon_OpenDoorChainLock_UnlockGanonBossRoomMoveTo0, the door's OpenChainEvent and OpenChainShutterEvent). With the
//   chain gone the door asks the plain walk-through, and the lattice right behind it stays shut (its LockPlusZ is
//   constant true in Logic/DungeonSwitchShutterBossWithChainLockSet_15e6 there), so whoever finds the chain gone never
//   gets in. Every other boss door's chain event is a plain walk-through: their Bools stay shared (IsOwnLock).
// The boss beaten (..._Boss_Defeat and the heart container) and a boss door's
// lock opened with the boss key (ForestTemple_BossRoom_LockOpne) stay shared.
// Left out too, but not in the list below (an own fight sets it for good): ForestTemple_SageOfForest_BossAppearance,
// Phantom Ganon's appear flag, as King Dodongo's and Volvagia's Enemy_DungeonBoss_*_BossAppear. The boss room reads
// it to make the boss; shared, the second player's room made him before that player's own appear event. A save that
// got it from another player: CoopBoss::StaleBossFlags (kAppearMends).
constexpr bool IsGanondorfDoor(std::uint32_t flag) {  // the two Bools above, in kLockDoorFlags and kLockDoors
    return flag == 0x41d7e4ce || flag == 0x1f3d2692;
}
constexpr std::array<std::string_view, 8> kNotShared{
    "InsideTheDekuTree_BossArea_ShutIn", "InsideTheDekuTree_BossArea_ChangeENVForBoss",
    "ShadowTemple_Level_StartBossBattle", "InsideGanonCastle_IsEnterBossRoom",
    "DodongoCavern_BossGroundChange", "FireTemple_BossGroundChange",
    "IsChainLockDoorOpen.4569037702968299446", "IsChainLockDoorOpen.14259177240930796551"};

// Also left out (issue 149): records of one player's failed or reset try that
// a room graph sets (InsideTheDekuTree_RoomK_Failure, the Scrub Brothers' wrong
// order; FireTemple_Room08/10/13_SwitchWasReset;
// InsideGanonCastle_Dungeon_Room08_CandleWasReset). Shared, one player's
// failure would reach another in the middle of their own try. Nothing in the
// romfs or main reads them (Room10's is read but never written), so leaving
// them out cannot strand a switch. The solve itself
// (InsideTheDekuTree_RoomK_Cleared, ..._EnemyScrubDekuDestroy_003) is shared,
// and so are _001/_002 (each set once when a lone scrub is beaten).
// Also left out (forest-temple-b, player report #108): where ONE player's Link
// stands. Each is set true and false by its room graph's two Player-layer
// areas and read only by that player's own event, by no room graph:
//   ForestTemple_IsLeftOfTimeBLock (Room 02's Song of Time block, and the Fire
//     Temple Room 11 and Hiding Hole 23 copies of that graph; read by the
//     block's song event, Event/EventFlow/ForestTemple_Gimmick),
//   ForestTemple_IsInFallingCeilingRoom (Room 15; read by DmF_SY_FallDown).
// Shared, another player's event would take our Link's side or room. The
// block's own state (Foresttemple_SongOfTimeBlock_A_01_Disappearance, read by
// HoldGameDataGetBoolSimple with UpdateOnce false, so live) stays shared.
// The same kind in every dungeon (forest-temple-a sweep of the romfs room graphs: each set true AND false by
// its graph's area or sensor nodes, so it says where one player's Link, or that player's Ruto, is; a graph that
// reads it reads our own Link's place): Bottom of the Well Room 01 InTheCenter/Diving/ReturnArea, Room 09
// NearRock; Dodongo's Cavern Room05_NearTreasureBox, Room10_PlayerOutOfRoom (read by Dm_DodongoCave_0010);
// Fire Temple Room04/Room12_IsAtCorrectArea; Forest Temple Room08_ClimbIvy_Near; Gerudo Training Ground
// Room03/Room08_InSecretRoom; Jabu-Jabu Room09/Room12_TBoxNearRuto, Room14_IsNearGimmick,
// Room14_PlayerIsUnder, Room18_IsInHiddenArea; Deku Tree RoomA_NearScaffold; Shadow Temple Room_09_Away,
// Room_13_PlayerPosCheck; Spirit Temple Room 02 PlayerPosChange1/1_2/2/2_2, Room16_PlayerPosCheck; Water
// Temple Room00_Switch_NearThePlatform/NearTheShutter; Ice Cavern Room01Demo_Far. Room state that a graph also
// sets both ways (switches, fires, air walls, lifts) stays shared.
// The same kind in Jabu-Jabu, found by the followers audit (Logic/InsideJabuJabuBelly_*):
//   Room07_StepSwitch_Ruto, _Clear_OnlyRuto (Room_07_Prefab_ea32: Ruto in the first switch's area; read by that room's
//     own solve sound and its event), RutoReaction_04, _17 (Room 02), _12, _15 (Room 07), _25 (Room 14): Ruto in an
//     area, read only by her own AI; Ruto_IsChangeMassScale (Common_d8d9): our Link in an area, read only by her actor.
//   Insidejabujabu_Room7_01_Cleared (Room_07_Prefab_ea32): not a "cleared" record but the first switch's held state.
//     It is set true while the switch's OnState holds, false by its OffState, and the gate's lock is its inverse.
// Shared, a game that loaded the room with its own switch up, or its Ruto not there yet, wrote the 0 back over the game
// where Ruto sat on the switch, and that gate shut with her still on it. Now the press itself crosses:
// the switch share (coop_room_objects.cpp kSwitchPlugs) holds the other games' switch, and so their flag. That the gate
// was opened once stays shared: Insidejabujabu_Gimmick_Room7Event.
// The Water Temple's Dark Link rooms (room survey, 2026-11-21): the event WaterTemple_DarkLink_DoorMovement sets
// WaterTemple_Room23_DeleteBackRoom / _DeleteFrontRoom / _ResetDeletedRoom, WaterTemple_SwitchDarkLinkDome and
// WaterTemple_Room22_CreateDome true then false while ONE player passes the room 22/23 doors, and the room graph
// WaterTemple_Map_Room_22 hides and shows the rooms and makes or deletes the dome (Land_WaterTemple_DarkLinkDome_A_01,
// its water plane) live from them: shared, another player in those rooms could have the floor or the room taken
// from under them. Each player's own passage, so left out.
// The Shadow Temple's ShadowTemple_Level_PaddelShip_Elevator_AbyssTriggered (room survey): set true and false by
// the lifts' ActorLogicUpDownLift.IsCrushPlayer (Obj_ShadowTemple_MoveFloor_A_03 / _A_04): "a lift crushed this
// player". The boat's graph feeds it to the boat's IsSinking and RespawnTrigger: shared, one player crushed could
// sink or reset another's boat ride. Left out.
constexpr std::array kFlags = std::to_array<Flag>({
    {0xfff1ad87, false, "BottomOfTheWell_BubbleAppear"},
    {0x0b5b3b0c, false, "BottomOfTheWell_CoffinRoomCheck"},
    {0x1215a1d0, false, "BottomOfTheWell_Level_Room_00_A_Clear"},
    {0x0470c37e, false, "BottomOfTheWell_Level_Room_01_C_Clear"},
    {0xef559f85, false, "BottomOfTheWell_Level_Room_02_BurnedAny"},
    {0x400e7348, false, "BottomOfTheWell_Level_Room_02_BurnedGimmick"},
    {0xc8929a3f, false, "BottomOfTheWell_Level_Room_03_Coffin_Open"},
    {0x136909af, false, "BottomOfTheWell_Level_Room_03_Get_Key"},
    {0x8028323f, false, "BottomOfTheWell_Level_Room_03_Get_SmallKey"},
    {0xf14a8758, false, "BottomOfTheWell_Level_Room_06_A_Clear"},
    {0x71e13575, false, "BottomOfTheWell_Level_Room_06_Boss_Appear"},
    {0xf2a863c4, false, "BottomOfTheWell_Level_Room_06_Boss_Defeat"},
    {0xdd8ded5b, false, "BottomOfTheWell_Level_Room_08_A_Clear"},
    {0xb908017d, false, "BottomOfTheWell_Level_Room_08_ShutterOpen"},
    {0x05fc1b60, false, "BottomOfTheWell_Level_Room_09_A_Clear"},
    {0x74b2b996, false, "BottomOfTheWell_Level_Room_09_A_SilverRupee_GetAll"},
    {0x5e784b3b, false, "BottomOfTheWell_Level_Room_09_Arrival"},
    {0xbb057cea, true, "BottomOfTheWell_Level_Room_09_ArrivalTime"},
    {0xb561f527, false, "BottomOfTheWell_Level_Room_09_GetMap"},
    {0x230e55c8, false, "BottomOfTheWell_Level_Room_09_RockDestoryed_01"},
    {0x25d342b9, false, "BottomOfTheWell_Level_Room_09_RockDestoryed_02"},
    {0x1f4810d0, false, "BottomOfTheWell_Level_Room_09_RockDestoryed_03"},
    {0x73e09d83, false, "BottomOfTheWell_Level_Room_09_SilverToken_Appear"},
    {0x2a00682a, false, "BottomOfTheWell_Level_Room_11_A_Clear"},
    {0xb8daefc7, false, "BottomOfTheWell_Room07_UnLock"},
    {0x7a8ac442, false, "BottomOfTheWell_Room_01_Blow_Ocarina"},
    {0x82ae3628, false, "BottomOfTheWell_Room_01_StopWater"},
    {0x5d3edb04, false, "BottomOfTheWell_Room_01_WaterLevel_Down"},
    {0xe572e22a, false, "DodongoCavern_AmosStatue_01"},
    {0x6e506199, false, "DodongoCavern_AmosStatue_02"},
    {0xef3e4e35, false, "DodongoCavern_AmosStatue_03"},
    {0xab6fe0d2, false, "DodongoCavern_AppearLizalfos_1F"},
    {0xaf24307b, false, "DodongoCavern_AppearLizalfos_2F"},
    {0x92b110e6, false, "DodongoCavern_BlastedLeftEye"},
    {0x4088069a, false, "DodongoCavern_BlastedRightEye"},
    {0x67b834a5, false, "DodongoCavern_CandleStick"},
    {0x8d6783cd, false, "DodongoCavern_Lizalfos_C_Dead"},
    {0x317d56a8, false, "DodongoCavern_Lizalfos_D_Dead"},
    {0x22f710a6, true, "DodongoCavern_MovableBox_01Num"},
    {0x5d3e64ca, true, "DodongoCavern_MovableBox_02Num"},
    {0x6457d60b, false, "DodongoCavern_Room01_ReadStoneTablet"},
    {0x94fcf42f, false, "DodongoCavern_Room01_ReadStoneTablet2"},
    {0x4b640f7e, false, "DodongoCavern_Room02_EventFinish"},
    {0xc03c59ca, false, "DodongoCavern_Room02_StepSwitchOnPlayer"},
    {0x4bf8ba8a, false, "DodongoCavern_Room13_MovableBox"},
    {0x6e5f3718, false, "DodongoCavern_Room19_EventFinish"},
    {0x940530ab, false, "DodongoCavern_Room19_MovableBox"},
    {0xb7bf9435, false, "DodongoCavern_Room19_MovableBox_Second"},
    {0xd4aaebc5, false, "DodongoCavern_Room19_StepSwitchOnPlayer"},
    {0xcf5e43e4, false, "DodongoCavern_StepSwitch_01"},
    {0x03061f09, false, "DodongoCavern_StepSwitch_02"},
    {0x0e57bc50, false, "DodongoCavern_StepSwitch_03"},
    {0x9573135d, false, "DodongoCavern_StepSwitch_04"},
    {0x0fd4f9c9, false, "DodongoCavern_StepSwitch_05"},
    {0x8b93edf9, false, "DungeonInfo.DodongoCavern.IsGetCompass"},
    {0xb72d73df, false, "DungeonInfo.FireTemple.IsGetBossKey"},
    {0x0aa068b6, false, "DungeonInfo.FireTemple.IsGetCompass"},
    {0x5b3ac0ba, false, "DungeonInfo.FireTemple.IsGetMap"},
    {0x2e82c8fe, false, "DungeonInfo.WaterTemple.IsGetCompass"},
    {0x97544956, false, "FireTemple_ArrivePlayer_01"},
    {0xf04678a7, false, "FireTemple_ArrivePlayer_02"},
    {0xdde4e2a0, false, "FireTemple_BootStepSwitch_03"},
    {0x28aa6045, false, "FireTemple_BreakSlipPillar_02"},
    {0x7252b434, false, "FireTemple_ClearFlameWllGimmick_01"},
    {0x5886444c, false, "FireTemple_ClearFlameWllGimmick_02"},
    {0x8b063687, false, "FireTemple_DoorOpen_02"},
    {0x0a3d6571, false, "FireTemple_DoorOpen_05"},
    {0x15d94b2b, false, "FireTemple_DropMovableBox_01"},
    {0xd2826d60, false, "FireTemple_DropMovableBox_02"},
    {0xfbd13f41, false, "FireTemple_DropMovableBox_03"},
    {0x44c14aa9, true, "FireTemple_DropMovableBox_03Num"},
    {0xb4c03972, false, "FireTemple_DropMovableBox_04"},
    {0x80f73122, false, "FireTemple_DropPillar_01"},
    {0xa3a364bd, false, "FireTemple_DropPillar_02"},
    {0xedb96a4c, false, "FireTemple_DropPillar_03"},
    {0xfde7f2be, false, "FireTemple_FireStair_First_WasOn"},
    {0x44e03b0d, false, "FireTemple_FireStair_Second_WasOn"},
    {0x3417126d, false, "FireTemple_FlameWallGimmick_Clear"},
    {0x66f8c7f6, false, "FireTemple_GetDungeonMap"},
    {0xfb8ea8ca, false, "FireTemple_GetHammer"},
    {0x57771bbd, false, "FireTemple_GetSmallKey_01"},
    {0xf6544fd0, false, "FireTemple_GetSmallKey_02"},
    {0x6669c4eb, false, "FireTemple_GetSmallKey_03"},
    {0x24ef10ff, false, "FireTemple_GetSmallKey_04"},
    {0xbe0be4f3, false, "FireTemple_GetSmallKey_05"},
    {0xf37fa0b2, false, "FireTemple_GetSmallKey_06"},
    {0x49ee141a, false, "FireTemple_GetSmallKey_07"},
    {0x7ba3c368, false, "FireTemple_GetSmallKey_08"},
    {0x8f62d9dc, false, "FireTemple_HitEyeSwitch_01"},
    {0xc3ca3f84, false, "FireTemple_Room01_BubbleRedSwitching00"},
    {0x86a82742, false, "FireTemple_Room01_BubbleRedSwitching01"},
    {0x84fb89f9, false, "FireTemple_Room01_BubbleRedSwitching02"},
    {0xaf902eae, false, "FireTemple_Room01_BubbleRedSwitching03"},
    {0xbf0471e1, false, "FireTemple_Room01_BubbleRedSwitching04"},
    {0x9f078a07, false, "FireTemple_Room01_BubbleRedSwitching08"},
    {0xacbae45f, false, "FireTemple_Room02_CreateChain"},
    {0xbded4a86, false, "FireTemple_Room03_EventHasPlayed"},
    {0x1c797129, false, "FireTemple_Room03_FlareDancerisDead"},
    {0xa86ced5e, false, "FireTemple_Room04_CloserFireOn"},
    {0xaf91e6ce, false, "FireTemple_Room04_FurtherFireOn"},
    {0x16ca2911, false, "FireTemple_Room04_GimmickClear"},
    {0x92fa4e64, false, "FireTemple_Room04_SwitchHit"},
    {0x90428ea7, true, "FireTemple_Room04_SwitchMovableBoxRecreatePosition"},
    {0x8eea0cd9, false, "FireTemple_Room06_ShutterOpen"},
    {0x9941be6e, false, "FireTemple_Room08_BubbleRedSwitching"},
    {0xa4dd105e, false, "FireTemple_Room08_SwitchPushed"},
    {0xf51711a7, false, "FireTemple_Room08_TBox_isOpen"},
    {0x2f7b8a92, false, "FireTemple_Room10_KeeseDead_01"},
    {0x892a4a5b, false, "FireTemple_Room10_KeeseDead_02"},
    {0xce689a86, false, "FireTemple_Room10_StepSwitchOnLink"},
    {0xace2d059, false, "FireTemple_Room10_SwitchWasOn"},
    {0xd701bad4, false, "FireTemple_Room11_EnteredFromUpperStair"},
    {0xf4381f3f, false, "FireTemple_Room12_CloserFireOn"},
    {0xa6cd88e5, false, "FireTemple_Room12_DeleteAirWall"},
    {0x2f8636c8, false, "FireTemple_Room12_FurtherFireOn"},
    {0x607500aa, false, "FireTemple_Room12_GimmickClear"},
    {0xc25ca6e0, false, "FireTemple_Room12_SwitchHit"},
    {0x403407e5, false, "FireTemple_Room13_FireOn"},
    {0xb3dcce20, false, "FireTemple_Room14_AirWallEnemyMove00"},
    {0x6a0df9b3, false, "FireTemple_Room14_AirWallEnemyMove01"},
    {0x19b1cd6a, false, "FireTemple_Room14_AirWallEnemyMove02"},
    {0x1d0175cb, false, "FireTemple_Room14_AirWallEnemyMove03"},
    {0x2705bc68, false, "FireTemple_Room14_AirWallEnemyMove04"},
    {0x52c99edc, false, "FireTemple_Room14_HammmerStair_Complete"},
    {0x219ef643, false, "FireTemple_Room16_DoorOpen"},
    {0x8dbcd83b, false, "FireTemple_Room16_HavePlayedDemoRigh"},
    {0x9452179c, false, "FireTemple_Room16_MainBubblesActive"},
    {0x3cc08f3c, false, "FireTemple_Room18_HammerSlipPillarIsDead"},
    {0x58b5a698, false, "FireTemple_Room24_ActivateFire"},
    {0xcbcbc9b8, false, "FireTemple_Room24_EventHasPlayed"},
    {0x6840e510, false, "FireTemple_Room24_FlareDancerisDead"},
    {0x3e408344, false, "FireTemple_Room24_SteppedonBlock"},
    {0xde9e2dc2, false, "ForestTemple_After_Appearance_TreasureChest"},
    {0x3b1c719b, false, "ForestTemple_AmyPuzzleBoxCleard"},
    {0xb4efc381, false, "ForestTemple_BossRoom_LockOpne"},
    {0x77f23401, false, "ForestTemple_Clear_MovableBox_Shortcut"},
    {0x93ac8a38, false, "ForestTemple_DefeatAmy"},
    {0x55e84841, false, "ForestTemple_DefeatBeth"},
    {0xc880790d, false, "ForestTemple_DefeatJoe"},
    {0x53a6cb87, false, "ForestTemple_DefeatMeg"},
    {0x170d5f03, false, "ForestTemple_Elevator_BeforeDm0010"},
    {0xaeac59d4, false, "ForestTemple_Ghost_Appear_Block"},
    {0x5a9f90e7, false, "ForestTemple_HidingHole23_TimeBlockOFF"},
    {0x6dc517d4, false, "ForestTemple_InRoom11_AfterGetBow"},
    {0x24e06e44, false, "ForestTemple_Level_Room_06_PressedEyeball"},
    {0xaa9dc048, false, "ForestTemple_Level_Room_08_IN"},
    {0xf07bad26, false, "ForestTemple_Level_Room_21_Clear"},
    {0x5a52cb64, false, "ForestTemple_MegBattleStart"},
    {0xd23fb33d, true, "ForestTemple_MovableBox_1F_ClearPosNum"},
    {0xc5c91c64, true, "ForestTemple_MovableBox_2F_ClearPosNum"},
    {0xdaf141e8, false, "ForestTemple_Room00_GetSmallKey"},
    {0x1e0ce831, false, "ForestTemple_Room02_GoldEyeSwitch_On"},
    {0x2391e5b0, false, "ForestTemple_Room02_In"},
    {0x18fd0712, false, "ForestTemple_Room02_TimeBlock"},
    {0x843ee5d3, false, "ForestTemple_Room05_LockOpne"},
    {0x3fde3897, false, "ForestTemple_Room06_Cleard"},
    {0x5707a8e6, false, "ForestTemple_Room06_GetBow"},
    {0xa31db95b, false, "ForestTemple_Room06_GetSmallKey"},
    {0x0dde6c11, false, "ForestTemple_Room06_PoisonBogOff"},
    {0xaf08e9c4, false, "ForestTemple_Room07_ChangeWaterLevelActor"},
    {0xeb6e7c9e, false, "ForestTemple_Room07_Cleard"},
    {0x96df27f9, false, "ForestTemple_Room07_FootArrow_In"},
    {0x8ee18c8a, false, "ForestTemple_Room07_MovableBox_MoveFront"},
    {0xe7fee3dc, false, "ForestTemple_Room07_WellIn"},
    {0x32414b27, false, "ForestTemple_Room08_Back_Enter"},
    {0x8f8af32e, false, "ForestTemple_Room08_ClimbIvy"},
    {0x2662855d, false, "ForestTemple_Room08_EyeSwitch_Clear"},
    {0x47cc7758, false, "ForestTemple_Room08_MovableBox_MoveFront"},
    {0x44662d7f, false, "ForestTemple_Room08_MovableBox_MoveLast"},
    {0x5cb887dc, false, "ForestTemple_Room09_GetSmallKey"},
    {0xa5a4441d, false, "ForestTemple_Room09_In"},
    {0x6c35d247, false, "ForestTemple_Room11_1F_Cleard"},
    {0x6d6f6b98, false, "ForestTemple_Room11_2F_Cleard"},
    {0x5b45a3a1, false, "ForestTemple_Room11_LockOpne"},
    {0x86b1599c, false, "ForestTemple_Room11_MovableBox_Cleard1"},
    {0x9ac628c5, false, "ForestTemple_Room11_MovableBox_Cleard2"},
    {0x21b0bd71, false, "ForestTemple_Room12_GetSmallKey"},
    {0x10fa2c66, false, "ForestTemple_Room12_LockOpne"},
    {0x940421fa, false, "ForestTemple_Room13_LockOpne"},
    {0xc1ee1b39, false, "ForestTemple_Room14_MeltedIce"},
    {0x36ff4d30, false, "ForestTemple_Room15_Cleard"},
    {0x1dde40ea, false, "ForestTemple_Room16_Picture_Shot"},
    {0x985d21fd, false, "ForestTemple_Room17_Switch_On_01"},
    {0xfbfd2ccc, false, "ForestTemple_Room18_GetSmallKey"},
    {0xc3a6eb79, false, "ForestTemple_Room18_Picture_Shot"},
    {0x9dea6c60, false, "ForestTemple_Room20_In"},
    {0x5cf76a5d, false, "ForestTemple_Room20_LockOpen"},
    {0x37d08f3f, false, "ForestTemple_Room21_In"},
    {0xf3be0fa0, false, "ForestTemple_Room23_GetBossKey"},
    {0x64f63a27, false, "ForestTemple_Room24_In"},
    {0xa21e67a2, false, "ForestTemple_Room27_MeltedIce"},
    {0x1395e845, false, "ForestTemple_Room27_PivotedFloor_On"},
    {0xfa3b4acc, false, "ForestTemple_Room_12_AppearTreasureChest"},
    {0xa2befb49, false, "ForestTemple_Room_13_AppearTreasureChest"},
    {0xee0a514f, false, "ForestTemple_Room_18_AppearTreasureChest"},
    {0x65f404d8, false, "ForestTemple_SageOfForest_Appearance_Enemy_MiddleBoss_Poe_Meg"},
    {0x0ec037d6, false, "ForestTemple_SageOfForest_ElevatorSwitch_01"},
    {0x9fa20f98, false, "ForestTemple_SageOfForest_ElevatorSwitch_02"},
    {0x4ab5937a, false, "ForestTemple_SageOfForest_HaveSearchedTimeBlock"},
    {0x481b041c, false, "ForestTemple_SageOfForest_Mido_PlayOcarina_IsReacted"},
    {0x4037fff8, true, "ForestTemple_SageOfForest_PivotedFloor_A_01"},
    {0x98c5e49d, false, "ForestTemple_SageOfForest_TwistedCorridor_A_01"},
    {0x8f83a5b8, false, "ForestTemple_SageOfForest_TwistedCorridor_A_02"},
    {0x63782af6, false, "ForestTemple_SageOfForest_TwistedCorridor_A_03"},
    {0xcfd7982b, false, "ForestTemple_SageOfForest_TwistedCorridor_A_04"},
    {0xd038aedb, false, "ForestTemple_ShortcutLift_ComeFromBelow"},
    {0xd3070479, false, "ForestTemple_TwistCorridor01_IsConstraint"},
    {0xec1d5e18, false, "ForestTemple_TwistCorridor02_IsConstraint"},
    {0xadd8e494, false, "ForestTemple_TwistCorridor_IsReverse"},
    {0xe562bb03, false, "GanonCastle_Field_LiftRock"},
    {0x8f895a5c, false, "GanonCastle_IsOpenMainGate"},
    {0x34525d96, false, "GerudoTrainingGround_Dungeon_Room00_EyeSwitch"},
    {0x01ffa99a, false, "GerudoTrainingGround_Dungeon_Room01_DefeatEnemy"},
    {0xd8bd9906, false, "GerudoTrainingGround_Dungeon_Room01_DefeatEnemy_A"},
    {0x9a60c1c5, false, "GerudoTrainingGround_Dungeon_Room01_EnterFromRoom00"},
    {0x6cb0cc5c, false, "GerudoTrainingGround_Dungeon_Room01_EnterFromRoom02"},
    {0x49278189, false, "GerudoTrainingGround_Dungeon_Room02_SilverRupee"},
    {0xbbf8e9e3, false, "GerudoTrainingGround_Dungeon_Room03_Block"},
    {0x85ec522f, false, "GerudoTrainingGround_Dungeon_Room03_DefeatEnemy"},
    {0x9961be86, false, "GerudoTrainingGround_Dungeon_Room03_StepSwitch"},
    {0xc290227a, false, "GerudoTrainingGround_Dungeon_Room04_StoneStatue"},
    {0x88cc699c, false, "GerudoTrainingGround_Dungeon_Room05_DefeatEnemy"},
    {0xc91c833d, false, "GerudoTrainingGround_Dungeon_Room05_EnterFromRoom04"},
    {0x42bafbb7, false, "GerudoTrainingGround_Dungeon_Room05_EnterFromRoom06"},
    {0xa3d05770, false, "GerudoTrainingGround_Dungeon_Room05_EyeSwitch"},
    {0xb5e31b96, false, "GerudoTrainingGround_Dungeon_Room05_HammerSlipPillar_1"},
    {0x6ebe9c06, false, "GerudoTrainingGround_Dungeon_Room05_HammerSlipPillar_2"},
    {0xbaf13261, false, "GerudoTrainingGround_Dungeon_Room05_StepSwitch"},
    {0x77a2b4c5, false, "GerudoTrainingGround_Dungeon_Room06_Fire"},
    {0xe7440d15, false, "GerudoTrainingGround_Dungeon_Room06_SilverRupee"},
    {0x1c7725f8, false, "GerudoTrainingGround_Dungeon_Room07_DefeatEnemy"},
    {0x32da60e0, false, "GerudoTrainingGround_Dungeon_Room07_EnterFromRoom00"},
    {0xb89d711a, false, "GerudoTrainingGround_Dungeon_Room07_EnterFromRoom06"},
    {0xd0a07639, true, "GerudoTrainingGround_Dungeon_Room08_OpenDoorNum"},
    {0x43921d41, false, "GerudoTrainingGround_Dungeon_Room08_TBox"},
    {0x516ed4f9, false, "GerudoTrainingGround_Dungeon_Room09_SilverRupee"},
    {0xdb00f008, false, "GerudoTrainingGround_Dungeon_Room10_DefeatEnemy"},
    {0x5d8401be, false, "GerudoTrainingGround_Dungeon_Room10_TBox"},
    {0xa29946e2, false, "GerudoTrainingGround_Dungeon_WiremeshtoFall"},
    {0xf3aadbf7, false, "GerudoTrainingGround_EnterThroughEntrance"},
    {0x09cb82bb, false, "GerudoTrainingGround_Gauntlet_01"},
    {0x7af49f29, false, "GerudoTrainingGround_MapIcon_Flag"},
    {0xff51fd53, false, "GerudoTrainingGround_Navi_LeaveDungeon_HasRead"},
    {0x1eab83d1, false, "GerudoTrainingGround_OutThroughEntrance"},
    {0x34b30714, false, "GerudoTrainingGround_Room00_AllTBoxOpen"},
    {0x8921e736, false, "GerudoTrainingGround_Room01_AllTBoxOpen"},
    {0xdfaa1543, false, "GerudoTrainingGround_Room02_Passed_SideA"},
    {0x69cc65ae, false, "GerudoTrainingGround_Room02_Passed_SideB"},
    {0x5f997417, false, "GerudoTrainingGround_Room02_TokenCounterAppeared"},
    {0x03a355e5, false, "GerudoTrainingGround_Room02_TokenCounterAppeared_02"},
    {0x32384106, false, "GerudoTrainingGround_Room03_AllTBoxOpen"},
    {0x9fb0a2d7, false, "GerudoTrainingGround_Room03_AppearWolfos"},
    {0x181f32b8, false, "GerudoTrainingGround_Room03_WolfosNormalPosition"},
    {0x10af7dfd, false, "GerudoTrainingGround_Room03_WolfosReversePosition"},
    {0xed0d82c2, false, "GerudoTrainingGround_Room04_AllTBoxOpen"},
    {0xe48528d4, false, "GerudoTrainingGround_Room04_OpenDoor"},
    {0xa08ebbb9, false, "GerudoTrainingGround_Room04_SpawnTreasureBox"},
    {0x6913b72a, false, "GerudoTrainingGround_Room05_AllTBoxOpen"},
    {0xd9afaae4, false, "GerudoTrainingGround_Room05_TBoxOpen_01"},
    {0x49197326, false, "GerudoTrainingGround_Room06_TokenCounterAppeared"},
    {0xece6c057, false, "GerudoTrainingGround_Room07_AllTBoxOpen"},
    {0x5100f0c4, false, "GerudoTrainingGround_Room07__BeamosDead"},
    {0xf629e871, false, "GerudoTrainingGround_Room08_AllTBoxOpen"},
    {0x36c641be, false, "GerudoTrainingGround_Room09_AllTBoxOpen"},
    {0xb15e6906, false, "GerudoTrainingGround_Room09_TokenCounterAppeared"},
    {0xe498382c, false, "GerudoTrainingGround_Room10_AllTBoxOpen"},
    {0x108dfa5a, false, "GerudoTrainingGround_Room10_EyeSwitchTBox"},
    {0x27cc986d, false, "GerudoTrainingGround_StoneGimmick_TurnFloorOn"},
    {0x186db6a6, false, "HavePlayedEvent.BottomOfTheWell_08_Enemy_WipedOut"},
    {0x2bc2f7e6, false, "HavePlayedEvent.BottomOfTheWell_SilverToken_Appear"},
    {0x2e7e1465, false, "HavePlayedEvent.BottomOfTheWell_SilverToken_Unlock"},
    {0xa7e3faf1, false, "HavePlayedEvent.DodongoCavern_Gimmick_CandleStickShutter"},
    {0x9ec4bebd, false, "HavePlayedEvent.DodongoCavern_Gimmick_DefeatLizalfos01"},
    {0x506badce, false, "HavePlayedEvent.DodongoCavern_Gimmick_DefeatLizalfos02"},
    {0xa40f0d64, false, "HavePlayedEvent.DodongoCavern_Gimmick_EyeSwitch"},
    {0x42030623, false, "HavePlayedEvent.DodongoCavern_Gimmick_StatueSwitch"},
    {0x74514162, false, "HavePlayedEvent.DodongoCavern_Gimmick_SwitchShortcut"},
    {0x1c484a58, false, "HavePlayedEvent.DodongoCavern_Gimmick_SwitchShutter_Room01"},
    {0xa198fa2c, false, "HavePlayedEvent.DodongoCavern_Gimmick_SwitchShutter_Room12"},
    {0x4b53a4db, false, "HavePlayedEvent.DodongoCavern_Gimmick_SwitchShutter_Room19"},
    {0x927794a5, false, "HavePlayedEvent.DodongoCavern_OpenShutterPlusZ_FocusOnEnemy"},
    {0x8c7194d6, false, "HavePlayedEvent.DodongoCavern_OpenShutterPlusZ_FocusOnEnemy_02"},
    {0x935ef102, false, "HavePlayedEvent.FireTemple_06_EyeSwitch"},
    {0x054e9135, false, "HavePlayedEvent.FireTemple_15_OpenShutter"},
    {0x16e53bfc, false, "HavePlayedEvent.FireTemple_LargePillarFallCamera"},
    {0x49639f1a, false, "HavePlayedEvent.FireTemple_MovingFireWallCamera_Room16"},
    {0x4a700a2b, false, "HavePlayedEvent.FireTemple_OpenShutterPlusZ_FocusOnEnemy"},
    {0x524ed8e2, false, "HavePlayedEvent.FireTemple_OpenShutterPlusZ_FocusOnEnemy_02"},
    {0x4d0152cf, false, "HavePlayedEvent.FireTemple_OpenShutterPlusZ_FocusOnEnemy_02_B"},
    {0x36a60d7d, false, "HavePlayedEvent.FireTemple_PutOutFireWallTrap"},
    {0x2cc25091, false, "HavePlayedEvent.FireTemple_Room24_FocusOnGimmick"},
    {0x871d568e, false, "HavePlayedEvent.FireTemple_SwitchFireCamera_Room04"},
    {0xf9835b8b, false, "HavePlayedEvent.FireTemple_SwitchFireCamera_Room12"},
    {0xda300861, false, "HavePlayedEvent.FocusGimmick_BlueTentacleGimmick"},
    {0x34a2ca26, false, "HavePlayedEvent.FocusGimmick_GreenTentacleGimmick"},
    {0xa73b4482, false, "HavePlayedEvent.FocusGimmick_RedTentacleGimmick0"},
    {0x508f6c28, false, "HavePlayedEvent.FocusOnGimmick_FireTemple_FlareDancer02"},
    {0xcb8dc292, false, "HavePlayedEvent.FocusOnGimmick_InsideJabuJabuBelly_02"},
    {0x706c7e8e, false, "HavePlayedEvent.FocusOnGimmick_JabujabuLift"},
    {0x3fc5feac, false, "HavePlayedEvent.ForestTemple_OpenDoor_Room01To02"},
    {0x1e304367, false, "HavePlayedEvent.ForestTemple_OpenShutterPlusZ_FocusOnEnemy"},
    {0xd7dba229, false, "HavePlayedEvent.ForestTemple_OpenShutterPlusZ_FocusOnEnemy_02"},
    {0x1844352b, false, "HavePlayedEvent.ForestTemple_Room02_ShutterOpen"},
    {0x2ab9875a, false, "HavePlayedEvent.ForestTemple_Room04_OpenDoor_AppearTBox"},
    // The room 11 elevator's start (census-flags-dungeons): it says WHICH elevator the room has. Room graph
    // ForestTemple_Level_Room_11_Prefab_c3af makes the everyday lift from it and deletes the first-ride one; both go up
    // and down for whoever stands on their floors (IsTargetFloor, IsInPlayer), so it is no one-way ride. The switch
    // flags (ElevatorSwitch_01 / _02) are shared and stop our own asker, so without this a game whose partner pressed
    // the switch kept the first-ride lift for good while the partner had the other one. Held until the room loads
    // (HeldIn), so no lift goes away under a player.
    {0x3c82a64d, false, "HavePlayedEvent.ForestTemple_Room11_ElevatorStart"},
    {0xdf877d0e, false, "HavePlayedEvent.ForestTemple_Room11_TBoxAppear"},
    {0x636495b3, false, "HavePlayedEvent.ForestTemple_Room12_WaterLevelDrop"},
    {0x3179b9fb, false, "HavePlayedEvent.ForestTemple_Room17_BigTBoxAppear"},
    {0xfd252ea6, false, "HavePlayedEvent.ForestTemple_Room17_ShutterOpen"},
    {0x3dc9dc5e, false, "HavePlayedEvent.ForestTemple_Room17_TBoxAppear_CandleLight"},
    {0x6e5e1436, false, "HavePlayedEvent.ForestTemple_Room17_TBoxAppear_CandleLight_ShutterOpen"},
    {0x5b1d3310, false, "HavePlayedEvent.ForestTemple_Room17_TwoStalfosAppear"},
    {0xdd81967f, false, "HavePlayedEvent.ForestTemple_Room21_ShutterOpen"},
    {0x6c52e546, false, "HavePlayedEvent.ForestTemple_Room22_FallingCeiling"},
    {0x794ddbfb, false, "HavePlayedEvent.ForestTemple_Room22_IceMelts"},
    {0xce10e356, false, "HavePlayedEvent.ForestTemple_Room22_ShutterOpen"},
    {0x66fbc0e3, false, "HavePlayedEvent.ForestTemple_Room22_ShutterOpen_TBoxAppear"},
    {0xaec198f9, false, "HavePlayedEvent.ForestTemple_Room25_CandleLight_ShutterOpen"},
    {0x818d79cc, false, "HavePlayedEvent.ForestTemple_Room25_FirstTimeBLock"},
    {0x66197039, false, "HavePlayedEvent.ForestTemple_Room27_CandleLight"},
    {0xa04f30a7, false, "HavePlayedEvent.ForestTemple_Room27_IceMelts"},
    {0x123c7e61, false, "HavePlayedEvent.ForestTemple_Room27_ShutterOpen"},
    {0x47d9968f, false, "HavePlayedEvent.GerudoTrainingGround_00_FallTreasureBox"},
    {0xf9759e26, false, "HavePlayedEvent.GerudoTrainingGround_01_AppearTreasureBox_From00"},
    {0xa1742a8d, false, "HavePlayedEvent.GerudoTrainingGround_02From03_SilverToken_Appear"},
    {0xe70edc59, false, "HavePlayedEvent.GerudoTrainingGround_02From03_SilverToken_Unlock"},
    {0x2a5ffc78, false, "HavePlayedEvent.GerudoTrainingGround_02_SilverToken_Appear"},
    {0x43233bcb, false, "HavePlayedEvent.GerudoTrainingGround_02_SilverToken_Unlock"},
    {0x824c1f3a, false, "HavePlayedEvent.GerudoTrainingGround_03_AppaerTreasureBox"},
    {0xba42de09, false, "HavePlayedEvent.GerudoTrainingGround_03_ShutterOpen"},
    {0x99cc3a0a, false, "HavePlayedEvent.GerudoTrainingGround_04_ActStoneGimmick"},
    {0x54b550c6, false, "HavePlayedEvent.GerudoTrainingGround_05_AppaerTreasureBox"},
    {0x118bc373, false, "HavePlayedEvent.GerudoTrainingGround_05_DisappearFire"},
    {0xf100423f, false, "HavePlayedEvent.GerudoTrainingGround_05_ShutterOpen"},
    {0xb3b89a66, false, "HavePlayedEvent.GerudoTrainingGround_06_DisappearFire"},
    {0x6db9dafe, false, "HavePlayedEvent.GerudoTrainingGround_06_SilverToken_Appear"},
    {0x9f266894, false, "HavePlayedEvent.GerudoTrainingGround_06_SilverToken_Unlock"},
    {0xab1a3530, false, "HavePlayedEvent.GerudoTrainingGround_08_FenceFallDown"},
    {0xcd3bcd0b, false, "HavePlayedEvent.GerudoTrainingGround_09_AppaerTreasureBox"},
    {0x204fab01, false, "HavePlayedEvent.GerudoTrainingGround_09_SilverToken_Unlock"},
    {0xae1d2cee, false, "HavePlayedEvent.GerudoTrainingGround_10_AppearTreasureBox"},
    {0xd28ead39, false, "HavePlayedEvent.GerudoTrainingGround_10_FallTreasureBox"},
    {0x85fcdab4, false, "HavePlayedEvent.GerudoTrainingGround_Room04_StoneGimmick"},
    {0x493c450f, false, "HavePlayedEvent.GerudoTrainingGround_Room07_TreasureAppear"},
    {0x81e202c5, false, "HavePlayedEvent.IceCavern_Gimmick_BlueFireShowup"},
    {0x544da52b, false, "HavePlayedEvent.IceCavern_Room01_DefeatEnemy"},
    {0xe1efe0a1, false, "HavePlayedEvent.IceCavern_Room05_SilverToken_Appear"},
    {0x15010faa, false, "HavePlayedEvent.IceCavern_Room05_SilverToken_Unlock"},
    {0x72aad38a, false, "HavePlayedEvent.IceCavern_Room06_SilverToken_Appear"},
    {0xbdf0fa40, false, "HavePlayedEvent.IceCavern_Room06_SilverToken_Unlock"},
    {0x113a32ef, false, "HavePlayedEvent.InsideGanonCastle_DefeatEnemy"},
    {0xdbd27a57, false, "HavePlayedEvent.InsideGanonCastle_DefeatEnemy_02"},
    {0x97f7fda2, false, "HavePlayedEvent.InsideGanonCastle_DefeatEnemy_03"},
    {0x25c8922b, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_AppaerTreasureBox"},
    {0xd8e6d2e9, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_AppaerTreasureBox_02"},
    {0x41df85bf, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_AppaerTreasureBox_08"},
    {0xbe03367a, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_AppaerTreasureBox_12"},
    {0x46510d31, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_AppearExtendingPlatform_03"},
    {0x4d80c496, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_BarrierRemove_Fire"},
    {0x4cb4f6ce, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_BarrierRemove_Forest"},
    {0x21cb4c92, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_BarrierRemove_Light"},
    {0x32571ece, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_BarrierRemove_Shadow"},
    {0xe54a2050, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_BarrierRemove_Spirit"},
    {0x6d1c0287, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_BarrierRemove_Water"},
    {0xde411236, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_EnemyAppear01"},
    {0xc3d63fb0, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_EnemyAppear02"},
    {0x89876d92, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_EnemyAppear03"},
    {0xec94d43d, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_FocusOnGimmick_08_01"},
    {0x14d97873, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_ShutterOpen_02_01"},
    {0x133d7c78, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_ShutterOpen_06_01"},
    {0x60ad7b07, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_ShutterOpen_08_01"},
    {0x8403e645, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_ShutterOpen_17_01"},
    {0xabfdbda6, false, "HavePlayedEvent.InsideGanonCastle_Dungeon_ShutterOpen_17_02"},
    {0xa872a6b5, false, "HavePlayedEvent.InsideGanonCastle_OpenShutterPlusZ_FocusOnEnemy"},
    {0x50d27a0c, false, "HavePlayedEvent.InsideGanonCastle_OpenShutterPlusZ_FocusOnEnemy_02"},
    {0x6b97ef49, false, "HavePlayedEvent.InsideGanonCastle_OpenShutterPlusZ_FocusOnEnemy_03"},
    {0x25c87853, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Appear_Room03"},
    {0x4ede1258, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Appear_Room10"},
    {0x3a75b898, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Appear_Room14"},
    {0xf30b921d, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Appear_Room16"},
    {0xcb42dbfc, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Unlock_Room03"},
    {0xb9c78ad1, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Unlock_Room10"},
    {0x081de42b, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Unlock_Room14"},
    {0x4af39f4d, false, "HavePlayedEvent.InsideGanonCastle_SilverToken_Unlock_Room16"},
    {0x628e6ba1, false, "HavePlayedEvent.InsideJabuJabuBellyRoom01StepSwitch"},
    {0x6cf10477, false, "HavePlayedEvent.InsideJabuJabuBellyRoom05Swich"},
    {0xdb602157, false, "HavePlayedEvent.InsideJabuJabuBellyRoom07StepSwitch"},
    {0xf7694365, false, "HavePlayedEvent.InsideJabuJabuBellyRoom07StepSwitch02"},
    {0x41006963, false, "HavePlayedEvent.InsideJabuJabuBellyRoom14StepSwitch"},
    {0x1e017847, false, "HavePlayedEvent.InsideJabuJabuBellyRoom14StepSwitch_Under"},
    {0xc45fe450, false, "HavePlayedEvent.InsideJabuJabuBelly_FocusGimmick_Tentacle"},
    {0x48e04db3, false, "HavePlayedEvent.InsideJabuJabuBelly_FocusOnGimmick"},
    {0x2f373f31, false, "HavePlayedEvent.InsideJabuJabuBelly_Room12_TreasureBoxAppear"},
    {0x96383687, false, "HavePlayedEvent.InsideJabuJabuBelly_TreasureBoxAppear"},
    {0x429126ef, false, "HavePlayedEvent.InsideTheDekuTree_Gimmick_CandleAndSpiderWeb"},
    {0xb3a4fe84, false, "HavePlayedEvent.InsideTheDekuTree_Gimmick_FallingLadder"},
    {0x50cbaf1b, false, "HavePlayedEvent.InsideTheDekuTree_Gimmick_RoomD_PlatformUp"},
    {0xa71c3b24, false, "HavePlayedEvent.InsideTheDekuTree_Gimmick_RoomF_EyeSwitch"},
    {0xfcbd74e3, false, "HavePlayedEvent.InsideTheDekuTree_Gimmick_RoomG_WaterLevelDrop"},
    {0x3c0459a9, false, "HavePlayedEvent.InsideTheDekuTree_Gimmick_RoomH_CandleStick"},
    {0xf06b666a, false, "HavePlayedEvent.ShadowTemple_01_BeakStatue_Clear"},
    {0xa47033f0, false, "HavePlayedEvent.ShadowTemple_03_EnemyAnnihilation_Clear"},
    {0xebaa6b63, false, "HavePlayedEvent.ShadowTemple_04_EnemyAnnihilation_Clear"},
    {0x82a47cc1, false, "HavePlayedEvent.ShadowTemple_07_EnemyAnnihilation_Clear"},
    {0x03299ca3, false, "HavePlayedEvent.ShadowTemple_10_EnemyAnnihilation_Clear"},
    {0xbdabee1b, false, "HavePlayedEvent.ShadowTemple_13_EnemyAnnihilation_DOWN_Clear"},
    {0x78c64043, false, "HavePlayedEvent.ShadowTemple_13_EnemyAnnihilation_UP_Clear"},
    {0x816faf9f, false, "HavePlayedEvent.ShadowTemple_15_EnemyAnnihilation_Clear"},
    {0xd3dbf7f3, false, "HavePlayedEvent.ShadowTemple_16_EnemyAnnihilation_Clear"},
    {0xd138576c, false, "HavePlayedEvent.ShadowTemple_19_EnemyAnnihilation_Clear"},
    {0x41bbb29e, false, "HavePlayedEvent.ShadowTemple_21_EnemyAnnihilation_Clear"},
    {0x5d92cca1, false, "HavePlayedEvent.ShadowTemple_Gimmick_Focus_LargeJar_Key"},
    {0xc51a0cd0, false, "HavePlayedEvent.ShadowTemple_Room06_SilverToken_Appear"},
    {0x3536bf2a, false, "HavePlayedEvent.ShadowTemple_Room06_SilverToken_Unlock"},
    {0x393592a8, false, "HavePlayedEvent.ShadowTemple_Room09_SilverToken_Appear"},
    {0x0361aae0, false, "HavePlayedEvent.ShadowTemple_Room09_SilverToken_Unlock"},
    {0x5f83b924, false, "HavePlayedEvent.ShadowTemple_Room12_SilverToken_Appear"},
    {0x03c232a6, false, "HavePlayedEvent.ShadowTemple_Room12_SilverToken_Unlock"},
    {0x6644bd9d, false, "HavePlayedEvent.SpiritTemple_FaceIsBroken_Effect"},
    {0xe978541a, false, "HavePlayedEvent.SpiritTemple_Level_Room_03_BoardNetFall"},
    {0xac8080fb, false, "HavePlayedEvent.SpiritTemple_Level_Room_04_EyeSwitchOn"},
    {0x4fdf144d, false, "HavePlayedEvent.SpiritTemple_Level_Room_05_SilverToken_Appear"},
    {0x1904b45d, false, "HavePlayedEvent.SpiritTemple_Level_Room_05_SilverToken_Unlock"},
    {0x3a50888d, false, "HavePlayedEvent.SpiritTemple_Level_Room_07_SunSwitchOn"},
    {0xb7a6b302, false, "HavePlayedEvent.SpiritTemple_Level_Room_08_SwitchOn_01"},
    {0xf346f407, false, "HavePlayedEvent.SpiritTemple_Level_Room_10_SilverToken_Appear"},
    {0x9a32a93a, false, "HavePlayedEvent.SpiritTemple_Level_Room_10_SilverToken_Unlock"},
    {0x62d15d7b, false, "HavePlayedEvent.SpiritTemple_Level_Room_10_SwitchOn_01"},
    {0xf87446e1, false, "HavePlayedEvent.SpiritTemple_Level_Room_16_SilverToken_Appear"},
    {0xb9b8392a, false, "HavePlayedEvent.SpiritTemple_Level_Room_16_SilverToken_Unlock"},
    {0xdfb139e9, false, "HavePlayedEvent.SpiritTemple_Level_Room_19_SwitchOn_01"},
    {0xd242569f, false, "HavePlayedEvent.SpiritTemple_Level_Room_19_wallmaster"},
    {0x94e7ae3a, false, "HavePlayedEvent.SpiritTemple_Level_Room_30_BoardNetFall"},
    {0xc44d728a, false, "HavePlayedEvent.SpiritTemple_Level_Room_32_SwitchOn_01"},
    {0xfd1bf2c6, false, "HavePlayedEvent.SpiritTemple_Room19_SunSwitchShutterOpen"},
    {0x481d3ee2, false, "HavePlayedEvent.SpritTemple_Room03_OpenShutter"},
    {0xac9e74bb, false, "HavePlayedEvent.SpritTemple_Room04_OpenShutter"},
    {0x32ef6ec9, false, "HavePlayedEvent.SpritTemple_Room05_AppearTreasure"},
    {0x784f4010, false, "HavePlayedEvent.SpritTemple_Room07_AppearTreasure"},
    {0x74a60568, false, "HavePlayedEvent.SpritTemple_Room08_AppearTreasureBox"},
    {0x54be89c6, false, "HavePlayedEvent.SpritTemple_Room08_OpenShutter"},
    {0xf08ba0d7, false, "HavePlayedEvent.SpritTemple_Room12_OpenShutter"},
    {0x57b15cd6, false, "HavePlayedEvent.SpritTemple_Room14_OpenShutter"},
    {0x1a691b32, false, "HavePlayedEvent.SpritTemple_Room22_OpenShutter"},
    {0xcb15ae61, false, "HavePlayedEvent.SpritTemple_Room22_StepSwitch"},
    {0x1d91e111, false, "HavePlayedEvent.SpritTemple_Room23_StepSwitch"},
    {0xb8b06348, false, "HavePlayedEvent.SpritTemple_Room23_SunSwitch"},
    {0x19b065ef, false, "HavePlayedEvent.SpritTemple_Room25_OpenShutter"},
    {0x0ce90901, false, "HavePlayedEvent.SpritTemple_Room30_StepSwitch"},
    {0xd84384d6, false, "HavePlayedEvent.SpritTemple_Room31_OpenShutter"},
    {0xfd1a276a, false, "HavePlayedEvent.StoneOfWater_ElevatedFloor"},
    {0x21058d8a, false, "HavePlayedEvent.WaterTempleRoom08HitSwitch"},
    {0x2c39078e, false, "HavePlayedEvent.WaterTempleRoom14StepSwitch"},
    {0x65c93e0d, false, "HavePlayedEvent.WaterTempleRoom22Clear"},
    {0x1e8990f0, false, "HavePlayedEvent.WaterTempleRoom22Close"},
    {0x732f416c, false, "HavePlayedEvent.WaterTemple_DarkLink_DoorMovement"},
    {0xcdd75f42, false, "HavePlayedEvent.WaterTemple_EyeSwitch_Focus"},
    {0x26ed67a1, false, "HavePlayedEvent.WaterTemple_FocusGimmick_Room18"},
    {0x393e177b, false, "HavePlayedEvent.WaterTemple_FocusonGimmick_02"},
    {0xd7549758, false, "HavePlayedEvent.WaterTemple_Room06_Waterlevelrise_FocusOnGimmick"},
    {0xbee182ad, false, "HavePlayedEvent.WaterTemple_Room17_FocusOnGimmick"},
    {0xf00c3fd1, false, "HavePlayedEvent.WaterTemple_WaterLevelChange01"},
    {0xcd4ecb07, false, "HavePlayedEvent.WaterTemple_Waterlevelrise_FocusOnGimmick"},
    {0xa5c9012a, false, "IceCavern_Room00_RedIce_01"},
    {0x49eb1639, false, "IceCavern_Room00_RedIce_Melted"},
    {0xfebfac16, false, "IceCavern_Room01_BlueRupeePot_IsCrushed"},
    {0xa44793b3, false, "IceCavern_Room01_RedIce_Melted_01"},
    {0x7464d603, false, "IceCavern_Room01_RedIce_Melted_02"},
    {0x9fd8ebfa, false, "IceCavern_Room01_Unlocked"},
    {0x9c758b9a, false, "IceCavern_Room02_DungeonExit"},
    {0x658877c8, false, "IceCavern_Room02_DungeonIn"},
    {0x3f7d41d3, false, "IceCavern_Room02_PassedThrough"},
    {0x59d9c598, false, "IceCavern_Room03_RedIce_Melted_02"},
    {0x3e9fae66, false, "IceCavern_Room04_Unlocked"},
    {0x966c4f49, false, "IceCavern_Room04_WhiteWolfos_Appear"},
    {0xa7241bb2, false, "IceCavern_Room05_CounterAppeared"},
    {0x2df424b1, false, "IceCavern_Room05_RedIce_Melted_01"},
    {0x8da05c44, false, "IceCavern_Room05_RedIce_Melted_02"},
    {0xafe50c4b, false, "IceCavern_Room05_Unlocked"},
    {0xda2e5dfc, false, "IceCavern_Room06_CounterAppeared"},
    {0xccc17614, false, "IceCavern_Room06_DemoFin"},
    {0xbfc19d6f, false, "IceCavern_Room06_GimmickClear"},
    {0x8af89faa, false, "IceCavern_Room06_RedIce_Melted"},
    {0xbc208974, false, "IceCavern_Room06_RedIce_Melted_02"},
    {0xa713b781, false, "IceCavern_Room06_RedIce_Melted_03"},
    {0x0af805be, false, "IceCavern_Room06_SilverRupeeGet"},
    {0x172adc22, false, "IceCavern_Room06_SliderBox_Move"},
    {0x7497679d, false, "IceCavern_Room06_SongOfTimeBlock_ON"},
    {0x35e5c635, false, "IceCavern_Room06_Unlocked"},
    {0xfc604309, false, "IceCavern_Room07_CoverbeenDestoryed"},
    {0xaf7612ad, false, "IceCavern_Room07_GetMap"},
    {0xdb47af35, false, "IceCavern_Room07_RedIce_Melted_01"},
    {0x30e9001e, false, "IceCavern_Room07_RedIce_Melted_02"},
    {0x842b422d, false, "IceCavern_Room07_RedRupeePot_IsCrushed"},
    {0x8d8764b0, false, "IceCavern_Room10GetCompass"},
    {0x5be5ac4d, false, "InsideGanonCastle_Dungeon_BarrierRemove_Fire"},
    {0x6c7286ee, false, "InsideGanonCastle_Dungeon_BarrierRemove_Forest"},
    {0x444d4c74, false, "InsideGanonCastle_Dungeon_BarrierRemove_Light"},
    {0xba2e06e0, false, "InsideGanonCastle_Dungeon_BarrierRemove_Shadow"},
    {0xbe1ba489, false, "InsideGanonCastle_Dungeon_BarrierRemove_Spirit"},
    {0x0942ae9c, false, "InsideGanonCastle_Dungeon_BarrierRemove_Water"},
    {0xa0df2650, true, "InsideGanonCastle_Dungeon_Barrier_Count"},
    {0x8a9bccc0, false, "InsideGanonCastle_Dungeon_Room01_LiftRock"},
    {0xfc09191a, false, "InsideGanonCastle_Dungeon_Room02_CandleStick"},
    {0xc3cee101, false, "InsideGanonCastle_Dungeon_Room02_DefeatEnemy"},
    {0x04e5dca5, false, "InsideGanonCastle_Dungeon_Room03_SilverRupee"},
    {0x87af57b7, false, "InsideGanonCastle_Dungeon_Room03_StepSwitch"},
    {0x79c94a4f, false, "InsideGanonCastle_Dungeon_Room06_HmmerSwitch"},
    {0xb7494789, false, "InsideGanonCastle_Dungeon_Room06_IceBlock"},
    {0x2bd3636f, false, "InsideGanonCastle_Dungeon_Room08_HummerSwitch"},
    {0x7126a506, false, "InsideGanonCastle_Dungeon_Room08_StepSwitch"},
    {0xae14b064, false, "InsideGanonCastle_Dungeon_Room10_LiftRock"},
    {0x7a447d5e, false, "InsideGanonCastle_Dungeon_Room10_SilverRupee"},
    {0xce91ac58, false, "InsideGanonCastle_Dungeon_Room12_DefeatEnemy"},
    {0x03384d24, false, "InsideGanonCastle_Dungeon_Room13_Cleared"},
    {0x1af5aa9e, false, "InsideGanonCastle_Dungeon_Room14_SilverRupee"},
    {0xcf4f16d6, false, "InsideGanonCastle_Dungeon_Room16_SilverRupee"},
    {0xd02ce38b, false, "InsideGanonCastle_Dungeon_Room17_HitSwitch_Bombchu"},
    {0x6b6e7182, false, "InsideGanonCastle_Dungeon_Room17_HitSwitch_SpinSlash"},
    {0x7e05d77e, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch"},
    {0x3efe21f5, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake01"},
    {0x752b8125, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake01_Floormaster"},
    {0x08422501, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake01_Floormaster2"},
    {0x941d6ef9, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake01_Wallmaster"},
    {0x97d55535, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake02"},
    {0xdb758eb5, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake02_Floormaster"},
    {0x6626a423, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake02_Floormaster2"},
    {0x3031a3cc, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake02_Wallmaster"},
    {0xec68ae57, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake03"},
    {0x0d6c1d3d, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake03_Floormaster"},
    {0x106ae3f2, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake03_Floormaster2"},
    {0x31261063, false, "InsideGanonCastle_Dungeon_Room17_SolarSwitch_Fake03_Wallmaster"},
    {0x5d840f9e, false, "InsideGanonCastle_Dungeon_Room20_Cleared"},
    {0xe9cbbba2, false, "InsideGanonCastle_Dungeon_Room22_Cleared"},
    {0xf6c3f8c5, false, "InsideGanonCastle_Dungeon_Room24_BlackChairBroken"},
    {0xa03ca29b, false, "InsideGanonCastle_Dungeon_Room24_Cleared"},
    {0x77964795, false, "InsideGanonCastle_Dungeon_Room24_Unlocked"},
    {0xcc9acfa9, false, "InsideGanonCastle_Dungeon_Room24_WhiteChairBroken"},
    {0xc9a9b801, false, "InsideGanonCastle_Dungeon_SeeBarrierGuide"},
    {0xd782ef35, false, "InsideGanonCastle_ExtendingPlatform_ON"},
    {0x36aadc2d, false, "InsideGanonCastle_IsAllBarrierClear"},
    {0xccf3e7a4, false, "InsideGanonCastle_IsBossAppearDemo"},
    {0x8aa0ccd0, false, "InsideGanonCastle_Room08_Candle_ON"},
    {0x64370f66, false, "InsideJabuJabuBelly_DeleteObstacleTentacle_Blue"},
    {0x45ed38bb, false, "InsideJabuJabuBelly_DeleteObstacleTentacle_Green"},
    {0x2dccf3a7, false, "InsideJabuJabuBelly_DeleteObstacleTentacle_Red"},
    {0x078f9004, false, "InsideJabuJabuBelly_DieCableTentacle_Blue_01"},
    {0xf05ed662, false, "InsideJabuJabuBelly_DieCableTentacle_Green_01"},
    {0xcddc2909, false, "InsideJabuJabuBelly_DieCableTentacle_Green_01_ForthDeath"},
    {0xfc82af6a, false, "InsideJabuJabuBelly_DieCableTentacle_Green_02"},
    {0xa29b6b15, false, "InsideJabuJabuBelly_DieCableTentacle_Green_02_Death"},
    {0x45ca12c9, false, "InsideJabuJabuBelly_DieCableTentacle_Red_01"},
    {0x8c94db0b, false, "InsideJabuJabuBelly_DieObstacleTentacle_Blue"},
    {0x02395a22, false, "InsideJabuJabuBelly_DieObstacleTentacle_Green"},
    {0xa1402ca9, false, "InsideJabuJabuBelly_DieObstacleTentacle_Red"},
    {0x9579573c, false, "InsideJabuJabuBelly_Enemy_Tentacle_Blue_Defeat"},
    {0xaad5a19e, false, "InsideJabuJabuBelly_Enemy_Tentacle_Green_Defeat"},
    {0x8c3b531f, false, "InsideJabuJabuBelly_Enemy_Tentacle_Red_Defeat"},
    {0x73b398db, false, "InsideJabuJabuBelly_Gimmick_Onswitch_first"},
    {0x2ce5beee, false, "InsideJabuJabuBelly_HoleDelete"},
    {0x08f8a8fc, false, "InsideJabuJabuBelly_HoleOpend"},
    {0x2802c038, false, "InsideJabuJabuBelly_HoleOpend_01"},
    {0x09f8c828, false, "InsideJabuJabuBelly_HoleOpend_02"},
    {0xe28f91ee, false, "InsideJabuJabuBelly_HoleOpend_03"},
    {0xa5ab44c1, false, "InsideJabuJabuBelly_IsAfterBossBattle_RutoAnimeChange"},
    {0x4b85c8c1, false, "InsideJabuJabuBelly_MiddleBoss_BigOcto_NormalRotation"},
    {0x42759ece, true, "InsideJabuJabuBelly_Room00_SafetyCounter_Player"},
    {0xd0716af3, true, "InsideJabuJabuBelly_Room00_SafetyCounter_Ruto"},
    {0xff6565aa, false, "InsideJabuJabuBelly_Room01_ClearSound"},
    {0xf6412c4b, false, "InsideJabuJabuBelly_Room01_LiftMoveDown"},
    {0x6c3100bf, false, "InsideJabuJabuBelly_Room01_LiftMoveDown_GimmickClear"},
    {0x12c1b1d7, false, "InsideJabuJabuBelly_Room02_BiriSwitch"},
    {0xf9070a6f, false, "InsideJabuJabuBelly_Room02_RemoveLightRig"},
    {0x2b7f1efd, false, "InsideJabuJabuBelly_Room07_StepSwitch_ClearSound"},
    {0x98ae94b6, false, "InsideJabuJabuBelly_Room07_StepSwitch_ClearSoundL"},
    {0xfdec26af, false, "InsideJabuJabuBelly_Room09Door"},
    {0x8a3e5a4c, false, "InsideJabuJabuBelly_Room09_TBoxDemo"},
    {0x8f1208d9, false, "InsideJabuJabuBelly_Room12_TBoxDemo"},
    {0xf6a19c8b, false, "InsideJabuJabuBelly_Room14_IsGetMap"},
    {0x0adfba29, false, "InsideJabuJabuBelly_Room14_IsLutoGimmickClear"},
    {0xf44b79ed, false, "InsideJabuJabuBelly_Room14_PlayedSwitchEvent_Lower"},
    {0xf036b3a1, false, "InsideJabuJabuBelly_Room14_PlayedSwitchEvent_Upper"},
    {0x5580869c, false, "InsideJabuJabuBelly_Room14_SwitchControlInEvent"},
    {0x5564f932, false, "InsideJabuJabuBelly_RutoReaction_01"},
    {0x96d9dcf7, false, "InsideJabuJabuBelly_RutoReaction_02"},
    {0x42bfcd10, false, "InsideJabuJabuBelly_RutoReaction_03"},
    {0xe8e3372a, false, "InsideJabuJabuBelly_RutoReaction_05"},
    {0x576f4e35, false, "InsideJabuJabuBelly_RutoReaction_07"},
    {0xc490c1c2, false, "InsideJabuJabuBelly_RutoReaction_08"},
    {0xaa2d97ae, false, "InsideJabuJabuBelly_RutoReaction_09"},
    {0x912902ab, false, "InsideJabuJabuBelly_RutoReaction_11"},
    {0x957d29a5, false, "InsideJabuJabuBelly_RutoReaction_13"},
    {0x97ba02a9, false, "InsideJabuJabuBelly_RutoReaction_14"},
    {0x84264871, false, "InsideJabuJabuBelly_RutoReaction_16"},
    {0xe6e280c1, false, "InsideJabuJabuBelly_RutoReaction_18"},
    {0xe69faebb, false, "InsideJabuJabuBelly_RutoReaction_21"},
    {0x617bc338, false, "InsideJabuJabuBelly_RutoReaction_22"},
    {0x7a02a81e, false, "InsideJabuJabuBelly_RutoReaction_23"},
    {0xa41aa908, false, "InsideJabuJabuBelly_RutoReaction_24"},
    {0x4f8e502e, false, "InsideJabuJabuBelly_RutoReaction_26"},
    {0xe8a869d0, false, "InsideJabuJabuBelly_RutoReaction_27"},
    {0x666bccbf, false, "InsideJabuJabuBelly_RutoReaction_28"},
    {0x2310970b, false, "InsideJabuJabuBelly_RutoReaction_29"},
    {0xad20b37c, false, "InsideJabuJabuBelly_RutoReaction_30"},
    {0x0202c8c8, false, "InsideJabuJabuBelly_RutoReaction_31"},
    {0xb9acac97, false, "InsideJabuJabuBelly_RutoReaction_32"},
    {0x1c9972db, false, "InsideJabuJabuBelly_RutoReaction_Executed_01"},
    {0x8b71029a, false, "InsideJabuJabuBelly_RutoReaction_Executed_02"},
    {0x548ee734, false, "InsideJabuJabuBelly_RutoReaction_Executed_03"},
    {0xa9982d36, false, "InsideJabuJabuBelly_RutoReaction_Executed_05"},
    {0x4b67dbc3, false, "InsideJabuJabuBelly_RutoReaction_Executed_07"},
    {0x5360a20a, false, "InsideJabuJabuBelly_RutoReaction_Executed_08"},
    {0xcc0a877d, false, "InsideJabuJabuBelly_RutoReaction_Executed_09"},
    {0x0138d8b4, false, "InsideJabuJabuBelly_RutoReaction_Executed_13"},
    {0x1d245a40, false, "InsideJabuJabuBelly_RutoReaction_Executed_14"},
    {0x86aed3ca, false, "InsideJabuJabuBelly_RutoReaction_Executed_19"},
    {0x56248846, false, "InsideJabuJabuBelly_RutoReaction_Executed_20"},
    {0x4e26d0d9, false, "InsideJabuJabuBelly_RutoReaction_Executed_21"},
    {0x725568e7, false, "InsideJabuJabuBelly_RutoReaction_Executed_22"},
    {0x8aefe6e9, false, "InsideJabuJabuBelly_RutoReaction_Executed_26"},
    {0x9fe571b5, false, "InsideJabuJabuBelly_RutoReaction_Executed_27"},
    {0xfa646346, false, "InsideJabuJabuBelly_RutoReaction_Executed_28"},
    {0x994bd39a, false, "InsideJabuJabuBelly_RutoReaction_Executed_29"},
    {0xd5c58514, false, "InsideJabuJabuBelly_RutoReaction_Executed_30"},
    {0x23ded4d5, false, "InsideJabuJabuBelly_RutoReaction_IgnoreTogetherReaction"},
    {0xe02a8dfb, false, "InsideJabuJabuBelly_Ruto_IntoRoom11"},
    {0x8cd0e403, false, "InsideJabuJabuBelly_Ruto_LookClearRoom11"},
    {0x9daa6ebd, false, "InsideJabuJabuBelly_TentacleBlue"},
    {0x909e9e58, false, "InsideJabuJabuBelly_TentacleBlue_Obj00"},
    {0x2d15f47a, false, "InsideJabuJabuBelly_TentacleGreen_Obj00"},
    {0x73a3875a, false, "InsideJabuJabuBelly_TentacleRed_Obj00"},
    {0xb4ca4938, false, "InsideJabuJabuBelly_TentacleRed_Obj02"},
    {0x2a020a15, false, "InsideJabuJabuBelly_WarpPortal"},
    {0xe8f0bdc1, false, "InsideJabuJabuBelly_gimic_Liftposition"},
    {0xe588f9dc, false, "InsideJabuJabuBelly_gimic_midboss_doorlock"},
    {0x1c594551, false, "InsideTheDekuTree_Dungeon_EnemyScrubDekuDestroy_001"},
    {0x1d493033, false, "InsideTheDekuTree_Dungeon_EnemyScrubDekuDestroy_002"},
    {0x60c22ed7, false, "InsideTheDekuTree_Dungeon_EnemyScrubDekuDestroy_003"},
    {0x98ca7aab, false, "InsideTheDekuTree_Heart_Container_Obtained"},
    {0xfb39c3e6, false, "InsideTheDekuTree_Level_RoomH_ClearBlock"},
    {0xa356fb4c, false, "InsideTheDekuTree_RoomA_Cleared"},
    {0x64edd2f3, false, "InsideTheDekuTree_RoomB_Cleared"},
    {0x77279a83, false, "InsideTheDekuTree_RoomC_Cleared"},
    {0xd0d8a271, false, "InsideTheDekuTree_RoomD_Cleared"},
    {0x6fb4f455, false, "InsideTheDekuTree_RoomD_StepSwitch_On_01"},
    {0x32797f0c, false, "InsideTheDekuTree_RoomE_Cleared"},
    {0xc0cd8da8, false, "InsideTheDekuTree_RoomE_Cleared02"},
    {0xa859e642, false, "InsideTheDekuTree_RoomE_Enter"},
    {0x46e8fcf9, false, "InsideTheDekuTree_RoomE_KillSpiderWave"},
    {0xc90d4ed1, false, "InsideTheDekuTree_RoomF_Cleared"},
    {0x27dfe587, false, "InsideTheDekuTree_RoomG_Cleared"},
    {0x8d2b85ef, false, "InsideTheDekuTree_RoomG_WaterLevel"},
    {0x392a228a, false, "InsideTheDekuTree_RoomG_WaterLevel_timing"},
    {0xf85ceb3f, false, "InsideTheDekuTree_RoomH_Cleared"},
    {0xa32a1bd0, false, "InsideTheDekuTree_RoomI_Cleared"},
    {0xd2f46f66, false, "InsideTheDekuTree_RoomK_Cleared"},
    {0x345532bf, false, "InsideTheDekuTree_Room_KokiriCover"},
    {0x8a06dc6b, false, "InsideTheDekuTree_Room_KokiriCover_Irregular"},
    {0x89f4bbd4, false, "ShadowTemple_Gimmick_LooK_DepartureDemo"},
    {0x1a9e9201, false, "ShadowTemple_Gimmick_Open_MainGate_Adult"},
    {0x19b25999, false, "ShadowTemple_Gimmick_Open_MainGate_Child"},
    {0xdc1ce336, false, "ShadowTemple_Level_Room_00_HasRead_Sign_01"},
    {0x0cbbc286, false, "ShadowTemple_Level_Room_00_WindON"},
    {0xad89f015, false, "ShadowTemple_Level_Room_01_Clear_A"},
    {0x33bc6bcb, false, "ShadowTemple_Level_Room_01_Clear_C"},
    {0x9f08d0b7, false, "ShadowTemple_Level_Room_01_HasRead_Sign_01"},
    {0x97d2da7e, false, "ShadowTemple_Level_Room_01_HasRead_Sign_02"},
    {0xeb7f0dd3, false, "ShadowTemple_Level_Room_02_Clear"},
    {0x49adba53, false, "ShadowTemple_Level_Room_02_HasRead_Sign_01"},
    {0x574cadb3, false, "ShadowTemple_Level_Room_02_HasRead_Sign_02"},
    {0xa89df0af, false, "ShadowTemple_Level_Room_02_HasRead_Sign_03"},
    {0x30281353, false, "ShadowTemple_Level_Room_03_Clear"},
    {0x9c4f8c24, false, "ShadowTemple_Level_Room_04_Clear"},
    {0x94ec5a67, false, "ShadowTemple_Level_Room_05_Clear"},
    {0xf8b39977, false, "ShadowTemple_Level_Room_06_HasRead_Sign_01"},
    {0xc75584b3, false, "ShadowTemple_Level_Room_06_SilverToken_Appear"},
    {0x5f30cdca, false, "ShadowTemple_Level_Room_06_TBox_Open_01"},
    {0x86502ca8, false, "ShadowTemple_Level_Room_09_Clear_A"},
    {0x0882bcd0, false, "ShadowTemple_Level_Room_09_Clear_B"},
    {0x2359815d, false, "ShadowTemple_Level_Room_09_SilverToken_Appear"},
    {0xb103be67, false, "ShadowTemple_Level_Room_11_Block_Out"},
    {0xd1b23551, true, "ShadowTemple_Level_Room_11_BrockMove_Save"},
    {0x0798b417, false, "ShadowTemple_Level_Room_11_HasRead_Sign_01"},
    {0xfb961cb4, false, "ShadowTemple_Level_Room_12_SilverToken_Appear"},
    {0xad33abff, false, "ShadowTemple_Level_Room_13_Clear"},
    {0x08a53621, false, "ShadowTemple_Level_Room_13_Clear_A"},
    {0x6b0720aa, false, "ShadowTemple_Level_Room_13_Clear_B"},
    {0xbb6ece58, false, "ShadowTemple_Level_Room_13_DoorControl"},
    {0xa16d839c, false, "ShadowTemple_Level_Room_13_GetKey"},
    {0x59e0b2cf, false, "ShadowTemple_Level_Room_13_HasRead_Sign_01"},
    {0x146d6db5, false, "ShadowTemple_Level_Room_14_Clear"},
    {0xcd448d26, false, "ShadowTemple_Level_Room_14_Clear_A"},
    {0x805f7e36, false, "ShadowTemple_Level_Room_15_HasRead_Sign_01"},
    {0x56d16068, false, "ShadowTemple_Level_Room_16_TreasureBox_Fall"},
    {0x4bc37654, true, "ShadowTemple_Level_Room_17_BrockMove_Save"},
    {0xe332c887, false, "ShadowTemple_Level_Room_17_Clear_B"},
    {0x28f64834, false, "ShadowTemple_Level_Room_17_SpiderNetBroken"},
    {0x333968a0, false, "ShadowTemple_Level_Room_17_StatueBroken"},
    {0xd69ca842, false, "ShadowTemple_Level_Room_19_Clear"},
    {0xd553b1d3, false, "ShadowTemple_Level_Room_19_SpikeBoardBreak"},
    {0xcc53db18, false, "ShadowTemple_Level_Room_19_SpikeBoardBreak_Right"},
    {0x3a69c3a4, false, "ShadowTemple_Level_Room_20_HasRead_Sign_01"},
    {0xa6a61126, false, "ShadowTemple_Level_Room_21_Clear"},
    {0xf3cc3759, false, "ShadowTemple_Level_Room_22_Clear"},
    {0x4b2cbdbe, false, "ShadowTemple_Level_Room_26_Clear"},
    {0xb206d5c9, false, "ShadowTemple_Level_Room_26_FloorFalled"},
    {0x995cc64e, false, "ShadowTemple_Level_Room_30_HasRead_Sign_01"},
    {0xdcb291f6, false, "ShadowTemple_Level_Room_B1F_D_Defeat_DeadHand"},
    {0x87e91260, false, "ShadowTemple_Level_Room_B3FB4F_EnemyClear"},
    {0x022fae3d, false, "ShadowTemple_RoomB1FC_Cleared"},
    {0xeec3e80d, false, "ShadowTemple_RoomB1FC_ShutterOpen"},
    {0x900ea997, false, "ShadowTemple_RoomB1FD_Cleared"},
    {0xad5f45ff, false, "ShadowTemple_RoomB1FEntrance_Cleared"},
    {0x2ad60a3f, false, "ShadowTemple_RoomB2FB_Cleared"},
    {0x8cbb6633, false, "ShadowTemple_RoomB2FB_ShutterOpen"},
    {0x39e71c85, false, "ShadowTemple_RoomB2FC_Cleared"},
    {0xc2f609de, false, "ShadowTemple_RoomB3FB4FB_Cleared"},
    {0x4046633c, false, "ShadowTemple_RoomB3FB4FC_Cleared"},
    {0x9e8f765e, false, "ShadowTemple_RoomB3FB4FD_Cleared"},
    {0xf2b38f41, false, "ShadowTemple_RoomB3FB4FE_Cleared_01"},
    {0xab88c470, false, "ShadowTemple_RoomB3FB4FE_Cleared_All"},
    {0x6da58703, false, "ShadowTemple_RoomB3FB4FF_DefeatKeith"},
    {0x66180d0c, false, "ShadowTemple_RoomB3FB4FH_Cleared"},
    {0x5fa86491, false, "ShadowTemple_RoomB3FB4FI_Cleared"},
    {0x2c209dbf, false, "ShadowTemple_RoomB3FB4FI_DefeatRedead"},
    {0xfd32df00, false, "ShadowTemple_RoomB3FB4FJ_IsTowerBreak"},
    {0xed32e617, false, "ShadowTemple_RoomB3FB4FJ_TowerBreak_Group01"},
    {0xb187ef8d, false, "ShadowTemple_RoomB3FB4FJ_TowerBreak_Group02"},
    {0xa4f02c90, false, "ShadowTemple_RoomB3FB4FL_Cleared"},
    {0x2190ae8e, false, "ShadowTemple_RoomB3FB4FL_DefeatFloormaster_Truth"},
    {0xe8603235, false, "ShadowTemple_RoomB3FB4FM_Cleared"},
    {0x32444c62, false, "ShadowTemple_RoomB3FB4FN_Cleared"},
    {0x559da429, false, "ShadowTemple_RoomB3FB4FP_Cleared"},
    {0xe53a50c5, false, "ShadowTemple_RoomB3FB4F_OpenCounter"},
    {0x461327a8, false, "ShadowTemple_Room_01_GimmickClear"},
    // The room 1 statue's right direction (sync-holes sweep p3; its AI, Obj_ShadowTemple_Statue_A_01.root): picked at
    // random by each game (QueryMathRandomS32Once; -1 = not picked yet) and saved, and it also says which skull candle
    // is the true one. The statue's turns are shared (IsCapstan), so its answer must be too. Read as the statue loads.
    {0x085b41e8, true, "ShadowTemple_Statue_CorrectIndex"},
    {0xfdd4db41, false, "SpiritTemple_Adult_NaviGuideTimeTemple"},
    {0x09ed9480, false, "SpiritTemple_Level_Room_07_AppearEnemy"},
    {0x754623ed, false, "SpiritTemple_Level_Room_07_DefeatEnemy"},
    {0x874c0e3e, false, "SpiritTemple_Level_Room_15_AppearEnemy"},
    {0xb9bb5595, false, "SpiritTemple_Level_Room_15_DefeatEnemy"},
    {0x99df827b, false, "SpiritTemple_Level_Room_15_DefeatEnemy_02"},
    {0x7897d233, false, "SpiritTemple_Level_Room_31_AreaCheck1"},
    {0x9f13b0a1, false, "SpiritTemple_Level_Room_31_AreaCheck2"},
    {0x4efc06b7, false, "SpiritTemple_Level_Room_32_AppearEnemy_02"},
    {0xe4052ee8, false, "SpiritTemple_Room01_MovableBox_Fit"},
    {0x6f951499, false, "SpiritTemple_Room02_Unlocked"},
    {0xf2a61eb8, false, "SpiritTemple_Room03_BoardNet_On"},
    {0x3384ef00, false, "SpiritTemple_Room04_EnemyDestroy"},
    {0x8455b777, false, "SpiritTemple_Room04_FireSet"},
    {0xabd74cf1, false, "SpiritTemple_Room04_Unlocked"},
    {0xbd225a42, false, "SpiritTemple_Room05_BoardNet_On"},
    {0xb20d85dd, false, "SpiritTemple_Room05_SilverTokenAppeared"},
    {0xb18c7e94, false, "SpiritTemple_Room05_TBox_On"},
    {0x7ea7424d, false, "SpiritTemple_Room06_Unlocked"},
    {0x392e5cd9, false, "SpiritTemple_Room07_TBox_On"},
    {0xeaa23cd1, false, "SpiritTemple_Room07_Unlocked"},
    {0x7675bcde, false, "SpiritTemple_Room07_climbed"},
    {0xd18848f6, false, "SpiritTemple_Room08_AmosRightPosition"},
    {0x47f76ba4, false, "SpiritTemple_Room08_StepSwitchOnLink"},
    {0x7a47ba31, false, "SpiritTemple_Room08_StepSwitch_Reverse"},
    {0xe688b6ee, false, "SpiritTemple_Room08_TBox_On_01"},
    {0x2c0072f2, false, "SpiritTemple_Room08_TBox_On_03"},
    {0xe9f2539b, false, "SpiritTemple_Room08_Unlocked_00"},
    {0xbca3b267, false, "SpiritTemple_Room08_Unlocked_01"},
    {0x44bd0cd7, false, "SpiritTemple_Room08_Unlocked_02"},
    {0x4031c443, false, "SpiritTemple_Room08_Unlocked_04"},
    {0x42fa40c0, false, "SpiritTemple_Room08_Unlocked_05"},
    {0xb6972d70, false, "SpiritTemple_Room08_Unlocked_06"},
    {0xa9f120ae, false, "SpiritTemple_Room10_BeamosAirWall"},
    {0x168522b6, false, "SpiritTemple_Room10_Candle_On"},
    {0xf858be47, false, "SpiritTemple_Room10_SilverTokenAppeared"},
    {0x834c77fa, false, "SpiritTemple_Room10_Unlocked"},
    {0xd3e061df, false, "SpiritTemple_Room11_Unlocked"},
    {0x458618d5, false, "SpiritTemple_Room12_ChairBroken"},
    {0x05fc38ec, false, "SpiritTemple_Room12_FightBegain"},
    {0x5c803937, false, "SpiritTemple_Room12_PillarBroken_01"},
    {0xa898ff30, false, "SpiritTemple_Room12_PillarBroken_02"},
    {0xaf3c0742, false, "SpiritTemple_Room12_PillarBroken_03"},
    {0x5407c41d, false, "SpiritTemple_Room12_PillarBroken_04"},
    {0x4f965b72, false, "SpiritTemple_Room12_PillarBroken_05"},
    {0x4b0b3c6c, false, "SpiritTemple_Room12_PillarBroken_06"},
    {0x920429ac, false, "SpiritTemple_Room12_Unlocked"},
    {0x918ed889, false, "SpiritTemple_Room14_Unlocked_01"},
    {0x98934ca7, false, "SpiritTemple_Room14_Unlocked_02"},
    {0x5ecb991c, false, "SpiritTemple_Room15_TBox_On"},
    {0x46c97e5d, false, "SpiritTemple_Room15_TBox_On_01"},
    {0x152c570c, false, "SpiritTemple_Room16_SilverTokenAppeared"},
    {0x849f96bd, false, "SpiritTemple_Room16_TimeBoxRight_Appeared"},
    {0xdc943ffa, false, "SpiritTemple_Room16_Unlocked"},
    {0x5f6cc5c9, false, "SpiritTemple_Room17_TBox_Open"},
    {0x499e448b, false, "SpiritTemple_Room19_Climbed"},
    {0xbfc10905, false, "SpiritTemple_Room19_LightSwitch_On_01"},
    {0x7c294bee, false, "SpiritTemple_Room19_LightSwitch_On_02"},
    {0x0f91b475, false, "SpiritTemple_Room19_LightSwitch_On_03"},
    {0xefdf00a1, false, "SpiritTemple_Room19_LightSwitch_On_04"},
    {0x155085f2, false, "SpiritTemple_Room20_MovableBox_Fit_01"},
    {0x0f223686, false, "SpiritTemple_Room20_MovableBox_Fit_02"},
    {0xef45ea4d, false, "SpiritTemple_Room22_BeamosDead"},
    {0x40160b26, false, "SpiritTemple_Room22_FireSet"},
    {0x99357d5d, false, "SpiritTemple_Room22_MarkBlock_Appear"},
    {0xe0103d5e, false, "SpiritTemple_Room22_Unlocked_01"},
    {0x40c7c1fe, false, "SpiritTemple_Room22_Unlocked_02"},
    {0x95d04a67, false, "SpiritTemple_Room23_IsStepOn"},
    {0x3092549d, false, "SpiritTemple_Room23_StepSwitchOnAmos"},
    {0x34b3abc9, false, "SpiritTemple_Room23_StepSwitchOnLink"},
    {0x79155dc5, false, "SpiritTemple_Room23_Unlocked_01"},
    {0x843a7bc0, false, "SpiritTemple_Room23_Unlocked_02"},
    {0x2dd3c895, false, "SpiritTemple_Room25_ChairBroken"},
    {0xcbb6bb5b, false, "SpiritTemple_Room25_FightBegain"},
    {0xf1fbb523, false, "SpiritTemple_Room25_PillarBroken_01"},
    {0x9e78ec13, false, "SpiritTemple_Room25_PillarBroken_02"},
    {0xe371a1ae, false, "SpiritTemple_Room25_PillarBroken_03"},
    {0x2d1c157c, false, "SpiritTemple_Room25_PillarBroken_04"},
    {0x36be5700, false, "SpiritTemple_Room25_PillarBroken_05"},
    {0x1ae9099a, false, "SpiritTemple_Room25_PillarBroken_06"},
    {0x42773288, false, "SpiritTemple_Room25_Unlocked"},
    {0x711d0555, false, "SpiritTemple_Room27_TBox_Open"},
    {0x82175b29, false, "SpiritTemple_Room28_EnemyAppear"},
    {0x1bbdbfd2, false, "SpiritTemple_Room28_EnemyDefeat"},
    {0xc8fa09bf, false, "SpiritTemple_Room28_EnemyDefeat_01"},
    {0x06908630, false, "SpiritTemple_Room29_Unlocked"},
    {0xbc8d4ca2, false, "SpiritTemple_Room30_Floor_On"},
    {0xbce54e80, false, "SpiritTemple_Room30_TBox_Appear"},
    {0xe5395d99, false, "SpiritTemple_Room30_TBox_Open"},
    {0xbe97f49d, false, "SpiritTemple_Room30_TrickyDoor_Defeat"},
    {0x6fdf77b4, false, "SpiritTemple_Room31_Lift_On"},
    {0x48b9b934, false, "SpiritTemple_Room31_LightHit_After"},
    {0x9b180729, false, "SpiritTemple_Room31_Unlocked"},
    {0x79d251c2, false, "SpiritTemple_Room32_TBox_On"},
    {0xc363cce0, false, "SpiritTemple_Room33_ChairBroken"},
    {0x645219ca, false, "SpiritTemple_Room33_PillarBroken_01"},
    {0xbac4d934, false, "SpiritTemple_Room33_PillarBroken_02"},
    {0xedce8948, false, "SpiritTemple_Room33_PillarBroken_03"},
    {0x295ad2ca, false, "SpiritTemple_Room33_PillarBroken_04"},
    {0x55728c51, false, "SpiritTemple_Room33_PillarBroken_05"},
    {0xd99d3c91, false, "SpiritTemple_Room33_PillarBroken_06"},
    {0x5eb654bd, false, "WaterTemple_DarkLinkRoom_Locked"},
    {0x8341428a, false, "WaterTemple_DarkLink_Death"},
    {0xee3c66d4, false, "WaterTemple_DefeatDarkLinkAndGo"},
    {0xab74fd3c, false, "WaterTemple_EmitGatePillar"},
    {0xfdae7d4e, false, "WaterTemple_Room00_00"},
    {0xa5c6be9b, false, "WaterTemple_Room00_OpenDoor1F"},
    {0xc3a7d1f6, false, "WaterTemple_Room00_ShootSwitchOnce"},
    {0xbeb09982, true, "WaterTemple_Room00_WaterLevel"},
    {0x236cee78, false, "WaterTemple_Room02_00"},
    {0xdee97c7c, false, "WaterTemple_Room02_Cleared"},
    {0xc56265f6, false, "WaterTemple_Room02_GetSmallKey"},
    {0xbe74ac5c, false, "WaterTemple_Room02_IsBottom"},
    {0x7b28d78a, false, "WaterTemple_Room02_Spike01_Alive"},
    {0xc7987b5a, false, "WaterTemple_Room02_Spike02_Alive"},
    {0x139e13be, false, "WaterTemple_Room02_Spike03_Alive"},
    {0x1a599e81, false, "WaterTemple_Room03_00"},
    {0xcaa2f59e, false, "WaterTemple_Room03_01"},
    {0x1cdf1892, false, "WaterTemple_Room04_00"},
    {0x1768174a, false, "WaterTemple_Room04_01"},
    {0x8931291f, false, "WaterTemple_Room04_Stinger01"},
    {0x961f8f59, false, "WaterTemple_Room04_Stinger02"},
    {0x91d75f8b, false, "WaterTemple_Room04_Stinger03"},
    {0xd6e21722, false, "WaterTemple_Room04_Stinger04"},
    {0xe28b6566, false, "WaterTemple_Room05_Cleared"},
    {0x9067d036, false, "WaterTemple_Room05_InRoom"},
    {0x56bb0a9d, false, "WaterTemple_Room06_00"},
    {0x921bbf4c, false, "WaterTemple_Room06_Cleared"},
    {0x3f7ecd36, false, "WaterTemple_Room07_00"},
    {0xd6dc2e45, false, "WaterTemple_Room07_Cleared"},
    {0x924bc345, false, "WaterTemple_Room07_ReactionFlag"},
    {0x4d83d208, false, "WaterTemple_Room08_ClearSound"},
    {0x0374071e, false, "WaterTemple_Room08_Cleared"},
    {0xd492a7af, false, "WaterTemple_Room08_GetSmallKey"},
    {0x59906535, false, "WaterTemple_Room08_OpenShutterBySwitch"},
    {0xf522ece1, false, "WaterTemple_Room08_RoomIn"},
    {0x851a3c2c, false, "WaterTemple_Room10_00"},
    {0xbda9fc0f, false, "WaterTemple_Room10_01"},
    {0xb86b32f0, false, "WaterTemple_Room10_Cleared"},
    {0x71b8ef80, false, "WaterTemple_Room10_SwitchTektite"},
    {0x930b0fdc, false, "WaterTemple_Room12_ShellBladeDeath"},
    {0xf7e49728, false, "WaterTemple_Room14_00"},
    {0xf9211aed, false, "WaterTemple_Room14_ClearSound"},
    {0x071aea02, false, "WaterTemple_Room14_Cleared"},
    {0x51ec916a, false, "WaterTemple_Room14_DemoClearSound"},
    {0x763a4ec8, false, "WaterTemple_Room14_Demo_StepSwitch"},
    {0xde971aa8, false, "WaterTemple_Room14_Mapicon"},
    {0x966b5e4d, false, "WaterTemple_Room14_SwitchPushed"},
    {0x4e294123, false, "WaterTemple_Room14_SwitchPushedByBlock"},
    {0x10ee3e50, false, "WaterTemple_Room14_SwitchPushedHeavyBoots"},
    {0x2fb759bf, false, "WaterTemple_Room15_00"},
    {0x7a71e919, false, "WaterTemple_Room15_Cleared"},
    {0xcd5f784f, false, "WaterTemple_Room15_DefeatTektite"},
    {0xe331f321, false, "WaterTemple_Room16_GetSmallKey"},
    {0xeb9afdb3, false, "WaterTemple_Room17_00"},
    {0x9222392c, false, "WaterTemple_Room17_01"},
    {0x4b9c4e36, false, "WaterTemple_Room17_Cleared"},
    {0x24d15ea2, false, "WaterTemple_Room17_GetSmallKey"},
    {0x68898fa0, false, "WaterTemple_Room17_Landed"},
    {0x36541cea, false, "WaterTemple_Room17_PondOut"},
    {0x8db0a167, false, "WaterTemple_Room17_ReactionFlag"},
    {0xa1194afb, false, "WaterTemple_Room18_Cleared"},
    {0x588ab25f, false, "WaterTemple_Room18_GetSmallKey"},
    {0x8b3d9f3c, false, "WaterTemple_Room18_Tresure"},
    {0x8b90e814, false, "WaterTemple_Room20_00"},
    {0x21d51fa6, false, "WaterTemple_Room20_01"},
    {0x46771d44, false, "WaterTemple_Room20_02"},
    {0x54c6320c, true, "WaterTemple_Room20_AnswerPos"},
    {0x2c74698a, false, "WaterTemple_Room20_EnterByLongshot"},
    {0xd910e1e8, false, "WaterTemple_Room20_EnterTheRoom"},
    {0x0ec96f6d, false, "WaterTemple_Room20_GetSmallKey"},
    {0x373bee4c, false, "WaterTemple_Room21_01"},
    {0x177adc78, false, "WaterTemple_Room21_GetSmallKey"},
    {0xe0c137ad, false, "WaterTemple_Room21_OpenShutterBySwitch"},
    {0xf8561347, false, "WaterTemple_Room22_Cleared"},
    {0x9a483cf7, false, "WaterTemple_Room23_Cleared"},
    {0xfa2798b1, false, "WaterTemple_Room23_LightSwitch"},
    {0xd6991798, false, "WaterTemple_SkipWaterChange"},
    {0xa16f6696, false, "WaterTemple_WaterLevelChange01"},
    {0x2a8640b7, false, "WaterTemple_WaterLevelChange02"},
    {0xa4456820, false, "WaterTemple_WaterLevelChange03"},
    {0xd6ed78c9, false, "WaterTemple_Waterlevelrise_Room06"},
    // Softlock audit: saved room state the prefix scan missed, because the
    // game spells the dungeon another way (Insidejabujabu_, Firetemple_,
    // Foresttemple_) or puts it after Gimmick_ (the enemies-beaten shutters).
    // Left out: the Room7 area sensors (_InsideArea, _NearTheSwitch*: set true and
    // false from where a player or Ruto is), Room7_Switch2_OnlyLinkOrLuto (Ruto),
    // two-way state a switch or torch HOLDS (the Water Temple torch shutters
    // Gimmick_Ignition_Open_*, Jabu-Jabu's Room 17 stone switch and Room 7's
    // first switch, Insidejabujabu_Room7_01_Cleared: the game with nobody on
    // its switch would write it back) and the Spirit Temple stone
    // tablets (what Link reads, not room state).
    // Jabu-Jabu's Room 14 water IS shared (fable-g3-objects, issue 249): the two
    // flags are the saved state of placement groups (the scene's PlgGdTable: the
    // water plane and the enemy air walls, each moved by its
    // GroundControlActor_ResidentMoveTo when the flag changes), so the flag is
    // the water's only input. Its room graph (Room_14_Prefab_90a1) sets them
    // once per press, true or false, and only while our own switch is pressed
    // AND the flag has the other value, so a game whose switch nobody stands on
    // never writes them back. Not Gimmick_Insidejabujabu_Updown_MoveWaterSwitch:
    // that one arms each game's own switch (set when it is let go).
    {0xdd4e1676, false, "Firetemple_SongOfTimeBlock_A_01_Disappearance"},
    {0x2312e749, false, "Foresttemple_SongOfTimeBlock_A_01_Disappearance"},
    {0xdba3c3ef, false, "Gimmick_DefeatEnemy_Open_DodongoCave_01"},
    {0xccf631b5, false, "Gimmick_DefeatEnemy_Open_DodongoCave_02"},
    {0xf764d7da, false, "Gimmick_DefeatEnemy_Open_FireTemple_01"},
    {0x950d163c, false, "Gimmick_DefeatEnemy_Open_FireTemple_02"},
    {0x8689ff41, false, "Gimmick_DefeatEnemy_Open_FireTemple_02_CounterOff"},
    {0x09efdbb8, false, "Gimmick_DefeatEnemy_Open_FireTemple_03"},
    {0x7a0dfb05, false, "Gimmick_DefeatEnemy_Open_ForestTemple_01"},
    {0x0ad068f9, false, "Gimmick_DefeatEnemy_Open_ForestTemple_02"},
    {0x936fce7b, false, "Gimmick_DefeatEnemy_Open_ForestTemple_03"},
    {0x54184cc6, false, "Gimmick_DefeatEnemy_Open_ForestTemple_05"},
    {0x77e573a4, false, "Gimmick_DeleteFire_FireTemple"},
    {0xc517f1b5, false, "Gimmick_Insidejabujabu_Updown_MoveWater"},
    {0x4358c335, false, "Gimmick_Insidejabujabu_down_MoveWater"},
    {0x482f8dd4, false, "Insidejabujabu_Gimmick_Room12_Treasure"},
    {0x90629ec0, false, "Insidejabujabu_Gimmick_Room7Event"},
    {0x2d748eb5, false, "Insidejabujabu_Room0_Cleared"},
    {0x64513208, false, "Insidejabujabu_Room10_Cleared"},
    {0x587e4130, false, "Insidejabujabu_Room11_Cleared"},
    {0x76f26ef4, false, "Insidejabujabu_Room12_Cleared"},
    {0xeddaa0bd, false, "Insidejabujabu_Room14_Cleared"},
    {0x2ea0d05d, false, "Insidejabujabu_Room1_Cleared"},
    {0x695a1137, false, "Insidejabujabu_Room5_Cleared"},
    {0xd3cbed11, false, "Insidejabujabu_Room7_Cleared"},
    {0xfb335d8a, false, "Insidejabujabu_Room8_Cleared"},
    {0xed5247fb, false, "Insidejabujabu_Room9_Cleared"},
    // Also (softlock audit, second pass): the Fire Temple's Goron cell shutters (named
    // after the Goron, in the scene's PlgGdTable) and the dungeon gimmick scenes a room's own logic reads
    // for its end state (Dodongo's broken stair, the Fire Temple hammer stair, Forest
    // Room 16, Water Room 17's pond, Ganon's Castle lift rock and tower barrier).
    // Story scenes stay out, and so do the Forest Temple corridor (Dm_ForestTemple_0007,
    // one-way) and the boss intro (Dm_Deku_BossIn, dungeons-boss.md).
    {0x6e021914, false, "HavePlayedEvent.Dm_DodongoCave_0010"},
    {0xd55d4cba, false, "HavePlayedEvent.Dm_FireTemple_0029"},
    {0x8d604980, false, "HavePlayedEvent.Dm_ForestTemple_0010"},
    {0x40cc8f08, false, "HavePlayedEvent.Dm_ForestTemple_0014"},
    {0xe7470f91, false, "HavePlayedEvent.Dm_InsideGanonCastle_0035"},
    {0xa77c636f, false, "HavePlayedEvent.Dm_InsideGanonCastle_0090"},
    {0x95228e5a, false, "HavePlayedEvent.Dm_WaterTemple_0010"},
    {0x4a022de3, false, "HavePlayedEvent.Dm_WaterTemple_0015"},
    // Ruto leaves room 17 by it (one-way, set by her meeting's flow only). Not shared, she stood there for good, with
    // her meeting's area gone, for a player who got the meeting's played flag from another game.
    {0xa54c7399, false, "Npc_Zora_Ruto_Adult_FastTouch"},
    {0x023e190f, false, "Npc_Goron_001_ShutterisOpen"},
    {0x7b118b57, false, "Npc_Goron_002_ShutterisOpen"},
    {0x92cb9a2f, false, "Npc_Goron_003_ShutterisOpen"},
    {0x61b1a755, false, "Npc_Goron_004_ShutterisOpen"},
    {0x72ff8447, false, "Npc_Goron_005_ShutterisOpen"},
    {0x69aeba66, false, "Npc_Goron_007_ShutterisOpen"},
    {0xd6a8c454, false, "Npc_Goron_008_ShutterisOpen"},
    {0x1d5d75c3, false, "Npc_Goron_009_ShutterisOpen"},
    {0x6948b592, false, "Npc_Goron_010_ShutterisOpen"},
    // Mid-bosses beaten (bosses-next-a-2, the mid-boss end state, #241's shape): saved records of a mid-boss's death
    // named after the quest or the actor, so the prefix scan missed them. A game that was not there kept the mid-boss
    // alive in its save while the room's other flags said it was beaten. As "the boss beaten stays shared" above
    // (Dead Hand's BottomOfTheWell_Level_Room_06_Boss_Defeat). Big Octo's is set by its death in Jabu-Jabu Room 06
    // and read by Rooms 03, 06 and 07; the Iron Knuckle's by its death setting SageOfSpirit_MiddleBossEnd (with
    // SageOfSpirit Step08_01), read by Spirit Temple Room 33. Their _BossAppear / _BigOctoAppear (the fight started)
    // stay each game's own, as the boss rooms' shut-in flags (issue 148).
    {0x26c6448d, false, "Get_StoneOfWater_BigOctoDefeat"},
    {0xe9547a14, false, "Enemy_MiddleBoss_IronKnuckle_Nabooru_BossDefeat"},
    // Flag census (0.15.2). A freed Goron: _Delete unlocks the cell's chest, _Adult_FireTemple_Delete takes the
    // Goron and his air wall away. Only the freeing player's scene set them, so with the shutter shared the others
    // had an open cell, a Goron still in it and a locked chest.
    {0x963cce38, false, "Npc_Goron_001_Delete"},
    {0x7defc137, false, "Npc_Goron_002_Delete"},
    {0x453a0d7e, false, "Npc_Goron_003_Delete"},
    {0x4631d402, false, "Npc_Goron_004_Delete"},
    {0x5984f34c, false, "Npc_Goron_005_Delete"},
    {0xa5207b77, false, "Npc_Goron_007_Delete"},
    {0x7c6a945f, false, "Npc_Goron_008_Delete"},
    {0x0fa4811b, false, "Npc_Goron_009_Delete"},
    {0x20dc1f8a, false, "Npc_Goron_010_Delete"},
    {0x364ca911, false, "Npc_Goron_001_Adult_FireTemple_Delete"},
    {0x82f96c80, false, "Npc_Goron_002_Adult_FireTemple_Delete"},
    {0x483f6db0, false, "Npc_Goron_003_Adult_FireTemple_Delete"},
    {0xdd85b926, false, "Npc_Goron_004_Adult_FireTemple_Delete"},
    {0x7dd185ea, false, "Npc_Goron_005_Adult_FireTemple_Delete"},
    {0x8cb3fdb7, false, "Npc_Goron_007_Adult_FireTemple_Delete"},
    {0x05f23212, false, "Npc_Goron_008_Adult_FireTemple_Delete"},
    {0xa3b2eb1c, false, "Npc_Goron_009_Adult_FireTemple_Delete"},
    {0xa4e7353f, false, "Npc_Goron_010_Adult_FireTemple_Delete"},
    // The Forest Temple's Poe sisters: the pictures all shot (_Appears) and the sister let out (_Generate). Their
    // defeats and chests were shared, not these: a player who was elsewhere had the pictures to shoot again.
    {0xfa3e8797, false, "Second_Daughter_Appears"},
    {0x16282cdb, false, "Second_Daughter_Generate"},
    {0x4c6d1baf, false, "Third_Daughter_Appears"},
    {0x71ac9d84, false, "Third_Daughter_Generate"},
    {0xaec3a41f, false, "Eldest_Daughter_Generate"},
});

// Every placement in a dungeon's Banc files (Banc/<Dungeon>/*.bcett.byml)
// whose Hash is a Bool64bitKey of GameDataList with ResetTypeValue 24, the
// saved type: chests, silver rupees and their counters, the rooms' enemy
// counters (a room cleared), cracked walls and floors, burnt webs, red ice,
// Gold Skulltulas, heart containers. Types 88 and 280 (pots, enemies) come
// back on a scene load and type 25 (scrubs, fairy fountains) is left out.
constexpr std::array kKeys = std::to_array<Key>({
    {0x35fb354fac262d36, "BottomOfTheWell", "Enemy_Skulltula_Gold"},
    {0x6789388e9fb9c92c, "BottomOfTheWell", "Enemy_Skulltula_Gold"},
    {0xa8d6182a5c956e16, "BottomOfTheWell", "Enemy_Skulltula_Gold"},
    {0x80ecca5d75988348, "BottomOfTheWell", "Land_Well_Waterfall_A_01"},
    {0x19efe249f4e7cb1d, "BottomOfTheWell", "Land_Well_Waterfall_A_02"},
    {0x4baa4540aecee169, "BottomOfTheWell", "Land_Well_Waterfall_A_02"},
    {0x8b5b5ef5ae3de448, "BottomOfTheWell", "Land_Well_Waterfall_A_02"},
    {0xc0b14c3248aa3cf9, "BottomOfTheWell", "Land_Well_Waterfall_A_02"},
    {0x5a9784b0a3c5ee23, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0x7d3549ad1d36dcde, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0x7f17686b80e8a83c, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0x81a21b31ae754c80, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0x9a9d6ac73d23b195, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0x9faa6da82bcac846, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0xcaaabe276591753c, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0xf3455068db1b7320, "BottomOfTheWell", "Obj_BrokenRock_A_01"},
    {0x05d15a1e1d206e4d, "BottomOfTheWell", "Obj_EnemyCounter_A_09"},
    {0x688ba7ae82f7d174, "BottomOfTheWell", "Obj_RupeeToken_Silver"},
    {0x7e5292413b721c0a, "BottomOfTheWell", "Obj_RupeeToken_Silver"},
    {0xc7ac3c87b8dc3044, "BottomOfTheWell", "Obj_RupeeToken_Silver"},
    {0xd3fca295920aa56f, "BottomOfTheWell", "Obj_RupeeToken_Silver"},
    {0xda81b3878c1deae3, "BottomOfTheWell", "Obj_RupeeToken_Silver"},
    {0x08c44828386468bf, "BottomOfTheWell", "Obj_TBox_A_01"},
    {0x4b5a948bcf608499, "BottomOfTheWell", "Obj_TBox_A_01"},
    {0x5428ef06d6db4316, "BottomOfTheWell", "Obj_TBox_A_01"},
    {0x748a6f06e9487abb, "BottomOfTheWell", "Obj_TBox_A_01"},
    {0x7c8fdee01d0ef972, "BottomOfTheWell", "Obj_TBox_A_01"},
    {0x9758695f1fdc4a3c, "BottomOfTheWell", "Obj_TBox_A_01"},
    {0xb441c38683852b40, "BottomOfTheWell", "Obj_TBox_A_01"},
    {0x83602ac1d21befb2, "BottomOfTheWell", "Obj_TBox_A_02"},
    {0xcef0a7e181e1af55, "BottomOfTheWell", "Obj_TBox_A_02"},
    {0xe721a50e0511d8be, "BottomOfTheWell", "Obj_TBox_A_02_NoBake"},
    {0x0c2484b6cc20b4cd, "BottomOfTheWell", "Obj_TBox_A_06"},
    {0xa2a137bb90f701fa, "BottomOfTheWell", "Obj_TBox_GlassTruth_A_01"},
    {0x275da83c3d984241, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0x42d9f060b80675e4, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0x5eb22c964184da23, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0x8386f5c71b72145d, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0x8da4ce4e15e3f9e3, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0xa2c180f447e5ea0c, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0xd3286a953fa7e95d, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0xdf3f072f75ddfb06, "BottomOfTheWell", "Obj_Well_CandleStick_A_03"},
    {0xe6b8841ed81f8e60, "BottomOfTheWell", "Obj_silverRupeeCounter"},
    {0x0d53e429a1ef383d, "DodongoCavern", "Enemy_Skulltula_Gold"},
    {0x10434342a3917ebd, "DodongoCavern", "Enemy_Skulltula_Gold"},
    {0x3f5b150f16d84603, "DodongoCavern", "Enemy_Skulltula_Gold"},
    {0x758ce7b4868447fb, "DodongoCavern", "Enemy_Skulltula_Gold"},
    {0xbdfe13c37f356829, "DodongoCavern", "Enemy_Skulltula_Gold"},
    {0x0cc962c2c29a53df, "DodongoCavern", "Obj_DodongoCave_CrackFloor_A_01"},
    {0x53291f3ecd641eb3, "DodongoCavern", "Obj_DodongoCave_CrackWall_A_01"},
    {0x1bd1d564496efb6a, "DodongoCavern", "Obj_DodongoCave_CrackWall_A_02"},
    {0xbadf217cb1ead1f8, "DodongoCavern", "Obj_DodongoCave_CrackWall_A_02"},
    {0x0ee46075ae271ed6, "DodongoCavern", "Obj_EnemyCounter_A_09"},
    {0x65d5ea266b8cc9cb, "DodongoCavern", "Obj_EnemyCounter_A_09"},
    {0x701373ec1ea18653, "DodongoCavern", "Obj_EnemyCounter_A_09"},
    {0xf2b264ed0d8f6c2d, "DodongoCavern", "Obj_EnemyCounter_A_09"},
    {0x5262cea56c53554d, "DodongoCavern", "Obj_Heart_Container"},
    {0x77750b6072f44277, "DodongoCavern", "Obj_TBox_A_01"},
    {0xaa0e8f651deeafa5, "DodongoCavern", "Obj_TBox_A_01"},
    {0x0bcd752563b0aa40, "DodongoCavern", "Obj_TBox_A_01_NoBake"},
    {0x6bbf538133fc2e17, "DodongoCavern", "Obj_TBox_A_01_NoBake"},
    {0x730ff8dc1ed0a3c9, "DodongoCavern", "Obj_TBox_A_02"},
    {0xa8c7127dd81a8bb9, "DodongoCavern", "Obj_TBox_A_02"},
    {0xf34e286424822e73, "DodongoCavern", "Obj_TBox_A_02"},
    {0x686c7d83d07add16, "DodongoCavern", "Obj_TBox_A_06"},
    {0xa0bdd6b7a2265cb1, "DodongoCavern", "Obj_TBox_A_06"},
    {0x19502403e3fc9836, "DodongoCavern", "WallCrack"},
    {0x3a4bff4f9d267270, "DodongoCavern", "WallCrack"},
    {0x3e99f43234a0c37a, "DodongoCavern", "WallCrack"},
    {0x4d89dbff231ef414, "DodongoCavern", "WallCrack"},
    {0x4e4bd51293a9330b, "DodongoCavern", "WallCrack"},
    {0x74c094b668d5397a, "DodongoCavern", "WallCrack"},
    {0xb7392d302fd0b4c4, "DodongoCavern", "WallCrack"},
    {0xc203f09a60d9d910, "DodongoCavern", "WallCrack"},
    {0xc3c60cec704906d4, "DodongoCavern", "WallCrack"},
    {0xcf76981a1b68e9e3, "DodongoCavern", "WallCrack"},
    {0xd182c5ca00760dfe, "DodongoCavern", "WallCrack"},
    {0xecc05d3a6ad8c4c9, "DodongoCavern", "WallCrack"},
    {0xf93c6dd164ca4148, "DodongoCavern", "WallCrack"},
    {0x4d1b7e35ca0c6484, "FireTemple", "Enemy_Skulltula_Gold"},
    {0x5e3ae6a7cf3ac292, "FireTemple", "Enemy_Skulltula_Gold"},
    {0x7f498ada1c2e9c7a, "FireTemple", "Enemy_Skulltula_Gold"},
    {0xb0f77b17cfb37458, "FireTemple", "Enemy_Skulltula_Gold"},
    {0xcc175a90e0014905, "FireTemple", "Enemy_Skulltula_Gold"},
    {0x83aa904bd49c65a2, "FireTemple", "Obj_BrokenRock_A_02"},
    {0x971770a1a9823ec8, "FireTemple", "Obj_BrokenRock_A_02"},
    {0xfc1d4d03da76a011, "FireTemple", "Obj_BrokenRock_A_02"},
    {0xa8906e79adeb7b16, "FireTemple", "Obj_EnemyCounter_A_01"},
    {0xb4340da23ca437ec, "FireTemple", "Obj_EnemyCounter_A_01"},
    {0xc69429d11b74b6ad, "FireTemple", "Obj_EnemyCounter_A_01"},
    {0xeb7451780727efe6, "FireTemple", "Obj_EnemyCounter_A_01"},
    {0x45e6f6d0c516d2e9, "FireTemple", "Obj_FireTemple_CrackFloor_A_01"},
    {0x2fe3618a4e492710, "FireTemple", "Obj_FireTemple_CrackWall_A_01"},
    {0x3449e93b49816fb2, "FireTemple", "Obj_FireTemple_CrackWall_A_01"},
    {0x0151bd6b8700dddb, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x234206b69307d95f, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x92e017eed9f06fc9, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xc48dd1447da0462a, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xcd80840bfdc22c83, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xd405f307db501599, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xdf52cccb74511168, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xf4431985c472eb51, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x292965b444973c9b, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x37a850077268f359, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x4e30533ca608f1d0, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x5a1747d19c4f39a6, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x77c7866e3825d69f, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x788413bf369294dd, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x7f7a89e00cf87088, "FireTemple", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x0c2ba5e3c321fc94, "FireTemple", "Obj_Heart"},
    {0x984905640c1310c6, "FireTemple", "Obj_Heart"},
    {0x8389cafb1277d318, "FireTemple", "Obj_Heart_Container"},
    {0x0bf7cf354d5ab5a2, "FireTemple", "Obj_TBox_A_01"},
    {0x17a99b8b3e705af7, "FireTemple", "Obj_TBox_A_01"},
    {0x36cf66ad4f0b9d14, "FireTemple", "Obj_TBox_A_01"},
    {0x4e328fd6ca19fe0e, "FireTemple", "Obj_TBox_A_01"},
    {0x85b620f58f55317a, "FireTemple", "Obj_TBox_A_01"},
    {0x9203677a1637eb0b, "FireTemple", "Obj_TBox_A_01"},
    {0xae686b6127c55811, "FireTemple", "Obj_TBox_A_01"},
    {0xb3a812edc57747ca, "FireTemple", "Obj_TBox_A_01"},
    {0xd12ebfcc345aecd9, "FireTemple", "Obj_TBox_A_01"},
    {0xe8f2b9202396f6ec, "FireTemple", "Obj_TBox_A_01"},
    {0xebf2bc14b3a12fd2, "FireTemple", "Obj_TBox_A_01"},
    {0x7988dc941c3d29f8, "FireTemple", "Obj_TBox_A_01_NoBake"},
    {0x3330422225a7368f, "FireTemple", "Obj_TBox_A_02"},
    {0xa7b05ca3e496906e, "FireTemple", "Obj_TBox_A_02"},
    {0xe7f15bebc65f9252, "FireTemple", "Obj_TBox_A_02"},
    {0xc31f81a17795f048, "FireTemple", "Obj_TBox_A_03"},
    {0x1bf5f0176ef03bda, "ForestTemple", "Enemy_Skulltula_Gold"},
    {0x2aa39f00aaa2d331, "ForestTemple", "Enemy_Skulltula_Gold"},
    {0x984021bc20419ebe, "ForestTemple", "Enemy_Skulltula_Gold"},
    {0x99ca89963485df11, "ForestTemple", "Enemy_Skulltula_Gold"},
    {0xf46b1710ed0620d1, "ForestTemple", "Enemy_Skulltula_Gold"},
    {0x08b97cf063ef1790, "ForestTemple", "Obj_EnemyCounter_A_01"},
    {0x097ed1645f136ac2, "ForestTemple", "Obj_EnemyCounter_A_01"},
    {0xd281d33e371ed910, "ForestTemple", "Obj_EnemyCounter_A_01"},
    {0x220dfd24d377657f, "ForestTemple", "Obj_ForestTemple_GhostPicture_A_01"},
    {0x65a13433cab2576c, "ForestTemple", "Obj_ForestTemple_GhostPicture_A_01"},
    {0x710fb939c8ec802c, "ForestTemple", "Obj_ForestTemple_GhostPicture_A_01"},
    {0x247e847d987a58a4, "ForestTemple", "Obj_ForestTemple_GhostPicture_A_02"},
    {0x2fa95e25b53706d7, "ForestTemple", "Obj_ForestTemple_GhostPicture_A_02"},
    {0xcecb904eb49dddef, "ForestTemple", "Obj_ForestTemple_GhostPicture_A_02"},
    {0xff11593a22778e7e, "ForestTemple", "Obj_Heart_Container"},
    {0x62c96cba10a9da4e, "ForestTemple", "Obj_Ice_A_01"},
    {0xf13da6346db2aa7a, "ForestTemple", "Obj_Ice_A_01"},
    {0x1041dd4d83575dda, "ForestTemple", "Obj_TBox_A_01"},
    {0x5982ecccbb376369, "ForestTemple", "Obj_TBox_A_01"},
    {0x7d6fea9d6a023899, "ForestTemple", "Obj_TBox_A_01"},
    {0xd1caf4a18c8695b7, "ForestTemple", "Obj_TBox_A_01"},
    {0x2fa5e3dfba115737, "ForestTemple", "Obj_TBox_A_01_NoBake"},
    {0x68922f37569af70b, "ForestTemple", "Obj_TBox_A_01_NoBake"},
    {0xcd11547d5a93dbf6, "ForestTemple", "Obj_TBox_A_01_NoBake"},
    {0xdcf29a6f249b7191, "ForestTemple", "Obj_TBox_A_01_NoBake"},
    {0x2c0f7c71d105e427, "ForestTemple", "Obj_TBox_A_02"},
    {0x606e1ee44bb4262c, "ForestTemple", "Obj_TBox_A_02_NoBake"},
    {0x99cc40ac3c369908, "ForestTemple", "Obj_TBox_A_02_NoBake"},
    {0x49a3d494a379b083, "ForestTemple", "Obj_TBox_A_03_NoBake"},
    {0x4e13cc311cd04df4, "GanonCastle", "Enemy_Skulltula_Gold"},
    {0x067908a9d6e794cc, "GerudoTrainingGround", "Obj_EnemyCounter_A_01"},
    {0x251bffc54c021c15, "GerudoTrainingGround", "Obj_EnemyCounter_A_01"},
    {0x8abc5b12adb8d523, "GerudoTrainingGround", "Obj_EnemyCounter_A_01"},
    {0xae50bc4adcdd83e5, "GerudoTrainingGround", "Obj_EnemyCounter_A_01"},
    {0xbf1c4bf6c648bec2, "GerudoTrainingGround", "Obj_EnemyCounter_A_01"},
    {0x0e257e69a577d79c, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x3add743fc4803220, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x4e867494e104f1b7, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x4ec59e1c0030a996, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x5150d93fbdd01f4b, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x61408c1a5f60cb49, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xdfb806f299cdaa43, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xe2ebe1b428542a9c, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xe3e8c0193f9f543d, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xe739a6a5a160f769, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0xf19a58d227c91b09, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_01"},
    {0x0b34de64ba0032a4, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x40abfa11d5c8675d, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x5da91edf6db9d45e, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x5eba2d113408f599, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0x8816d85b922f3357, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0xe8976104161f70b2, "GerudoTrainingGround", "Obj_FireTemple_HammerSlipPillar_A_02"},
    {0xdf3f38237e1df2f9, "GerudoTrainingGround", "Obj_GerudoTrainingGround_CrackWall_A_01"},
    {0x0d9ab445c687af84, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x0e741bc26e2c0697, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x1da71f60ac02ec12, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x1eeb356140284a18, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x4ab44ec9fa62841e, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x5ac73f3cfe149f5e, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x77f9feaac7f28534, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x8912e1b8bd3d49dc, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x8d3d7bd0aff53a04, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x97634124f088e7d8, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xb3d7d0be8bee7bd0, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xb72a84ab06a5d986, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xc7f53b9e70b909ba, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xcf018cf2c0d86a7e, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xd48bf013feb195ab, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xd504cad432df6c2d, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xddb014e95fd519b3, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xe09a166c192d8995, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xe88c4cd905220761, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0xef4878d7320239f1, "GerudoTrainingGround", "Obj_RupeeToken_Silver"},
    {0x02b982471f5248d3, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x1a22008b43943930, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x340b800b9af46da8, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x3bf55116610cd9f8, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x3cadc194d595b9a3, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x719b95b90a9d76fa, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x898c124383c0ad0f, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x94720782c821ae21, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0xa079b1b091faf40f, "GerudoTrainingGround", "Obj_TBox_A_01"},
    {0x21d0c63ae1970637, "GerudoTrainingGround", "Obj_TBox_A_01_NoBake"},
    {0x3397f157a95cb936, "GerudoTrainingGround", "Obj_TBox_A_01_NoBake"},
    {0x3eb89d2265745041, "GerudoTrainingGround", "Obj_TBox_A_01_NoBake"},
    {0x415c4dae2d3990cc, "GerudoTrainingGround", "Obj_TBox_A_01_NoBake"},
    {0x5fb9df4f1ab34ff5, "GerudoTrainingGround", "Obj_TBox_A_01_NoBake"},
    {0xa32161766e5a9960, "GerudoTrainingGround", "Obj_TBox_A_01_NoBake"},
    {0xbb5ea265515c11c0, "GerudoTrainingGround", "Obj_TBox_A_01_NoBake"},
    {0x1af01d8f10ce451a, "GerudoTrainingGround", "Obj_TBox_A_02"},
    {0x6d60b2f312e38b28, "GerudoTrainingGround", "Obj_TBox_A_04"},
    {0x95180dd9690395e4, "GerudoTrainingGround", "Obj_TBox_A_06"},
    {0xa223e49f14d4546f, "GerudoTrainingGround", "Obj_TBox_A_06"},
    {0x44db1a332e1181a1, "GerudoTrainingGround", "Obj_TBox_A_06_NoBake"},
    {0x49f747e3fdb01997, "GerudoTrainingGround", "Obj_TBox_GlassTruth_A_01"},
    {0x9b30befed364e110, "GerudoTrainingGround", "Obj_TBox_GlassTruth_A_01"},
    {0x12dfff252bc20a2f, "GerudoTrainingGround", "Obj_silverRupeeCounter"},
    {0x583974f20da1c7ca, "GerudoTrainingGround", "Obj_silverRupeeCounter"},
    {0xb1f683aa91daf209, "GerudoTrainingGround", "Obj_silverRupeeCounter"},
    {0xf6280b38b3266c26, "GerudoTrainingGround", "Obj_silverRupeeCounter"},
    {0x165fc0bc0aca1f6c, "IceCavern", "Enemy_Skulltula_Gold"},
    {0x63701a2cf70b201c, "IceCavern", "Enemy_Skulltula_Gold"},
    {0xcdb49f5d0a67fcf6, "IceCavern", "Enemy_Skulltula_Gold"},
    {0x5ef49c004cac67df, "IceCavern", "Obj_EnemyCounter_A_01"},
    {0x8c03a733e65cef5d, "IceCavern", "Obj_EnemyCounter_A_06"},
    {0xc151edf5986cb613, "IceCavern", "Obj_EnemyCounter_A_06"},
    {0x2c6b412d1c15fb39, "IceCavern", "Obj_RedIce_A_01"},
    {0x5df0068f80843480, "IceCavern", "Obj_RedIce_A_01"},
    {0x755920da9d4a6670, "IceCavern", "Obj_RedIce_A_01"},
    {0xa43dbf0fcdf0d18c, "IceCavern", "Obj_RedIce_A_01"},
    {0xeacfbcad0d84dd32, "IceCavern", "Obj_RedIce_A_01"},
    {0x55e14c82f8075525, "IceCavern", "Obj_RedIce_A_04"},
    {0xa981fb07a128d53b, "IceCavern", "Obj_RedIce_A_04"},
    {0xdfeae6f4ec13ac00, "IceCavern", "Obj_RedIce_A_04"},
    {0x53067df80cac6a65, "IceCavern", "Obj_RedIce_A_06"},
    {0xf9cec129a94d9f52, "IceCavern", "Obj_RedIce_A_06"},
    {0x9b0deca9352065e4, "IceCavern", "Obj_RedIce_A_07"},
    {0xffdd1a10bcf27ee3, "IceCavern", "Obj_RedIce_A_08"},
    {0xa8a8a4f1bdaa9df0, "IceCavern", "Obj_RedIce_A_09"},
    {0x2d106890d9d01132, "IceCavern", "Obj_RupeeToken_Silver"},
    {0x5af593e74aea3040, "IceCavern", "Obj_RupeeToken_Silver"},
    {0x5f68e628665584d6, "IceCavern", "Obj_RupeeToken_Silver"},
    {0x648096aeed9365dd, "IceCavern", "Obj_RupeeToken_Silver"},
    {0x662045239dbbe63a, "IceCavern", "Obj_RupeeToken_Silver"},
    {0x7633db754459d19d, "IceCavern", "Obj_RupeeToken_Silver"},
    {0x8d204d97a565b776, "IceCavern", "Obj_RupeeToken_Silver"},
    {0xa6b41aa8827c975c, "IceCavern", "Obj_RupeeToken_Silver"},
    {0xc066e1f9eb643d09, "IceCavern", "Obj_RupeeToken_Silver"},
    {0xffa5887336519e97, "IceCavern", "Obj_RupeeToken_Silver"},
    {0x3949ee033ed95498, "IceCavern", "Obj_TBox_A_01"},
    {0x9f93f42b07b595af, "IceCavern", "Obj_TBox_A_02"},
    {0xbbeee5ed57d3abd0, "IceCavern", "Obj_TBox_A_02"},
    {0x5f311732ca6be0f4, "IceCavern", "Obj_TBox_A_02_NoBake"},
    {0xaf0a7a17099f8d19, "IceCavern", "Obj_silverRupeeCounter_03"},
    {0x8513f43d7c5488e0, "IceCavern", "Obj_silverRupeeCounter_05"},
    {0x04079de995134f64, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0x361dbb19be206751, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0x4671072389d3a00c, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0x4be9a3214e335fed, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0x773fb0e1e9fab955, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0x923eb88a77ffa793, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0xb161a97a96a9a39a, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0xb21e0b489ef84dd0, "InsideGanonCastle", "Obj_EnemyCounter_A_01"},
    {0x9b6e19d3f2a18dbd, "InsideGanonCastle", "Obj_InsideGanonCastle_SpiderWeb_A_01"},
    {0x4d9e13964a6f97bd, "InsideGanonCastle", "Obj_RedIce_A_04"},
    {0x9b56ea910dab7f8d, "InsideGanonCastle", "Obj_RedIce_A_04"},
    {0x0feb38734016a7b5, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x17694182d88f582e, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x347ae3e058ec62d6, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x35cf343928020beb, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x3faf930737b10184, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x659c7851d834bd73, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x696eb2dc0f8b34e8, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x6bc709478dcf5743, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x705fb316106b0b6c, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x75167baf8c4eb3cd, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x7727295e5ac90fbc, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x8b8068232007db4d, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x9b10adddb3cbc666, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0xa3f9adac302829e1, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0xa97840fb17023abc, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0xb37960fe859686fe, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0xb4e81d00864d3e86, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0xcd4013a340fcd219, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0xed8772ded0ab12de, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0xf1fa4913c187d43a, "InsideGanonCastle", "Obj_RupeeToken_Silver"},
    {0x0e4a45a510ad6148, "InsideGanonCastle", "Obj_TBox_A_01"},
    {0x678d9ffc5389d2ff, "InsideGanonCastle", "Obj_TBox_A_01"},
    {0xc2efa1563584d93b, "InsideGanonCastle", "Obj_TBox_A_01"},
    {0xc7e7e5400add48ae, "InsideGanonCastle", "Obj_TBox_A_01"},
    {0xfda77bc1cd57461c, "InsideGanonCastle", "Obj_TBox_A_01"},
    {0x41b13f78b6c5b10c, "InsideGanonCastle", "Obj_TBox_A_01_NoBake"},
    {0x6d9f85b61029b1cb, "InsideGanonCastle", "Obj_TBox_A_01_NoBake"},
    {0xcfa53d0c7049a789, "InsideGanonCastle", "Obj_TBox_A_01_NoBake"},
    {0xeab8ef3e0eb98f97, "InsideGanonCastle", "Obj_TBox_A_01_NoBake"},
    {0xf50c7ad82f346cc6, "InsideGanonCastle", "Obj_TBox_A_02_NoBake"},
    {0xed345a357fd30226, "InsideGanonCastle", "Obj_TBox_A_03_NoBake"},
    {0x2d25a878403879e9, "InsideGanonCastle", "Obj_TBox_A_04"},
    {0x4f8d551f0b787fd1, "InsideGanonCastle", "Obj_TBox_A_04"},
    {0x9e4c30a740cafe9f, "InsideGanonCastle", "Obj_TBox_A_04"},
    {0xf6002fc210b8aa7f, "InsideGanonCastle", "Obj_TBox_A_04"},
    {0xd49f0a2e9f8f56af, "InsideGanonCastle", "Obj_TBox_GlassTruth_A_01"},
    {0x0e8fe67f2c220c0a, "InsideGanonCastle", "Obj_silverRupeeCounter"},
    {0x2047042424da1d32, "InsideGanonCastle", "Obj_silverRupeeCounter"},
    {0xe783f8096d7f4900, "InsideGanonCastle", "Obj_silverRupeeCounter"},
    {0xf813ac43a8b36922, "InsideGanonCastle", "Obj_silverRupeeCounter"},
    {0x9c95fd41b89c058a, "InsideJabuJabuBelly", "Enemy_Skulltula_Gold"},
    {0x9fc92497f014dbd5, "InsideJabuJabuBelly", "Enemy_Skulltula_Gold"},
    {0xc03f282ff60942b6, "InsideJabuJabuBelly", "Enemy_Skulltula_Gold"},
    {0xddd260afb6f2989a, "InsideJabuJabuBelly", "Enemy_Skulltula_Gold"},
    {0x6260ed5507d9c5a6, "InsideJabuJabuBelly", "Obj_EnemyCounter_A_05"},
    {0x65341956aef5a7ea, "InsideJabuJabuBelly", "Obj_EnemyCounter_A_05"},
    {0x894f9b38639f0b8e, "InsideJabuJabuBelly", "Obj_EnemyCounter_A_05"},
    {0xa689677e5665354f, "InsideJabuJabuBelly", "Obj_EnemyCounter_A_05"},
    {0xf45f5319d88e7ac7, "InsideJabuJabuBelly", "Obj_Heart_Container"},
    {0x32169a7e099404c1, "InsideJabuJabuBelly", "Obj_TBox_A_01"},
    {0xcf3fb5f292997772, "InsideJabuJabuBelly", "Obj_TBox_A_02"},
    {0x30b7dbf43f3e5ea0, "InsideJabuJabuBelly", "Obj_TBox_A_02_NoBake"},
    {0x4cb5467d30e9d84a, "InsideJabuJabuBelly", "Obj_TBox_A_02_NoBake"},
    {0xbce05898ce61f1c0, "InsideTheDekuTree", "Enemy_Skulltula_Gold"},
    {0xdf73f3739cef466b, "InsideTheDekuTree", "Enemy_Skulltula_Gold"},
    {0xf2e27d6a27026acf, "InsideTheDekuTree", "Enemy_Skulltula_Gold"},
    {0xfad8931a0011e1d4, "InsideTheDekuTree", "Enemy_Skulltula_Gold"},
    {0x1aad154a1700aa51, "InsideTheDekuTree", "Obj_Heart"},
    {0x522aa4c7b71be491, "InsideTheDekuTree", "Obj_Heart"},
    {0x77ccebd2871fcc35, "InsideTheDekuTree", "Obj_Heart"},
    {0x7db095e4f725a233, "InsideTheDekuTree", "Obj_Heart"},
    {0xe054dfe40c063dd9, "InsideTheDekuTree", "Obj_Heart"},
    {0xe2fad3adcfe27cbf, "InsideTheDekuTree", "Obj_Heart"},
    {0xf914fa367471a3e3, "InsideTheDekuTree", "Obj_Heart_Container"},
    {0x0a1fbc38769f2530, "InsideTheDekuTree", "Obj_Heart_InWater"},
    {0x1ed8a80a034d06ad, "InsideTheDekuTree", "Obj_Heart_InWater"},
    {0xe655899773d77324, "InsideTheDekuTree", "Obj_Heart_InWater"},
    {0xe9f286aa47fef9b1, "InsideTheDekuTree", "Obj_InsideTheDekuTree_FallingFloor_A_01"},
    {0x61f7b4da35494840, "InsideTheDekuTree", "Obj_InsideTheDekuTree_FallingFloor_A_02"},
    {0x8fc5b8aa1ad19f88, "InsideTheDekuTree", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_01"},
    {0xe9de5662c06c1bc6, "InsideTheDekuTree", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_01"},
    {0x45c7d8b5c0c68917, "InsideTheDekuTree", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x4e69b98680b753b3, "InsideTheDekuTree", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x7f563113e981e2cf, "InsideTheDekuTree", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0xe828615ce29395b2, "InsideTheDekuTree", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x03de66423437a955, "InsideTheDekuTree", "Obj_InsideTheDekuTree_SpiderWeb_A_01"},
    {0x7fec388ff47465ad, "InsideTheDekuTree", "Obj_InsideTheDekuTree_SpiderWeb_A_01"},
    {0x0181f8a8ef2fd1d3, "InsideTheDekuTree", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x070e7c2721e7bc62, "InsideTheDekuTree", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x6bc084a0a8fd372d, "InsideTheDekuTree", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x73531f0d83a3ad60, "InsideTheDekuTree", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x023925071f5181c7, "InsideTheDekuTree", "Obj_Rupee_Green"},
    {0x8254a0eb22f0fdb1, "InsideTheDekuTree", "Obj_Rupee_Green"},
    {0x909b7be639b75bc2, "InsideTheDekuTree", "Obj_Rupee_Green"},
    {0x9dc359c40cd5dfe7, "InsideTheDekuTree", "Obj_TBox_A_01"},
    {0xb2df4cb474484f29, "InsideTheDekuTree", "Obj_TBox_A_01"},
    {0xb4ca60d52ca4d05f, "InsideTheDekuTree", "Obj_TBox_A_01"},
    {0x0b66198d17d6584e, "InsideTheDekuTree", "Obj_TBox_A_02"},
    {0x771092ae2f3b7100, "InsideTheDekuTree", "Obj_TBox_A_02"},
    {0x80d8145de418987b, "InsideTheDekuTree", "Obj_TBox_A_02"},
    {0x7a74bc651f9fe024, "ShadowTemple", "Enemy_Skulltula_Gold"},
    {0x8e87908cb035e950, "ShadowTemple", "Enemy_Skulltula_Gold"},
    {0xd23a7a2c9eced9ce, "ShadowTemple", "Enemy_Skulltula_Gold"},
    {0xd7ffbe169189e50d, "ShadowTemple", "Enemy_Skulltula_Gold"},
    {0xeafe60e592e9a3fb, "ShadowTemple", "Enemy_Skulltula_Gold"},
    {0x07e502e4a13dec63, "ShadowTemple", "Obj_EnemyCounter_A_01"},
    {0x5809a119c862bb12, "ShadowTemple", "Obj_EnemyCounter_A_01"},
    {0x926f5664820ffa4f, "ShadowTemple", "Obj_EnemyCounter_A_01"},
    {0xbde0013d041fa9ab, "ShadowTemple", "Obj_EnemyCounter_A_01"},
    {0xd4207fa24ada9951, "ShadowTemple", "Obj_EnemyCounter_A_01"},
    {0xebe3a629c39e7030, "ShadowTemple", "Obj_EnemyCounter_A_01"},
    {0xed5d0a8feee49929, "ShadowTemple", "Obj_EnemyCounter_A_01"},
    {0xf43ccb260f5576dc, "ShadowTemple", "Obj_Heart_Container"},
    {0xcb401c5756ab3e5b, "ShadowTemple", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x1fcdf4e539750d87, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0x63889e3987a9150a, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0x743cfd29ef59b171, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0x7ef1165429858ebc, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0x8241637fe67c146a, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0x85424388dd3c8590, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0x88b04072b4b7644f, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xb17ab77bd26f6bdf, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xbd3f9202723b1441, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xbd85570337f0a11d, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xc0db58037d189f1c, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xe09902944c952db7, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xf49ad43d8a7275c9, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xfa4541fe1a2d0d44, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0xfbeaa8e3bc7e4090, "ShadowTemple", "Obj_RupeeToken_Silver"},
    {0x152cb120ab6d9ebe, "ShadowTemple", "Obj_ShadowTemple_CrackWall_A_02"},
    {0xed30af1176120afe, "ShadowTemple", "Obj_ShadowTemple_CrackWall_A_03"},
    {0x1b0636c687993cd9, "ShadowTemple", "Obj_ShadowTemple_FallingFloor_A_01"},
    {0x239f7497457885d2, "ShadowTemple", "Obj_ShadowTemple_InteractiveSpiderWebParts_A_01"},
    {0x31d28ad13092cb48, "ShadowTemple", "Obj_ShadowTemple_SkullPot_A_01"},
    {0xbc7a9afa49befb7d, "ShadowTemple", "Obj_ShadowTemple_SkullPot_A_01"},
    {0xcdc74d0c08141d9f, "ShadowTemple", "Obj_ShadowTemple_SkullPot_A_01"},
    {0xedb79e4006511277, "ShadowTemple", "Obj_ShadowTemple_SkullPot_A_01"},
    {0x10596beb095df717, "ShadowTemple", "Obj_ShadowTemple_SpikeBoard_A_01"},
    {0x11c786951151434d, "ShadowTemple", "Obj_ShadowTemple_SpikeBoard_A_01"},
    {0x0f6d9d21b4856e49, "ShadowTemple", "Obj_TBox_A_01"},
    {0x503da0706624f6da, "ShadowTemple", "Obj_TBox_A_01"},
    {0x7aeee5ed95a7b2f8, "ShadowTemple", "Obj_TBox_A_01"},
    {0x88bb8d8c33b9dc83, "ShadowTemple", "Obj_TBox_A_01"},
    {0x8f8e98673c407743, "ShadowTemple", "Obj_TBox_A_01"},
    {0x4ed7596563996ea6, "ShadowTemple", "Obj_TBox_A_01_NoBake"},
    {0xf872a2d9f751b318, "ShadowTemple", "Obj_TBox_A_01_NoBake"},
    {0x180e2cce4e8d1b35, "ShadowTemple", "Obj_TBox_A_02_NoBake"},
    {0xbbc05231a9cd40c2, "ShadowTemple", "Obj_TBox_A_02_NoBake"},
    {0xc9b6fa7844300a71, "ShadowTemple", "Obj_TBox_A_02_NoBake"},
    {0x7ff8df2fa8e85da9, "ShadowTemple", "Obj_TBox_A_03"},
    {0x0258b24f2ac0a365, "ShadowTemple", "Obj_TBox_GlassTruth_A_01"},
    {0x339bcc54345541e7, "ShadowTemple", "Obj_TBox_GlassTruth_A_01"},
    {0xab54e7b25c589a22, "ShadowTemple", "Obj_TBox_GlassTruth_A_01"},
    {0x75980ea65b71139c, "ShadowTemple", "Obj_silverRupeeCounter"},
    {0x253ba095a3818d6c, "ShadowTemple", "Obj_silverRupeeCounter_04"},
    {0x25766be26134a2b8, "ShadowTemple", "Obj_silverRupeeCounter_04"},
    {0x80dd2bafb505e75d, "ShadowTemple", "WallCrack"},
    {0x3698ad7b07eec05e, "SpiritTemple", "Enemy_Anubis"},
    {0x602182eceb4277a0, "SpiritTemple", "Enemy_Anubis"},
    {0x88469fe528b25caa, "SpiritTemple", "Enemy_Anubis"},
    {0xafea6c78fd74fbdb, "SpiritTemple", "Enemy_Anubis"},
    {0xc0da347b6bad5545, "SpiritTemple", "Enemy_MiddleBoss_IronKnuckle_Nabooru"},
    {0x4696b2730de0516c, "SpiritTemple", "Enemy_Skulltula_Gold"},
    {0x70b0fca66ca4808a, "SpiritTemple", "Enemy_Skulltula_Gold"},
    {0x8c8bb95471d20d02, "SpiritTemple", "Enemy_Skulltula_Gold"},
    {0x9222e742b73d3d2c, "SpiritTemple", "Enemy_Skulltula_Gold"},
    {0xb3d9f353599eea53, "SpiritTemple", "Enemy_Skulltula_Gold"},
    {0x0a0733954ef23213, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0x20679194127b413a, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0x34fec3eef4b4f769, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0x376cc4c2b6e47c19, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0x5b8c1a46c2aff8f2, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0x92749045288f3fbb, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0x9ec088b66ea9fe93, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0xa8d76baad10db279, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0xbc0298b92bff0ea2, "SpiritTemple", "Obj_EnemyCounter_A_09"},
    {0x41811f125b1eedd5, "SpiritTemple", "Obj_Heart_Container"},
    {0x02f8a8f3bf0abf64, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x0f6a8ef57d0bbd4f, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x123a06e00ac830d0, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x175745649864338f, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x188041154d2d8cf7, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x3630c03fe6fa04c3, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x5c4828587b70f44c, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x65332cb0488e7429, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x822af9b03cfc75d6, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0xa76777d06730e9db, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0xab91261b450b353a, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0xb19312d1918376b4, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0xd12664a0540d94e8, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0xeeb9d8960e2c1c92, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0xf61cbd8464f4f4d8, "SpiritTemple", "Obj_RupeeToken_Silver"},
    {0x7d19595a56ab39af, "SpiritTemple", "Obj_SpiritTemple_CrackWall_A_01"},
    {0xed13ffd9dcab316f, "SpiritTemple", "Obj_SpiritTemple_CrackWall_A_02"},
    {0x3b5e6ea69d7d2458, "SpiritTemple", "Obj_TBox_A_01"},
    {0xa71e7700463b4bb5, "SpiritTemple", "Obj_TBox_A_01"},
    {0x14d5a5e50bd51ac7, "SpiritTemple", "Obj_TBox_A_01_NoBake"},
    {0x1e937e4a772e9fb3, "SpiritTemple", "Obj_TBox_A_01_NoBake"},
    {0x4f26a195e1a40726, "SpiritTemple", "Obj_TBox_A_01_NoBake"},
    {0xb329070612b6f1b9, "SpiritTemple", "Obj_TBox_A_01_NoBake"},
    {0xbfe8a21e1a060a3a, "SpiritTemple", "Obj_TBox_A_01_NoBake"},
    {0xf19252eeb3665718, "SpiritTemple", "Obj_TBox_A_01_NoBake"},
    {0xc03d32a754e00f7b, "SpiritTemple", "Obj_TBox_A_02_NoBake"},
    {0xd8f55e36a867fa76, "SpiritTemple", "Obj_TBox_A_02_NoBake"},
    {0xe1d25a9ccd2acdfe, "SpiritTemple", "Obj_TBox_A_03"},
    {0x0c2890660b2dce2a, "SpiritTemple", "Obj_TBox_A_04"},
    {0x49adff86edcadf65, "SpiritTemple", "Obj_TBox_A_06"},
    {0x7ee3170a9e18d404, "SpiritTemple", "Obj_TBox_GlassTruth_A_01"},
    {0xc2d8d982a99411ce, "SpiritTemple", "Obj_TBox_GlassTruth_A_01"},
    {0x8e7e2c616d6f8711, "SpiritTemple", "Obj_silverRupeeCounter_02"},
    {0xf32a750e44c14f93, "SpiritTemple", "Obj_silverRupeeCounter_02"},
    {0x496dc2e67fd48379, "SpiritTemple", "Obj_silverRupeeCounter_06"},
    {0x02974596f92cf377, "WaterTemple", "Enemy_Skulltula_Gold"},
    {0x3d0de5adaeb73cc9, "WaterTemple", "Enemy_Skulltula_Gold"},
    {0xa0973706f6415ecd, "WaterTemple", "Enemy_Skulltula_Gold"},
    {0xd731ea6a04d0fd01, "WaterTemple", "Enemy_Skulltula_Gold"},
    {0xe03a2965df9f7b30, "WaterTemple", "Enemy_Skulltula_Gold"},
    {0x59d5867377cce7ae, "WaterTemple", "Obj_EnemyCounter_A_01"},
    {0x5a6a3674f8daf592, "WaterTemple", "Obj_EnemyCounter_A_01"},
    {0x6d7007db86889ce0, "WaterTemple", "Obj_EnemyCounter_A_01"},
    {0xc835e1d03656bf46, "WaterTemple", "Obj_Heart_Container"},
    {0x22bf8064463f9175, "WaterTemple", "Obj_TBox_A_01"},
    {0x33437a1475511b03, "WaterTemple", "Obj_TBox_A_01"},
    {0xa22243c7d156dcce, "WaterTemple", "Obj_TBox_A_01"},
    {0xe4d909e591e99f8d, "WaterTemple", "Obj_TBox_A_01"},
    {0xfb2ca21db0a9d839, "WaterTemple", "Obj_TBox_A_01_NoBake"},
    {0xe362f2ae2e789aea, "WaterTemple", "Obj_TBox_A_02"},
    {0xe3eeb72cf74cac2c, "WaterTemple", "Obj_TBox_A_02"},
    {0xfaa0fc3748e1cbfd, "WaterTemple", "Obj_TBox_A_02"},
    {0x900901699af3b852, "WaterTemple", "Obj_TBox_A_03"},
    {0x3d0f264d54d380c5, "WaterTemple", "Obj_WaterTemple_CrackWall_A_01"},
    {0x53fbaa963d4686cf, "WaterTemple", "Obj_WaterTemple_CrackWall_A_01"},
    {0x54b91cc011645132, "WaterTemple", "Obj_WaterTemple_CrackWall_A_01"},
    {0x72a417d6550e0c31, "WaterTemple", "Obj_WaterTemple_CrackWall_A_01"},
    {0x7b542dd92b9be0fa, "WaterTemple", "Obj_WaterTemple_CrackWall_A_01"},
    {0xe39111d696b26523, "WaterTemple", "Obj_WaterTemple_CrackWall_A_01"},
});

// Row 220 (Bean, a randomizer seed: "completed puzzles reset"): every placement OUTSIDE the dungeons' Banc folders
// whose Hash is a Bool64bitKey of GameDataList with ResetTypeValue 24 and no ExtraByte (the saved type, as kKeys),
// read from the romfs of build e0f3ccfaf50065ae: 951 such placed keys, of which kKeys has the dungeons' 500, CoopChests
// the chests, CoopPickups the pickups (Gold Skulltulas, hearts, rupees, Deku items). Left out, each one player's own:
// DreamWorld (Boss Rush and the battle arenas, 21), the Market shooting gallery's targets (3) and the Gerudo horseback
// archery targets (5). The rest (158) were shared by no list: a boulder blown up, thrown away or cut through, a cracked
// wall, a grotto's cover, a web or red ice stayed done only in the game that did it, so it was back for every other
// player, and for that player too once its game loaded the host's save (a guest's reload, rejoin or host swap
// replaces the co-op folder's save with the host's: docs/flags.md "The host's save file"). OOTRR 0.8.1 changes none
// of these placements (its shuffled rocks are Obj_LiftRock_A and grass, pot_slice/rocks.rs: the seed's one-time
// holders, row 219).
constexpr std::array kWorldKeys = std::to_array<Key>({
    {0x1d47aa1f7c19c1af, "DeathMountainCrater", "Obj_BrokenRock_A_01"},
    {0x4cac80397bbecca9, "DeathMountainCrater", "Obj_BrokenRock_A_01"},
    {0x8ed1ec3d9e85ff3a, "DeathMountainCrater", "Obj_BrokenRock_A_01"},
    {0x4b2c5cae1d92c756, "DeathMountainCrater", "Obj_BrokenRock_A_02"},
    {0x7875888c9e2007d5, "DeathMountainCrater", "Obj_BrokenRock_A_02"},
    {0x9f46d72f3c85f5fb, "DeathMountainCrater", "Obj_BrokenRock_A_02"},
    {0xae841f1c13a0d4aa, "DeathMountainCrater", "Obj_BrokenRock_A_02"},
    {0xc22be353cfe596c1, "DeathMountainCrater", "Obj_BrokenRock_A_02"},
    {0xd0c887c2f6964c47, "DeathMountainCrater", "Obj_BrokenRock_A_02"},
    {0xf218f5640ec84a20, "DeathMountainCrater", "Obj_BrokenRock_A_02"},
    {0xfa39cd01a16ce7d4, "DeathMountainCrater", "WallCrack"},
    {0x8d015cb6de42a46f, "DeathMountainTrail", "Land_Kokiri_HidingHoleCover_A_01"},
    {0x058bdaa37f36ff70, "DeathMountainTrail", "Obj_BrokenRock_A_01"},
    {0x2f420d0c53e13b3e, "DeathMountainTrail", "Obj_BrokenRock_A_01"},
    {0x77137969dab0a80b, "DeathMountainTrail", "Obj_BrokenRock_A_01"},
    {0xcff217d47a196d84, "DeathMountainTrail", "Obj_BrokenRock_A_01"},
    {0x508a9bd597e45454, "DeathMountainTrail", "Obj_BrokenRock_A_02"},
    {0x7c35a7b1287cd69d, "DeathMountainTrail", "Obj_BrokenRock_A_02"},
    {0x8324a99325078f72, "DeathMountainTrail", "Obj_BrokenRock_A_02"},
    {0x864dadcda29f736d, "DeathMountainTrail", "Obj_BrokenRock_A_02"},
    {0xd389d05aafff0ef5, "DeathMountainTrail", "Obj_BrokenRock_A_02"},
    {0xfc18cca7550014e7, "DeathMountainTrail", "Obj_BrokenRock_A_02"},
    {0x8a4e791b05223269, "DeathMountainTrail", "Obj_DeathMtTrail_BrokenRock_A_01"},
    {0x1635ef3b4ff75552, "DeathMountainTrail", "WallCrack"},
    {0x8aae39d8b9c2b898, "DeathMountainTrail", "WallCrack"},
    {0xb2997cb052e47e38, "DeathMountainTrail", "WallCrack"},
    {0x71ae9231242cf94e, "DesertColossus", "Obj_DesertColossus_CrackWall_A_01"},
    {0x9044ab2aaba48725, "DesertColossus", "Obj_LiftRock_B_01"},
    {0xad259959584f52b5, "DesertColossus", "Obj_LiftRock_B_01"},
    {0xb1e12cabf117da18, "GerudoValley", "Land_Gerudo_HidingHoleCover_A_02"},
    {0x0612505fed3cbe10, "GerudoValley", "Obj_BrokenRock_A_01"},
    {0x0342fec297885622, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0x117f8938a60fe4a4, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0x60376d201ee75fb5, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0x69cc6ee132efe507, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0x9a10c220b92b780a, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0xb7789b349cd86585, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0xe29c7a3838caf250, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0xe2c41c8ce5ce64b1, "GerudoValley", "Obj_BrokenRock_A_02"},
    {0x74c71a421d022361, "GerudoValley", "Obj_LiftRock_B_01"},
    {0xddabd3e497d6b18d, "GerudoValley", "Obj_LiftRock_B_01"},
    {0x04dc3a02afbf63da, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x07e40dfca5c236d7, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x0fe350e4e5c3dae7, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x126895c8f0d5508b, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x14ba469c5f22e17e, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x29c50a0ffec0bf79, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x33a46e5a087522d5, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x56606bc38a814cd5, "GoronCity", "Obj_BrokenRock_A_01"},
    {0xba064fce3e905a68, "GoronCity", "Obj_BrokenRock_A_01"},
    {0xbeda16fd2f762bc9, "GoronCity", "Obj_BrokenRock_A_01"},
    {0xd99260a93a08944b, "GoronCity", "Obj_BrokenRock_A_01"},
    {0xe5d4a5f3b73cb4c8, "GoronCity", "Obj_BrokenRock_A_01"},
    {0xeaf25258caabb3b4, "GoronCity", "Obj_BrokenRock_A_01"},
    {0x1ebae2b45a56e408, "GoronCity", "Obj_BrokenRock_A_02"},
    {0x2623441fab194c5a, "GoronCity", "Obj_BrokenRock_A_02"},
    {0x3164b8d55b7e27f4, "GoronCity", "Obj_BrokenRock_A_02"},
    {0x609289a0de3d337b, "GoronCity", "Obj_BrokenRock_A_02"},
    {0xab64a08d7481387f, "GoronCity", "Obj_BrokenRock_A_02"},
    {0xc8c10ddba8523234, "GoronCity", "Obj_BrokenRock_A_02"},
    {0x751d254f812d5cfb, "GoronCity", "Obj_Goron_BrokenRock_A_01"},
    {0x784dacc398d8b905, "GoronCity", "Obj_Goron_BrokenRock_A_01"},
    {0x00283696acc3dd10, "GoronCity", "Obj_LiftRock_B_01"},
    {0x0089627b3bafb8fc, "GoronCity", "Obj_LiftRock_B_01"},
    {0x07907fe8a7a18654, "GoronCity", "Obj_LiftRock_B_01"},
    {0x11a1e3d49563fb64, "GoronCity", "Obj_LiftRock_B_01"},
    {0x1a98fc998225555b, "GoronCity", "Obj_LiftRock_B_01"},
    {0x219ddf9904841c81, "GoronCity", "Obj_LiftRock_B_01"},
    {0x24b315f1b45ddbf2, "GoronCity", "Obj_LiftRock_B_01"},
    {0x2797a4187ca1f6af, "GoronCity", "Obj_LiftRock_B_01"},
    {0x27d0bde84a3a97b3, "GoronCity", "Obj_LiftRock_B_01"},
    {0x2e16955b5f7e9b63, "GoronCity", "Obj_LiftRock_B_01"},
    {0x40a3aac50d551a7d, "GoronCity", "Obj_LiftRock_B_01"},
    {0x5a2f59ad62347360, "GoronCity", "Obj_LiftRock_B_01"},
    {0x5e2aeb769eda5e2a, "GoronCity", "Obj_LiftRock_B_01"},
    {0x68dd81558336472b, "GoronCity", "Obj_LiftRock_B_01"},
    {0x694deba57dac574b, "GoronCity", "Obj_LiftRock_B_01"},
    {0x6c101162004359e9, "GoronCity", "Obj_LiftRock_B_01"},
    {0x8823e8ecb800df34, "GoronCity", "Obj_LiftRock_B_01"},
    {0x962ccc0ba7ec5366, "GoronCity", "Obj_LiftRock_B_01"},
    {0x9ce5fc914f0d6314, "GoronCity", "Obj_LiftRock_B_01"},
    {0x9f62144642b8acb4, "GoronCity", "Obj_LiftRock_B_01"},
    {0x9f7d0ebfa5357dbb, "GoronCity", "Obj_LiftRock_B_01"},
    {0xa17f86ea54707cc3, "GoronCity", "Obj_LiftRock_B_01"},
    {0xa1eb4d1370b8a187, "GoronCity", "Obj_LiftRock_B_01"},
    {0xaaf69438f90ce144, "GoronCity", "Obj_LiftRock_B_01"},
    {0xad5aea39afb819b3, "GoronCity", "Obj_LiftRock_B_01"},
    {0xafbe8b47ee359c52, "GoronCity", "Obj_LiftRock_B_01"},
    {0xb3e5f086be10ff32, "GoronCity", "Obj_LiftRock_B_01"},
    {0xc1c2dc594de6e3ce, "GoronCity", "Obj_LiftRock_B_01"},
    {0xca531c7c24261f5f, "GoronCity", "Obj_LiftRock_B_01"},
    {0xd4a7dd88678e00b4, "GoronCity", "Obj_LiftRock_B_01"},
    {0xdb02c81c089f2d11, "GoronCity", "Obj_LiftRock_B_01"},
    {0xe07a413cd470490f, "GoronCity", "Obj_LiftRock_B_01"},
    {0xf1b3d74d9d9e736b, "GoronCity", "Obj_LiftRock_B_01"},
    {0xf394c8e067e267d7, "GoronCity", "Obj_LiftRock_B_01"},
    {0xf668f60c96acd420, "GoronCity", "Obj_LiftRock_B_01"},
    {0xfa016609a907eb66, "GoronCity", "Obj_LiftRock_B_01"},
    {0x366a98c0128242cd, "GoronCity", "WallCrack"},
    {0x78d7ea19a3aaa20a, "GoronCity", "WallCrack"},
    {0xb166ecc1550d18fb, "GoronCity", "WallCrack"},
    {0xc20bc61a21c3865c, "GoronCity", "WallCrack"},
    {0xc24555c75bb5a521, "GoronCity", "WallCrack"},
    {0x0d23bcff35eca9ea, "Graveyard", "Obj_EnemyCounter_A_01"},
    {0x13a9f27541d398a3, "Graveyard", "Obj_EnemyCounter_A_01"},
    {0x4586d3a35851f848, "Graveyard", "Obj_EnemyCounter_A_01"},
    {0xbed783bdd371c953, "Graveyard", "Obj_EnemyCounter_A_01"},
    {0x81fda69c6b788b5b, "Graveyard", "WallCrack"},
    {0xb56e92d79d1a3d33, "HyruleCastle", "Land_Kokiri_HidingHoleCover_A_01"},
    {0x5952919c0ffe7385, "HyruleCastle", "WallCrack"},
    {0x7b7f3eb6adcd3e11, "HyruleCastle", "WallCrack"},
    {0x94b9ef860b70c8dd, "HyruleCastle", "WallCrack"},
    {0x9d755247d4b22b04, "HyruleCastle", "WallCrack"},
    {0x2031e5ac12ff9ab4, "HyruleField", "Land_HrlField_HidingHoleCover_A_01"},
    {0x26ab0c5fdb6fa972, "HyruleField", "Land_HrlField_HidingHoleCover_A_01"},
    {0x38fa1b94d2fa144b, "HyruleField", "Land_HrlField_HidingHoleCover_A_01"},
    {0x4b62cc6b0208590a, "HyruleField", "Land_HrlField_HidingHoleCover_A_01"},
    {0x58abbf67f2c19021, "HyruleField", "Land_HrlField_HidingHoleCover_A_01"},
    {0x2c02e3c611573e3e, "HyruleField", "Land_HrlField_HidingHoleCover_A_02"},
    {0xcb662047de39b748, "HyruleField", "Land_Kokiri_HidingHoleCover_A_01"},
    {0xfeca60ce030fb4d8, "HyruleField", "Land_Kokiri_HidingHoleCover_A_01"},
    {0x01bdf91cfeaac117, "HyruleField", "Obj_BrokenRock_A_01"},
    {0x4728449edbf063c6, "HyruleField", "Obj_BrokenRock_A_01"},
    {0xd892fd591bd53c0b, "HyruleField", "Obj_BrokenRock_A_01"},
    {0x012c2c12f10ca88b, "HyruleField", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x05a4eaf7563af857, "HyruleField", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x230027f6739022bc, "HyruleField", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x38e243800ef76280, "HyruleField", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x60daddd9532a28ee, "HyruleField", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x7b3e36fbea7a7bc4, "HyruleField", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"},
    {0x2016a1ad3261af2a, "HyruleField", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x2a38563132fb5f13, "HyruleField", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x4436641fbd8c15fd, "HyruleField", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x83f13df6743e6b2f, "HyruleField", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0x8f57c893be6e5553, "HyruleField", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0xd9f1cdc0734ed964, "HyruleField", "Obj_InsideTheDekuTree_SpiderWeb_A_02"},
    {0xaf05db5628ab40eb, "KakarikoVillage", "Land_Kakariko_HidingHoleCover_A_01"},
    {0x05687269aff9adfa, "KokiriForest", "Land_Kokiri_HidingHoleCover_A_01"},
    {0x484575d41e9d6ffd, "LostWood", "Obj_BrokenRock_A_01"},
    {0x8754a9391cc3e0e7, "LostWood", "Obj_BrokenRock_A_01"},
    {0xb3de5fdd79d40d6e, "LostWood", "Obj_BrokenRock_A_01"},
    {0x755d1ab3b56fae71, "SacredForestMeadow", "Land_Kokiri_HidingHoleCover_A_01"},
    {0xd080b6047e79c369, "SacredForestMeadow", "Land_SacredForest_HidingHoleCover_A_02"},
    {0x387acb0477ac9bfc, "SacredForestMeadow", "Obj_EnemyCounter_A_08"},
    {0xbc99d6027c19bce1, "ZoraDomain", "Land_Zora_HidingHoleCover_A_01"},
    {0x2e5e979511117605, "ZoraDomain", "Obj_RedIce_A_02"},
    {0x4d1752c8637f713a, "ZoraDomain", "Obj_RedIce_A_02"},
    {0x3924363eee8d659a, "ZoraFountain", "Obj_LiftRock_B_01"},
    {0x6d3a2c8d6b9a4315, "ZoraFountain", "Obj_LiftRock_B_01"},
    {0x70cccfd5c72c8b32, "ZoraFountain", "Obj_LiftRock_B_01"},
    {0x9a9fd0a33810aa87, "ZoraFountain", "Obj_LiftRock_B_01"},
    {0xd7bfd6493bebd938, "ZoraFountain", "Obj_LiftRock_B_01"},
    {0xef267a201cae1164, "ZoraFountain", "Obj_LiftRock_B_01"},
    {0xd9fa55c621c7fce8, "ZoraFountain", "WallCrack"},
    {0x4c2d16f5651197eb, "ZoraRiver", "Land_Kokiri_HidingHoleCover_A_01"},
    {0x5c8fa6336e29bd4a, "ZoraRiver", "Obj_BrokenRock_A_01"},
    {0xd1c0abcdc64a7f3b, "ZoraRiver", "Obj_BrokenRock_A_01"},
    {0xe5a32b36954cb09c, "ZoraRiver", "Obj_BrokenRock_A_01"},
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

namespace {
constexpr std::array kLiveFlags = std::to_array<Flag>({
    {0x32eeccea, false, "ForestTemple_Room17_Switch_On_02"},
    {0xe419453a, false, "GerudoTrainingGround_Gate"},
    {0xfa42fe59, false, "SpiritTemple_Room31_LightHit"},
    {0x8f7d6ea5, false, "WaterTemple_Room22_Cleared_Provisional"},
});
} // namespace

std::span<const Flag> LiveFlags() {
    return kLiveFlags;
}

namespace {
// coop_dungeon.h LiveKeys. Generated by tools/puppet_pack/autogen_flags.py --instances from the romfs (it fails unless
// every placed cow bone outside the dream battles is here with a key of ResetTypeValue 88).
constexpr std::array kLiveKeys = std::to_array<Key>({  // 13 cow bones
    {0x16d6f198f1f36ddb, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_01"},
    {0x209b24f93f95d308, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_01"},
    {0x3f330255bd10db5a, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_01"},
    {0x6131d241f7e0812b, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_01"},
    {0x71fd28602e36d864, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_01"},
    {0xf409d18c330f7fd9, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_01"},
    {0x2bbb15bbd3464716, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_02"},
    {0x4050e2bba2acdfc1, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_02"},
    {0xc0d0c04530f185cb, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_02"},
    {0xf411ae224e84e933, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_02"},
    {0xec019cc555704fdd, "GerudoFortress", "Obj_Gerudo_CowBoneDecoration_B_03"},
    {0x2ed0d251b4dad0a8, "GerudoTrainingGround", "Obj_Gerudo_CowBoneDecoration_B_01"},
    {0xa166d8619fe4afc4, "GerudoTrainingGround", "Obj_Gerudo_CowBoneDecoration_B_02"},
});
// coop_dungeon.h OpenHole. Generated by the same run: every member of the GameDataList struct IsOpenHole is a placed
// hole here and its Bool is saved for good (ResetTypeValue 24).
constexpr std::array kOpenHoles = std::to_array<OpenHole>({  // 4 Obj_InsideJabu_Jabu_Hole_A_01, room 2
    {0x62259c78, "InsideJabuJabuBelly", 751566735700036627ull},
    {0x6909d9f7, "InsideJabuJabuBelly", 5721977407981584105ull},
    {0x89b41a33, "InsideJabuJabuBelly", 15604539328636746118ull},
    {0xd554a117, "InsideJabuJabuBelly", 1383735379876805009ull},
});
} // namespace

std::span<const Key> LiveKeys() {
    return kLiveKeys;
}

std::span<const OpenHole> OpenHoles() {
    return kOpenHoles;
}

namespace {
// Unnamed saved bools of room gimmicks (fire-temple-a, player report #116): a room graph's
// OperateGameDataAllocAutogenGameData node keeps one per placement, named
// "AutogenGameDataLogicNode.<AiGroup Hash><module path><__GUIDHash, signed>" (docs/dungeon.md "Unnamed
// room bools"). Generated by tools/puppet_pack/autogen_flags.py from the romfs: every one of them in every
// scene whose writer is the room's state, written true once. Each hash is in the Bool table of every save
// checked (1196 for the dungeons; the overworld's in every coord test save, flag-census phase 2). The
// overworld has 12 shared: Gerudo Fortress's switch shutters (GerudoFortress_SwitchShutterSet_61bb, written
// from its OR when the switch opens the shutter; Bool held at 1), so a shutter one player opened is open for
// all (design-flag-census-0142 phase 2). Unshared, the room stayed as it was in every other game: the Fire Temple's big pillar
// (0xa82cc7a2, its Buried) is the pillar's fallen state, and the room graph makes the fallen pillar and the
// respawn swap at the bottom from it (Logic/FireTemple_Level_Room_10_Prefab_3284), so a player who stood on
// the pillar in another game kept a respawn point on top of a pillar that was gone. The Deku Tree torch plate
// (0x0f8f3fa3) is the first one, found in a game (deku-test run groups-20261114-081307).
// Left out, each one player's own (the refills that come back when THAT player has no bombs, arrows or
// sticks, a gossip stone's fairy, a record that the player walked in):
//   0x85dc97ff BottomOfTheWell, BottomOfTheWell room 10: a refill respawn
//   0x9c7297e5 BottomOfTheWell, BottomOfTheWell room 10: a refill respawn
//   0xbf6652d9 BottomOfTheWell, BottomOfTheWell room 10: a refill respawn
//   0xaecf3cfe DodongoCavern, GossipStoneWithFairySpirit_d931: a gossip stone's fairy (one player's song)
//   0xbd902a5b ForestTemple, ForestTemple room 06: a refill respawn
//   0x58445aa7 GerudoTrainingGround, Obj_Pot_A_05_Respawn: a refill respawn
//   0xcfcfd932 GerudoTrainingGround, Obj_Pot_A_05_Respawn: a refill respawn
//   0x9de51737 InsideGanonCastle, InsideGanonCastle room 24: one player walked into an area
//   0x21958973 InsideTheDekuTree, InsideTheDekuTree room H: a refill respawn
//   0xfe6d1779 InsideTheDekuTree, InsideTheDekuTree room C_Common_11a7: a refill respawn
//   0x0fa9d971 ShadowTemple, ShadowTemple room B3FB4F_N: a refill respawn
//   0x20062808 ShadowTemple, ShadowTemple room B3FB4F_F: a refill respawn
//   0x47c1b028 ShadowTemple, ShadowTemple room B3FB4F_F: a refill respawn
//   0x695215f6 ShadowTemple, ShadowTemple room B3FB4F_N: a refill respawn
//   0x186adf43 SpiritTemple, Obj_Pot_A_05_Respawn: a refill respawn
//   and the 80 gossip stones' fairies of 16 overworld scenes (one player's song; autogen_flags.py --all
//   lists them).
constexpr std::array kAutogenFlags = std::to_array<AutogenFlag>({
    {0x03a335cb, "FireTemple", "FireTemple room 13: [Obj_FireTemple_HammerDropFloor_A_01].Buried"},
    {0x31559867, "FireTemple", "Gimmick_Hammer_Destruction_03: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0x527e9698, "FireTemple", "Gimmick_Hammer_Destruction_02: OperateOR"},
    {0x5f7f5c93, "FireTemple", "Gimmick_Hammer_Destruction_03: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0x7bb4eb7a, "FireTemple", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x7ef8ab62, "FireTemple", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x889fa84a, "FireTemple", "Gimmick_Hammer_Destruction_02: OperateOR"},
    {0x979dbd64, "FireTemple", "Gimmick_Hammer_Destruction_02: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0xa14df9d1, "FireTemple", "Gimmick_Hammer_Destruction_02: OperateOR"},
    {0xa2543535, "FireTemple", "Gimmick_Hammer_Destruction_02: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0xa82cc7a2, "FireTemple", "FireTemple room 10: [Obj_FireTemple_HammerDropPillar_A_01].Buried"},
    {0xb454279b, "FireTemple", "Gimmick_Hammer_Destruction_02: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0xb8e0867b, "FireTemple", "Gimmick_Hammer_Destruction_03: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0xc5ae6dd9, "FireTemple", "Gimmick_Hammer_Destruction_03: OperateOR"},
    {0xc90849a2, "FireTemple", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0xce19219c, "FireTemple", "FireTemple room 10: [Obj_FireTemple_HammerDropFloor_A_01].Buried"},
    {0xd468547d, "FireTemple", "Gimmick_Hammer_Destruction_03: OperateOR"},
    {0xddf113d0, "FireTemple", "Gimmick_Hammer_Destruction_03: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0x8735ab58, "ForestTemple", "ForestTemple room 14: [Obj_StepSwitch_A_05].OnState"},
    {0x055c19b6, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0x08de9423, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0x1c1504f4, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0x271f7f22, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0x6accc5eb, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0xa72bd25e, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0xae7551bb, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0xd8570e7a, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0xd91ff2bb, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0xe5d25799, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0xe79fcec0, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0xf598677f, "GerudoFortress", "GerudoFortress_SwitchShutterSet_61bb: OperateOR (a switch shutter opened)"},
    {0x020f18cb, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: OperateOR"},
    {0x075e0c98, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x0e2b68a2, "GerudoTrainingGround", "GerudoTrainingGround room 02: silver rupees appeared"},
    {0x1e3e40f7, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x2b647798, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0x3d26fa3c, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0x43c7d0d9, "GerudoTrainingGround", "Gimmick_TrapTreasureBox_Set_cbc2: asker[EventRequestActor].EventBool"},
    {0x523a12d8, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x54eaa240, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: OperateOR"},
    {0x67cd2c0c, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0x709024ed, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x7c921fcc, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_03: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0x86d3c04f, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x8927ff7f, "GerudoTrainingGround", "GerudoTrainingGround room 06: asker[EventRequestActor].EventBool"},
    {0x92c8ea35, "GerudoTrainingGround", "GerudoTrainingGround room 02: first silver rupees shown"},
    {0x98e13742, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: OperateOR"},
    {0x9d865d30, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: OperateOR"},
    {0xa7366a43, "GerudoTrainingGround", "Obj_SilverToken_FirstDemoGroup: asker[EventRequestActor].EventBool"},
    {0xb1d97613, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_02: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0xba9a5f33, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_03: [Obj_FireTemple_HammerSlipPillar_A_02].Dead"},
    {0xd25c53e3, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_03: OperateOR"},
    {0xf6433a1a, "GerudoTrainingGround", "Gimmick_Hammer_Destruction_01: OperateAND"},
    {0x60b5375d, "InsideGanonCastle", "Gimmick_TrapTreasureBox_Set_cbc2: asker[EventRequestActor].EventBool"},
    {0x8b299e2f, "InsideGanonCastle", "Gimmick_TrapTreasureBox_Set_cbc2: asker[EventRequestActor].EventBool"},
    {0xe34ee9ea, "InsideGanonCastle", "Gimmick_TrapTreasureBox_Set_cbc2: asker[EventRequestActor].EventBool"},
    {0xe9d28e15, "InsideGanonCastle", "Gimmick_TrapTreasureBox_Set_cbc2: asker[EventRequestActor].EventBool"},
    {0x0f8f3fa3, "InsideTheDekuTree", "InsideTheDekuTree room E: asker[EventRequestActor].EventBool"},
    {0xc78e4dc2, "SpiritTemple", "Gimmick_TrapTreasureBox_Set_cbc2: asker[EventRequestActor].EventBool"},
});
} // namespace

std::span<const AutogenFlag> AutogenFlags() {
    return kAutogenFlags;
}

namespace {
// Locked doors' saved "open" Bools (row 73 / #237, reports/design-locked-door.md; coop_dungeon.h LockDoorFlag).
// Generated by tools/puppet_pack/lock_doors.py from the romfs; do not edit, run the tool again. It fails unless
// every door is a member of GameDataList's IsChainLockDoorOpen struct (murmur3("IsChainLockDoorOpen.<door Hash>")
// is the member's Value) and every member has a door, and unless every lock actor's AI reads the Bool:
// 56/56 doors in IsChainLockDoorOpen, 92 locks; lock actor -> AI root:
//   Dm_Obj_DoorChainLock_A_01 -> AI/BossDoorChainLock.root.ainb
//   Obj_DoorChainLock_A_01 -> AI/DoorChainLock.root.ainb
//   Obj_DoorChainLock_A_02 -> AI/BossDoorChainLock.root.ainb
//   Obj_DoorChainLock_A_04 -> AI/DoorChainLock.root.ainb
//   Obj_SpiritTemple_DoorChainLock_A_01 -> AI/DoorChainLock.root.ainb
// locks per scene: BottomOfTheWell 4, DreamWorld 7, FireTemple 16, ForestTemple 11, GerudoFortress 4, GerudoTrainingGround 18, InsideGanonCastle 3, ShadowTemple 10, SpiritTemple 10, WaterTemple 9
constexpr std::array kLockDoorFlags = std::to_array<LockDoorFlag>({  // 56 doors
    {0x02ddc6a4, "GerudoTrainingGround", 4861722785202029276ull, false},
    {0x06c19311, "GerudoTrainingGround", 4054769999674403462ull, false},
    {0x09a78d02, "SpiritTemple", 8208400900970984454ull, false},
    {0x0dc12b1a, "DreamWorld", 5482206711554272203ull, true},
    {0x1182b111, "FireTemple", 8886594954069367001ull, false},
    {0x14c93196, "GerudoFortress", 13654920463841843247ull, false},
    {0x17d94d8d, "WaterTemple", 2202807660383340401ull, false},
    {0x1f3d2692, "DreamWorld", 14259177240930796551ull, true},
    {0x222ff0e0, "FireTemple", 7971893604208202501ull, true},
    {0x229255b0, "SpiritTemple", 14562151304140999752ull, false},
    {0x285a8443, "SpiritTemple", 16853997340662105473ull, true},
    {0x29f0a86c, "DreamWorld", 9206081802162647104ull, false},
    {0x2cb2b49f, "FireTemple", 4189300454150217955ull, false},
    {0x326fc3dd, "GerudoTrainingGround", 1782957447756991766ull, false},
    {0x3f04ac16, "ShadowTemple", 12557339757091997106ull, true},
    {0x41d7e4ce, "InsideGanonCastle", 4569037702968299446ull, true},
    {0x4d53964a, "DreamWorld", 2418898332448833198ull, true},
    {0x5048b586, "GerudoFortress", 13796324535605592497ull, false},
    {0x520c1d65, "FireTemple", 530640766699404174ull, false},
    {0x539fe68c, "ForestTemple", 17124821462463640959ull, false},
    {0x5f29d7cf, "ForestTemple", 5481916789431949409ull, false},
    {0x623e5506, "GerudoTrainingGround", 11215020957634035781ull, false},
    {0x7012d64c, "WaterTemple", 8936252369722474095ull, false},
    {0x71e1f1b4, "ForestTemple", 3225055400115517869ull, false},
    {0x78c7ca40, "ShadowTemple", 17286348970163505298ull, false},
    {0x82f079fa, "DreamWorld", 3935014019074930041ull, true},
    {0x8521f437, "GerudoFortress", 12201947902126135747ull, false},
    {0x85940168, "FireTemple", 17649976694470179290ull, false},
    {0x860d27e3, "WaterTemple", 16702516366265541739ull, true},
    {0x8c504b49, "GerudoTrainingGround", 16099041652987252990ull, false},
    {0x8c6980a2, "ShadowTemple", 7859741725793759796ull, false},
    {0x8ec9ba95, "GerudoTrainingGround", 9161635131903213609ull, false},
    {0x9547f9b4, "GerudoTrainingGround", 11279749999185960905ull, false},
    {0x9678b347, "SpiritTemple", 1598277279179137240ull, false},
    {0x9821765a, "WaterTemple", 14915175233807466033ull, false},
    {0xa0ce0a22, "FireTemple", 18033163985131850496ull, false},
    {0xa671b161, "BottomOfTheWell", 3180753716225647997ull, false},
    {0xaf278210, "GerudoTrainingGround", 13961115460808423078ull, false},
    {0xb2e09c6a, "ShadowTemple", 15639855627873906140ull, false},
    {0xb37926ed, "FireTemple", 17586687124735290487ull, false},
    {0xb548d6b4, "InsideGanonCastle", 2559901135200913892ull, false},
    {0xc6cdcaa1, "ShadowTemple", 14964409186081456860ull, false},
    {0xc894dccf, "ForestTemple", 11429592239509371885ull, true},
    {0xca3fab3d, "GerudoTrainingGround", 13610050855796186379ull, false},
    {0xcb9dd798, "ForestTemple", 1163369963105284964ull, false},
    {0xce7596a9, "SpiritTemple", 5866554311248263901ull, false},
    {0xd19eea2d, "GerudoFortress", 3863558049542520938ull, false},
    {0xdca8147a, "BottomOfTheWell", 15964434394101837654ull, false},
    {0xddd94d9d, "DreamWorld", 10618823405418294250ull, true},
    {0xde6eddf9, "ShadowTemple", 3785621893886752067ull, false},
    {0xe1092e8c, "FireTemple", 17520323088057735070ull, false},
    {0xe9d5cf1d, "ForestTemple", 2293725469462648563ull, false},
    {0xebc7f8d4, "WaterTemple", 15319553007255647544ull, false},
    {0xf03c81af, "DreamWorld", 16875381288782403850ull, true},
    {0xfaa97a72, "SpiritTemple", 1239725692126790626ull, false},
    {0xfd29a856, "FireTemple", 8924322743887267313ull, false},
});
constexpr std::array kLockDoors = std::to_array<LockDoor>({  // 92 locks, by door bool
    {7140426876303506519ull, 0x02ddc6a4, false},
    {7700350783966633322ull, 0x02ddc6a4, false},
    {16032980200030652239ull, 0x06c19311, false},
    {16921349922895077794ull, 0x06c19311, false},
    {1915184669237488799ull, 0x09a78d02, false},
    {11241466863403413035ull, 0x09a78d02, false},
    {16983902703344905092ull, 0x0dc12b1a, true},
    {14513911094637899073ull, 0x1182b111, false},
    {9473633810608522543ull, 0x14c93196, false},
    {2038425833565516354ull, 0x17d94d8d, false},
    {10586398177159461631ull, 0x17d94d8d, false},
    {7934496846596328412ull, 0x1f3d2692, true},
    {16745846041661854430ull, 0x222ff0e0, true},
    {2766708938549560407ull, 0x229255b0, false},
    {4659246881237799603ull, 0x229255b0, false},
    {6566600257230341574ull, 0x285a8443, true},
    {3867359050432141134ull, 0x29f0a86c, false},
    {8669400158877863529ull, 0x2cb2b49f, false},
    {14517330329424907466ull, 0x2cb2b49f, false},
    {14257004884708516555ull, 0x326fc3dd, false},
    {14381737056932368094ull, 0x326fc3dd, false},
    {2886468236376982865ull, 0x3f04ac16, true},
    {13270606936311844433ull, 0x41d7e4ce, true},
    {12588121804175097569ull, 0x4d53964a, true},
    {9332986815697774010ull, 0x5048b586, false},
    {6366132769367170560ull, 0x520c1d65, false},
    {16749222922798629329ull, 0x520c1d65, false},
    {7352599487537566853ull, 0x539fe68c, false},
    {12982162555602108636ull, 0x539fe68c, false},
    {1606015627706811120ull, 0x5f29d7cf, false},
    {7720686958187384114ull, 0x5f29d7cf, false},
    {4729034710058592315ull, 0x623e5506, false},
    {5430321367886809710ull, 0x623e5506, false},
    {8668424997716871402ull, 0x7012d64c, false},
    {9724986631511722645ull, 0x7012d64c, false},
    {7940689721898796461ull, 0x71e1f1b4, false},
    {11922218857071310806ull, 0x71e1f1b4, false},
    {5488250920106304897ull, 0x78c7ca40, false},
    {7352385419147547555ull, 0x78c7ca40, false},
    {12352201457951814838ull, 0x82f079fa, true},
    {18095754840041793226ull, 0x8521f437, false},
    {3614902084320549987ull, 0x85940168, false},
    {9376753061236760564ull, 0x85940168, false},
    {8150285017328247978ull, 0x860d27e3, true},
    {16716979847497849479ull, 0x8c504b49, false},
    {17376844688619404139ull, 0x8c504b49, false},
    {15182601213658853510ull, 0x8c6980a2, false},
    {6260297592277477468ull, 0x8ec9ba95, false},
    {13200908959849401163ull, 0x8ec9ba95, false},
    {11988615565039423740ull, 0x9547f9b4, false},
    {13453627328859108020ull, 0x9547f9b4, false},
    {1089148012550653889ull, 0x9678b347, false},
    {2619204632418175456ull, 0x9821765a, false},
    {12887287971137342758ull, 0x9821765a, false},
    {4570572956140385418ull, 0xa0ce0a22, false},
    {10337347338099602155ull, 0xa0ce0a22, false},
    {3319209815529016108ull, 0xa671b161, false},
    {11552773460210964711ull, 0xa671b161, false},
    {16269947655335899386ull, 0xaf278210, false},
    {18415963744164319662ull, 0xaf278210, false},
    {7408990602599767861ull, 0xb2e09c6a, false},
    {10978845820759458418ull, 0xb2e09c6a, false},
    {724416859636160277ull, 0xb37926ed, false},
    {13475324076957814956ull, 0xb37926ed, false},
    {2283475099250961327ull, 0xb548d6b4, false},
    {10894516617929325162ull, 0xb548d6b4, false},
    {8073153342619928636ull, 0xc6cdcaa1, false},
    {12495615970200269894ull, 0xc6cdcaa1, false},
    {1742952115574306870ull, 0xc894dccf, true},
    {6529416815503050438ull, 0xca3fab3d, false},
    {7086260418021088058ull, 0xca3fab3d, false},
    {102355006597276177ull, 0xcb9dd798, false},
    {15099468637345032468ull, 0xcb9dd798, false},
    {10169003630175364030ull, 0xce7596a9, false},
    {16853843819679863729ull, 0xce7596a9, false},
    {8921587588947682659ull, 0xd19eea2d, false},
    {6473379215105332547ull, 0xdca8147a, false},
    {13936830990940936217ull, 0xdca8147a, false},
    {2416674380212775721ull, 0xddd94d9d, true},
    {4557136689105715861ull, 0xde6eddf9, false},
    {7096657485762074319ull, 0xde6eddf9, false},
    {3821680550391843340ull, 0xe1092e8c, false},
    {11850579166655186247ull, 0xe1092e8c, false},
    {1943513177335400798ull, 0xe9d5cf1d, false},
    {14140591231016289377ull, 0xe9d5cf1d, false},
    {2575464487536116969ull, 0xebc7f8d4, false},
    {12120950487171815463ull, 0xebc7f8d4, false},
    {7842174868300044867ull, 0xf03c81af, true},
    {3867137281472223901ull, 0xfaa97a72, false},
    {14205258134302873666ull, 0xfaa97a72, false},
    {3911543763743438890ull, 0xfd29a856, false},
    {9610047693107658139ull, 0xfd29a856, false},
});
} // namespace

std::span<const LockDoorFlag> LockDoorFlags() {
    return kLockDoorFlags;
}

namespace {
// Song of Time signs' saved Bools (sot-blocks; coop_dungeon.h SongOfTimeFlag). Read from the romfs: the 13
// members of GameDataList's IsSongOfTimeSymbolChangeState struct (Bools, ResetTypeValue 24 as the chests) are
// murmur3("IsSongOfTimeSymbolChangeState.<sign Hash>") of the 13 Obj_SongOfTimeSign_A_01 placements
// (Banc/<scene>/*_Static.bcett.byml), every one matched. The 12 with isSaveGameData are here. Left out:
// Spirit Temple room 22's sign (11723591217473557144, Bool 0xcb75045e) has no isSaveGameData, so its AI
// never writes the Bool (its OneShotSetGameDataBool is behind isSaveGameData); that room's block is kept by
// SpiritTemple_Room22_MarkBlock_Appear, a shared named flag. The Sacred Forest Meadow's child and adult maps
// place the same sign (one Hash, one Bool). No Temple of Time map places a Song of Time sign or block.
constexpr std::array kSongOfTimeFlags = std::to_array<SongOfTimeFlag>({  // 12 signs
    {0x13507ad4, "SpiritTemple", 10944141327475646774ull, false},        // room 16, second sign
    {0x3a43ca37, "GerudoTrainingGround", 4923622512860446091ull, false},
    {0x4372b4f3, "GerudoTrainingGround", 3280895279059699505ull, false},
    {0x66b1fd56, "ForestTemple", 990288263593475218ull, true},           // with Foresttemple_SongOfTimeBlock_A_01_Disappearance
    {0x706376bf, "FireTemple", 2746495421777107222ull, true},            // with Firetemple_SongOfTimeBlock_A_01_Disappearance
    {0x8288b586, "IceCavern", 10005195530866645031ull, false},
    {0xbb96f8b7, "FireTemple", 17299931325276432152ull, false},
    {0xbf9a59f0, "SacredForestMeadow", 5248675950647315553ull, true},    // child and adult maps
    {0xc46094ca, "SpiritTemple", 282862333568476644ull, false},          // room 16, first sign
    {0xe14ddd71, "InsideGanonCastle", 12822736547740863902ull, false},
    {0xe747e584, "GerudoTrainingGround", 14142504315033903691ull, true},
    {0xea2c02b1, "FireTemple", 13965138192752257772ull, false},
});
} // namespace

std::span<const SongOfTimeFlag> SongOfTimeFlags() {
    return kSongOfTimeFlags;
}

namespace {
// coop_dungeon.h CapstanDir. Generated by tools/puppet_pack/autogen_flags.py --capstans from the romfs (it fails
// unless every placed mirror is a member of CapstanMirrorDirIndex, Hash and Value both, and its Int is saved).
constexpr std::array kCapstanDirs = std::to_array<CapstanDir>({  // 3 mirrors
    {0x006d8a32, 18, 4134211295195530777ull},
    {0x4ad80871, 31, 10089077959982954475ull},
    {0xd18c2aa4, 31, 9030734802946582124ull},
});
} // namespace

std::span<const CapstanDir> CapstanDirs() {
    return kCapstanDirs;
}

std::span<const LockDoor> LockDoors() {
    return kLockDoors;
}

const LockDoor* LockDoorOf(std::uint64_t lock) {
    for (const LockDoor& l : kLockDoors) {
        if (l.lock == lock) return &l;
    }
    return nullptr;
}

bool IsOwnLock(std::uint64_t lock) {
    // Asked for every object of every walk: the two locks of IsGanondorfDoor's doors by name, no search of kLockDoors
    // (dungeon_test checks them against the table).
    return lock == 13270606936311844433ull || lock == 7934496846596328412ull;
}

std::span<const LockDoor> LocksOfDoorFlag(std::uint32_t flag) {
    const auto first = std::find_if(kLockDoors.begin(), kLockDoors.end(),
                                    [flag](const LockDoor& l) { return l.flag == flag; });
    const auto last = std::find_if(first, kLockDoors.end(), [flag](const LockDoor& l) { return l.flag != flag; });
    return std::span<const LockDoor>(first, last);
}

namespace {

constexpr std::string_view kDungeonScenes[] = {
    "BottomOfTheWell", "DodongoCavern", "FireTemple", "ForestTemple", "GanonCastle",
    "GerudoTrainingGround", "IceCavern", "InsideGanonCastle", "InsideJabuJabuBelly",
    "InsideTheDekuTree", "ShadowTemple", "SpiritTemple", "WaterTemple"};

// The Forest Temple's twisted corridor (docs/sync-coverage.md).
constexpr std::string_view kCorridor[] = {
    "ForestTemple_TwistCorridor_IsReverse", "ForestTemple_TwistCorridor01_IsConstraint",
    "ForestTemple_TwistCorridor02_IsConstraint", "ForestTemple_SageOfForest_TwistedCorridor_A_01",
    "ForestTemple_SageOfForest_TwistedCorridor_A_02", "ForestTemple_SageOfForest_TwistedCorridor_A_03",
    "ForestTemple_SageOfForest_TwistedCorridor_A_04"};

// Gimmick events whose room results all come live by shared flags (row 98(2): class live, generated from the room
// graphs in coop_event_result.cpp; it replaces the hand-made list of player test 6, the Deku basement water and the
// torch room, both class live there) are not held: their flags carry the result. A flag that deletes the asker of a
// class-asker event (the Deku slingshot room's RoomC_Cleared, once held here by hand) is a generated result guard now
// (CoopEventResult::HoldFor): it waits only until our result is set, instead of until we leave the dungeon.

// Played scenes whose room results are all made from the played flag itself, read live, and which no room asker of
// that name waits for (so nothing is lost when the flag comes first): not held. Ganon's Castle's last trial
// (Defeat_Ganon's BarrierRemove_All plays Dm_InsideGanonCastle_0090): room 01 makes the tower lift's upper sensor
// (Room_01_Prefab_e183 node 9 -> Area_725e) and the lobby's four pots (_75af node 1) from it. Held, a player in
// another trial's room had the tower barrier gone (InsideGanonCastle_IsAllBarrierClear is live) but no lift sensor
// and no pots until they left the castle. A player in the starter's room still plays the scene with them: its start
// goes out at once (DUNGEON_EVENT), the played flag only at its end.
// The Water Temple's first water song (WaterTemple_WaterLevelChange01) and Ruto's first scene there (Dm_WaterTemple_0010):
// no water level hangs on either. The levels are WaterTemple_Room00_WaterLevel and the plain WaterTemple_WaterLevelChange
// 01/02/03 flags, which were never held. The song's played flag takes away the air wall on the main hall's floor
// (FldObj_AirWall_Player_Unridable, Presence), and both step the map's room counters of rooms 00 and 17, which only go
// up (TriggerDungeonRoomStepForward). Held, the wall stood for the other player on every load of the hall. The song's
// asker (the tablet) and Ruto's (room 17's Demo_WaterTemple_MeetAgainRutoEvent) read neither flag.
constexpr std::string_view kLiveScenes[] = {"Dm_InsideGanonCastle_0090", "Dm_WaterTemple_0010",
                                            "WaterTemple_WaterLevelChange01"};

// Ruto's meeting in the Water Temple's room 17: her area is deleted by Dm_WaterTemple_0015's played flag, she herself
// by Npc_Zora_Ruto_Adult_FastTouch (Room_17_Prefab_8d7f nodes 14 and 34). Both wait together (each player in the temple
// can still meet her), and once our own game has played 0015 (also joined: a joined scene never sets FastTouch, its
// starter's flow does) she goes.
constexpr std::uint32_t kRutoGone = 0xa54c7399;    // Npc_Zora_Ruto_Adult_FastTouch
constexpr std::uint32_t kRutoPlayed = 0x4a022de3;  // HavePlayedEvent.Dm_WaterTemple_0015

// The Forest Temple's Poe Sisters scene: the door from room 1 to the hall (ForestTemple_OpenDoor_Room01To02) plays it
// only while its played flag is 0, so it waits for a player who has not come through that door (report 108). A player
// who is past the hall without it (beside a partner by a warp or an unstuck) has no such door ahead, and room 16's
// ghost picture reads the flag live (Room_16_Prefab_90d8 node 5 IsGhostAppear): held, their picture stayed empty and
// Amy could not be fought. DefaultDungeonRoomIndex 0 and 1 are before the door, 2 is the hall (the door moves Link
// into it before it asks).
constexpr std::uint32_t kPoeSisters = 0x8d604980;  // HavePlayedEvent.Dm_ForestTemple_0010
constexpr int kPoeHall = 2;

std::string_view SceneOfEvent(std::string_view event) {
    // The game's own spellings, and the scene names that are not prefixes.
    if (event.starts_with("SpritTemple_")) return "SpiritTemple";
    if (event.starts_with("ForesetTemple_")) return "ForestTemple";
    if (event.starts_with("InsideJabu")) return "InsideJabuJabuBelly";
    if (event.starts_with("InsideGanonCastle_")) return "InsideGanonCastle";
    for (const std::string_view scene : kDungeonScenes) {
        if (event.starts_with(scene) && event.size() > scene.size() && event[scene.size()] == '_') {
            return scene;
        }
    }
    return "";
}

} // namespace

std::string_view EventOf(std::uint32_t hash) {
    constexpr std::string_view kPlayed = "HavePlayedEvent.";
    for (const Flag& f : kFlags) {
        if (f.hash == hash) {
            const std::string_view name = f.name;
            // fix-forest-0013-sets-0014-played-0153: a marked event's played mark is its marker flag, and its
            // HavePlayedEvent flag (another event's asker writes it too) names no event.
            for (const auto& m : CoopEventResult::PlayedMarkers()) {
                if (name == m.flag) return m.event;
            }
            if (!name.starts_with(kPlayed) || CoopEventResult::MarkerOf(name.substr(kPlayed.size())) != nullptr) {
                return {};
            }
            return name.substr(kPlayed.size());
        }
    }
    return {};
}

bool IsDungeonScene(std::string_view scene) {
    for (const std::string_view s : kDungeonScenes) {
        if (s == scene) return true;
    }
    return false;
}

std::optional<std::string_view> HeldIn(std::uint32_t hash) {
    for (const Flag& f : kFlags) {
        if (f.hash != hash) continue;
        const std::string_view name = f.name;
        constexpr std::string_view kPlayed = "HavePlayedEvent.";
        // fix-forest-0013-sets-0014-played-0153: a marked event is held by its marker flag (what its own asker
        // sets), as the others are by their played flag.
        for (const auto& m : CoopEventResult::PlayedMarkers()) {
            if (name != m.flag) continue;
            if (CoopEventResult::IsLive(m.event)) return std::nullopt;
            return m.scene;
        }
        if (name.starts_with(kPlayed)) {
            const std::string_view event = name.substr(kPlayed.size());
            // Its HavePlayedEvent flag is also the other scene's result (the box puzzle set up, the blue fire made):
            // a room flag, written at once.
            if (CoopEventResult::MarkerOf(event) != nullptr) return std::nullopt;
            if (CoopEventResult::IsLive(event)) return std::nullopt;
            for (const std::string_view live : kLiveScenes) {
                if (event == live) return std::nullopt;
            }
            return SceneOfEvent(event);
        }
        for (const std::string_view c : kCorridor) {
            if (name == c) return std::string_view("ForestTemple");
        }
        if (hash == kRutoGone) return std::string_view();  // as long as its scene's played flag
        return std::nullopt;
    }
    return std::nullopt;
}

bool HoldsHere(std::uint32_t hash, std::string_view scene, std::optional<int> room,
               const std::function<bool(std::uint32_t)>& ours) {
    const auto in = HeldIn(hash);
    if (!in || !(in->empty() ? IsDungeonScene(scene) : scene == *in)) return false;
    if (hash == kPoeSisters && scene == "ForestTemple" && room && *room > kPoeHall) return false;
    if (hash == kRutoGone && ours && ours(kRutoPlayed)) return false;
    return true;
}

std::span<const std::string_view> NotShared() {
    return kNotShared;
}

std::span<const Key> Keys() {
    return kKeys;
}

std::span<const Key> WorldKeys() {
    return kWorldKeys;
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
    for (const Flag& f : kLiveFlags) {
        keys.push_back(coop::host::FlagKey(f.hash, std::uint16_t{0}));
    }
    for (const AutogenFlag& f : kAutogenFlags) {
        keys.push_back(coop::host::FlagKey(f.hash, std::uint16_t{0}));
    }
    for (const LockDoorFlag& f : kLockDoorFlags) {  // row 73: a door any player opened is open for all
        if (IsGanondorfDoor(f.hash)) {
            continue;  // each player's own (kNotShared)
        }
        keys.push_back(coop::host::FlagKey(f.hash, std::uint16_t{0}));
    }
    for (const SongOfTimeFlag& f : kSongOfTimeFlags) {  // a block any player moved with the song is moved for all
        keys.push_back(coop::host::FlagKey(f.hash, std::uint16_t{0}));
    }
    for (const OpenHole& f : kOpenHoles) {  // a hole of Jabu-Jabu's floor that opened is open after a reload too
        keys.push_back(coop::host::FlagKey(f.hash, std::uint16_t{0}));
    }
    for (const Key& k : kLiveKeys) {  // a cow bone that gave its rupee (one way: coop_hook.cpp)
        keys.push_back(coop::host::FlagKey::key64_flag(k.key));
    }
    for (const CapstanDir& f : kCapstanDirs) {  // a Spirit Temple mirror points the same way after a reload
        keys.push_back(coop::host::FlagKey(f.hash, std::uint16_t{0}));
    }
    for (const Key& k : kKeys) {
        keys.push_back(coop::host::FlagKey::key64_flag(k.key));
    }
    for (const Key& k : kWorldKeys) {  // row 220: the overworld's and grottos' obstacles that stay done
        keys.push_back(coop::host::FlagKey::key64_flag(k.key));
    }
    shared = coop::host::SharedFlags(std::move(keys));  // sorts, drops repeats
    return shared->size() - before;
}

bool On() {
    return !EnvOff("LICHII_COOP_DUNGEON");
}

void AddShared(std::optional<coop::host::SharedFlags>& shared) {
    const bool on = On();
    const std::size_t added = Merge(shared, on);
#ifdef LICHII_COOP
    LOG_INFO(Core, "coop: dungeon: sharing {} dungeon flags and keys{}", added,
             on ? "" : " (off: LICHII_COOP_DUNGEON=0)");
#else
    (void)added;
#endif
}

} // namespace CoopDungeon
