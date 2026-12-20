"""Tests for kit_swim.py (swim, dive, mount, ride, dismount) against a small simulated game: no game, no bridge.
Run: python -I tools/autotest/tests/test_kit_swim.py"""
import math
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import kit_swim as ks  # noqa: E402
import mcp_playtest  # noqa: E402


class Sim:
    """A held game. Water covers x < `shore` (swimming there); Link moves 0.15 m a frame along a `move`'s yaw. A dive
    button pressed while swimming takes him down 0.05 m a frame to `floor`. A horse stands at `horse`; A within 1.5 m
    of it mounts (after `mount_after` frames), A while riding and still dismounts. `ride_read` False: the state has no
    `riding` / `swimming` (null), as an older module. While ridden the horse carries Link (0.3 m a frame) and coasts
    `coast` frames after the stick ends; A while she still moves is a spur, not a dismount. `frozen_ride_pos`: the
    state's `pos` stays where Link got on while he rides (as #388 saw in the game); the world list has her place.
    `off_button`: the button that gets off a standing horse. `needs_spur`: a ridden horse ignores the stick until A.
    `turn_frames`: a ridden horse walks only after the stick was held that many frames in a row (she turns on the spot
    first; a frame with the stick centred starts it again, as NEXT102 saw). The camera looks along +z (`view`).
    `cam_follow` (#401): the ridden horse goes the way the stick points from the camera, turning at most `turn_rate`
    degrees a frame and on the spot while that way is more than `spot_turn` degrees off her heading, and the camera
    swings round behind her each frame (`view` follows): one stick held while she turns turns her on and on. A `move`
    is the bridge's: its stick is re-aimed at each pad read, so it means the same world yaw all through."""

    def __init__(self, pos=(0.0, 0.0, 0.0), shore=None, horse=None, ride_read=True):
        self.pos = list(pos)
        self.shore = shore
        self.horse = list(horse) if horse else None
        self.ride_read = ride_read
        self.riding = False
        self.sinking = False
        self.floor = -3.0
        self.frame = 100
        self.mount_after = 20
        self.pending = None
        self.dive_button = "A"
        self.coast = 0
        self.coasting = 0
        self.last_yaw = 0.0
        self.frozen_ride_pos = False
        self.mount_pos = None
        self.off_button = "A"
        self.needs_spur = False
        self.spurred = False
        self.turn_frames = 0
        self.held = 0
        self.wall_x = None
        self.appear_at = None      # the horse enters the world list at this frame
        self.block = None          # (x0, x1, z_max): walking on foot into it is stopped when z < z_max
        self.cam_follow = False
        self.heading = 0.0         # (cam_follow) the ridden horse's heading; the camera looks this way
        self.turn_rate = 6.0
        self.spot_turn = 45.0

    def swimming(self):
        return self.shore is not None and self.pos[0] < self.shore

    def state(self):
        sw = self.swimming()
        shown = self.mount_pos if self.frozen_ride_pos and self.riding else self.pos
        st = {"frame": self.frame, "scene": "Lake", "pos": list(shown), "life": 12, "event": False,
              "loading": False, "facing": 0.0, "camera": 0.0,
              "view": {"clip": self._clip()}}
        if self.ride_read:
            st.update(verb=84 if sw else 40, verb_name="Swim" if sw else "Wait", swimming=sw, riding=self.riding)
        else:
            st.update(verb=None, verb_name=None, swimming=None, riding=None)
        return st

    def _cam(self):
        return self.heading if self.cam_follow and self.riding else 0.0

    def _clip(self):
        c = math.radians(self._cam())   # right row (x), forward in the w row: the camera looks along heading
        return [math.cos(c), 0, -math.sin(c), 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0, math.sin(c), 0, math.cos(c), 0]

    def _ride_follow(self, way):
        """One frame of a cam_follow horse going world yaw `way`: turn toward it, walk when it is nearly ahead."""
        diff = (way - self.heading + 180.0) % 360.0 - 180.0
        self.heading = (self.heading + max(-self.turn_rate, min(self.turn_rate, diff))) % 360.0
        if abs(diff) <= self.spot_turn:
            self.pos[0] += 0.3 * math.sin(math.radians(self.heading))
            self.pos[2] += 0.3 * math.cos(math.radians(self.heading))
            self.horse = list(self.pos)

    def _run(self, n, yaw=None, rel=False):
        for _ in range(n):
            self.frame += 1
            if self.cam_follow and self.riding:   # (rel: a stick, its way from this frame's camera)
                if yaw is not None:
                    self._ride_follow((self._cam() + yaw) % 360.0 if rel else yaw)
                continue
            way = yaw if not (self.riding and self.needs_spur and not self.spurred) else None
            if self.riding and self.turn_frames:
                self.held = self.held + 1 if yaw is not None else 0
                if self.held < self.turn_frames:
                    way = None
            if way is None and self.coasting > 0:
                self.coasting -= 1
                way = self.last_yaw
            if way is not None:
                speed = 0.3 if self.riding else 0.15
                nx = self.pos[0] + speed * math.sin(math.radians(way))
                nz = self.pos[2] + speed * math.cos(math.radians(way))
                if not (self.block and not self.riding and self.block[0] <= nx <= self.block[1]
                        and abs(nz) < self.block[2]):
                    self.pos[0], self.pos[2] = nx, nz
                if self.riding and self.wall_x is not None:
                    self.pos[0] = min(self.pos[0], self.wall_x)
                if self.riding:
                    self.horse = list(self.pos)
            if self.sinking and self.swimming():
                self.pos[1] = max(self.floor, self.pos[1] - 0.05)
            if self.pending is not None:
                self.pending -= 1
                if self.pending <= 0:
                    self.riding, self.pending = True, None
                    self.mount_pos = list(self.pos)

    def move(self, yaw, strength, frames, check=True):
        self._run(frames, yaw)
        if self.riding:
            self.last_yaw, self.coasting = yaw, self.coast
        return {"ok": True, "reads": frames, "no_camera": 0, "stick": [0.0, 1.0], "view": 0.0, "state": self.state()}

    def input(self, stick, buttons, frames):
        if self.riding and self.off_button in buttons:
            if self.coasting == 0:
                self.riding = False
        elif "A" in buttons and self.riding:
            self.spurred = True
        elif "A" in buttons and self.horse and math.dist(self.pos, self.horse) <= 1.6:
            self.pending = self.mount_after
        if self.dive_button in buttons and self.swimming() and not self.riding:
            self.sinking = True
        self._run(frames, stick[0] if stick and stick[1] > 0 else None, rel=True)
        if self.riding and stick and stick[1] > 0:
            self.last_yaw, self.coasting = stick[0], self.coast
        return {"ok": True, "state": self.state()}

    def step(self, frames):
        self._run(frames)
        return {"ok": True, "state": self.state()}

    def world(self):
        actors = []
        if self.horse and (self.appear_at is None or self.frame >= self.appear_at):
            actors.append({"id": 7, "name": ks.EPONA, "pos": list(self.horse),
                           "dist": math.dist(self.pos, self.horse)})
        return {"frame": self.frame, "world": {"frame": self.frame, "why": None, "actors": actors}}


class KitSwimTest(unittest.TestCase):
    def test_swim_arrives_and_says_when_it_leaves_the_water(self):
        g = Sim(shore=10.0)
        self.assertEqual(ks.swim(g, 0.0, 8.0)["result"], "arrived")
        g = Sim(shore=10.0)
        out = ks.swim(g, 20.0, 0.0)            # toward the shore and past it
        self.assertEqual(out["result"], "left")
        self.assertEqual(ks.swim(Sim(shore=-5.0), 0.0, 8.0)["result"], "not swimming")

    def test_dive_goes_down_and_needs_the_water(self):
        out = ks.dive(Sim(shore=10.0))
        self.assertEqual(out["result"], "dived")
        self.assertGreaterEqual(out["depth_m"], ks.DIVE_M)
        g = Sim(shore=10.0)
        g.dive_button = "B"                      # A does nothing here: no dive, never a guess
        self.assertEqual(ks.dive(g)["result"], "no dive")
        self.assertEqual(ks.dive(Sim(shore=-5.0))["result"], "not swimming")

    def test_mount_ride_dismount(self):
        g = Sim(horse=(4.0, 0.0, 0.0))
        out = ks.mount(g)
        self.assertEqual(out["result"], "mounted", out)
        self.assertEqual(ks.mount(g)["result"], "already riding")
        self.assertEqual(ks.ride(g, 30.0, 0.0)["result"], "arrived")
        self.assertEqual(ks.dismount(g)["result"], "dismounted")
        self.assertEqual(ks.dismount(g)["result"], "not riding")
        self.assertEqual(ks.ride(g, 0.0, 0.0)["result"], "not riding")

    def test_mount_walks_to_a_far_horse_and_says_how_far_when_it_cannot(self):
        # NEXT110: Epona 41-45 m away; a 120-frame walk gave 5 m and a bare timeout.
        g = Sim(horse=(43.0, 0.0, 0.0))
        out = ks.mount(g, max_frames=120)
        self.assertEqual(out["result"], "mounted", out)
        g = Sim(horse=(43.0, 0.0, 0.0))
        old = ks.WALK_FRAMES_PER_M, ks.WALK_SLACK
        ks.WALK_FRAMES_PER_M, ks.WALK_SLACK = 1, 0
        try:
            out = ks.mount(g, max_frames=120)
        finally:
            ks.WALK_FRAMES_PER_M, ks.WALK_SLACK = old
        self.assertEqual(out["result"], "not reached", out)
        self.assertIn("m away, could not reach", out["reason"])

    def test_mount_waits_for_a_called_horse(self):
        # NEXT111b: Epona entered the world list about 400 frames after the song; the first mount said no horse.
        g = Sim(horse=(5.0, 0.0, 0.0))
        g.appear_at = g.frame + 400
        out = ks.mount(g)
        self.assertEqual(out["result"], "mounted", out)
        g = Sim(horse=(5.0, 0.0, 0.0))
        g.appear_at = g.frame + 5000
        self.assertEqual(ks.mount(g)["result"], "no horse")

    def test_mount_sidesteps_a_blocking_rock_and_says_where_it_is_stuck(self):
        # NEXT111b: stuck at (184, 310) with rocks between Link and Epona.
        g = Sim(horse=(20.0, 0.0, 0.0))
        g.block = (8.0, 9.0, 2.0)
        out = ks.mount(g)
        self.assertEqual(out["result"], "mounted", out)
        self.assertGreaterEqual(out.get("sidesteps", 0), 1)
        g = Sim(horse=(20.0, 0.0, 0.0))
        g.block = (8.0, 9.0, 1000.0)   # a wall: no way round
        out = ks.mount(g)
        self.assertEqual(out["result"], "not reached", out)
        self.assertIn("stuck at", out["reason"])
        self.assertIn("epona", out["reason"])
        self.assertEqual(out["sidesteps"], 2)

    def test_ride_follows_the_horse_and_dismount_waits_for_her_to_stand(self):
        # #388 in the game: Link's sampled pos stayed at the mount point while ridden (ride said 'stuck'), and A while
        # she still galloped after the stick gave no dismount.
        g = Sim(horse=(4.0, 0.0, 0.0))
        g.frozen_ride_pos, g.coast = True, 60
        self.assertEqual(ks.mount(g)["result"], "mounted")
        out = ks.ride(g, 30.0, 0.0)
        self.assertEqual(out["result"], "arrived", out)
        self.assertEqual(out["pos_from"], "horse")
        out = ks.dismount(g)
        self.assertEqual(out["result"], "dismounted", out)
        self.assertEqual(out["settled"][-1], True)

    def test_ride_spurs_a_horse_that_does_not_start_and_dismount_tries_b_first(self):
        # #388 in the game: full stick moved her about 0.3 m in 32 frames ('stuck'), and A on her standing gave no
        # dismount (the verb stayed Ride).
        g = Sim(horse=(4.0, 0.0, 0.0))
        g.frozen_ride_pos, g.needs_spur, g.off_button = True, True, "B"
        self.assertEqual(ks.mount(g)["result"], "mounted")
        out = ks.ride(g, 30.0, 0.0)
        self.assertEqual(out["result"], "arrived", out)
        self.assertGreaterEqual(out["spurs"], 1)
        out = ks.dismount(g)
        self.assertEqual(out["result"], "dismounted", out)
        self.assertEqual(out["buttons"], ["B"])
        g = Sim(horse=(4.0, 0.0, 0.0))        # a game where A gets off: B does nothing, A on the second try
        ks.mount(g)
        out = ks.dismount(g)
        self.assertEqual((out["result"], out["buttons"]), ("dismounted", ["B", "A"]), out)
        g = Sim(horse=(4.0, 0.0, 0.0))        # neither: says so and names both
        g.off_button = "X"
        ks.mount(g)
        out = ks.dismount(g)
        self.assertEqual(out["result"], "still riding")
        self.assertIn("B/A", out["reason"])

    def test_ride_holds_the_stick_through_the_spur_while_she_turns(self):
        # NEXT102 in the game: 8-frame pushes with a spur on a centred stick between them left her at one place.
        g = Sim(horse=(4.0, 0.0, 0.0))
        g.frozen_ride_pos, g.turn_frames, g.off_button = True, 20, "B"   # (A on her standing is no dismount: #388)
        self.assertEqual(ks.mount(g)["result"], "mounted")
        out = ks.ride(g, 30.0, 0.0)
        self.assertEqual((out["result"], out["steer"]), ("arrived", "move"), out)

    def test_ride_keeps_her_on_the_point_while_the_camera_turns_with_her(self):
        # #401 in the game: one stick held for each 30-frame push moved her 1.5 m, then she turned away from the point
        # and stood turning through every later spur ('stuck'): the camera swings round behind her, so the held stick
        # meant a new way each frame. The push re-aims at each read (`move`), so she turns to the point and rides on.
        for target in ((30.0, 0.0), (-20.0, -10.0), (5.0, 25.0)):
            g = Sim(horse=(4.0, 0.0, 0.0))
            g.frozen_ride_pos, g.off_button, g.cam_follow = True, "B", True
            self.assertEqual(ks.mount(g)["result"], "mounted")
            out = ks.ride(g, *target)
            self.assertEqual(out["result"], "arrived", (target, out))
        g = Sim(horse=(4.0, 0.0, 0.0))           # the old push (one stick held per push) in the same game: she spins
        g.frozen_ride_pos, g.off_button, g.cam_follow = True, "B", True
        ks.mount(g)
        start = list(g.pos)
        stick = ks.km.move_stick(g.state()["view"], 90.0)
        for _ in range(4):
            g.input(stick, [], ks.RIDE_CHUNK)
        self.assertLess(math.dist(start, g.pos), 0.5)

    def test_ride_says_stuck_when_the_horse_stalls(self):
        # NEXT104 in the game: a rocky corner held her for ~200 frames, and the ride ran to its timeout.
        g = Sim(horse=(4.0, 0.0, 0.0))
        g.frozen_ride_pos, g.turn_frames, g.off_button, g.wall_x = True, 20, "B", 10.0
        self.assertEqual(ks.mount(g)["result"], "mounted")
        out = ks.ride(g, 30.0, 0.0)
        self.assertEqual(out["result"], "stuck", out)
        self.assertIn("in the last", out["reason"])
        self.assertLess(out["frames"], 200)

    def test_no_horse_and_no_read(self):
        self.assertEqual(ks.mount(Sim())["result"], "no horse")
        for verb in (ks.mount, ks.dismount, ks.dive):
            self.assertEqual(verb(Sim(ride_read=False))["result"], "no read")
        self.assertEqual(ks.swim(Sim(ride_read=False), 1.0, 1.0)["result"], "no read")

    def test_tools_are_listed_and_dispatched(self):
        names = {t["name"] for t in mcp_playtest.PLAYER_TOOLS}
        for v in ks.VERBS:
            self.assertIn(v, names)


if __name__ == "__main__":
    unittest.main()
