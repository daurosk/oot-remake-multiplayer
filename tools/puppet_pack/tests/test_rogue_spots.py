"""Tests for rogue_spots.py (the Trial of Courage arenas' floor points). Synthetic data only.

    python tools/puppet_pack/tests/test_rogue_spots.py
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import rogue_spots as rs  # noqa: E402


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
        self.assertEqual([a for a, _ in found], list(rs.ARENAS))
        self.assertEqual(len(found[1][1]), 16)
        self.assertEqual(rs.short(found), [("BarinadeStage", 0), ("StalfosWeakStage", 0)])

    def test_render(self):
        found = rs.arenas({"BarinadeStage": [actor("StartPos", 1.0, 2.0, 3.0)]})
        text = rs.render(found)
        self.assertIn("{1.000f, 2.000f, 3.000f, 0.000f, 0.000f},", text)
        self.assertIn('{"BarinadeStage", 0, 1},', text)
        self.assertIn('{"GanondorfStage", 1, 1},', text)
        self.assertIn("(never empty", text)


if __name__ == "__main__":
    unittest.main()
