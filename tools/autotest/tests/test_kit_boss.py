"""Tests for kit_boss.py (shoot_moving, reflect, bomb_mouth) against the small simulated game of test_kit_move.py, with a
boss that moves, shots that take time to fly, beams and an inhale: no game, no bridge.
Run: python -I tools/autotest/tests/test_kit_boss.py"""
import math
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))
import kit_boss as kb  # noqa: E402
import kit_move as km  # noqa: E402
import mcp_playtest  # noqa: E402
from test_kit_move import Sim  # noqa: E402

HAND = "Enemy_DungeonBoss_BongoBongo_LeftHand"
KD = "Enemy_DungeonBoss_Dodongo"


def boss(name=HAND, ident=7, pos=(0.0, 2.0, 12.0), life=8):
    return {"id": ident, "name": name, "kind": "enemy", "pos": list(pos), "life": life, "alive": True, "owner": 1}


class BossSim(Sim):
    """`path(frame)` moves actor 7; a shot flies 1.9 m a frame and takes when it passes within `size` m of the point
    `part` metres over the actor. `gives`: "life", "stun" or None (the boss takes nothing)."""

    def __init__(self, path=None, gives="life", size=0.4, part=0.0, actors=None):
        super().__init__(actors=actors or [boss()], seeds=5)
        self.path, self.gives, self.size, self.part = path, gives, size, part
        self.moves = {a["name"]: "Wait" for a in self.actors}
        self.flying, self.nearest = [], None

    def reader(self, name):
        return lambda: self.moves[name]

    def _frames(self, n):
        for _ in range(n):
            super()._frames(1)
            a = self.actors[0]
            if self.path:
                a["pos"] = list(self.path(self.frame))
            for shot in self.flying:
                shot["p"] = [shot["p"][i] + shot["v"][i] for i in range(3)]
                at = [a["pos"][0], a["pos"][1] + self.part, a["pos"][2]]
                rel = [at[i] - shot["p"][i] for i in range(3)]
                along = sum(rel[i] * shot["v"][i] for i in range(3)) / 1.9 ** 2
                t = max(-1.0, min(0.0, along))
                off = math.dist(at, [shot["p"][i] + shot["v"][i] * t for i in range(3)])
                self.nearest = off if self.nearest is None else min(self.nearest, off)
                if off <= self.size and not shot["done"]:
                    shot["done"] = True
                    self.took(a)
            self.tick()

    def tick(self):
        pass

    def took(self, a):
        if self.gives == "life":
            a["life"] -= 1
        elif self.gives == "stun":
            self.moves[a["name"]] = "Stun_Start"

    def _fire(self):
        n = self.inv["PouchData.Item_DekuSeed.StockNum"]
        if self.assigned != "SlingShot" or n <= 0:
            return
        self.inv["PouchData.Item_DekuSeed.StockNum"] = n - 1
        f = self._forward()
        y, p = math.radians(self.cam_yaw), math.radians(self.cam_pitch)
        up = (-math.sin(y) * math.sin(p), math.cos(p), -math.cos(y) * math.sin(p))
        f = [f[i] + up[i] * km.RETICLE[1] * math.tan(math.radians(30)) for i in range(3)]
        n = math.hypot(*f)
        self.flying.append({"p": list(self._eye()), "v": [1.9 * v / n for v in f], "done": False})


def sway(frame):
    """A hand that floats 3 m to each side, up to 0.1 m a frame."""
    return (3.0 * math.sin(frame / 30.0), 2.0 + 0.5 * math.sin(frame / 25.0), 12.0)


class LaneSim(BossSim):
    """The game as the lane had it (12-23): a request costs 0.2 s, the view turns at most 0.6 degrees a frame, the world
    list comes with the state and is a frame or two behind."""
    t = 0.0

    def clock(self):
        return self.t

    def state(self):
        self.t += 0.2
        s = super().state()
        w = super().world()["world"]
        row = w["actors"][0]
        old = self.frame - self.frame % 2 - 1
        return dict(s, world=dict(w, frame=old, actors=[dict(row, pos=list(self.path(old)))]))

    def world(self):
        self.t += 0.5
        return super().world()

    def _look(self, stick):
        yaw, pitch = self.cam_yaw, self.cam_pitch
        super()._look(stick)
        turned = (self.cam_yaw - yaw + 180) % 360 - 180
        self.cam_yaw, self.cam_pitch = (yaw + 0.4 * turned) % 360, pitch + 0.4 * (self.cam_pitch - pitch)


class ShootMoving(unittest.TestCase):
    def shoot(self, sim, **kw):
        return kb.shoot_moving(sim, "slingshot", 7, HAND, move=sim.reader(HAND), **kw)

    def test_a_swaying_hand_is_hit(self):
        for keep in (0.0, 0.8):                    # a view that stops at once, and one that eases and coasts on
            sim = BossSim(sway)
            sim.cam_keep = keep
            r = self.shoot(sim)
            self.assertEqual(r["result"], "hit", (keep, r["reason"], r["aim"], sim.nearest))
            self.assertIn("life 8 -> 7", r["reason"])
            self.assertEqual((r["ammo_before"], r["ammo_after"]), (5, 4))

    def test_a_hand_faster_than_the_view_is_hit_within_the_budget(self):
        for path in (lambda f: (4.0 * math.sin(f / 14.0), 2.0, 11.0),                  # 0.29 m a frame: 1.5 degrees
                     lambda f: (3.0 * math.sin(f / 20.0), 3.0 + math.sin(f / 17.0), 12.0)):
            for keep in (0.0, 0.8):
                sim = LaneSim(path, size=0.5)
                sim.cam_keep = keep
                r = self.shoot(sim, clock=sim.clock)
                self.assertEqual(r["result"], "hit", (keep, r["reason"], r["aim"], sim.nearest, sim.t))

    def test_a_target_that_goes_behind_the_camera_is_turned_to(self):
        sim = LaneSim(lambda f: (0.0, 2.0, 12.0) if f < 160 else (3.0, 2.0, -12.0))
        r = self.shoot(sim, clock=sim.clock, budget_s=120)
        self.assertEqual(r["result"], "hit", (r["reason"], r["aim"], sim.nearest))

    def test_waiting_for_the_cue_runs_the_game_on(self):
        sim = LaneSim(lambda f: (0.0, 2.0, 20.0))
        r = self.shoot(sim, clock=sim.clock, cue=lambda: sim.frame >= 700)
        self.assertEqual(r["result"], "hit", (r["reason"], r["aim"], sim.frame))

    def test_the_wait_for_the_cue_has_its_own_limit(self):
        sim = BossSim(lambda f: (0.0, 2.0, 12.0))     # (Gohma, lane 12-23: the cue came after more than 900 frames)
        r = self.shoot(sim, cue=lambda: sim.frame >= 2500, cue_frames=3600)
        self.assertEqual(r["result"], "hit", (r["reason"], r["aim"], sim.frame))

    def test_a_cue_that_never_comes_ends_soon_and_says_so(self):
        sim = LaneSim(lambda f: (0.0, 2.0, 12.0))
        r = self.shoot(sim, clock=sim.clock, cue=lambda: False)
        self.assertEqual(r["result"], "not aimed", r["reason"])
        self.assertIn("the `on_log` line was not written", r["reason"])
        self.assertIn("test `hit`", r["reason"])
        self.assertLess(sim.frame, 1500)

    def test_how_near_it_was_counts_from_the_cue_on(self):
        jump = lambda f: (0.0, 2.0, 12.0) if f < 300 else (12.0, 2.0, 12.0)  # noqa: E731
        sim = BossSim(jump)
        r = self.shoot(sim, cue=lambda: sim.frame >= 300, track_frames=8)
        self.assertEqual(r["result"], "not aimed", r["reason"])
        self.assertIn("not on the target", r["reason"])
        self.assertGreater(r["aim"]["best"], r["aim"]["best_needed"], r["reason"])

    def test_a_shot_that_was_kept_says_by_what(self):
        sim = BossSim(lambda f: (0.9 * (f * 7919 % 13 / 6.0 - 1), 2.0, 5.0))
        r = self.shoot(sim, radius_m=0.1, track_frames=60)
        self.assertEqual(r["result"], "not aimed", r["reason"])
        self.assertIn("its path was not foretold", r["reason"])
        self.assertLessEqual(r["aim"]["best"], r["aim"]["best_needed"], r["reason"])

    def test_a_steady_flight_is_led(self):
        sim = BossSim(lambda f: (-8.0 + 0.08 * (f - 100), 3.0, 14.0))
        r = self.shoot(sim)
        self.assertEqual(r["result"], "hit", (r["reason"], r["aim"], sim.nearest))

    def test_a_part_over_the_actors_place(self):
        sim = BossSim(sway, part=1.5)
        self.assertEqual(self.shoot(sim, up_m=1.5)["result"], "hit")
        sim = BossSim(sway, part=1.5)
        self.assertEqual(self.shoot(sim)["result"], "no effect")

    def test_a_stun_counts_and_a_boss_that_takes_nothing_does_not(self):
        r = self.shoot(BossSim(sway, gives="stun"))
        self.assertEqual(r["result"], "stunned", r["reason"])
        self.assertIn("'Wait' -> 'Stun_Start'", r["reason"])
        r = self.shoot(BossSim(sway, gives=None))
        self.assertEqual(r["result"], "no effect")
        self.assertIn("life 8 -> 8", r["reason"])
        self.assertIn("move 'Wait' -> 'Wait'", r["reason"])

    def test_no_shot_without_the_cue_or_the_ammo(self):
        sim = BossSim(sway)
        r = self.shoot(sim, cue=lambda: False, cue_frames=60)
        self.assertEqual(r["result"], "not aimed")
        self.assertIn("the cue did not come", r["reason"])
        self.assertEqual((sim.inv["PouchData.Item_DekuSeed.StockNum"], sim.flying), (5, []))
        sim = BossSim(sway)
        sim.inv["PouchData.Item_DekuSeed.StockNum"] = 0
        self.assertEqual(self.shoot(sim)["result"], "not fired")

    def test_too_fast_to_follow_is_put_away(self):
        sim = BossSim(lambda f: (6.0 * math.sin(f / 2.0), 2.0, 8.0))
        r = self.shoot(sim, radius_m=0.05, track_frames=60)
        self.assertNotIn(r["result"], ("hit", "stunned"))

    def test_an_item_without_a_count_is_not_shown_when_nothing_is_seen(self):
        for item in ("hookshot", "boomerang"):       # (the sim lets neither of them leave Link)
            sim = BossSim(sway)
            r = kb.shoot_moving(sim, item, 7, HAND, move=sim.reader(HAND))
            self.assertEqual(r["result"], "not shown", (item, r["reason"]))
            self.assertIn("life 8 -> 8", r["reason"])

    def test_a_view_lost_while_following_puts_the_item_away(self):
        class NoView(BossSim):
            def tick(self):
                self.has_view = self.frame < 600
        sim = NoView(sway)
        r = self.shoot(sim, cue=lambda: False)
        self.assertEqual(r["result"], "not aimed", r["reason"])
        self.assertIn("no camera view", r["reason"])
        self.assertLessEqual(sim.zr, 0)               # (put away with Y, not held)
        self.assertEqual(sim.flying, [])

    def test_the_wait_for_the_cue_does_not_loosen_the_guess(self):
        jumpy = lambda f: (0.8 * math.sin(f // 20 * 2.4), 2.0, 12.0)  # noqa: E731
        sim, came = BossSim(jumpy), []

        def cue():
            if sim.frame >= 800 and not came:
                came.append(sim.frame)
            return bool(came)
        r = self.shoot(sim, cue=cue)
        self.assertEqual(r["result"], "hit", (r["reason"], r["aim"], sim.nearest))
        self.assertLess(r["aim"]["guess_off_m"], 2 * kb.RADIUS_M)

    def test_the_time_budget_puts_the_item_away(self):
        sim, t = BossSim(sway), [0.0]

        def clock():
            t[0] += 0.5
            return t[0]
        r = self.shoot(sim, budget_s=10, clock=clock)
        self.assertEqual((r["result"], sim.flying), ("not fired", []))
        self.assertIn("budget_s", r["reason"])


class BeamSim(BossSim):
    """Koume shoots at frame 260 for 60 frames. With ZL held since before it and Link facing her the beam bounces;
    while he faces Kotake within 15 degrees it takes one of her life (`gives`)."""

    def __init__(self, shield="Mirror", gives="life", turns=True, beam=260, every=None, path=None):
        a = boss("Enemy_DungeonBoss_Koume", 7, (0.0, 3.0, 10.0))
        b = boss("Enemy_DungeonBoss_Kotake", 8, (6.0, 3.0, 8.0))
        super().__init__(path, gives=gives, actors=[a, b])
        self.every = every                         # a new beam this many frames after the last one began
        self.shield, self.turns, self.beam, self.zl_since, self.zl = shield, turns, beam, None, False

    def state(self):
        return dict(super().state(), equips={"shield": self.shield})

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        self.zl = "ZL" in buttons
        self.zl_since = (self.zl_since or self.frame) if self.zl else None
        if self.zl and rstick and self.turns:
            self.facing = (self.facing - frames * rstick[1] * math.sin(math.radians(rstick[0]))) % 360
        self._frames(frames)
        return {"ok": True}

    def tick(self):
        a, b = self.actors[:2]
        del self.actors[2:]
        if self.every and self.frame >= self.beam + self.every:
            self.beam += self.every
        on = self.beam is not None and self.beam <= self.frame < self.beam + 60
        self.moves[a["name"]] = "BeamAttack_Loop" if on else "Fly"
        if not on:
            return
        self.actors.append(boss("Twinrova_Bullet_FireBeam", 20, life=None))
        if self.zl and self.zl_since < self.beam:
            self.actors.append(boss("Twinrova_Bullet_FireBeam_MirrorShieldReflect", 21, life=None))
            want = math.degrees(math.atan2(b["pos"][0] - self.pos[0], b["pos"][2] - self.pos[2]))
            if abs((self.facing - want + 180) % 360 - 180) < 15 and self.gives and b["life"] == 8:
                b["life"] = 7
        elif self.frame == self.beam:
            self.life -= 2


class Reflect(unittest.TestCase):
    def run_it(self, sim, **kw):
        return kb.reflect(sim, 7, "Enemy_DungeonBoss_Koume", moves={n: sim.reader(n) for n in sim.moves}, **kw)

    def test_the_beam_is_turned_into_the_other_sister(self):
        r = self.run_it(BeamSim(), to="Kotake")
        self.assertEqual((r["result"], r["beams"], r["reflected"]), ("hit", 1, 1), r["reason"])
        self.assertIn("Kotake: life 8 -> 7", r["reason"])
        self.assertGreater(r["steer"]["right"], 3)

    def test_a_reflected_beam_that_does_nothing_says_so(self):
        r = self.run_it(BeamSim(turns=False), to="Kotake")
        self.assertEqual((r["result"], r["reflected"]), ("no effect", 1))
        self.assertIn("reflected, but", r["reason"])
        self.assertIn("neither stick turned Link", r["reason"])

    def test_he_turns_back_to_the_shooter_after_to(self):
        r = self.run_it(BeamSim(gives=None, every=300), to="Kotake", beams=3)
        self.assertEqual((r["beams"], r["reflected"]), (3, 3), r["reason"])
        self.assertGreater(r["steer"]["right"], 3)
        self.assertLessEqual(max(map(abs, r["beam_off"])), kb.REFLECT_OFF, r["beam_off"])

    def test_he_follows_a_shooter_that_moves(self):
        def circle(frame):
            return (10.0 * math.sin(frame / 150.0), 3.0, 10.0 * math.cos(frame / 150.0))
        r = self.run_it(BeamSim(gives=None, every=300, path=circle), beams=3)
        self.assertEqual((r["beams"], r["reflected"]), (3, 3), r["reason"])
        self.assertLessEqual(max(map(abs, r["beam_off"])), kb.REFLECT_OFF + 5, r["beam_off"])

    def test_the_joined_twinrovas_fall_is_no_stun(self):
        name = "Enemy_DungeonBoss_Twinrova"

        class Joined(BeamSim):
            def tick(self):
                del self.actors[1:]
                n = self.frame - 200
                on = n >= 0 and n % 200 < 60 and n < 600
                self.moves[name] = "Attack_R" if on else "Fall" if n % 200 < 100 else "Fly"
                if on:
                    self.actors += [boss("Twinrova_Bullet_FireBeam", 20, life=None),
                                    boss("Twinrova_Bullet_FireBeam_MirrorShieldReflect", 21, life=None)]
                elif n >= 700:
                    self.moves[name] = "Down_Start"
        for beams, want in ((3, "no effect"), (9, "stunned")):
            sim = Joined()
            sim.actors = [boss(name, 7, (0.0, 3.0, 10.0))]
            sim.moves = {name: "Fly"}
            r = kb.reflect(sim, 7, name, moves={name: sim.reader(name)}, beams=beams)
            self.assertEqual((r["result"], r["beams"]), (want, 3), r["reason"])

    def test_the_joined_twinrovas_bullets_count_when_they_come_at_link(self):
        name = "Enemy_DungeonBoss_Twinrova"

        class Bullets(BeamSim):
            to_x, hurts = 0.0, ()

            def tick(self):
                del self.actors[1:]
                n = (self.frame - 200) % 200
                on = 200 <= self.frame and n < 40
                self.moves[name] = "Attack_L" if on else "Fly"
                if on:                                # (0.5 m a frame, gone on the shield 1 m from him)
                    self.actors.append(boss("Twinrova_Bullet_IceBullet", 20, (self.to_x, 1.0, 21.0 - 0.5 * n), None))
                elif n == 40 and self.frame // 200 in self.hurts:
                    self.life -= 2
        for x, want in ((0.0, ("no effect", 3, 3)), (12.0, ("no beam", 0, 0))):
            sim = Bullets()
            sim.to_x, sim.actors, sim.moves = x, [boss(name, 7, (0.0, 3.0, 21.0))], {name: "Fly"}
            r = kb.reflect(sim, 7, name, moves={name: sim.reader(name)}, beams=3)
            self.assertEqual((r["result"], r["beams"], r["blocked"]), want, r["reason"])
        self.assertIn("went elsewhere", r["reason"])
        for x, hurts, want in ((5.0, (), ("no effect", 3)), (0.0, (2, 3), ("hurt", 1))):
            sim = Bullets()
            sim.to_x, sim.hurts, sim.actors, sim.moves = x, hurts, [boss(name, 7, (0.0, 3.0, 21.0))], {name: "Fly"}
            r = kb.reflect(sim, 7, name, moves={name: sim.reader(name)}, beams=3)
            self.assertEqual((r["result"], r["blocked"]), want, r["reason"])
            self.assertIn("%d of 3 bullets ended with no life lost (nearest " % want[1], r["reason"])
            self.assertNotIn("on the shield", r["reason"])
            self.assertEqual("Link was hurt" in r["reason"], bool(hurts), r["reason"])
        sim = Bullets()                                   # (fewer than asked: it says to call again)
        sim.actors, sim.moves = [boss(name, 7, (0.0, 3.0, 21.0))], {name: "Fly"}
        r = kb.reflect(sim, 7, name, moves={name: sim.reader(name)}, beams=3, max_frames=450)
        self.assertEqual((r["result"], r["beams"]), ("no effect", 2), r["reason"])
        self.assertIn("2 of 3 came before max_frames ran out: call again", r["reason"])

    def test_without_to_both_sisters_are_watched_and_the_manager_is_not(self):
        sim = BeamSim()
        sim.facing = 37.0                                 # (Link faces Kotake: the beam goes into her)
        sim.turns = False
        r = self.run_it(sim)
        self.assertEqual(set(r["effect"]["life"]), {"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"})
        sim.actors.insert(0, dict(boss("Enemy_KotakeKoumeBattleManager", 5, life=None), dist=0.1))
        self.assertEqual(kb.ph.resolve(sim, None, "Koume"), 7)

    def test_no_shield_no_beam_no_sister(self):
        self.assertEqual(self.run_it(BeamSim(shield="Hylian"))["result"], "not shielded")
        self.assertEqual(self.run_it(BeamSim(beam=None), max_frames=200)["result"], "no beam")
        self.assertEqual(self.run_it(BeamSim(), to="Nabooru")["result"], "stopped")


class MouthSim(BossSim):
    """King Dodongo inhales at frame 300 for `open_for` frames; a bomb thrown (A after ZR) in that time downs him."""

    def __init__(self, open_for=120, inhale=300, gives="stun"):
        super().__init__(gives=gives, actors=[boss(KD, 7, (0.0, 0.0, 5.0), 20)])
        self.inv["PouchData.Item_Bomb.StockNum"] = 3
        self.moves[KD], self.open_for, self.inhale, self.out = "Walk_Loop", open_for, inhale, False
        self.stick = None

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        if "ZR" in buttons and self.assigned == "Bomb":
            self.out = True
        if "A" in buttons and self.out:
            self.out = False
            self.inv["PouchData.Item_Bomb.StockNum"] -= 1
            self.stick = stick
            if self.moves[KD].startswith("Inhale") and self.gives:
                self.moves[KD], self.inhale = "Down", None
        self._frames(frames)
        return {"ok": True}

    def tick(self):
        if self.inhale is not None:
            n = self.frame - self.inhale
            self.moves[KD] = "Walk_Loop" if n < 0 else "Inhale_Start" if n < 20 else (
                "Inhale" if n < self.open_for else "Attack_Fire_Start")


class BombMouth(unittest.TestCase):
    def throw(self, sim, **kw):
        return kb.bomb_mouth(sim, 7, KD, sim.reader(KD), **kw)

    def test_the_bomb_goes_in_at_the_inhale(self):
        sim = MouthSim()
        r = self.throw(sim)
        self.assertEqual(r["result"], "stunned", r["reason"])
        self.assertTrue(r["move_at_throw"].startswith("Inhale"))
        self.assertEqual((r["ammo_before"], r["ammo_after"]), (3, 2))
        self.assertAlmostEqual(sim.stick[1], 1.0)

    def test_a_late_or_refused_bomb_is_no_effect(self):
        r = self.throw(MouthSim(open_for=25))
        self.assertEqual(r["result"], "no effect")
        self.assertIn("thrown late, in 'Attack_Fire_Start'", r["reason"])
        r = self.throw(MouthSim(gives=None))
        self.assertEqual(r["result"], "no effect")
        self.assertNotIn("late", r["reason"])

    def test_the_watching_ends_by_the_clock(self):
        sim = MouthSim(gives=None)
        r = self.throw(sim, budget_s=10, clock=lambda: 100.0 if sim.stick else 0.0)
        self.assertEqual(r["result"], "thrown")
        self.assertIn("budget_s passed 8 frames", r["reason"])

    def test_no_inhale_and_no_log(self):
        r = self.throw(MouthSim(inhale=9000), max_frames=200)
        self.assertEqual(r["result"], "not thrown")
        self.assertIn("no 'Inhale' move began", r["reason"])
        with self.assertRaisesRegex(ValueError, "--session"):
            kb.bomb_mouth(MouthSim(), 7, KD, None)


class Mcp(unittest.TestCase):
    def test_the_tools_are_listed_and_routed(self):
        names = [t["name"] for t in mcp_playtest.PLAYER_TOOLS]
        for verb in kb.VERBS:
            self.assertIn(verb, names)
        g = mcp_playtest.Game.__new__(mcp_playtest.Game)
        g.client, g.recorder, g.last_look, g.session = BossSim(sway), None, None, None
        out = g._call("shoot_moving", {"item": "slingshot", "id": 7, "name": HAND})
        self.assertEqual(out["result"], "hit", out["reason"])
        self.assertIn("look", out)
        self.assertEqual(g._call("reflect", {"name": HAND})["result"], "not shielded")
        with self.assertRaisesRegex(ValueError, "--session"):
            g._call("bomb_mouth", {"id": 7, "name": HAND})

    def test_the_stun_names_are_the_modules(self):
        for n in ("Stun_Start", "Down", "ChanceTimeDamageStart", "LightBallDamage_Loop", "Tail_Chance_A"):
            self.assertTrue(kb.is_stun(n), n)
        for n in ("ChanceAfterAttack", "BigChance", "Tired_Loop", "Damage", "Repel_Down", None):
            self.assertFalse(kb.is_stun(n), n)


if __name__ == "__main__":
    unittest.main()
