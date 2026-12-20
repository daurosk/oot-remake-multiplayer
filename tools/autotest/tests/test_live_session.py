#!/usr/bin/env python3
"""live.py's session folder: a Longshot 4 builder ended with its game (only ours), and two writers at once.

    python tools/autotest/tests/test_live_session.py
"""
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest

AUTOTEST = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, AUTOTEST)
import hookshot  # noqa: E402
import live  # noqa: E402

WRITER = """
import sys
sys.path.insert(0, sys.argv[1])
import live
d, tag = sys.argv[2], sys.argv[3]
for i in range(40):
    s = live.load(d)
    s["offsets"]["%s%d" % (tag, i)] = i
    live.save(d, s)
    live.write_pids(d, {"%s%d" % (tag, i): i + 1})
"""


class Builder(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = t.name
        live.write_json(os.path.join(self.d, "pids.json"), {"builders": {"A": [11, 500], "B": [22, 600]}})
        self.killed, self.now = [], 0.0

    def end(self, x, started):
        def sleep(s):
            self.now += s
        return live.end_builder(self.d, x, killer=self.killed.append, started=started,
                                clock=lambda: self.now, sleep=sleep)

    def test_ends_only_that_games_builder(self):
        self.assertEqual(self.end("A", {11: 500, 22: 600}.get), "builder 11 ended")
        self.assertEqual(self.killed, [11])

    def test_a_reused_pid_is_left(self):
        self.assertIsNone(self.end("A", {11: 999}.get))
        self.assertEqual(self.killed, [])

    def test_one_that_ends_by_itself_is_not_killed(self):
        self.assertIsNone(self.end("A", lambda p: 500 if self.now < 1.0 else None))
        self.assertEqual(self.killed, [])

    def test_no_builder_kept(self):
        self.assertIsNone(self.end("C", {}.get))

    def test_v4_start_keeps_the_builder(self):
        inst = {"program": sys.executable, "profile": "p", "version": self.d, "home": self.d, "cache": ""}
        started = []

        def popen(argv, **kw):
            p = subprocess.Popen([sys.executable, "-c", "pass"])
            self.addCleanup(p.wait)
            started.append(p.pid)
            return p
        game = hookshot.v4_start(inst, {}, os.path.join(self.d, "log.txt"), lambda _: None, popen=popen,
                                 game=lambda b: (os.getpid(), sys.executable))
        self.assertEqual(game.builder[0], started[0])


class Writers(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = t.name
        live.save(self.d, {"offsets": {}, "planned": {}})

    def test_two_processes_lose_nothing(self):
        ps = [subprocess.Popen([sys.executable, "-c", WRITER, AUTOTEST, self.d, tag]) for tag in "AB"]
        for p in ps:
            self.assertEqual(p.wait(timeout=120), 0)
        self.assertEqual(len(live.load(self.d)["offsets"]), 80)
        self.assertEqual(len(live.game_pids(self.d)[0]), 80)
        self.assertEqual(sorted(os.listdir(self.d)), ["pids.json", "session.json"])

    def test_an_old_copy_keeps_the_others_change(self):
        held = live.load(self.d)
        live.plan(self.d, "A", "relaunch")
        held["offsets"]["B"] = 7
        live.save(self.d, held)
        self.assertEqual(live.load(self.d)["planned"], {"A": "relaunch"})
        self.assertEqual(live.load(self.d)["offsets"], {"B": 7})
        back = live.load(self.d)
        live.plan(self.d, "A", None)
        live.save(self.d, back)
        self.assertEqual(live.load(self.d)["planned"], {})

    def test_the_lock_has_a_limit_and_a_dead_writers_goes(self):
        path = os.path.join(self.d, "session.lock")
        open(path, "w").close()
        with self.assertRaises(TimeoutError):
            with hookshot.json_lock(self.d, limit=0.1, stale=60):
                pass
        os.utime(path, (time.time() - 60, time.time() - 60))
        with hookshot.json_lock(self.d, limit=0.1):
            pass
        self.assertFalse(os.path.exists(path))


if __name__ == "__main__":
    unittest.main()
