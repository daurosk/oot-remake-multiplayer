"""Row 432: the kit look shot's wait (ingame/test_kit.py wait_look_ready / look_quiet) on a stub pair, no game.
The shot waits for both puppets and 5 s of game with no menu; any menu, load, pause (no fresh Link sample) or a
missing puppet starts the 5 s again; past the bound it fails naming the last reason."""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "ingame"))
import test_kit as K  # noqa: E402
from pair import CHUNK, FPS  # noqa: E402


class Client:
    def __init__(self, game):
        self.game = game

    def world(self):
        return {"world": {"actors": [{"name": "Player_Child"}] + ([{"name": "CoopPuppet_Child"}] if self.game.puppet() else [])}}


class Game:
    """Plays a script: frame -> overrides of a quiet in-play state, from that frame on (last match wins)."""
    def __init__(self, script=(), puppet_from=0):
        self.frame, self.script, self.puppet_from = 0, list(script), puppet_from

    def puppet(self):
        return self.frame >= self.puppet_from

    def state(self):
        st = {"pos": [0.0, 0.0, 0.0], "loading": False, "event": False, "coop_menu": "closed",
              "menu": {"minus": {"open": False}, "coop": {"open": False}}, "not_ready": None}
        for (a, b), over in self.script:
            if a <= self.frame < b:
                st.update(over)
        return st


class StubPair:
    def __init__(self, a, b):
        self.g = {"A": a, "B": b}
        self.c = {x: Client(g) for x, g in self.g.items()}
        self.notes = []

    def state(self, x):
        return self.g[x].state()

    def step_both(self, frames):
        for g in self.g.values():
            g.frame += frames


class LookWait432(unittest.TestCase):
    def test_quiet_from_the_start_waits_5_s(self):
        self.assertEqual(K.LOOK_QUIET_FRAMES, 5 * FPS)
        p = StubPair(Game(), Game())
        self.assertEqual(K.wait_look_ready(p), K.LOOK_QUIET_FRAMES)

    def test_waits_for_the_puppet_on_each_game(self):
        p = StubPair(Game(), Game(puppet_from=300))
        self.assertEqual(K.wait_look_ready(p), 300 + K.LOOK_QUIET_FRAMES)

    def test_a_menu_or_pause_restarts_the_quiet(self):
        minus = ((0, 100), {"menu": {"minus": {"open": True}}})
        pause = ((200, 260), {"pos": None, "not_ready": "old snapshot"})   # the game's own pause: no Link update
        p = StubPair(Game([minus]), Game([pause]))
        self.assertEqual(K.wait_look_ready(p), 260 + K.LOOK_QUIET_FRAMES)

    def test_coop_menu_load_and_event_are_not_quiet(self):
        for over in ({"coop_menu": "customize"}, {"menu": {"coop": {"open": True}}}, {"loading": True}, {"event": True}):
            g = Game([((0, 10 ** 6), over)])
            self.assertTrue(K.look_quiet(StubPair(g, Game()), "A"), over)

    def test_never_quiet_fails_naming_why(self):
        p = StubPair(Game(), Game(puppet_from=10 ** 6))
        with self.assertRaises(AssertionError) as c:
            K.wait_look_ready(p, max_frames=10 * CHUNK)
        self.assertIn("B: no CoopPuppet_/CoopNative_", str(c.exception))


if __name__ == "__main__":
    unittest.main()
