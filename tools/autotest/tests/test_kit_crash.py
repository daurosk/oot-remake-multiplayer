"""kit_crash.py and live.py relaunch's crash dialog (tooling-live-kit-reach-0145): only the crashed game's watcher is
closed, with the window's close. Fakes only (no process is listed or touched)."""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import kit_crash  # noqa: E402


class Watchers(unittest.TestCase):
    def test_list_parses_the_watched_pid(self):
        text = ("901\tC:\\g\\longshot.exe --crash-watch 11\n"
                "902\t\"C:\\h\\Longshot.exe\" --crash-watch=22 --x\n"
                "903\tnotepad.exe\n")
        self.assertEqual(kit_crash.list_watchers(run=lambda cmd: text), [(901, 11), (902, 22)])

    def test_closes_only_the_watchers_of_the_given_game(self):
        live = {901: 11, 902: 22}
        closed = []

        def closer(w):
            closed.append(w)
            live.pop(w, None)
        out = kit_crash.close_dialogs([11], lister=lambda: list(live.items()), closer=closer, sleep=lambda s: None)
        self.assertEqual(closed, [901])
        self.assertEqual(out, {"closed": [901], "left": []})
        self.assertIn(902, live)   # (another game's watcher: never touched)

    def test_a_dialog_that_stays_is_said(self):
        out = kit_crash.close_dialogs([11], lister=lambda: [(901, 11)], closer=lambda w: None, sleep=lambda s: None,
                                      wait_s=1.0)
        self.assertEqual(out, {"closed": [], "left": [901]})

    def test_no_pid_closes_nothing(self):
        out = kit_crash.close_dialogs([None], lister=lambda: 1 / 0, closer=lambda w: 1 / 0)
        self.assertEqual(out, {"closed": [], "left": []})


if __name__ == "__main__":
    unittest.main()
