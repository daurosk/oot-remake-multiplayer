"""Selftests of the session upkeep (mcp-tools-plan item 7): a third player, a raw bridge client that keeps the idle
watchdog off, a relaunch that keeps the boot's switches, and the ini a tool changed put back at the session's end.
No game, no server: fakes for the processes."""
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
AUTOTEST = os.path.dirname(HERE)
sys.path.insert(0, AUTOTEST)
import live  # noqa: E402
import playtest_client  # noqa: E402
import session_activity as sa  # noqa: E402


class Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


def session(runner=None, games=None, lane=None, **extra):
    d = tempfile.mkdtemp()
    s = {"started": 0, "dir": d, "lane": lane, "booted": True, "max_s": 0, "idle_s": 600, "games": games or {},
         "planned": {}, "runner": runner or {"server": os.path.join(d, "server", "coop_server.exe"), "port": 27593,
                                              "password": "pw"}}
    s.update(extra)
    live.save(d, s)
    return d, s


class RawBridgeClient(unittest.TestCase):
    def setUp(self):
        self.reg = tempfile.mkdtemp()
        self.d, _ = session()
        self.t = [100.0]
        self.clock = lambda: self.t[0]

    def old_active(self):
        p = os.path.join(self.d, "active")
        with open(p, "w"):
            pass
        os.utime(p, (1000, 1000))
        return p

    def test_a_request_on_a_registered_bridge_touches_the_sessions_idle_clock(self):
        p = self.old_active()
        sa.register([sa.port_key(5001)], self.d, self.reg)
        self.assertTrue(sa.touch(sa.port_key(5001), self.reg, self.clock))
        self.assertGreater(os.path.getmtime(p), 1000)

    def test_throttled_and_a_stranger_bridge_does_nothing(self):
        sa.register([sa.port_key(5001)], self.d, self.reg)
        self.assertTrue(sa.touch(sa.port_key(5001), self.reg, self.clock))
        self.assertFalse(sa.touch(sa.port_key(5001), self.reg, self.clock))      # (inside THROTTLE_S)
        self.t[0] += sa.THROTTLE_S + 1
        self.assertTrue(sa.touch(sa.port_key(5001), self.reg, self.clock))
        self.assertFalse(sa.touch(sa.port_key(5002), self.reg, self.clock))      # (no session owns it: no error)

    def test_unregister_only_while_the_session_still_owns_the_bridge(self):
        other, _ = session()
        sa.register([sa.port_key(5001)], self.d, self.reg)
        sa.register([sa.port_key(5001)], other, self.reg)    # (a later session took the port)
        sa.unregister([sa.port_key(5001)], self.d, self.reg)
        self.assertEqual(sa.owner(sa.port_key(5001), self.reg), os.path.abspath(other))
        sa.unregister([sa.port_key(5001)], other, self.reg)
        self.assertIsNone(sa.owner(sa.port_key(5001), self.reg))

    def test_the_play_test_client_touches_on_every_request(self):
        seen = []
        orig = sa.touch
        sa.touch = lambda key, *a, **k: seen.append(key) or True
        try:
            c = playtest_client.Client(5001)
            c.sock = object()          # (connected: no hold, no socket)
            c._send = lambda cmd, wait, args: {"ok": True, "frame": 3}
            c.request("state")
        finally:
            sa.touch = orig
        self.assertEqual(seen, ["port-5001"])

    def test_start_registers_the_games_pipes_and_ports(self):
        s = {"games": {"A": {"pipe": "coop-live-A", "playtest_port": 5001}, "B": {"pipe": "coop-live-B"}}}
        self.assertEqual(live.bridge_keys(s), ["pipe-coop-live-A", "port-5001", "pipe-coop-live-B"])


class KeptSwitches(unittest.TestCase):
    def test_boot_header_switches_and_server_args_reach_a_relaunch_and_a_server_start(self):
        boot = os.path.join(tempfile.mkdtemp(), "boot.A.txt")
        with open(boot, "w") as f:
            f.write("#! switches LICHII_COOP_CHEATS=1,K2=v\n#! server --difficulty hard\nwait 60\n")
        a = Args(boot_a=boot, boot_b=None, load=None, no_load=False, server="S.exe")
        switches, sargs = live.kept_switches(a)
        self.assertEqual((switches, sargs), (["LICHII_COOP_CHEATS=1", "K2=v"], ["--difficulty", "hard"]))
        r = {"port": 1, "pipe": "p", "boot_timeout": 9, "env": switches + ["X=1"], "game_a": "A"}
        argv = live.relaunch_argv(r, "D", "B")
        envs = [argv[i + 1] for i, v in enumerate(argv) if v == "--env"]
        self.assertEqual(envs, ["LICHII_COOP_CHEATS=1", "K2=v", "X=1"])      # (the session's --env after: it wins)
        self.assertEqual(live.kept_switches(Args(boot_a=boot, boot_b=None, load=None, no_load=False, server=None))[1], [])

    def test_the_default_boot_has_none(self):
        a = Args(boot_a=None, boot_b=None, load=None, no_load=False, server="S.exe")
        self.assertEqual(live.kept_switches(a)[1], [])


COOP_TEST = "coop_test.exe" if live.lanes.hs.WINDOWS else "coop_test"   # (the name live.client_exe looks for)


class ThirdPlayer(unittest.TestCase):
    class Proc:
        def __init__(self, pid):
            self.pid = pid

        def poll(self):
            return None

    def setUp(self):
        self.d, _ = session()
        exe = os.path.join(self.d, "tools", "coop_test", COOP_TEST)
        os.makedirs(os.path.dirname(exe))
        with open(exe, "w"):
            pass
        live.write_pids(self.d, server=900)
        self.up = {900}
        self.started, self.killed = [], []

    def popen(self, argv, **kw):
        self.started.append(argv)
        self.up.add(70 + len(self.started))
        return self.Proc(70 + len(self.started))

    def cmd(self, action, name="p3"):
        return live.client_cmd(Args(session=self.d, action=action, name=name, seconds=0, exe=None),
                               alive=lambda p: p in self.up, killer=lambda p: (self.killed.append(p), self.up.discard(p)),
                               popen=self.popen, sleep=lambda s: None)

    def test_leave_and_join_again(self):
        r = self.cmd("start")
        self.assertEqual((r["client"], r["pid"]), ("p3", 71))
        argv = self.started[0]
        self.assertEqual(argv[1:3], ["--connect", "127.0.0.1:27593"])
        self.assertEqual(argv[argv.index("--name") + 1], "p3")
        self.assertEqual(live.client_pids(self.d), {"p3": 71})
        self.assertIn("error", self.cmd("start"))                           # (already in)
        self.assertEqual(self.cmd("stop")["how"], "stopped")
        self.assertEqual((self.killed, live.client_pids(self.d)), ([71], {}))
        self.assertEqual(self.cmd("start")["pid"], 72)                      # (joins again)
        self.assertEqual(self.cmd("stop", "p9")["how"], "was not running")

    def test_refused_without_a_server_or_a_bad_name(self):
        self.up.discard(900)
        self.assertIn("server is not running", self.cmd("start")["error"])
        self.assertIn("1 to 12", self.cmd("start", "bad name")["error"])

    def test_the_session_end_kills_the_client_and_the_watchdog_may_adopt_it(self):
        self.cmd("start")
        out = {}
        live._close_games(self.d, live.load(self.d), out, lambda p: p in self.up, lambda s, x: None,
                          lambda p: (self.killed.append(p), self.up.discard(p)), 0, lambda: 0, lambda s: None)
        self.assertEqual((out["client p3"], 71 in self.killed), ("killed", True))
        self.assertEqual(json.load(open(os.path.join(self.d, "pids.json")))["client_images"]["p3"],
                         os.path.join(self.d, "tools", "coop_test", COOP_TEST))


class CleanupAtClose(unittest.TestCase):
    def test_a_changed_ini_is_put_back_for_a_lane_session_that_restores(self):
        game = tempfile.mkdtemp()
        with open(os.path.join(game, "coop-difficulty.ini"), "w") as f:      # /difficulty's file
            f.write("difficulty = hard\n")
        d, s = session(lane=1, restore=True, games={"A": {"folder": game, "pipe": "p-A"}})
        out = live.close(d, s, alive=lambda p: False, quit=lambda s, x: None, killer=lambda p: None,
                         release=lambda *a: True, wait=0, clock=lambda: 0, sleep=lambda s: None)
        self.assertFalse(os.path.exists(os.path.join(game, "coop-difficulty.ini")))
        self.assertTrue(os.path.exists(os.path.join(d, "lane-kept-close-A", "coop-difficulty.ini")))
        self.assertIn("coop-difficulty.ini moved aside", out["lane_files"])

    def test_not_for_no_restore_or_a_session_without_a_lane(self):
        for kw in ({"lane": 1, "restore": False}, {"lane": None, "restore": True}):
            game = tempfile.mkdtemp()
            with open(os.path.join(game, "coop-difficulty.ini"), "w") as f:
                f.write("x\n")
            d, s = session(games={"A": {"folder": game, "pipe": "p-A"}}, **kw)
            out = live.close(d, s, alive=lambda p: False, quit=lambda s, x: None, killer=lambda p: None,
                             release=lambda *a: True, wait=0, clock=lambda: 0, sleep=lambda s: None)
            self.assertTrue(os.path.exists(os.path.join(game, "coop-difficulty.ini")))
            self.assertNotIn("lane_files", out)


if __name__ == "__main__":
    unittest.main()
