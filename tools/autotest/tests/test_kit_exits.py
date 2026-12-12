"""kit_exits: scene exits from the start point table and the data files, recording a crossing, go_to across scenes
(no game)."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import kit_exits  # noqa: E402
import kit_library  # noqa: E402
import kit_route  # noqa: E402

INC = '''// test table
    {"FieldA", "FieldA_FromWoods", 0.00f, 100.00f, 20.00f, true},
    {"FieldA", "FieldA_FromTown", 40.00f, 100.00f, 0.00f, true},
    {"Woods", "Woods_FromFieldA", 0.00f, 50.00f, -30.00f, true},
    {"Town", "Town_FromWoods", 5.00f, 10.00f, 5.00f, true},
'''


class FakeWorld:
    """Scenes on a line: Link walks freely; crossing z > 25 in FieldA puts him in Woods at the start point, and
    crossing x > 10 in Woods puts him in Town."""

    def __init__(self):
        self.scene, self.pos, self.frame = "FieldA", [0.0, 100.0, 15.0], 0

    def _cross(self):
        if self.scene == "FieldA" and self.pos[2] > 25:
            self.scene, self.pos = "Woods", [0.0, 50.0, -30.0]
        elif self.scene == "Woods" and self.pos[0] > 10:
            self.scene, self.pos = "Town", [5.0, 10.0, 5.0]

    def state(self):
        return {"scene": self.scene, "pos": list(self.pos), "life": 12, "event": False, "loading": False,
                "facing": 0.0}

    def move(self, yaw, strength=1.0, frames=1, check=True):
        import math
        self.pos[0] += math.sin(math.radians(yaw)) * 0.15 * frames
        self.pos[2] += math.cos(math.radians(yaw)) * 0.15 * frames
        self._cross()
        return {"ok": True, "state": self.state()}

    def step(self, frames=1):
        return {"ok": True, "state": self.state()}


def fake_walk_to(client, x, z, tolerance=0.5, max_frames=600, chunk=8, target_y=None):
    """walk_to over FakeWorld: steps toward (x, z) with move until there or the scene changes."""
    import playtest_client as pc
    scene = client.state()["scene"]
    used = 0
    while used < max_frames:
        st = client.state()
        if st["scene"] != scene:
            return {"arrived": False, "reason": "scene changed", "frames": used, "state": st}
        if ((st["pos"][0] - x) ** 2 + (st["pos"][2] - z) ** 2) ** 0.5 <= tolerance:
            return {"arrived": True, "reason": "arrived", "frames": used, "state": st}
        client.move(pc.yaw_to(st["pos"], x, z), 1.0, 2)
        used += 2
    return {"arrived": False, "reason": "timed out", "frames": used, "state": client.state()}


class ExitsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.inc = os.path.join(self.tmp.name, "starts.inc")
        with open(self.inc, "w", encoding="utf-8") as f:
            f.write(INC)
        self.data = os.path.join(self.tmp.name, "data")
        os.mkdir(self.data)
        self.orig = (kit_route.pc.walk_to, kit_exits.START_POINTS_INC)
        kit_route.pc.walk_to = fake_walk_to
        kit_exits.RECORD = True

    def tearDown(self):
        kit_route.pc.walk_to = self.orig[0]
        kit_exits.RECORD = False
        self.tmp.cleanup()

    def record_walk(self, world, watch, x, z):
        """A walk to (x, z) with the watch on, as a movement tool runs it."""
        watch.begin()
        fake_walk_to(kit_exits.Watching(world, watch), x, z, max_frames=400)
        watch.end()

    def test_the_repo_table_parses(self):
        # The module's own table (lichii/hook/coop_start_points.inc): a scene with three loading-zone starts.
        names = [s["name"] for s in kit_exits.start_points("KokiriForest_Child")]
        self.assertIn("KokiriForest_FrontOfLostWood", names)

    def test_a_crossing_is_recorded_once_and_go_to_chains_the_recorded_exits(self):
        world, watch = FakeWorld(), kit_exits.Watch(self.data, self.inc)
        # Before any walk: the entrances only, where they lead not known.
        here = kit_exits.exits_here("FieldA", world.pos, self.data, self.inc)
        self.assertEqual([(e["name"], e["kind"], e["to_scene"]) for e in here],
                         [("FieldA_FromWoods", "entrance", None), ("FieldA_FromTown", "entrance", None)])
        # Walk FieldA -> Woods -> Town by hand: each crossing is written into the old scene's data file.
        self.record_walk(world, watch, 0.0, 30.0)
        self.assertEqual(world.scene, "Woods")
        self.record_walk(world, watch, 20.0, -30.0)
        self.assertEqual(world.scene, "Town")
        self.assertEqual(watch.saved, [("FieldA", "exit-to-woods"), ("Woods", "exit-to-town")])
        for n in os.listdir(self.data):
            self.assertEqual(kit_library.check_data(os.path.join(self.data, n)), [], n)
        e = kit_route.load("FieldA", self.data)["exits"]["exit-to-woods"]
        self.assertEqual((e["to_scene"], e["to_start"]), ("Woods", "Woods_FromFieldA"))
        self.assertAlmostEqual(e["yaw"], 0.0, delta=1.0)   # walked toward +z
        here = kit_exits.exits_here("FieldA", [0, 100, 15], self.data, self.inc)
        by_kind = {e["kind"]: e for e in here if e["name"] in ("exit-to-woods", "FieldA_FromWoods")}
        self.assertEqual(by_kind["recorded"]["to_scene"], "Woods")
        self.assertEqual(by_kind["entrance"]["to_scene"], "Woods")   # the entrance by it now says where it leads
        # The same crossing again writes nothing new.
        world.scene, world.pos = "FieldA", [0.0, 100.0, 15.0]
        self.record_walk(world, watch, 0.0, 30.0)
        self.assertEqual(len(kit_route.load("FieldA", self.data)["exits"]), 1)
        # A warp is not a movement tool: with the watch off a scene change records nothing.
        world.scene, world.pos = "FieldA", [0.0, 100.0, 15.0]
        self.assertIsNone(watch.see(world.state()))
        # go_to across two scenes from FieldA's start.
        self.assertEqual([h["to_scene"] for h in kit_exits.plan_scenes("FieldA", "Town", self.data)], ["Woods", "Town"])
        self.assertIsNone(kit_exits.plan_scenes("Town", "FieldA", self.data))   # exits are one way until walked back
        out = kit_exits.go_to_scene(world, "Town", x=8.0, z=8.0, folder=self.data)
        self.assertTrue(out["arrived"], out)
        self.assertEqual(world.scene, "Town")
        self.assertEqual(len(out["hops"]), 2)
        out = kit_exits.go_to_scene(world, "FieldA", folder=self.data)
        self.assertFalse(out["arrived"])
        self.assertIn("no chain of recorded exits", out["reason"])

    def test_a_scene_change_the_game_makes_itself_is_not_an_exit(self):
        watch = kit_exits.Watch(self.data, self.inc)
        at = lambda scene, z, **kw: dict({"scene": scene, "pos": [0.0, 100.0, z], "life": 12, "facing": 0.0}, **kw)
        # A walk ends in FieldA; a song warp (not a move: the server resets the watch), then a step sees FieldA a
        # while longer and then the warp's scene: nothing is saved.
        watch.begin(moving=True)
        watch.see(at("FieldA", 10.0))
        watch.see(at("FieldA", 12.0))
        watch.end()
        watch.reset()                                     # play_song
        watch.begin(moving=False)                         # step
        for st in (at("FieldA", 12.0), at("FieldA", 12.0, loading=True), at("Town", 0.0)):
            watch.see(st)
        watch.end()
        # A walk that ended standing, then a load the host drives under a step: nothing either.
        watch.begin(moving=True)
        watch.see(at("FieldA", 10.0))
        watch.see(at("FieldA", 12.0))
        watch.end()
        watch.begin(moving=False)
        for st in (at("FieldA", 12.0, event=True), at("FieldA", 12.0, loading=True), at("Woods", -30.0)):
            watch.see(st)
        watch.end()
        self.assertEqual(watch.saved, [])
        # A door: the walk ends in the door's event, a step sees its load and the new scene: that is an exit.
        watch.begin(moving=True)
        watch.see(at("FieldA", 10.0))
        watch.see(at("FieldA", 12.0))
        watch.see(at("FieldA", 12.5, event=True))
        watch.end()
        watch.begin(moving=False)
        for st in (at("FieldA", 12.5, loading=True), at("Woods", -30.0)):
            watch.see(st)
        watch.end()
        self.assertEqual(watch.saved, [("FieldA", "exit-to-woods")])


if __name__ == "__main__":
    unittest.main()
