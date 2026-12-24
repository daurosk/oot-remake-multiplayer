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
from unittest import mock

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
        cut = kit_session.lines(self.d, "A", match="boss|half", since="boss", max=1, first=True)["A"]
        self.assertEqual((cut["count"], cut["lines"]), (2, ["coop: boss life 64"]))   # filtered first, then cut
        self.assertIn("1 newer lines", cut["left_out"])
        self.assertIn("2 older lines", kit_session.lines(self.d, "A", since="boss", max=1)["A"]["left_out"])
        with self.assertRaisesRegex(ValueError, "kept: boss"):
            kit_session.lines(self.d, since="bos")

    def test_a_log_started_again_is_read_whole(self):
        kit_session.mark(self.d)
        os.remove(self.logs["A"])
        self.write("A", "coop: new")
        self.assertEqual(kit_session.lines(self.d, "A")["A"]["lines"], ["coop: new"])

    def test_wait_for_a_state_that_lasts(self):
        def status():
            return {"frame": self.now, "game": {"event": self.now < 2, "loading": False}}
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

    def test_wait_then_sends_its_lines_the_moment_the_line_shows(self):
        sent = []
        kit_session.mark(self.d)
        with mock.patch.object(kit_session.live, "do", lambda a: sent.append((a.player, a.script)) or {}):
            r = kit_session.wait(self.d, player="B", log="anim Run", then="setflag PlayerStatus.Life 64; hit Boss 1 real",
                                 clock=lambda: self.now, sleep=lambda s: self.write("B", "coop: anim Run"),
                                 connect=lambda x: self.pipe(None))
        self.assertEqual((r["ok"], r["then"]), (True, {"B": "sent"}))
        self.assertEqual(sent, [("B", "setflag PlayerStatus.Life 64\nhit Boss 1 real\n")])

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
                         {"ok": True, "life": 10, "hits": 4})   # (1 to find the moment, then 80, 80, 29)
        r = kit_session.lower(lambda: dict(boss), lambda r, n: None, 5, lambda s: None)
        self.assertEqual((r["ok"], r["hits"]), (False, 10))

    def test_lower_leaves_no_big_hit_to_land_late(self):
        boss, asked = {"name": "Boss", "id": 1, "life": 24}, []

        def hit(row, n):   # the intro: the first three hits are not taken
            asked.append(n)
            if len(asked) > 3:
                boss["life"] -= n
        r = kit_session.lower(lambda: dict(boss), hit, 4, lambda s: None)
        self.assertEqual((r["ok"], r["life"], asked), (True, 4, [1, 1, 1, 1, 19]))

        def late(s):
            if s == 2.0:
                boss["life"] = 1
        boss["life"] = 24
        r = kit_session.lower(lambda: dict(boss), hit, 4, late)
        self.assertEqual((r["ok"], r["life"]), (False, 1))
        self.assertIn("landed late", r["why"])

    def test_arrive_runs_its_steps_in_order_and_names_the_one_that_fails(self):
        did = []

        def player(d, refuse=None, **scripts):
            did.append(scripts)
            return {}
        kw = dict(player_call=lambda *a: did.append(a), player=player, look=lambda d: {}, sleep=lambda s: None,
                  waiter=lambda d, **k: {"ok": True},
                  finder=lambda s, n, x="A", near=None: {"name": "BossX", "id": 7, "life": 20, "max_life": 90, "dist": 3})
        with self.assertRaisesRegex(ValueError, "inside each other"):
            kit_session.arrive(self.d, place="1 2 3", **kw)
        self.assertEqual(did, [])
        r = kit_session.arrive(self.d, preset="before-barinade", life=64, place_a="1 2 3", place_b="3 2 3", boss="boss", **kw)
        self.assertEqual((r["ok"], r["done"]), (True, ["preset", "life and place", "boss"]))
        both = "setflag PlayerStatus.Life 64; place %d 2 3"
        self.assertEqual(did, [(None, "preset", {"name": "before-barinade"}), {"a": both % 1, "b": both % 3}])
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
        self.assertEqual(asked[0][1]["path"], os.path.join(self.d, "recordings", "x.rec"))
        kit_session.longshot(self.d, "A", "record", {}, self.pipe(dict, asked))   # never the player's own folder
        self.assertEqual(os.path.dirname(asked[1][1]["path"]), os.path.join(self.d, "recordings"))
        kit_session.longshot(self.d, "A", "record", {"action": "stop"}, self.pipe(dict, asked))
        self.assertNotIn("path", asked[2][1])
        with self.assertRaisesRegex(ValueError, "quit_game"):
            kit_session.longshot(self.d, "A", "quit")
        with self.assertRaisesRegex(ValueError, "no request fly"):
            kit_session.longshot(self.d, "A", "fly")

    def test_watch_returns_the_events(self):
        asked = []
        r = kit_session.watch(self.d, "A", flags="Key", seconds=0.5, bridge=self.pipe(dict, asked),
                              sleep=lambda s: setattr(self, "now", self.now + s), clock=lambda: self.now)
        self.assertEqual(r["events"], [{"event": "map", "map": "field"}])
        self.assertEqual(asked[0][1], {"events": ["game", "map", "state"], "flags": ["Key"], "every": 6})
        with self.assertRaisesRegex(ValueError, "events are of"):   # (Longshot's own names: its control-bridge.md)
            kit_session.watch(self.d, "A", events="oot", bridge=self.pipe(dict))

    def test_watch_keeps_flag_changes_and_no_names(self):
        def look(frame, v):
            return {"event": "game", "sub": 1, "frame": frame, "game": {"pos": [frame, 0, 0], "flags": {"Key": v}}}
        r = kit_session._tidy([look(6, 1), look(12, 1), look(18, 2)], "Key")
        self.assertEqual([(e["frame"], e["flags"]) for e in r], [(6, {"Key": 1}), (18, {"Key": 2})])
        home = os.path.join(os.path.abspath(os.sep), "Users", "tester")
        with mock.patch.object(kit_session.os.path, "expanduser", return_value=home):
            line = "save in %s and %s, by Tester; testers" % (os.path.join(home, "x"), home.replace("\\", "/") + "/y")
            r = kit_session._tidy([{"event": "log", "line": line}], None)
        self.assertEqual(r[0]["line"], "save in %s and ~/y, by <user>; testers" % os.path.join("~", "x"))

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

    # --- nothing passes that was not seen (the review of the two-game tools) ---

    def session(self, **change):
        s = live.load(self.d)
        for k, v in change.items():
            s["games"][k].update(v) if v else s["games"].pop(k)
        live.save(self.d, s)

    def arrive(self, rows=None, **kw):
        """arrive with every game answering; rows(game) is the boss that game sees."""
        kw = dict(dict(player_call=lambda *a: {}, player=lambda d, **k: {}, sleep=lambda s: None, timeout_s=0,
                       waiter=lambda d, **k: {"ok": True}, look=lambda d: {"A": "field", "B": "field"},
                       finder=lambda s, name, x="A", near=None: rows(x)), **kw)
        return kit_session.arrive(self.d, **kw)

    def test_a_preset_never_reaches_a_game_outside_the_session(self):
        opened = []

        class Client:
            def __init__(self, port, **kw):
                opened.append(port)
                raise OSError("a test opens no game")
        old, mcp_playtest.pc.Client = mcp_playtest.pc.Client, Client
        self.addCleanup(setattr, mcp_playtest.pc, "Client", old)
        run = mcp_playtest.session_player_call(self.d)
        self.session(B={"playtest_port": None})
        with self.assertRaisesRegex(ValueError, "game B has no play-test bridge port.*attach.*--port-b"):
            run(None, "preset", {"name": "x"})
        self.session(B=None)
        with self.assertRaisesRegex(ValueError, "game B is not in this session"):
            run("p2", "hit", {})
        self.assertEqual(opened, [])
        with self.assertRaises(OSError):
            run(None, "preset", {"name": "x"})
        self.assertEqual(opened, [7000])

    def test_a_missing_shot_is_a_failure(self):
        def take(s, x, path):
            if x == "B":
                return "no shot: busy"
            with open(path, "wb") as f:
                f.write(b"png")
            return path
        old, live.take_shot = live.take_shot, take
        self.addCleanup(setattr, live, "take_shot", old)
        r = kit_session.shots(self.d, crop="hearts")
        self.assertFalse(r["ok"])
        self.assertIn("game B: no shot: busy", r["why"])
        self.assertNotIn("crop", r)
        r = self.arrive(script="mark x", shot=True)
        self.assertEqual((r["ok"], r["step"]), (False, "shot"))

    def test_arrive_checks_the_boss_in_both_games(self):
        def boss(life):
            return {"name": "BossX", "id": 7, "life": life, "max_life": 90, "dist": 3}
        r = self.arrive(lambda x: boss(20) if x == "A" else None, boss="boss")
        self.assertEqual((r["ok"], r["step"]), (False, "boss"))
        self.assertIn("game B", r["why"])
        r = self.arrive(lambda x: boss(4 if x == "A" else 20), boss="boss", boss_life=4)
        self.assertEqual((r["ok"], r["step"]), (False, "boss_life"))
        self.assertIn("B 20", r["why"])
        r = self.arrive(lambda x: boss(4), boss="boss", boss_life=4)
        self.assertEqual((r["ok"], r["boss"]["life"]), (True, {"A": 4, "B": 4}))
        r = self.arrive(lambda x: boss(4), boss="boss", look=lambda d: {"A": "field", "B": "no answer: gone"})
        self.assertEqual((r["ok"], r["step"]), (False, "look"))

    def test_arrive_fails_when_the_presets_boss_does_not_come(self):
        r = self.arrive(lambda x: None, preset="before-ganondorf")
        self.assertEqual((r["ok"], r["step"], r["done"]), (False, "boss", ["preset"]))
        self.assertIn("Enemy_DungeonBoss_Ganondorf", r["why"])
        r = self.arrive(preset="before-morpha")   # (before the door: no boss yet, and that is said)
        self.assertTrue(r["ok"])
        self.assertIn("NOT checked", r["boss_check"])

    def test_arrive_sends_one_game_in_first(self):
        ran = []

        def play(d, refuse=None, **scripts):
            ran.append(scripts)
            return {}

        def rows(x):
            here = x == "B" or len(ran) > 1        # (A has the boss only once it went in too)
            return {"name": "BossX", "id": 7, "life": 9, "owner": 2} if here and ran else None
        r = self.arrive(rows, script="stick 0 1 60", boss="boss", first="B", look_away=True, player=play)
        self.assertTrue(r["ok"], r)
        self.assertEqual(ran, [{"b": "stick 0 1 60"}, {"a": "stick 0 1 60; " + kit_session.LOOK_AWAY}])
        self.assertEqual((r["order"], r["boss"]["owner"]), (["B", "A"], {"A": 2, "B": 2}))
        del ran[:]
        r = self.arrive(lambda x: None, script="mark x", boss="boss", first="A", player=play)
        self.assertEqual((r["ok"], r["step"], len(ran)), (False, "script in order", 1))
        self.assertIn("game B was not sent", r["why"])
        for bad in (dict(first="A", boss="boss"), dict(first="C", script="mark x", boss="boss"),
                    dict(look_away=True, script="mark x")):
            with self.assertRaises(ValueError, msg=bad):
                self.arrive(lambda x: None, **bad)

    def test_wait_with_no_time_still_looks_twice(self):
        def status():
            return {"frame": self.now, "game": {"event": False, "loading": False}}
        r = self.wait(status, player="A", state=kit_session.SETTLED, timeout_s=0)
        self.assertTrue(r["ok"], r)

    def test_wait_without_a_mark_starts_at_the_call(self):
        r = self.wait(player="A", log="old line", timeout_s=2)
        self.assertFalse(r["ok"])
        self.assertIn("the log's end at this call", r["read_from"]["A"])
        self.assertTrue(self.wait(player="A", log="old line", since="start")["ok"])

    def test_a_log_started_again_and_longer_than_the_mark_loses_nothing(self):
        kit_session.mark(self.d)
        with open(self.logs["A"], "w", encoding="utf-8") as f:
            f.write("coop: crash at the start\n" + "coop: more\n" * 9)
        self.assertEqual(kit_session.lines(self.d, "A")["A"]["count"], 10)
        r = self.wait(player="A", log="never", fail="crash", timeout_s=2)
        self.assertEqual(r["line"], "coop: crash at the start")
        self.assertIn("started again", r["read_from"]["A"])
        kit_session.mark(self.d, "m")
        live.forget_marks(self.d, "A")   # (relaunch: the new log is after every mark)
        self.assertEqual(kit_session.lines(self.d, "A", since="m")["A"]["count"], 10)

    def test_a_frozen_game_is_not_settled(self):
        st = {"frame": 5, "game": {"event": False, "loading": False}}
        for hold_s in (0, 3):
            self.now = 0.0
            r = self.wait(lambda: st, state=kit_session.SETTLED, hold_s=hold_s, timeout_s=20)
            self.assertFalse(r["ok"])
            self.assertIn("held or frozen", r["why"])

    def test_recordings_stay_in_the_session_folder(self):
        for bad in ("C:/x.rec", "../x.rec", "a/b.rec", "c:x"):
            with self.assertRaisesRegex(ValueError, "file name"):
                kit_session.longshot(self.d, "A", "play", {"path": bad}, self.pipe(dict))

    def test_a_missing_log_is_said(self):
        self.session(A={"log": self.logs["A"] + ".gone"})
        for look in (lambda: kit_session.lines(self.d, "A"), lambda: self.wait(player="A", log="x")):
            with self.assertRaisesRegex(ValueError, "log file of game A is not there"):
                look()

    def test_an_attached_session_says_what_it_cannot_do(self):
        s = live.load(self.d)
        s["attached"] = True
        s["games"]["A"]["log"] = None
        live.save(self.d, s)
        args = mcp_playtest.Args(session=self.d, player="A", kill=False, tag="t")
        # quit_game asks over the control pipe (no process id here); `kill` cannot be done
        asked, up = [], [True, False]
        r = live.quit_attached(self.d, args, lambda _s, x: asked.append(x), 5, lambda: 0, lambda _: None,
                               gone=lambda _s, x: not up.pop(0))
        self.assertEqual((asked, r["player"]), (["A"], "A"), r)
        args.kill = True
        self.assertIn("no process to kill", live.quit_one(args)["error"])
        args.kill = False
        with self.assertRaisesRegex(SystemExit, "was attached.*--log-a"):
            live.wait_log(self.d, "A", "x")
        with self.assertRaisesRegex(SystemExit, "was attached.*--commands-a"):
            live.checkpoint(args)

    def test_compare_says_maps_and_what_it_left_out(self):
        def client(x):
            class C:
                def world(self):
                    rows = [{"name": "N%d%s" % (i, x), "pos": [0, 0, 0]} for i in range(70)]
                    return {"world": {"actors": rows}}

                def close(self):
                    pass
            return C()
        r = kit_session.compare(self.d, client=client, where=lambda s, x: "field")
        self.assertEqual(r["left_out"], {"only_a": 10, "only_b": 10})
        self.assertNotIn("ok", r)
        self.assertIn("different maps", kit_session.compare(self.d, client=client, where=lambda s, x: x)["why"])

    def test_a_session_with_one_game(self):
        s = live.load(self.d)
        del s["games"]["B"]
        live.write_json(live.session_file(self.d), s)
        with self.assertRaisesRegex(ValueError, "needs two games.*only game A"):
            mcp_playtest.call(self.d, "compare", {})
        self.assertEqual(mcp_playtest._one_game(self.d, "watch", {"seconds": 1}), {"seconds": 1, "player": "A"})
        self.assertEqual(mcp_playtest._one_game(self.d, "lines", {}), {})     # no `player` needed: left alone
        with self.assertRaisesRegex(ValueError, "not in this session \\(it has A\\)"):
            mcp_playtest.call(self.d, "both", {"b": "wait 1"})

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
        asked = []

        class Pipe:
            @staticmethod
            def connect(pipe, timeout=0):
                asked.append(pipe)
                if pipe == "gone":
                    raise FileNotFoundError(pipe)
                return Pipe()

            def close(self):
                pass
        old, live.hookshot.Bridge = live.hookshot.Bridge, Pipe
        self.addCleanup(setattr, live.hookshot, "Bridge", old)
        d = os.path.join(self.d, "attached")

        def attach(*more):
            return live.main(["attach", "--session", d, *more])
        for bad in (("--pipe-a", "gone"), ("--pipe-a", "one", "--port-b", "5002"),
                    ("--pipe-a", "one", "--log-a", os.path.join(self.d, "none.log")),
                    ("--pipe-a", "one", "--commands-a", os.path.join(self.d, "none", "c.txt"))):
            with self.assertRaises(SystemExit):
                attach(*bad)
        self.assertFalse(os.path.exists(d))
        self.assertEqual(attach("--pipe-a", "one", "--port-a", "5001"), 0)
        s = live.open_session(d)
        self.assertEqual((live.session_tags(s), s["games"]["A"]["pipe"], live.new_lines(d, s, "A")), (["A"], "one", []))
        with self.assertRaises(SystemExit):
            attach("--pipe-a", "one")

    def test_game_b_alone_is_told_to_the_runner(self):
        class A:
            server, env = None, ()

            def __getattr__(self, name):
                return None
        self.assertIn("--only", live.runner_argv(A(), {"B": "b"}, 1, "p", self.d))
        self.assertNotIn("--only", live.runner_argv(A(), {"A": "a", "B": "b"}, 1, "p", self.d))


if __name__ == "__main__":
    unittest.main()
