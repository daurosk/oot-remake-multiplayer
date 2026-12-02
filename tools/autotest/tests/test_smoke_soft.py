"""Selftests of the smoke HARD/SOFT split (rollout step 9, no game).

HARD (boot, load, connect, pause, no crash) decides the owner's games; SOFT (the pause shot's SSIM score, a title or
load wait past its usual time but arrived) is reported in the RESULT line and never FAILs a test.
"""
import os
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "ingame"))
import pair as P  # noqa: E402
import bt_plugin as B  # noqa: E402
import test_smoke as S  # noqa: E402


class ShotPair(P.Pair):
    """A Pair with stub games: 'shot' answers a path; never_log looks in self.crashed."""

    def __init__(self):
        self.c = {"A": None, "B": None}
        self.shots, self.notes, self.soft = [], [], []
        self.out_dir = None
        self.refs_dir = tempfile.gettempdir()
        self.crashed = set()

    def call(self, x, cmd, **args):
        return {"path": "shot-%s.png" % x}

    def never_log(self, x, text, **kw):
        assert x not in self.crashed, "%s: crash line" % x


def compare_says(why, ok=False, score=None):
    return mock.patch("imagecheck.compare", return_value={"why": why, "ok": ok, "score": score})


class SoftShot(unittest.TestCase):
    def setUp(self):
        import imagecheck  # noqa: F401  (Pillow + scikit-image: the ingame requirements)

    def test_low_score_is_soft_not_fail(self):
        p = ShotPair()
        with compare_says("colour SSIM 0.8100 < 0.90", score=0.81):
            p.check_shot("A", "smoke-pause", soft=True)
        self.assertEqual(len(p.soft), 1)
        self.assertIn("smoke-pause-A", p.soft[0])
        self.assertTrue(p.shots[0]["soft"])

    def test_low_score_without_soft_still_fails(self):
        p = ShotPair()
        with compare_says("colour SSIM 0.8100 < 0.90", score=0.81):
            with self.assertRaises(AssertionError):
                p.check_shot("A", "smoke-pause")
        self.assertEqual(p.soft, [])

    def test_no_ref_stays_no_ref(self):
        p = ShotPair()
        with compare_says("NO-REF: no reference smoke-pause-A.png yet"):
            p.check_shot("A", "smoke-pause", soft=True)
        self.assertEqual(p.soft, [])
        self.assertEqual(p.no_ref(), ["smoke-pause-A"])

    def test_no_shot_file_is_hard(self):
        p = ShotPair()
        with compare_says("no shot file (None)"):
            with self.assertRaises(AssertionError):
                p.check_shot("A", "smoke-pause", soft=True)
        self.assertEqual(p.soft, [])

    def test_good_score_no_soft(self):
        p = ShotPair()
        with compare_says("colour SSIM 0.9700 >= 0.90", ok=True, score=0.97):
            p.check_shot("B", "smoke-pause", soft=True)
        self.assertEqual(p.soft, [])


class LateSoft(unittest.TestCase):
    def waiter(self, fails):
        calls = []

        def wait(n):
            calls.append(n)
            if len(calls) <= fails:
                raise AssertionError("both games at the title: not after %d frames" % n)
            return "there"
        return wait, calls

    def test_on_time_is_clean(self):
        p = ShotPair()
        wait, calls = self.waiter(0)
        self.assertEqual(S._late_soft(p, wait, 1500, 1500), "there")
        self.assertEqual((calls, p.soft), ([1500], []))

    def test_late_but_arrived_is_soft(self):
        p = ShotPair()
        wait, calls = self.waiter(1)
        self.assertEqual(S._late_soft(p, wait, 3600, 1800), "there")
        self.assertEqual(calls, [3600, 1800])
        self.assertEqual(len(p.soft), 1)
        self.assertTrue(p.soft[0].startswith("late: both games at the title"), p.soft)

    def test_never_arrived_is_hard(self):
        p = ShotPair()
        wait, calls = self.waiter(2)
        with self.assertRaises(AssertionError):
            S._late_soft(p, wait, 300, 300)
        self.assertEqual(calls, [300, 300])

    def test_crash_while_late_is_hard_at_once(self):
        p = ShotPair()
        p.crashed.add("B")
        wait, calls = self.waiter(1)
        with self.assertRaises(AssertionError):
            S._late_soft(p, wait, 300, 300)
        self.assertEqual(calls, [300])        # (no second wait on a crashed game)

    def test_budget_timeout_is_not_soft(self):
        p = ShotPair()

        def wait(n):
            raise P.TestTimeout("past the test's budget")
        with self.assertRaises(P.TestTimeout):
            S._late_soft(p, wait, 300, 300)
        self.assertEqual(p.soft, [])


class ResultLine(unittest.TestCase):
    def rows(self, *rs):
        c = {k: 0 for k in B.RESULTS}
        for r in rs:
            c[r["result"]] += 1
        return {"tests": list(rs), "counts": c, "minutes": 8.0}

    def test_pass_with_soft_stays_pass(self):
        s = self.rows({"test": "t::test_boot", "result": "PASS", "why": ""},
                      {"test": "t::test_pause", "result": "PASS", "why": "", "soft": ["shot smoke-pause-A: low"]})
        line = B.result_line(s)
        self.assertTrue(line.startswith("RESULT: PASS (2 tests, 8.0 min)"), line)
        self.assertTrue(line.endswith("; SOFT 1: t::test_pause shot smoke-pause-A: low"), line)

    def test_no_soft_line_unchanged(self):
        s = self.rows({"test": "t1", "result": "PASS", "why": ""})
        self.assertEqual(B.result_line(s), "RESULT: PASS (1 tests, 8.0 min)")

    def test_not_pass_keeps_its_first_and_adds_soft(self):
        s = self.rows({"test": "t1", "result": "FAIL", "why": "boom"},
                      {"test": "t2", "result": "PASS", "why": "", "soft": ["late: x", "late: y"]})
        line = B.result_line(s)
        self.assertTrue(line.startswith("RESULT: NOT PASS (PASS 1, FAIL 1); first: t1 FAIL boom"), line)
        self.assertIn("; SOFT 2: t2 late: x", line)

    def test_summary_soft_list(self):
        rows = [{"test": "a", "soft": ["x"]}, {"test": "b"}, {"test": "c", "soft": ["y", "z"]}]
        self.assertEqual(B.soft_list(rows), [{"test": "a", "what": "x"}, {"test": "c", "what": "y"},
                                             {"test": "c", "what": "z"}])


if __name__ == "__main__":
    unittest.main()
