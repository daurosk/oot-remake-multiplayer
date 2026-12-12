"""Tests for kit_screens.py (boot, type_text) against a small simulated title: no game, no bridge.
Run: python -I tools/autotest/tests/test_kit_screens.py"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import kit_screens as ks  # noqa: E402
import mcp_playtest  # noqa: E402


class Title:
    """The title (opening for `opening` frames), the save list (saves 0..2 as the game's list: it opens on the newest, index 2, DOWN lowers the index and wraps), the load question, a load of
    30 frames, then play. `dead_a`: A on the title does nothing (a stuck game)."""

    def __init__(self, opening=20, dead_a=False):
        self.frame, self.where, self.focus, self.loading, self.opening, self.dead_a = 0, "title", 0, 0, opening, dead_a
        self.loaded = None
        self.keys = []

    def state(self):
        if self.where == "play":
            return {"scene": "Kakariko", "pos": [0, 0, 0], "screen": {"name": "game", "up": ["hud"]}}
        if self.where == "load":
            return {"scene": None, "pos": None, "screen": {"name": None, "up": []}}
        ready = not (self.where == "title" and self.frame < self.opening)
        return {"scene": None, "pos": None,
                "screen": {"name": self.where, "focused": "Pa_Button_%02d" % self.focus, "focused_index": self.focus,
                           "ready": ready, "page": None, "up": [self.where]}}

    def step(self, frames):
        self.frame += frames
        if self.where == "load":
            self.loading -= frames
            if self.loading <= 0:
                self.where = "play"
        return {"ok": True}

    def input(self, stick, buttons, frames):
        self.frame += frames
        b = buttons[0]
        if self.where == "load_list" and b in ("DOWN", "UP"):
            self.focus = (self.focus + (-1 if b == "DOWN" else 1)) % 3
        elif b == "A" and self.where == "title" and not self.dead_a:
            self.where, self.focus = "load_list", 2
        elif b == "A" and self.where == "load_list":
            self.loaded, self.where, self.focus = self.focus, "load_question", 0
        elif b == "A" and self.where == "load_question":
            self.where, self.loading = "load", 30
        return {"ok": True}

    def request(self, cmd, **args):
        self.keys.append(args)
        if cmd == "key" and "text" in args:
            return {"ok": True, "text": args["text"], "taken": len(args["text"]) if self.where == "field" else 0}
        return {"ok": True, "taken": True}


class Boot(unittest.TestCase):
    def test_title_to_play_waits_for_the_title_then_loads_the_focused_save(self):
        g = Title()
        r = ks.boot(g)
        self.assertTrue(r["ok"], r)
        self.assertEqual(g.loaded, 2)   # the newest
        self.assertEqual([s[2] for s in r["steps"]][:3], ["wait", "wait", "A"])   # no A before the title is ready

    def test_slot_waits_while_the_save_list_has_no_focus_index(self):
        g = Title()
        real = g.state

        def no_index():
            s = real()
            if g.where == "load_list" and g.frame < 80:
                s["screen"]["focused_index"] = None
            return s
        g.state = no_index
        r = ks.boot(g, slot=2)
        self.assertTrue(r["ok"], r)
        plain = Title()
        self.assertTrue(ks.boot(plain, slot=2)["ok"])
        self.assertEqual(g.loaded, plain.loaded)   # never A on the focused save before the list says where the focus is

    def test_slot_counts_from_the_newest_and_presses_down(self):
        # NEXT89: the list opens on index 5 (newest) and DOWN lowers it; boot slot=1 pressed UP and stopped
        for slot, index in ((0, 2), (1, 1), (2, 0)):
            g = Title()
            r = ks.boot(g, slot=slot)
            self.assertTrue(r["ok"], r)
            self.assertEqual(g.loaded, index)
            self.assertEqual([s[2] for s in r["steps"]].count("DOWN"), slot)
            self.assertNotIn("UP", [s[2] for s in r["steps"]])

    def test_a_slot_past_the_end_of_the_list_stops_and_says_so(self):
        g = Title()
        r = ks.boot(g, slot=3)
        self.assertFalse(r["ok"])
        self.assertIn("past the end", r["why"])
        self.assertIsNone(g.loaded)

    def test_a_list_that_does_not_move_with_down_stops_at_once_and_says_so(self):
        # NEXT87: slot 1 on a list whose focused button (the slide list) stays put: it timed out after 180 s
        class Stuck(Title):
            def input(self, stick, buttons, frames):
                if self.where == "load_list" and buttons[0] in ("DOWN", "UP"):
                    self.frame += frames
                    return {"ok": True}
                return Title.input(self, stick, buttons, frames)
        g = Stuck()
        r = ks.boot(g, slot=1)
        self.assertFalse(r["ok"])
        self.assertIn("does not follow DOWN", r["why"])
        self.assertLessEqual([s[2] for s in r["steps"]].count("DOWN"), ks.SLOT_MOVE_TRIES + 1)
        self.assertIsNone(g.loaded)

    def test_stuck_says_where(self):
        r = ks.boot(Title(dead_a=True))
        self.assertFalse(r["ok"])
        self.assertIn("stuck: A on title", r["why"])

    def test_an_older_module_is_named(self):
        class Old(Title):
            def state(self):
                return {"scene": None, "pos": None}
        r = ks.boot(Old())
        self.assertFalse(r["ok"])
        self.assertIn("no `screen` member", r["why"])


class TypeText(unittest.TestCase):
    def test_typed_into_an_open_field_then_enter(self):
        g = Title()
        g.where = "field"
        r = ks.type_text(g, "qa", enter=True)
        self.assertEqual(r["taken"], 2)
        self.assertEqual(g.keys, [{"text": "qa"}, {"key": "Enter"}])

    def test_no_field_refuses(self):
        with self.assertRaises(ValueError):
            ks.type_text(Title(), "qa")
        with self.assertRaises(ValueError):
            ks.type_text(Title(), "")

    def test_the_tools_are_listed(self):
        names = {t["name"] for t in mcp_playtest.PLAYER_TOOLS}
        self.assertTrue({"boot", "type_text"} <= names)


if __name__ == "__main__":
    unittest.main()
