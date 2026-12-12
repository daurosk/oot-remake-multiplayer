"""Selftests of typing-blink-0121's bridge test (ingame/test_typing_blink.py + ingame/fakes/chat_typing.py), no game:
fake bridges. Owner typing-blink-0121. Run by test_ingame.py's load_tests (CI: python tools/autotest/tests/test_ingame.py)."""
import os
import shutil
import socket
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_ingame as T   # noqa: E402
sys.path.insert(0, T.INGAME)
import pair as P          # noqa: E402

pytest_run, summary, results = T.pytest_run, T.summary, T.results

TEST = "test_typing_line_steady"


class TypingBlink(unittest.TestCase):
    """NO-REF, then PASS once refs are adopted; FAIL when the banner is opened again while it shows, or the game shuts
    it and it is opened again (fakes/chat_typing.py BT_FAKE_TYPING); SETUP-FAIL on a module without the banner state."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_it(self, tag, env=None):
        out = os.path.join(self.tmp, tag)
        p = pytest_run(["test_typing_blink.py", "--fake", "--no-rerun", "--out", out, "-q", "-p", "no:cacheprovider"],
                       env=env)
        return p, summary(out)

    def refs(self):
        p, s = self.run_it("first")
        self.assertEqual(results(s), {TEST: "NO-REF"}, p.stdout[-2000:])
        new = os.path.join(self.tmp, "first", "lane1", "new")
        self.assertEqual(sorted(os.listdir(new)),
                         sorted("typing-banner-%d-%s.png" % (n, x) for n in (1, 2) for x in "AB"))
        refs = os.path.join(self.tmp, "refs")
        os.makedirs(refs)
        for f in os.listdir(new):
            shutil.copyfile(os.path.join(new, f), os.path.join(refs, f))
        return refs

    def test_no_ref_then_pass_then_blinks_fail(self):
        refs = self.refs()
        p, s = self.run_it("ok", env={"BT_FAKE_REFS": refs})
        self.assertEqual(results(s), {TEST: "PASS"}, p.stdout[-2000:])
        for bug in ("reopen", "shut", "type"):
            p, s = self.run_it("bug-" + bug, env={"BT_FAKE_REFS": refs, "BT_FAKE_TYPING": bug})
            self.assertEqual(results(s), {TEST: "FAIL"}, p.stdout[-2000:])
            self.assertIn("the typed line blinked", p.stdout)

    def test_setup_fail_without_the_banner_state(self):
        p, s = self.run_it("nostate", env={"BT_FAKE_TYPING": "nostate"})
        self.assertEqual(results(s), {TEST: "SETUP-FAIL"}, p.stdout[-2000:])


class FakeWallClock(unittest.TestCase):
    """fix-typing-blink-flaky: the fake lane's budgets count the seconds it ran (pair.FakeWall). Build 48325931177
    attempt 1: the CI job tree stopped ~5.5 min (tools/ci-freeze.sh) inside the 15 s real-time window of a child
    test_typing_blink.py run: 'timeout after 240 s: pause'."""

    def wall(self):
        now = [100.0]
        return P.FakeWall(clock=lambda: now[0], tick=False), now

    def test_normal_time_counts_in_full(self):
        w, now = self.wall()
        for _ in range(10):
            now[0] += 0.5
            w.now()
        self.assertAlmostEqual(w.now(), 5.0)

    def test_a_stopped_process_counts_only_the_cap(self):
        w, now = self.wall()
        now[0] += 1.0
        w.now()
        now[0] += 345.0                       # (the job tree SIGSTOPped)
        self.assertAlmostEqual(w.now(), 1.0 + P.FakeWall.MAX_GAP_S)
        d = P.Deadline(240, clock=w.now)
        now[0] += 345.0
        self.assertGreater(d.left(), 200)     # (a stall alone never spends a budget)

    def test_sleep_is_stepped(self):
        w, now = self.wall()
        w.sleep(15)
        self.assertAlmostEqual(w.now(), 15.0)
        self.assertEqual(now[0], 100.0)       # (no wall second spent)

    def test_time_spent_waiting_counts(self):
        w = P.FakeWall()
        try:
            t0 = w.now()
            ev = threading.Event()
            ev.wait(0.3)                      # (blocked, as on a reply's socket)
            self.assertGreaterEqual(w.now() - t0, 0.29)
        finally:
            w.close()

    def test_a_reply_after_a_stop_is_still_read(self):
        """A reply that comes after more wall seconds than its wait, while the run clock stood still (the process
        stopped): read, not a socket timeout (the fixed tree's first freeze repro: 'TimeoutError: timed out')."""
        import playtest_client as pc
        a, b = socket.socketpair()
        try:
            c = pc.Client(1)
            c.sock, c.rfile = a, a.makefile("rb")
            c.clock, c.SLICE_S = (lambda: 5.0), 0.05
            t = threading.Timer(0.5, lambda: b.sendall(b'{"id":1,"ok":true}\n'))
            t.start()
            self.assertEqual(c._send("state", 0.2, {}), {"id": 1, "ok": True})
            t.join()
            c.clock = None             # (the real lane: one wall-clock socket wait)
            with self.assertRaises(socket.timeout):
                c._send("state", 0.2, {})
        finally:
            a.close()
            b.close()

    def test_the_fake_lane_clients_wait_on_its_clock(self):
        w = P.FakeWall(tick=False)
        p = P.Pair({"A": {"port": 1, "log": os.devnull}}, client=lambda port, timeout: type("C", (), {})(), wall=w)
        self.assertEqual(p.c["A"].clock, w.now)
        self.assertIsNone(getattr(P.Pair({"A": {"port": 1, "log": os.devnull}},
                                         client=lambda port, timeout: type("C", (), {"clock": None})()).c["A"], "clock"))

    def test_the_real_lane_is_wall_seconds(self):
        self.assertIs(P.Pair.wall.now, time.monotonic)
        self.assertIs(P.Pair.wall.sleep, time.sleep)


if __name__ == "__main__":
    unittest.main()
