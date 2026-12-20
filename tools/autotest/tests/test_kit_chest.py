"""kit_chest.py and the chest boot (tooling-live-kit-reach-0145, rc item 7 'items off'): the boot puts A at the Deku Tree
map chest's measured front spot and B beside it with items off; the check lines read two logs. No game."""
import os
import re
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
AUTOTEST = os.path.dirname(HERE)
sys.path.insert(0, AUTOTEST)
import hookshot  # noqa: E402
import kit_chest  # noqa: E402

BOOT = os.path.join(AUTOTEST, "scenarios", "live-deku-chest-items-off.%s.txt")
OFF = "coop: flags: items off (LICHII_COOP_ITEMS=0): 211 chest, one-time pickup and Gold Skulltula keys kept in each game"
OPENED = "coop: flags: key64 0x771092ae2f3b7100 0 -> 1 (here)"
SHARED = "coop: objects: Obj_TBox_A_02 0x771092ae2f3b7100: opened in another game"


def text(x):
    with open(BOOT % x, encoding="utf-8") as f:
        return f.read()


class Boot(unittest.TestCase):
    def test_both_boots_parse_and_place_at_the_measured_spots(self):
        for x, spot in (("A", kit_chest.CHEST["front"]), ("B", kit_chest.CHEST["beside"])):
            t = text(x)
            hookshot.parse(t)   # (raises on a line the runner would refuse)
            self.assertIn("warp %s %s" % (kit_chest.CHEST["scene"], kit_chest.CHEST["entrance"]), t)
            place = re.search(r"^place ([-\d.]+) ([-\d.]+) ([-\d.]+)", t, re.M)
            self.assertEqual(tuple(float(v) for v in place.groups()), spot, x)
            toward = re.search(r"^toward ([-\d.]+) ([-\d.]+)", t, re.M)
            self.assertEqual((float(toward.group(1)), float(toward.group(2))),
                             (kit_chest.CHEST["pos"][0], kit_chest.CHEST["pos"][2]), x)
            self.assertIn("loadsave", t)

    def test_items_are_off_in_both_games(self):
        # (the A script's switches go to both games: hookshot.py run reads them from the A script)
        self.assertIn(("LICHII_COOP_ITEMS", "0"), hookshot.header_switches(BOOT % "A"))
        self.assertIn(("LICHII_COOP_DEBUG_FLAGS", "1"), hookshot.header_switches(BOOT % "A"))

    def test_chest_spot_is_the_chest_other_scenario_measurement(self):
        other = os.path.join(AUTOTEST, "scenarios", "chest-other.B.txt")
        with open(other, encoding="utf-8") as f:
            self.assertIn("place %s %s %s" % kit_chest.CHEST["front"], f.read())

    def test_open_script_parses(self):
        hookshot.parse("\n".join(p.strip() for p in kit_chest.OPEN_SCRIPT.split(";")) + "\n")


class Check(unittest.TestCase):
    def test_pass(self):
        lines = kit_chest.check([OFF, OPENED], [OFF])
        self.assertEqual(kit_chest.verdict(lines), "PASS", lines)

    def test_chest_came_to_the_other_game_fails(self):
        lines = kit_chest.check([OFF, OPENED], [OFF, SHARED])
        self.assertEqual(kit_chest.verdict(lines), "FAIL")
        self.assertIn("came here with items off", " ".join(t for _, t in lines))

    def test_items_on_is_not_run(self):
        self.assertEqual(kit_chest.verdict(kit_chest.check([OPENED], [])), "NOT RUN")

    def test_chest_not_opened_is_not_run(self):
        lines = kit_chest.check([OFF], [OFF])
        self.assertEqual(kit_chest.verdict(lines), "NOT RUN")
        self.assertIn("not at the chest's front", " ".join(t for _, t in lines))

    def test_cli_on_two_logs(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = os.path.join(d, "a.txt"), os.path.join(d, "b.txt")
            with open(a, "w") as f:
                f.write(OFF + "\n" + OPENED + "\n")
            with open(b, "w") as f:
                f.write(OFF + "\n")
            self.assertEqual(kit_chest.main(["check", a, b]), 0)
            with open(b, "a") as f:
                f.write(SHARED + "\n")
            self.assertEqual(kit_chest.main(["check", a, b]), 1)


if __name__ == "__main__":
    unittest.main()
