"""Tests for sync_census.py (design-sync-holes-sweep-0152 phase 0): the census scan on a fake Banc and graph, the
classifier, and the gate on the committed census (no romfs needed).

    python tools/puppet_pack/tests/test_sync_census.py
"""
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import sync_census as sc  # noqa: E402


def node(type_, inst=None, bool_in=(), bool_out=(), sdef=None):
    return {"type": type_, "imm": {"InstanceName": inst} if inst else {}, "in": {"bool": list(bool_in)},
            "out": {"bool": list(bool_out)}, "sdef": dict(sdef or {}), "bdef": {}}


def fake_room():
    """One scene: two timed torches ANDed into a flag setter, a chest made from a flag, a tree nobody reads."""
    actors = [
        {"Gyaml": "Obj_CandleStick_TimeExtinguish_A_01", "Hash": 1},
        {"Gyaml": "Obj_CandleStick_TimeExtinguish_A_01", "Hash": 2},
        {"Gyaml": "Obj_TBox_A_01", "Hash": 3},
        {"Gyaml": "Obj_Tree_A_01", "Hash": 4},
        {"Gyaml": "Enemy_Keese", "Hash": 5},
    ]
    groups = [{"Logic": "Logic/Room.ain", "References": [
        {"Path": "AiGroup", "Id": "t1", "Reference": 1},
        {"Path": "AiGroup", "Id": "t2", "Reference": 2},
        {"Path": "AiGroup", "Id": "box", "Reference": 3},
    ]}]
    nodes = [
        node("ActorLogic", "t1", bool_in=[("Burn", 5, 0), ("Logic_Create", -1, 0)], bool_out=["Burning"]),
        node("ActorLogic", "t2", bool_in=[("Burn", 5, 0)], bool_out=["Burning"]),
        node("OperateAND", bool_in=[("BoolMulti", -100, 2)], bool_out=["Out"]),
        node("TriggerGameDataSetBoolTrue", bool_in=[("IsDrive", 2, 0)], sdef={"GameDataNameBool": "Room_Torches"}),
        node("ActorLogic", "box", bool_in=[("Logic_Create", 5, 0)], bool_out=["OpenState"]),
        node("HoldGameDataGetBool", bool_out=["Value"], sdef={"GameDataNameBool": "Room_Torches"}),
    ]
    multi = {0: (0, 0), 1: (1, 0)}
    return {"Scene": (actors, groups)}, (nodes, lambda base, n: [multi[base + k] for k in range(n)])


class ScanTest(unittest.TestCase):
    def test_family(self):
        self.assertEqual(sc.family("Obj_CandleStick_TimeExtinguish_A_01"), "CandleStick_TimeExtinguish")
        self.assertEqual(sc.family("Obj_TBox_A_01_NoBake"), "TBox")
        self.assertEqual(sc.family("GroundControlActor_ResidentMoveTo"), "GroundControlActor_ResidentMoveTo")
        self.assertFalse(sc.is_placed("Enemy_Keese"))

    def test_murmur3_matches_the_game(self):
        # autogen_flags.py: the Deku Tree torch plate's bool, seen set in a game
        self.assertEqual(sc.murmur3("AutogenGameDataLogicNode.1272800122779183173172078894"), 0x0F8F3FA3)

    def test_scan_binds_nodes_and_counts_reads(self):
        scenes, gr = fake_room()
        doc = sc.scan_graphs(scenes, lambda logic: gr)
        f = doc["families"]
        self.assertEqual(set(f), {"CandleStick_TimeExtinguish", "TBox", "Tree"})
        torch = f["CandleStick_TimeExtinguish"]
        self.assertEqual((torch["placed"], torch["nodes"]), (2, 2))
        self.assertEqual(torch["plugs"]["Burning"]["reads"], 2)  # both through the AND's multi-input list
        self.assertEqual(torch["inputs"], {"Burn"})  # Logic_Create of t1 is unwired (-1): not kept
        self.assertEqual(f["TBox"]["inputs"], {"Logic_Create"})
        self.assertEqual((f["Tree"]["placed"], f["Tree"]["nodes"], f["Tree"]["plugs"]), (1, 0, {}))
        self.assertEqual(doc["flags"]["Room_Torches"], {"read": {"Scene"}, "set": {"Scene"}})

    def test_flag_use(self):
        self.assertEqual(sc.flag_use("TriggerGameDataSetBoolTrue"), "set")
        self.assertEqual(sc.flag_use("HoldGameDataGetBool"), "read")


class FakeCarriers:
    flags = {"Shared_Flag", "Boss_ShutIn"}
    not_shared = {"Boss_ShutIn"}

    def of(self, names):
        if any(n.startswith("Obj_TBox") for n in names):
            return [("chests", sc.ALL)]
        if any(n.startswith("Obj_Pot") for n in names):
            return [("world", sc.LIFE_PLUGS)]
        return []


def fake_doc():
    fam = lambda names, nodes, plugs=(), inputs=(), pack=None: dict(  # noqa: E731
        names=names, placed=len(names), nodes=nodes, scenes=["S"], inputs=sorted(inputs),
        plugs={p: {"reads": 1, "scenes": ["S"]} for p in plugs}, **({"pack": pack} if pack is not None else {}))
    return {"families": {
        "TBox": fam(["Obj_TBox_A_01"], 1, ["OpenState"]),
        "Pot": fam(["Obj_Pot_A_01"], 1, ["Dead", "Wobble"]),
        "Torch": fam(["Obj_Torch_A_01"], 1, ["Burning"], ["Burn"]),
        "Rock": fam(["Obj_Rock_A_01"], 0, pack=["PhysicsRef"]),
        "Pillar": fam(["Obj_Pillar_A_01"], 0, pack=["LifeRef"]),
        "Wall": fam(["FldObj_AirWall_A_01"], 2, inputs=["Logic_Create", "Logic_Delete"]),
        "Block": fam(["Obj_Block_A_01"], 1, inputs=["Logic_Create"], pack=["AIInfoRef"]),
        "Fairy": fam(["Obj_Fairy_A_01"], 1, ["Dead"], ["Spawn"]),
    }, "flags": {"Shared_Flag": {"table": "Bool", "read": ["S"], "set": []},
                 "S_NaviHelp_01": {"table": "Bool", "read": ["S"], "set": []},
                 "Boss_ShutIn": {"table": "Bool", "read": ["S"], "set": []},
                 "Lone_Flag": {"table": "Bool", "read": [], "set": ["S"]}}}


def reasons(text):
    fd, path = tempfile.mkstemp(suffix=".txt")
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write(text)
    try:
        return sc.Reasons(path)
    finally:
        os.remove(path)


class ClassifyTest(unittest.TestCase):
    def setUp(self):
        self.reasons = reasons("# c\nfamily Fairy Each player's own fairy.\nflag *_NaviHelp_* Navi's own.\n")

    def test_verdicts(self):
        fams, plugs, flags, holes = sc.classify(fake_doc(), FakeCarriers(), self.reasons)
        v = {k: verdict for k, verdict, _ in fams}
        # a room-made object with an AI of its own is not derived: nothing proves the games agree on it
        self.assertEqual(v, {"Block": "HOLE", "Fairy": "per player", "Pillar": "HOLE", "Pot": "carried", "Rock": "scenery",
                             "TBox": "carried", "Torch": "HOLE", "Wall": "derived"})
        p = {k: verdict for k, verdict, _ in plugs}
        # a carrier delivers only its own plugs: a pot's life, not its Wobble
        self.assertEqual(p, {"Fairy.Dead": "per player", "Pot.Dead": "carried", "Pot.Wobble": "HOLE",
                             "TBox.OpenState": "carried", "Torch.Burning": "HOLE"})
        self.assertEqual({k: x for k, x, _ in flags},
                         {"Boss_ShutIn": "per player", "Lone_Flag": "HOLE", "S_NaviHelp_01": "per player", "Shared_Flag": "named"})
        self.assertEqual(holes, ["family Block", "family Pillar", "family Torch", "flag Lone_Flag", "plug Pot.Wobble",
                                 "plug Torch.Burning"])

    def test_gate_new_hole_and_stale_line(self):
        undecided = ["family Block", "family Pillar", "family Torch", "flag Lone_Flag", "plug Torch.Burning", "family Gone"]
        new, stale = sc.gate(fake_doc(), FakeCarriers(), self.reasons, undecided)
        self.assertEqual(new, ["plug Pot.Wobble"])
        self.assertEqual(stale, ["family Gone"])

    def test_unknown_reason_kind_fails(self):
        with self.assertRaises(ValueError):
            reasons("object Foo why\n")


class HookRulesTest(unittest.TestCase):
    """The census reads the hook's own rules: every mirrored function must still be there, and its arrays read."""

    def test_mirrored_functions_exist(self):
        for rel, heads in sc.Rules.MIRRORS:
            with open(os.path.join(sc.REPO, rel), encoding="utf-8") as f:
                text = f.read()
            for head in heads:
                self.assertIn(head, text, f"{rel}: {head} is gone; update sync_census.Rules")

    def test_rules_match_known_objects(self):
        r = sc.Rules()
        self.assertTrue(r.prefixes and r.parts and r.grass and r.taken_prefixes and r.driver_parts)
        self.assertTrue(r.is_world("Obj_Pot_A_01"))
        self.assertTrue(r.is_world("Obj_SpiritTemple_CapstanMirror_A_01"))
        self.assertTrue(r.is_world("Obj_HammerSwitch_A_01"))  # IsFaller, read from the hook
        self.assertTrue(r.is_world("Obj_FallingIcicle_A_01"))
        self.assertTrue(r.is_world("Obj_Plant_Grass_A_01_Gold"))  # a gold twin: a world object, not a breakable
        self.assertFalse(r.is_breakable("Obj_Plant_Grass_A_01_Gold"))
        self.assertFalse(r.is_world("Obj_CandleStick_TimeExtinguish_A_01"))
        self.assertFalse(r.is_world("Obj_HrlCity_Shop_DoorChainLock_A_01"))
        self.assertTrue(r.is_taken("Obj_TBox_A_01"))
        self.assertTrue(r.is_taken("Animal_Cow"))
        for own in ("Animal_Dog_White", "Animal_Epona_Adult", "Animal_Horse", "Animal_Horse_For_Ingo"):
            self.assertFalse(r.is_taken(own), own)  # IsOwnFollower: each game's own
        self.assertTrue(r.is_taken("Animal_Horse_Wagon"))
        self.assertTrue(r.is_driver("Obj_InsideTheDekuTree_ElevatorLift_A_01"))

    def test_tables_read(self):
        c = sc.Carriers()
        self.assertIn("OnState", c.switch_plugs.get("Obj_StepSwitch_A_01", set()))
        self.assertTrue(c.eye_plugs and c.riders and c.groups and c.event_plugs)
        self.assertIn("DodongoCavern_CandleStick", c.flags)
        self.assertIn("InsideTheDekuTree_BossArea_ShutIn", c.not_shared)
        self.assertEqual(c.of(["Obj_Fairy_HidingHole_FairyFountain"]), [])  # drops are not placed objects
        self.assertEqual([k for k, _ in c.of(["Obj_CandleStick_TimeExtinguish_A_01"])], ["switch share"])  # phase 1
        self.assertEqual([k for k, _ in c.of(["Obj_SpiritTemple_Mirror_A_01"])], ["switch share"])  # phase 2


class CommittedCensusTest(unittest.TestCase):
    """The gate: the committed scan against today's hook sources and reasons."""

    @classmethod
    def setUpClass(cls):
        with open(sc.DATA, encoding="utf-8") as f:
            cls.doc = json.load(f)
        cls.carriers, cls.reasons, cls.undecided = sc.Carriers(), sc.Reasons(), sc.read_undecided()

    def test_no_new_hole_and_no_stale_undecided_line(self):
        new, stale = sc.gate(self.doc, self.carriers, self.reasons, self.undecided)
        self.assertEqual(new, [], "a placed object, a read plug or a saved flag has no carrier and no reason: give it "
                                  "a carrier in the hook or a reason in sync_census_reasons.txt")
        self.assertEqual(stale, [], "these are no longer holes: delete them from sync_census_undecided.txt")

    def test_every_reason_line_is_used(self):
        r = sc.Reasons()
        sc.classify(self.doc, self.carriers, r)
        self.assertEqual([r.lines[i] for i in range(len(r.lines)) if i not in r.used], [])

    def test_doc_is_current(self):
        with open(sc.DOC, encoding="utf-8") as f:
            self.assertEqual(f.read(), sc.markdown(self.doc, self.carriers, self.reasons, self.undecided),
                             "run: python -m puppet_pack.sync_census --md docs/sync-census.md (from tools/)")


if __name__ == "__main__":
    unittest.main()
