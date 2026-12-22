"""Tests for room_objects.py (which moving room objects their own logic drives). Synthetic data only.

    python tools/puppet_pack/tests/test_room_objects.py
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import room_objects as ro  # noqa: E402


def node(**inputs):
    """A logic node whose bool inputs are name -> source node (-1: a constant)."""
    empty = {t: [] for t in ("int", "bool", "float", "string", "vec3", "udt")}
    n = {"type": "ActorLogicX", "imm": {}, "in": dict(empty), "out": dict(empty)}
    n["in"]["bool"] = [(name, src, 0) for name, src in inputs.items()]
    return n


class RoomObjectsTest(unittest.TestCase):
    def test_platform_names_as_coop_platforms(self):
        self.assertTrue(ro.is_driver("GroundControlActor_WaveLoop"))
        self.assertTrue(ro.is_driver("GrouondControlActor_DiffentSpeedMoveTo"))
        self.assertTrue(ro.is_driver("Obj_InsideTheDekuTree_ElevatorLift_A_01"))
        self.assertTrue(ro.is_driver("Obj_ForestTemple_Elevator_A_01"))
        self.assertFalse(ro.is_driver("Npc_ElevatorLift_A_01"))
        self.assertFalse(ro.is_driver("Obj_MovableBox_A_01"))
        # design-looping-movers-phase-0143 phase 2: the hookshot float floor gets its placement; the plain float
        # floors (they float on the water level) stay out of the table.
        self.assertTrue(ro.is_driver("Obj_WaterTemple_FloatFloor_HookShot_A_02"))
        self.assertFalse(ro.is_driver("Obj_WaterTemple_FloatFloor_A_01"))
        # design-census-families-rest-0152 phase 13: the sliding climb walls run on their looping animation.
        self.assertTrue(ro.is_driver("Obj_SpiritTemple_MoveClimbWall_B_02"))

    def test_paused_hazards_placed_but_no_clock_driver(self):
        # design-sync-holes-sweep-0152 phase 4: placed for CoopCounters, left out of CoopPlatforms::IsDriver.
        for name in ("Obj_ShadowTemple_Guillotine_A_01", "Obj_ShadowTemple_SpikeBoard_A_01", "Obj_Fan_A_01",
                     "Obj_ForestTemple_FallingCeiling_A_01", "Obj_ShadowTemple_FallingCeiling_A_01"):
            self.assertTrue(ro.is_placed(name), name)
            self.assertFalse(ro.is_driver(name), name)
        self.assertTrue(ro.is_placed("Obj_DodongoCave_MoveFloor_A_01"))
        self.assertFalse(ro.is_placed("Land_ShadowTemple_GuillotineStand_A_01"))
        self.assertFalse(ro.is_placed("Npc_Fan_A_01"))

    def test_player_sensed_input(self):
        area = node()
        area["type"], area["imm"] = "ActorLogicAreaActor", {"Layer": "Player"}
        observer = node()
        observer["type"] = OBSERVER = ro.OBSERVER
        observer["in"] = dict(observer["in"], udt=[("SensorHitInfoMulti", 0, 0)])
        wall = node(isActive=1, isStop=-1)
        self.assertTrue(ro.player_sensed([area, observer, wall], wall))
        other = node()
        other["type"], other["imm"] = "ActorLogicAreaActor", {"Layer": "Enemy"}
        self.assertFalse(ro.player_sensed([other, observer, wall], wall))
        self.assertFalse(ro.player_sensed([area, observer, node(Logic_Delete=1)], node(Logic_Delete=1)))
        self.assertEqual(OBSERVER, "HoldActorObserverBySensorHitInfo")

    def test_wired_inputs_leave_out_constants_and_resets(self):
        n = node(IsOn=4, Logic_Create=2, RespawnTrigger=3, ForceWarp=5, IisForceWarp=6, EnableClumbBlock=7, Move=-1)
        self.assertEqual(ro.wired_inputs(n), {"IsOn"})
        self.assertEqual(ro.wired_inputs(node(IsInPlayer=-100)), {"IsInPlayer"})  # the multi-input list
        self.assertEqual(ro.wired_inputs(node(Move=-1)), set())

    def test_delivery_kinds(self):
        place = (17.2, 112.3, -23.0)
        step = ("actor", "DodongoCavern", "Obj_StepSwitch_A_01", place, "OnState", "ActorLogicX")
        self.assertIn("SWITCH_STATE", ro.leaf_kind(step, frozenset()))
        eye = {("DodongoCavern", "Obj_StepSwitch_A_01", place, "OnState")}
        self.assertIn("CoopEyeSwitch", ro.leaf_kind(step, eye))
        asker = ("actor", "X", "EventRequestActor", place, "EventBool", "ActorLogicEventRequestActor")
        self.assertIn("asker", ro.leaf_kind(asker, frozenset()))
        self.assertIn("flag", ro.leaf_kind(("node", "HoldGameDataGetBoolSimple", {}), frozenset()))
        self.assertIn("contact", ro.leaf_kind(("node", "HoldActorObserverBySensorHitInfo", {}), frozenset()))
        self.assertIn("blackboard", ro.leaf_kind(("node", "HoldBlackboardGetBool", {}), frozenset()))

    def test_fire_plugs_are_the_torches_a_player_lights(self):
        for name in ("Obj_CandleStick_TimeExtinguish_A_01", "Obj_CandleStick_A_02", "Obj_CandleStick_GlassTruth_A_02",
                     "Obj_SwitchCandleStick_A_02"):
            self.assertTrue(ro.is_fire(name, "Burning"), name)
            self.assertFalse(ro.is_fire(name, "OnState"), name)
        self.assertTrue(ro.is_fire("Obj_ShadowTemple_SpikeBoard_A_01", "isBurning"))
        # Fire walls burn from their own wired input; the spider webs have their key path; Land_ torches are scenery.
        for name in ("Obj_GerudoTrainingGround_FireWall_A_01", "Obj_FireWallPlane_A_09",
                     "Obj_InsideTheDekuTree_SpiderWeb_A_01", "Land_HrlCastle_CandleStick_A_01"):
            self.assertFalse(ro.is_fire(name, "Burning"), name)

    def test_fire_lines_guard_and_twins(self):
        torch = "Obj_CandleStick_TimeExtinguish_A_01"
        fire = {
            ("DodongoCavern", torch, (36.2, 100.0, -59.7), "Burning"): {"readers": {torch}, "asks": {"Ev_B", "Ev_A"}},
            # one torch of a prefab, placed again 0.1 m apart: one line, its readers and events joined
            ("ZoraDomain", torch, (-14.3, 103.8, 17.8), "Burning"): {"readers": {"", "OperateAND"}, "asks": set()},
            ("ZoraDomain", torch, (-14.3, 103.8, 17.9), "Burning"): {"readers": {torch}, "asks": set()},
            ("ZoraDomain", torch, (26.7, 100.3, -3.2), "Burning"): {"readers": {torch}, "asks": set()},
        }
        got = ro.fire_lines(fire)
        self.assertEqual(len(got), 3)
        self.assertIn('{36.2f, 100.0f, -59.7f}, "Burning", "own", "Ev_A+Ev_B"},', got[0])
        self.assertIn('{-14.3f, 103.8f, 17.8f}, "Burning", "", ""},', got[1])
        self.assertTrue(got[1].endswith(f"// {torch}+OperateAND"))
        self.assertEqual(len(fire), 4)  # the walk's dict is not changed
        self.assertEqual(fire[("ZoraDomain", torch, (-14.3, 103.8, 17.8), "Burning")]["readers"], {"", "OperateAND"})

    def test_light_plugs(self):
        self.assertTrue(ro.is_light("Obj_SolarSwitch_A_02", "isLightMax"))
        self.assertTrue(ro.is_light("Obj_SpiritTemple_GoddessStatueFace_A_01", "isLightMax"))
        self.assertTrue(ro.is_light("Obj_SpiritTemple_Mirror_A_01", "LightHit"))
        self.assertFalse(ro.is_light("Obj_SolarSwitch_A_02", "LightHit"))
        self.assertFalse(ro.is_light("Obj_SpiritTemple_CapstanMirror_A_01", "LightHit"))

    def test_light_lines_hold_only_what_asks_no_event(self):
        sun, face, mirror = "Obj_SolarSwitch_A_02", "Obj_SpiritTemple_GoddessStatueFace_A_01", "Obj_SpiritTemple_Mirror_A_01"
        known = ("SpiritTemple", sun, (1.0, 2.0, 3.0), "isLightMax")
        light = {
            ("SpiritTemple", mirror, (-0.0, 159.3, -54.7), "LightHit"): {"readers": {"Ray"}, "asks": set(), "stops": set()},
            ("SpiritTemple", face, (0.0, 139.5, -65.1), "isLightMax"): {"readers": {"Dm"}, "asks": {"Ev"}, "stops": {"Flag"}},
            ("SpiritTemple", sun, (4.0, 5.0, 6.0), "isLightMax"): {"readers": set(), "asks": {"Ev2"}, "stops": {"Own"}},
            known: {"readers": {"Door"}, "asks": set(), "stops": set()},
        }
        held, not_held = ro.light_lines(light, {known}, {"Flag"})
        self.assertEqual(held, ['    {"SpiritTemple", "Obj_SpiritTemple_Mirror_A_01", {-0.0f, 159.3f, -54.7f}, "LightHit", "", ""},  // Ray'])
        self.assertEqual(len(not_held), 2)
        self.assertIn("asks Ev2; OPEN: no shared flag", not_held[0])
        self.assertIn("asks Ev; result and asker's end <- Flag", not_held[1])
        # an event asked through a flag the plug sets counts too
        via = {("SpiritTemple", mirror, (0.0, 1.0, 2.0), "LightHit"):
               {"readers": {"TriggerGameDataSetBoolTrue[Lit]"}, "asks": set(), "stops": set()}}
        self.assertEqual(len(ro.light_lines(via)[0]), 1)
        self.assertEqual(ro.light_lines(via, by_flag={("SpiritTemple", "Lit"): {"Ev3"}})[0], [])

    def test_statue_eyes_are_four_guarded_lines(self):
        statue, at = "Obj_Gerudo_StoneStatue_B_01", (-2.3, 92.0, -82.4)
        eyes = ("IsOn_Xm", "IsOn_Xp", "IsOn_Zm", "IsOn_Zp")
        for plug in eyes:
            self.assertTrue(ro.is_eye(statue, plug), plug)
        self.assertFalse(ro.is_eye(statue, "isDownEnd"))
        self.assertFalse(ro.is_eye("Obj_Well_StoneStatue_A_01", "IsOn_Xm"))
        got = ro.fire_lines({("GerudoTrainingGround", statue, at, p): {"readers": {"OperateAND"}, "asks": {"Ev"}} for p in eyes})
        self.assertEqual(len(got), 4)  # one place, four plugs: no twins
        for line, plug in zip(got, eyes):
            self.assertIn(f'"{plug}", "own", "Ev"}},', line)

    def test_a_torch_whose_flag_asks_an_event_is_guarded_too(self):
        torch = "Obj_CandleStick_TimeExtinguish_A_01"
        askers = {("Chest", "ZoraDomain", (0, 0, 0)): {"trigger": [("flag", "Lit", 0, "Bool", False, 0, (), ())]},
                  ("Other", "ZoraDomain", (1, 0, 0)): {"trigger": [("flag", "Lit", 0, "Bool", True, 0, (), ())]}}
        by_flag = ro.flag_asks(askers)
        self.assertEqual(by_flag, {("ZoraDomain", "Lit"): {"Chest"}})  # read negated: only lowers the trigger
        fire = {("ZoraDomain", torch, (1.0, 2.0, 3.0), "Burning"): {"readers": {"TriggerGameDataSetBoolTrue[Lit]"}, "asks": set()}}
        self.assertIn('"Burning", "own", "Chest"},', ro.fire_lines(fire, by_flag)[0])
        self.assertIn('"Burning", "", ""},', ro.fire_lines(fire)[0])
        self.assertEqual(fire[("ZoraDomain", torch, (1.0, 2.0, 3.0), "Burning")]["asks"], set())

    def test_riders_by_logic_not_by_name(self):
        n = node()
        n["out"]["bool"] = ["Dead", "Moving", "RideOnPlayer"]
        self.assertFalse(ro.is_driver("Obj_FireTemple_RiseFloor_A_02"))  # no platform name part
        self.assertTrue(ro.is_rider(n, "Obj_FireTemple_RiseFloor_A_02"))
        self.assertTrue(ro.is_rider(n, "Obj_ForestTemple_Elevator_A_01"))
        self.assertFalse(ro.is_rider(n, "Npc_Something"))
        self.assertFalse(ro.is_rider(node(), "Obj_InsideTheDekuTree_ElevatorLift_A_01"))  # OnPlayer only

    def test_placement_groups(self):
        def actor(name, x, guid=None):
            a = {"Gyaml": name, "Hash": 1, "Translate": [x, 2.0, 3.0]}
            if guid is not None:
                a["Phive"] = {"Placement": {"GroupGUID": guid, "ID": 9}}
            return a
        actors = [actor("GroundControlActor_ResidentMoveTo", 1.0, 70), actor("Obj_WaterPlaneDynamic_A_01", 5.0, 70),
                  actor("FldObj_AirWall_DedicatedEnemy", 6.0, 70), actor("FldObj_AirWall_DedicatedEnemy", 7.0, 70),
                  actor("GroundControlActor_WaveLoop", 8.0, 71), actor("Obj_Deku_MoveFloor_A_01", 9.0, 71),
                  actor("Obj_Pot_A_01", 10.0)]
        table = [{"PlgGuid": 70, "GameDataPath": "Work/GameData/Entity/Flag_A.gmdentity.json?Flag_A",
                  "GameDataType": "Bool"}]
        got = ro.groups_of(actors, table)
        self.assertEqual(len(got), 1)  # the wave's group has no flag: its own driver moves it
        flag, kind, place, names = got[0]
        self.assertEqual((flag, kind), ("Flag_A", "Bool"))
        self.assertEqual(place, (1.0, 2.0, 3.0))  # the controller's
        self.assertEqual(names, ("FldObj_AirWall_DedicatedEnemy", "FldObj_AirWall_DedicatedEnemy",
                                 "Obj_WaterPlaneDynamic_A_01"))
        self.assertEqual(ro.groups_of(actors, []), [])

    def test_shared_names_reads_the_flag_list_only(self):
        import tempfile
        text = ('constexpr std::array kFlags = std::to_array<Flag>({\n'
                '    {0x00000001, false, "A_Flag"},\n    {0x00000002, true, "An_Int"},\n});\n'
                'constexpr std::array kKeys = std::to_array<Key>({\n    {0x00000003, false, "Not_A_Flag"},\n});\n')
        with tempfile.NamedTemporaryFile("w", suffix=".cpp", delete=False, encoding="utf-8") as f:
            f.write(text)
        try:
            self.assertEqual(ro.shared_names(f.name), {"A_Flag", "An_Int"})
        finally:
            os.unlink(f.name)

    def test_eye_switch_lines_parse(self):
        import tempfile
        line = ('    {"Ev", "DodongoCavern", "Obj_StepSwitch_A_01", {17.2f, 112.3f, -23.0f}, "FirstOn", '
                '{19.0f, 118.0f, -23.0f}},\n')
        with tempfile.NamedTemporaryFile("w", suffix=".cpp", delete=False, encoding="utf-8") as f:
            f.write(line)
        try:
            self.assertEqual(ro.eye_switch_lines(f.name),
                             {("DodongoCavern", "Obj_StepSwitch_A_01", (17.2, 112.3, -23.0), "FirstOn")})
        finally:
            os.unlink(f.name)

    def test_eye_switch_lines_only_the_driven_ones(self):
        # g3-objects: a step/hit/sun switch's OnState is not driven by CoopEyeSwitch (its AI rewrites it), so it is no
        # longer left out of the switch plugs as covered; an eye's OnState, a FirstOn plug and a kInputs line are.
        import tempfile
        text = ('constexpr Switch kSwitches[] = {\n'
                '    {"E1", "S", "Obj_EyeSwitch_A_02", {1.0f, 0.0f, 0.0f}, "OnState", {0.0f, 0.0f, 0.0f}},\n'
                '    {"E2", "S", "Obj_StepSwitch_A_01", {2.0f, 0.0f, 0.0f}, "FirstOn", {0.0f, 0.0f, 0.0f}},\n'
                '    {"E3", "S", "Obj_StepSwitch_A_03", {3.0f, 0.0f, 0.0f}, "OnState", {0.0f, 0.0f, 0.0f}},\n'
                '    {"E4", "S", "Obj_StepSwitch_A_04", {4.0f, 0.0f, 0.0f}, "OnState", {0.0f, 0.0f, 0.0f}},\n'
                '};\n'
                'constexpr Input kInputs[] = {\n'
                '    {"E4", "S", "Obj_StepSwitch_A_04", {4.0f, 0.0f, 0.0f}, "FirstOn"},\n'
                '};\n')
        with tempfile.NamedTemporaryFile("w", suffix=".cpp", delete=False, encoding="utf-8") as f:
            f.write(text)
        try:
            driven = ro.eye_switch_lines(f.name)
            self.assertEqual({line[1] for line in driven},
                             {"Obj_EyeSwitch_A_02", "Obj_StepSwitch_A_01", "Obj_StepSwitch_A_04"})
            every = ro.eye_switch_lines(f.name, driven_only=False)
            self.assertEqual(every - driven, {("S", "Obj_StepSwitch_A_03", (3.0, 0.0, 0.0), "OnState")})
            # an empty generated input table (std::array<Input, 0> kInputs{}) drives nothing extra
            with open(f.name, "w", encoding="utf-8") as g:
                g.write(text[: text.index("constexpr Input")] + "constexpr std::array<Input, 0> kInputs{};\n")
            self.assertEqual({line[1] for line in ro.eye_switch_lines(f.name)},
                             {"Obj_EyeSwitch_A_02", "Obj_StepSwitch_A_01"})
        finally:
            os.unlink(f.name)

    def test_asking_lines_take_every_romfs_asker(self):
        # review-a38-3: an asker with no live place (absent from coop_eye_switch.cpp, Dodongo 17 / Forest 11) still
        # makes its plug an asking one; only the lines CoopEyeSwitch drives are left out
        dodongo = ("FocusOnGimmick_Basic", "DodongoCavern", "Obj_EyeSwitch_A_05", (65.7, 121.8, -23.0), "OnState",
                   (70.4, 127.8, -23.0))
        driven = ("E", "S", "Obj_EyeSwitch_A_01", (1.0, 2.0, 3.0), "OnState", (0.0, 0.0, 0.0))
        wiring = {dodongo: {}, driven: {}}
        self.assertEqual(ro.asking_lines(wiring, {driven[1:5]}),
                         {("DodongoCavern", "Obj_EyeSwitch_A_05", (65.7, 121.8, -23.0), "OnState")})
        self.assertEqual(len(ro.asking_lines(wiring)), 2)

    def test_asking_plug_held_only_when_every_asker_has_a_guard(self):
        # g3-objects: wiring lines are (event, scene, switch, place, plug, asker place)
        key = ("S", "Obj_StepSwitch_A_02", (1.0, 0.0, 0.0), "OnState")

        def line(event, asker):
            return (event, *key, asker)

        def w(guards, on=(), sets=()):
            return {"guards": list(guards), "on": list(on), "results": [("flag", f, "set") for f in sets]}

        shared = {"Done", "Unlocked"}
        # one asker, stopped by a shared flag: held behind it
        self.assertEqual(ro.asking_plug(key, {line("E", (0, 0, 0)): w(["Done"])}, shared), (["Done"], ["E"], []))
        # an asker with only its own (unshared) guard: held behind that (Dodongo 17's NaviHelp_17_0x)
        self.assertEqual(ro.asking_plug(key, {line("E", (0, 0, 0)): w(["Own"])}, shared)[0], ["Own"])
        # a shared guard wins over the asker's own ones (each alone stops it; the shared one arrives from the presser)
        self.assertEqual(ro.asking_plug(key, {line("E", (0, 0, 0)): w(["Own", "Done"])}, shared)[0], ["Done"])
        # two askers (Spirit room 19): one has no guard -> never held, however the other is guarded
        two = {line("E", (0, 0, 0)): w(["Done"]), line("E", (5, 0, 0)): w([])}
        self.assertIsNone(ro.asking_plug(key, two, shared)[0])
        # not held: the native path is the switch's own ON input reading a shared flag the event sets
        hammer = {line("H", (0, 0, 0)): w([], on=[("ForceControl", [("flag", "Unlocked", False)]),
                                                   ("BootUp", [("flag", "Unlocked", False)])], sets=["Unlocked"])}
        self.assertEqual(ro.asking_plug(key, hammer, shared),
                         (None, ["H"], [("BootUp", "Unlocked"), ("ForceControl", "Unlocked")]))
        # a flag the event does not set, or a negated read, is no native path (OPEN)
        other = {line("H", (0, 0, 0)): w([], on=[("ForceControl", [("flag", "Unlocked", True)])], sets=["Unlocked"])}
        self.assertEqual(ro.asking_plug(key, other, shared)[2], [])
        # objects-next-a-6: a load guard keeps its mark; it counts as shared by its flag's name (Deku Tree room D)
        self.assertEqual(ro.asking_plug(key, {line("E", (0, 0, 0)): w(["Own", "load:Done"])}, shared)[0],
                         ["load:Done"])
        self.assertEqual(ro.asking_plug(key, {line("E", (0, 0, 0)): w(["load:Own"])}, shared)[0], ["load:Own"])
        # no line at all for the plug: nothing to hold
        self.assertEqual(ro.asking_plug(key, {}, shared), (None, [], []))


if __name__ == "__main__":
    unittest.main()
