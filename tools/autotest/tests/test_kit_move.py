"""Tests for kit_move.py (shoot, climb, push, jump) against a small simulated game: no game, no bridge. Each test
builds the world the move meets (a ladder, a block, a gap, a target) and checks the result and the reason.
Run: python -I tools/autotest/tests/test_kit_move.py"""
import json
import math
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import kit_move as km  # noqa: E402
import playtest_helpers as ph  # noqa: E402
import mcp_playtest  # noqa: E402


class Sim:
    """A held game: Link moves 0.15 m a frame at full stick along the world yaw, stands on `ground(x, z)` (None: a
    pit, which puts him back at `respawn` and takes 2 life unless he runs off the edge at full stick and it is at most
    `jump_m` wide). A ladder (`ladder`: x, z, bottom, top) holds him when he is within 0.6 m of it: the stick up climbs 0.05 m a
    frame. A block moves after Link leaned on it `lean` frames. The camera (`cam_yaw`, `cam_pitch`, from 1 m over
    Link) is in the state's `view` as the game's clip matrix (right-handed, y up); ZL puts it behind Link, drawing
    (ZR) turns Link to it, and while drawing the `aim_stick` ("right", "left" or None) turns it, the stick's up
    looking down (an inverted aim). A shot: ZR held 30 frames or more and let go spends one seed and, when the target
    `takes` shots and the reticle's line passes within 1 degree of it (4 with `aim`: the nudge), takes one life."""

    def __init__(self, pos=(0.0, 0.0, 0.0), ground=None, ladder=None, actors=None, seeds=5, item_owned=True):
        self.pos = list(pos)
        self.ground = ground or (lambda x, z: 0.0)
        self.ladder = ladder
        self.actors = actors or []
        self.inv = {"PouchData.Item_DekuSeed.StockNum": seeds}
        self.item_owned = item_owned
        self.frame, self.life, self.scene, self.event, self.prompt = 100, 12, "Ydan", False, None
        self.facing = 0.0
        self.respawn = list(pos)
        self.jump_m = 3.0
        self.zr = 0
        self.assigned = None
        self.assist = False
        self.lines = []
        self.lean = 0
        self.lean_needed = 20
        self.block_limit = None
        self.event_on_draw = False
        self.hurt_at = None
        self.no_list = False
        self.refuse_move = False   # every `move` answers no_camera and runs no frame
        self.refused = 0
        self.cam_yaw, self.cam_pitch = 0.0, 0.0
        self.aim_stick = "right"
        self.has_view = True
        self.grabbed = False       # a block moves only after A was held 30 frames at it (prompt "Grab"); a tap climbs
        self.a_held = 0
        self.wrote_yaw = 0         # `face` lines seen (a written yaw; the kit must turn with the stick)
        self.drift = 0.0           # degrees a frame the view drifts while drawing with no stick (a wobble)
        self.dropped = 0           # grabs let go by a frame without A
        self.cam_keep = 0.0        # 0..1: the share of last frame's view turn kept (an eased camera that coasts on)
        self.cam_vel = [0.0, 0.0]

    # --- the bridge ---
    def state(self):
        return {"scene": self.scene, "pos": list(self.pos), "life": self.life, "max_life": 12, "event": self.event,
                "loading": False, "prompt": self.prompt, "inventory": dict(self.inv), "frame": self.frame,
                "facing": round(self.facing, 2), "view": self._view() if self.has_view else None}

    def _eye(self):
        return (self.pos[0], self.pos[1] + 1.0, self.pos[2])

    def _forward(self):
        y, p = math.radians(self.cam_yaw), math.radians(self.cam_pitch)
        return (math.sin(y) * math.cos(p), math.sin(p), math.cos(y) * math.cos(p))

    def _view(self):
        f = self._forward()
        y = math.radians(self.cam_yaw)
        r = (-math.cos(y), 0.0, math.sin(y))              # right-handed: +z ahead has -x on the right
        u = (r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0])
        e = self._eye()
        dot = lambda a, b: sum(a[i] * b[i] for i in range(3))
        sx, sy = 1.0 / math.tan(math.radians(35)), 1.0 / math.tan(math.radians(30))
        clip = [sx * r[0], sx * r[1], sx * r[2], -sx * dot(r, e),
                sy * u[0], sy * u[1], sy * u[2], -sy * dot(u, e),
                0.0, 0.0, 0.0, 0.0,
                f[0], f[1], f[2], -dot(f, e)]
        return {"yaw": round(self.cam_yaw, 2), "pitch": round(self.cam_pitch, 2), "clip": clip, "y_down": False}

    def _look(self, stick):
        x = y = 0.0
        if stick:
            angle, strength = stick
            x, y = math.sin(math.radians(angle)) * strength, math.cos(math.radians(angle)) * strength
        x = 0.0 if abs(x) < 0.1 else x                    # a dead zone
        y = 0.0 if abs(y) < 0.1 else y
        k = self.cam_keep                                 # the turn speed eases in and coasts on after the stick
        self.cam_vel = [k * self.cam_vel[0] + (1 - k) * 1.5 * x, k * self.cam_vel[1] + (1 - k) * 1.0 * y]
        self.cam_yaw = (self.cam_yaw - self.cam_vel[0]) % 360   # right turns right: the yaw goes down (right-handed)
        self.cam_pitch = max(-80.0, min(80.0, self.cam_pitch - self.cam_vel[1]))

    def world(self):
        if self.no_list:
            return {"frame": self.frame, "world": {"actors": [], "why": "no session (solo)"}}
        return {"frame": self.frame, "world": {"frame": self.frame, "actors": [dict(a, pos=list(a["pos"])) for a in self.actors]}}

    def act(self, line):
        self.lines.append(line)
        word = line.split()
        if word[0] == "assign":
            self.assigned = word[1]
        elif word[0] == "face":
            self.wrote_yaw += 1           # a written yaw: no player can do it, and it turns nothing here
        elif word[0] == "aim":
            self.assist = True
        return {"ok": True}

    def step(self, frames=1):
        self._drop_grab()
        self._frames(frames)
        return {"ok": True, "state": self.state()}

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        for _ in range(frames):
            if "ZL" in buttons:
                self.cam_yaw, self.cam_pitch = self.facing, 0.0
            if "B" in buttons and self.zr:
                if self.zr >= 30:
                    self._fire()                          # B fires with ZR still down
                self.zr = -1
            if "Y" in buttons and self.zr:
                self.zr = -1                              # put away: no shot on the let-go
            if "ZR" in buttons and self.zr >= 0:
                self.zr += 1
                if self.zr == 1:
                    self.facing = self.cam_yaw            # the draw turns Link to the camera
                if self.event_on_draw and self.zr == 10:
                    self.event = True
            elif "ZR" not in buttons:
                if self.zr >= 30 and self.assigned != "Boomerang":
                    self._fire()                          # (the boomerang is only lowered)
                self.zr = 0
            look = None
            if self.zr > 0 and rstick and self.aim_stick == "right":
                look = rstick
            if self.zr > 0 and stick and self.aim_stick == "left":
                look, stick = stick, None
            if self.zr > 0 and (look or self.cam_keep):
                self._look(look)
            if self.zr > 0 and not stick and not rstick:
                self.cam_yaw = (self.cam_yaw + self.drift) % 360
            if self.zr > 0:
                stick = None                              # no walking while aiming
            if "A" in buttons:
                self.a_held += 1
                if self.a_held == 30 and self.prompt == "Grab":
                    self.grabbed, self.prompt = True, "Empty"
            else:
                self._let_go_a()
                self._drop_grab()
            if stick:
                self._stick(stick)
            self._frames(1)
        self._let_go_a()   # the pad goes back to nothing after the frames
        return {"ok": True, "state": self.state()}

    def _drop_grab(self):
        if self.grabbed:                                      # a frame without A lets go of the block
            self.grabbed, self.prompt = False, "Grab"
            self.dropped += 1

    def _let_go_a(self):
        if 0 < self.a_held < 30 and self.prompt == "Grab":   # a tap: up onto the block
            self.pos[1] += 1.0
            self.prompt = None
        self.a_held = 0

    def move(self, yaw, strength=1.0, frames=1, check=True):
        if self.refuse_move:
            self.refused += 1
            return {"ok": False, "error": "no_camera", "no_camera": True, "state": self.state()}
        for _ in range(frames):
            self._drop_grab()                                 # `move` presses no button
            self._walk(yaw, strength)
            self._frames(1)
        return {"ok": True, "stick": [0, strength], "state": self.state()}

    # --- the world ---
    def _frames(self, n):
        self.frame += n
        if self.hurt_at is not None and self.frame >= self.hurt_at:
            self.life -= 2
            self.hurt_at = None

    def _fire(self):
        if self.assigned not in ("SlingShot", "Boomerang") or not self.item_owned:
            return
        if self.assigned == "SlingShot":
            n = self.inv["PouchData.Item_DekuSeed.StockNum"]
            if n <= 0:
                return
            self.inv["PouchData.Item_DekuSeed.StockNum"] = n - 1
        f, e = self._forward(), self._eye()
        # The reticle is a little over the middle (km.RETICLE): the shot goes along its line, not the camera's.
        y, p = math.radians(self.cam_yaw), math.radians(self.cam_pitch)
        up = (-math.sin(y) * math.sin(p), math.cos(p), -math.cos(y) * math.sin(p))
        lift = km.RETICLE[1] * math.tan(math.radians(30))
        f = [f[i] + up[i] * lift for i in range(3)]
        for a in self.actors:
            if a.get("takes"):
                d = [a["pos"][i] - e[i] for i in range(3)]
                off = math.degrees(math.acos(max(-1.0, min(1.0, sum(d[i] * f[i] for i in range(3)) /
                                                             (math.hypot(*d) * math.hypot(*f))))))
                if off < (4.0 if self.assist else 1.0):
                    a["life"] -= 1
                    if a["life"] <= 0:
                        a["alive"] = False

    def _on_ladder(self):
        if not self.ladder:
            return False
        x, z, bottom, top = self.ladder
        return math.hypot(self.pos[0] - x, self.pos[2] - z) < 0.6 and bottom - 0.01 <= self.pos[1] <= top + 0.01

    def _stick(self, stick):
        angle, strength = stick
        if self._on_ladder():
            x, z, bottom, top = self.ladder
            dy = 0.05 * strength * (1 if angle == 0 else -1)
            self.pos[1] = max(bottom, min(top, self.pos[1] + dy))
            return
        self._walk((self.cam_yaw - angle) % 360, strength)   # the stick is camera-relative: up = away, right = right

    def _walk(self, yaw, strength):
        if getattr(self, "gap_run", 0.0) > 0.0:   # in the air: the take-off speed and way, whatever the stick
            if strength < 1.0 and getattr(self, "air_needs_stick", False):   # or a stick let go falls short
                self.gap_run = self.jump_m
            yaw, strength = self.air_yaw, 1.0
        self.air_yaw = yaw
        turn = (yaw - self.facing + 180.0) % 360.0 - 180.0
        self.facing = (self.facing + max(-45.0, min(45.0, turn))) % 360   # Link turns toward the stick, 45 a frame
        step = 0.15 * strength
        nx = self.pos[0] + math.sin(math.radians(yaw)) * step
        nz = self.pos[2] + math.cos(math.radians(yaw)) * step
        for a in self.actors:
            if a.get("block") and self.grabbed and math.hypot(nx - a["pos"][0], nz - a["pos"][2]) >= 0.9:
                a["pos"][0] += nx - self.pos[0]              # a pull: the held block comes along
                a["pos"][2] += nz - self.pos[2]
            if a.get("block") and math.hypot(nx - a["pos"][0], nz - a["pos"][2]) < 0.9:
                if not self.grabbed:
                    # The game's grab area: 0.1 m to either side of a face's middle line, the feet 0 to 0.25 m above the
                    # block's base (0.1 m margin). Leaning on with no grab climbs the block.
                    d = (self.pos[0] - a["pos"][0], self.pos[2] - a["pos"][2])
                    up = self.pos[1] - a["pos"][1]
                    self.prompt = "Grab" if min(abs(d[0]), abs(d[1])) <= 0.1 and -0.1 <= up <= 0.35 else None
                    self.leaned = getattr(self, "leaned", 0) + 1
                    if self.leaned > 40:
                        self.pos[1] += 1.0
                    return
                self.lean += 1
                if self.lean < self.lean_needed:
                    return
                if self.block_limit is not None and a["pos"][2] + (nz - self.pos[2]) > self.block_limit:
                    return
                a["pos"][0] += nx - self.pos[0]
                a["pos"][2] += nz - self.pos[2]
        g = self.ground(nx, nz)
        if g is None:
            self.gap_run = getattr(self, "gap_run", 0.0) + step
            if (strength < 1.0 and self.gap_run <= step) or self.gap_run > self.jump_m:   # a walk off drops
                self.pos = list(self.respawn)
                self.life -= 2
                self.gap_run = 0.0
                return
            self.pos = [nx, self.pos[1] + 0.05, nz]   # in the air
            return
        self.gap_run = 0.0
        self.pos = [nx, g, nz]


def eye(life=1, takes=True, pos=(0.0, 3.0, 8.0)):
    return {"id": 7, "name": "Obj_Eye", "kind": "switch", "pos": list(pos), "life": life, "alive": True, "takes": takes}


class Shoot(unittest.TestCase):
    def test_hit_takes_a_seed_and_the_target_life(self):
        g = Sim(actors=[eye()])
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "hit", r)
        self.assertEqual((r["ammo_before"], r["ammo_after"]), (5, 4))
        self.assertIn("assign SlingShot", g.lines)
        self.assertEqual(g.wrote_yaw, 0)             # turned with the stick, no written yaw
        self.assertTrue(r["turn"]["turned"])
        self.assertEqual(r["aim"]["yaw"], 0.0)
        self.assertAlmostEqual(r["aim"]["pitch"], math.degrees(math.atan2(3, 8)), places=1)
        self.assertFalse(r["aim"]["pitch_read"])

    def test_no_answer_says_why_and_lets_the_game_go(self):
        # (a hung bridge: a real client on a socket that takes the calls and never answers a draw)
        import socket
        import threading
        import playtest_client as pc
        sim, srv = Sim(actors=[eye()]), socket.create_server(("127.0.0.1", 0))
        self.addCleanup(srv.close)

        def serve():
            hung = False
            while True:
                try:
                    con, _ = srv.accept()
                except OSError:
                    return
                with con, con.makefile("rb") as lines:
                    for line in lines:
                        m = json.loads(line)
                        hung = hung or (m["cmd"] == "input" and "ZR" in m.get("buttons", ()))
                        if hung:
                            continue
                        r = {"state": sim.state, "dump": sim.state}.get(m["cmd"], dict)()
                        if m["cmd"] == "act":
                            r = sim.act(m["lines"]) or {}
                        elif m["cmd"] == "step":
                            r = sim.step(m["frames"]) or {}
                        elif m["cmd"] == "input":
                            r = sim.input(m.get("stick"), m["buttons"], m["frames"], m.get("rstick")) or {}
                        con.sendall((json.dumps(dict(r, id=m["id"], ok=True)) + "\n").encode())
        threading.Thread(target=serve, daemon=True).start()
        c = pc.Client(srv.getsockname()[1])
        old = km.SHOOT_LATE_S, km.SHOOT_AWAY_S
        km.SHOOT_LATE_S, km.SHOOT_AWAY_S = 0.2, 0.5
        self.addCleanup(lambda: (setattr(km, "SHOOT_LATE_S", old[0]), setattr(km, "SHOOT_AWAY_S", old[1])))
        r = km.shoot(c, "slingshot", at=[0, 1, 5], budget_s=1)
        self.assertEqual((r["result"], r["no_answer"], r["why"]), ("not fired", True, r["reason"]), r)
        self.assertIn("1 s passed", r["why"])
        self.assertIn("connection was closed", r["why"])
        self.assertIsNone(c.sock)
        self.assertIsNone(c.max_wait)

    def test_a_refused_call_ends_the_shot_with_its_reason(self):
        import playtest_client as pc
        g = Sim(actors=[eye()])
        sent = g.input

        def refuse(stick=None, buttons=(), frames=1, rstick=None):
            if list(buttons) == ["ZR"]:
                raise pc.BridgeError({"error": "busy", "message": "a load"})
            return sent(stick, buttons, frames, rstick)
        g.input = refuse
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not fired")
        self.assertIn("busy: a load", r["why"])

    def test_a_cue_times_the_let_go(self):
        g = Sim(actors=[eye()])
        looks = []

        def cue():
            looks.append(g.frame)
            return len(looks) == 6

        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye", cue=cue, delay_frames=12)
        self.assertEqual((r["result"], r["cue"]["seen"], r["cue"]["waited_frames"]), ("hit", True, 10), r)
        g = Sim(actors=[eye()])
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye", cue=lambda: False, cue_frames=20)
        self.assertEqual(r["result"], "not fired", r)
        self.assertIn("did not come", r["reason"])
        self.assertEqual(r["ammo_before"], 5)

    def test_a_shot_that_takes_too_long_is_put_away_and_answered(self):
        for released in (False, True):
            g = Sim(actors=[eye(takes=False)])
            now = [0.0]
            spent = []

            def clock():
                # Time stands still until the chosen point: in the cue wait, or right after the let-go.
                return now[0]

            def cue():
                now[0] = 0.0 if released else 100.0
                return released

            step = g.step

            def slow_step(frames=1):
                out = step(frames)
                if released and g.inv["PouchData.Item_DekuSeed.StockNum"] < 5:
                    now[0] = 100.0
                return out

            g.step = slow_step
            sent = g.input
            g.input = lambda stick=None, buttons=(), frames=1, rstick=None: (
                spent.append(tuple(buttons)), sent(stick, buttons, frames, rstick))[1]
            r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye", cue=cue, budget_s=45, clock=clock)
            self.assertIn("45 s passed", r["reason"], r)
            if released:
                self.assertEqual(r["result"], "fired", r)
                self.assertNotIn(("ZR", "Y"), spent)
            else:
                self.assertEqual(r["result"], "not fired", r)
                self.assertEqual(spent[-1], ("ZR", "Y"))
                self.assertEqual(g.inv["PouchData.Item_DekuSeed.StockNum"], 5)

    def test_miss_when_the_target_does_not_take_it(self):
        g = Sim(actors=[eye(takes=False)])
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "miss", r)
        self.assertIn("5 -> 4", r["reason"])

    def test_no_ammo_is_not_fired_and_runs_no_frame(self):
        g = Sim(actors=[eye()], seeds=0)
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not fired")
        self.assertIn("no ammo", r["reason"])
        self.assertEqual(g.frame, 100)

    def test_ammo_that_does_not_move_is_not_fired(self):
        g = Sim(actors=[eye()], item_owned=False)
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not fired")
        self.assertIn("did not go down", r["reason"])

    def test_a_help_box_while_drawing(self):
        g = Sim(actors=[eye()])
        g.event_on_draw = True
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not fired")
        self.assertIn("help box", r["reason"])

    def test_turns_the_view_with_the_right_stick_and_checks_the_reticle(self):
        g = Sim(actors=[eye(pos=(3.0, 4.0, 7.0))])
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "hit", r)
        self.assertEqual(r["aim"]["stick"], "right")
        self.assertLessEqual(math.hypot(*r["aim"]["error"]), km.AIM_TOL)
        self.assertGreater(abs(r["aim"]["error_start"][1]), 0.1)   # it started well off: the turn did the aim

    def test_aims_a_view_that_eases_in_and_coasts_on(self):
        # The game's aim view keeps turning a few frames after the stick (NEXT13b: the up probe moved the target
        # sideways as much as the right probe did, and the loop stalled 0.11 off). Measures must wait for it.
        # A slow coast (0.93, 0.95 of the speed kept a frame) must not pass for a steady drift (review-12).
        for keep in (0.8, 0.9, 0.93, 0.95, 0.97):
            with self.subTest(keep=keep):
                g = Sim(actors=[eye(pos=(3.0, 4.0, 7.0))])
                g.cam_keep = keep
                r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
                self.assertEqual(r["result"], "hit", r)
                self.assertLessEqual(math.hypot(*r["aim"]["error"]), km.AIM_TOL)
                (ax, ay), (bx, by) = r["aim"]["gains"]
                self.assertLess(abs(bx), 0.2 * abs(ax), r["aim"])   # the up probe learnt no sideways turn

    def test_a_coast_with_a_drift_still_fires_nothing_off_target(self):
        # A coasting view that also drifts: the settle ends on the drift, and the drift-off check still holds.
        g = Sim(actors=[eye()])
        g.cam_keep, g.drift = 0.9, 0.3
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not aimed", r)
        self.assertEqual(g.inv["PouchData.Item_DekuSeed.StockNum"], 5)

    def test_falls_back_to_the_left_stick(self):
        g = Sim(actors=[eye()])
        g.aim_stick = "left"
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "hit", r)
        self.assertEqual(r["aim"]["stick"], "left")

    def test_the_boomerang_is_thrown_with_b(self):
        g = Sim(actors=[eye()])
        r = km.shoot(g, "boomerang", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "hit", r)
        g = Sim(actors=[eye(takes=False)])
        r = km.shoot(g, "boomerang", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not shown", r)     # no ammo count: "fired" would claim too much

    def test_no_stick_turns_the_view_is_not_fired(self):
        g = Sim(actors=[eye()])
        g.aim_stick = None
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not aimed", r)
        self.assertIn("neither stick", r["reason"])
        self.assertEqual(g.inv["PouchData.Item_DekuSeed.StockNum"], 5)   # put away with Y, no seed spent

    def test_no_view_is_not_fired(self):
        g = Sim(actors=[eye()])
        g.has_view = False
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not aimed", r)
        self.assertIn("no camera view", r["reason"])
        self.assertEqual(g.inv["PouchData.Item_DekuSeed.StockNum"], 5)

    def test_on_screen_projects_and_flips_y_down(self):
        g = Sim()
        v = g._view()
        x, y = km.on_screen(v, (0.0, 1.0, 5.0))
        self.assertAlmostEqual(x, 0.0)
        self.assertAlmostEqual(y, 0.0)
        x, y = km.on_screen(v, (-1.0, 2.0, 5.0))         # -x is the right of a +z view (right-handed), up is up
        self.assertGreater(x, 0.0)
        self.assertGreater(y, 0.0)
        self.assertLess(km.on_screen(dict(v, y_down=True), (-1.0, 2.0, 5.0))[1], 0.0)
        self.assertIsNone(km.on_screen(v, (0.0, 1.0, -5.0)))   # behind
        self.assertIsNone(km.on_screen(None, (0.0, 1.0, 5.0)))

    def test_turns_link_with_the_stick_from_behind_and_writes_no_yaw(self):
        g = Sim(actors=[eye()])
        g.facing = 200.0
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "hit", r)
        self.assertEqual(g.wrote_yaw, 0)
        self.assertGreater(r["turn"]["rounds"], 1)
        self.assertLess(r["turn"]["moved_m"], 0.5)

    def test_faces_the_target_closely_before_the_lock_on(self):
        g = Sim(actors=[eye()])
        g.facing = 60.0
        walk, calls = g._walk, [0]

        def skewed(yaw, strength):                    # the first push leaves Link 7 degrees off (inside TURN_TOL)
            walk(yaw, strength)
            calls[0] += 1
            if calls[0] <= 2:
                g.facing = (g.facing + 7.0) % 360
        g._walk = skewed
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "hit", r)
        self.assertTrue(r["turn"]["turned"])
        self.assertGreater(abs(r["turn"]["off"]), ph.LOCK_TOL)     # the coarse turn stopped 7 off ...
        self.assertTrue(r["lock_turn"]["turned"], r["lock_turn"])  # ... and the lock turn closed it before ZL
        self.assertLessEqual(abs(r["lock_turn"]["off"]), ph.LOCK_TOL)
        self.assertGreater(r["lock_turn"]["frames"], 0)
        self.assertEqual(g.wrote_yaw, 0)

    def test_a_lock_turn_that_does_not_close_still_fires(self):
        g = Sim(actors=[eye()])
        g.facing = 60.0
        walk = g._walk

        def skewed(yaw, strength):                    # every push leaves Link 7 degrees off
            walk(yaw, strength)
            g.facing = (g.facing + 7.0) % 360
        g._walk = skewed
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertFalse(r["lock_turn"]["turned"])
        self.assertEqual(r["lock_turn"]["rounds"], ph.LOCK_ROUNDS)
        self.assertNotEqual(r["result"], "not fired", r)
        self.assertEqual(g.inv["PouchData.Item_DekuSeed.StockNum"], 4)

    def test_no_lock_turn_when_already_facing_it(self):
        g = Sim(actors=[eye()])
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual((r["lock_turn"]["frames"], r["lock_turn"]["rounds"]), (0, 0))

    def test_a_turn_that_never_comes_is_not_fired(self):
        g = Sim(actors=[eye()])
        g.facing = 180.0
        g._walk = lambda yaw, strength: None          # the stick turns nothing (a cut-scene, a held pose)
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not fired", r)
        self.assertIn("the turn: still", r["reason"])
        self.assertEqual(g.wrote_yaw, 0)
        self.assertEqual(g.inv["PouchData.Item_DekuSeed.StockNum"], 5)

    def test_a_view_that_drifts_off_before_the_let_go_is_not_fired(self):
        g = Sim(actors=[eye()])
        g.drift = 0.3                                 # 9 degrees over the 30-frame hold
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not aimed", r)
        self.assertIn("drifted off before the let-go", r["reason"])
        self.assertEqual(g.inv["PouchData.Item_DekuSeed.StockNum"], 5)
        self.assertEqual(g.actors[0]["life"], 1)

    def test_assist_adds_the_aim_line(self):
        g = Sim(actors=[eye(pos=(4.0, 3.0, 8.0))])
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye", assist=True)
        self.assertIn("aim 4.00 3.00 8.00", g.lines)
        self.assertEqual(r["result"], "hit")

    def test_a_point_target_is_only_fired(self):
        g = Sim()
        r = km.shoot(g, "slingshot", at=[0, 1, 5])
        self.assertEqual(r["result"], "fired")
        self.assertEqual(r["ammo_after"], 4)

    def test_a_scene_change_after_a_point_shot_is_reported(self):
        g = Sim()
        orig = g.step
        g.step = lambda frames=1: (setattr(g, "scene", "Spot04") if g.frame > 200 else None, orig(frames))[1]
        r = km.shoot(g, "slingshot", at=[0, 1, 5])
        self.assertEqual(r["result"], "fired", r)
        self.assertIn("scene changed", r["reason"])
        self.assertIn("not judged", r["reason"])

    def test_no_list_and_gone_and_bad_args(self):
        g = Sim(actors=[eye()])
        g.no_list = True
        r = km.shoot(g, "slingshot", ident=7, name="Obj_Eye")
        self.assertEqual(r["result"], "not fired")
        self.assertIn("no world list", r["reason"])
        g = Sim(actors=[eye()])
        self.assertEqual(km.shoot(g, "slingshot", ident=7, name="Enemy_Other")["reason"], "gone")
        self.assertEqual(km.shoot(g, "slingshot", ident=99)["reason"], "gone")
        with self.assertRaises(ValueError):
            km.shoot(g, "harp", ident=7)
        with self.assertRaises(ValueError):
            km.shoot(g, "slingshot")
        with self.assertRaises(ValueError):
            km.shoot(g, "slingshot", ident=7, at=[1, 2, 3])

    def test_tilt_holds_the_stick_with_zr(self):
        g = Sim(actors=[eye()])
        calls = []
        orig = g.input
        g.input = lambda stick=None, buttons=(), frames=1, rstick=None: (calls.append((stick, list(buttons), frames)),
                                                                         orig(stick, buttons, frames, rstick))[1]
        km.shoot(g, "slingshot", ident=7, name="Obj_Eye", tilt_frames=-6)
        self.assertIn(([180, 1.0], ["ZR"], 6), calls)


class BallSim(Sim):
    """The held game with one rally ball: it flies at Link 0.5 m a frame; a sword press (Y) with the ball within
    `sword_m` turns it back; one that reaches him takes 2 life."""

    def __init__(self, sword_m=4.0, aim_x=0.0, returns=1, **kw):
        super().__init__(**kw)
        self.sword_m, self.aim_x, self.presses = sword_m, aim_x, 0
        self.ball = None
        self.balls_left = returns
        self.actors = [{"id": 1, "name": "Enemy_Boss", "kind": "enemy", "pos": [0.0, 1.0, 20.0], "life": 10, "alive": True}]

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        if "Y" in buttons:
            self.presses += 1
            b = self.ball
            if b and math.dist(b["pos"], (self.pos[0], 1.0, self.pos[2])) <= self.sword_m:
                b["vel"] = [-v for v in b["vel"]]
        return super().input(stick, buttons, frames, rstick)

    def _frames(self, n):
        for _ in range(n):
            self.frame += 1
            b = self.ball
            if b is None:
                if self.balls_left and self.frame % 10 == 0:
                    self.balls_left -= 1
                    self.ball = {"pos": [self.aim_x, 1.0, 18.0], "vel": [0.0, 0.0, -0.5]}
                continue
            b["pos"] = [p + v for p, v in zip(b["pos"], b["vel"])]
            at_link = math.dist(b["pos"], (self.pos[0], 1.0, self.pos[2])) <= 0.5
            if at_link:
                self.life -= 2
            if at_link or not -10 < b["pos"][2] < 19:
                self.ball = None

    def world(self):
        actors = [dict(a, pos=list(a["pos"])) for a in self.actors]
        if self.ball:
            actors.append({"id": 2, "name": "DungeonBossGanondrof_Bullet_LightBall", "kind": "other",
                           "pos": list(self.ball["pos"])})
        return {"frame": self.frame, "world": {"frame": self.frame, "actors": actors}}


class ReturnBalls(unittest.TestCase):
    def test_when_a_ball_is_in_reach(self):
        link = (0.0, 0.0, 0.0)
        # straight at his chest from 12 m at 0.5 m a frame: 2.5 m reach after 19 frames
        self.assertAlmostEqual(km.ball_eta((0.0, 1.0, 12.0), (0.0, 0.0, -0.5), link, reach_m=2.5), 19.0)
        self.assertEqual(km.ball_eta((0.0, 1.0, 2.0), (0.0, 0.0, -0.5), link), 0.0)
        self.assertIsNone(km.ball_eta((0.0, 1.0, 12.0), (0.0, 0.0, 0.5), link))    # going away
        self.assertIsNone(km.ball_eta((4.0, 1.0, 12.0), (0.0, 0.0, -0.5), link))   # another player's: passes 4 m off
        self.assertIsNone(km.ball_eta((0.0, 1.0, 12.0), (0.0, 0.0, 0.0), link))    # standing

    def test_returns_the_next_balls_with_the_button(self):
        g = BallSim(returns=2)
        r = km.return_balls(g, 1, "Enemy_Boss", count=2, lead_frames=2)
        self.assertEqual((r["result"], r["returned"], r["missed"], r["hit"]), ("done", 2, 0, 0), r)
        self.assertEqual(g.presses, 2)
        self.assertEqual(g.wrote_yaw, 0)
        self.assertLessEqual(r["balls"][0]["swing_distance_m"], 4.0, r)

    def test_a_swing_too_early_counts_as_hit(self):
        g = BallSim(sword_m=1.0)
        r = km.return_balls(g, 1, "Enemy_Boss", lead_frames=8)
        self.assertEqual((r["result"], r["hit"], r["returned"]), ("done", 1, 0), r)

    def test_another_players_ball_is_left_and_the_time_ends_it(self):
        g = BallSim(aim_x=8.0)
        r = km.return_balls(g, 1, "Enemy_Boss", max_frames=80)
        self.assertEqual((r["result"], r["balls"], g.presses), ("time", [], 0), r)

    def test_he_turns_again_to_a_boss_that_moved_and_names_the_shots(self):
        g = BallSim(returns=1, aim_x=8.0)          # (another player's ball; the lane's Ganondorf, 12-23)
        frames = g._frames

        def move(n):
            frames(n)
            if g.frame > 150:
                g.actors[0]["pos"] = [-20.0, 1.0, 0.0]
        g._frames = move
        r = km.return_balls(g, 1, "Enemy_Boss", max_frames=400)
        self.assertEqual((r["result"], r["balls"]), ("time", []), r)
        self.assertEqual(r["shots"]["DungeonBossGanondrof_Bullet_LightBall"][0], 1, r)
        self.assertLess(abs((g.facing + 90 + 180) % 360 - 180), 15, g.facing)

    def test_a_turn_that_does_not_take_is_tried_again_and_does_not_end_it(self):
        g = BallSim(returns=0)
        g.facing = 100.0
        move, still = g.move, g.frame + 60         # Link lies on the floor: the stick turns nothing for 60 frames

        def down(yaw, *a, **k):
            was = g.facing
            r = move(yaw, *a, **k)
            if g.frame < still:
                g.facing = was
            elif not g.balls_left and g.ball is None and not g.presses:
                g.balls_left = 1
            return r
        g.move = down
        r = km.return_balls(g, 1, "Enemy_Boss", lead_frames=2, max_frames=600)
        self.assertEqual((r["result"], r["returned"]), ("done", 1), r)
        self.assertGreaterEqual(r["turns_failed"], 1, r)
        self.assertLess(abs(g.facing), 11, r)

    def test_a_ball_just_seen_is_met_before_any_turn(self):
        g = BallSim(returns=0)
        g.facing = 100.0
        g.ball = {"pos": [0.0, 1.0, 6.0], "vel": [0.0, 0.0, -0.5]}   # in reach in 7 frames: no time for pushes
        r = km.return_balls(g, 1, "Enemy_Boss", lead_frames=2)
        self.assertEqual((r["result"], r["returned"]), ("done", 1), r)
        self.assertEqual(r["balls"][0]["faced"], False, r)


class LiveBallSim(BallSim):
    """BallSim on a bridge: `resume` lets it run 60 frames a second of its own clock until `pause`; a held read costs
    `held_s` and a state from the running game 5 ms. The ball comes after `ball_at` frames at 0.3 m a frame."""

    def __init__(self, ball_at=1200, held_s=0.4, **kw):
        super().__init__(returns=0, **kw)
        self.part = 0.0
        self.ball_at, self.held_s, self.now, self.running, self.calls = self.frame + ball_at, held_s, 0.0, False, []

        self.again = None                                             # frames from a swing to the next ball
        self.cut_at = None                                            # a frame at which something else hurts Link

    def clock(self):
        return self.now

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        if "Y" in buttons and self.again:
            self.ball_at = self.frame + self.again
        return super().input(stick, buttons, frames, rstick)

    def sleep(self, s):
        self.now += s
        if self.running:
            self.part += s * 60
            n = int(self.part)
            self.part -= n
            self._frames(n)

    def _frames(self, n):
        for _ in range(n):
            if self.frame + 1 == self.cut_at:
                self.life -= 2
            if self.frame + 1 == self.ball_at:
                self.ball = {"pos": [0.0, 1.0, 18.0], "vel": [0.0, 0.0, -0.3]}
            super()._frames(1)

    def resume(self):
        self.running = True

    def pause(self):
        self.running = False

    def state(self):
        self.sleep(0.005 if self.running else self.held_s)
        return dict(super().state(), world={"other_count": 3 + (self.ball is not None)})

    def world(self):
        self.calls.append(("world", self.frame))
        self.running = False
        self.sleep(self.held_s)
        r = super().world()
        r["world"]["other_count"] = 3 + (self.ball is not None)
        return dict(r, state=Sim.state(self))

    def step(self, frames=1):
        self.running = False
        self.calls.append(("step", frames))
        self.now += frames / 60.0
        self._frames(frames)
        return {"ok": True}


class ReturnBallsLive(unittest.TestCase):
    def test_the_game_runs_at_speed_until_a_ball_comes(self):
        g = LiveBallSim()
        r = km.return_balls(g, 1, "Enemy_Boss", lead_frames=2, clock=g.clock, sleep=g.sleep)
        self.assertEqual((r["result"], r["returned"]), ("done", 1), r)
        self.assertGreaterEqual(r["waited"]["fps"], 30, r)
        self.assertGreater(r["waited"]["frames"], 1000, r)
        before = [c for c in g.calls if c[0] == "world" and c[1] < g.ball_at]
        self.assertLess(len(before), 25, before)                      # 20 s of waiting: about a look a second
        self.assertEqual([c for c in g.calls if c[0] == "step"][-1][1], km.BALL_WATCH_LOOK)
        self.assertLess(sum(c == ("step", 1) for c in g.calls), 8, g.calls)
        self.assertFalse(g.running)                                   # held again at the end

    def test_the_next_ball_soon_after_a_judged_one_is_seen(self):
        g = LiveBallSim(ball_at=300)
        g.again = 75                                                  # about 60 frames after the first is judged
        r = km.return_balls(g, 1, "Enemy_Boss", count=2, lead_frames=2, clock=g.clock, sleep=g.sleep)
        self.assertEqual((r["result"], r["returned"]), ("done", 2), r)
        self.assertGreaterEqual(r["waited"]["fps"], 30, r)
        self.assertEqual(r["waited"]["life_lost"], 0, r)

    def test_life_lost_in_the_wait_is_in_the_answer(self):
        g = LiveBallSim(ball_at=10 ** 6)
        g.cut_at = 300
        r = km.return_balls(g, 1, "Enemy_Boss", budget_s=10, clock=g.clock, sleep=g.sleep)
        self.assertEqual((r["result"], r["balls"], r["waited"]["life_lost"]), ("time", [], 2), r)

    def test_the_time_limit_holds_the_game_again(self):
        g = LiveBallSim(ball_at=10 ** 6)
        r = km.return_balls(g, 1, "Enemy_Boss", budget_s=10, clock=g.clock, sleep=g.sleep)
        self.assertEqual((r["result"], g.running), ("time", False), r)
        self.assertGreaterEqual(r["waited"]["fps"], 30, r)
        self.assertLess(g.now, 12)


class Climb(unittest.TestCase):
    def test_turns_to_the_wall_with_the_stick_and_writes_no_yaw(self):
        g = Sim(ladder=(0.0, 0.0, 0.0, 6.0))
        g.facing = 180.0                                   # back to the wall at +z
        r = km.climb(g, up=True, to_y=4.0, face=[0.0, 1.0])
        self.assertEqual(r["result"], "arrived", r)
        self.assertTrue(r["turn"]["turned"], r)
        self.assertGreater(r["turn"]["rounds"], 0)
        self.assertEqual(g.wrote_yaw, 0)

    def test_up_to_a_height(self):
        g = Sim(ladder=(0.0, 0.0, 0.0, 6.0))
        r = km.climb(g, up=True, to_y=4.0)
        self.assertEqual(r["result"], "arrived", r)
        self.assertGreaterEqual(r["pos"][1], 3.9)

    def test_up_to_the_top_without_a_height(self):
        g = Sim(ladder=(0.0, 0.0, 0.0, 2.0))
        r = km.climb(g)
        self.assertEqual(r["result"], "stopped", r)
        self.assertIn("top", r["reason"])

    def test_the_top_ledge_stops_without_walking_on(self):
        g = Sim(ladder=(0.0, 0.0, 0.0, 2.0))
        orig = g._stick
        top = []

        def stick(s):
            if g.pos[1] >= 2.0 - 1e-9:      # at the top the stick walks Link onto the ledge
                top.append(1)
                g.pos[2] += 0.1
                return
            orig(s)
        g._stick = stick
        r = km.climb(g)
        self.assertEqual(r["result"], "stopped", r)
        self.assertLessEqual(len(top), 2 * km.CHUNK, r)

    def test_down(self):
        g = Sim(pos=(0.0, 5.0, 0.0), ladder=(0.0, 0.0, 0.0, 5.0))
        r = km.climb(g, up=False, to_y=1.0)
        self.assertEqual(r["result"], "arrived", r)

    def test_not_on_a_ladder_walks_across(self):
        g = Sim()
        r = km.climb(g, to_y=3.0)
        self.assertEqual(r["result"], "not climbing", r)
        self.assertIn("walking", r["reason"])

    def test_stuck_when_nothing_moves(self):
        g = Sim(ladder=(0.0, 0.0, 0.0, 0.0))     # a ladder with no height: the stick does nothing
        r = km.climb(g, to_y=3.0)
        self.assertEqual(r["result"], "stuck", r)
        self.assertIn("never climbed", r["reason"])

    def test_hurt_stops_it(self):
        g = Sim(ladder=(0.0, 0.0, 0.0, 9.0))
        g.hurt_at = 120
        r = km.climb(g, to_y=8.0)
        self.assertEqual(r["result"], "hurt", r)

    def test_already_there(self):
        g = Sim(pos=(0.0, 5.0, 0.0))
        self.assertEqual(km.climb(g, to_y=4.0)["result"], "arrived")
        self.assertEqual(g.frame, 100)


def block(pos=(0.0, 0.0, 3.0)):
    return {"id": 3, "name": "Obj_PushBlock", "kind": "other", "pos": list(pos), "alive": True, "block": True}


class Push(unittest.TestCase):
    def test_pushes_the_distance(self):
        g = Sim(actors=[block()])
        r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        self.assertEqual(r["result"], "pushed", r)
        self.assertGreaterEqual(r["moved_m"], 1.85)
        self.assertEqual(r["yaw"], 0.0)

    def test_stuck_when_the_block_is_blocked(self):
        g = Sim(actors=[block()])
        g.block_limit = 3.5
        r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        self.assertEqual(r["result"], "stuck", r)
        self.assertIn("did not move", r["reason"])

    def test_a_refused_move_stops_it(self):
        g = Sim(actors=[block()])
        walk = km.pc.walk_to

        def walk_then_refuse(*a, **k):
            r = walk(*a, **k)
            g.facing = (g.facing + 180.0) % 360         # back to the block: the turn needs the stick
            g.refuse_move = True
            return r
        km.pc.walk_to = walk_then_refuse
        try:
            r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        finally:
            km.pc.walk_to = walk
        self.assertEqual(r["result"], "stopped", r)
        self.assertEqual(r["reason"], "the turn to the block: move refused: no_camera")
        self.assertEqual(g.refused, 1)
        frames_before = r["frames"]
        self.assertEqual(r["moved_m"], 0.0)
        self.assertEqual(g.frame - 100, frames_before)    # only frames that ran are counted

    def test_an_event_on_the_walk_is_not_grabbed_over(self):
        g = Sim(actors=[block()])
        walk = km.pc.walk_to

        def walk_into_event(*a, **k):
            return dict(walk(*a, **k), arrived=False, reason="event")
        km.pc.walk_to = walk_into_event
        try:
            r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        finally:
            km.pc.walk_to = walk
        self.assertEqual(r["result"], "not reached", r)
        self.assertEqual(r["moved_m"], 0.0)

    def test_holds_a_to_grab_before_the_stick(self):
        g = Sim(actors=[block()])
        r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        self.assertEqual(r["result"], "pushed", r)
        self.assertEqual((r["grab"]["prompt"], r["grab"]["held"], r["grab"]["after"]), ("Grab", True, "Empty"))
        self.assertEqual(g.pos[1], 0.0)   # not climbed onto it
        self.assertEqual(g.dropped, 1)    # A held through the push: let go once, at the end
        self.assertFalse(g.grabbed)

    def test_input_order_a_then_a_with_the_stick(self):
        # The by-hand order: A alone GRAB_FRAMES, then A with the stick toward the block, never the stick alone.
        g = Sim(actors=[block()])
        g.cam_yaw = 30.0                  # a camera not along the push: the stick must be turned for it
        calls, orig_input, orig_move = [], g.input, g.move

        def rec_input(stick=None, buttons=(), frames=1, rstick=None):
            calls.append(("input", stick and [round(stick[0], 1), round(stick[1], 2)], sorted(buttons), frames))
            return orig_input(stick, buttons, frames, rstick)

        def rec_move(yaw, strength=1.0, frames=1, check=True):
            calls.append(("move", round(yaw, 1), strength, frames))
            return orig_move(yaw, strength, frames, check)
        g.input, g.move = rec_input, rec_move
        r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        self.assertEqual(r["result"], "pushed", r)
        grab = next(i for i, c in enumerate(calls) if c[0] == "input" and c[2] == ["A"])
        self.assertEqual(calls[grab], ("input", None, ["A"], km.GRAB_FRAMES))
        after = calls[grab + 1:]
        self.assertTrue(after)
        for c in after:
            self.assertEqual(c[0], "input", calls)            # no `move`: it would let go of A
            self.assertEqual(c[2], ["A"], c)
            self.assertEqual(c[1], [30.0, 1.0], c)            # world yaw 0 with the camera at 30: 30 to the right

    def test_without_the_grab_the_block_does_not_move(self):
        g = Sim(actors=[block()])
        orig = g.input
        g.input = lambda stick=None, buttons=(), frames=1, rstick=None: orig(stick, [b for b in buttons if b != "A"],
                                                                             frames, rstick)
        r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        self.assertEqual(r["result"], "not grabbed", r)
        self.assertEqual(r["moved_m"], 0.0)

    def test_a_tap_climbs_onto_it_and_is_reported(self):
        g = Sim(actors=[block()])
        orig = g.input
        g.input = lambda stick=None, buttons=(), frames=1, rstick=None: orig(stick, buttons, min(frames, 4), rstick)
        r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        self.assertEqual(r["result"], "not grabbed", r)
        self.assertIn("climbed onto the block", r["reason"])

    def test_no_prompt_presses_nothing_and_does_not_climb(self):
        g = Sim(actors=[block(pos=(0.0, 0.6, 3.0))])         # its base is above his feet: the game offers no grab
        r = km.push(g, 3, 2.0, name="Obj_PushBlock")
        self.assertEqual(r["result"], "no prompt", r)
        self.assertFalse(r["grab"]["held"])
        self.assertIn("0 to 0.25 m above the base", r["reason"])
        self.assertEqual((g.pos[1], r["moved_m"]), (0.0, 0.0))

    def test_steps_onto_the_middle_line_of_the_face(self):
        # The walk may end 0.3 m to the side; the game offers Grab only within 0.1 m of the middle.
        for x in (0.28, -0.28):
            g = Sim(pos=(x, 0.0, 1.8), actors=[block()])
            r = km.push(g, 3, 1.0, name="Obj_PushBlock")
            self.assertEqual(r["result"], "pushed", r)
            self.assertLessEqual(abs(r["grab"]["side_m"]), 0.1)

    def test_pulls_steps_toward_him(self):
        g = Sim(actors=[block()])
        r = km.push(g, 3, name="Obj_PushBlock", pull=True, steps=2)
        self.assertEqual(r["result"], "pulled", r)
        self.assertEqual(r["yaw"], 180.0)
        self.assertGreaterEqual(r["moved_m"], 1.35)
        self.assertLess(r["block"]["to"][2], 1.7)

    def test_no_yaw_takes_the_nearest_face(self):
        g = Sim(pos=(0.5, 0.0, 0.0), actors=[block()])
        self.assertEqual(km.push(g, 3, 1.0)["yaw"], 0.0)

    def test_interact_with_creeps_into_the_prompt(self):
        g = Sim(actors=[block()])
        r = ph.interact_with(g, 3, "Obj_PushBlock", near_m=1.2)
        self.assertTrue(r["pressed"], r)
        self.assertGreater(r["crept"], 0)

    def test_no_list_and_gone(self):
        g = Sim(actors=[block()])
        g.no_list = True
        self.assertIn("no world list", km.push(g, 3, 1.0)["reason"])
        g = Sim(actors=[block()])
        self.assertEqual(km.push(g, 4, 1.0)["result"], "gone")


class Jump(unittest.TestCase):
    def gap(self, width):
        return lambda x, z: None if 5.0 < z < 5.0 + width else 0.0

    def test_runs_across_a_gap(self):
        g = Sim(ground=self.gap(2.0))
        r = km.jump(g, 0.0, 10.0, land_y=0.0)
        self.assertEqual(r["result"], "landed", r)
        self.assertTrue(r["airborne"])

    def test_too_wide_is_respawned(self):
        g = Sim(ground=self.gap(6.0))
        r = km.jump(g, 0.0, 14.0, land_y=0.0)
        self.assertEqual(r["result"], "respawned", r)

    def test_fell_below_the_landing(self):
        g = Sim(ground=lambda x, z: 0.0 if z < 5 else -3.0)
        r = km.jump(g, 0.0, 10.0, land_y=0.0)
        self.assertEqual(r["result"], "fell", r)

    def test_a_refused_move_stops_it(self):
        g = Sim(ground=self.gap(2.0))
        g.refuse_move = True
        r = km.jump(g, 0.0, 10.0, land_y=0.0)
        self.assertEqual(r["result"], "stopped", r)
        self.assertEqual(r["reason"], "move refused: no_camera")
        self.assertEqual(r["frames"], 0)
        self.assertEqual(g.refused, 1)

    def test_one_steady_look_in_the_air_is_not_a_landing(self):
        g = Sim(pos=(0.0, 0.0, 9.8))
        ys = iter([0.0, 0.5, 0.5, 0.2, 0.0, 0.0, 0.0, 0.0])
        orig = g.state
        g.state = lambda: dict(orig(), pos=[g.pos[0], next(ys, 0.0), g.pos[2]])
        g.move = lambda yaw, strength=1.0, frames=1, check=True: (g._frames(frames), {"ok": True})[1]
        r = km.jump(g, 0.0, 10.0, land_y=0.0)
        self.assertEqual(r["result"], "landed", r)
        self.assertGreaterEqual(len(r["trace"]), 6, r)

    def test_lets_go_of_the_stick_at_the_point(self):
        # The lane run: Link came down 0.05 m from the point, but the stick stayed at full until the second steady look,
        # so he ran 1.5 m past it and was called stuck. Near the point on the ground the stick lets go.
        g = Sim(pos=(0.0, 7.0, 0.0), ground=lambda x, z: 7.0 if z < 5.0 else (None if z < 6.2 else 0.0))
        r = km.jump(g, 0.0, 6.5, land_y=0.0)
        self.assertEqual(r["result"], "landed", r)
        self.assertTrue(r["airborne"])
        self.assertLessEqual(abs(r["pos"][2] - 6.5), 0.6, r)
        down = next(f for f, _x, y, _z in r["trace"] if y == 0.0)
        self.assertLessEqual(r["frames"] - down, 8, r)   # the landing is called within 8 frames of the touch down

    def test_keeps_the_stick_over_the_gap_for_a_point_near_the_far_edge(self):
        # Review: the point 0.3 m past the far edge is within tolerance while Link is still over the gap. A game that
        # does not keep his speed with the stick at 0 would drop him in; the stick lets go only on the ground.
        g = Sim(pos=(0.0, 7.0, 0.0), ground=lambda x, z: 7.0 if z < 5.0 else (None if z < 6.2 else 0.0))
        g.air_needs_stick = True
        r = km.jump(g, 0.0, 6.5, land_y=0.0)
        self.assertEqual(r["result"], "landed", r)
        self.assertLessEqual(abs(r["pos"][2] - 6.5), 0.6, r)

    def test_a_long_fall_past_the_point_is_not_stuck(self):
        # The lane run: off a 5 m ledge Link flew over the point and fell on past it for more than 4 looks; the stuck
        # count ran in the air and called it stuck before he was down. In the air nothing counts as stuck.
        g = Sim(pos=(0.0, 5.0, 0.0), ground=lambda x, z: 5.0 if z < 1.0 else 0.0)
        orig, fall = g._walk, {"yaw": None}

        def walk(yaw, strength):
            if fall["yaw"] is not None:   # falling: 0.15 m down and 0.1 m on along the take-off way each frame
                y = max(0.0, g.pos[1] - 0.15)
                g.pos = [g.pos[0] + math.sin(math.radians(fall["yaw"])) * 0.1, y,
                         g.pos[2] + math.cos(math.radians(fall["yaw"])) * 0.1]
                if y == 0.0:
                    fall["yaw"] = None
                return
            y0 = g.pos[1]
            orig(yaw, strength)
            if y0 - g.pos[1] > 1.0:
                g.pos[1], fall["yaw"] = y0, yaw
        g._walk = walk
        r = km.jump(g, 0.0, 1.3, land_y=0.0)
        self.assertEqual(r["result"], "landed", r)
        self.assertTrue(r["airborne"])
        self.assertLessEqual(abs(r["pos"][2] - 1.3), 0.6, r)
        self.assertGreater(max(z for _f, _x, _y, z in r["trace"]), 1.3 + 0.6 + 1.0, r)   # he did land well past it

    def test_stuck_at_a_wall(self):
        g = Sim()
        orig = g._walk
        g._walk = lambda yaw, strength: orig(yaw, strength) if g.pos[2] < 2.0 else None
        r = km.jump(g, 0.0, 10.0)
        self.assertEqual(r["result"], "stuck", r)


class Angles(unittest.TestCase):
    def test_aim_angles_and_ammo(self):
        self.assertEqual(km.aim_angles([0, 0, 0], [5, 0, 0]), (90.0, 0.0))
        self.assertEqual(km.aim_angles([0, 0, 0], [0, 5, 0])[1], 90.0)
        self.assertEqual(km.aim_angles([0, 2, 0], [0, 0, -2])[0], 180.0)
        self.assertEqual(km.ammo_of({"inventory": {"PouchData.Item_Arrow.StockNum": 9}}, "Item_Arrow"), 9)
        self.assertEqual(km.ammo_of({"inventory": {"x": 1}}, "Item_Arrow"), 0)
        self.assertIsNone(km.ammo_of({}, "Item_Arrow"))
        bow_ammo = km.ITEMS["bow"][1]  # (the save's pouch holds Item_Arrow_Normal)
        self.assertEqual(km.ammo_of({"inventory": {"PouchData.Item_Arrow_Normal.StockNum": 30}}, bow_ammo), 30)
        self.assertEqual(km.ammo_of({"inventory": {"Item_Arrow_Normal": 30}}, bow_ammo), 30)
        self.assertIsNone(km.ammo_of({"inventory": {"x": 1}}, None))


class Mcp(unittest.TestCase):
    def game(self, sim):
        g = mcp_playtest.Game.__new__(mcp_playtest.Game)
        g.client, g.recorder, g.last_look = sim, None, None
        return g

    def test_the_tools_are_listed_and_routed(self):
        names = [t["name"] for t in mcp_playtest.PLAYER_TOOLS]
        for verb in km.VERBS:
            self.assertIn(verb, names)
        g = self.game(Sim(actors=[eye()]))
        out = g._call("shoot", {"item": "slingshot", "id": 7, "name": "Obj_Eye"})
        self.assertEqual(out["result"], "hit")
        self.assertIn("look", out)
        out = g._call("climb", {"to_y": 1.0})
        self.assertEqual(out["result"], "not climbing")
        out = g._call("jump", {"x": 0, "z": 1})
        self.assertEqual(out["result"], "landed")
        out = g._call("push", {"id": 7, "name": "Obj_Eye", "distance_m": 1})
        self.assertEqual(out["result"], "no prompt")   # (an eye is no block: nothing to grab)

    def test_press_gives_a_key_without_buttons(self):
        class C:
            def key(self, name):
                return {"key": name, "vk": 1, "taken": name == "F1", "longshot": "none"}

            def step(self, frames):
                return {"frame": 100 + frames}
        g = self.game(C())
        self.assertEqual(g._call("press", {"key": "F1"}), {"frame": 102, "key": "F1", "taken": True})
        self.assertIn("`menu` window", g._call("press", {"key": "F5"})["note"])
        with self.assertRaises(ValueError):
            g._call("press", {"key": "F1", "buttons": ["A"]})
        self.assertEqual(mcp_playtest.act_line("menu", {"page": "window"}), "menu window")

    def test_bad_arguments_are_refused(self):
        g = self.game(Sim(actors=[eye()]))
        for name, args in (("shoot", {"item": "slingshot", "at": [1, 2]}), ("push", {"distance_m": 1}),
                           ("jump", {"x": "far", "z": 1}), ("climb", {"max_frames": 99999})):
            with self.assertRaises(ValueError, msg=name):
                g._call(name, args)


class AimLook(unittest.TestCase):
    def test_the_view_in_an_input_reply_is_not_asked_for_again(self):
        """Each look at a held game costs time: aiming reads the state that `input` already returned."""
        class Game:
            asked = 0
            view = {"clip": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0]}

            def state(self):
                self.asked += 1
                return {"view": self.view}

            def input(self, *args, **kw):
                return {"ok": True, "state": {"view": self.view}}
        g = Game()
        out = {"frames": 0}
        km._settle(g, [0.0, 0.0, 5.0], out, (0.0, 0.0))
        self.assertGreater(out["frames"], 0)
        self.assertEqual(g.asked, 0)
        g.input = lambda *a, **k: {"ok": True}   # an older module: no state in the reply
        km._settle(g, [0.0, 0.0, 5.0], out, (0.0, 0.0))
        self.assertGreater(g.asked, 0)

    def test_a_view_read_twice_while_it_coasts_is_not_taken_for_still(self):
        """The renderer may not have finished the new frame: the reply repeats the last view once, then goes on."""
        moves = [0.10, 0.05, 0.0, 0.0375, 0.00625, 0.003, 0.0015] + [0.0] * 60   # the third look repeats the second

        class Game:
            x = 0.0

            def input(self, *args, **kw):
                self.x += moves.pop(0)
                return {"ok": True, "state": {"view": {"clip": [1, 0, 0, self.x, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]}}}
        g = Game()
        out = {"frames": 0}
        _, start = km._aim_error(g, [0.0, 0.0, 5.0], {"state": {"view": {
            "clip": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]}}})
        _, err = km._settle(g, [0.0, 0.0, 5.0], out, start)
        self.assertGreater(out["frames"], 7)
        self.assertAlmostEqual(err[0] - start[0], 0.19825, places=4)


if __name__ == "__main__":
    unittest.main()
