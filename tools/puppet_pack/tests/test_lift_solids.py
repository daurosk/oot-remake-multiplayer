"""Tests for lift_solids.py (the motor lifts' collision solids). Synthetic data only: no game files.

    python tools/puppet_pack/tests/test_lift_solids.py
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import byml, lift_solids as ls  # noqa: E402


def v(x, y, z):
    return {"X": x, "Y": y, "Z": z}


def box(half, off=(0.0, 0.0, 0.0), turn=(0.0, 0.0, 0.0)):
    return {"Center": v(0.0, 0.0, 0.0), "HalfExtents": v(*half), "OffsetTranslation": v(*off),
            "OffsetRotation": v(*turn)}


def files(motion="Dynamic", shape=None):
    """A lift whose actor, controller set and shape come through $parent, as Dodongo's _A_01 takes _A_02's."""
    ctl = "Phive/ControllerSetParam/"
    return {
        "GameParameter/UpDownLift/Obj_L.game__object__UpDownLift.bgyml": {"MoveDistance": 3.6},
        "Actor/Obj_L.engine__actor__ActorParam.bgyml": {
            "$parent": "Work/Actor/Obj_P.engine__actor__ActorParam.gyml", "Components": {"AIInfoRef": "?x"}},
        "Actor/Obj_P.engine__actor__ActorParam.bgyml": {"Components": {"PhysicsRef": "?Physics/P.bgyml"}},
        "Physics/P.bgyml": {"ControllerSetPath": "Work/" + ctl + "B.gyml"},
        ctl + "B.bgyml": {"$parent": "Work/" + ctl + "A.gyml",
                          "ShapeNamePathAry": [{"FilePath": "Work/Shape/deep.gyml", "Name": "Physical"}]},
        ctl + "A.bgyml": {"ShapeNamePathAry": [{"FilePath": "Work/Shape/none.gyml", "Name": "Physical"}],
                          "RigidBodyEntityNamePathAry": [{"FilePath": "Work/Body.gyml", "Name": "Physical"}]},
        "Body.bgyml": {"MotionType": byml.UInt(ls.murmur3(motion)), "ShapeName": "Physical"},
        "Shape/deep.bgyml": shape or {"AutoCalc": {}, "Box": [box((2.0, 5.0, 1.0), (0.0, -5.0, 0.0))]},
    }


class LiftSolids(unittest.TestCase):
    def test_the_childs_own_shape_through_the_parents(self):
        name, bottom, top, travel, outline = ls.lift("Obj_L", files())
        self.assertEqual((name, bottom, top, travel), ("Obj_L", -10.0, 0.0, 3.6))
        self.assertEqual(sorted(outline), [(-2.0, -1.0), (-2.0, 1.0), (2.0, -1.0), (2.0, 1.0)])

    def test_only_a_dynamic_body_with_the_parameter(self):
        self.assertIsNone(ls.lift("Obj_L", files("Kinematic")))
        self.assertIsNone(ls.lift("Obj_L", {}))

    def test_a_part_it_cannot_read_fails(self):
        for shape in ({"PhshMesh": [{}]}, {"Box": [box((1.0, 1.0, 1.0), turn=(0.0, 1.0, 0.0))]}, {"AutoCalc": {}}):
            with self.assertRaises(ls.LiftSolidError):
                ls.lift("Obj_L", files(shape=shape))

    def test_hull_is_counterclockwise_without_inner_points(self):
        h = ls.hull([(0, 0), (2, 0), (2, 2), (0, 2), (1, 1), (1, 0)])
        self.assertEqual(len(h), 4)
        area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(h, h[1:] + h[:1])) / 2
        self.assertEqual(area, 4)

    def test_table_line(self):
        self.assertEqual(ls.table([("Obj_L", -1.0, 0.0, 3.6, [(0.0, 0.0), (1.0, 0.0), (0.0, 1.0)])])[-1],
                         '{"Obj_L", -1.00f, 0.00f, 3.60f, 3, {{{0.00f, 0.00f}, {1.00f, 0.00f}, {0.00f, 1.00f}}}},')


if __name__ == "__main__":
    unittest.main()
