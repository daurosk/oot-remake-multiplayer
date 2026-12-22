#!/usr/bin/env python3
"""live.py's session folder: a Longshot 4 builder ended with its game (only ours), two writers
at once, and the two-game session tools.

    python tools/autotest/tests/test_live_session.py
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import unittest

AUTOTEST = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, AUTOTEST)
import hookshot  # noqa: E402
import kit_session  # noqa: E402
import live  # noqa: E402
import mcp_playtest  # noqa: E402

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


class SessionTools(unittest.TestCase):
    """kit_session.py: the two-game tools, without a game."""

    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = t.name
        self.logs = {x: os.path.join(self.d, x + ".log") for x in "AB"}
        for x in "AB":
            self.write(x, "[hos 1] coop: old line")
        live.write_json(live.session_file(self.d), {"offsets": {}, "started": 0, "games": {
            x: {"pipe": "none-" + x, "log": self.logs[x], "commands": None, "playtest_port": 7000 + i}
            for i, x in enumerate("AB")}})
        self.now = 0.0

    def write(self, x, *lines):
        with open(self.logs[x], "a", encoding="utf-8") as f:
            f.write("".join(ln + "\n" for ln in lines))

    def pipe(self, status, asked=None):
        """A bridge that answers every request with status()."""
        class Pipe:
            closed, events = False, None

            def request(self, cmd, **args):
                if asked is not None:
                    asked.append((cmd, args))
                if self.events is not None and cmd == "subscribe":
                    self.events.append({"event": "map", "map": "field"})
                return status()

            def close(self):
                self.closed = True
        return Pipe()

    def wait(self, status=None, then=None, **kw):
        def sleep(s):
            self.now += s
            if then:
                then()
        return kit_session.wait(self.d, clock=lambda: self.now, sleep=sleep,
                                connect=lambda x: self.pipe(status), **kw)

    def test_lines_since_the_mark(self):
        kit_session.mark(self.d)
        kit_session.mark(self.d, "boss")
        self.write("A", "[hos 2] coop: boss life 64", "[hos 2] vk: noise", "[hos 3] coop: other", "coop: half")
        got = kit_session.lines(self.d, match="boss|half")
        self.assertEqual(got["A"], {"count": 2, "lines": ["coop: boss life 64", "coop: half"]})
        self.assertEqual(got["B"]["count"], 0)
        self.assertEqual(kit_session.lines(self.d, "A", since="start")["A"]["count"], 4)
        kit_session.mark(self.d)
        self.assertEqual(kit_session.lines(self.d, "A")["A"]["count"], 0)
        self.assertEqual(kit_session.lines(self.d, "A", since="boss", max=1)["A"]["lines"], ["coop: half"])
        with self.assertRaisesRegex(ValueError, "kept: boss"):
            kit_session.lines(self.d, since="bos")

    def test_a_log_started_again_is_read_whole(self):
        kit_session.mark(self.d)
        os.remove(self.logs["A"])
        self.write("A", "coop: new")
        self.assertEqual(kit_session.lines(self.d, "A")["A"]["lines"], ["coop: new"])

    def test_wait_for_a_state_that_lasts(self):
        def status():
            return {"game": {"event": self.now < 2, "loading": False}}
        r = self.wait(status, state=kit_session.SETTLED, hold_s=3, timeout_s=20)
        self.assertEqual((r["ok"], r["waited_s"]), (True, 5.0))

    def test_wait_time_out_says_what_was_there(self):
        r = self.wait(lambda: {"map": "field", "game": {"event": True, "loading": False}},
                      player="A", state="event == false", timeout_s=2)
        self.assertFalse(r["ok"])
        self.assertIn("not within 2 s in game A", r["why"])
        self.assertIn("field", r["last"]["A"]["state"])

    def test_wait_for_a_log_line_and_the_fail_line(self):
        kit_session.mark(self.d)
        r = self.wait(player="B", log="door open", then=lambda: self.write("B", "coop: door open"))
        self.assertTrue(r["ok"])
        r = self.wait(log="never", fail="crash", then=lambda: self.write("A", "coop: crash"))
        self.assertEqual((r["ok"], r["line"]), (False, "coop: crash"))

    def test_wait_ends_when_the_game_is_gone(self):
        def gone():
            raise OSError("pipe")
        r = self.wait(gone, state="life == 1")
        self.assertIn("does not answer", r["why"])

    def test_a_field_no_look_has_is_refused(self):
        with self.assertRaisesRegex(Exception, "no field hp"):
            self.wait(state="hp == 1")
        with self.assertRaisesRegex(ValueError, "wait for what"):
            self.wait()

    def test_lower_hits_to_the_target_and_stops_on_no_damage(self):
        boss = {"name": "Boss", "id": 1, "life": 200}

        def hit(row, n):
            row["life"] -= n
        self.assertEqual(kit_session.lower(lambda: dict(boss), lambda r, n: hit(boss, n), 10, lambda s: None),
                         {"ok": True, "life": 10, "hits": 3})
        r = kit_session.lower(lambda: dict(boss), lambda r, n: None, 5, lambda s: None)
        self.assertEqual((r["ok"], r["hits"]), (False, 2))

    def test_arrive_runs_its_steps_in_order_and_names_the_one_that_fails(self):
        did = []

        def player(d, refuse=None, **scripts):
            did.append(scripts)
            return {}
        kw = dict(player_call=lambda *a: did.append(a), player=player, look=lambda d: {}, sleep=lambda s: None,
                  waiter=lambda d, **k: {"ok": True},
                  finder=lambda s, n: {"name": "BossX", "id": 7, "life": 20, "max_life": 90, "dist": 3})
        r = kit_session.arrive(self.d, preset="before-barinade", life=64, place="1 2 3", boss="boss", **kw)
        self.assertEqual((r["ok"], r["done"]), (True, ["preset", "life and place", "boss"]))
        both = "setflag PlayerStatus.Life 64; place 1 2 3"
        self.assertEqual(did, [(None, "preset", {"name": "before-barinade"}), {"a": both, "b": both}])
        kw["waiter"] = lambda d, **k: {"ok": False, "why": "stuck"}
        r = kit_session.arrive(self.d, script="mark x", **kw)
        self.assertEqual((r["ok"], r["step"], r["done"]), (False, "script", []))

    def test_crop_box(self):
        self.assertEqual(kit_session.crop_box("hearts", (2560, 1440)), (40, 40, 680, 860))
        self.assertEqual(kit_session.crop_box([1200, 700, 400, 400], (1280, 720)), (1200, 700, 1280, 720))
        for bad in ("nowhere", [1, 2, 3], [1300, 0, 5, 5]):
            with self.assertRaises(ValueError):
                kit_session.crop_box(bad, (1280, 720))

    def test_actors_matched_by_name_and_nearest_place(self):
        def row(name, x, life=4):
            return {"name": name, "pos": [x, 0, 0], "life": life, "alive": True}
        r = kit_session.match_actors([row("Bat", 0), row("Bat", 10), row("Pot", 1)],
                                     [row("Bat", 10.1), row("Bat", 2, 3), row("Door", 1)])
        self.assertEqual([(p["apart_m"], p["differs"]) for p in r["pairs"]], [(2.0, ["life"])])
        self.assertEqual((r["matched"], r["only_a"], r["only_b"]), (2, ["Pot"], ["Door"]))

    def test_longshot_requests(self):
        asked = []
        kit_session.longshot(self.d, "A", "record", {"path": "x.rec"}, self.pipe(dict, asked))
        self.assertEqual(asked[0][1]["path"], os.path.join(self.d, "x.rec"))
        with self.assertRaisesRegex(ValueError, "quit_game"):
            kit_session.longshot(self.d, "A", "quit")
        with self.assertRaisesRegex(ValueError, "no request fly"):
            kit_session.longshot(self.d, "A", "fly")

    def test_watch_returns_the_events(self):
        asked = []
        r = kit_session.watch(self.d, "A", flags="Key", seconds=0.5, bridge=self.pipe(dict, asked),
                              sleep=lambda s: setattr(self, "now", self.now + s), clock=lambda: self.now)
        self.assertEqual(r["events"], [{"event": "map", "map": "field"}])
        self.assertEqual(asked[0][1], {"events": ["map", "oot", "state"], "flags": ["Key"], "changes": True})

    def test_the_bridge_keeps_events_only_when_asked(self):
        ours, game = socket.socketpair()
        self.addCleanup(game.close)
        b = hookshot.Bridge(ours)
        self.addCleanup(b.close)
        b.events = []
        game.sendall(b'{"event":"map","map":"field"}\n')
        end = time.time() + 5
        while not b.events and time.time() < end:
            time.sleep(0.01)
        self.assertEqual(b.events, [{"event": "map", "map": "field"}])

    def test_server_side(self):
        with self.assertRaisesRegex(ValueError, "no argument seconds for wait"):
            mcp_playtest.call(self.d, "wait", {"seconds": 5})
        self.assertEqual(mcp_playtest.call(self.d, "lines", {"player": "B"})["B"]["count"], 1)
        with self.assertRaisesRegex(RuntimeError, "not within"):
            mcp_playtest.call(self.d, "wait", {"log": "never", "timeout_s": 0})
        self.assertEqual(mcp_playtest.bridge_port(self.d, "p2"), 7001)
        self.assertEqual(mcp_playtest.bridge_port(self.d, "p2", 3), 5032)
        self.assertIn("Next: ", kit_session.with_hint("ConnectionRefusedError: x"))
        self.assertEqual(kit_session.with_hint("KeyError: x"), "KeyError: x")

    def test_setup_is_remembered_only_when_asked(self):
        import kit_setup
        kit_setup._remember(self.d, "p1", {"K": 1})
        kept = kit_setup._memory_file(self.d, "p1")
        mcp_playtest.Game("p1", None, self.d, fresh=False)
        self.assertTrue(os.path.exists(kept))
        mcp_playtest.Game("p1", None, self.d)
        self.assertFalse(os.path.exists(kept))

    def test_attach(self):
        d = os.path.join(self.d, "attached")
        self.assertEqual(live.main(["attach", "--session", d, "--pipe-a", "one", "--port-a", "5001"]), 0)
        s = live.open_session(d)
        self.assertEqual((live.session_tags(s), s["games"]["A"]["pipe"], live.new_lines(d, s, "A")), (["A"], "one", []))
        with self.assertRaises(SystemExit):
            live.main(["attach", "--session", d, "--pipe-a", "one"])

    def test_game_b_alone_is_told_to_the_runner(self):
        class A:
            server, env = None, ()

            def __getattr__(self, name):
                return None
        self.assertIn("--only", live.runner_argv(A(), {"B": "b"}, 1, "p", self.d))
        self.assertNotIn("--only", live.runner_argv(A(), {"A": "a", "B": "b"}, 1, "p", self.d))


if __name__ == "__main__":
    unittest.main()
