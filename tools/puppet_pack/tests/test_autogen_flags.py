"""Tests for autogen_flags.py (the unnamed room bools). Synthetic data, and the real romfs when
COOP_TEST_ROMFS names it (read only; skipped without it).

    python tools/puppet_pack/tests/test_autogen_flags.py
"""
import os
import re
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import autogen_flags as af  # noqa: E402


def node(kind, inst="", ins=(), outs=()):
    return {"type": kind, "imm": {"InstanceName": inst} if inst else {}, "in": {"bool": list(ins)},
            "out": {"bool": list(outs)}}


class AutogenFlagsTest(unittest.TestCase):
    def test_murmur3_is_the_flag_hash(self):
        # A named flag of coop_dungeon.cpp and the empty string's known value.
        self.assertEqual(af.murmur3("HavePlayedEvent.FireTemple_LargePillarFallCamera"), 0x16E53BFC)
        self.assertEqual(af.murmur3(""), 0)
        for tail in ("a", "ab", "abc", "abcd", "abcde"):  # every tail length runs
            self.assertIsInstance(af.murmur3(tail), int)

    def test_the_two_names_checked_in_a_game(self):
        # Deku Tree torch plate: group hash, top-level graph, a positive GUID; seen set in a game.
        name = af.flag_name(12728001227791831731, "", 72078894)
        self.assertEqual(name, "AutogenGameDataLogicNode.1272800122779183173172078894")
        self.assertEqual(af.murmur3(name), 0x0F8F3FA3)
        # Fire Temple big pillar: the GUID word 3062117726 is -1232849570 signed; the event flow names it.
        name = af.flag_name(15744991116824525035, "", 3062117726)
        self.assertEqual(name, "AutogenGameDataLogicNode.15744991116824525035-1232849570")
        self.assertEqual(af.murmur3(name), 0xA82CC7A2)

    def test_a_nested_module_adds_its_path_without_slashes(self):
        self.assertEqual(af.module_path("_85c6/_4c4c/AiGroup"), "_85c6_4c4c")
        self.assertEqual(af.module_path("_9ee1/AiGroup"), "_9ee1")
        self.assertEqual(af.module_path("AiGroup"), "")
        self.assertEqual(af.flag_name(1, "_85c6", 5), "AutogenGameDataLogicNode.1_85c65")

    def test_room_state_is_shared_and_a_players_own_is_not(self):
        pillar = node("ActorLogicHammerDrop", "Obj_FireTemple_HammerDropPillar_A_01_ca81", outs=("Buried",))
        alloc = node(af.NODE, ins=[("IsWrite", 0, 0)])
        self.assertEqual(af.kind_of([pillar, alloc], alloc)[0], "room")

        pot = node("ActorLogicSimpleActor", "Obj_Pot_A_05_Respawn_eea3", outs=("Dead",))
        pulse = node("OperateANDPulse", ins=[("BoolMulti", 0, 0)], outs=("False", "True"))
        refill = node(af.NODE, ins=[("Bool", 1, 1), ("IsWrite", 1, 1)])
        self.assertEqual(af.kind_of([pot, pulse, refill], refill)[0], "player")

        area = node("HoldActorObserverBySensorHitInfo", outs=("IsHit", "IsNotHit"))
        gate = node("OperateANDFixInputTrue", ins=[("BoolMulti", 0, 0)], outs=("False", "True"))
        walked = node(af.NODE, ins=[("IsWrite", 1, 1)])
        self.assertEqual(af.kind_of([area, gate, walked], walked)[0], "player")

        stone = node(af.NODE, ins=[("IsWrite", 0, 0)])
        self.assertEqual(af.kind_of([pillar, stone], stone, "GossipStoneWithFairySpirit_d931")[0], "player")

    def test_every_scene_is_scanned_by_default(self):
        # Phase 2 of design-flag-census-0142: the overworld's bools (Gerudo Fortress) too.
        import inspect
        self.assertIsNone(inspect.signature(af.autogen_flags).parameters["scenes"].default)
        self.assertNotIn("GerudoFortress", af.DUNGEONS)
        self.assertEqual(len(af.DUNGEONS), 13)

    def test_a_gerudo_shutter_is_room_state_and_a_gossip_fairy_is_not(self):
        orr = node("OperateOR", outs=("False", "True"))
        shutter = node(af.NODE, ins=[("IsWrite", 0, 1)])
        self.assertEqual(af.kind_of([orr, shutter], shutter, "GerudoFortress_SwitchShutterSet_61bb")[0], "room")
        self.assertEqual(af.kind_of([orr, shutter], shutter, "GossipStoneWithFairySpirit_d931")[0], "player")

    def test_save_bools_reads_only_the_bool_table(self):
        def save(entries):
            body = b"".join(struct.pack("<II", a, b) for a, b in entries)
            pool = 0x20 + len(body)
            return struct.pack("<III", af.SAVE_MAGIC, 0, pool).ljust(0x20, b"\0") + body
        data = save([(0, 0), (0x11, 1), (0x22, 0), (0, 1), (0, 2), (0x33, 7)] + [(0, t) for t in range(3, 0x21)] + [(0, 0)])
        self.assertEqual(af.save_bools(data), {0x11, 0x22})
        with self.assertRaises(ValueError):
            af.save_bools(b"nope" * 10)

    def test_a_scene_with_a_name_no_save_has_is_left_out_whole(self):
        rows = [(1, "A", "g", "w", "room", "n1"), (2, "A", "g", "w", "room", "n2"), (3, "B", "g", "w", "room", "n3")]
        kept, left = af.checked(rows, [{1, 3}, {1, 2, 3}])
        self.assertEqual([r[0] for r in kept], [3])
        self.assertEqual(left, {"A": (1, 2)})
        kept, left = af.checked(rows, [{1, 2, 3}])
        self.assertEqual(len(kept), 3)
        self.assertEqual(left, {})


class CapstanTest(unittest.TestCase):
    """The Spirit Temple mirrors' saved direction (kCapstanDirs, design-sync-holes-sweep phase 3)."""

    @staticmethod
    def world():
        mirrors = [11, 22, 33]
        banc = {"Actors": [{"Gyaml": af.CAPSTAN, "Hash": m, "Dynamic": {"DefaultDungeonRoomIndex": m // 11}}
                           for m in mirrors] + [{"Gyaml": "Obj_Other", "Hash": 44}]}
        rows = af.capstans([("SpiritTemple", banc)])
        members = {af.murmur3(str(m)): af.murmur3(f"{af.CAPSTAN_STRUCT}.{m}") for m in mirrors}
        ints = {v: af.SAVED for v in members.values()}
        return rows, members, ints, list(rows)

    def test_a_good_table_passes(self):
        rows, members, ints, tab = self.world()
        self.assertEqual([r[2] for r in sorted(rows, key=lambda r: r[2])], [11, 22, 33])
        self.assertEqual(af.check_capstans(rows, members, ints, tab), [])

    def test_a_wrong_table_or_unsaved_int_fails(self):
        rows, members, ints, tab = self.world()
        h, room, m = tab[0]
        for bad in (tab[1:], [(h, room + 1, m)] + tab[1:], [(h ^ 1, room, m)] + tab[1:], tab[::-1]):
            self.assertTrue(af.check_capstans(rows, members, ints, bad), bad)
        self.assertTrue(af.check_capstans(rows, members, {**ints, h: 9}, tab))  # reset per visit: not saved
        self.assertTrue(af.check_capstans(rows, {**members, 5: 6}, ints, tab))  # a member with no mirror
        self.assertTrue(af.check_capstans(rows, {k: v for k, v in members.items() if v != h}, ints, tab))

    def test_the_sources_table_reads(self):
        with open(af.SOURCE, encoding="utf-8") as f:
            tab = af.capstan_table(f.read())
        self.assertEqual(len(tab), 3)
        for h, _room, m in tab:
            self.assertEqual(h, af.murmur3(f"{af.CAPSTAN_STRUCT}.{m}"))


class InstanceTest(unittest.TestCase):
    """What a placed object saves itself: the Jabu holes and the cow bones (design-census-families-rest phase 11)."""

    @staticmethod
    def world():
        hole, bone = af.HOLE + "A_01", af.BONE + "B_01"
        bancs = [("InsideJabuJabuBelly", {"Actors": [{"Gyaml": hole, "Hash": 11}, {"Gyaml": af.HOLE + "A_03", "Hash": 12},
                                                     {"Gyaml": "Obj_InsideJabu_Jabu_HoleFloorFrame_A_01", "Hash": 13}]}),
                 ("GerudoFortress", {"Actors": [{"Gyaml": bone, "Hash": 21}, {"Gyaml": "Obj_Pot_A_01", "Hash": 22}]}),
                 ("DreamWorld", {"Actors": [{"Gyaml": bone, "Hash": 23}]})]
        members = {af.murmur3("11"): af.murmur3("IsOpenHole.11")}
        bools = {v: af.ONE_TIME for v in members.values()}
        keys = {21: af.PER_VISIT, 22: af.PER_VISIT, 23: af.PER_VISIT}
        return bancs, members, bools, keys

    def test_holes_with_a_saved_bool_and_bones_outside_the_dream(self):
        bancs, members, bools, keys = self.world()
        holes, bones = af.instances(bancs, members, keys)
        self.assertEqual(holes, [(af.murmur3("IsOpenHole.11"), "InsideJabuJabuBelly", 11)])
        self.assertEqual(bones, [(21, "GerudoFortress", af.BONE + "B_01")])
        saves = [{holes[0][0]}]
        self.assertEqual(af.check_instances(holes, bones, members, bools, keys, (holes, bones), saves), [])

    def test_a_wrong_table_or_reset_type_fails(self):
        bancs, members, bools, keys = self.world()
        holes, bones = af.instances(bancs, members, keys)
        good = (holes, bones, members, bools, keys, (holes, bones))

        def bad(at, value, saves=()):
            args = list(good)
            args[at] = value
            return af.check_instances(*args, saves)
        self.assertTrue(bad(5, ([], bones)))
        self.assertTrue(bad(5, (holes, [])))
        self.assertTrue(bad(3, {holes[0][0]: 9}))  # reset per visit: not saved
        self.assertTrue(bad(4, {21: af.ONE_TIME}))  # one-time: belongs with the pickups
        self.assertTrue(bad(2, {**members, 5: 6}))  # a member with no hole
        self.assertTrue(bad(5, (holes, bones), [set()]))  # a name no save has

    def test_the_sources_tables_read(self):
        with open(af.SOURCE, encoding="utf-8") as f:
            holes, bones = af.instance_tables(f.read())
        self.assertEqual((len(holes), len(bones)), (4, 13))
        for h, _scene, placement in holes:
            self.assertEqual(h, af.murmur3(f"{af.HOLE_STRUCT}.{placement}"))


GAME = os.environ.get("COOP_TEST_ROMFS", "")
TABLE = os.path.join(os.path.dirname(__file__), "..", "..", "..", "lichii", "hook", "coop_dungeon.cpp")


@unittest.skipUnless(GAME and os.path.isdir(os.path.join(GAME, "Banc")), "COOP_TEST_ROMFS: the game's romfs (read only)")
class OnTheDumpTest(unittest.TestCase):
    def test_the_table_is_what_the_tool_makes(self):
        rows = af.autogen_flags(GAME)
        with open(TABLE, encoding="utf-8") as f:
            src = f.read()
        body = src[src.index("constexpr std::array kAutogenFlags"):]
        body = body[:body.index("});")]
        table = {(int(h, 16), scene) for h, scene in re.findall(r'\{(0x[0-9a-f]{8}), "(\w+)"', body)}
        self.assertEqual(table, {(r[0], r[1]) for r in rows if r[4] == "room"})
        # Every row is classed, and the classes are the ones the table's comment names.
        kinds = {}
        for r in rows:
            kinds[(r[1] in af.DUNGEONS, r[4])] = kinds.get((r[1] in af.DUNGEONS, r[4]), 0) + 1
        self.assertEqual(kinds, {(True, "room"): 47, (True, "player"): 15, (False, "room"): 12, (False, "player"): 80})
        # Overworld: shared = the Gerudo Fortress switch shutters only; own = the gossip stones' fairies only.
        for r in rows:
            if r[1] not in af.DUNGEONS:
                shutter = r[1] == "GerudoFortress" and r[2].startswith("GerudoFortress_SwitchShutterSet")
                self.assertEqual(r[4] == "room", shutter, r)
                if not shutter:
                    self.assertTrue(r[2].startswith("GossipStoneWithFairySpirit"), r)

    def test_the_capstan_table_is_the_games(self):
        rows, members, ints = af.read_capstans(GAME)
        with open(af.SOURCE, encoding="utf-8") as f:
            tab = af.capstan_table(f.read())
        self.assertEqual(af.check_capstans(rows, members, ints, tab), [])
        self.assertEqual((len(rows), len(members)), (3, 3))

    def test_the_instance_tables_are_the_games(self):
        holes, bones, members, bools, keys = af.read_instances(GAME)
        with open(af.SOURCE, encoding="utf-8") as f:
            tabs = af.instance_tables(f.read())
        self.assertEqual(af.check_instances(holes, bones, members, bools, keys, tabs), [])
        self.assertEqual((len(holes), len(bones)), (4, 13))


if __name__ == "__main__":
    unittest.main()
