"""Tests for tools/autotest/hookshot.py against a fake Hookshot bridge (no game needed).

The fake speaks the bridge's protocol (Hookshot docs/control.md: newline-delimited JSON, replies by id) over a socket
pair, keeps the inputs it was sent, serves guest memory from a dict and moves a fake Link by the left stick, turned by
a camera angle the player does not know."""
import glob
import json
import math
import os
import re
import shutil
import socket
import struct
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import hookshot as hs  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", ".."))   # (tools: puppet_pack, PackStartTest)

HERE = os.path.dirname(os.path.abspath(__file__))
GAMEUI = 0x1000200000


class FakePlacement:
    """placement.py with no real monitor: check_display answers for any name, place_pids records its calls (a CI
    runner has no DISPLAY2, and a test must not move a real window)."""
    calls, saved = [], None

    @classmethod
    def install(cls):
        cls.calls = []
        cls.saved = (hs.placement.check_display, hs.placement.place_pids)

        def place(pids, display=None, topmost=False, wait=0.0, step=0.25, slots=None, count=None):
            cls.calls.append({"pids": list(pids), "display": display, "slots": list(slots), "count": count})
            return []
        hs.placement.check_display = lambda arg=None: {"name": "\\\\.\\" + (arg or "DISPLAY2"), "work": (0, 0, 1920, 1032)}
        hs.placement.place_pids = place
        return cls.calls

    @classmethod
    def restore(cls):
        hs.placement.check_display, hs.placement.place_pids = cls.saved


class Clock:
    """Time that moves only when slept."""

    def __init__(self):
        self.t = 1000.0
        self.lock = threading.Lock()

    def __call__(self):
        with self.lock:
            return self.t

    def sleep(self, s):
        with self.lock:
            self.t += max(s, 0.001)


class FakeGame:
    def __init__(self, clock=None, mem=True, camera=0.0, refuse_teleports=0, drop_teleports=0, maps=None,
                 redirect=None, link_stays_child=False):
        self.clock = clock or Clock()
        self.age = "child"       # Link's age (status game.age): the map's, after a teleport, unless link_stays_child
        self.link_stays_child = link_stays_child
        self.redirect = redirect or {}   # asked map -> the map the bridge sends to (its age: _Adult in a child game)
        self.maps = maps         # the bridge's own list of maps (None: any); another is not_found
        self.mem = mem
        self.camera = camera
        self.refuse = refuse_teleports
        self.drop = drop_teleports   # sent but dropped by the game (Longshot rc.3: "result 0")
        self.map = "KokiriForest_Child"
        self.got = []            # (time, request)
        self.held = []           # inputs not let go: requests
        self.held_by = {}        # id(request) -> the connection that sent it (a release lets go of its own only)
        self.pos = [0.0, 0.0, 0.0]
        self.moved_at = None
        self.state = "menu"
        self.presses_to_play = 3
        self.speed = 3.0         # metres a second at full stick
        self.lock = threading.Lock()
        self.conns = []
        self.bridges = []

    # Link moves by the newest left stick, turned by the camera (stick up = away from the camera = world -z at 0).
    def _move(self):
        now = self.clock()
        if self.moved_at is not None:
            dt = now - self.moved_at
            sticks = [r for r in self.held if r["cmd"] == "stick" and r.get("stick", "L") == "L"]
            if sticks:
                sx, sy = sticks[-1]["x"], sticks[-1]["y"]
                a = math.atan2(sy, sx) + self.camera
                m = min(1.0, math.hypot(sx, sy)) * self.speed * dt
                self.pos[0] += math.cos(a) * m
                self.pos[2] -= math.sin(a) * m
        self.moved_at = now

    def answer(self, req, conn=None):
        cmd = req.get("cmd")
        base = {"id": req.get("id"), "ok": True, "frame": 100}
        with self.lock:
            self.got.append((self.clock(), req))
            self._move()
            if cmd in ("press", "stick", "sequence"):
                if req.get("wait", True) is not False:
                    return dict(base, ok=False, error="bad_request", message="test wants wait false")
                if cmd == "press" and "A" in req.get("buttons", []) and self.state != "play":
                    self.presses_to_play -= 1
                    if self.presses_to_play <= 0:
                        self.state = "play"
                self.held.append(req)
                self.held_by[id(req)] = conn
                return dict(base, queued=1, frames=req.get("frames", 8))
            if cmd == "release":
                # Longshot docs/control.md: the caller's inputs are let go; another connected client's stay.
                kept = [r for r in self.held if self.held_by.get(id(r)) is not conn]
                n, self.held = len(self.held) - len(kept), kept
                return dict(base, released=n, all=False)
            if cmd == "status":
                return dict(base, state=self.state, map="KokiriForest_Child" if self.state == "play" else None,
                            game={"event": False, "loading": False, "age": self.age})
            if cmd == "mem_read":
                if not self.mem:
                    return dict(base, ok=False, error="forbidden", message="HOS_CONTROL_MEM")
                addr, size = req["addr"], req["size"]
                if addr == hs.MAIN_BASE + hs.GAMEUI_SLOT and size == 8:
                    return dict(base, data=struct.pack("<Q", GAMEUI).hex())
                if addr == GAMEUI + hs.POS_VALID:
                    data = b"\x01" + b"\x00" * (hs.POS - hs.POS_VALID - 1) + struct.pack("<3f", *self.pos)
                    return dict(base, data=data[:size].hex())
                return dict(base, ok=False, error="out_of_range", message="")
            if cmd == "teleport":
                if self.maps is not None and req["to"] not in self.maps:
                    return dict(base, ok=False, error="not_found", message="to: a destination's index or map")
                if self.refuse > 0:
                    self.refuse -= 1
                    return dict(base, ok=False, error="refused", message="a map loading")
                if req["to"] in self.redirect:
                    self.map = self.redirect[req["to"]]
                    return dict(base, teleport=1, sent=True, accepted=False, map=self.map)
                if self.drop > 0:
                    self.drop -= 1
                    return dict(base, teleport=1, sent=True, accepted=False, map=req["to"])
                self.map = req["to"]
                if not self.link_stays_child and req["to"].endswith("_Adult"):
                    self.age = "adult"
                return dict(base, teleport=1, sent=True, accepted=True, map=req["to"])
            if cmd == "wait" and req.get("event") == "map":
                if req.get("map", "").lower() == self.map.lower():
                    return dict(base, state="play", waited=1, map=self.map)
                self.clock.t += req.get("timeout", 60)
                return dict(base, ok=False, error="timeout", message="map", state="play", map=self.map)
            if cmd in ("pause", "step", "resume"):
                self.frame = getattr(self, "frame", 100) + (req.get("frames", 0) if cmd == "step" else 0)
                return dict(base, frame=self.frame, paused=cmd != "resume")
            if cmd in ("shot", "wait", "quit"):
                return dict(base)
            return dict(base, ok=False, error="unknown_cmd", message=cmd)

    def serve(self, sock):
        buf = b""
        while True:
            try:
                chunk = sock.recv(65536)
            except OSError:
                return
            if not chunk:
                return
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                reply = self.answer(json.loads(line), sock)
                try:
                    sock.sendall((json.dumps(reply) + "\n").encode())
                except OSError:   # (close() shut this end while a reply was due: CI 46084613753's Errno 9 traceback)
                    return

    def connect(self):
        a, b = socket.socketpair()
        self.conns += [b]
        threading.Thread(target=self.serve, args=(b,), daemon=True).start()
        bridge = hs.Bridge(a)
        self.bridges.append(bridge)
        return bridge

    def close(self):
        for b in self.bridges:
            b.close()
        for c in self.conns:
            c.close()

    def cmds(self, *names):
        return [r for _, r in self.got if r["cmd"] in names]


def play(text, game=None, **kw):
    game = game or FakeGame()
    log = hs.Log()
    shots = []
    b = game.connect()
    p = hs.Player(b, log, shot=shots.append, connect=game.connect, clock=game.clock, sleep=game.clock.sleep, **kw)
    end = p.play(hs.parse(text))
    for t in p.warps:
        t.join(5)
    game.close()
    return game, log, shots, p, end


class CopyLogTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        with open(os.path.join(self.tmp, "game-out-B.txt"), "w", encoding="utf-8") as f:
            f.write("coop: connected\n")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_a_held_file_is_tried_again(self):
        real, calls = shutil.copy2, []

        def flaky(src, dst):
            calls.append(src)
            if len(calls) == 1:
                raise PermissionError(32, "used by another process")
            return real(src, dst)

        said = []
        shutil.copy2 = flaky
        try:
            self.assertTrue(hs.copy_log(self.tmp, "B", self.tmp, said.append, sleep=lambda s: None))
        finally:
            shutil.copy2 = real
        self.assertEqual(len(calls), 2)
        self.assertEqual(said, [])
        self.assertTrue(os.path.isfile(os.path.join(self.tmp, "hookshot_log-B.txt")))

    def test_a_copy_that_keeps_failing_is_said_and_does_not_raise(self):
        # testkit-0116-3 smoke: a failed copy raised out of run()'s finally after "scenario played" (exit 1).
        real = shutil.copy2

        def broken(src, dst):
            raise PermissionError(32, "used by another process")

        said = []
        shutil.copy2 = broken
        try:
            self.assertFalse(hs.copy_log(self.tmp, "B", self.tmp, said.append, tries=3, sleep=lambda s: None))
        finally:
            shutil.copy2 = real
        self.assertEqual(len(said), 1)
        self.assertIn("B: game log not copied to hookshot_log-B.txt after 3 tries (PermissionError", said[0])


class ParseTest(unittest.TestCase):
    def test_verbs(self):
        steps = hs.parse("""# comment
            wait 120
            hold LSTICK_UP+A 90 mid   # dash
            press ZR+A 10
            press B
            stick 0.5 -1 60 B
            rstick -1 0 30
            goto -7.5 71.1 1.5 600
            toward 1 2 8 A
            warp KakarikoVillage_Child Kakariko_WellSide
            chat /teleport  Saria
            mark done
            wear boots HoverBoot
            dress all
            setflag Rupee 50
            hit Enemy_DungeonBoss_Gohma 2
            stun Enemy_DungeonBoss_Gohma
        """)
        kinds = [s.kind for s in steps]
        self.assertEqual(kinds, ["timed", "timed", "timed", "timed", "timed", "timed", "timed", "timed", "goto",
                                 "toward", "warp", "chat", "mark", "wear", "dress", "setflag", "hit", "stun"])
        self.assertEqual(steps[0].ticks, 120)
        self.assertEqual((steps[1].buttons, steps[1].left, steps[1].ticks, steps[1].name), (["A"], (0, 1), 90, "mid"))
        self.assertEqual((steps[2].buttons, steps[2].ticks), (["ZR", "A"], 10))
        self.assertEqual((steps[3].buttons, steps[3].ticks), ([], 10))   # the let-go half
        self.assertEqual(steps[4].ticks, hs.PRESS_TICKS)
        self.assertEqual((steps[6].left, steps[6].buttons), ((0.5, -1.0), ["B"]))
        self.assertEqual(steps[7].right, (-1.0, 0.0))
        self.assertEqual((steps[8].x, steps[8].z, steps[8].radius, steps[8].ticks), (-7.5, 71.1, 1.5, 600))
        self.assertEqual((steps[9].ticks, steps[9].buttons), (8, ["A"]))
        self.assertEqual((steps[10].name, steps[10].start), ("KakarikoVillage_Child", "Kakariko_WellSide"))
        self.assertEqual(steps[11].name, "/teleport  Saria")
        self.assertEqual((steps[13].start, steps[13].name), ("boots", "HoverBoot"))
        self.assertEqual((steps[16].name, steps[16].start), ("Enemy_DungeonBoss_Gohma", "2"))
        self.assertEqual((steps[14].kind, steps[14].name), ("dress", "all"))
        self.assertEqual(steps[17].name, "Enemy_DungeonBoss_Gohma")
        self.assertIn("hit", hs.MODULE_ONLY)   # module steps, as coop_testinput.cpp reads them
        self.assertIn("stun", hs.MODULE_ONLY)

    def test_menu_step_goes_to_the_module(self):
        steps = hs.parse("menu Customize\nmenu close\nmenu Host\nmenu Paste\n")
        self.assertEqual([(s.kind, s.name) for s in steps], [("menu", "customize"), ("menu", "close"), ("menu", "host"), ("menu", "paste")])
        self.assertIn("menu", hs.MODULE_ONLY)
        # gear-link: a look part chosen and worn (the module's MENU parser takes the same words)
        self.assertEqual([(s.kind, s.name) for s in hs.parse("menu look link_gear=hidden\nmenu look Link_Gear=None\n")],
                         [("menu", "look link_gear=hidden"), ("menu", "look link_gear=none")])
        for bad in ("menu look link_gear\n", "menu look a=b c\n", "menu paint a=b\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)
        self.assertIn("autosave", hs.MODULE_ONLY)   # rejoin-host-273-2: the game's own autosave, asked
        self.assertEqual(hs.parse("autosave\n")[0].kind, "autosave")
        with self.assertRaises(hs.ScriptError):
            hs.parse("autosave now\n")

    def test_host_in_game_env(self):  # row 260: A hosts through its own Multiplayer > Host
        self.assertEqual(hs.host_in_game_env(27520, "autotest-pass"),
                         {"LICHII_COOP_TEST_HOST": "27520:autotest-pass", "LICHII_COOP_NAME": "A"})

    def test_place_on_a_platform_goes_to_the_module(self):  # #196: a rider on a floor that waves
        s = hs.parse("place Obj_Deku_MoveFloor_A_01 0.3\n")[0]
        self.assertEqual((s.kind, s.name, s.y), ("place", "Obj_Deku_MoveFloor_A_01", 0.3))
        self.assertEqual(s.text.strip(), "place Obj_Deku_MoveFloor_A_01 0.3")
        for bad in ("place Obj_Deku_MoveFloor_A_01", "place Obj_Deku_MoveFloor_A_01 up", "place 1 2"):
            with self.assertRaises(hs.ScriptError) as e:
                hs.parse(bad)
            self.assertIn("want: place X Y Z, or place PLATFORM UP", str(e.exception))

    def test_face_and_aim_go_to_the_module(self):  # rows 175, 173: a turn on the spot, an arrow put on its way
        face, aim = hs.parse("face 66.96 -0.5\naim -56.5 131.5 -10.1\n")
        self.assertEqual((face.kind, face.x, face.z), ("face", 66.96, -0.5))
        self.assertEqual((aim.kind, aim.x, aim.y, aim.z), ("aim", -56.5, 131.5, -10.1))
        self.assertEqual(aim.text.strip(), "aim -56.5 131.5 -10.1")
        self.assertIn("face", hs.MODULE_ONLY)
        self.assertIn("aim", hs.MODULE_ONLY)
        for bad, want in (("face 1", "want: face X Z"), ("face 1 2 3", "want: face X Z"), ("face east 0", "want: face X Z"),
                          ("aim 1 2", "want: aim X Y Z"), ("aim 1 2 3 4", "want: aim X Y Z"), ("aim eye 2 3", "want: aim X Y Z")):
            with self.assertRaises(hs.ScriptError) as e:
                hs.parse(bad)
            self.assertIn(want, str(e.exception))

    def test_guard_turns_in_the_module_then_holds_zl(self):  # kit-shield-aim: the Mirror Shield up at a beam
        turn, hold, only = hs.parse("guard Enemy_DungeonBoss_Kotake 300\nguard Enemy_DungeonBoss_Koume\n")
        self.assertEqual((turn.kind, turn.name, turn.text), ("guard", "Enemy_DungeonBoss_Kotake", "guard Enemy_DungeonBoss_Kotake"))
        self.assertEqual((hold.kind, hold.ticks, hold.buttons), ("timed", 300, [hs.KEYS["ZL"]]))
        self.assertEqual(only.text, "guard Enemy_DungeonBoss_Koume")
        self.assertIn("guard", hs.MODULE_ONLY)
        for bad in ("guard", "guard 4096 10", "guard Enemy_X y", "guard Enemy_X 1 2"):
            with self.assertRaises(hs.ScriptError) as e:
                hs.parse(bad)
            self.assertIn("want: guard ACTOR [TICKS]", str(e.exception))

    def test_key_names(self):
        s = hs.parse("hold DUP+LCLICK+RCLICK+MINUS+RSTICK_LEFT 5")[0]
        self.assertEqual(s.buttons, ["UP", "LS", "RS", "MINUS"])
        self.assertEqual(s.right, (-1, 0))

    def test_errors(self):
        for text, want in (("wait", "line 1: want: wait TICKS"), ("\n\nhold Q 3", "line 3: unknown key Q"),
                           ("stick 2 0 5", "line 1: want: STICK"), ("goto 1 2 0.1", "radius at least 0.2"),
                           ("jump", "unknown command jump"), ("# only", "no steps"),
                           ("wear cape X", "want: wear"), ("dress hat", "want: dress"), ("menu", "want: menu customize|close|host"),
                           ("menu map", "want: menu customize|close|host"), ("hurt", "want: hurt QUARTER_HEARTS"),
                           ("hurt 0", "want: hurt QUARTER_HEARTS"), ("hurt 81", "want: hurt QUARTER_HEARTS"),
                           ("hurt 2x", "want: hurt QUARTER_HEARTS"), ("hit Enemy_DungeonBoss_Gohma", "want: hit ACTOR N"),
                           ("hit Enemy_DungeonBoss_Gohma 0", "want: hit ACTOR N"),
                           ("hit Enemy_DungeonBoss_Gohma 81", "want: hit ACTOR N"),
                           ("hit Enemy_DungeonBoss_Gohma 2x", "want: hit ACTOR N"), ("stun", "want: stun BOSS"),
                           ("stun A B", "want: stun BOSS"), ("event", "want: event NAME"),
                           ("event A B", "want: event NAME"), ("event Dm<x>", "want: event NAME")):
            with self.assertRaises(hs.ScriptError) as e:
                hs.parse(text)
            self.assertIn(want, str(e.exception))

    def test_repo_scenarios_parse(self):
        files = [f for f in glob.glob(os.path.join(HERE, "..", "scenarios", "*.txt")) if not f.endswith(".steps.txt")]
        self.assertGreater(len(files), 100)
        for f in files:
            hs.parse(hs.read_script(f))

    def test_header_switches_as_run_ps1_reads_them(self):
        # Row 234: a caller with --script-a (no run.ps1) must still get the A script's `#! switches`.
        d = tempfile.mkdtemp()
        try:
            p = os.path.join(d, "a.txt")
            with open(p, "w", encoding="utf-8") as f:
                f.write("#! noload\n#! switches LICHII_COOP_DEBUG_BOSS=1, LICHII_COOP_CHEATS=1\n"
                        "# #! switches NOT_A_HEADER=1\n#!switches X=a=b\nmark start\n")
            self.assertEqual(hs.header_switches(p),
                             [("LICHII_COOP_DEBUG_BOSS", "1"), ("LICHII_COOP_CHEATS", "1"), ("X", "a=b")])
            self.assertEqual(hs.header_switches(None), [])
        finally:
            shutil.rmtree(d)
        rocks = os.path.join(HERE, "..", "scenarios", "hs-volvagia-rocks.A.txt")
        self.assertIn(("LICHII_COOP_CHEATS", "1"), hs.header_switches(rocks))


    def test_include_expands_beside_the_file(self):
        d = tempfile.mkdtemp()
        try:
            with open(os.path.join(d, "a.txt"), "w", encoding="utf-8") as f:
                f.write("wait 10\ninclude b.inc.txt   # shared\nmark end\n")
            with open(os.path.join(d, "b.inc.txt"), "w", encoding="utf-8") as f:
                f.write("# the shared step\nkill Enemy_X\nwait 5\n")
            steps = hs.parse(hs.read_script(os.path.join(d, "a.txt")))
            self.assertEqual([s.text for s in steps if s.text], ["wait 10", "kill Enemy_X", "wait 5", "mark end"])
            for bad, want in (("include\n", "want: include FILE"), ("include nope.txt\n", "no nope.txt"),
                              ("include c.txt\n", "nest deeper")):
                with open(os.path.join(d, "c.txt"), "w", encoding="utf-8") as f:
                    f.write(bad)
                with self.assertRaises(hs.ScriptError) as e:
                    hs.read_script(os.path.join(d, "c.txt"))
                self.assertIn(want, str(e.exception))
        finally:
            shutil.rmtree(d)

    def test_include_is_no_step(self):
        with self.assertRaises(hs.ScriptError):
            hs.parse("include b.inc.txt")


class BridgeTest(unittest.TestCase):
    def test_replies_by_id_out_of_order(self):
        a, b = socket.socketpair()
        bridge = hs.Bridge(a)
        got = []

        def game():
            buf = b""
            while buf.count(b"\n") < 2:
                buf += b.recv(4096)
            reqs = [json.loads(x) for x in buf.split(b"\n") if x]
            got.extend(reqs)
            b.sendall(b'{"event":"present","frame":3}\n')
            for r in reversed(reqs):
                b.sendall((json.dumps({"id": r["id"], "ok": True, "frame": 9, "echo": r["cmd"]}) + "\n").encode())
        t = threading.Thread(target=game)
        t.start()
        out = {}
        ts = [threading.Thread(target=lambda c=c: out.__setitem__(c, bridge.request(c, reply_timeout=5)))
              for c in ("status", "saves")]
        for x in ts:
            x.start()
        for x in ts:
            x.join()
        t.join()
        self.assertEqual(out["status"]["echo"], "status")
        self.assertEqual(out["saves"]["echo"], "saves")
        self.assertEqual(len({r["id"] for r in got}), 2)
        bridge.close()
        b.close()

    def test_error_and_close(self):
        game = FakeGame()
        bridge = game.connect()
        with self.assertRaises(hs.BridgeError) as e:
            bridge.request("nonsense")
        self.assertEqual(e.exception.code, "unknown_cmd")
        self.assertFalse(bridge.request("nonsense", check=False)["ok"])
        game.conns[0].close()
        with self.assertRaises(ConnectionError):
            for _ in range(50):   # (until the reader saw the close)
                bridge.request("status", reply_timeout=1)
                game.clock.sleep(0)
        game.close()

    def test_teleport_timeout_is_an_argument(self):
        game = FakeGame()
        bridge = game.connect()
        bridge.request("teleport", reply_timeout=5, to="KokiriForest_Child", timeout=2)
        self.assertEqual(game.cmds("teleport")[0]["timeout"], 2)
        game.close()


@unittest.skipUnless(os.name == "nt", "named pipes are Windows only")
class ConnectGameTest(unittest.TestCase):
    """(fix-v420-relaunch-boot-stuck-0144) the run's wait for a game's bridge ends when that game ends."""

    def _with(self, fake, fn):
        orig = hs.Bridge.connect
        hs.Bridge.connect = classmethod(fake)
        try:
            return fn()
        finally:
            hs.Bridge.connect = orig

    def test_a_game_that_ended_fails_at_once(self):
        class Gone:
            def poll(self):
                return 3
        tries = []
        def fake(cls, path, timeout=10.0):
            tries.append(timeout)
            raise OSError("no pipe")
        with self.assertRaisesRegex(RuntimeError, "game A ended \\(exit code 3\\)"):
            self._with(fake, lambda: hs.connect_game("coop-x", Gone(), "A", timeout=120))
        self.assertEqual(len(tries), 1)
        self.assertLessEqual(tries[0], 2.0)

    def test_a_live_game_is_waited_for_until_it_answers(self):
        class Live:
            def poll(self):
                return None
        tries = []
        def fake(cls, path, timeout=10.0):
            tries.append(timeout)
            if len(tries) < 3:
                raise OSError("not yet")
            return "bridge"
        self.assertEqual(self._with(fake, lambda: hs.connect_game("coop-x", Live(), "A", timeout=120)), "bridge")
        self.assertEqual(len(tries), 3)

    def test_the_whole_wait_still_ends(self):
        class Live:
            def poll(self):
                return None
        t = [0.0]
        def fake(cls, path, timeout=10.0):
            t[0] += timeout
            raise OSError("no pipe")
        with self.assertRaises(OSError):
            self._with(fake, lambda: hs.connect_game("coop-x", Live(), "A", timeout=5, clock=lambda: t[0]))
        self.assertGreaterEqual(t[0], 5)


@unittest.skipUnless(os.name == "nt", "named pipes are Windows only")
class PipeTest(unittest.TestCase):
    def test_write_while_a_reply_waits(self):
        """A request sent while another waits for its reply (the reader is in the pipe) still goes out at once."""
        import _winapi
        name = "coop-autotest-test-%d" % os.getpid()
        h = _winapi.CreateNamedPipe(hs.pipe_name(name), _winapi.PIPE_ACCESS_DUPLEX,
                                    _winapi.PIPE_WAIT,   # (byte mode: PIPE_TYPE_BYTE and PIPE_READMODE_BYTE are 0)
                                    1, 65536, 65536, 0, _winapi.NULL)

        def game():
            # ERROR_PIPE_CONNECTED (535) = the client opened the pipe before this call: it IS connected (Windows'
            # ConnectNamedPipe contract). CI 46091979839 windows 3.10: Bridge.connect won that race, this thread died on
            # the 535, nothing answered: 'wait/status: no reply in 5 s' (scratchpad probe: client first -> 535, the
            # pipe then reads fine). The test now connects first, so this order runs every time.
            try:
                _winapi.ConnectNamedPipe(h, False)
            except OSError as e:
                if e.winerror != 535:
                    raise
            buf, reqs = b"", []
            while len(reqs) < 2:
                data, _ = _winapi.ReadFile(h, 65536)
                buf += data
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    reqs.append(json.loads(line))
            for r in reversed(reqs):   # the second first: the first was held back until the second came
                _winapi.WriteFile(h, (json.dumps({"id": r["id"], "ok": True, "cmd": r["cmd"]}) + "\n").encode())
        bridge = hs.Bridge.connect(name, timeout=5)   # (before the server's ConnectNamedPipe: the order that raced)
        t = threading.Thread(target=game, daemon=True)
        t.start()
        got = {}
        w = threading.Thread(target=lambda: got.__setitem__("wait", bridge.request("wait", reply_timeout=5)))
        w.start()
        got["status"] = bridge.request("status", reply_timeout=5)
        w.join(5)
        self.assertEqual((got["status"]["cmd"], got["wait"]["cmd"]), ("status", "wait"))
        bridge.close()
        t.join(5)
        _winapi.CloseHandle(h)


class PlayerTest(unittest.TestCase):
    def test_timed_inputs_and_marks(self):
        game, log, shots, _, end = play("""
            mark start
            stick 0 0.5 90
            hold LSTICK_UP+A 60 halfway
            wait 30
            press B
            rstick 1 0 12 ZL
        """)
        sent = [r for _, r in game.got if r["cmd"] in ("press", "stick", "release")]
        self.assertEqual([r["cmd"] for r in sent],
                         ["stick", "release", "stick", "release", "press", "release", "stick", "release"])
        self.assertEqual((sent[0]["x"], sent[0]["y"], sent[0]["stick"]), (0.0, 0.5, "L"))
        self.assertEqual((sent[2]["y"], sent[2]["buttons"]), (1, ["A"]))
        self.assertEqual(sent[4]["buttons"], ["B"])
        self.assertEqual((sent[6]["stick"], sent[6]["buttons"]), ("R", ["ZL"]))
        for r in sent:
            if r["cmd"] != "release":
                self.assertIs(r["wait"], False)
        # Real time: each input let go when its ticks are up (1 tick = 1/60 s), the script's total.
        t = {id(r): at for at, r in game.got}
        rel = [t[id(r)] for r in sent if r["cmd"] == "release"]
        start = game.got[0][0]
        self.assertAlmostEqual(rel[0] - start, 90 / 60, places=2)
        self.assertAlmostEqual(rel[1] - start, 150 / 60, places=2)
        self.assertAlmostEqual(rel[2] - start, (150 + 30 + 6) / 60, places=2)
        self.assertAlmostEqual(end - start, (150 + 30 + 12 + 12) / 60, places=2)
        self.assertEqual(shots, ["start", "halfway"])
        self.assertIn("coop: test mark halfway", log.lines)
        self.assertEqual(log.lines[-1], "coop: test script done")
        # The halfway mark came while A was still held.
        marks_at = [i for i, line in enumerate(log.lines) if line == "coop: test mark halfway"]
        self.assertTrue(marks_at)

    def test_goto_learns_the_camera(self):
        for camera in (0.0, 2.0, -2.6):
            game = FakeGame(camera=camera)
            game.pos = [10.0, 0.0, 5.0]
            _, log, _, p, _ = play("goto -4 -6 1 900", game)
            self.assertTrue(any(line.startswith("coop: test goto reached") for line in log.lines), (camera, log.lines))
            self.assertLess(math.hypot(game.pos[0] + 4, game.pos[2] + 6), 1.2)
            self.assertEqual(game.held, [])   # let go at the end

    def test_goto_gives_up(self):
        game = FakeGame()
        game.speed = 0.0
        _, log, _, _, _ = play("goto 50 50 1 120", game)
        self.assertIn("coop: test goto timed out", log.lines)
        self.assertEqual(game.held, [])

    def test_toward_pushes_for_its_ticks(self):
        game = FakeGame()
        _, _, _, _, end = play("toward 0 -100 60", game)
        self.assertGreater(-game.pos[2], 2.5)
        self.assertLess(abs(game.pos[0]), 0.5)

    def test_a_stopped_toward_keeps_pushing_straight(self):
        # #147 (big-run-0115 deku-block): Link against a block stands still until the push starts; a step
        # aside slid him off its face. A stopped toward holds one direction for all its ticks.
        game = FakeGame()
        game.speed = 0.0
        play("toward 0 -100 180", game)
        sticks = {(r["x"], r["y"]) for r in game.cmds("stick")}
        self.assertEqual(sticks, {(0.0, 1.0)})

    def test_toward_with_keys_holds_them_for_the_whole_step(self):
        # #147 (deku-block-147-probe): `toward X Z TICKS A` is a grab held while Link pushes or pulls. The stick is
        # let go and sent again every steer_every; the keys go once on a connection of their own, so that release
        # never lets go of the grab. Before, A was dropped and pressed again 4 times a second: B's pull never
        # happened (Link let go of the block and walked 3 m back).
        game = FakeGame()
        a_held_at = []
        answer = game.answer

        def watch(req, conn=None):
            reply = answer(req, conn)
            if req.get("cmd") == "release":
                a_held_at.append(any("A" in r.get("buttons", []) for r in game.held))
            return reply

        game.answer = watch
        play("toward 0 100 120 A", game)
        presses = game.cmds("press")
        self.assertEqual([r["buttons"] for r in presses], [["A"]])          # pressed once
        self.assertGreaterEqual(presses[0]["frames"], 120)                   # for the whole step
        self.assertTrue(all(not r.get("buttons") for r in game.cmds("stick")))  # the sticks carry no keys
        self.assertGreater(len(a_held_at), 3)
        self.assertTrue(all(a_held_at[:-1]), a_held_at)   # A still down at every stick release in the step
        self.assertEqual(game.held, [])                   # and let go at its end
        self.assertGreater(game.pos[2], 2.5)              # Link moved the whole step (a pull toward +z)

    def test_toward_without_a_second_connection_keeps_keys_on_the_stick(self):
        game = FakeGame()
        log = hs.Log()
        b = game.connect()
        p = hs.Player(b, log, clock=game.clock, sleep=game.clock.sleep)
        p.play(hs.parse("toward 0 -100 30 A"))
        game.close()
        self.assertEqual(game.cmds("press"), [])
        self.assertTrue(all(r["buttons"] == ["A"] for r in game.cmds("stick")))
        self.assertEqual(game.held, [])

    def test_a_stopped_goto_still_steps_aside(self):
        game = FakeGame()
        game.speed = 0.0
        play("goto 0 -100 1 180", game)
        self.assertGreater(len({(r["x"], r["y"]) for r in game.cmds("stick")}), 1)

    def test_goto_without_memory_is_skipped(self):
        game, log, _, _, _ = play("goto 1 1\nwait 6", FakeGame(mem=False))
        self.assertTrue(any("HOS_CONTROL_MEM=ro" in line for line in log.lines))
        self.assertTrue(any("goto skipped" in line for line in log.lines))
        self.assertEqual(log.lines[-1], "coop: test script done")

    def test_warp_retries_until_sent(self):
        game, log, _, _, _ = play("warp KakarikoVillage_Child Kakariko_WellSide\nwait 6", FakeGame(refuse_teleports=2))
        self.assertEqual(len(game.cmds("teleport")), 3)
        self.assertEqual(game.cmds("teleport")[-1]["to"], "KakarikoVillage_Child")
        self.assertTrue(any(line.startswith("coop: test warp KakarikoVillage_Child: sent") for line in log.lines))
        self.assertTrue(any("start Kakariko_WellSide not used" in line for line in log.lines))
        self.assertIn("coop: test warp done (map KakarikoVillage_Child)", log.lines)

    def test_warp_asks_again_when_the_map_does_not_come(self):
        """Sent is not moved: a teleport the game drops (asked during the load's arrival event) is asked again."""
        game, log, _, _, _ = play("warp KakarikoVillage_Child\nwait 6", FakeGame(drop_teleports=1))
        self.assertEqual(len(game.cmds("teleport")), 2)
        self.assertEqual(game.map, "KakarikoVillage_Child")
        self.assertTrue(any("not accepted" in line for line in log.lines))
        self.assertTrue(any("map KakarikoVillage_Child not reached, asking again" in line for line in log.lines))
        self.assertEqual(sum(line.startswith("coop: test warp done") for line in log.lines), 1)

    def test_warp_to_another_map_fails(self):
        """epona-sync-1db5e721-r2: `warp HyruleField_Adult` in a child game went to HyruleField_Child
        ('sent (map HyruleField_Child, not accepted)') and was logged 'warp done': now a FAILED warp, no 'done'."""
        game, log, _, p, _ = play("warp HyruleField_Adult HyruleField_FrontOfMarket\nwait 6",
                                  FakeGame(redirect={"HyruleField_Adult": "HyruleField_Child"}))
        self.assertEqual(p.warp_failed, ["HyruleField_Adult -> HyruleField_Child"])
        self.assertTrue(any(line.startswith("coop: test warp HyruleField_Adult FAILED: the bridge sends the game to "
                                            "map HyruleField_Child") for line in log.lines))
        self.assertFalse(any(line.startswith("coop: test warp done") for line in log.lines))
        self.assertEqual(len(game.cmds("teleport")), 1)   # (not asked again: it never becomes the asked map)

    def test_warp_to_the_right_map_with_the_wrong_age_fails(self):
        """epona-sync-2195cbd1: HyruleField_Adult reached, Epona there, flag set, Link still a child: not 'warp done'."""
        game, log, _, p, _ = play("warp HyruleField_Adult HyruleField_FrontOfMarket\nwait 6", FakeGame(link_stays_child=True))
        self.assertEqual(p.warp_failed, ["HyruleField_Adult -> Link is child"])
        self.assertTrue(any("Link is still a child" in line for line in log.lines))
        self.assertFalse(any(line.startswith("coop: test warp done") for line in log.lines))

    def test_warp_to_an_adult_map_with_an_adult_link_is_done(self):
        game, log, _, p, _ = play("warp HyruleField_Adult HyruleField_FrontOfMarket\nwait 6", FakeGame())
        self.assertEqual(p.warp_failed, [])
        self.assertIn("coop: test warp done (map HyruleField_Adult)", log.lines)

    def test_warp_to_the_asked_map_is_not_a_failure(self):
        game, log, _, p, _ = play("warp KakarikoVillage_Child\nwait 6", FakeGame())
        self.assertEqual(p.warp_failed, [])
        self.assertIn("coop: test warp done (map KakarikoVillage_Child)", log.lines)

    def test_warp_gives_up_when_the_map_never_comes(self):
        """puppet-split-423-2 (rc12c d98cb3364: 36 teleports asked, none taken): a warp that never lands is a FAILED
        warp (live.py start / the lane's boot proof stop on it), with the bridge's map in its line."""
        game, log, _, p, _ = play("warp KakarikoVillage_Child\nwait 6", FakeGame(drop_teleports=99))
        self.assertTrue(any("gave up" in line for line in log.lines))
        self.assertFalse(any(line.startswith("coop: test warp done") for line in log.lines))
        self.assertEqual(len(p.warp_failed), 1, p.warp_failed)
        self.assertTrue(p.warp_failed[0].startswith("KakarikoVillage_Child -> never taken ("), p.warp_failed)

    def test_warp_to_a_map_the_bridge_lacks_goes_to_the_module(self):
        """big-run-0115: `warp BarinadeStage BarinadeStage` (the boss rush) is not in the bridge's list (not_found):
        the line goes to the module's own warp, as written (its start too), and the bridge is not asked again."""
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "commands-A.txt")
            open(path, "w").close()
            game = FakeGame(maps={"InsideTheDekuTree"})
            taken = []
            sleep = game.clock.sleep

            def module_sleep(sec):
                sleep(sec)
                if os.path.getsize(path):
                    with open(path, encoding="utf-8") as f:
                        taken.append(f.read())
                    open(path, "w").close()
            game.clock.sleep = module_sleep
            game, log, _, _, _ = play("warp BarinadeStage BarinadeStage\nwait 6", game, commands=path)
            self.assertEqual(len(game.cmds("teleport")), 1)
            self.assertEqual([t.splitlines()[1:] for t in taken], [["warp BarinadeStage BarinadeStage"]])
            self.assertTrue(any("not one of the bridge's maps (not_found): asked through the module's own warp"
                                in line and "start BarinadeStage" in line for line in log.lines))
            self.assertFalse(any("not used on hookshot" in line for line in log.lines))
            self.assertFalse(any("gave up after" in line for line in log.lines))

    def test_warp_to_a_map_the_bridge_lacks_without_the_module(self):
        game, log, _, p, _ = play("warp GohmaStage GohmaStage\nwait 6", FakeGame(maps={"InsideTheDekuTree"}))
        self.assertEqual(len(game.cmds("teleport")), 1)
        self.assertEqual(p.warp_failed, ["GohmaStage -> never taken (no such map, no module commands file)"])
        self.assertTrue(any("gave up: the bridge has no such map" in line for line in log.lines))

    def test_warp_to_a_bridge_map_still_uses_the_bridge(self):
        game, log, _, _, _ = play("warp InsideTheDekuTree Entrance\nwait 6", FakeGame(maps={"InsideTheDekuTree"}))
        self.assertEqual(game.map, "InsideTheDekuTree")
        self.assertIn("coop: test warp done (map InsideTheDekuTree)", log.lines)
        self.assertEqual(sum("start Entrance not used" in line for line in log.lines), 1)

    def test_module_steps_are_skipped_without_the_file(self):
        game, log, _, _, _ = play("give bombs\nchat /teleport B\nplace 1 2 3\nmark m")
        self.assertEqual(sum("skipped on hookshot" in line for line in log.lines), 3)
        self.assertEqual(game.cmds("press", "stick"), [])
        self.assertEqual(log.lines[-2:], ["coop: test mark m", "coop: test script done"])

    def test_module_steps_go_to_the_commands_file(self):
        """Module steps in a row are one batch, written as the script has them; the next waits until it is taken."""
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "commands-A.txt")
            open(path, "w").close()
            game = FakeGame()
            taken = []
            sleep = game.clock.sleep

            def module_sleep(sec):   # the module: reads the file on its check, plays it, empties it
                sleep(sec)
                if os.path.getsize(path):
                    with open(path, encoding="utf-8") as f:
                        taken.append(f.read())
                    open(path, "w").close()
            game.clock.sleep = module_sleep
            game, log, _, _, _ = play("""
                give bombs
                chat /teleport B   # to B
                place 1 2.5 -3
                press A
                setflag PouchData.Item_Bomb.StockNum 20
                wear head Mask_Keaton
                assign Bow
                setenum 0x1234abcd Done
                kill Enemy_Skulltula_Gold
                hurt 4
                event DreamBossStage_Rematch_Barinade_Start
                mark m
            """, game, commands=path)
            self.assertEqual(len(taken), 3)   # the mark too: the module logs it in the game's log
            self.assertEqual(taken[0].splitlines()[1:], ["give bombs", "chat /teleport B", "place 1 2.5 -3"])
            self.assertEqual(taken[1].splitlines()[1:], [
                "setflag PouchData.Item_Bomb.StockNum 20", "wear head Mask_Keaton", "assign Bow",
                "setenum 0x1234abcd Done", "kill Enemy_Skulltula_Gold", "hurt 4",
                "event DreamBossStage_Rematch_Barinade_Start"])
            self.assertEqual(taken[2].splitlines()[1:], ["mark m"])
            self.assertTrue(all(t.startswith("# ") for t in taken))
            self.assertEqual(sum(" sent (line" in line for line in log.lines), 10)
            self.assertFalse(any("skipped" in line for line in log.lines))
            self.assertEqual(len(game.cmds("press")), 1)
            self.assertEqual(log.lines[-2:], ["coop: test mark m", "coop: test script done"])
            self.assertEqual(os.listdir(tmp), ["commands-A.txt"])   # no temporary files left

    def test_module_steps_not_taken(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "commands-A.txt")
            game, log, _, _, _ = play("give bombs\nwait 6", commands=path, take_for=1.0)
            self.assertTrue(any("give NOT taken" in line for line in log.lines))
            with open(path) as f:
                self.assertIn("give bombs", f.read())
            self.assertEqual(log.lines[-1], "coop: test script done")

    def late_mark(self, take_after, late_for):
        """A mark whose commands file the module empties only `take_after` s (fake clock) after it was written."""
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "commands-A.txt")
            game = FakeGame()
            log, b = hs.Log(), game.connect()
            written = []
            clock = game.clock

            def sleep(s):
                clock.sleep(s)
                try:
                    if os.path.getsize(path) and not written:
                        written.append(clock())
                    if written and clock() - written[0] >= take_after:
                        open(path, "w").close()
                except OSError:
                    pass
            p = hs.Player(b, log, clock=clock, sleep=sleep, commands=path, take_for=5.0, late_for=late_for)
            p.play(hs.parse("mark start\nwait 6"))
            game.close()
            return p, log

    def test_a_mark_taken_late_is_not_a_failure(self):
        """gate-mark-0121 (gate-hud-309d7180): A took its first mark after 5 s, just after a 460 s shader start-up;
        the module had it (its log's 'coop: test mark start'), yet the boot FAILED as 'NOT taken'."""
        p, log = self.late_mark(take_after=8.0, late_for=60.0)
        self.assertEqual(p.not_taken, [])
        self.assertEqual(len(p.late), 1)
        self.assertTrue(p.late[0].startswith("mark start "), p.late)
        self.assertTrue(any("coop: test mark start taken late after" in line for line in log.lines), log.lines)

    def test_a_rename_refused_while_the_module_empties_the_file_is_tried_again(self):
        """Build full 88f61e997 (windows 3.10): 'play: A [WinError 5] Access is denied: commands-A.txt.1.tmp ->
        commands-A.txt'. The module empties the file with an open-truncate-close; the size is 0 while its handle is
        still open, and Windows refuses a rename over an open file. Two refusals, then the reader has let go."""
        refused, replace = [], hs.os.replace

        def busy(src, dst):
            if len(refused) < 2:
                refused.append(dst)
                raise PermissionError(5, "Access is denied", src, None, dst)
            return replace(src, dst)
        hs.os.replace = busy
        try:
            p, log = self.late_mark(take_after=0.5, late_for=2.0)
        finally:
            hs.os.replace = replace
        self.assertEqual(len(refused), 2)
        self.assertEqual(p.not_taken, [])
        self.assertEqual(p.late, [])
        self.assertFalse(any("NOT taken" in line for line in log.lines), log.lines)

    def test_a_rename_refused_for_good_is_raised(self):
        replace = hs.os.replace

        def busy(src, dst):
            raise PermissionError(5, "Access is denied", src, None, dst)
        hs.os.replace = busy
        try:
            with self.assertRaises(PermissionError):
                self.late_mark(take_after=0.5, late_for=2.0)
        finally:
            hs.os.replace = replace

    def test_a_mark_never_taken_still_fails(self):
        p, log = self.late_mark(take_after=1e9, late_for=2.0)
        self.assertEqual(p.not_taken, ["mark start"])
        self.assertEqual(p.late, [])
        self.assertTrue(any("coop: test mark start NOT taken" in line for line in log.lines), log.lines)

    def test_module_lines_read_back_the_same(self):
        """The module gets each step's line as written: read alone, it is the same step."""
        n = 0
        for f in glob.glob(os.path.join(HERE, "..", "scenarios", "*.txt")):
            if f.endswith(".steps.txt"):
                continue
            steps = hs.parse(hs.read_script(f))
            for s in steps:
                if s.kind in hs.MODULE_ONLY:
                    again = hs.parse(s.text)
                    self.assertEqual(len(again), 1, s.text)
                    self.assertEqual((again[0].kind, again[0].name, again[0].start, again[0].x, again[0].y,
                                      again[0].z), (s.kind, s.name, s.start, s.x, s.y, s.z))
                    n += 1
        self.assertGreater(n, 0)


class LoadTest(unittest.TestCase):
    def test_presses_a_until_play(self):
        game = FakeGame()
        b = game.connect()
        log = hs.Log()
        s = hs.to_play(b, log, 120, clock=game.clock, sleep=game.clock.sleep)
        self.assertEqual(s["map"], "KokiriForest_Child")
        self.assertEqual(len([r for r in game.cmds("press") if r["buttons"] == ["A"]]), 3)
        self.assertIn("coop: test loaded (map KokiriForest_Child)", log.lines)
        game.close()

    def test_load_times_out(self):
        game = FakeGame()
        game.presses_to_play = 10 ** 6
        with self.assertRaises(TimeoutError):
            hs.to_play(game.connect(), hs.Log(), 30, clock=game.clock, sleep=game.clock.sleep)
        game.close()


class RendererWaitTest(unittest.TestCase):
    PRECOMPILED = ("[hos host] vk: precompile: 18170 programs, 25346 graphics and 1132 compute pipelines, 0 mesh fallback "
                   "programs in 172544 ms (8092 ms of it the caches opened)\n")
    READY = PRECOMPILED + "[hos host] vk: start-up: the shaders took 175.0 s\n[hos host] rx: renderer: Vulkan (longshot_vk.dll)\n"

    def test_waits_for_the_renderer_line(self):
        c, reads = Clock(), []

        def log():
            reads.append(c())
            return "start\n" + (self.READY if len(reads) > 4 else "[hos host] vk: precompile: compute programs: those listed\n")
        waited = hs.wait_renderer(log, lambda: True, 60, clock=c, sleep=c.sleep)
        self.assertEqual(len(reads), 5)
        self.assertAlmostEqual(waited, 2.0, places=2)

    def test_rc4_start_is_ready_at_its_renderer_line(self):
        log = ("[hos host] vk: precompile: load at create (RX_VK_LOAD=create): 32623 noted pipelines found, none built\n"
               "[hos host] vk: start-up: the shaders took 6.5 s\n[hos host] rx: renderer: Vulkan (longshot_vk.dll)\n")
        self.assertEqual(hs.wait_renderer(lambda: log, lambda: True, 60, clock=Clock(), sleep=Clock().sleep), 0.0)
        self.assertFalse(any(hs.RENDERER_READY.search(ln) for ln in log.splitlines()[:2]))

    def test_the_precompile_summary_is_not_ready(self):
        """party-hud-bridge-85e3b255 (B #137 14:57): B logged the precompile's summary, then its start-up never ended (no
        'rx: renderer: Vulkan'); it was called ready and the boot went on to a game with no module. Now the wait fails
        after the stall, naming the hang."""
        c = Clock()
        with self.assertRaises(TimeoutError) as e:
            hs.wait_renderer(lambda: self.PRECOMPILED, lambda: True, 30, stall=180, clock=c, sleep=c.sleep)
        self.assertIn("the precompile ended but Longshot's start-up did not", str(e.exception))
        self.assertFalse(hs.RENDERER_READY.search(self.PRECOMPILED))

    def test_a_renderer_that_draws_nothing_fails_at_once(self):
        c = Clock()
        with self.assertRaises(RuntimeError) as e:
            hs.wait_renderer(lambda: "[hos host] rx: the Vulkan back end could not start on the window: nothing is drawn\n",
                             lambda: True, 600, clock=c, sleep=c.sleep)
        self.assertIn("did not start", str(e.exception))

    def test_times_out_and_notices_a_closed_game(self):
        c = Clock()
        with self.assertRaises(TimeoutError):
            hs.wait_renderer(lambda: "", lambda: True, 30, clock=c, sleep=c.sleep)
        with self.assertRaises(RuntimeError):
            hs.wait_renderer(lambda: "", lambda: False, 30, clock=c, sleep=c.sleep)

    def test_zero_is_no_wait(self):
        self.assertEqual(hs.wait_renderer(lambda: "", lambda: False, 0), 0.0)

    @staticmethod
    def compiling(c, t0, rate, stop_at=None, ready_at=None):
        """A cold compile's log (Longshot rc.7): a progress pair every 10 s, `rate` pipelines per 10 s, stuck from
        stop_at s, ready at ready_at s."""
        def log():
            t = c() - t0
            text = "[hos host] vk: precompile: compute programs: those listed (2256 keys listed)\n"
            for i in range(1, int(t // 10) + 1):
                n = rate * min(i, (stop_at // 10) if stop_at is not None else i)
                text += ("[hos host] vk: start-up: pipelines %d of 36753, 2%% of all\n"
                         "[hos host] vk: noted pipelines: %d of 32625 pipelines in %d s, about 500 s left\n"
                         % (n, n + 20, i * 10))
            if ready_at is not None and t >= ready_at:
                text += ("[hos host] vk: start-up: the shaders took %d s\n"
                         "[hos host] rx: renderer: Vulkan (longshot_vk.dll)\n" % ready_at)
            return text
        return log

    def test_a_cold_compile_longer_than_the_wait_passes_while_it_moves(self):
        # big-run-0114: B always compiles cold (~440 s on rc.7), longer with several at once; the 600 s wait failed them
        c = Clock()
        waited = hs.wait_renderer(self.compiling(c, c(), 80, ready_at=900), lambda: True, 600, clock=c, sleep=c.sleep)
        self.assertAlmostEqual(waited, 900, delta=1)

    def test_a_stuck_compile_fails_after_the_stall(self):
        c = Clock()
        with self.assertRaises(TimeoutError) as e:
            hs.wait_renderer(self.compiling(c, c(), 80, stop_at=700), lambda: True, 600, stall=180, clock=c,
                             sleep=c.sleep)
        self.assertIn("no compile progress for 180 s", str(e.exception))
        self.assertIn("noted pipelines: 5620 of 32625", str(e.exception))   # the newest line, named
        self.assertAlmostEqual(c() - 1000, 700 + 180, delta=2)

    def test_a_stall_never_ends_the_wait_before_its_timeout(self):
        c = Clock()
        with self.assertRaises(TimeoutError):
            hs.wait_renderer(self.compiling(c, c(), 80, stop_at=20), lambda: True, 600, stall=60, clock=c,
                             sleep=c.sleep)
        self.assertAlmostEqual(c() - 1000, 600, delta=2)

    def test_the_limit_ends_even_a_moving_compile(self):
        c = Clock()
        with self.assertRaises(TimeoutError) as e:
            hs.wait_renderer(self.compiling(c, c(), 5), lambda: True, 600, stall=180, limit=1500, clock=c,
                             sleep=c.sleep)
        self.assertIn("not started in 1500 s", str(e.exception))
        self.assertAlmostEqual(c() - 1000, 1500, delta=2)

    def test_no_progress_lines_wait_the_timeout_as_before(self):
        c = Clock()
        with self.assertRaises(TimeoutError) as e:
            hs.wait_renderer(lambda: "booting\n", lambda: True, 600, clock=c, sleep=c.sleep)
        self.assertIn("no compile progress logged", str(e.exception))
        self.assertAlmostEqual(c() - 1000, 600, delta=2)

    def test_progress_is_the_newest_count_of_each_kind(self):
        text = ("vk: start-up: pipelines 743 of 36753, 2% of all\nvk: noted pipelines: 768 of 32625 pipelines in 13 s\n"
                "vk: start-up: pipelines 894 of 36753, 2% of all\n")
        self.assertEqual(hs.renderer_progress(text), (894 + 768, "vk: start-up: pipelines 894 of 36753"))
        self.assertEqual(hs.renderer_progress("nothing"), (0, ""))

    def test_progress_matches_the_shaders_wording(self):
        # the game's line since the lane-2 boot of 2026-11-24: "vk: start-up: shaders N of M"
        text = "vk: start-up: shaders 120 of 38809, 2% of all" + chr(10) + "vk: start-up: shaders 980 of 38809, 3% of all" + chr(10)
        self.assertEqual(hs.renderer_progress(text), (980, "vk: start-up: shaders 980 of 38809"))

    def test_run_options_have_the_progress_defaults(self):
        import argparse
        p = argparse.ArgumentParser()
        hs.add_renderer_options(p)
        a = p.parse_args([])
        self.assertEqual((a.renderer_wait, a.renderer_stall, a.renderer_limit), (600, hs.RENDERER_STALL,
                                                                                 hs.RENDERER_LIMIT))


class SaveTest(unittest.TestCase):
    def test_both_baseline_layouts(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            flat = os.path.join(tmp, "flat")
            os.makedirs(os.path.join(flat, "autotest-save", "slot_03"))
            open(os.path.join(flat, "autotest-save", "account.sav"), "w").close()
            os.makedirs(os.path.join(flat, "user", "save", hs.SAVE_USER, "slot_09"))
            self.assertTrue(hs.restore_save(flat))
            user = os.path.join(flat, "user", "save", hs.SAVE_USER)
            self.assertEqual(sorted(os.listdir(user)), ["account.sav", "slot_03"])
            tree = os.path.join(tmp, "tree")
            os.makedirs(os.path.join(tree, "autotest-save", hs.SAVE_USER, "slot_01"))
            self.assertTrue(hs.restore_save(tree))
            self.assertTrue(os.path.isdir(os.path.join(tree, "user", "save", hs.SAVE_USER, "slot_01")))
            self.assertFalse(hs.restore_save(os.path.join(tmp, "none")))


class RunTest(unittest.TestCase):
    def test_two_games(self):
        """run: both games started with the bridge and memory on, loaded, both scripts played, shots of both, quit."""
        self.two_games(module=True)

    def test_marks_the_module_never_took_fail_the_run(self):
        """B #137 (party-hud-bridge-85e3b255): B had no module, its marks were 'NOT taken', yet run exited 0 and live.py
        start answered ok. Now the run FAILs, naming them."""
        self.two_games(module=False)

    def test_scripts_wait_for_the_modules_commands_reader(self):
        """gate-mark-0121 (gate-hud / gate-title / gate-host170-309d7180): the first mark was written the second the
        renderer was ready, before the module's commands reader ran (its 'coop: test commands file' line), and counted
        NOT taken. Now each script waits for that line: a reader 5 s late still passes, and the steps say the wait."""
        steps = self.two_games(module=True, reader_after=5.0, mark_late=15.0)
        # (B's fake starts last, so its reader is still late after the load: the script waited for it)
        self.assertRegex(steps, r"B: module reads its commands file \(waited [1-9]\.\d s after the save load\)")
        self.assertRegex(steps, r"A: module reads its commands file \(waited \d+\.\d s after the save load\)")
        self.assertNotIn("NOT taken", steps)
        self.assertNotIn("taken late", steps)   # (the wait came first: the marks themselves on time)

    def test_commands_file_line_looked_for_even_past_the_deadline(self):
        """Build 46126678828 (windows 3.12): A 'no coop: test commands file line in 0 s' though the line was in its
        log: the wait checked its deadline before its first look, and a runner stall past --mark-late 0.5 meant no
        look at all. --mark-late 0 is that stall every time: the log is still read once, at the deadline."""
        steps = self.two_games(module=True, mark_late=0.0)
        self.assertRegex(steps, r"A: module reads its commands file \(waited \d+\.\d s after the save load\)")
        self.assertRegex(steps, r"B: module reads its commands file \(waited \d+\.\d s after the save load\)")

    def two_games(self, module, reader_after=0.0, mark_late=0.5):
        import tempfile
        import threading
        done = threading.Event()

        class Proc:
            pid, returncode = 1, None

            def __init__(self, args, **kw):
                self.env = kw["env"]
                if "stdout" in kw:   # the game's log: its renderer is ready (run waits for this line)
                    # (flushed: a real game writes to the fd itself. Unflushed, these bytes sat in run's 'wb' handle
                    # and its close wrote them at offset 0, over a file line read() had appended first: CI
                    # 46084613753 'A: no coop: test commands file line in 0 s', a slow runner's thread order)
                    kw["stdout"].write(RendererWaitTest.READY.encode())
                    kw["stdout"].flush()
                started.append(self)
                if module:   # (the module reads its commands file: empties it, as coop_test_commands does)
                    import threading
                    path = self.env["LICHII_COOP_TEST_COMMANDS"]
                    out = getattr(kw.get("stdout"), "name", None)   # (the game's log by path: run closes its handle)

                    def file_line():
                        if isinstance(out, str):
                            with open(out, "ab") as f:
                                f.write(("[hos Presentation Thread] coop: test commands file %s\n" % path).encode())
                    if not reader_after:
                        # (a reader on time says its line before Popen returns, so before run closes its handle:
                        # the order a slow runner gave by chance, every time now)
                        file_line()

                    def read():
                        # (its first test frame: the file line, then the reads; reader_after s late, as gate-hud's A)
                        if reader_after:
                            if done.wait(reader_after):
                                return
                            file_line()
                        while not done.is_set():
                            try:
                                if os.path.getsize(path):
                                    open(path, "w").close()
                            except OSError:
                                pass
                            done.wait(0.05)
                    threading.Thread(target=read, daemon=True).start()

            def poll(self):
                return None

            def wait(self, t=None):
                return 0

        started, fakes = [], {}
        with tempfile.TemporaryDirectory() as tmp:
            for x in "AB":
                os.makedirs(os.path.join(tmp, x, "autotest-save", "u"))
                open(os.path.join(tmp, x, "longshot.exe" if hs.WINDOWS else "longshot"), "w").close()
                fakes["coop-auto-" + x if hs.WINDOWS else os.path.join(tmp, "out", "control-%s.sock" % x)] = \
                    FakeGame(clock=Clock())
                fakes[list(fakes)[-1]].presses_to_play = 1
            with open(os.path.join(tmp, "a.txt"), "w") as f:
                f.write("mark one\nstick 0 1 6\ngive bombs\n")
            with open(os.path.join(tmp, "b.txt"), "w") as f:
                f.write("press A\n")
            popen, connect = hs.subprocess.Popen, hs.Bridge.connect
            placed = FakePlacement.install()
            hs.subprocess.Popen = Proc
            hs.Bridge.connect = classmethod(lambda cls, path, timeout=10.0: fakes[path].connect())
            try:
                code = hs.main(["run", "--game-a", os.path.join(tmp, "A"), "--game-b", os.path.join(tmp, "B"),
                                "--out", os.path.join(tmp, "out"), "--name", "t", "--script-a",
                                os.path.join(tmp, "a.txt"), "--script-b", os.path.join(tmp, "b.txt"),
                                "--every", "0", "--env", "B:ONLY_B=1", "--env", "BOTH=1",
                                "--display", "DISPLAY7", "--playtest-ports", "5010", "--mark-late", str(mark_late)])
            finally:
                done.set()
                hs.subprocess.Popen, hs.Bridge.connect = popen, connect
                FakePlacement.restore()
            out = os.path.join(tmp, "out")
            if not module:
                self.assertEqual(code, 1)
                with open(os.path.join(out, "FAILED.txt")) as f:
                    self.assertIn("NOT taken by the module (not started?): A mark one, give (line 3)", f.read())
                for g in fakes.values():
                    g.close()
                return
            with open(os.path.join(out, "steps.txt")) as f:
                steps = f.read()
            self.assertEqual(code, 0, steps)
            self.assertIn("A: module reads its commands file (", steps)
            self.assertTrue(os.path.isdir(os.path.join(tmp, "A", "user", "save", "u")))   # baseline put back
            self.assertEqual([p.env["HOS_CONTROL_MEM"] for p in started], ["ro", "ro"])
            if hs.WINDOWS:   # each game's window is placed on the chosen monitor: A in the first place, B in the second
                self.assertEqual({c["display"] for c in placed}, {"DISPLAY7"})
                self.assertEqual([c["slots"] for c in placed], [[0], [1], [0, 1]])
            self.assertEqual([p.env.get("ONLY_B") for p in started], [None, "1"])
            self.assertEqual([p.env["BOTH"] for p in started], ["1", "1"])
            # the play-test bridge on, each game on its own port: A = p1 = base + 1, B = p2 = base + 2
            self.assertEqual([p.env["LICHII_COOP_PLAYTEST_PORT"] for p in started], ["5011", "5012"])
            self.assertEqual([p.env["LICHII_COOP_CHEATS"] for p in started], ["1", "1"])   # give needs it
            self.assertEqual([p.env["LICHII_COOP_PLAYTEST_VERBS"] for p in started], ["1", "1"])   # act, warp, flag, give
            self.assertEqual([p.env["LICHII_COOP_TEST_OWN_SAVE"] for p in started], ["1", "1"])   # each game its own save
            # no crash ask on the title to take the load's A presses (TEST_GAME_DEFAULTS; smoke hs-players, kit-0119)
            self.assertEqual([p.env["LICHII_COOP_PROBLEM_ASK"] for p in started], ["0", "0"])
            ga, gb = fakes.values()
            for g in (ga, gb):
                shots = [os.path.basename(r["path"]) for r in g.cmds("shot")]
                self.assertIn("loaded-%s.png" % ("A" if g is ga else "B"), shots)
                self.assertIn("t-A-one-%s.png" % ("A" if g is ga else "B"), shots)   # A's mark: both games
                self.assertEqual(len(g.cmds("quit")), 1)
                g.close()
            self.assertEqual(ga.cmds("stick")[0]["y"], 1)
            return steps
            self.assertEqual([r["buttons"] for r in gb.cmds("press")][-1], ["A"])
            with open(os.path.join(out, "player-A.txt")) as f:
                a_log = f.read()
            self.assertIn("coop: test give sent", a_log)   # (the fake module emptied the commands file: taken)
            self.assertEqual([p.env["LICHII_COOP_TEST_COMMANDS"] for p in started],
                             [os.path.join(out, "commands-%s.txt" % x) for x in "AB"])
            self.assertIn("coop: test script done", a_log)


class FindLogTest(unittest.TestCase):
    def test_rc3_and_rc4_places_newest_wins(self):
        import tempfile
        with tempfile.TemporaryDirectory() as game:
            self.assertIsNone(hs.find_log(game))
            rc3 = os.path.join(game, "longshot_log.txt")
            with open(rc3, "w") as f:
                f.write("rc3")
            self.assertEqual(hs.find_log(game), rc3)
            os.makedirs(os.path.join(game, "logs"))
            rc4 = os.path.join(game, "logs", "longshot_log.txt")
            with open(rc4, "w") as f:
                f.write("rc4")
            os.utime(rc3, (1000, 1000))  # an rc.3 log left from an older build
            self.assertEqual(hs.find_log(game), rc4)
            os.utime(rc4, (500, 500))
            self.assertEqual(hs.find_log(game), rc3)

    def test_bin_layout(self):
        import tempfile
        with tempfile.TemporaryDirectory() as game:
            os.makedirs(os.path.join(game, "bin", "logs"))
            open(os.path.join(game, "bin", "longshot.exe"), "w").close()
            log = os.path.join(game, "bin", "logs", "longshot_log.txt")
            with open(log, "w") as f:
                f.write("x")
            self.assertEqual(hs.find_log(game), log)
            self.assertIn(os.path.join(game, "logs", "longshot_log.txt"), hs.log_candidates(game))


class TestDelayTest(unittest.TestCase):
    """The server's TEST-ONLY delay (server/test_delay.hpp) from run.ps1 -Lag / -Jitter on Longshot."""

    def test_args(self):
        self.assertEqual(hs.test_delay_args(0, 0), [])
        self.assertEqual(hs.test_delay_args(250, 60), ["--test-delay-ms", "250", "--test-jitter-ms", "60"])
        self.assertEqual(hs.test_delay_args(0, 20), ["--test-delay-ms", "0", "--test-jitter-ms", "20"])

    def test_options(self):
        import argparse
        p = argparse.ArgumentParser()
        hs.add_test_delay_options(p)
        a = p.parse_args(["--test-delay-ms", "250", "--test-jitter-ms", "60"])
        self.assertEqual((a.test_delay_ms, a.test_jitter_ms), (250, 60))
        a = p.parse_args([])
        self.assertEqual((a.test_delay_ms, a.test_jitter_ms), (0, 0))


class NoFairyTest(unittest.TestCase):
    """A bottled fairy turns a lethal hit into the game's own death and revive, never down-but-out (coop_dbno), so
    scenarios that hurt a player empty the bottles first (3 VOID runs on 2026-11-20: the lane saves have a fairy)."""

    def test_expands_to_every_bottle_set_empty(self):
        steps = hs.parse("mark start\nnofairy\nwait 10\n")
        sets = [s for s in steps if s.kind == "setenum"]
        self.assertEqual(len(sets), 5)
        self.assertEqual([s.name for s in sets], list(hs.BOTTLE_ITEMS))
        self.assertTrue(all(s.start == "Empty" and s.text == "setenum %s Empty" % s.name for s in sets))
        self.assertTrue(all(s.line == 2 for s in sets))
        self.assertIn("setenum", hs.MODULE_ONLY)  # written to the module's commands file as each step's text
        with self.assertRaises(hs.ScriptError):
            hs.parse("nofairy now\n")

    def test_bottle_hashes_are_the_hosts(self):
        # coop/host/include/coop/host/game_items.hpp letters::kBottles: {IsValid, BottleItem} per bottle.
        header = os.path.join(HERE, "..", "..", "..", "coop", "host", "include", "coop", "host", "game_items.hpp")
        with open(header, encoding="utf-8") as f:
            text = f.read()
        block = text[text.index("kBottles{{"):]
        block = block[:block.index("}};")]
        items = [pair.split(",")[1].strip().rstrip("}") for pair in block.split("{")[3:]]
        self.assertEqual(tuple(i.lower() for i in items), hs.BOTTLE_ITEMS)

    def test_every_scenario_that_hurts_empties_the_bottles_first(self):
        for f in sorted(glob.glob(os.path.join(HERE, "..", "scenarios", "*.txt"))):
            if f.endswith(".steps.txt"):
                continue
            if f.endswith(".inc.txt"):
                continue  # a shared part, checked inside the scenarios that include it
            text = hs.read_script(f)  # with its `include` lines in place
            if "BottleItem Fairy" in text:
                continue  # puts a fairy in on purpose (hs-fairy-revive)
            steps = hs.parse(text)
            hurts = [i for i, s in enumerate(steps) if s.kind == "hurt"]
            if not hurts:
                continue
            emptied = {s.name for s in steps[:hurts[0]] if s.kind == "setenum" and s.start == "Empty"}
            with self.subTest(scenario=os.path.basename(f)):
                self.assertTrue(set(hs.BOTTLE_ITEMS) <= emptied, "add `nofairy` before the first hurt")

    def test_every_scenario_chat_line_fits_the_protocol(self):
        # A chat line over coop::protocol::kMaxChatChars (200 characters) is refused by the client ("NOT sent"):
        # proof-01112-c run 3 lost its long line that way (236 characters).
        header = os.path.join(HERE, "..", "..", "..", "coop", "protocol", "include", "coop", "protocol", "messages", "base.hpp")
        with open(header, encoding="utf-8") as h:
            limit = int(re.search(r"kMaxChatChars = (\d+);", h.read()).group(1))
        for f in sorted(glob.glob(os.path.join(HERE, "..", "scenarios", "*.txt"))):
            if f.endswith(".steps.txt"):
                continue
            for s in hs.parse(hs.read_script(f)):
                if s.kind == "chat":
                    with self.subTest(scenario=os.path.basename(f), chat=s.name[:30]):
                        self.assertLessEqual(len(s.name), limit)


class DropTest(unittest.TestCase):
    """Row 178's fall guard in a game: `drop NAME METRES` (a boss of ours put METRES down, test only)."""

    def test_parses_and_goes_to_the_module(self):
        steps = hs.parse("drop Enemy_DungeonBoss_PhantomGanon 60\n")
        self.assertEqual((steps[0].kind, steps[0].name, steps[0].start), ("drop", "Enemy_DungeonBoss_PhantomGanon", "60"))
        self.assertEqual(steps[0].text, "drop Enemy_DungeonBoss_PhantomGanon 60")
        self.assertIn("drop", hs.MODULE_ONLY)
        for bad in ("drop\n", "drop X\n", "drop X 0\n", "drop X 501\n", "drop X 1.5\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)


class VerbTest(unittest.TestCase):
    """Row 287: `verb NAME N` (a boss of ours runs action verb N, test only)."""

    def test_parses_and_goes_to_the_module(self):
        steps = hs.parse("verb Enemy_DungeonBoss_PhantomGanon 139\n")
        self.assertEqual((steps[0].kind, steps[0].name, steps[0].start), ("verb", "Enemy_DungeonBoss_PhantomGanon", "139"))
        self.assertIn("verb", hs.MODULE_ONLY)
        for bad in ("verb\n", "verb X\n", "verb X 0\n", "verb X 501\n", "verb X 1.5\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)

    def test_bossphase_parses_and_goes_to_the_module(self):
        steps = hs.parse("bossphase Enemy_DungeonBoss_PhantomGanon 2\n")
        self.assertEqual((steps[0].kind, steps[0].name, steps[0].start),
                         ("bossphase", "Enemy_DungeonBoss_PhantomGanon", "2"))
        self.assertIn("bossphase", hs.MODULE_ONLY)
        for bad in ("bossphase\n", "bossphase X\n", "bossphase X 0\n", "bossphase X 10\n", "bossphase X 1.5\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)


class AwaitTest(unittest.TestCase):
    """Row 325: `await TICKS REGEX`, until a new line of the game's own log matches (the runner reads it, no module)."""

    LINE = "[hos Presentation Thread] coop: objects: anim Enemy_DungeonBoss_Dodongo 0x1050 'Rolling_Loop'"
    RX = r"anim Enemy_DungeonBoss_Dodongo \S+ 'Rolling_Loop'$"

    def test_parses_the_rest_of_the_line_as_the_regex(self):
        steps = hs.parse("await 600 %s   # a comment\n" % self.RX)
        self.assertEqual((steps[0].kind, steps[0].ticks, steps[0].name), ("await", 600, self.RX))
        self.assertNotIn("await", hs.MODULE_ONLY)   # the runner's own step: plays on any module
        for bad in ("await\n", "await 600\n", "await x foo\n", "await -1 foo\n", "await 60 (\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)

    def test_waits_for_a_new_matching_line_only(self):
        game = FakeGame()
        text = ["coop: hello", self.LINE + "\r"]   # an old match (and a CRLF log) does not count
        polls = []

        def read_log():
            polls.append(game.clock())
            if len(polls) == 6:
                text.append("coop: objects: anim Enemy_DungeonBoss_Dodongo 0x1050 'Rolling_End' (ours)")
            if len(polls) == 9:
                text.append(self.LINE)
            return "\n".join(text)

        _, log, shots, _, end = play("mark a\nawait 600 %s\nmark b\n" % self.RX, game, read_log=read_log)
        seen = [ln for ln in log.lines if ln.startswith("coop: test await seen")]
        self.assertEqual(len(seen), 1, log.lines)
        self.assertTrue(seen[0].endswith(self.LINE), seen)
        self.assertEqual(shots, ["a", "b"])
        self.assertLess(end - polls[0], 600 / hs.TICKS)   # went on at the line, not at the step's end

    def test_times_out_and_goes_on(self):
        game = FakeGame()
        _, log, shots, _, end = play("await 120 %s\nmark after\n" % self.RX, game, read_log=lambda: self.LINE)
        self.assertTrue(any(ln.startswith("coop: test await timed out") for ln in log.lines), log.lines)
        self.assertEqual(shots, ["after"])

    def test_skipped_without_a_log(self):
        _, log, shots, _, _ = play("await 120 foo\nmark after\n")
        self.assertTrue(any(ln.startswith("coop: test await skipped") for ln in log.lines), log.lines)
        self.assertEqual(shots, ["after"])


class LoadSaveTest(unittest.TestCase):
    """smoke-b-in-load: `loadsave TICKS`, A every 2 s until this game's own save load line, else SETUP-FAIL (the rc17e
    and rc17f smokes' B: 4 fixed presses left it on the Load confirm and 'mark b-in' said in)."""

    # The module's own lines (rc0121-01f02fcc0-smoke game-out-B.txt:2785 and :2788, lichii/hook/coop_hook.cpp).
    START = "[hos ModuleSystemWorker1] coop: save: the game starts loading a save (its own load node)"
    LOADED = "[hos ModuleSystemWorker1] coop: save: the game loaded a save (its own load nodes)"

    @staticmethod
    def a_presses(game):
        return [t for t, r in game.got if r.get("cmd") == "press" and r.get("buttons") == ["A"]]

    def test_parses(self):
        steps = hs.parse("loadsave 5400\n")
        self.assertEqual((steps[0].kind, steps[0].ticks), ("loadsave", 5400))
        self.assertNotIn("loadsave", hs.MODULE_ONLY)   # the runner's own step
        for bad in ("loadsave\n", "loadsave x\n", "loadsave -1\n", "loadsave 60 70\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)

    def test_the_module_lines_match(self):
        self.assertTrue(hs.SAVE_LOAD_LINE.search(self.START))
        self.assertTrue(hs.SAVE_LOAD_LINE.search(self.LOADED))
        self.assertFalse(hs.SAVE_LOAD_LINE.search("coop: save: the host's save is in (172231 bytes)"))
        self.assertFalse(hs.SAVE_LOAD_LINE.search("coop: notice: Host save loading, don't load a save."))

    def test_a_save_already_loading_presses_nothing(self):
        game = FakeGame()
        _, log, shots, _, _ = play("loadsave 5400\nmark b-in\n", game, read_log=lambda: "coop: hi\n" + self.START,
                                   name="B")
        self.assertEqual(self.a_presses(game), [])
        self.assertTrue(any(ln.startswith("coop: test save load seen") for ln in log.lines), log.lines)
        self.assertEqual(shots, ["b-in"])

    def test_presses_a_until_the_load_line(self):
        game = FakeGame()
        text = ["coop: title"]

        def read_log():
            if len(self.a_presses(game)) >= 2 and len(text) == 1:
                text.append(self.START)       # (the second A on the Load confirm started it)
            return "\n".join(text)

        _, log, shots, _, end = play("loadsave 5400\nmark b-in\n", game, read_log=read_log, name="B")
        presses = self.a_presses(game)
        self.assertEqual(len(presses), 2, log.lines)
        self.assertGreaterEqual(presses[1] - presses[0], hs.LOADSAVE_PRESS_S - 0.01)   # one A every 2 s
        self.assertTrue(any("(2 A pressed)" in ln for ln in log.lines), log.lines)
        self.assertEqual(shots, ["b-in"])

    def test_no_load_is_a_setup_fail_and_nothing_after_it_plays(self):
        game = FakeGame()
        shots = []
        p = hs.Player(game.connect(), hs.Log(), shot=shots.append, connect=game.connect, clock=game.clock,
                      sleep=game.clock.sleep, read_log=lambda: "coop: title", name="B")
        with self.assertRaises(RuntimeError) as e:
            p.play(hs.parse("loadsave 600\nmark b-in\n"))
        game.close()
        self.assertTrue(str(e.exception).startswith("SETUP-FAIL B save not loaded"), e.exception)
        self.assertGreaterEqual(len(self.a_presses(game)), 4)   # 10 s: an A every 2 s
        self.assertEqual(shots, [])                             # 'mark b-in' never played

    def test_without_a_game_log_it_cannot_tell(self):
        with self.assertRaises(RuntimeError) as e:
            play("loadsave 600\nmark b-in\n", name="A")
        self.assertTrue(str(e.exception).startswith("SETUP-FAIL A save not loaded"), e.exception)

    def test_the_lane_boot_checks_its_load(self):
        # The default boot (ingame/bt_plugin.py DEFAULT_BOOT): each game's script checks its load before its in-mark;
        # A's warp stays on line 7 (tests cite scenarios/live-kakariko-child.A.txt:7).
        here = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "scenarios")
        for x, mark in (("A", "a-in"), ("B", "b-in")):
            with open(os.path.join(here, "live-kakariko-child.%s.txt" % x), encoding="utf-8") as f:
                text = f.read()
            kinds = [(s.kind, s.name) for s in hs.parse(text)]
            load = kinds.index(("loadsave", ""))
            self.assertLess(load, kinds.index(("mark", mark)), x)
            self.assertGreater(load, kinds.index(("mark", "title")), x)
        with open(os.path.join(here, "live-kakariko-child.A.txt"), encoding="utf-8") as f:
            self.assertEqual(f.read().split("\n")[6], "warp KakarikoVillage_Child Kakariko_WellSide")


class AfterHeaderTest(unittest.TestCase):
    """smoke-pause-b-0130: `#! after MARK GAME TICKS REGEX`, a script held after its mark until the OTHER game's log
    has the line (rc17s smoke: A's save reached B on its title, B's own presses loaded slot_03, smoke-pause-B FAIL)."""

    B_LOAD = "[hos Presentation Thread] coop: save: the game starts loading a save (its own load node)"

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def header(self, *lines):
        path = os.path.join(self.tmp, "x.A.txt")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\nmark title\npress A\n")
        return path

    @staticmethod
    def a_presses(game):
        return [t for t, r in game.got if r.get("cmd") == "press" and r.get("buttons") == ["A"]]

    def test_parses(self):
        got = hs.header_after(self.header("#! after title B 7200 coop: save: the game (starts loading|loaded) a save"))
        self.assertEqual(got, {"title": ("B", 7200, "coop: save: the game (starts loading|loaded) a save")})
        self.assertEqual(hs.header_after(self.header("# after title B 60 x", "#! timeout 900")), {})
        for bad in ("#! after title C 60 x", "#! after title B x60 x", "#! after title B 60", "#! after title B 60 (",
                    "#! after title"):
            with self.assertRaises(hs.ScriptError, msg=bad):
                hs.header_after(self.header(bad))
        with self.assertRaises(hs.ScriptError):
            hs.header_after(self.header("#! after title B 60 x", "#! after title B 60 y"))

    def test_the_module_never_sees_it(self):
        # (the module's parser and hookshot.parse share one grammar: a '#' line is a comment to both)
        steps = hs.parse("#! after title B 60 coop: x\nmark title\npress A\n")
        self.assertEqual([s.kind for s in steps], [s.kind for s in hs.parse("mark title\npress A\n")])

    def test_holds_until_the_other_games_line(self):
        game = FakeGame()
        t0 = game.clock()
        b_log = ["coop: title"]

        def read_b():
            if game.clock() >= t0 + 5.0 and len(b_log) == 1:
                b_log.append(self.B_LOAD)   # (B's own load starts 5 s in)
            return "\n".join(b_log)

        _, log, shots, _, _ = play("mark title\npress A\n", game, after={"title": ("B", 7200, hs.SAVE_LOAD_LINE.pattern)},
                                   other_logs={"B": read_b})
        presses = self.a_presses(game)
        self.assertEqual(len(presses), 1, log.lines)
        self.assertGreaterEqual(presses[0] - t0, 5.0)       # never on the title before B loaded
        self.assertTrue(any(ln.startswith("coop: test after title: B seen after") for ln in log.lines), log.lines)
        self.assertEqual(shots, ["title"])

    def test_a_line_already_there_holds_nothing(self):
        game = FakeGame()
        t0 = game.clock()
        _, log, _, _, _ = play("mark title\npress A\n", game, after={"title": ("B", 7200, hs.SAVE_LOAD_LINE.pattern)},
                               other_logs={"B": lambda: "coop: hi\n" + self.B_LOAD})
        self.assertLess(self.a_presses(game)[0] - t0, 1.0)

    def test_timeout_goes_on_and_says_so(self):
        game = FakeGame()
        t0 = game.clock()
        _, log, _, _, _ = play("mark title\npress A\n", game, after={"title": ("B", 600, hs.SAVE_LOAD_LINE.pattern)},
                               other_logs={"B": lambda: "coop: title"})
        presses = self.a_presses(game)
        self.assertEqual(len(presses), 1)
        self.assertGreaterEqual(presses[0] - t0, 10.0)      # 600 ticks
        self.assertTrue(any("coop: test after title: B timed out" in ln for ln in log.lines), log.lines)

    def test_other_game_not_in_the_run_is_skipped(self):
        game = FakeGame()
        t0 = game.clock()
        _, log, _, _, _ = play("mark title\npress A\n", game, after={"title": ("B", 600, "x")})
        self.assertLess(self.a_presses(game)[0] - t0, 1.0)
        self.assertTrue(any("coop: test after title skipped (game B is not in this run)" in ln for ln in log.lines))

    def test_the_lane_boot_holds_the_host_for_the_guests_load(self):
        here = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "scenarios")
        got = hs.header_after(os.path.join(here, "live-kakariko-child.A.txt"))
        self.assertEqual(list(got), ["title"])
        game, ticks, pattern = got["title"]
        self.assertEqual((game, pattern), ("B", hs.SAVE_LOAD_LINE.pattern))
        self.assertGreaterEqual(ticks, 5400 + 840)          # B's loadsave 5400 + its 4 presses' 840 ticks
        self.assertEqual(hs.header_after(os.path.join(here, "live-kakariko-child.B.txt")), {})

    def test_every_live_boot_with_a_guest_load_holds_the_host(self):
        # (every live-*.A.txt whose B checks its own load presses the title open loop the same way: the same race)
        here = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "scenarios")
        seen = 0
        for a in sorted(glob.glob(os.path.join(here, "live-*.A.txt"))):
            b = a[:-len(".A.txt")] + ".B.txt"
            if not os.path.isfile(b) or "loadsave" not in [s.kind for s in hs.parse(hs.read_script(b))]:
                continue
            seen += 1
            self.assertEqual(hs.header_after(a), {"title": ("B", 7200, hs.SAVE_LOAD_LINE.pattern)}, a)
        self.assertGreaterEqual(seen, 15)


class BurstTest(unittest.TestCase):
    """Issue 166: `burst NAME FRAMES [TICKS REGEX]`, the game held and shot frame by frame (the runner's own step)."""

    LINE = "coop: spawn: CoopShotFx_Seed: copy 1 played its hit effect through the game's own emit"

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def path(self, name):
        p = os.path.join(self.tmp, name + ".png")
        with open(p, "wb") as f:   # (the fake bridge writes no file: the burst's deletes are checked on these)
            f.write(b"png")
        return p

    def test_parse(self):
        s = hs.parse("burst hit 60 600 played its hit effect\n")[0]
        self.assertEqual((s.kind, s.name, s.radius, s.ticks, s.start), ("burst", "hit", 60, 600, "played its hit effect"))
        s = hs.parse("burst own 45   # B's own seed\n")[0]
        self.assertEqual((s.kind, s.radius, s.start), ("burst", 45, ""))
        self.assertNotIn("burst", hs.MODULE_ONLY)

    def cmds(self, game):
        return [r.get("cmd") for _, r in game.got if r.get("cmd") in ("pause", "step", "shot", "resume")]

    def test_fixed_burst_holds_steps_and_shoots_then_lets_go(self):
        game = FakeGame()
        _, log, shots, _, _ = play("burst own 3\nmark after\n", game, burst_path=self.path)
        self.assertEqual(self.cmds(game), ["pause", "step", "shot", "step", "shot", "step", "shot", "resume"])
        steps = [r for _, r in game.got if r.get("cmd") == "step"]
        self.assertTrue(all(r.get("frames") == 1 for r in steps))
        paths = [r.get("path") for _, r in game.got if r.get("cmd") == "shot"]
        self.assertEqual([os.path.basename(p) for p in paths], ["own-000.png", "own-001.png", "own-002.png"])
        self.assertEqual(shots, ["after"])
        self.assertTrue(any("burst own: 3 shots" in ln for ln in log.lines), log.lines)

    def test_line_burst_keeps_the_shots_before_the_line_and_the_frames_after(self):
        game = FakeGame()
        text = [self.LINE]   # an old match does not start it
        reads = []

        def read_log():
            reads.append(1)
            if len(reads) == 50:
                text.append(self.LINE)
            return "\n".join(text)

        _, log, _, _, _ = play("burst hit 5 600 played its hit effect\n", game, burst_path=self.path, read_log=read_log)
        n = sum(1 for _, r in game.got if r.get("cmd") == "shot")
        self.assertEqual(n, 49 + 5)   # the line seen after the 49th shot, then 5 more
        left = sorted(os.listdir(self.tmp))
        self.assertEqual(len(left), hs.BURST_BEFORE + 5, left)   # the older ones deleted
        self.assertEqual(left[0], "hit-%03d.png" % (49 - hs.BURST_BEFORE))
        self.assertEqual(self.cmds(game)[-1], "resume")
        self.assertTrue(any("line seen at shot 48" in ln for ln in log.lines), log.lines)

    def test_no_line_stops_at_ticks_and_lets_go(self):
        game = FakeGame()
        _, log, _, _, _ = play("burst hit 5 10 never\nmark after\n", game, burst_path=self.path, read_log=lambda: "")
        self.assertEqual(sum(1 for _, r in game.got if r.get("cmd") == "shot"), 11)
        self.assertEqual(self.cmds(game)[-1], "resume")
        self.assertTrue(any("no line after 11 frames" in ln for ln in log.lines), log.lines)

    def test_no_shots_no_burst(self):
        game = FakeGame()
        _, log, _, _, _ = play("burst own 3\n", game)
        self.assertEqual(self.cmds(game), [])
        self.assertTrue(any("burst own skipped" in ln for ln in log.lines), log.lines)


class SkipToTest(unittest.TestCase):
    """epona-seen: `skipto MARK REGEX`, on at the later mark once the game's own log has a matching line written since
    the last mark played (a try starts at a mark)."""

    RIDE = "[hos Presentation Thread] coop: ride: we ride Animal_Epona_Adult, sending PLAYER_RIDE (1 horse seen)"
    SCRIPT = ("mark try1\nskipto on coop: ride: we ride\nmark try2\nskipto on coop: ride: we ride\nmark try3\n"
              "mark on\nmark after\n")

    @classmethod
    def run_with(cls, script, text, after_mark):
        """The ride line comes into the log just after the mark `after_mark` (after the mark's own log read)."""
        shots, pending = [], []

        def shot(name):
            shots.append(name)
            if name == after_mark:
                pending.append(cls.RIDE)

        def read_log():
            out = "\n".join(text)
            text.extend(pending)   # written after this read: the next one sees it
            pending.clear()
            return out

        game = FakeGame()
        log = hs.Log()
        p = hs.Player(game.connect(), log, shot=shot, connect=game.connect, clock=game.clock, sleep=game.clock.sleep,
                      read_log=read_log)
        p.play(hs.parse(script))
        game.close()
        return shots, log

    def test_parses_and_needs_a_later_mark(self):
        steps = hs.parse("skipto on coop: ride: we ride   # a comment\nmark on\n")
        self.assertEqual((steps[0].kind, steps[0].name, steps[0].start), ("skipto", "on", "coop: ride: we ride"))
        self.assertNotIn("skipto", hs.MODULE_ONLY)   # the runner's own step
        for bad in ("skipto on\nmark on\n", "skipto on (\nmark on\n", "skipto on x\n", "mark on\nskipto on x\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)

    def test_skips_to_the_mark_once_the_line_is_new(self):
        text = ["coop: hello", self.RIDE + "\r"]   # an older match (and a CRLF log): not since the last mark
        shots, log = self.run_with(self.SCRIPT, text, "try2")
        self.assertEqual(shots, ["try1", "try2", "on", "after"])   # try3 not played
        self.assertTrue(any(ln.startswith("coop: test skipto on: not seen") for ln in log.lines), log.lines)
        self.assertTrue(any(ln.startswith("coop: test skipto on: seen (") and ln.endswith("1 steps not played")
                            for ln in log.lines), log.lines)

    def test_counts_from_the_last_mark_only(self):
        # getting on again logs the line getting on did: the second try (after its mark) must not skip on it
        text = ["coop: hello"]
        script = ("mark first\nskipto on1 coop: ride: we ride\nmark miss1\nmark on1\nmark again\n"
                  "skipto on2 coop: ride: we ride\nmark try2\nmark on2\n")
        shots, _ = self.run_with(script, text, "first")
        self.assertEqual(shots, ["first", "on1", "again", "try2", "on2"])

    def test_never_seen_plays_every_step(self):
        _, log, shots, _, _ = play(self.SCRIPT, read_log=lambda: "coop: hello")
        self.assertEqual(shots, ["try1", "try2", "try3", "on", "after"])

    def test_skipped_without_a_log(self):
        _, log, shots, _, _ = play(self.SCRIPT)
        self.assertEqual(shots, ["try1", "try2", "try3", "on", "after"])
        self.assertTrue(any(ln.startswith("coop: test skipto skipped") for ln in log.lines), log.lines)


class GrammarTest(unittest.TestCase):
    """Row 325 review: one scenario grammar for both readers. The same lists are in tests/lichii/testinput_test.cpp
    ('testinput: the runner's grammar'): every line here is taken by both parsers or refused by both."""

    TAKEN = ("wait 1", "wait 36000", "wait 0007", "hold A 36000", "press A 1", "stick -1 +1 5", "stick .5 -0.5 5",
             "toward 1 2 36000", "goto 1.5 -2 0.2 600", "goto .5 5. 1", "goto 1e3 -1E-2", "goto 1000000 -1000000",
             "burst b 1", "burst hit-1.a_B 600", "burst b 60 600 played its (hit) effect", "burst b 0060 0 x", "await 0 x", "await 99999999999 x", "skipto z coop: ride: we ride (x)", "song EponaSong", "song EponaSong 24", "song EponaSong 0024 36000", "hit X 80", "drop X 500", "hurt 1", "setflag F -2147483648",
             "setflag F 2147483647", "setflag F 007")
    REFUSED = ("wait 0", "wait 36001", "wait +5", "wait -0", "wait 1_0", "wait 0000000001", "hold A 0", "press A 0",
               "stick 0 0 0", "toward 1 2 0", "toward 1 2 36001", "goto 1 2 1 0", "burst b 0", "burst b 601", "burst b 0000000601", "burst b 60 600", "burst b", "burst b/x 60", "burst b +5", "burst b 60 -1 x", "await -1 x", "await +1 x", "skipto z", "song", "song EponaSong 0", "song EponaSong 36001", "song EponaSong +5", "song EponaSong 24 90 1", "song EponaSong 0000000001",
               "await 1_0 x", "goto 0x10 2", "goto 1_0 2", "goto inf 2", "goto nan 2", "goto 1000001 2", "goto 1e7 2",
               "goto . 2", "goto 1e 2", "stick 0x1 0 5", "hit X 0", "hit X 81", "hit X ²", "drop X 501",
               "hurt 81", "hurt ³", "setflag F 2147483648", "setflag F -2147483649", "setflag F --5",
               "setflag F +5")

    def test_taken_by_the_runner(self):
        for line in self.TAKEN:
            with self.subTest(line=line):
                hs.parse(line + "\nmark z\n")

    def test_refused_by_the_runner_as_the_line_s_error(self):
        for line in self.REFUSED:
            with self.subTest(line=line):
                with self.assertRaises(hs.ScriptError) as e:
                    hs.parse(line + "\nmark z\n")
                self.assertIn("line 1:", str(e.exception))


class ScenarioFilesTest(unittest.TestCase):
    """Row 325's proof pair parses (await, stun, event steps)."""

    def test_kd_roll_hold_325_parses(self):
        here = os.path.join(HERE, "..", "scenarios")
        for x in ("A", "B"):
            steps = hs.parse(hs.read_script(os.path.join(here, "kd-roll-hold-325.%s.txt" % x)))
            kinds = [s.kind for s in steps]
            self.assertIn("await", kinds)
            self.assertIn("stun", kinds)
            self.assertIn("event", kinds)

    def test_every_runner_verb_is_the_modules(self):
        # Row 325 review: the module's own parser (lichii/hook/coop_testinput.cpp Parse) reads every scenario too
        # (testinput_test 'every autotest scenario script parses', and the emulator played them whole), so a verb
        # only this runner plays (await) must still be one of its verbs, or that test goes red on a scenario using it.
        import re
        with open(os.path.join(HERE, "..", "hookshot.py"), encoding="utf-8") as f:
            runner = f.read()
        with open(os.path.join(HERE, "..", "..", "..", "lichii", "hook", "coop_testinput.cpp"), encoding="utf-8") as f:
            module = set(re.findall(r'cmd == "([A-Z]+)"', f.read()))
        verbs = set(re.findall(r'cmd == "([A-Z]+)"', runner))
        for group in re.findall(r'cmd in \(([^)]*)\)', runner):
            verbs.update(re.findall(r'"([A-Z]+)"', group))
        self.assertIn("AWAIT", verbs)
        self.assertGreater(len(verbs), 20)
        self.assertEqual(sorted(verbs - module), [], "verbs hookshot.py reads that coop_testinput.cpp's Parse does not")


class PackStartTest(unittest.TestCase):
    """Row 265 (0.11.12): a game this file starts gets the kit's start of the pack (play.ps1 Use-KitPuppetPack, then
    Invoke-KitSizeTableMerge): your own tunic files first, then the merge, so another mod's Link model (Character
    Select's) names your own tunic textures and the module can paint them (the Customize preview's Kokiri row)."""

    CHILD = b"FRES" + bytes(12) + b"Angin_Tile_A_Alb\x00Angin_Tile_A_Dark_Alb\x00Mt_Cloth_Parts_Player_Child_Alb\x00"

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="hookshot_pack_start_")
        self.game = os.path.join(self.dir, "lane1-A")
        self.mods = os.path.join(self.game, "mods")
        self.pack = os.path.join(self.mods, *hs.PACK_REL[1:])
        self.put(os.path.join(self.game, "longshot.exe"), b"")
        self.put(os.path.join(self.pack, "coop_self", "green.Angin_Tile_S_Alb.bntx.zs"), b"own green tile")
        self.put(os.path.join(self.pack, "coop_puppet.json"), json.dumps({
            "tunics": {"green": ["x"]},
            "self_files": {"green": {"Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/green.Angin_Tile_S_Alb.bntx.zs"}},
        }).encode())
        self.model = os.path.join(self.mods, "OoT Character Select", "romfs", "Model",
                                  "Player_Child.Player_Child.bfres.zs")
        self.put(self.model, self.CHILD)
        self.tile = os.path.join(self.pack, "romfs", "Tex", "Angin_Tile_S_Alb.bntx.zs")
        self.lines = []

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def test_folders_as_the_kit_finds_them(self):
        mods, pack, romfs = hs.pack_folders(self.game)
        self.assertEqual((mods, pack, romfs), (self.mods, self.pack, ""))
        os.makedirs(os.path.join(self.game, "romfs", "Pack"))
        self.assertEqual(hs.pack_folders(self.game)[2], os.path.join(self.game, "romfs"))

    def test_your_tunic_files_go_in_before_the_merge(self):
        from puppet_pack import merge_tables, self_tunic
        calls = []
        real_put, real_main = self_tunic.put, merge_tables.main
        self_tunic.put = lambda pack, color, painted=True: calls.append(("put", pack, color)) or "green"
        merge_tables.main = lambda argv=None: calls.append(("merge", argv)) or 0
        try:
            hs.pack_start(self.game, {"LICHII_COOP_COLOR": "yellow"}, self.lines.append)
        finally:
            self_tunic.put, merge_tables.main = real_put, real_main
        self.assertEqual(calls, [("put", self.pack, "yellow"), ("merge", ["--mods", self.mods])])
        self.assertEqual(self.lines, ["own tunic files: green"])

    def test_the_colour_from_the_options_and_tunics_off(self):
        from puppet_pack import merge_tables, self_tunic
        self.put(os.path.join(self.game, "coop-options.ini"), b"color = red\n")
        seen = []
        real_put, real_main = self_tunic.put, merge_tables.main
        self_tunic.put = lambda pack, color, painted=True: seen.append(color) or ""
        merge_tables.main = lambda argv=None: 0
        try:
            hs.pack_start(self.game, {}, self.lines.append)
            hs.pack_start(self.game, {"LICHII_COOP_TUNICS": "0"}, self.lines.append)
        finally:
            self_tunic.put, merge_tables.main = real_put, real_main
        self.assertEqual(seen, ["red", ""])
        self.assertEqual(self.lines, ["own tunic files: none (the game's green)"] * 2)

    def test_character_selects_link_model_names_your_own_tunic(self):
        try:
            import zstandard  # noqa: F401 (merge_tables' size tables; CI installs it)
        except ImportError:
            self.skipTest("no zstandard")
        import contextlib
        import io
        with contextlib.redirect_stdout(io.StringIO()) as said:
            hs.pack_start(self.game, {}, self.lines.append)
        self.assertTrue(os.path.isfile(self.tile), said.getvalue())
        with open(self.model, "rb") as f:
            model = f.read()
        self.assertIn(b"Angin_Tile_S_Alb\x00", model, said.getvalue())
        self.assertNotIn(b"Angin_Tile_A_Alb\x00", model)
        self.assertIn("names co-op's own tunic textures now", said.getvalue())

    def test_no_pack_nothing(self):
        shutil.rmtree(self.pack)
        self.assertEqual(hs.pack_start(self.game, {}, self.lines.append), [])
        self.assertEqual(self.lines, [])
        with open(self.model, "rb") as f:
            self.assertEqual(f.read(), self.CHILD)
class WindowPlacementTest(unittest.TestCase):
    """hookshot.py run puts the game windows on the chosen monitor and never starts a game without one."""

    def test_no_monitor_at_all_stops_the_run_before_any_game_starts(self):
        import tempfile
        from unittest import mock
        started = []
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(hs, "WINDOWS", True), \
                mock.patch.object(hs.placement, "monitors", lambda: []), \
                mock.patch.object(hs.subprocess, "Popen", lambda *a, **k: started.append(a)):
            open(os.path.join(tmp, "s.txt"), "w").close()
            with self.assertRaises(SystemExit) as c:
                hs.main(["run", "--game-a", tmp, "--game-b", tmp, "--out", os.path.join(tmp, "o"), "--script-a",
                         os.path.join(tmp, "s.txt"), "--display", "DISPLAY9"])
        # (display-pick-c124, OWNER 2026-11-26: a named monitor that is not connected falls back to a connected one;
        # only no connected monitor at all stops the run, whatever --display names)
        self.assertIn("no monitor is connected", str(c.exception))
        self.assertEqual(started, [])

    def test_games_start_without_activating_their_window(self):
        flags = hs.popen_flags()
        if hs.WINDOWS:
            self.assertEqual(flags["startupinfo"].wShowWindow, 4)   # SW_SHOWNOACTIVATE
            self.assertTrue(flags["startupinfo"].dwFlags & hs.subprocess.STARTF_USESHOWWINDOW)
        else:
            self.assertEqual(flags, {"start_new_session": True})

    def test_a_failed_placement_is_said_and_does_not_end_the_run(self):
        from unittest import mock
        said = []
        with mock.patch.object(hs, "WINDOWS", True), \
                mock.patch.object(hs.placement, "place_pids", side_effect=hs.placement.PlacementError("no monitor")):
            hs.place_games({"A": 1}, "DISPLAY9", said.append)
        self.assertEqual(said, ["window placement: no monitor"])

    def test_the_placed_line_names_the_monitor_actually_used(self):
        from unittest import mock
        said = []
        one = [{"name": "\\\\.\\DISPLAY1", "work": (0, 0, 1920, 1040), "primary": True}]
        with mock.patch.object(hs, "WINDOWS", True),                 mock.patch.object(hs.placement, "monitors", lambda: one),                 mock.patch.object(hs.placement, "place_pids", return_value=[(1, (0, 0, 960, 600))]):
            hs.place_games({"A": 1}, "DISPLAY2", said.append)
        self.assertEqual(len(said), 1)
        self.assertIn("on \\\\.\\DISPLAY1", said[0])
        self.assertNotIn("DISPLAY2", said[0])


class WarpSceneCheckTest(unittest.TestCase):
    """`warp Market` (the scenes are Market_Child and Market_Adult): the module's test warp refuses a scene it does not
    know and nothing moves, so the runner refuses it at once instead of leaving a run that goes on with the scene
    unchanged (the old module wrote the name into the game, which crashed a game worker, 2026-11-23)."""

    def test_an_unknown_scene_is_refused_when_the_script_is_read(self):
        with self.assertRaises(hs.ScriptError) as ctx:
            hs.parse("wait 5\nwarp Market\n")
        msg = str(ctx.exception)
        self.assertTrue(msg.startswith("line 2: unknown scene 'Market'"), msg)
        self.assertIn("Market_Adult", msg)
        self.assertIn("Market_Child", msg)
        for bad in ("warp NoSuchPlace Entrance\n", "warp market_child\n", "warp Market_Child/x\n"):
            with self.assertRaises(hs.ScriptError):
                hs.parse(bad)

    def test_real_scenes_and_the_bridges_index_still_parse(self):
        steps = hs.parse("warp Market_Child\nwarp InsideTheDekuTree Entrance\nwarp BossRushIntervalRoom\n"
                         "warp PhantomGanonStage PhantomGanonStage\nwarp 3\n")
        self.assertEqual([x.name for x in steps], ["Market_Child", "InsideTheDekuTree", "BossRushIntervalRoom",
                                                   "PhantomGanonStage", "3"])

    def test_nothing_is_sent_for_a_refused_script(self):
        game = FakeGame()
        b = game.connect()
        with self.assertRaises(hs.ScriptError):
            hs.Player(b, hs.Log(), clock=game.clock, sleep=game.clock.sleep).play(hs.parse("warp Market\n"))
        game.close()
        self.assertEqual(game.cmds("teleport"), [])

    def test_the_list_is_read_from_the_modules_source_and_matches_it(self):
        scenes = hs.known_scenes()
        self.assertIsNotNone(scenes)
        self.assertIn("Market_Child", scenes)
        self.assertGreater(len(scenes), 70)
        teleport = os.path.join(os.path.dirname(hs.START_POINTS_INC), "coop_teleport.cpp")
        with open(teleport, encoding="utf-8") as f:
            source = f.read()
        for name in hs.EXTRA_SCENES:   # the one literal IsKnownScene has besides the start points
            self.assertIn('"%s"' % name, source)

    def test_without_the_source_nothing_is_checked(self):
        self.assertIsNone(hs.known_scenes(os.path.join(HERE, "no-such-file.inc")))
        self.assertEqual(hs.scene_problem("Market", scenes={"Market_Child"}),
                         "unknown scene 'Market' (did you mean Market_Child?)")
        self.assertEqual(hs.scene_problem("Market_Child", scenes={"Market_Child"}), "")

    def test_live_do_says_so_and_sends_nothing(self):
        import tempfile
        import live
        with tempfile.TemporaryDirectory() as d:
            with open(live.session_file(d), "w", encoding="utf-8") as f:
                json.dump({"games": {}}, f)
            out = live.do(type("A", (), {"session": d, "player": "A", "script": "warp Market; wait 5"})())
        self.assertIn("unknown scene 'Market'", out["error"])
        self.assertNotIn("A", out)   # (no bridge was opened, no look taken)


class WaitWarpsTest(unittest.TestCase):
    """hookshot.py run waits for the scripts' warps (test-bridge-pilot-fa63e90f: B's boot warp was dropped when the
    script ended 1 s after a 'sent, not accepted' teleport, so B stayed in Graveyard_Child in an event)."""

    class P:
        def __init__(self, warps, warp_for=0.2):
            self.warps, self.warp_for = warps, warp_for

    def test_a_warp_that_ends_is_waited_for(self):
        done = []
        t = threading.Thread(target=lambda: (threading.Event().wait(0.3), done.append(1)))
        t.start()
        hs.wait_warps({"B": self.P([t], warp_for=5.0)})
        self.assertEqual(done, [1])

    def test_a_warp_that_never_ends_is_an_error(self):
        stop = threading.Event()
        t = threading.Thread(target=stop.wait, daemon=True)
        t.start()
        try:
            with self.assertRaisesRegex(RuntimeError, "game B: a warp still asking"):
                hs.wait_warps({"B": self.P([t], warp_for=0.1)}, slack=0.1)
        finally:
            stop.set()

    def test_run_waits_before_scenario_played(self):
        with open(hs.__file__, encoding="utf-8") as f:
            src = f.read()
        body = src[src.index("        ts = [threading.Thread(target=play, args=(x,), daemon=True)"):]
        self.assertLess(body.index("wait_warps(players)"), body.index('say("scenario played")'))


class LaneFilesTest(unittest.TestCase):
    """lane_files.py (B #149, tunic-look-0121): every boot puts a lane game's co-op files back to a known set, as the
    save (gate-tunic-309d7180: lane1-A's coop-options.ini kept look_cap_trim = blue + 10 look parts, the test waited
    for 'tunic-3070FF now' and A said 'tunic-3070FF-cap-3070FF'; 9aef275d7: a kept coop-difficulty.ini)."""
    KIT = "# Co-op switches\nauto_update = ask\n# color = green\npvp = off\nLICHII_COOP_PUPPET=1\n"

    def setUp(self):
        import lane_files
        self.lf = lane_files
        self.tmp = tempfile.mkdtemp()
        self.game = os.path.join(self.tmp, "lane1-A")
        os.makedirs(self.game)
        self.kit = os.path.join(self.tmp, "kit-options.ini")
        self.write(self.kit, self.KIT)
        self.kept = os.path.join(self.tmp, "out", "lane-kept-A")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def write(self, path, text):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(text)

    def read(self, path):
        with open(path, encoding="utf-8", newline="") as f:
            return f.read()

    def restore(self):
        return self.lf.restore(self.game, self.kept, kit_options=self.kit)

    def test_lane1_look_leftovers_go(self):
        """The lane1-A file of gate-tunic-309d7180 (its active lines): the kit's file in its place, the old one kept."""
        lane = self.KIT + ("color = white\nmax_players = 4\nlook_goron_tunic = black\npublic_game = on\n"
                           "relay_room = harbor-5865\nlook_cap_trim = blue\nlook_boots = yellow\n")
        opt = os.path.join(self.game, "coop-options.ini")
        self.write(opt, lane)
        self.assertEqual(self.lf.leftovers(self.game, kit_options=self.kit)[0][:30], "coop-options.ini +7 line(s): c")
        line = self.restore()
        self.assertIn("coop-options.ini = the kit's (was +7 line(s): color = white, max_players = 4,", line)
        self.assertIn("look_cap_trim = blue", line)
        self.assertEqual(self.read(opt), self.KIT)
        self.assertEqual(self.read(os.path.join(self.kept, "coop-options.ini")), lane)
        self.assertEqual(self.restore(), "lane files: the known set (nothing changed)")
        self.assertEqual(self.lf.leftovers(self.game, kit_options=self.kit), [])

    def test_missing_options_file_is_made(self):
        self.assertIn("coop-options.ini missing", self.lf.leftovers(self.game, kit_options=self.kit))
        self.assertIn("coop-options.ini = the kit's (was missing)", self.restore())
        self.assertEqual(self.read(os.path.join(self.game, "coop-options.ini")), self.KIT)

    def test_comments_only_differ(self):
        """An older kit's file (other comments, the same key lines: lane 2 on 11-27): replaced, said so, no leftover."""
        self.write(os.path.join(self.game, "coop-options.ini"), self.KIT.replace("# Co-op switches", "# old"))
        self.assertEqual(self.lf.leftovers(self.game, kit_options=self.kit), [])
        self.assertIn("(comments only)", self.restore())

    def test_coop_ini_keeps_name_and_client_id(self):
        ini = os.path.join(self.game, "coop.ini")
        self.write(ini, "# mine\nname = Gerudo-2058\nlast_invite = x@1.2.3.4:27530 room:pw\nlast_host = Someone\n"
                        "client_id = 42\nserver = 1.2.3.4\nrejoin_once = 1\n")
        self.write(os.path.join(self.game, "coop-options.ini"), self.KIT)
        self.assertEqual(self.lf.leftovers(self.game, kit_options=self.kit),
                         ["coop.ini keys last_invite, last_host, server, rejoin_once"])
        self.assertIn("coop.ini without last_invite, last_host, server, rejoin_once", self.restore())
        self.assertEqual(self.read(ini), "# mine\nname = Gerudo-2058\nclient_id = 42\n")
        self.assertIn("last_host = Someone", self.read(os.path.join(self.kept, "coop.ini")))

    def test_kept_choices_moved_aside(self):
        self.write(os.path.join(self.game, "coop-options.ini"), self.KIT)
        for n in ("coop-difficulty.ini", "coop-ngplus.ini", "coop-saves.ini", "coop-character.txt",
                  "coop-character-ages.txt", "coop-bans.txt", "coop-player.ini", "coop-kit.txt", "coop-test-state.txt"):
            self.write(os.path.join(self.game, n), n)
        self.write(os.path.join(self.game, "gold-race", "playthroughs.txt"), "1")
        self.write(os.path.join(self.game, "player-key.txt"), "key")     # (identity: stays)
        line = self.restore()
        for n in self.lf.NONE:
            self.assertIn("%s moved aside" % n, line)
            self.assertFalse(os.path.exists(os.path.join(self.game, n)), n)
            self.assertTrue(os.path.exists(os.path.join(self.kept, n)), n)
        self.assertTrue(os.path.isfile(os.path.join(self.game, "player-key.txt")))
        self.write(os.path.join(self.game, "coop-difficulty.ini"), "again")   # (a second boot: the newer one kept)
        self.restore()
        self.assertEqual(self.read(os.path.join(self.kept, "coop-difficulty.ini")), "again")

    def test_hard_link_is_never_written_into(self):
        """A lane file may be a hard link (testpack.py): the other name keeps the old text."""
        opt = os.path.join(self.game, "coop-options.ini")
        self.write(opt, self.KIT + "color = pink\n")
        other = os.path.join(self.tmp, "other.ini")
        try:
            os.link(opt, other)
        except (OSError, AttributeError):
            self.skipTest("no hard links here")
        self.restore()
        self.assertEqual(self.read(other), self.KIT + "color = pink\n")
        self.assertEqual(self.read(opt), self.KIT)

    def test_no_kit_file_stops_the_boot(self):
        with self.assertRaises(OSError):
            self.lf.restore(self.game, self.kept, kit_options=os.path.join(self.tmp, "none.ini"))

    def test_the_repo_kit_file_has_no_look(self):
        """The known set is the kit's shipped file: its key lines (tools/release/kit/coop-options.ini) name no look,
        colour, host or relay choice, and keep the switches lane runs got from the lanes' files."""
        with open(self.lf.KIT_OPTIONS, "rb") as f:
            active = self.lf._active(f.read())
        keys = [ln.split("=")[0].strip() for ln in active]
        self.assertEqual(sorted(keys), sorted(["auto_update", "pvp", "options_migrated", "options_native_on", "LICHII_COOP_PUPPET", "LICHII_COOP_OBJECTS",
                                               "LICHII_COOP_SPAWN", "LICHII_COOP_BOMB_SHARE", "LICHII_COOP_NATIVE_PLAYER",
                                               "LICHII_COOP_COPY_CTX_REFUSE"]))

    def test_run_says_it_per_game(self):
        self.write(os.path.join(self.game, "coop-options.ini"), self.KIT)
        import lane_files
        old = lane_files.KIT_OPTIONS
        lane_files.KIT_OPTIONS = self.kit
        try:
            restore = lane_files.restore
            lane_files.restore = lambda g, k, kit_options=self.kit: restore(g, k, kit_options)
            line = hs.restore_lane_files(self.game, os.path.join(self.tmp, "out"), "A")
        finally:
            lane_files.KIT_OPTIONS, lane_files.restore = old, restore
        self.assertEqual(line, "A: lane files: the known set (nothing changed)")


if __name__ == "__main__":
    unittest.main()
