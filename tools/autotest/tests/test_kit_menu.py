# SPDX-License-Identifier: GPL-3.0-or-later
"""menu_row and screenshot `window`: against a fake menu and a fake screen."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import kit_menu     # noqa: E402
import kit_window   # noqa: E402


class Menu:
    """co-op's menu as get_state gives it: UP and DOWN move the focus, over the heading."""

    def __init__(self, moves=True, open_=True):
        self.rows = [{"name": "Multiplayer", "kind": "heading"}, {"name": "Host", "kind": "action"},
                     {"name": "Join", "kind": "action"}, {"name": "LAN games", "kind": "action", "fixed": True},
                     {"name": "Join code", "kind": "action"}, {"name": "Back", "kind": "action"}]
        self.at, self.moves, self.open, self.picked = 1, moves, open_, None

    def state(self):
        if not self.open:
            return {"coop": {"open": False}}
        return {"coop": {"open": True, "page": "main", "rows": self.rows, "focused": self.at,
                         "focused_name": self.rows[self.at]["name"]}}

    def input(self, stick, buttons, frames):
        if buttons == ["A"]:
            self.picked = self.rows[self.at]["name"]
        elif self.moves:
            self.at = max(1, min(len(self.rows) - 1, self.at + (1 if buttons == ["DOWN"] else -1)))

    def step(self, frames):
        pass


class MenuRow(unittest.TestCase):
    def test_moves_to_the_row_and_picks_it(self):
        m = Menu()
        out = kit_menu.pick(m, "back")
        self.assertEqual((m.picked, out["row"], out["picked"]), ("Back", "Back", True))
        self.assertEqual(kit_menu.pick(m, "Host", press=False)["now"]["focused"], "Host")
        self.assertEqual(m.picked, "Back")

    def test_refusals_say_why(self):
        for m, name, said in ((Menu(), "Joi", "more than one"), (Menu(), "Quit", "no row"),
                              (Menu(), "Multiplayer", "no row"), (Menu(), "LAN games", "greyed"),
                              (Menu(open_=False), "Back", "not open"), (Menu(moves=False), "Back", "did not reach")):
            with self.assertRaisesRegex(ValueError, said):
                kit_menu.pick(m, name)
            self.assertIsNone(m.picked)


class Window(unittest.TestCase):
    def test_a_covered_point_is_found(self):
        box = (100, 100, 500, 400)
        self.assertIsNone(kit_window.covered(box, 7, lambda x, y: 7))
        at = kit_window.covered(box, 7, lambda x, y: 9 if x > 450 and y > 350 else 7)
        self.assertTrue(at[0] > 450 and at[1] > 350)

    def test_no_session_is_refused(self):
        with self.assertRaisesRegex(ValueError, "Windows only|needs --session"):
            kit_window.take(None, "A", "x.png")


if __name__ == "__main__":
    unittest.main()
