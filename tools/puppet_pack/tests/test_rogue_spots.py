"""Tests for rogue_spots.py (the Trial of Courage arenas' floor points). Synthetic data only.

    python tools/puppet_pack/tests/test_rogue_spots.py
"""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import navmesh, rogue_spots as rs  # noqa: E402


def actor(gyaml, x, y, z, rotate=None):
    a = {"Gyaml": gyaml, "Translate": [x, y, z]}
    if rotate is not None:
        a["Rotate"] = rotate
    return a


class RogueSpotsTest(unittest.TestCase):
    def test_markers_apart_and_sorted(self):
        points = rs.arena_points([
            actor("StartPos", 0.0, 0.0, 0.0),
            actor("Obj_Plant_Grass_A_01", 3.0, 0.0, 0.0),     # under 4 m from StartPos: dropped
            actor("WarpSafePosAnchor", 10.0, 0.0, 0.0),
            actor("Obj_Plant_Grass_A_01", -10.0, 0.0, 5.0),
            actor("Obj_Pot_A_01", 20.0, 0.0, 0.0),            # not a floor marker
            actor("Enemy_Moblin", 30.0, 0.0, 0.0),            # an enemy: not a floor marker
        ])
        self.assertEqual([p for p, _ in points], [(-10.0, 0.0, 5.0), (0.0, 0.0, 0.0), (10.0, 0.0, 0.0)])

    def test_door_keeps_its_facing(self):
        points = rs.arena_points([actor("DestinationAnchor", 1.0, 0.0, 1.0)])
        self.assertEqual(points, [((1.0, 0.0, 1.0), (0.0, 1.0))])

    def test_arenas_in_kArenas_order_and_short(self):
        ring = [actor("StartPos", 5.0 * i, 0.0, 0.0) for i in range(16)]
        found = rs.arenas({"GanondorfStage": ring, "Elsewhere": ring})
        self.assertEqual([a for a, _ in found], list(rs.ARENAS) + list(rs.FIELD_SCENES))
        self.assertEqual(len(found[1][1]), 16)
        self.assertEqual(rs.short(found), [("BarinadeStage", 0), ("StalfosWeakStage", 0)])

    def test_only_the_starts_side_of_a_door(self):
        half = 3.141592653589793
        found = rs.arenas({"BarinadeStage": [
            actor("StartPos", 0.0, 0.0, -10.0),
            actor("DestinationAnchor", 0.0, 0.0, -2.0, [0.0, half, 0.0]),   # the door's landing in the room (faces -z)
            actor("DestinationAnchor", 0.0, 0.0, 2.0, [0.0, 0.0, 0.0]),     # ... and in the corridor
            actor("WarpSafePosAnchor", 0.0, 0.0, 12.0),                     # the corridor
            actor("DestinationAnchor", 0.0, 0.0, -24.0, [0.0, 0.0, 0.0]),   # faces the room's middle: no door
        ]})
        self.assertEqual([p[2] for p, _ in found[0][1]], [-24.0, -10.0, -2.0])

    def test_render(self):
        found = rs.arenas({"BarinadeStage": [actor("StartPos", 1.0, 2.0, 3.0)]})
        text = rs.render(found)
        self.assertIn("{1.000f, 2.000f, 3.000f, 0.000f, 0.000f},", text)
        self.assertIn('{"BarinadeStage", 0, 1},', text)
        self.assertIn('{"GanondorfStage", 1, 1},', text)
        self.assertIn("(never empty", text)
        self.assertIn('{"", 0.0f, 0.0f},  // (never empty; no exit)', text)

    def test_field_points_inside_the_circle_only(self):
        cx, cz = rs.FIELD_CENTRE
        found = rs.arenas({"HyruleField_Child": [
            actor("StartPos", cx, 150.0, cz),
            actor("StartPos", cx + rs.FIELD_R - 1.0, 150.0, cz),   # inside
            actor("StartPos", cx + rs.FIELD_R + 1.0, 150.0, cz),   # outside the circle: not kept
            actor("Enemy_Stalchild", cx + 10.0, 150.0, cz),        # not a floor marker
        ]})
        field = dict(found)["HyruleField_Child"]
        self.assertEqual([p for p, _ in field], [(cx, 150.0, cz), (cx + rs.FIELD_R - 1.0, 150.0, cz)])
        self.assertEqual(dict(found)["HyruleField_Adult"], field)   # (one Banc: the adult field has the child's)
        self.assertNotIn("HyruleField_Child", [name for name, _ in rs.short(found)])   # (N5 is sealed rooms only)

    def test_field_exits_rendered(self):
        scenes = {
            "HyruleField_Adult": [actor("FieldAndDungeonEntranceEventRequestActor", -0.5, 150.0, 30.0),
                                  actor("StartPos", 1.0, 150.0, 1.0)],
            "HyruleField_Child": [actor("FieldAndDungeonEntranceEventRequestActor", 200.0, 159.0, 20.0)],
            "Market_Child": [actor("FieldAndDungeonEntranceEventRequestActor", 5.0, 0.0, 5.0)],
        }
        exits = rs.field_exits(scenes)
        self.assertEqual(exits, [("HyruleField_Child", (200.0, 20.0)), ("HyruleField_Adult", (-0.5, 30.0))])
        text = rs.render(rs.arenas(scenes), exits)
        self.assertIn('{"HyruleField_Child", 200.000f, 20.000f},', text)
        self.assertIn('{"HyruleField_Adult", -0.500f, 30.000f},', text)


class TrialSpotsTest(unittest.TestCase):
    """build-trial-spots-0144 (rca-trial-no-spot-0144 fix 3)."""

    def test_sealed_room_takes_floor_tiles_and_floor_enemies(self):
        found = rs.arenas({"GanondorfStage": [
            actor("StartPos", 0.0, 0.0, 0.0),
            actor("Obj_InsideGanonCastle_BrokenFloor_A_01", 10.0, 0.0, 0.0),
            actor("Enemy_Stalfos_Weak", 0.0, 0.0, 10.0),
            actor("Enemy_Keese", 0.0, 3.0, -10.0),           # a flyer: no floor
            actor("Obj_Pot_A_06", -10.0, 0.0, 0.0),          # an object standing there: no
        ]})
        self.assertEqual([p for p, _ in dict(found)["GanondorfStage"]],
                         [(0.0, 0.0, 0.0), (0.0, 0.0, 10.0), (10.0, 0.0, 0.0)])

    def test_field_keeps_ground_kinds_only(self):
        cx, cz = rs.FIELD_CENTRE
        found = rs.arenas({"HyruleField_Child": [actor("StartPos", cx, 150.0, cz)],
                           "HyruleField_Adult": [actor("Enemy_Tektite_Blue", cx + 5.0, 150.0, cz)]})
        self.assertEqual(dict(found)["HyruleField_Adult"], dict(found)["HyruleField_Child"])

    def test_spread_wants_8_markers_4_of_them_8_to_25_m_from_the_arrival(self):
        ring = [actor("StartPos", 0.0, 0.0, 0.0)] + [actor("WarpSafePosAnchor", 5.0 * i, 0.0, 30.0) for i in range(8)]
        near = [actor("WarpSafePosAnchor", 10.0 + 5.0 * i, 0.0, 0.0) for i in range(4)]
        scenes = {"BarinadeStage": ring, "GanondorfStage": ring + near}
        found = rs.arenas(scenes)
        arrive = rs.arrivals(scenes)
        self.assertEqual(arrive["BarinadeStage"], (0.0, 0.0, 0.0))
        self.assertEqual(arrive["HyruleField_Child"], rs.FIELD_LAND)
        short = {name: (n, k) for name, n, k in rs.spread_short(found, arrive)}
        self.assertEqual(short["BarinadeStage"], (9, 0))        # 9 markers, none 8-25 m from the start
        self.assertNotIn("GanondorfStage", short)               # 13 markers, 4 of them 10-25 m
        self.assertEqual(short["StalfosWeakStage"], (0, 0))
        self.assertIn("HyruleField_Adult", short)

    def test_room_keeps_only_markers_at_the_start_floor_height(self):
        # build-trial-arena-2-0145: GanondorfStage has two markers 13-14 m under its floor; a sealed room keeps only
        # floor markers within HEIGHT_M of its start's height.
        found = rs.arenas({"GanondorfStage": [
            actor("StartPos", 0.0, 171.0, 0.0),
            actor("Obj_InsideGanonCastle_BrokenFloor_A", 10.0, 171.0, 0.0),
            actor("Obj_InsideGanonCastle_BrokenFloor_A", 20.0, 172.9, 0.0),  # 1.9 m up: kept
            actor("DestinationAnchor", 0.0, 157.6, -30.0, [0.0, 0.0, 0.0]),  # 13.4 m under: dropped
            actor("WarpSafePosAnchor", -10.0, 156.6, 0.0),                   # 14.4 m under: dropped
        ]})
        self.assertEqual([p for p, _ in dict(found)["GanondorfStage"]],
                         [(0.0, 171.0, 0.0), (10.0, 171.0, 0.0), (20.0, 172.9, 0.0)])

    def test_generated_table_sealed_rooms_on_their_floor(self):
        # The committed lichii/hook/coop_rogue_spots.inc (regenerated from the game's Banc): GanondorfStage keeps
        # 24+ points, all within HEIGHT_M of its start (coop_start_points.inc 171.05); BarinadeStage its three placed markers first,
        # then its walk mesh's points, all in the round fight room (its middle: the boss's place).
        import re
        hook = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))),
                            "lichii", "hook")
        with open(os.path.join(hook, "coop_rogue_spots.inc"), encoding="utf-8") as fh:
            text = fh.read()
        rows = re.findall(r"^    \{(-?[\d.]+)f, (-?[\d.]+)f, (-?[\d.]+)f, (-?[\d.]+)f, (-?[\d.]+)f\},", text, re.M)
        ranges = {name: (int(a), int(b)) for name, a, b in re.findall(r'^    \{"(\w+)", (\d+), (\d+)\},', text, re.M)}
        a, b = ranges["GanondorfStage"]
        self.assertGreaterEqual(b - a, 24)
        self.assertTrue(all(abs(float(y) - 171.05) <= 2.0 for _, y, _, _, _ in rows[a:b]))
        a, b = ranges["BarinadeStage"]
        self.assertEqual(rows[a:a + 3], [("41.928", "102.210", "-94.742", "0.000", "-1.000"),
                                         ("42.268", "102.017", "-112.102", "-0.000", "1.000"),
                                         ("42.397", "102.011", "-104.222", "-0.000", "-1.000")])
        self.assertGreaterEqual(b - a, rs.MOST_LEAST)
        for x, y, z, _, _ in rows[a:b]:
            self.assertLess(((float(x) - 42.27) ** 2 + (float(z) + 112.1) ** 2) ** 0.5, 18.0)
            self.assertLess(abs(float(y) - 102.01), 0.6)


class WalkMeshTest(unittest.TestCase):
    """fix-trial-torch-burns-shield-0153: floor points of a scene's own walk mesh."""

    @staticmethod
    def square(x0, z0, x1, z1, y=0.0):
        return [(x0, y, z0), (x1, y, z0), (x1, y, z1), (x0, y, z1)]

    def test_height(self):
        faces = [self.square(0, 0, 4, 4), self.square(0, 0, 4, 4, 9.0), [(4, 0, 0), (8, 4, 0), (8, 4, 4), (4, 0, 4)]]
        self.assertEqual(navmesh.height(faces, 1.0, 1.0, 1.0), 0.0)
        self.assertEqual(navmesh.height(faces, 1.0, 1.0, 8.0), 9.0)  # the floor closest to the asked height
        self.assertAlmostEqual(navmesh.height(faces, 6.0, 2.0, 0.0), 2.0)
        self.assertIsNone(navmesh.height(faces, 9.0, 1.0, 0.0))

    def test_points_off_the_edge_the_steps_and_the_markers(self):
        faces = [self.square(-11, -11, 11, 11), self.square(11, -11, 30, 11, 1.0), self.square(-40, -11, -20, 11, -9.0)]
        found = rs.arenas({"BarinadeStage": [actor("StartPos", 0.0, 0.0, 0.0),
                                             actor("WarpSafePosAnchor", 5.0, 0.0, 6.0)]}, {"BarinadeStage": faces})
        at = [p for p, _ in dict(found)["BarinadeStage"]]
        self.assertEqual(at[:2], [(0.0, 0.0, 0.0), (5.0, 0.0, 6.0)])  # the placed markers first
        self.assertIn((-5.0, 0.0, 5.0), at)
        self.assertNotIn((5.0, 0.0, 5.0), at)       # 1 m from a placed marker
        self.assertNotIn((10.0, 0.0, 0.0), at)      # 1 m from the step up
        self.assertIn((15.0, 1.0, 0.0), at)         # on the step, within HEIGHT_M
        self.assertTrue(all(p[0] > -11.0 for p in at))  # the floor 9 m under is another one

    def test_points_stay_on_the_starts_side_of_a_door(self):
        half = 3.141592653589793
        found = rs.arenas({"BarinadeStage": [
            actor("StartPos", 0.0, 0.0, -9.0),
            actor("DestinationAnchor", 0.0, 0.0, -2.0, [0.0, half, 0.0]),
            actor("DestinationAnchor", 0.0, 0.0, 2.0, [0.0, 0.0, 0.0]),
        ]}, {"BarinadeStage": [self.square(-20, -20, 20, 20)]})
        at = [p for p, _ in dict(found)["BarinadeStage"]]
        self.assertGreater(len(at), 8)
        self.assertTrue(all(p[2] < 0.0 for p in at))

    def test_no_mesh_changes_nothing(self):
        scenes = {"BarinadeStage": [actor("StartPos", 0.0, 0.0, 0.0)]}
        self.assertEqual(rs.arenas(scenes), rs.arenas(scenes, {"BarinadeStage": []}))

    def test_reads_a_mesh_file(self):
        def section(tag, body, leaf=True):
            return struct.pack(">I", len(body) + 8 | (0x40000000 if leaf else 0)) + tag + body

        points = self.square(0, 0, 4, 4, 2.0)
        faces = struct.pack("<iihh", 0, -1, 4, 0)
        edges = b"".join(struct.pack("<iiIIII", i, (i + 1) % 4, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 4) for i in range(4))
        vertices = b"".join(struct.pack("<4f", *p, 1.0) for p in points)
        names = section(b"TST1", b"hkaiNavMesh::Face\0hkaiNavMesh::Edge\0hkVector4\0")
        kinds = section(b"TNA1", bytes([4, 0, 0, 1, 0, 2, 0]))
        items = b"".join(struct.pack("<III", k | 0x20000000, at, n) for k, at, n in (
            (0, 0, 0), (1, 0, 1), (2, len(faces), 4), (3, len(faces) + len(edges), 4)))
        whole = section(b"TAG0", section(b"DATA", faces + edges + vertices) + section(b"TYPE", names + kinds, False) +
                        section(b"INDX", section(b"ITEM", items), False), False)
        self.assertEqual(navmesh.polygons(b"Phive\0" + whole), [points])
        with self.assertRaises(navmesh.NavMeshError):
            navmesh.polygons(b"Phive\0" + bytes(64))
        with self.assertRaises(navmesh.NavMeshError):
            navmesh.polygons(b"Phive\0" + whole[:len(whole) // 2])


if __name__ == "__main__":
    unittest.main()
