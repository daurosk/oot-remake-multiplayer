"""The tool check against a fake bridge: a tool passes on what the game shows, not on its own ok."""
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)
import kit_setup  # noqa: E402
import mcp_playtest as m  # noqa: E402
import playtest_client as pc  # noqa: E402
import tool_check as tc  # noqa: E402
from test_playtest_bridge import FakeGame  # noqa: E402


class ToolCheck(unittest.TestCase):
    """The p1/p2 tools run for real against two fake games; the session's tools are answered by a small stand-in."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = tmp.name
        self.games, self.tools, self.over = {}, {}, {}
        for p in ("p1", "p2"):
            g = FakeGame(dump_dir=self.dir, pos=(50.0, 0.0, 50.0))
            c = pc.Client(g.port)
            self.addCleanup(g.close)
            self.addCleanup(c.close)
            self.games[p], self.tools[p] = g, m.Game(p, c, self.dir)
        self.quit = False

    def call(self, player, tool, args):
        if (player, tool) in self.over:
            return self.over[(player, tool)]
        if player == "p2" and self.quit:
            return False, "no answer"
        if player == "both":
            if tool in ("act", "both"):
                for p in ("p1",) if tool == "act" else ("p1", "p2"):
                    self.games[p].pos[0] += 2.0
                return True, {"A": "look"}
            if tool == "shots":
                return True, {"A": "a.png", "B": "b.png"}
            if tool == "quit_game":
                self.quit = True
                return True, {"player": "B", "how": "quit asked"}
            return True, {"result": "agree", "report": ""}
        if tool == "check_logs":
            return True, {"verdict": "clean", "flagged": 0, "read": 9}
        if tool == "setup":   # (its own tests are test_kit_setup.py; here only what the check reads)
            self.games[player].scene = args.get("warp", {}).get("scene", self.games[player].scene)
            return True, {"steps": []}
        try:
            return True, self.tools[player].call(tool, args)
        except Exception as e:
            return False, str(e)

    def run_check(self, lit=0.9, **kw):
        c = tc.Check(self.dir, self.call, sleep=lambda s: None, shows=lambda p: lit, out=lambda s: None, **kw)
        real = c.state
        c.state = lambda p, **k: dict(real(p, **k), **({"life": 8} if self.games[p].scene == tc.SCENE else {}))
        c.run()
        return c

    def test_what_the_game_shows_is_a_pass_and_no_enemy_is_not_run(self):
        c = self.run_check()
        got = {t: r[0] for t, r in c.rows.items()}
        for t in ("get_state", "look", "setup", "warp", "place", "walk_to", "act", "both", "step", "shots",
                  "checkpoint", "desync_check", "check_logs", "quit_game"):
            self.assertEqual(got[t], tc.PASS, (t, c.rows[t]))
        self.assertEqual((got["shoot"], got["hit"]), (tc.NOT_RUN, tc.NOT_RUN))
        self.assertNotEqual(c.verdict(), 0)

    def test_shoot_passes_on_a_seed_gone_and_never_on_the_answer_alone(self):
        for result, now, passes in (("miss", 29, True), ("hit", 30, False), ("not aimed", 29, False),
                                    ("not shown", 29, False), ("target gone", 29, False)):
            c = tc.Check(self.dir, self.call, sleep=lambda s: None, shows=lambda p: 0.9, out=lambda s: None)
            seeds = iter((30, now))
            c.enemy = lambda: {"id": 1, "name": "Enemy_X", "life": 2}
            c.seeds = lambda: next(seeds)
            c.do = lambda *a: {"result": result, "why": "w"}
            if passes:
                self.assertIn("hit not judged", c.shoot())
            else:
                self.assertRaises(tc.Failed, c.shoot)

    def test_an_ok_with_nothing_seen_in_the_game_fails(self):
        self.over = {("both", "both"): (True, {"A": "ok"}), ("p1", "place"): (True, {"ok": True})}
        c = self.run_check(lit=0.0)
        for t in ("both", "place", "shots", "warp"):
            self.assertNotEqual(c.rows[t][0], tc.PASS, (t, c.rows[t]))
        self.assertEqual(c.rows["shots"][0], tc.FAIL)
        self.assertEqual(c.rows["warp"][0], tc.FAIL)
        self.assertEqual(c.verdict(), 1)

    def test_a_hit_is_judged_by_the_life(self):
        actor = {"id": 7, "name": "Enemy_X", "kind": "enemy", "pos": [1.0, 0.0, 1.0], "life": 4, "alive": True,
                 "dist": 1.0}
        for takes, want in ((True, tc.PASS), (False, tc.FAIL)):
            g = self.games["p1"]
            g.world, g.hits_take = {"actors": [dict(actor)], "total": 1}, takes
            c = tc.Check(self.dir, self.call, sleep=lambda s: None, out=lambda s: None)
            c.ready = True
            c.row("hit", c.hit)
            self.assertEqual(c.rows["hit"][0], want, c.rows["hit"])

    def test_slow_waiting_fails_and_time_up_is_not_run(self):
        now = [0.0]

        def clock():
            now[0] += 60.0
            return now[0]
        c = tc.Check(self.dir, self.call, clock=clock, sleep=lambda s: None, out=lambda s: None)
        c.ready = True
        c.row("step", c.step)
        self.assertEqual(c.rows["step"][0], tc.FAIL)
        self.assertIn("fps", c.rows["step"][1])
        c.end = 0
        c.row("look", c.look)
        self.assertEqual(c.rows["look"][0], tc.NOT_RUN)

    def test_every_tool_of_the_kit_is_in_the_table(self):
        tools = tc.all_tools()
        self.assertEqual([t for t in tc.Check.SHORT if t not in tools], [])
        text = tc.table({"look": (tc.PASS, "", 1.0, None)}, tools)
        for t in tools:
            self.assertIn("| %s | " % t, text)
        self.assertIn("| fight | NOT RUN |", text)

    def test_a_black_picture_and_a_lit_one(self):
        for colour, black in ((b"\0\0\0", True), (b"\x50\x60\x70", False)):
            path = os.path.join(self.dir, "p.png")
            tc.proof.write_png(path, 64, 64, [colour * 64] * 64)
            self.assertEqual(tc.picture_shows(path) < 0.1, black)

    def test_wrong_arguments_seen_in_runs_are_told_the_right_form(self):
        for tool, args, says in (("press", {"button": "A"}, '"buttons"'), ("get_actor", {"name": "X"}, "`id`"),
                                 ("fight", {"name": "X", "budget_s": 5}, "max_frames")):
            ok, text = self.call("p1", tool, args)
            self.assertFalse(ok)
            self.assertIn(says, text)

    def test_a_long_step_waits_longer_and_a_higher_max_life_is_kept(self):
        c, waits = self.tools["p1"].client, []
        real = c.request
        c.request = lambda cmd, **kw: waits.append(kw.get("reply_timeout")) or real(cmd, **kw)
        c.step(3000)
        self.assertGreaterEqual(waits[0], 150)

        def refuse(name, value=1):
            raise pc.BridgeError({"error": "did_not_stick", "message": "the game put it back"})
        c.flag = refuse
        done = kit_setup.apply(c, {"max_hearts": 3})          # (the fake game's Link has 12)
        self.assertIn("MaxLife stays 12", done[0]["reply"]["warning"])
        with self.assertRaises(RuntimeError):
            kit_setup.apply(c, {"max_hearts": 5})


if __name__ == "__main__":
    unittest.main()
