"""The session server's start checks and the watchdog's kill-on-close job (exefs-xplay-182cd53b-2 SETUP-FAIL, 11-28).

An orphan coop_server of gate-host170-182cd53b (its watchdog tree-killed at the 01:40 owner pause) held lane 1's UDP
27520 for 6 h. Every later lane-1 session's own server printed 'coop_server: cannot listen on port 27520' and exited,
hookshot.py run slept 1 s and went on, and both games joined the orphan. These tests hold each layer of the fix:
- hookshot.py run: a held port is a SETUP-FAIL naming the holder before the server starts (never killed);
- hookshot.py run: a server that exited at start is a SETUP-FAIL with its own last line;
- live.py server start: the same two checks;
- hs.udp_port_holder: free = '' and held = non-empty (the pid on Windows);
- hs.KillOnCloseJob: a process put in it dies when its holder is killed outright (TerminateProcess);
- live.py adopt: every pid of pids.json (games + server) goes in the job only while it is still that process (its
  image = the session's game/server exe, made no later than the pids.json write: review-tests-153-7);
- live.py Jobs (rca-server-silent-exit-0144): the server in a job that never holds a game, each game in its own, so a
  game launcher's job that closes (`live.py quit A`) never takes the server; the watchdog says a server end it did not ask.
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import types
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import hookshot  # noqa: E402
import live  # noqa: E402
import lanes  # noqa: E402

hs = lanes.hs


OWN_PORTS = (10000, 20000)   # (below every ephemeral range: Windows 49152+, Linux 32768+; below the lane ports 27510+)


def own_port():
    """A UDP port on 127.0.0.1 for this test process alone (tooling-test-server-port-per-run-0141). The old free_port helper
    bound port 0, closed it and used the number later: in between, another gate's run of this file got the same
    ephemeral port from its own bind(0) and held it in test_held_port, so this run's check said 'port 59116 is already
    held by pid 65208 (... test_server_alive.py)' (786e2e7b0 gate, 12-11). No bind(0) hands out a port in OWN_PORTS,
    and each process starts at its own pid's place in it, so concurrent runs pick different ports; a held one (another
    program, a Windows excluded range) is skipped."""
    lo, hi = OWN_PORTS
    start = os.getpid() * 7919 % (hi - lo)
    for i in range(200):
        port = lo + (start + i * 97) % (hi - lo)
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            if hs.WINDOWS and hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
                s.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            s.bind(("127.0.0.1", port))
            return port
        except OSError:
            continue
        finally:
            s.close()
    raise unittest.SkipTest("no free UDP port in %d-%d on 127.0.0.1" % OWN_PORTS)


class Dead:
    returncode = 1

    def poll(self):
        return 1


class Alive:
    returncode = None

    def poll(self):
        return None


class Late:
    """A server that exits only on its Nth poll (a slow start under load)."""
    returncode = None

    def __init__(self, polls):
        self.n = polls

    def poll(self):
        self.n -= 1
        if self.n <= 0:
            self.returncode = 2
            return 2
        return None


class Settle(unittest.TestCase):
    def test_waits_for_a_late_exit_not_a_fixed_second(self):
        s = Late(50)
        t = [0.0]
        hookshot.server_settle(s, 1, ["s"], holder=lambda p, h: "", clock=lambda: t[0],
                               sleep=lambda d: t.__setitem__(0, t[0] + d))
        self.assertEqual(s.returncode, 2)   # (5 s of fake time: past the old fixed 1 s)

    def test_returns_when_the_port_is_bound(self):
        n = []
        hookshot.server_settle(Alive(), 1, ["s"], holder=lambda p, h: n.append(1) or (len(n) > 3 and "pid 1"),
                               sleep=lambda d: None)
        self.assertEqual(len(n), 4)

    def test_gives_up_at_the_deadline(self):
        t = [0.0]
        hookshot.server_settle(Alive(), 1, ["s"], holder=lambda p, h: "", timeout=2, clock=lambda: t[0],
                               sleep=lambda d: t.__setitem__(0, t[0] + d))
        self.assertGreaterEqual(t[0], 2)


class StartChecks(unittest.TestCase):
    def test_bind_host(self):
        self.assertEqual(hookshot.server_bind_host(["s", "--port", "1"]), "127.0.0.1")
        self.assertEqual(hookshot.server_bind_host(["s", "--bind", "10.0.0.5", "--port", "1"]), "10.0.0.5")

    def test_held_port_is_setup_fail_naming_holder(self):
        asked = []
        with self.assertRaises(RuntimeError) as c:
            hookshot.server_port_free(27520, ["s", "--bind", "127.0.0.1"],
                                      holder=lambda p, h: asked.append((p, h)) or "pid 35824 (coop_server.exe: x)")
        self.assertEqual(asked, [(27520, "127.0.0.1")])
        self.assertIn("SETUP-FAIL server: port 27520 is already held by pid 35824 (coop_server.exe: x)", str(c.exception))
        self.assertIn("not killed", str(c.exception))

    def test_free_port_passes(self):
        hookshot.server_port_free(27520, ["s"], holder=lambda p, h: "")

    def test_exited_server_is_setup_fail_with_its_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "server-out.txt")
            with open(out, "w") as f:
                f.write("coop_server: cannot listen on port 27520\n")
            with self.assertRaises(RuntimeError) as c:
                hookshot.server_alive(Dead(), out, 27520, ["s"], holder=lambda p, h: "pid 35824 (coop_server.exe: x)")
            msg = str(c.exception)
            self.assertIn("SETUP-FAIL server: coop_server exited at start (exit 1): coop_server: cannot listen on port 27520",
                          msg)
            self.assertIn("port 27520 is held by pid 35824", msg)

    def test_live_server_passes(self):
        hookshot.server_alive(Alive(), "nowhere", 1, ["s"], holder=lambda p, h: self.fail("asked"))
        hookshot.server_alive(None, "nowhere", 1, ["s"], holder=lambda p, h: self.fail("asked"))


class PortHolder(unittest.TestCase):
    def test_free_and_held(self):
        port = own_port()
        self.assertEqual(hs.udp_port_holder(port), "")
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("127.0.0.1", port))
        try:
            who = hs.udp_port_holder(port)
            for _ in range(2):   # (netstat can time out on a loaded machine: 'an unknown process', gate dcbfe3032)
                if not who.startswith("an unknown process"):
                    break
                who = hs.udp_port_holder(port)
        finally:
            s.close()
        self.assertTrue(who)
        if hs.WINDOWS:
            self.assertIn("pid %d " % os.getpid(), who)
        self.assertEqual(hs.udp_port_holder(port), "")


class RunChecks(unittest.TestCase):
    """hookshot.py run end to end up to the server: games are empty folders (the server checks come first)."""

    def run_main(self, tmp, port, server):
        # (run needs an A script, hookshot.py main: '--script-a (or --only B)'; one plain step, never reached: the
        # server checks come before the games start)
        script = os.path.join(tmp, "a.txt")
        with open(script, "w") as f:
            f.write("press A\n")
        code = hookshot.main(["run", "--script-a", script,
                              "--game-a", os.path.join(tmp, "A"), "--game-b", os.path.join(tmp, "B"),
                              "--out", os.path.join(tmp, "out"), "--name", "t", "--every", "0",
                              "--server", server, "--port", str(port), "--no-restore"])
        with open(os.path.join(tmp, "out", "FAILED.txt"), encoding="utf-8") as f:
            return code, f.read()

    def test_held_port(self):
        with tempfile.TemporaryDirectory() as tmp:
            for x in "AB":
                os.makedirs(os.path.join(tmp, x))
            port = own_port()
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind(("127.0.0.1", port))
            try:
                code, failed = self.run_main(tmp, port, sys.executable)
            finally:
                s.close()
            self.assertEqual(code, 1)
            self.assertIn("SETUP-FAIL server: port %d is already held by" % port, failed)

    def test_server_that_exits_at_start(self):
        # (the Python interpreter as the 'server': it refuses --port and exits 2 at once, as coop_server does on a
        # port it cannot bind)
        with tempfile.TemporaryDirectory() as tmp:
            for x in "AB":
                os.makedirs(os.path.join(tmp, x))
            code, failed = self.run_main(tmp, own_port(), sys.executable)
            self.assertEqual(code, 1)
            self.assertIn("SETUP-FAIL server: coop_server exited at start (exit 2)", failed)


class HostInGameHeldPort(unittest.TestCase):
    """lane273c (12-24): a server left from another session held the port, --host-in-game started no server and so never
    looked; A's in-game host took the next port and B joined the old server."""

    def boot(self, tmp, port, *more):
        for x in "AB":
            os.makedirs(os.path.join(tmp, x))
            open(os.path.join(tmp, x, "longshot.exe" if hookshot.WINDOWS else "longshot"), "w").close()
        script = os.path.join(tmp, "s.txt")
        with open(script, "w") as f:
            f.write("menu host\n")
        started = []
        popen, place = hookshot.subprocess.Popen, hookshot.placement.check_display

        def no_game(args, *more, **kw):
            if "longshot" not in str(args[0]):   # (the port holder's own look-up)
                return popen(args, *more, **kw)
            started.append(args)
            raise OSError("no game in this test")
        hookshot.subprocess.Popen = no_game
        hookshot.placement.check_display = lambda d: {"name": "D", "work": (0, 0, 1, 1)}
        try:
            code = hookshot.main(["run", "--game-a", os.path.join(tmp, "A"), "--game-b", os.path.join(tmp, "B"),
                                  "--script-a", script, "--script-b", script, "--out", os.path.join(tmp, "out"),
                                  "--name", "t", "--every", "0", "--port", str(port), "--no-restore", "--keep-open"]
                                 + list(more))
        finally:
            hookshot.subprocess.Popen, hookshot.placement.check_display = popen, place
        with open(os.path.join(tmp, "out", "FAILED.txt"), encoding="utf-8") as f:
            return code, f.read(), started

    def test_held_port_fails_before_a_game_starts(self):
        port = own_port()
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("127.0.0.1", port))
        try:
            with tempfile.TemporaryDirectory() as tmp:
                code, failed, started = self.boot(tmp, port, "--host-in-game")
        finally:
            s.close()
        self.assertEqual((code, started), (1, []))
        self.assertIn("SETUP-FAIL server: port %d is already held by" % port, failed)

    def test_held_port_is_fine_when_b_pastes_the_hosts_code(self):
        port = own_port()
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("127.0.0.1", port))
        try:
            with tempfile.TemporaryDirectory() as tmp:
                code, failed, started = self.boot(tmp, port, "--host-in-game", "--b-joins-in-game")
        finally:
            s.close()
        self.assertEqual(len(started), 1)
        self.assertIn("no game in this test", failed)

    def test_free_port_goes_on_to_the_games(self):
        with tempfile.TemporaryDirectory() as tmp:
            code, failed, started = self.boot(tmp, own_port(), "--host-in-game")
        self.assertEqual(len(started), 1)
        self.assertIn("no game in this test", failed)


class Linked(unittest.TestCase):
    """After the boot: both games welcomed on the port they were told, as different players."""

    @staticmethod
    def log(number, port):
        return "x\n[hos host] coop: welcomed as player %d on 127.0.0.1:%d\ny\n" % (number, port)

    def wait(self, a, b, told):
        t = [0.0]
        hookshot.wait_linked({"A": lambda: a, "B": lambda: b}, told, timeout=5, clock=lambda: t[0],
                             sleep=lambda d: t.__setitem__(0, t[0] + d))

    def test_two_sessions_fail(self):   # lane273c's own two lines
        with self.assertRaises(RuntimeError) as c:
            self.wait(self.log(1, 27614), self.log(1, 27613), {"A": 27613, "B": 27613})
        self.assertIn("SETUP-FAIL link: the games are not in one session: A is player 1 on port 27614, "
                      "B is player 1 on port 27613; A was to be on port 27613", str(c.exception))

    def test_same_number_and_never_welcomed_fail(self):
        with self.assertRaisesRegex(RuntimeError, "the same player number"):
            self.wait(self.log(1, 5), self.log(1, 6), {"A": 5, "B": 6})
        with self.assertRaisesRegex(RuntimeError, "game B was not welcomed on port 5"):
            self.wait(self.log(1, 5), "", {"A": 5, "B": 5})

    def test_linked(self):
        self.wait(self.log(1, 5), self.log(2, 5), {"A": 5, "B": 5})
        self.wait(self.log(1, 5), self.log(2, 7), {"A": 5, "B": 7})   # (B sent through a proxy's port)
        self.wait(self.log(1, 5), self.log(1, 9) + self.log(2, 5), {"A": 5, "B": 5})   # (the last welcome counts)
        logs = {"A": self.log(1, 5), "B": self.log(2, 5), "C": self.log(3, 5)}
        self.assertIsNone(hookshot.unlinked(logs, dict.fromkeys(logs, 5)))
        self.assertIn("same player", hookshot.unlinked(dict(logs, C=self.log(2, 5)), dict.fromkeys(logs, 5)))

    def test_told_port(self):
        self.assertEqual(hookshot.told_port({"LICHII_COOP_SERVER": "10.0.0.5:27"}), 27)
        self.assertEqual(hookshot.told_port(hookshot.host_in_game_env(28, "a:b")), 28)
        self.assertIsNone(hookshot.told_port({}))
        self.assertIsNone(hookshot.told_port({"LICHII_COOP_SERVER": "10.0.0.5:27", "LICHII_COOP_TEST_RELAY": "x"}))

    def test_which_starts_are_checked(self):
        def on(tags="AB", script="menu host\n", **kw):
            a = types.SimpleNamespace(**dict(dict(keep_open=True, host_in_game=False, server=None), **kw))
            return hookshot.links_checked(a, list(tags), {"A": hookshot.parse(script)})
        self.assertTrue(on(server="s"))
        self.assertTrue(on(host_in_game=True))
        self.assertFalse(on("A", server="s"))                       # one game alone, or a relaunch
        self.assertFalse(on())                                      # their own coop.ini
        self.assertFalse(on(host_in_game=True, b_joins_in_game=True))
        self.assertFalse(on(host_in_game=True, script="wait 1\n"))
        self.assertFalse(on(server="s", keep_open=False))
        self.assertFalse(on(server="s", allow_unlinked=True))


class LiveServerStart(unittest.TestCase):
    def session(self, tmp):
        d = os.path.join(tmp, "s")
        os.makedirs(d)
        with open(os.path.join(d, "session.json"), "w") as f:
            json.dump({"started": time.time(), "dir": d, "lane": None, "port": 27520, "booted": True, "max_s": 0,
                       "idle_s": 0, "games": {}, "runner": {"server": "coop_server.exe", "port": 27520,
                                                            "password": "pw", "pipe": "p"}}, f)
        with open(os.path.join(d, "pids.json"), "w") as f:
            json.dump({"games": {}, "server": None}, f)
        return d

    def test_held_port_refused_no_start(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = self.session(tmp)
            a = types.SimpleNamespace(session=d, action="start", server_arg=None)
            out = live.server_cmd(a, alive=lambda p: False, popen=lambda *x, **k: self.fail("started"),
                                  sleep=lambda s: None, holder=lambda p, h: "pid 35824 (coop_server.exe: x)")
            self.assertIn("SETUP-FAIL server: port 27520 is already held by pid 35824", out["error"])

    def test_exited_server_is_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = self.session(tmp)
            a = types.SimpleNamespace(session=d, action="start", server_arg=None)
            calls = []

            def holder(p, h):
                calls.append(p)
                return ""   # (free before the start; after it, the dead server's line alone)

            dead = Dead()
            dead.pid = 4242
            out = live.server_cmd(a, alive=lambda p: False, popen=lambda *x, **k: dead, sleep=lambda s: None,
                                  holder=holder)
            self.assertIn("SETUP-FAIL server: coop_server exited at start (exit 1)", out["error"])
            with open(os.path.join(d, "pids.json")) as f:
                self.assertIsNone(json.load(f)["server"])


class FakeJob:
    def __init__(self, refuse=(), calls=None):
        self.calls, self.refuse, self.skipped = ([] if calls is None else calls), set(refuse), {}
        self.pids = []

    def add(self, pid, image, not_after):
        self.calls.append((pid, image, not_after))
        self.pids.append(pid)
        if pid in self.refuse:
            self.skipped[pid] = "image other.exe, not %s" % image
            return False
        return True


def session_dir(d, games, server, runner_server="C:/k/coop_server.exe"):
    with open(os.path.join(d, "session.json"), "w") as f:
        json.dump({"started": 0, "max_s": 0, "booted": False,
                   "games": {x: {"folder": os.path.join(d, "lane1-" + x)} for x in games},
                   "runner": {"server": runner_server}}, f)
    with open(os.path.join(d, "pids.json"), "w") as f:
        json.dump({"games": games, "server": server}, f)


class FakeExitWatch:
    """hs.ExitWatch stand-in: ended() is None until .code is set."""
    made = []

    def __init__(self, pid):
        self.pid, self.code, self.closed = pid, None, False
        FakeExitWatch.made.append(self)

    def ended(self):
        return None if self.closed else self.code

    def close(self):
        self.closed = True


def fake_jobs(refuse=()):
    """live.Jobs of FakeJobs; .calls: every add() of all of them, in order."""
    calls = []
    jobs = live.Jobs(new_job=lambda: FakeJob(refuse, calls))
    jobs.calls = calls
    return jobs


class Adopt(unittest.TestCase):
    def test_games_and_server_with_their_images(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 11, "B": 12}, 13)
            job = fake_jobs()
            self.assertEqual(live.adopt(d, job), {})
            written = os.path.getmtime(os.path.join(d, "pids.json"))
            exe = "longshot.exe" if hs.WINDOWS else "longshot"
            self.assertEqual(sorted(job.calls), [(11, os.path.join(d, "lane1-A", exe), written),
                                                 (12, os.path.join(d, "lane1-B", exe), written),
                                                 (13, "C:/k/coop_server.exe", written)])

    def test_skipped_pid_named(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 11}, 13)
            self.assertEqual(live.adopt(d, fake_jobs(refuse={11})), {11: "image other.exe, not %s"
                                                                   % os.path.join(d, "lane1-A", "longshot.exe"
                                                                                  if hs.WINDOWS else "longshot")})

    def test_pid_keeps_its_first_named_time(self):
        # (server 13 died; a game relaunch rewrote pids.json later with 13 still in it: a new process with pid 13 made
        # after the FIRST write must still fail the time check)
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 11}, 13)
            path = os.path.join(d, "pids.json")
            os.utime(path, (1000.0, 1000.0))
            job = fake_jobs()
            live.adopt(d, job)
            with open(path, "w") as f:
                json.dump({"games": {"A": 31}, "server": 13}, f)
            os.utime(path, (2000.0, 2000.0))
            live.adopt(d, job)
            self.assertEqual([c[2] for c in job.calls if c[0] == 13], [1000.0, 1000.0])
            self.assertEqual([c[2] for c in job.calls if c[0] == 31], [2000.0])

    def test_game_without_folder_never_added(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 11}, None)
            with open(os.path.join(d, "pids.json"), "w") as f:
                json.dump({"games": {"A": 11, "B": 99}, "server": None}, f)
            job = fake_jobs()
            live.adopt(d, job)
            self.assertIn((99, None, os.path.getmtime(os.path.join(d, "pids.json"))), job.calls)

    def test_watch_adopts_each_look(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 21}, 22)
            job = fake_jobs()
            looks = []

            def sleep(s):
                looks.append(s)
                if len(looks) == 2:
                    open(live.stop_file(d), "w").close()
            self.assertEqual(live.watch(d, sleep=sleep, job=job, exit_watch=FakeExitWatch), "stop asked")
            self.assertEqual(sorted(c[0] for c in job.calls), [21, 21, 21, 22, 22, 22])

    def test_server_never_shares_a_job_with_a_game(self):
        # rca-server-silent-exit-0144: one job took game A first (nesting under A's launcher job), then the server;
        # A's launcher ended and took the server. Whatever the order of pids.json, the server's job holds no game.
        for games, server in (({"A": 11, "B": 12}, 13), ({"B": 12, "A": 11}, 13), ({"A": 11}, 9)):
            with tempfile.TemporaryDirectory() as d:
                session_dir(d, games, server)
                with open(os.path.join(d, "pids.json"), "w") as f:
                    json.dump({"games": games, "server": server, "clients": {"p3": 14}}, f)
                jobs = fake_jobs()
                live.adopt(d, jobs)
                live.adopt(d, jobs)
                self.assertEqual(set(jobs.server.pids) - {14}, {server})
                for p in games.values():
                    self.assertEqual(set(jobs.games[p].pids), {p})
                self.assertEqual(len({id(j) for j in jobs.games.values()} | {id(jobs.server)}), len(games) + 1)

    def test_relaunched_game_gets_a_new_job(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 11}, 13)
            jobs = fake_jobs()
            live.adopt(d, jobs)
            with open(os.path.join(d, "pids.json"), "w") as f:
                json.dump({"games": {"A": 31}, "server": 13}, f)
            live.adopt(d, jobs)
            self.assertIsNot(jobs.games[11], jobs.games[31])
            self.assertEqual(set(jobs.server.pids), {13})

    def test_server_end_not_asked_is_said_once(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 21}, 22)
            FakeExitWatch.made = []
            looks = []

            def sleep(s):
                looks.append(s)
                if len(looks) == 1:
                    FakeExitWatch.made[-1].code = "0x00000001"   # (killed: a job's close ends it with exit code 1)
                if len(looks) == 4:
                    open(live.stop_file(d), "w").close()
            self.assertEqual(live.watch(d, sleep=sleep, job=fake_jobs(), exit_watch=FakeExitWatch), "stop asked")
            with open(os.path.join(d, "steps.txt"), encoding="utf-8") as f:
                lines = f.read().splitlines()
            self.assertEqual(len(lines), 1, lines)
            self.assertIn("server pid 22 ended (exit code 0x00000001) at ", lines[0])
            self.assertIn("not asked by live.py", lines[0])
            self.assertEqual([w.pid for w in FakeExitWatch.made], [22])

    def test_planned_server_stop_is_not_said(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 21}, 22)
            FakeExitWatch.made = []
            looks = []

            def sleep(s):
                looks.append(s)
                if len(looks) == 1:
                    live.plan(d, "server", "stopped")   # (live.py server stop: planned before its kill)
                    FakeExitWatch.made[-1].code = "0x00000001"
                if len(looks) == 3:
                    open(live.stop_file(d), "w").close()
            self.assertEqual(live.watch(d, sleep=sleep, job=fake_jobs(), exit_watch=FakeExitWatch), "stop asked")
            self.assertFalse(os.path.exists(os.path.join(d, "steps.txt")))

    def test_a_restarted_server_is_watched_anew(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 21}, 22)
            FakeExitWatch.made = []
            looks = []

            def sleep(s):
                looks.append(s)
                if len(looks) == 1:
                    with open(os.path.join(d, "pids.json"), "w") as f:
                        json.dump({"games": {"A": 21}, "server": 23}, f)
                if len(looks) == 3:
                    open(live.stop_file(d), "w").close()
            live.watch(d, sleep=sleep, job=fake_jobs(), exit_watch=FakeExitWatch)
            self.assertEqual([w.pid for w in FakeExitWatch.made], [22, 23])
            self.assertTrue(FakeExitWatch.made[0].closed)

    def test_watch_without_job_adopts_nothing(self):
        with tempfile.TemporaryDirectory() as d:
            session_dir(d, {"A": 21}, 22)
            open(live.stop_file(d), "w").close()
            self.assertEqual(live.watch(d, sleep=lambda s: None), "stop asked")


HOLDER = r'''
import subprocess, sys, time
sys.path.insert(0, sys.argv[1])
import hs
child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(120)"])
job = hs.KillOnCloseJob()
print(child.pid, job.add(child.pid, sys.executable, time.time()), flush=True)
time.sleep(120)
'''


LAUNCHER = r'''
import subprocess, sys
sys.path.insert(0, sys.argv[1])
import hs
job = hs.KillOnCloseJob()          # (stands for a game launcher's own kill-on-close job: Longshot.exe's)
a = subprocess.Popen([sys.argv[2], "-I", "-c", "import time; time.sleep(90)"])
print(a.pid, int(bool(job.k.AssignProcessToJobObject(job.h, int(a._handle)))), flush=True)
sys.stdin.readline()               # (the game quits: the launcher ends, its job closes)
'''


@unittest.skipUnless(hs.WINDOWS, "Windows job objects")
class LauncherJob(unittest.TestCase):
    """rca-server-silent-exit-0144 with real job objects: game A in its launcher's job, A adopted FIRST, then the
    server; the launcher ends (live.py quit A). The watchdog's jobs must keep the server alive."""

    def test_server_outlives_a_game_launcher_that_ends(self):
        py = os.path.realpath(getattr(sys, "_base_executable", None) or sys.executable)
        hsdir = os.path.dirname(os.path.abspath(hs.__file__))
        launcher = subprocess.Popen([py, "-I", "-c", LAUNCHER, hsdir, py], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    text=True)
        server = subprocess.Popen([py, "-I", "-c", "import time; time.sleep(90)"])
        game = None
        try:
            game, ok = (int(x) for x in launcher.stdout.readline().split())
            self.assertEqual(ok, 1)
            with tempfile.TemporaryDirectory() as d:
                session_dir(d, {"A": game}, None, runner_server=py)
                with open(os.path.join(d, "pids.json"), "w") as f:   # (A first: the order that broke the one job)
                    json.dump({"games": {"A": game}, "server": None, "images": {"A": py}}, f)
                jobs = live.Jobs()
                self.assertEqual(live.adopt(d, jobs), {})
                with open(os.path.join(d, "pids.json"), "w") as f:
                    json.dump({"games": {"A": game}, "server": server.pid, "images": {"A": py}}, f)
                self.assertEqual(live.adopt(d, jobs), {})
                launcher.stdin.write("\n")
                launcher.stdin.flush()
                launcher.wait(10)
                time.sleep(1.5)
                self.assertFalse(hs.pid_alive(game), "the launcher's job did not take its game (no nesting to test)")
                self.assertIsNone(server.poll(), "the server died with game A's launcher job")
                w = hs.ExitWatch(server.pid)
                self.assertIsNone(w.ended())
                server.kill()
                server.wait(10)
                self.assertEqual(w.ended(), "0x00000001")   # (TerminateProcess(1): Popen.kill)
                w.close()
        finally:
            for p in (server, launcher):
                if p.poll() is None:
                    p.kill()
                    p.wait(10)
            launcher.stdin.close()
            launcher.stdout.close()
            if game and hs.pid_alive(game):
                subprocess.run(["taskkill", "/F", "/PID", str(game)], capture_output=True)


@unittest.skipUnless(hs.WINDOWS, "Windows job objects")
class KillOnClose(unittest.TestCase):
    def test_child_dies_with_its_hard_killed_holder(self):
        hsdir = os.path.dirname(os.path.abspath(hs.__file__))
        holder = subprocess.Popen([sys.executable, "-I", "-c", HOLDER, hsdir], stdout=subprocess.PIPE, text=True)
        try:
            pid, ok = holder.stdout.readline().split()
            pid = int(pid)
            self.assertEqual(ok, "True")
            self.assertTrue(hs.pid_alive(pid))
            holder.kill()                     # (TerminateProcess: no finally, no close() runs in the holder)
            holder.wait(10)
            end = time.monotonic() + 10
            while hs.pid_alive(pid) and time.monotonic() < end:
                time.sleep(0.2)
            self.assertFalse(hs.pid_alive(pid), "the job's child outlived its hard-killed holder")
        finally:
            if holder.poll() is None:
                holder.kill()

    def test_add_gone_pid_is_false(self):
        job = hs.KillOnCloseJob()
        p = subprocess.Popen([sys.executable, "-c", "pass"])
        p.wait()
        self.assertFalse(job.add(p.pid, sys.executable, time.time()))

    def child(self):
        p = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
        self.addCleanup(lambda: (p.kill(), p.wait()))
        return p

    def test_wrong_image_not_added(self):
        # (a reused pid: some other program now has the number pids.json kept)
        job = hs.KillOnCloseJob()
        p = self.child()
        other = os.path.join(tempfile.gettempdir(), "lane1-A", "longshot.exe")
        self.assertFalse(job.add(p.pid, other, time.time() + 5))
        self.assertIn("not %s" % other, job.skipped[p.pid])
        self.assertNotIn(p.pid, job.added)

    def test_made_after_pids_write_not_added(self):
        # (the same exe, but started after pids.json named this pid: not the process it named)
        job = hs.KillOnCloseJob()
        before = time.time() - 30
        p = self.child()
        self.assertFalse(job.add(p.pid, sys.executable, before))
        self.assertIn("after its pids.json write", job.skipped[p.pid])

    def test_matching_process_added(self):
        job = hs.KillOnCloseJob()
        p = self.child()
        time.sleep(0.2)
        self.assertTrue(job.add(p.pid, sys.executable, time.time()), job.skipped)


if __name__ == "__main__":
    unittest.main()
