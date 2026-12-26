// Tests for which room objects their own logic drives (lichii/hook/coop_room_objects.cpp, room-objects).
#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_dungeon.h"
#include "coop_event_result.h"
#include "coop_eye_switch.h"
#include "coop_room_objects.h"

using namespace CoopRoomObjects;

TEST_CASE("room objects: the generated table is whole and the issues' objects are in it") {
    const auto all = Placements();
    CHECK(all.size() == 155);
    std::size_t driven = 0;
    std::set<std::string> scenes;
    for (const Placement& p : all) {
        driven += p.why.empty() ? 0 : 1;
        scenes.emplace(p.scene);
    }
    CHECK(driven == 27);
    CHECK(scenes.contains("InsideTheDekuTree"));
    CHECK(scenes.contains("InsideJabuJabuBelly"));
    CHECK(scenes.contains("ForestTemple"));
}

TEST_CASE("room objects: switch-, sensor- and rider-driven objects are driven, free movers are not") {
    // #194 / tracker 90: the Deku Tree compass-room lifts rise on their plate's OnState (IsOn).
    const Placement* lift = Nearest("InsideTheDekuTree", "Obj_InsideTheDekuTree_ElevatorLift_A_01", {-25.4f, 118.0f, -1.6f});
    REQUIRE(lift != nullptr);
    CHECK(lift->why == "IsOn");
    // Its limit part has no logic of its own; it is placed on the lift and moves with it.
    CHECK(Driven("InsideTheDekuTree", "Obj_InsideTheDekuTree_ElevatorLiftLim_A_01", {-25.4f, 114.4f, -1.6f}));
    // #249: Jabu-Jabu's moving floor starts on a sensor and its rider plug.
    const Placement* floor = Nearest("InsideJabuJabuBelly", "Obj_InsideJabu_Jabu_MoveFloor_A_01", {0.3f, 95.0f, -42.6f});
    REQUIRE(floor != nullptr);
    CHECK(floor->why == "IsInPlayer+IsTargetFloor+RideOnPlayer");
    // #196: the water room's wave and its floor run free (their phase is the only difference).
    CHECK_FALSE(Driven("InsideTheDekuTree", "GroundControlActor_WaveLoop", {-26.2f, 82.3f, 38.0f}));
    CHECK_FALSE(Driven("InsideTheDekuTree", "Obj_Deku_MoveFloor_A_01", {-28.0f, 75.4f, 37.0f}));
    // A reset-only input (ForceWarp) does not drive a mover.
    CHECK_FALSE(Driven("InsideTheDekuTree", "GroundControlActor_ResidentMoveTo", {-27.5f, 87.5f, 28.1f}));
    // Not in the table: free.
    CHECK_FALSE(Driven("Kokiri", "Obj_InsideTheDekuTree_ElevatorLift_A_01", {0.0f, 0.0f, 0.0f}));
    CHECK(Nearest("InsideTheDekuTree", "Obj_NotAPlatform", {0.0f, 0.0f, 0.0f}) == nullptr);
}

TEST_CASE("room objects: design-looping-movers-phase-0143 phase 2: the hookshot float floor has its placement, free") {
    // Obj_WaterTemple_FloatFloor_HookShot_A_02 (UpDownLift: waits 240 frames at home and at the far end, 9 m apart):
    // one placed, room 5. Its placement is home for the counter reader (within CoopCounters::kHomeM 0.5 m), its far
    // stop 9 m away is not; no wired input and no rider plug, so its waits are lined up like Dodongo's lifts.
    const Placement* f = Nearest("WaterTemple", "Obj_WaterTemple_FloatFloor_HookShot_A_02", {-38.685f, 110.894f, -4.5f});
    REQUIRE(f != nullptr);
    CHECK(f->why.empty());
    CHECK_FALSE(PlayerDriven(f->why));
    float home2 = 0.0f;
    float far2 = 0.0f;
    const std::array<float, 3> home{-38.685f, 110.894f, -4.5f};
    const std::array<float, 3> far{-38.685f, 110.894f + 9.0f, -4.5f};
    for (std::size_t i = 0; i < 3; ++i) {
        home2 += (home[i] - f->place[i]) * (home[i] - f->place[i]);
        far2 += (far[i] - f->place[i]) * (far[i] - f->place[i]);
    }
    CHECK(home2 <= 0.5f * 0.5f);
    CHECK(far2 > 0.5f * 0.5f);
    // The plain float floors stay out of the table (they float on the water level; they match already).
    CHECK(Nearest("WaterTemple", "Obj_WaterTemple_FloatFloor_A_01", {0.0f, 0.0f, 0.0f}) == nullptr);
}

TEST_CASE("room objects: one name, two placements: the nearest decides") {
    // Dodongo's Cavern: of three MoveFloor_A_01, only the shortcut one has a wired input.
    CHECK(Driven("DodongoCavern", "Obj_DodongoCave_MoveFloor_A_01", {10.5f, 99.0f, -23.0f}));
    CHECK_FALSE(Driven("DodongoCavern", "Obj_DodongoCave_MoveFloor_A_01", {-10.5f, 99.0f, -23.0f}));
}

TEST_CASE("room objects: a place with a child and an adult scene is found by either running name") {
    CHECK(Nearest("GerudoValley_Adult", "Land_GerudoValley_lift_A_01", {-7.4f, 100.9f, -11.6f}) != nullptr);
    CHECK(Driven("Market_Child", "GroundControlActor_SimpleMoveTo", {-43.1f, 102.2f, 1.4f}));
    CHECK(Nearest("GerudoValleyX", "Land_GerudoValley_lift_A_01", {-7.4f, 100.9f, -11.6f}) == nullptr);
}

TEST_CASE("room objects: row 164: only a player's own inputs make a mover the player's") {
    // A rider's lift or a player sensor: its own player moves it in each game.
    CHECK(PlayerDriven("RideOnPlayer"));
    CHECK(PlayerDriven("IsInPlayer+IsTargetFloor+RideOnPlayer"));
    CHECK(PlayerDriven("IsTargetFloor+RideOnPlayer"));
    // A shared switch's or event's input: the same in every game (Dodongo's shortcut lift loops like the others).
    CHECK_FALSE(PlayerDriven("IsShortCutMove"));
    CHECK_FALSE(PlayerDriven("IsOn"));
    CHECK_FALSE(PlayerDriven("MoveToPosX"));
    CHECK_FALSE(PlayerDriven("BootUp+IsPreEvent+IsResetAngle"));
    CHECK_FALSE(PlayerDriven("with Obj_DodongoCave_MoveFloor_A_01"));
    CHECK_FALSE(PlayerDriven(""));
    // Every rider lift of the table is a player's (no rider placement is missed).
    for (const Placement& p : Placements()) {
        if (RiderName(p.name) && !p.why.empty() && !p.why.starts_with("with ")) {
            CHECK_MESSAGE(PlayerDriven(p.why), p.name);
        }
    }
}

TEST_CASE("room objects: the rider names are the logic types with RideOnPlayer") {
    CHECK(RiderName("Obj_ForestTemple_Elevator_A_01"));
    CHECK(RiderName("Obj_InsideJabu_Jabu_ElevatorLift_A_01"));
    CHECK(RiderName("Obj_InsideJabu_Jabu_ElevatorLift_A_02"));
    CHECK(RiderName("Obj_InsideJabu_Jabu_MoveFloor_A_01"));
    // fable-g3-objects: by the logic, whatever the name (no platform name part in these two).
    CHECK(RiderName("Obj_FireTemple_RiseFloor_A_02"));
    CHECK(RiderName("Obj_InsideGanonCastle_ElevatedFloor_A_01"));
    CHECK_FALSE(RiderName("Obj_FireTemple_RiseFloor_A_01"));  // GimmickOn, no rider plug
    CHECK_FALSE(RiderName("Obj_InsideTheDekuTree_ElevatorLift_A_01"));  // OnPlayer, no RideOnPlayer
    CHECK_FALSE(RiderName("GroundControlActor_WaveLoop"));
}

TEST_CASE("room objects: every dungeon mover group's flag is shared, or left out on purpose (issue 249)") {
    // The flag is the group's only input (its ResidentMoveTo has none in the room graph), so a group whose flag does
    // not reach the other games never moves there: Jabu-Jabu's room 14 water, before this.
    std::set<std::string> shared;
    for (const auto& f : CoopDungeon::Flags()) shared.insert(f.name);
    std::set<std::string> own;
    for (const std::string_view n : CoopDungeon::NotShared()) own.insert(std::string(n));
    std::size_t dungeon_groups = 0;
    for (const CoopRoomObjects::GroupFlag& g : CoopRoomObjects::GroupFlags()) {
        if (!CoopDungeon::IsDungeonScene(g.scene)) continue;  // overworld groups: docs/dungeon.md
        ++dungeon_groups;
        CAPTURE(std::string(g.scene));
        CAPTURE(std::string(g.flag));
        const std::string flag(g.flag);
        CHECK((shared.contains(flag) || own.contains(flag)));
        CHECK(shared.contains(flag) != own.contains(flag));
    }
    CHECK(dungeon_groups >= 30);
    CHECK(shared.contains("Gimmick_Insidejabujabu_Updown_MoveWater"));
    CHECK(shared.contains("Gimmick_Insidejabujabu_down_MoveWater"));
    CHECK(own.contains("InsideTheDekuTree_BossArea_ShutIn"));  // where one player is in the boss fight (issue 148)
    // The Water Temple's level is the one Int.
    std::size_t ints = 0;
    for (const CoopRoomObjects::GroupFlag& g : CoopRoomObjects::GroupFlags()) {
        if (!g.is_int) continue;
        ++ints;
        CHECK(g.flag == "WaterTemple_Room00_WaterLevel");
    }
    CHECK(ints == 4);
}

TEST_CASE("room objects: a switch plug that also raises an event asker is held only behind its asker's guard (g3-objects)") {
    // room_objects.py: such a plug (any romfs asker; not a line CoopEyeSwitch drives) is a line only when flags stop
    // EVERY asker it raises; the hold waits for them (owner 07:40 UTC 11-17: result only).
    std::set<std::string> shared;
    for (const auto& f : CoopDungeon::Flags()) shared.insert(f.name);
    struct Want {
        std::string_view scene, name;
        std::array<float, 3> at;
        std::string_view plug, guard, event;
    };
    const Want held[] = {
        // a step switch's OnState: Jabu-Jabu room 1's shutters (the trigger reads the flag negated)
        {"InsideJabuJabuBelly", "Obj_InsideJabu_Jabu_StepSwitch_A_03", {8.5f, 102.5f, -51.4f}, "OnState",
         "InsideJabuJabuBelly_Gimmick_Onswitch_first", "InsideJabuJabuBellyRoom01StepSwitch"},
        // the same switch in Room 7: its gate's lock, through a flag that is each game's own (followers audit)
        {"InsideJabuJabuBelly", "Obj_InsideJabu_Jabu_StepSwitch_A_03", {7.7f, 92.3f, -141.3f}, "OnState",
         "Insidejabujabu_Gimmick_Room7Event", "InsideJabuJabuBellyRoom07StepSwitch"},
        // a step switch's OnState: the Deku Tree room D lifts (the flag deletes the asker, read only at the room's
        // load: a load guard, see below)
        {"InsideTheDekuTree", "Obj_StepSwitch_A_02", {-17.5f, 119.6f, -4.9f}, "OnState",
         "InsideTheDekuTree_RoomD_StepSwitch_On_01", "InsideTheDekuTree_Gimmick_RoomD_PlatformUp"},
        // a step switch's OnState read by a chest: GTG room 5
        {"GerudoTrainingGround", "Obj_StepSwitch_A_04", {52.2f, 97.5f, -86.0f}, "OnState",
         "GerudoTrainingGround_Dungeon_Room05_StepSwitch", "GerudoTrainingGround_05_DisappearFire"},
        // a sun switch's isLightMax: Spirit room 19's mirror (this asker of the event is deleted by the flag)
        {"SpiritTemple", "Obj_SolarSwitch_A_02", {45.8f, 121.5f, -47.5f}, "isLightMax",
         "SpiritTemple_Room19_LightSwitch_On_01", "SpiritTemple_Level_Room_19_SwitchOn_01"},
    };
    for (const Want& w : held) {
        CAPTURE(w.name);
        const auto lines = SwitchPlugsOf(w.scene, w.name, w.at);
        REQUIRE(lines.size() == 1);
        CHECK(lines[0]->plug == w.plug);
        // objects-next-a-6: the Deku Tree room D compass asker reads its delete flag only at the room's load (an AND
        // with UpdateOnce 1, Room_D_Prefab_b6c3): a load guard. The others are read live.
        const bool at_load = w.scene == "InsideTheDekuTree";
        CHECK(lines[0]->guard == (at_load ? "load:" + std::string(w.guard) : std::string(w.guard)));
        const auto guards = GuardFlags(*lines[0]);
        REQUIRE(guards.size() == 1);
        CHECK(guards[0] == GuardFlag{w.guard, at_load});
        CHECK(shared.contains(std::string(w.guard)));  // the presser's flag reaches us live
        // a live guard is also a guard of that event in the eye-switch table (the tool reads the same wiring); a
        // load guard is not (landing it live deletes nothing: g1-events c9e1b780)
        bool listed = false;
        for (const CoopEyeSwitch::Guard& g : CoopEyeSwitch::Guards()) {
            if (g.flag == w.guard && g.scene == w.scene && g.event == w.event) listed = true;
        }
        CHECK(listed == !at_load);
        // not held in the dungeon (coop_dungeon HeldIn): else the hold would never be armed while we are there
        CHECK_FALSE(CoopDungeon::HeldIn(coop::protocol::flag_hash(w.guard)).has_value());
    }
    // review-a38-3: askers with no live place (not in coop_eye_switch.cpp) count too. Forest room 11's step switch is
    // held behind its shared flag; Dodongo room 17's eye switches (camera focus, Navi flags never shared) behind each
    // asker's own flag, on once that player's own focus has played: never a replay, never held blindly.
    const Want romfs_only[] = {
        {"ForestTemple", "Obj_StepSwitch_A_01", {-74.0f, 125.5f, -1.0f}, "OnState",
         "ForestTemple_SageOfForest_ElevatorSwitch_01", "ForestTemple_Room11_ElevatorStart"},
        {"DodongoCavern", "Obj_EyeSwitch_A_05", {65.7f, 121.8f, -23.0f}, "OnState", "DodongoCavern_NaviHelp_17_00",
         "FocusOnGimmick_Basic"},
        {"DodongoCavern", "Obj_EyeSwitch_A_05", {75.4f, 118.3f, -15.0f}, "OnState", "DodongoCavern_NaviHelp_17_01",
         "FocusOnGimmick_Basic"},
    };
    for (const Want& w : romfs_only) {
        CAPTURE(w.at[0]);
        const auto lines = SwitchPlugsOf(w.scene, w.name, w.at);
        REQUIRE(lines.size() == 1);
        CHECK(lines[0]->plug == w.plug);
        CHECK(lines[0]->guard == w.guard);
        CHECK(shared.contains(std::string(w.guard)) == (w.scene == "ForestTemple"));
        for (const CoopEyeSwitch::Guard& g : CoopEyeSwitch::Guards()) {
            CHECK_FALSE((g.scene == w.scene && g.event == w.event));  // the case the C++ table could not see
        }
    }
    // A hammer or hit switch's OnState and Spirit room 19's other two suns: no shared flag stops their askers, so they
    // are never held; the event's result flag turns the follower's switch on through its own ON input (ForceControl,
    // isCleared), the native path. That flag must be shared.
    const Want not_held[] = {
        {"SpiritTemple", "Obj_HammerSwitch_A_01", {18.0f, 129.1f, -68.5f}, "OnState", "SpiritTemple_Room08_Unlocked_01", ""},
        {"SpiritTemple", "Obj_SwitchHit_A_02", {33.6f, 111.8f, -30.7f}, "OnState", "SpiritTemple_Room14_Unlocked_01", ""},
        {"SpiritTemple", "Obj_SwitchHit_A_05", {0.0f, 153.1f, -46.0f}, "OnState", "SpiritTemple_Room31_Unlocked", ""},
        {"SpiritTemple", "Obj_SolarSwitch_A_02", {28.0f, 121.5f, -40.1f}, "isLightMax", "SpiritTemple_Room19_LightSwitch_On_02", ""},
        {"SpiritTemple", "Obj_SolarSwitch_A_02", {35.4f, 121.5f, -37.2f}, "isLightMax", "SpiritTemple_Room19_LightSwitch_On_03", ""},
    };
    for (const Want& w : not_held) {
        CAPTURE(w.at[0]);
        CHECK(SwitchPlugsOf(w.scene, w.name, w.at).empty());
        CHECK(shared.contains(std::string(w.guard)));
    }
    // Every guarded switch line is one of the seven above; the timed switches keep no guard. The fire plugs (sync-holes
    // p1) have the guard "own" exactly when they raise an asker, and never a flag guard.
    // The light plug (p2: the Spirit Temple's big mirror) raises no asker and has no guard.
    std::size_t guarded = 0, switches = 0, fire = 0, light = 0, eyes = 0;
    for (const SwitchPlug& s : SwitchPlugs()) {
        if (FireLine(s)) {
            ++fire;
            CAPTURE(s.scene);
            CAPTURE(s.place[0]);
            CHECK(OwnGuarded(s) == !s.asks.empty());
            CHECK(GuardFlags(s).empty());
            continue;
        }
        if (EyeLine(s)) {  // census-families-rest p10: the statue's four eyes, all of one event
            ++eyes;
            CHECK(OwnGuarded(s));
            CHECK(GuardFlags(s).empty());
            CHECK(s.asks == "GerudoTrainingGround_Room04_StoneGimmick");
            continue;
        }
        CHECK_FALSE(OwnGuarded(s));
        if (s.plug == "LightHit") {
            ++light;
            CHECK(s.guard.empty());
            CHECK(s.asks.empty());
            continue;
        }
        ++switches;
        if (!s.guard.empty()) ++guarded;
    }
    CHECK(guarded == 8);
    CHECK(switches == 15);
    CHECK(fire == 55);
    CHECK(light == 1);
    // One room graph reads both plugs of a held switch (Jabu-Jabu room 7: OnState sets the gate's flag, OffState lowers it).
    for (const SwitchPlug& s : SwitchPlugs()) {
        CHECK(s.clears == (s.asks == "InsideJabuJabuBellyRoom07StepSwitch" ? "OffState" : ""));
    }
    CHECK(eyes == 4);
    CHECK(GuardFlags(SwitchPlug{"S", "N", {0.0f, 0.0f, 0.0f}, "OnState", "", ""}).empty());
    const auto two = GuardFlags(SwitchPlug{"S", "N", {0.0f, 0.0f, 0.0f}, "OnState", "A+B", ""});
    REQUIRE(two.size() == 2);
    CHECK(two[0] == GuardFlag{"A", false});
    CHECK(two[1] == GuardFlag{"B", false});
    const auto marked = GuardFlags(SwitchPlug{"S", "N", {0.0f, 0.0f, 0.0f}, "OnState", "A+load:B", ""});
    REQUIRE(marked.size() == 2);
    CHECK(marked[0] == GuardFlag{"A", false});
    CHECK(marked[1] == GuardFlag{"B", true});
    // the one load guard in the table: the Deku Tree room D lifts (every UpdateOnce gate in the romfs checked by
    // objects-next-a-6: no other asker reads a flag once at load)
    std::size_t loads = 0;
    for (const SwitchPlug& s : SwitchPlugs()) {
        for (const GuardFlag& g : GuardFlags(s)) loads += g.at_load ? 1 : 0;
    }
    CHECK(loads == 1);
}

TEST_CASE("room objects: design-sync-holes-sweep-0152 phase 4: guillotines and fans are placed free, spike walls are the player's") {
    // The five Shadow Temple guillotines: no wired input, so their waits are lined up like the free lifts.
    const Placement* g = Nearest("ShadowTemple", "Obj_ShadowTemple_Guillotine_A_01", {94.4f, 65.4f, 72.7f});
    REQUIRE(g != nullptr);
    CHECK(g->why.empty());
    CHECK_FALSE(PlayerDriven(g->why));
    const Placement* fan = Nearest("ShadowTemple", "Obj_Fan_A_01", {104.7f, 53.3f, -0.7f});
    REQUIRE(fan != nullptr);
    CHECK(fan->why.empty());
    // The spike walls close in when the player walks into their area (isActive from an area of the player's layer).
    const Placement* wall = Nearest("ShadowTemple", "Obj_ShadowTemple_SpikeBoard_A_01", {-186.7f, 41.3f, -66.8f});
    REQUIRE(wall != nullptr);
    CHECK(wall->why.find("PlayerSensor") != std::string_view::npos);
    CHECK(PlayerDriven(wall->why));
    CHECK(PlayerDriven("PlayerSensor"));
    int guillotines = 0;
    for (const Placement& p : Placements()) {
        guillotines += p.name == "Obj_ShadowTemple_Guillotine_A_01" ? 1 : 0;
    }
    CHECK(guillotines == 5);
}

TEST_CASE("room objects: a leftover asker's room is carried by its shared flags and switch lines (audit-inert-askers-0153)") {
    // Each event's asker has no trigger wired and no output read: the game never asks it. What its room's graph reads
    // instead (docs/dungeon.md "Leftover askers") must stay shared, or the room is each game's own.
    struct Room {
        std::string_view event;
        std::string_view scene;
        std::vector<const char*> flags;
    };
    const std::vector<Room> rooms = {
        {"FocusGimmick_BlueTentacleGimmick", "InsideJabuJabuBelly",
         {"InsideJabuJabuBelly_Enemy_Tentacle_Blue_Defeat", "InsideJabuJabuBelly_DieCableTentacle_Blue_01",
          "InsideJabuJabuBelly_DieObstacleTentacle_Blue", "InsideJabuJabuBelly_DeleteObstacleTentacle_Blue"}},
        {"InsideJabuJabuBelly_FocusGimmick_Tentacle", "InsideJabuJabuBelly",
         {"Insidejabujabu_Room11_Cleared", "InsideJabuJabuBelly_Enemy_Tentacle_Blue_Defeat"}},
        {"StoneOfWater_ElevatedFloor", "InsideJabuJabuBelly",
         {"Get_StoneOfWater_BigOctoDefeat", "InsideJabuJabuBelly_gimic_Liftposition"}},
        {"ForestTemple_Room21_ShutterOpen", "ForestTemple", {"Gimmick_DefeatEnemy_Open_ForestTemple_05"}},
        {"WaterTempleRoom08HitSwitch", "WaterTemple", {"WaterTemple_Room08_Cleared"}},
        {"WaterTemple_EyeSwitch_Focus", "WaterTemple",
         {"WaterTemple_Room08_OpenShutterBySwitch", "WaterTemple_Room21_OpenShutterBySwitch"}},
        {"GerudoTrainingGround_02From03_SilverToken_Appear", "GerudoTrainingGround",
         {"GerudoTrainingGround_Room02_TokenCounterAppeared_02", "GerudoTrainingGround_Dungeon_Room02_SilverRupee"}},
        {"GerudoTrainingGround_09_AppaerTreasureBox", "GerudoTrainingGround",
         {"GerudoTrainingGround_Room09_TokenCounterAppeared", "GerudoTrainingGround_Dungeon_Room09_SilverRupee"}},
        {"GerudoTrainingGround_10_AppearTreasureBox", "GerudoTrainingGround",
         {"GerudoTrainingGround_Dungeon_Room10_DefeatEnemy", "GerudoTrainingGround_Room10_EyeSwitchTBox"}},
        {"IceCavern_Room06_SilverToken_Appear", "IceCavern", {"IceCavern_Room06_SilverRupeeGet", "IceCavern_Room06_Unlocked"}},
        {"InsideGanonCastle_SilverToken_Appear_Room03", "InsideGanonCastle", {"InsideGanonCastle_Dungeon_Room03_SilverRupee"}},
        {"InsideGanonCastle_SilverToken_Appear_Room10", "InsideGanonCastle", {"InsideGanonCastle_Dungeon_Room10_SilverRupee"}},
        {"InsideGanonCastle_SilverToken_Appear_Room14", "InsideGanonCastle", {"InsideGanonCastle_Dungeon_Room14_SilverRupee"}},
        {"InsideGanonCastle_SilverToken_Appear_Room16", "InsideGanonCastle", {"InsideGanonCastle_Dungeon_Room16_SilverRupee"}},
        {"ShadowTemple_Room12_SilverToken_Appear", "ShadowTemple",
         {"ShadowTemple_Level_Room_12_SilverToken_Appear", "ShadowTemple_RoomB3FB4FE_Cleared_01"}},
        {"SpiritTemple_Level_Room_05_SilverToken_Appear", "SpiritTemple",
         {"SpiritTemple_Room05_SilverTokenAppeared", "SpiritTemple_Room05_BoardNet_On"}},
    };
    std::set<std::string> shared;
    for (const auto& f : CoopDungeon::Flags()) {
        shared.insert(f.name);
    }
    for (const Room& r : rooms) {
        // Nothing to set on our asker, and its event's flags are not held.
        CHECK_MESSAGE(CoopEventResult::IsLive(r.event), std::string(r.event));
        CHECK_MESSAGE(CoopEventResult::AskerLines(r.event, r.scene).empty(), std::string(r.event));
        for (const char* f : r.flags) {
            CHECK_MESSAGE(shared.contains(f), f);
        }
    }
    // The Water Temple's shutters open from the switch itself (the two eyes' flags come only when a Link walks past the
    // shutters): its two eyes and room 8's crystal are switch lines.
    CHECK(SwitchPlugsOf("WaterTemple", "Obj_EyeSwitch_A_05", {-4.5f, 116.6f, -26.3f}).size() == 1);
    CHECK(SwitchPlugsOf("WaterTemple", "Obj_EyeSwitch_A_05", {-33.2f, 115.8f, -40.2f}).size() == 1);
    CHECK(SwitchPlugsOf("WaterTemple", "Obj_SwitchHit_A_02", {-38.6f, 94.0f, -15.8f}).size() == 1);
}
