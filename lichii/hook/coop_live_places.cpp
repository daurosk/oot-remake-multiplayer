// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where each shared room gimmick event (HavePlayedEvent.<event>, the list in
// coop_dungeon.cpp) is asked for: the placement in the 13 dungeons' Banc
// files whose RequestEventName, ShutterEvent, NomralEvent or
// OpenChainShutterEvent names it, at its Translate (x, height, z).
// Read from the romfs of build e0f3ccfaf50065ae (1.1.1), 2026-11-11.
// 204 places for 198 events; 5 events have no placement (story scenes and
// the Water Temple's level change, asked by graphs): never started here.
// The last field is the place's room (tools/puppet_pack/place_rooms.py, deku-ladder 2026-11-16: the room most of
// its asker's room-graph placements carry; -1 not known).
// Generated; docs/dungeon.md "Live events".
#include "coop_live_events.h"

namespace CoopLiveEvents {

namespace {

constexpr Place kPlaces[] = {
    {"BottomOfTheWell_08_Enemy_WipedOut", "BottomOfTheWell", 0.0f, 92.3f, -108.1f, 8},
    {"BottomOfTheWell_SilverToken_Appear", "BottomOfTheWell", -12.9f, 95.9f, -7.5f, 9},
    {"BottomOfTheWell_SilverToken_Unlock", "BottomOfTheWell", -17.6f, 95.9f, -12.3f, 9},
    {"Dm_DodongoCave_0010", "DodongoCavern", -49.0f, 115.5f, -45.9f, 10},
    {"Dm_FireTemple_0029", "FireTemple", -46.9f, 186.5f, -22.4f, 14},
    {"Dm_ForestTemple_0014", "ForestTemple", 60.3f, 115.8f, 0.8f, 25},
    {"Dm_InsideGanonCastle_0035", "InsideGanonCastle", -10.5f, 108.0f, -47.7f, 1},
    {"DodongoCavern_Gimmick_CandleStickShutter", "DodongoCavern", 32.5f, 108.0f, -44.5f, 8},
    {"DodongoCavern_Gimmick_DefeatLizalfos01", "DodongoCavern", 84.9f, 100.5f, -54.5f, 5},
    {"DodongoCavern_Gimmick_DefeatLizalfos02", "DodongoCavern", 94.3f, 114.9f, -49.0f, 16},
    {"DodongoCavern_Gimmick_EyeSwitch", "DodongoCavern", 68.2f, 127.3f, -6.6f, 14},
    {"DodongoCavern_Gimmick_StatueSwitch", "DodongoCavern", 80.0f, 102.0f, -6.5f, 2},
    {"DodongoCavern_Gimmick_SwitchShortcut", "DodongoCavern", 19.0f, 118.0f, -23.0f, 1},
    {"DodongoCavern_Gimmick_SwitchShutter_Room01", "DodongoCavern", 16.0f, 103.8f, -23.0f, -1},
    {"DodongoCavern_Gimmick_SwitchShutter_Room12", "DodongoCavern", -43.5f, 116.0f, -8.0f, 12},
    {"DodongoCavern_Gimmick_SwitchShutter_Room19", "DodongoCavern", 14.8f, 100.3f, -77.9f, 19},
    {"DodongoCavern_OpenShutterPlusZ_FocusOnEnemy", "DodongoCavern", 92.5f, 100.6f, -32.0f, 5},
    {"DodongoCavern_OpenShutterPlusZ_FocusOnEnemy_02", "DodongoCavern", 110.0f, 116.2f, -15.3f, 16},
    {"FireTemple_06_EyeSwitch", "FireTemple", 36.7f, 150.8f, 3.9f, 6},
    {"FireTemple_15_OpenShutter", "FireTemple", 7.3f, 103.5f, -12.0f, 15},
    {"FireTemple_LargePillarFallCamera", "FireTemple", -25.4f, 143.2f, -3.0f, -1},
    {"FireTemple_MovingFireWallCamera_Room16", "FireTemple", 28.0f, 149.1f, 17.1f, 16},
    {"FireTemple_OpenShutterPlusZ_FocusOnEnemy", "FireTemple", 3.5f, 100.0f, -33.3f, 3},
    {"FireTemple_OpenShutterPlusZ_FocusOnEnemy_02", "FireTemple", -64.0f, 148.0f, -6.5f, 24},
    {"FireTemple_OpenShutterPlusZ_FocusOnEnemy_02_B", "FireTemple", -64.0f, 148.0f, -6.5f, 24},
    {"FireTemple_PutOutFireWallTrap", "FireTemple", -61.3f, 156.2f, -15.9f, 10},
    {"FireTemple_Room24_FocusOnGimmick", "FireTemple", -72.2f, 149.9f, 3.3f, 24},
    {"FireTemple_SwitchFireCamera_Room04", "FireTemple", 93.1f, 141.0f, 16.3f, 4},
    {"FireTemple_SwitchFireCamera_Room12", "FireTemple", -67.5f, 187.3f, 14.2f, 12},
    {"FocusGimmick_BlueTentacleGimmick", "InsideJabuJabuBelly", 0.4f, 103.5f, -147.8f, 7},
    {"FocusGimmick_GreenTentacleGimmick", "InsideJabuJabuBelly", -2.2f, 104.4f, -85.6f, -1},
    {"FocusGimmick_RedTentacleGimmick0", "InsideJabuJabuBelly", 32.8f, 101.2f, -139.5f, 10},
    {"FocusOnGimmick_FireTemple_FlareDancer02", "FireTemple", -7.0f, 102.0f, -35.5f, 3},
    {"FocusOnGimmick_InsideJabuJabuBelly_02", "InsideJabuJabuBelly", 20.0f, 79.5f, -35.0f, 14},
    {"FocusOnGimmick_JabujabuLift", "InsideJabuJabuBelly", -1.0f, 77.5f, -41.2f, -1},
    {"ForestTemple_OpenDoor_Room01To02", "ForestTemple", 0.7f, 103.5f, 25.5f, -1},
    {"ForestTemple_OpenShutterPlusZ_FocusOnEnemy", "ForestTemple", 0.0f, 105.5f, -47.0f, 4},
    {"ForestTemple_OpenShutterPlusZ_FocusOnEnemy_02", "ForestTemple", -14.5f, 114.5f, -59.5f, 17},
    {"ForestTemple_Room02_ShutterOpen", "ForestTemple", 16.4f, 101.7f, -12.3f, 2},
    {"ForestTemple_Room04_OpenDoor_AppearTBox", "ForestTemple", 0.0f, 105.7f, -60.5f, 4},
    {"ForestTemple_Room11_TBoxAppear", "ForestTemple", -52.8f, 115.0f, 2.0f, 8},
    {"ForestTemple_Room12_WaterLevelDrop", "ForestTemple", -29.1f, 107.4f, -34.9f, 12},
    {"ForestTemple_Room17_BigTBoxAppear", "ForestTemple", 0.2f, 114.7f, -66.2f, 17},
    {"ForestTemple_Room17_ShutterOpen", "ForestTemple", -7.5f, 121.5f, -59.5f, 17},
    {"ForestTemple_Room17_TBoxAppear_CandleLight", "ForestTemple", -19.3f, 114.7f, -63.6f, 16},
    {"ForestTemple_Room17_TBoxAppear_CandleLight_ShutterOpen", "ForestTemple", 19.3f, 114.7f, -63.6f, 18},
    {"ForestTemple_Room17_TwoStalfosAppear", "ForestTemple", 4.8f, 132.8f, -60.4f, 17},
    {"ForestTemple_Room21_ShutterOpen", "ForestTemple", -58.2f, 105.1f, -60.4f, 21},
    {"ForestTemple_Room22_FallingCeiling", "ForestTemple", 55.9f, 120.3f, -43.9f, 24},
    {"ForestTemple_Room22_IceMelts", "ForestTemple", 56.5f, 137.7f, -10.7f, 23},
    {"ForestTemple_Room22_ShutterOpen", "ForestTemple", 54.3f, 104.9f, -19.8f, 24},
    {"ForestTemple_Room22_ShutterOpen_TBoxAppear", "ForestTemple", -68.0f, 107.0f, -26.5f, 22},
    {"ForestTemple_Room25_CandleLight_ShutterOpen", "ForestTemple", 53.3f, 106.0f, -3.9f, 25},
    {"ForestTemple_Room25_FirstTimeBLock", "FireTemple", -46.9f, 153.9f, 0.3f, 11},
    {"ForestTemple_Room25_FirstTimeBLock", "ForestTemple", -16.2f, 101.4f, -14.7f, 2},
    {"ForestTemple_Room27_CandleLight", "ForestTemple", -10.4f, 61.0f, 6.9f, 27},
    {"ForestTemple_Room27_IceMelts", "ForestTemple", 23.8f, 65.5f, -3.5f, 27},
    {"ForestTemple_Room27_ShutterOpen", "ForestTemple", 0.0f, 65.7f, -19.6f, 27},
    {"GerudoTrainingGround_00_FallTreasureBox", "GerudoTrainingGround", 2.5f, 99.5f, -9.8f, 0},
    {"GerudoTrainingGround_01_AppearTreasureBox_From00", "GerudoTrainingGround", -51.0f, 98.1f, -13.3f, 1},
    {"GerudoTrainingGround_02From03_SilverToken_Appear", "GerudoTrainingGround", -63.8f, 105.9f, -29.9f, 2},
    {"GerudoTrainingGround_02From03_SilverToken_Unlock", "GerudoTrainingGround", -64.1f, 105.9f, -34.6f, 2},
    {"GerudoTrainingGround_02_SilverToken_Appear", "GerudoTrainingGround", -66.1f, 111.9f, -44.3f, 2},
    {"GerudoTrainingGround_02_SilverToken_Unlock", "GerudoTrainingGround", -66.3f, 111.9f, -48.9f, 2},
    {"GerudoTrainingGround_03_AppaerTreasureBox", "GerudoTrainingGround", -53.8f, 104.0f, -88.5f, 3},
    {"GerudoTrainingGround_03_ShutterOpen", "GerudoTrainingGround", -36.3f, 119.5f, -92.9f, 3},
    {"GerudoTrainingGround_04_ActStoneGimmick", "GerudoTrainingGround", 13.1f, 99.9f, -87.5f, 4},
    {"GerudoTrainingGround_05_AppaerTreasureBox", "GerudoTrainingGround", 43.5f, 101.9f, -89.5f, 5},
    {"GerudoTrainingGround_05_DisappearFire", "GerudoTrainingGround", 44.9f, 107.6f, -84.4f, 5},
    {"GerudoTrainingGround_05_ShutterOpen", "GerudoTrainingGround", 34.4f, 108.5f, -89.8f, 5},
    {"GerudoTrainingGround_06_DisappearFire", "GerudoTrainingGround", 32.8f, 107.6f, -35.6f, 6},
    {"GerudoTrainingGround_06_SilverToken_Appear", "GerudoTrainingGround", 54.7f, 110.1f, -66.9f, 6},
    {"GerudoTrainingGround_06_SilverToken_Unlock", "GerudoTrainingGround", 59.5f, 110.1f, -71.6f, 6},
    {"GerudoTrainingGround_08_FenceFallDown", "GerudoTrainingGround", 0.7f, 101.1f, -45.0f, 8},
    {"GerudoTrainingGround_09_AppaerTreasureBox", "GerudoTrainingGround", 71.6f, 101.9f, -42.6f, 9},
    {"GerudoTrainingGround_09_SilverToken_Unlock", "GerudoTrainingGround", 76.4f, 101.9f, -47.2f, 9},
    {"GerudoTrainingGround_10_AppearTreasureBox", "GerudoTrainingGround", -44.2f, 104.2f, -124.7f, 10},
    {"GerudoTrainingGround_10_AppearTreasureBox", "GerudoTrainingGround", -43.6f, 109.9f, -137.3f, 10},
    {"GerudoTrainingGround_10_FallTreasureBox", "GerudoTrainingGround", -51.4f, 103.5f, -131.8f, 10},
    {"GerudoTrainingGround_Room04_StoneGimmick", "GerudoTrainingGround", 14.4f, 110.0f, -82.1f, 4},
    {"GerudoTrainingGround_Room07_TreasureAppear", "GerudoTrainingGround", 44.4f, 98.7f, -1.0f, 7},
    {"IceCavern_Gimmick_BlueFireShowup", "IceCavern", 19.1f, 115.2f, -69.9f, 5},
    {"IceCavern_Room01_DefeatEnemy", "IceCavern", -5.8f, 109.5f, 26.2f, 1},
    {"IceCavern_Room05_SilverToken_Appear", "IceCavern", 11.0f, 107.9f, -24.0f, 3},
    {"IceCavern_Room05_SilverToken_Unlock", "IceCavern", 14.9f, 107.9f, -24.0f, 3},
    {"IceCavern_Room06_SilverToken_Appear", "IceCavern", -49.1f, 113.0f, -8.5f, 8},
    {"IceCavern_Room06_SilverToken_Unlock", "IceCavern", -49.2f, 107.3f, -7.7f, 8},
    {"InsideGanonCastle_DefeatEnemy", "InsideGanonCastle", 0.0f, 139.6f, -22.9f, 20},
    {"InsideGanonCastle_DefeatEnemy_02", "InsideGanonCastle", -2.2f, 146.9f, -18.5f, 22},
    {"InsideGanonCastle_DefeatEnemy_03", "InsideGanonCastle", 2.3f, 149.7f, -24.7f, 24},
    {"InsideGanonCastle_Dungeon_AppaerTreasureBox", "InsideGanonCastle", -39.2f, 103.9f, 15.3f, 17},
    {"InsideGanonCastle_Dungeon_AppaerTreasureBox_02", "InsideGanonCastle", 24.4f, 105.5f, 22.3f, 2},
    {"InsideGanonCastle_Dungeon_AppaerTreasureBox_08", "InsideGanonCastle", 47.2f, 103.9f, -103.4f, 8},
    {"InsideGanonCastle_Dungeon_AppaerTreasureBox_12", "InsideGanonCastle", -38.2f, 99.8f, -21.0f, 12},
    {"InsideGanonCastle_Dungeon_AppearExtendingPlatform_03", "InsideGanonCastle", 39.7f, 102.8f, 41.4f, 3},
    {"InsideGanonCastle_Dungeon_BarrierRemove_Fire", "InsideGanonCastle", -40.0f, 141.0f, -78.9f, -1},
    {"InsideGanonCastle_Dungeon_BarrierRemove_Forest", "InsideGanonCastle", 50.3f, 119.2f, 66.1f, 4},
    {"InsideGanonCastle_Dungeon_BarrierRemove_Light", "InsideGanonCastle", -92.9f, 117.9f, -21.4f, 15},
    {"InsideGanonCastle_Dungeon_BarrierRemove_Shadow", "InsideGanonCastle", 30.8f, 129.5f, -75.3f, -1},
    {"InsideGanonCastle_Dungeon_BarrierRemove_Spirit", "InsideGanonCastle", -37.0f, 122.6f, 45.6f, 18},
    {"InsideGanonCastle_Dungeon_BarrierRemove_Water", "InsideGanonCastle", 68.2f, 118.0f, -26.8f, -1},
    {"InsideGanonCastle_Dungeon_EnemyAppear01", "InsideGanonCastle", -35.2f, 109.1f, 38.6f, 17},
    {"InsideGanonCastle_Dungeon_EnemyAppear02", "InsideGanonCastle", -28.5f, 110.2f, 45.3f, 17},
    {"InsideGanonCastle_Dungeon_EnemyAppear03", "InsideGanonCastle", -24.5f, 110.0f, 35.3f, 17},
    {"InsideGanonCastle_Dungeon_FocusOnGimmick_08_01", "InsideGanonCastle", 27.7f, 114.5f, -59.1f, 8},
    {"InsideGanonCastle_Dungeon_ShutterOpen_02_01", "InsideGanonCastle", 26.2f, 111.2f, 25.3f, 2},
    {"InsideGanonCastle_Dungeon_ShutterOpen_06_01", "InsideGanonCastle", 84.6f, 107.9f, -27.2f, 6},
    {"InsideGanonCastle_Dungeon_ShutterOpen_08_01", "InsideGanonCastle", 46.3f, 109.1f, -126.4f, 8},
    {"InsideGanonCastle_Dungeon_ShutterOpen_17_01", "InsideGanonCastle", -46.4f, 114.6f, 24.6f, 17},
    {"InsideGanonCastle_Dungeon_ShutterOpen_17_02", "InsideGanonCastle", -29.4f, 114.1f, 25.1f, 17},
    {"InsideGanonCastle_OpenShutterPlusZ_FocusOnEnemy", "InsideGanonCastle", -15.2f, 136.2f, -24.6f, -1},
    {"InsideGanonCastle_OpenShutterPlusZ_FocusOnEnemy_02", "InsideGanonCastle", 0.0f, 143.0f, -39.8f, -1},
    {"InsideGanonCastle_OpenShutterPlusZ_FocusOnEnemy_03", "InsideGanonCastle", 15.2f, 149.6f, -24.6f, -1},
    {"InsideGanonCastle_SilverToken_Appear_Room03", "InsideGanonCastle", 35.9f, 109.9f, 38.8f, 3},
    {"InsideGanonCastle_SilverToken_Appear_Room10", "InsideGanonCastle", -22.4f, 112.5f, -57.5f, 10},
    {"InsideGanonCastle_SilverToken_Appear_Room14", "InsideGanonCastle", -66.2f, 108.1f, -19.3f, 14},
    {"InsideGanonCastle_SilverToken_Appear_Room16", "InsideGanonCastle", -19.3f, 111.7f, 17.0f, 16},
    {"InsideGanonCastle_SilverToken_Unlock_Room03", "InsideGanonCastle", 37.8f, 109.9f, 32.4f, 3},
    {"InsideGanonCastle_SilverToken_Unlock_Room10", "InsideGanonCastle", -24.1f, 112.5f, -51.0f, 10},
    {"InsideGanonCastle_SilverToken_Unlock_Room14", "InsideGanonCastle", -61.6f, 108.1f, -14.4f, 14},
    {"InsideGanonCastle_SilverToken_Unlock_Room16", "InsideGanonCastle", -12.8f, 111.7f, 15.3f, 16},
    {"InsideJabuJabuBellyRoom01StepSwitch", "InsideJabuJabuBelly", 7.3f, 109.7f, -48.1f, 17},
    {"InsideJabuJabuBellyRoom05Swich", "InsideJabuJabuBelly", 26.8f, 106.4f, -57.4f, 5},
    {"InsideJabuJabuBellyRoom07StepSwitch", "InsideJabuJabuBelly", 15.0f, 100.7f, -138.8f, 7},
    {"InsideJabuJabuBellyRoom07StepSwitch02", "InsideJabuJabuBelly", -12.5f, 98.1f, -136.0f, 7},
    {"InsideJabuJabuBellyRoom14StepSwitch", "InsideJabuJabuBelly", 32.0f, 78.0f, -69.6f, 14},
    {"InsideJabuJabuBellyRoom14StepSwitch_Under", "InsideJabuJabuBelly", 26.5f, 78.0f, -69.6f, 14},
    {"InsideJabuJabuBelly_FocusGimmick_Tentacle", "InsideJabuJabuBelly", -25.4f, 94.1f, -181.5f, 11},
    {"InsideJabuJabuBelly_FocusOnGimmick", "InsideJabuJabuBelly", -1.5f, 92.6f, -24.6f, 0},
    {"InsideJabuJabuBelly_Room12_TreasureBoxAppear", "InsideJabuJabuBelly", 23.8f, 92.2f, -174.5f, 12},
    {"InsideJabuJabuBelly_TreasureBoxAppear", "InsideJabuJabuBelly", -29.1f, 92.3f, -131.9f, 9},
    {"InsideTheDekuTree_Gimmick_CandleAndSpiderWeb", "InsideTheDekuTree", -10.0f, 82.5f, -9.5f, 4},
    {"InsideTheDekuTree_Gimmick_FallingLadder", "InsideTheDekuTree", -37.5f, 117.8f, 12.5f, 2},
    {"InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree", -22.6f, 122.6f, -3.8f, 3},
    {"InsideTheDekuTree_Gimmick_RoomF_EyeSwitch", "InsideTheDekuTree", -14.5f, 82.7f, 27.8f, 5},
    {"InsideTheDekuTree_Gimmick_RoomG_WaterLevelDrop", "InsideTheDekuTree", -23.5f, 81.0f, 34.5f, 6},
    {"InsideTheDekuTree_Gimmick_RoomH_CandleStick", "InsideTheDekuTree", -63.6f, 86.0f, 47.2f, 7},
    {"ShadowTemple_01_BeakStatue_Clear", "ShadowTemple", 51.7f, 107.3f, -0.3f, 1},
    {"ShadowTemple_03_EnemyAnnihilation_Clear", "ShadowTemple", 2.6f, 93.9f, -24.0f, 3},
    {"ShadowTemple_04_EnemyAnnihilation_Clear", "ShadowTemple", -74.4f, 97.3f, -10.1f, 4},
    {"ShadowTemple_07_EnemyAnnihilation_Clear", "ShadowTemple", 96.5f, 90.4f, 20.6f, 7},
    {"ShadowTemple_10_EnemyAnnihilation_Clear", "ShadowTemple", 168.8f, 64.8f, 98.5f, 10},
    {"ShadowTemple_13_EnemyAnnihilation_DOWN_Clear", "ShadowTemple", 39.3f, 61.2f, 34.9f, 13},
    {"ShadowTemple_13_EnemyAnnihilation_UP_Clear", "ShadowTemple", 20.8f, 64.7f, 34.9f, 13},
    {"ShadowTemple_15_EnemyAnnihilation_Clear", "ShadowTemple", 122.8f, 56.6f, 6.1f, 15},
    {"ShadowTemple_16_EnemyAnnihilation_Clear", "ShadowTemple", 103.4f, 52.0f, -17.6f, 16},
    {"ShadowTemple_19_EnemyAnnihilation_Clear", "ShadowTemple", -180.9f, 49.2f, -64.5f, 19},
    {"ShadowTemple_21_EnemyAnnihilation_Clear", "ShadowTemple", -181.9f, 44.3f, -14.8f, 21},
    {"ShadowTemple_Gimmick_Focus_LargeJar_Key", "ShadowTemple", 36.3f, 56.2f, 33.4f, 13},
    {"ShadowTemple_Room06_SilverToken_Appear", "ShadowTemple", 91.1f, 95.1f, -25.7f, 6},
    {"ShadowTemple_Room06_SilverToken_Unlock", "ShadowTemple", 95.0f, 95.1f, -25.7f, 6},
    {"ShadowTemple_Room09_SilverToken_Appear", "ShadowTemple", 48.8f, 64.4f, 80.0f, 9},
    {"ShadowTemple_Room09_SilverToken_Unlock", "ShadowTemple", 44.9f, 64.4f, 80.0f, 9},
    {"ShadowTemple_Room12_SilverToken_Appear", "ShadowTemple", 48.5f, 60.5f, 33.1f, 12},
    {"ShadowTemple_Room12_SilverToken_Unlock", "ShadowTemple", 46.2f, 60.5f, 32.6f, 12},
    {"SpiritTemple_FaceIsBroken_Effect", "SpiritTemple", -3.2f, 141.6f, -65.9f, -1},
    {"SpiritTemple_Level_Room_03_BoardNetFall", "SpiritTemple", -55.0f, 107.3f, -51.8f, 2},
    {"SpiritTemple_Level_Room_04_EyeSwitchOn", "SpiritTemple", -31.3f, 107.9f, -81.7f, 3},
    {"SpiritTemple_Level_Room_05_SilverToken_Appear", "SpiritTemple", -9.9f, 112.7f, -59.1f, 4},
    {"SpiritTemple_Level_Room_05_SilverToken_Unlock", "SpiritTemple", -9.9f, 112.7f, -63.0f, 4},
    {"SpiritTemple_Level_Room_07_SunSwitchOn", "SpiritTemple", -32.2f, 123.8f, -48.8f, 6},
    {"SpiritTemple_Level_Room_08_SwitchOn_01", "SpiritTemple", -17.1f, 131.7f, -44.1f, 7},
    {"SpiritTemple_Level_Room_10_SilverToken_Appear", "SpiritTemple", -45.5f, 141.3f, -13.3f, 9},
    {"SpiritTemple_Level_Room_10_SilverToken_Unlock", "SpiritTemple", -45.5f, 141.3f, -17.1f, 9},
    {"SpiritTemple_Level_Room_10_SwitchOn_01", "SpiritTemple", -59.0f, 132.8f, -27.7f, 9},
    {"SpiritTemple_Level_Room_16_SilverToken_Appear", "SpiritTemple", 47.3f, 108.2f, -48.4f, 15},
    {"SpiritTemple_Level_Room_16_SilverToken_Unlock", "SpiritTemple", 47.3f, 108.2f, -52.3f, 15},
    {"SpiritTemple_Level_Room_19_SwitchOn_01", "SpiritTemple", 40.9f, 119.2f, -47.5f, 18},
    {"SpiritTemple_Level_Room_19_SwitchOn_01", "SpiritTemple", 31.4f, 120.0f, -41.6f, 18},
    {"SpiritTemple_Level_Room_19_wallmaster", "SpiritTemple", 41.9f, 125.7f, -41.9f, 18},
    {"SpiritTemple_Level_Room_30_BoardNetFall", "SpiritTemple", 19.8f, 159.5f, -77.8f, 29},
    {"SpiritTemple_Level_Room_32_SwitchOn_01", "SpiritTemple", -23.8f, 159.9f, -49.7f, 31},
    {"SpiritTemple_Room19_SunSwitchShutterOpen", "SpiritTemple", 27.1f, 120.7f, -47.6f, 18},
    {"SpritTemple_Room03_OpenShutter", "SpiritTemple", -33.6f, 104.8f, -32.7f, 1},
    {"SpritTemple_Room04_OpenShutter", "SpiritTemple", -31.7f, 108.1f, -77.1f, 3},
    {"SpritTemple_Room05_AppearTreasure", "SpiritTemple", -15.3f, 104.7f, -58.0f, 4},
    {"SpritTemple_Room07_AppearTreasure", "SpiritTemple", -39.2f, 119.2f, -41.9f, 6},
    {"SpritTemple_Room08_AppearTreasureBox", "SpiritTemple", 0.0f, 114.2f, -55.3f, 7},
    {"SpritTemple_Room08_OpenShutter", "SpiritTemple", 1.5f, 118.4f, -51.4f, 7},
    {"SpritTemple_Room12_OpenShutter", "SpiritTemple", -48.0f, 136.4f, 24.8f, 11},
    {"SpritTemple_Room14_OpenShutter", "SpiritTemple", 33.4f, 104.8f, -34.3f, 13},
    {"SpritTemple_Room22_OpenShutter", "SpiritTemple", 47.2f, 131.8f, -17.8f, 21},
    {"SpritTemple_Room22_StepSwitch", "SpiritTemple", 46.5f, 134.0f, -25.3f, 21},
    {"SpritTemple_Room23_StepSwitch", "SpiritTemple", 56.7f, 131.6f, -16.6f, 22},
    {"SpritTemple_Room23_SunSwitch", "SpiritTemple", 55.9f, 133.0f, -33.6f, 22},
    {"SpritTemple_Room25_OpenShutter", "SpiritTemple", 55.7f, 134.1f, 23.9f, 24},
    {"SpritTemple_Room30_StepSwitch", "SpiritTemple", 23.1f, 150.9f, -71.4f, 29},
    {"SpritTemple_Room31_OpenShutter", "SpiritTemple", -3.0f, 158.1f, -46.9f, 30},
    {"StoneOfWater_ElevatedFloor", "InsideJabuJabuBelly", -40.7f, 84.7f, -109.9f, 6},
    {"WaterTempleRoom08HitSwitch", "WaterTemple", -39.0f, 96.0f, -21.6f, 8},
    {"WaterTempleRoom14StepSwitch", "WaterTemple", 1.5f, 100.0f, -109.3f, 14},
    {"WaterTempleRoom22Clear", "WaterTemple", -83.5f, 135.5f, -69.6f, 22},
    {"WaterTempleRoom22Close", "WaterTemple", -70.2f, 135.5f, -80.8f, 22},
    {"WaterTemple_DarkLink_DoorMovement", "WaterTemple", -77.9f, 125.5f, -87.2f, 22},
    {"WaterTemple_DarkLink_DoorMovement", "WaterTemple", -77.9f, 125.5f, -87.2f, 22},
    {"WaterTemple_DarkLink_DoorMovement", "WaterTemple", -77.9f, 125.5f, -36.2f, -1},
    {"WaterTemple_DarkLink_DoorMovement", "WaterTemple", -77.9f, 125.5f, -36.2f, -1},
    {"WaterTemple_EyeSwitch_Focus", "WaterTemple", 0.7f, 116.1f, -29.3f, 0},
    {"WaterTemple_EyeSwitch_Focus", "WaterTemple", -33.5f, 118.9f, -40.7f, 21},
    {"WaterTemple_FocusGimmick_Room18", "WaterTemple", 41.5f, 100.0f, -4.5f, 18},
    {"WaterTemple_FocusonGimmick_02", "WaterTemple", -6.7f, 89.6f, -4.5f, 2},
    {"WaterTemple_Room06_Waterlevelrise_FocusOnGimmick", "WaterTemple", -71.8f, 121.2f, -15.1f, 6},
    {"WaterTemple_Room17_FocusOnGimmick", "WaterTemple", 25.0f, 102.3f, -4.7f, 17},
    {"WaterTemple_Waterlevelrise_FocusOnGimmick", "WaterTemple", -35.4f, 103.8f, 17.4f, 3},
};

// design-boss-door-entry-0142 phase 0: the eight boss rooms' entry doors, by CoopBoss::Rooms() index. Generated by
// tools/puppet_pack/boss_doors.py from the same romfs (2026-12-12); do not edit, run the tool again.
constexpr BossDoor kBossDoors[] = {
{0, "InsideTheDekuTree", 2271429267365535837ull, -29.0f, 53.0f, 46.6f, 0.00f, 1.00f, 10, "", "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "", 0ull, "", false, 0.0f, 0.0f, 0.0f},  // Obj_SwitchShutter_A_01
    {1, "DodongoCavern", 16871561526373450485ull, 10.3f, 92.4f, -77.9f, -1.00f, 0.00f, 19, "", "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "", 0ull, "Get_StoneOfFire_AppearBoss", false, 24.0f, 80.2f, -77.1f},  // Obj_DodongoCave_SwitchShutter_A_01
    {2, "InsideJabuJabuBelly", 8015922362823848795ull, 41.9f, 104.1f, -92.7f, 0.00f, -1.00f, 16, "Get_StoneOfWater_BossAppear", "Get_StoneOfWater_BossAppear", "", 0ull, "Get_StoneOfWater_BossAppear", true, 0.0f, 0.0f, 0.0f},  // Obj_InsideJabu_Jabu_SwitchShutter_A_01
    {3, "ForestTemple", 11429592239509371885ull, 0.0f, 59.5f, -40.9f, 0.00f, -1.00f, 27, "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenDoorChainLockMoveToPlusZ_Boss", 1742952115574306870ull, "ForestTemple_SageOfForest_PhantomGanonAppearance", false, -9.0f, 80.9f, -67.9f},  // Obj_ForestTemple_SwitchShutter_A_04
    {4, "FireTemple", 7971893604208202501ull, -39.0f, 105.0f, 0.0f, -1.00f, 0.00f, 2, "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenDoorChainLockMoveToPlusZ_Boss", 16745846041661854430ull, "SageOfFire_BossAppear", false, -64.8f, 108.5f, 0.1f},  // Obj_FireTemple_SwitchShutter_A_02
    {5, "WaterTemple", 16702516366265541739ull, -4.5f, 131.4f, -71.2f, 0.00f, -1.00f, 23, "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenDoorChainLockMoveToPlusZ_Boss", 8150285017328247978ull, "Demo_SageOfWater_BossAppears", false, -0.5f, 139.5f, -90.0f},  // Obj_WaterTemple_SwitchShutter_A_04
    {6, "ShadowTemple", 12557339757091997106ull, -138.5f, 42.0f, 19.1f, 0.00f, 1.00f, 22, "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenShutterMoveToPlusZ_Boss", "Common_Dungeon_OpenDoorChainLockMoveToPlusZ_Boss", 2886468236376982865ull, "ShadowTemple_BossAppear", false, -137.1f, 10.7f, 36.6f},  // Obj_ShadowTemple_SwitchShutter_A_01
    {7, "SpiritTemple", 8544696912463075599ull, 0.0f, 135.0f, -119.3f, 0.00f, -1.00f, 33, "Common_Dungeon_OpenShutterMoveToPlusZ", "", "Common_Dungeon_OpenDoorChainLockMoveToPlusZ", 0ull, "SageOfSpirit_BossStart", false, 0.0f, 155.5f, -157.9f},  // Obj_SpiritTemple_SwitchShutter_A_04
};

} // namespace

std::span<const Place> Places() {
    return kPlaces;
}

std::span<const BossDoor> BossDoors() {
    return kBossDoors;
}

const BossDoor* BossDoorOf(std::uint8_t boss) {
    for (const auto& d : kBossDoors) {
        if (d.boss == boss) {
            return &d;
        }
    }
    return nullptr;
}

} // namespace CoopLiveEvents
