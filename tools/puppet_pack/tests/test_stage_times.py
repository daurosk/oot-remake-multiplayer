"""Phase 0 of design-pack-parts-0144: the make's "stage <name> <seconds>" lines (build.StageClock)."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from puppet_pack import build  # noqa: E402
import test_puppet_pack as _whole  # noqa: E402  (its made-up romfs; its tests are not collected here)

# The stages of build() in their order (the design's section 1b table; ui-* split the UI stage, check 3).
STAGES = ["setup", "tunics", "look", "characters", "puppets", "native", "actors-small", "ui", "ui-run", "ui-characters-tab",
          "ui-title", "ui-coop-menu-trial", "ui-pause-tab", "ui-coop-menu", "ui-map-icons", "ui-talk", "ui-banner", "ui-chat",
          "ui-form-swap", "form-icons", "pick-icons", "tables", "maps"]


class StageClockTest(unittest.TestCase):
    def test_lines(self):
        said = []
        ticks = iter([0.0, 1.25, 1.25, 4.0])
        c = build.StageClock(said.append, clock=lambda: next(ticks))
        c.end()                    # (nothing running: no line)
        c.start("a")
        c.start("b")               # ends a
        c.end()
        c.end()                    # (once)
        self.assertEqual(said, ["stage a 1.2", "stage b 2.8"])


class StageLinesTest(unittest.TestCase):
    """A whole make on the made-up romfs: every stage once, in order, and no line of the make after the last stage
    ended (the lines cover the make)."""
    setUp = _whole.FullBuildTest.setUp
    tearDown = _whole.FullBuildTest.tearDown
    write = _whole.FullBuildTest.write

    def test_make_is_covered(self):
        said = []
        build.build(self.romfs, os.path.join(self.dir, "mod"), log=said.append, tunics=("red",), look_copies=1)
        lines = [s for s in said if s.startswith("stage ")]
        self.assertEqual([s.split()[1] for s in lines], STAGES)
        for s in lines:
            self.assertGreaterEqual(float(s.split()[2]), 0.0)
        self.assertEqual(said[-1], lines[-1])


if __name__ == "__main__":
    unittest.main()
