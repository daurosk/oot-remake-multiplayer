import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import kit_setup as ks  # noqa: E402
import playtest_client as pc  # noqa: E402


class Fake:
    def state(self):
        return {"max_life": 40}

    def __init__(self, fail_on=None):
        self.log, self.fail_on = [], fail_on

    def _do(self, *call):
        if self.fail_on == call[0]:
            raise RuntimeError("refused")
        self.log.append(call)
        return {"ok": True}

    def give(self, item):
        return self._do("give", item)

    def flag(self, name, value=1):
        return self._do("flag", name, value)

    def warp(self, scene, entrance=None, timeout=60):
        return self._do("warp", scene, entrance)

    def act(self, line):
        return self._do("act", line)

    def step(self, frames=1):
        return self._do("step", frames)


class Placed(Fake):
    """A game that says where Link is; he falls after the first `falls` places."""
    def __init__(self, scene="ForestTemple", falls=0):
        super().__init__()
        self.scene, self.falls, self.places, self.pos = scene, falls, 0, [0, 0, 0]

    def state(self):
        return {"max_life": 40, "scene": self.scene, "pos": self.pos}

    def act(self, line):
        self.places += 1
        self.pos = [float(v) for v in line.split()[1:]]
        return super().act(line)

    def step(self, frames=1):
        if self.places <= self.falls:
            self.pos = [self.pos[0], self.pos[1] - 80, self.pos[2]]
        return super().step(frames)


class PlaceHolds(unittest.TestCase):
    SPEC = {"warp": {"scene": "ForestTemple"}, "place": {"x": 1, "y": 59, "z": 3}}

    def test_he_is_placed_again_until_the_floor_is_there(self):
        g = Placed(falls=2)
        self.assertNotIn("warning", ks.apply(g, self.SPEC, strict=True)[-1]["reply"])
        self.assertEqual((g.places, g.pos), (3, [1, 59, 3]))

    def test_an_endless_fall_is_an_error_in_a_preset_and_a_warning_in_a_setup(self):
        with self.assertRaisesRegex(RuntimeError, "does not stay.*no floor there"):
            ks.apply(Placed(falls=99), self.SPEC, strict=True)
        self.assertIn("no floor there", ks.apply(Placed(falls=99), self.SPEC)[-1]["reply"]["warning"])

    def test_the_wrong_scene_is_said_and_nobody_is_placed(self):
        g = Placed(scene="ShadowTemple")
        with self.assertRaisesRegex(RuntimeError, "Link is in ShadowTemple, not in ForestTemple"):
            ks.apply(g, self.SPEC)
        self.assertEqual(g.places, 0)

    def test_which_presets_start_their_boss(self):
        self.assertEqual(ks.preset_boss("before-ganondorf"), ("Enemy_DungeonBoss_Ganondorf", False))
        self.assertEqual(ks.preset_boss("before-ganon"), ("Enemy_DungeonBoss_Ganon", False))
        self.assertEqual(ks.preset_boss("deku-before-gohma"), (None, True))
        self.assertEqual(ks.preset_boss("deku-start"), (None, False))
        self.assertEqual(ks.preset_boss("no-such"), (None, False))


class Plan(unittest.TestCase):
    def test_life_is_quarter_hearts_and_the_warp_comes_last(self):
        calls = ks.plan({"warp": {"scene": "GohmaStage", "entrance": "GohmaStage"}, "hearts": 5, "max_hearts": 5})
        self.assertEqual(calls, [("flag", "PlayerStatus.MaxLife", 20), ("flag", "PlayerStatus.Life", 20),
                                 ("warp", "GohmaStage", "GohmaStage")])

    def test_place_comes_after_the_warp_and_is_checked(self):
        calls = ks.plan({"place": {"x": -12, "y": 48.5, "z": 66.5}, "warp": {"scene": "InsideTheDekuTree", "entrance": "Entrance"},
                         "hearts": 3})
        self.assertEqual(calls[-2:], [("warp", "InsideTheDekuTree", "Entrance"), ("place", -12.0, 48.5, 66.5)])
        for bad in ({"x": 1, "y": 2}, {"x": 1, "y": 2, "z": "3"}, {"x": 1, "y": 2, "z": float("nan")},
                    {"x": True, "y": 2, "z": 3}, {"x": 1, "y": 2, "z": 3, "w": 4}, [1, 2, 3], {"x": 1e9, "y": 0, "z": 0}):
            with self.assertRaises(ValueError, msg=bad):
                ks.plan({"place": bad})

    def test_items_first_then_magic_rupees_keys(self):
        calls = ks.plan({"magic": 2, "rupees": 99, "items": ["bow"], "small_keys": {"ForestTemple": 3},
                         "boss_keys": ["JabuJabu"]})
        self.assertEqual(calls, [("give", "bow"), ("give", "Item_FairyBless_MP"), ("give", "Item_FairyBless_MPDouble"),
                                 ("flag", "PlayerStatus.MPMax", 480), ("flag", "PlayerStatus.MP", 480),
                                 ("flag", "PlayerStatus.CurrentRupee", 99),
                                 ("flag", "DungeonInfo.ForestTemple.SmallKeyNum", 3),
                                 ("flag", "DungeonInfo.InsideJabuJabuBelly.IsGetBossKey", 1)])

    def test_no_magic_clears_the_meter(self):
        calls = ks.plan({"magic": 0})
        self.assertIn(("flag", "IsGet.Item_FairyBless_MP", 0), calls)
        self.assertIn(("flag", "PouchData.Item_FairyBless_MPDouble.StockNum", 0), calls)
        self.assertEqual(calls[-2:], [("flag", "PlayerStatus.MPMax", 0), ("flag", "PlayerStatus.MP", 0)])

    def test_single_magic_takes_double_away(self):
        calls = ks.plan({"magic": 1})
        self.assertEqual(calls[0], ("give", "Item_FairyBless_MP"))
        self.assertIn(("flag", "IsGet.Item_FairyBless_MPDouble", 0), calls)
        self.assertEqual(calls[-2:], [("flag", "PlayerStatus.MPMax", 240), ("flag", "PlayerStatus.MP", 240)])

    def test_hearts_above_the_maximum_are_refused(self):
        with self.assertRaises(ValueError):
            ks.plan({"hearts": 5, "max_hearts": 3})
        c = Fake()
        c.state = lambda: {"max_life": 12}
        with self.assertRaises(ValueError):
            ks.apply(c, {"hearts": 5})
        self.assertEqual(c.log, [])
        ks.apply(c, {"hearts": 3})

    def test_a_warp_without_an_entrance(self):
        self.assertEqual(ks.plan({"warp": {"scene": "KokiriForest_Child"}}), [("warp", "KokiriForest_Child", None)])

    def test_bad_specs_are_refused(self):
        for bad in ({"hart": 3}, {"hearts": 0}, {"hearts": True}, {"hearts": 21}, {"magic": 3}, {"rupees": -1},
                    {"small_keys": {"Nowhere": 1}}, {"small_keys": {"ForestTemple": 10}}, {"boss_keys": "ForestTemple"},
                    {"items": ["a b"]}, {"flags": {"x y": 1}}, {"flags": {"X": 1.5}}, {"warp": {"scene": "A", "x": 1}},
                    {"warp": {}}, [], {"max_hearts": 2}):
            with self.assertRaises(ValueError, msg=repr(bad)):
                ks.plan(bad)

    def test_flags_pass_through_in_order(self):
        calls = ks.plan({"flags": {"Gohma_DefeatBoss": 0, "IsGet.Item_Stone_Forest": True}})
        self.assertEqual(calls, [("flag", "Gohma_DefeatBoss", 0), ("flag", "IsGet.Item_Stone_Forest", True)])


class Apply(unittest.TestCase):
    def test_place_is_sent_as_one_place_line_after_the_warp(self):
        c = Fake()
        ks.apply(c, {"warp": {"scene": "InsideTheDekuTree", "entrance": "Entrance"}, "place": {"x": -12, "y": 48.5, "z": 66.5}})
        self.assertEqual(c.log, [("warp", "InsideTheDekuTree", "Entrance"), ("act", "place -12.0 48.5 66.5")])

    def test_runs_every_call_in_order(self):
        c = Fake()
        done = ks.apply(c, {"hearts": 3, "items": ["bombs"], "warp": {"scene": "S"}})
        self.assertEqual(c.log, [("give", "bombs"), ("flag", "PlayerStatus.Life", 12), ("warp", "S", None)])
        self.assertEqual(len(done), 3)

    def test_wear_is_sent_as_a_wear_line(self):
        c = Fake()
        ks.apply(c, {"items": ["Weapon_Sword_Kokiri"], "warp": {"scene": "S"}})
        self.assertEqual(c.log, [("give", "Weapon_Sword_Kokiri"), ("warp", "S", None),
                                 ("act", "wear weapon Weapon_Sword_Kokiri"), ("act", "dress all")])

    def test_a_warp_with_an_event_on_writes_nothing_and_says_why(self):
        # NEXT86: a talk left at its choices keeps `event` true and the next preset's warp failed after 60 s
        c = Fake()
        c.state = lambda: {"max_life": 40, "event": True, "screen": {"name": "talk"}}
        with self.assertRaises(ValueError) as e:
            ks.apply(c, {"hearts": 3, "warp": {"scene": "S"}})
        self.assertIn("a talk is open", str(e.exception))
        self.assertEqual(c.log, [])
        c.state = lambda: {"max_life": 40, "event": True, "screen": {"name": "game"}}   # a cutscene: the event route
        ks.apply(c, {"warp": {"scene": "S"}})
        self.assertEqual(c.log, [("warp", "S", None)])
        c.log.clear()
        c.state = lambda: {"max_life": 40, "event": True}
        ks.apply(c, {"hearts": 3})   # no warp: an event does not matter

    def test_a_refusal_says_which_step_and_what_was_done(self):
        c = Fake(fail_on="flag")
        with self.assertRaises(RuntimeError) as e:
            ks.apply(c, {"items": ["bombs"], "hearts": 3})
        self.assertIn("step 2 of 2", str(e.exception))
        self.assertIn("PlayerStatus.Life", str(e.exception))

    def test_a_bad_spec_runs_nothing(self):
        c = Fake()
        with self.assertRaises(ValueError):
            ks.apply(c, {"items": ["bombs"], "hearts": 0})
        self.assertEqual(c.log, [])


REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))


def _source_text():
    out = []
    for sub in ("coop/host/src", "lichii/hook", "tools/autotest/scenarios", "docs"):
        for dp, _, fs in os.walk(os.path.join(REPO, sub)):
            for f in fs:
                if f.endswith((".cpp", ".h", ".hpp", ".inc", ".txt", ".md")):
                    with open(os.path.join(dp, f), encoding="utf-8", errors="replace") as fh:
                        out.append(fh.read())
    return chr(10).join(out)


class Presets(unittest.TestCase):
    def test_the_shipped_presets_are_there(self):
        names = set(ks.presets())
        self.assertTrue({"deku-start", "deku-before-gohma", "before-dodongo", "before-barinade", "before-phantom-ganon",
                         "before-volvagia", "before-morpha", "before-bongo-bongo", "before-twinrova",
                         "before-ganondorf", "before-ganon"} <= names, names)

    def test_every_preset_plans_and_every_name_is_one_the_repository_already_uses(self):
        text = _source_text()
        starts = open(os.path.join(REPO, "lichii/hook/coop_start_points.inc"), encoding="utf-8").read()
        for name in ks.presets():
            calls = ks.plan(ks.load_preset(name))
            kinds = [c[0] for c in calls]
            self.assertEqual(kinds.count("warp"), 1, name)
            self.assertTrue(all(k in ("wear", "dress", "place", "settime") for k in kinds[kinds.index("warp") + 1:]), name)   # a wear, a place
            scene, start = calls[kinds.index("warp")][1], calls[kinds.index("warp")][2]
            self.assertIn('{"%s", "%s"' % (scene, start), starts, name)
            for c in calls:
                if c[0] == "give":
                    self.assertIn(c[1].split(".")[1] if c[1].startswith("PouchData.") else c[1] if "_" in c[1] else "",
                                  text, (name, c))
                elif c[0] == "flag" and c[1].startswith("IsChainLockDoorOpen."):   # a door hash of kLockDoorFlags
                    self.assertIn(c[1].split(".", 1)[1] + "ull", text, (name, c))
                elif c[0] == "flag" and not c[1].startswith(("PlayerStatus.", "DungeonInfo.")):
                    self.assertIn(c[1], text, (name, c))

    def test_every_preset_wears_the_sword_and_shield_it_gives_after_the_warp(self):
        # NEXT86: no sword was equipped after a preset, so `fight` slashes did nothing
        for name in ks.presets():
            spec = ks.load_preset(name)
            calls = ks.plan(spec)
            wears = {c[1]: c[2] for c in calls if c[0] == "wear"}
            items = spec["items"]
            self.assertEqual(wears["weapon"], next(i for i in items if i.startswith("Weapon_Sword_")), name)
            self.assertEqual(wears["shield"], next(i for i in items if i.startswith("Weapon_Shield_")), name)
            kinds = [c[0] for c in calls]
            self.assertGreater(kinds.index("wear"), kinds.index("warp"), name)

    def test_the_gohma_preset_walks_in_through_the_door_not_the_rush_room(self):
        # A free-play warp into the boss rush's GohmaStage left both games black, with no control and no camera
        # (kit-fight's lane run). The preset goes into the Deku Tree, clears the boss room's and the intro's flags so
        # the door's own trigger runs, and puts Link in the corridor before the door (as gohma-door).
        calls = ks.plan(ks.load_preset("deku-before-gohma"))
        self.assertIn(("warp", "InsideTheDekuTree", "Entrance"), calls)
        self.assertNotIn("GohmaStage", [c[1] for c in calls if c[0] == "warp"])
        self.assertEqual(calls[-1], ("place", -12.0, 48.5, 66.5))
        flags = {c[1]: c[2] for c in calls if c[0] == "flag"}
        for name in ("HavePlayedEvent.InsideTheDekuTree_BossArea_ShutIn", "HavePlayedEvent.Dm_Deku_BossIn",
                     "HavePlayedEvent.Dm_Deku_BossOut", "HavePlayedEvent.InsideTheDekuTree_BossArea_Warp",
                     "InsideTheDekuTree_BossArea_ShutIn", "InsideTheDekuTree_BossArea_ChangeENVForBoss",
                     "Gohma_IsLightingForBattle", "Gohma_DefeatBoss", "HavePlayedEvent.InsideTheDekuTree_BossDie"):
            self.assertEqual(flags.get(name), 0, name)
        self.assertEqual(flags.get("0x7d776b61"), "MeetBoss")   # fix-boss-gohma-intro-0151, A256: before her room's steps

    def test_time_is_the_last_call_and_the_field_night_presets_open_on_the_grass(self):
        # field-night: the time is set after the warp and the place; the field presets name the open-grass start
        calls = ks.plan({"time": "night", "place": {"x": 1, "y": 2, "z": 3},
                         "warp": {"scene": "HyruleField_Child", "entrance": "HyruleField_FrontOfKakarikoVillage"}})
        self.assertEqual([c[0] for c in calls], ["warp", "place", "settime"])
        self.assertEqual(calls[-1], ("settime", 0))
        for value, seconds in (("20:00", 72000), ("0:00", 0), ("23:59:59", 86399), (72000, 72000), ("72000", 72000),
                               ("Dusk", 64800), ("noon", 43200), ("dawn", 21600), ("midnight", 0), (0, 0)):
            self.assertEqual(ks.time_of_day(value), seconds, value)
        for bad in ("", "24:00", "12:60", "12:00:60", "1:2:3:4", "86400", "-5", "12:", ":30", "7pm", 86400, -1, True,
                    None, 1.5, "1e3"):
            with self.assertRaises(ValueError, msg=repr(bad)):
                ks.time_of_day(bad)
        fake = Fake()
        ks.apply(fake, {"time": "20:00"})
        self.assertEqual(fake.log, [("act", "settime 72000")])
        for name, scene in (("field-night-child", "HyruleField_Child"), ("field-night-adult", "HyruleField_Adult")):
            spec = ks.load_preset(name)
            calls = ks.plan(spec)
            self.assertIn(("warp", scene, "HyruleField_FrontOfKakarikoVillage"), calls, name)
            self.assertEqual(calls[-1][0], "settime", name)
            self.assertEqual(calls[-1][1] // 3600 % 24 in range(0, 6) or calls[-1][1] >= 18 * 3600, True, name)
        self.assertEqual(("flag", "Sequence_IsChildhood", 1) in ks.plan(ks.load_preset("field-night-child")), True)

    def test_age_sets_the_childhood_flag_just_before_the_warp_and_apply_lets_frames_run(self):
        # A warp loads Link at the age of Sequence_IsChildhood; the lane recipe is setflag, wait, then warp.
        for age, value in (("adult", 0), ("child", 1)):
            calls = ks.plan({"age": age, "hearts": 3, "max_hearts": 3, "warp": {"scene": "ForestTemple", "entrance": "ForestTemple"},
                             "place": {"x": 1, "y": 2, "z": 3}})
            kinds = [c[0] for c in calls]
            self.assertEqual(calls[kinds.index("warp") - 1], ("flag", "Sequence_IsChildhood", value))
        for bad in ("teen", 1, None, True):
            with self.assertRaises(ValueError):
                ks.plan({"age": bad, "warp": {"scene": "ForestTemple"}})
        fake = Fake()
        ks.apply(fake, {"age": "adult", "warp": {"scene": "ForestTemple", "entrance": "ForestTemple"}})
        self.assertEqual(fake.log, [("flag", "Sequence_IsChildhood", 0), ("step", 30), ("warp", "ForestTemple", "ForestTemple")])

    def test_the_adult_boss_presets_set_the_age_and_go_through_their_dungeon(self):
        # name: (scene, start, the intro played flag, the place: before the boss door for an event-appear boss (BossDoorPlace
        # below); Ganondorf: the area that makes him; Ganon: the arrival point)
        want = {
            "before-phantom-ganon": ("ForestTemple", "ForestTemple", "HavePlayedEvent.Dm_ForestTemple_BossIn", (0.0, 59.5, -39.4)),
            "before-volvagia": ("FireTemple", "FireTemple", "HavePlayedEvent.Dm_FireTemple_BossIn", (-37.5, 105.0, 0.0)),
            "before-morpha": ("WaterTemple", "WaterTemple_FromLakeHylia", "HavePlayedEvent.Dm_WaterTemple_BossIn", (-4.5, 131.4, -69.7)),
            "before-bongo-bongo": ("ShadowTemple", "Entrance", "HavePlayedEvent.Dm_ShadowTemple_BossIn", (-138.5, 42.0, 17.6)),
            "before-twinrova": ("SpiritTemple", "SpiritTemple_Entrance", "HavePlayedEvent.Dm_SpiritTemple_BossIn", (0.0, 135.0, -117.8)),
            "before-ganondorf": ("InsideGanonCastle", "Entrance", "HavePlayedEvent.Dm_InsideGanonCastle_BossIn", (0.02, 171.05, -9.23)),
            "before-ganon": ("FinalBattleField", "FinalBattleField_Entrance", "HavePlayedEvent.Dm_FinalBattle_BossIn", (11.79, 100.05, -1.07)),
        }
        for name, (scene, start, intro, xyz) in want.items():
            calls = ks.plan(ks.load_preset(name))
            kinds = [c[0] for c in calls]
            w = kinds.index("warp")
            self.assertEqual(calls[w], ("warp", scene, start), name)
            self.assertEqual(calls[w - 1], ("flag", "Sequence_IsChildhood", 0), name)   # adult, just before the warp
            self.assertEqual(calls[-1], ("place",) + xyz, name)
            flags = {c[1]: c[2] for c in calls if c[0] == "flag"}
            self.assertEqual(flags.get(intro), 0, name)
            self.assertNotIn("Stage", scene, name)

    def test_the_boss_presets_put_each_quest_before_the_appearance_not_at_it(self):
        # fix-party-wait-boss-room-0151 (owner 12-20, rc-0151-2): before-phantom-ganon put SageOfForest at Step08, the
        # step ForestTemple_SageOfForest_PhantomGanonAppearance moves it TO; at Step08 the room's asker never asks and
        # Phantom Ganon never came (set to Step07 by hand in both games: his intro at once). Each event-appear boss's
        # appearance (romfs RSDB EventSetting, its flow's EventExecuteProgressChallengeStep) and its quest's steps (RSDB
        # Challenge) give the step a preset must hold: the last one before it at which the game saves (A256). Its Bools the appearance sets: before values.
        # preset: (quest enum, the appearance's step, the step before it, {Bool: before value})
        want = {
            "deku-before-gohma": ("0x7d776b61", "DefeatBoss", "MeetBoss", {"Gohma_IsLightingForBattle": 0}),
            "before-dodongo": ("0x1002b466", "BossBattle", "DungeonStart", {"Enemy_DungeonBoss_Dodongo_BossAppear": 0}),
            "before-barinade": ("0x5bca02a6", "Step13_01", "Step13", {"Barrinade_ChageEnvPallet": 0}),
            "before-phantom-ganon": ("0xa9632cca", "Step08", "Step06_2", {"ForestTemple_SageOfForest_BossAppearance": 0,
                                                                         "SageOfForest_IsBefore_Step08": 1}),
            "before-morpha": ("0x560a64af", "Step07_2", "Step07_1_Safety", {}),
            "before-bongo-bongo": ("0x7a91dbd5", "DefeatBoss", "BeforeBossRoom", {"ShadowTemple_Level_StartBossBattle": 0}),
            "before-twinrova": ("0x19189e9d", "Step09_01", "Step09", {"SageOfSpirit_BossIn": 0}),
        }
        for name, (quest, appear_step, before, bools) in want.items():
            flags = {c[1]: c[2] for c in ks.plan(ks.load_preset(name)) if c[0] == "flag"}
            self.assertNotEqual(flags.get(quest), appear_step, name)
            self.assertEqual(flags.get(quest), before, name)
            for flag, value in bools.items():
                self.assertEqual(flags.get(flag), value, (name, flag))
        # Volvagia's appearance (SageOfFire_BossAppear) moves no step: her room's logic (FireTemple_Level_Room_26,
        # TriggerChallengeSetStepNoEventPause) moves SageOfFire MeetBoss -> DefeatBoss as Link walks in, and DefeatBoss
        # arms the NoEscape box (row 1949): the preset holds MeetBoss, her appear Bool at its before value.
        flags = {c[1]: c[2] for c in ks.plan(ks.load_preset("before-volvagia")) if c[0] == "flag"}
        self.assertEqual(flags.get("0xeea87aec"), "MeetBoss")
        self.assertEqual(flags.get("Enemy_DungeonBoss_Volvagia_BossAppear"), 0)

    def test_the_child_boss_presets_set_the_age_and_place_link_before_the_boss_door(self):
        for name, xyz in (("before-dodongo", (8.8, 92.4, -77.9)), ("before-barinade", (41.9, 104.1, -91.2))):
            calls = ks.plan(ks.load_preset(name))
            w = [c[0] for c in calls].index("warp")
            self.assertEqual(calls[w - 1], ("flag", "Sequence_IsChildhood", 1), name)
            self.assertEqual(calls[-1], ("place",) + xyz, name)

    def test_the_dodongo_and_barinade_presets_load_the_dungeon_not_the_rush_room(self):
        # As the Gohma preset: the rush rooms DodongoStage and BarinadeStage are not the dungeon, and a warp straight
        # into a boss room skips the door's own trigger. Both go into their dungeon at its entrance, keep the boss key,
        # and clear the boss's intro and death flags so the game's own door trigger can run.
        want = {
            "before-dodongo": ("DodongoCavern", "DodongoCavern_MountainTrailSide", "DodongoStage",
                               ("HavePlayedEvent.Dm_DodongoCave_BossIn", "HavePlayedEvent.Dm_DodongoCave_BossOut",
                                "HavePlayedEvent.Get_StoneOfFire_DefeatBoss"),
                               ("flag", "DungeonInfo.DodongoCavern.IsGetBossKey", 1)),
            "before-barinade": ("InsideJabuJabuBelly", "InsideJabuJabuBelly_FromZoraFountain", "BarinadeStage",
                                ("HavePlayedEvent.Dm_InsideJabu_Jabu_BossIn", "HavePlayedEvent.Dm_InsideJabu_Jabu_BossOut",
                                 "HavePlayedEvent.Get_StoneOfWater_DestroyBoss"),
                                ("flag", "DungeonInfo.InsideJabuJabuBelly.IsGetBossKey", 1)),
        }
        for name, (scene, start, rush, cleared, key) in want.items():
            calls = ks.plan(ks.load_preset(name))
            self.assertIn(("warp", scene, start), calls, name)
            self.assertNotIn(rush, [c[1] for c in calls if c[0] == "warp"], name)
            self.assertIn(key, calls, name)
            flags = {c[1]: c[2] for c in calls if c[0] == "flag"}
            for f in cleared:
                self.assertEqual(flags.get(f), 0, (name, f))

    def test_no_boss_preset_sets_its_quest_to_the_fight_step(self):
        # fix-boss-gohma-intro-0151 (row 1949): a quest step the game holds only during a boss fight (CoopQuests' own
        # steps in lichii/hook/coop_quests.cpp, e.g. Get_StoneOfForest DefeatBoss) arms the game's NoEscape box with
        # Link outside the room: it warped the owner's host into Gohma's room in the boss tour. A preset puts the
        # step before it (CoopQuests::OutOfFight); the boss's own appear event sets the fight step itself.
        import re
        src = open(os.path.join(REPO, "lichii/hook/coop_quests.cpp"), encoding="utf-8").read()
        own = {}
        for m in re.finditer(r'\{0x([0-9a-f]{8})u, "(\w+)",\s*\{([^}]*)\}([^{}]*)(?:\{([^}]*)\}(?:, \{[^}]*\})?)?\}', src):
            own[int(m.group(1), 16)] = (m.group(2), re.findall(r'"(\w+)"', m.group(5) or ""))
        self.assertIn(0x7d776b61, own)
        self.assertEqual(own[0x7d776b61], ("Get_StoneOfForest", ["GoToBossRoom", "DefeatBoss"]))
        # Row 1949's NoEscape steps (its comment in coop_quests.cpp): the five older dungeon quests' fights. The other
        # own steps (SageOfShadow, SageOfWater, SageOfSpirit) are kept from sharing, no box named: not this rule.
        boxed = {"Get_StoneOfFire", "Get_StoneOfForest", "Get_StoneOfWater", "SageOfFire", "SageOfForest"}
        own = {k: v for k, v in own.items() if v[0] in boxed}
        self.assertEqual(len(own), 5)
        seen = 0
        for name in ks.presets():
            for c in ks.plan(ks.load_preset(name)):
                if c[0] != "flag" or not str(c[1]).startswith("0x"):
                    continue
                quest = own.get(int(c[1], 16))
                if quest is None:
                    continue
                seen += 1
                self.assertNotIn(c[2], quest[1], (name, quest[0], c[2]))
        self.assertGreaterEqual(seen, 5)
        flags = {c[1]: c[2] for c in ks.plan(ks.load_preset("deku-before-gohma")) if c[0] == "flag"}
        self.assertEqual(flags.get("0x7d776b61"), "MeetBoss")

    def test_a_bad_preset_name_is_refused_with_the_list(self):
        for bad in ("nope", "../x", "", None, "A"):
            with self.assertRaises(ValueError) as e:
                ks.load_preset(bad)
            self.assertIn("deku-start", str(e.exception))


class Points(unittest.TestCase):
    class C:
        """A game whose flag `Stuck` ignores writes: the restore must say it is not exact."""
        def __init__(self):
            self.flags, self.log, self.pos, self.moves = {"A": 1, "Stuck": 5}, [], [1.0, 2.0, 3.0], True

        def dump(self, tag):
            return {"flags": {k: v for k, v in self.flags.items() if not k.startswith("0x")},   # the game's dump has no quest hashes
                    "state": {"scene": "S", "pos": list(self.pos), "life": 12}, "frame": 1}

        def state(self):
            return {"scene": "S"}

        def flag(self, name, value=1):
            self.log.append(("flag", name, value))
            if isinstance(value, str) and value.startswith("0x") and name not in self.enum_read:
                raise pc.BridgeError({"error": "bad_request", "message": "not a value flag_read read"})
            if name not in ("Stuck", "0xstuck"):
                self.flags[name] = value

        enum_read = ()

        def flag_read(self, name):
            self.log.append(("flag_read", name))
            if name not in self.flags:
                return {"ok": True, "name": name, "kind": "unknown", "value": None}
            return {"ok": True, "name": name, "kind": "int", "value": self.flags[name]}

        def act(self, line):
            self.log.append(("act", line))

        def warp(self, *a):
            self.log.append(("warp",) + a)
            if self.moves:   # a load puts Link at the scene's start
                self.pos = [9.0, 9.0, 9.0]

    def test_exact_only_when_the_second_dump_equals_the_saved_one(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            ks.save_point(c, d, "p1", "t")
            c.flags.update({"A": 9, "Stuck": 6})
            r = ks.load_point(c, d, "p1", "t")
            self.assertEqual((r["restored"], r["exact"], r["left"]), (2, False, ["Stuck"]))
            self.assertIn(("act", "place 1.0 2.0 3.0"), c.log)
            self.assertIn(("flag", "PlayerStatus.Life", 12), c.log)
            kinds = [x[0] for x in c.log]
            self.assertLess(max(i for i, k in enumerate(kinds) if k == "flag" and c.log[i][1] != "PlayerStatus.Life"),
                            kinds.index("warp"))   # the flags go in first, then the scene loads again
            self.assertTrue(r["reloaded"])

    def test_the_hidden_flags_come_back_at_their_save_time_values_and_are_checked(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            ks.apply(c, {"flags": {"0xabc": 0, "0xkey": 1}}, log_dir=d, player="p1")   # boss alive, key in
            c.flags["0xkey"] = 0                         # the key is used before the save: the save keeps 0, not 1
            out = ks.save_point(c, d, "p1", "t")
            self.assertEqual((out["setup_flags"], out["setup_flags_unread"]), (2, []))
            c.flags.update({"0xabc": 1, "0xkey": 1})     # the boss beaten, a key got after the save
            c.log.clear()
            r = ks.load_point(c, d, "p1", "t")
            self.assertEqual((c.flags["0xabc"], c.flags["0xkey"]), (0, 0))
            self.assertEqual(r["setup_flags_written"], 2)
            self.assertTrue(r["setup_flags_checked"])
            self.assertEqual((r["left"], r["exact"]), ([], True))
            kinds = [x[0] for x in c.log]
            self.assertLess(c.log.index(("flag", "0xabc", 0)), kinds.index("warp"))   # written before the room loads
            self.assertGreater(len(kinds) - 1 - kinds[::-1].index("flag_read"), kinds.index("warp"))   # read after it

    def test_a_hidden_flag_that_does_not_come_back_is_a_mismatch(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            c.flags.pop("Stuck")
            c.flags["0xstuck"] = 0                       # a hidden flag that ignores writes
            ks.apply(c, {"flags": {"0xstuck": 0}}, log_dir=d, player="p1")
            ks.save_point(c, d, "p1", "t")
            c.flags["0xstuck"] = 1
            r = ks.load_point(c, d, "p1", "t")
            self.assertFalse(r["setup_flags_checked"])
            self.assertFalse(r["exact"])
            self.assertEqual(r["left"], ["0xstuck"])
            self.assertEqual(r["setup_flags_left"], {"0xstuck": {"want": 0, "now": 1}})

    def test_an_enum_hash_the_bridge_refuses_is_not_checked(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            c.flags["0xq"] = "0x00000abc"                # an enum, read as its value's hash
            ks.apply(c, {"flags": {"0xq": "Step05"}}, log_dir=d, player="p1")
            c.flags["0xq"] = "0x00000abc"
            ks.save_point(c, d, "p1", "t")
            c.flags["0xq"] = "0x00000def"
            r = ks.load_point(c, d, "p1", "t")           # (this fake game run never read it: the bridge refuses)
            self.assertEqual(len(r["setup_flags_refused"]), 1)
            self.assertFalse(r["setup_flags_checked"])
            self.assertFalse(r["exact"])

    def test_a_flag_the_game_does_not_have_is_named_unread(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            ks.apply(c, {"flags": {"0xnone": 1}}, log_dir=d, player="p1")
            c.flags.pop("0xnone")
            out = ks.save_point(c, d, "p1", "t")
            self.assertEqual((out["setup_flags"], out["setup_flags_unread"]), (0, ["0xnone"]))

    def test_a_second_setup_replaces_the_first_ones_flags(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            ks.apply(c, {"flags": {"0xabc": 1}}, log_dir=d, player="p1")
            ks.apply(c, {"flags": {"0xdef": 2}}, log_dir=d, player="p1")
            ks.save_point(c, d, "p1", "t")
            c.log.clear()
            r = ks.load_point(c, d, "p1", "t")
            self.assertEqual(r["setup_flags_written"], 1)
            self.assertNotIn(("flag", "0xabc", 1), c.log)
            self.assertIn(("flag", "0xdef", 2), c.log)
            ks.forget_setup(d, "p1")   # a new server: nothing to put back
            ks.save_point(c, d, "p1", "u")
            self.assertEqual(ks.load_point(c, d, "p1", "u")["setup_flags_written"], 0)

    def test_a_name_the_dump_lists_ends_at_the_saved_value_not_the_setups(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            ks.apply(c, {"flags": {"A": 5}}, log_dir=d, player="p1")   # the setup wrote A=5 ...
            c.flags["A"] = 1
            ks.save_point(c, d, "p1", "t")                              # ... but the save has A=1
            c.log.clear()
            r = ks.load_point(c, d, "p1", "t")
            self.assertEqual(r["setup_flags_written"], 0)               # A is the dump's, not the setup's
            self.assertNotIn(("flag", "A", 5), c.log)
            self.assertEqual(c.flags["A"], 1)

    def test_a_same_scene_load_that_cannot_be_told_is_not_exact(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            c = self.C()
            c.moves = False
            ks.save_point(c, d, "p1", "t")
            r = ks.load_point(c, d, "p1", "t")
            self.assertEqual((r["reloaded"], r["exact"], r["left"]), (False, False, ["Stuck"][:0]))
            self.assertTrue([x for x in c.log if x[0] == "warp"])

    def test_the_second_game_leaves_the_delta_shared_keys_out(self):
        import tempfile
        c = Fake()
        ks.apply(c, {"small_keys": {"ForestTemple": 2}, "rupees": 5}, shared=False)
        self.assertEqual([x for x in c.log if "SmallKeyNum" in str(x)], [])
        self.assertTrue([x for x in c.log if "CurrentRupee" in str(x)])
        with tempfile.TemporaryDirectory() as d:
            p = self.C()
            p.flags["DungeonInfo.ForestTemple.SmallKeyNum"] = 2
            ks.save_point(p, d, "p1", "t")
            p.flags["DungeonInfo.ForestTemple.SmallKeyNum"] = 0
            r = ks.load_point(p, d, "p1", "t", shared=False)
            self.assertEqual(r["restored"], 0)
            self.assertEqual(r["left"], [])

    def test_a_missing_tag_is_refused(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d, self.assertRaises(ValueError):
            ks.load_point(self.C(), d, "p1", "nope")



REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
# fix-boss-guest-unseen-0151: the event-appear bosses' presets, by CoopBoss::Rooms() index (Gohma's room 0 is placed).
DOOR_PRESETS = {1: "before-dodongo", 2: "before-barinade", 3: "before-phantom-ganon", 4: "before-volvagia",
                5: "before-morpha", 6: "before-bongo-bongo", 7: "before-twinrova"}
STAND_M = 1.5  # lichii/hook/coop_boss_door.h kStandM


def _hook(name):
    with open(os.path.join(REPO, "lichii", "hook", name), encoding="utf-8") as fh:
        return fh.read()


def _floats(text):
    return [float(v.rstrip("f")) for v in text]


def boss_doors():
    """kBossDoors of coop_live_places.cpp: room index -> (x, y, z, forward_x, forward_z)."""
    import re
    row = re.compile(r'\{(\d), "\w+", \d+ull, (-?[\d.]+f), (-?[\d.]+f), (-?[\d.]+f), (-?[\d.]+f), (-?[\d.]+f),')
    return {int(m.group(1)): tuple(_floats(m.groups()[1:])) for m in row.finditer(_hook("coop_live_places.cpp"))}


def boss_rooms():
    """kRooms of coop_boss.cpp: room index -> (centre_x, centre_z, radius)."""
    import re
    row = re.compile(r'\{(\d), "\w+", "\w+", Era::\w+, \d+, (-?[\d.]+f), (-?[\d.]+f), (-?[\d.]+f),')
    return {int(m.group(1)): tuple(_floats(m.groups()[1:])) for m in row.finditer(_hook("coop_boss.cpp"))}


class BossDoorPlace(unittest.TestCase):
    # fix-boss-guest-unseen-0151 (owner hand test of rc-0151-2, King Dodongo): the presets put Link at the boss room's
    # arrival point, past its door. An event-appear boss is made only by the game's own door walk-through or room
    # asker (CoopBoss::MayMoveIn), so a placed game had no boss and no intro while the other game fought it (the guest
    # log: "our game has not made the boss yet, but our Link is past its door"). Each such preset now stands Link
    # where the co-op door entry does (CoopBossDoor::StandFor, player 1): outside, in front of the door.

    def test_the_tables_are_read(self):
        self.assertEqual(sorted(boss_doors()), list(range(8)))
        self.assertEqual(sorted(boss_rooms()), list(range(8)))

    def test_every_event_appear_preset_stands_link_before_its_boss_door(self):
        doors, rooms = boss_doors(), boss_rooms()
        for index, name in DOOR_PRESETS.items():
            x, y, z, fx, fz = doors[index]
            cx, cz, _ = rooms[index]
            length = (fx * fx + fz * fz) ** 0.5
            fx, fz = fx / length, fz / length
            if (cx - x) * fx + (cz - z) * fz < 0:  # "through" is into the room (StandFor)
                fx, fz = -fx, -fz
            place = ks.load_preset(name)["place"]
            want = (x - fx * STAND_M, y, z - fz * STAND_M)
            got = (place["x"], place["y"], place["z"])
            for g, w in zip(got, want):
                self.assertAlmostEqual(g, w, places=3, msg=name)
            # on the side of the door's plane away from the room's centre: not past the door
            self.assertLess((got[0] - x) * fx + (got[2] - z) * fz, 0.0, name)

    def test_every_boss_preset_opens_its_boss_lock_and_gives_enough_hearts(self):
        # kit-boss-door-presets (test-all-boss-0151 pass 2): the bridge's A press did not open Phantom Ganon's boss
        # lock, and 3 hearts ended Dodongo's walk in with a Game Over. Each preset whose dungeon has a boss lock sets
        # that door's IsChainLockDoorOpen Bool (kLockDoorFlags, boss rows) before its warp, so the lock removes itself
        # when its room loads; every boss preset gives 16 hearts.
        import re
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "ingame"))
        from flag_names import murmur3
        bools = {}
        table = _hook("coop_dungeon.cpp").split("kLockDoorFlags = ", 1)[1].split("});", 1)[0]
        for m in re.finditer(r'\{(0x[0-9a-f]{8}), "(\w+)", (\d+)ull, true\}', table):
            # By its full name: the module's setflag hashes the name it gets, so "0x..." is no flag there (pass 3).
            flag = "IsChainLockDoorOpen." + m.group(3)
            self.assertEqual(murmur3(flag), int(m.group(1), 16), flag)
            bools.setdefault(m.group(2), []).append(flag)
        scenes = {"before-phantom-ganon": "ForestTemple", "before-volvagia": "FireTemple", "before-morpha": "WaterTemple",
                  "before-bongo-bongo": "ShadowTemple", "before-twinrova": "SpiritTemple"}
        for name in list(DOOR_PRESETS.values()) + ["before-ganondorf", "before-ganon"]:
            calls = ks.plan(ks.load_preset(name))
            flags = {c[1]: c[2] for c in calls if c[0] == "flag"}
            self.assertGreaterEqual(flags["PlayerStatus.MaxLife"], 40, name)
            self.assertEqual(flags["PlayerStatus.Life"], flags["PlayerStatus.MaxLife"], name)
            scene = scenes.get(name)
            if scene is None:
                continue
            warp = [c[0] for c in calls].index("warp")
            for h in bools[scene]:
                self.assertEqual(flags.get(h), 1, (name, h))
                self.assertLess(calls.index(("flag", h, 1)), warp, (name, h))


if __name__ == "__main__":
    unittest.main()
