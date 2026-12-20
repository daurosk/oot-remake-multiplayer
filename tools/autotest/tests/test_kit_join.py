"""kit_join.py and live.py join (tooling-live-kit-reach-0145): Multiplayer > Join a game typed as a player does, on a
fake menu that keeps the rows of hookshot/src/coop_pause_menu.cpp (the Join page, Type an address's JoinFormLines).
No game."""
import argparse
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import kit_join  # noqa: E402
import live  # noqa: E402

JOIN_ROWS = ["Friends", "Games near you", "Public games", "Type an address"]


class FakeMenu:
    """The bridge as kit_join reads it: state.menu.coop (page, rows, focused, typing), act menu open, input
    (UP/DOWN/A), key text / Enter. Address page rows grow once a room or address is in (JoinFormLines)."""
    def __init__(self, take=True, join_fixed=False):
        self.page, self.focused, self.typing = None, 0, None
        self.fields = {}
        self.calls = []
        self.take, self.join_fixed = take, join_fixed
        self.joined = None

    def rows(self):
        if self.page == "join":
            return [{"name": n, "kind": "action"} for n in JOIN_ROWS]
        if self.page == "address":
            rows = [{"name": kit_join.ROW_ADDRESS, "kind": "action"}]
            if self.fields.get(kit_join.ROW_ADDRESS):
                rows += [{"name": n, "kind": "action"} for n in (kit_join.ROW_PORT, kit_join.ROW_PASSWORD)]
                rows.append({"name": kit_join.ROW_JOIN, "kind": "action", **({"fixed": True} if self.join_fixed else {})})
            return rows
        return []

    def state(self):
        rows = self.rows()
        coop = {"open": self.page is not None, "page": self.page, "rows": rows,
                "focused": self.focused if rows else None,
                "focused_name": rows[self.focused]["name"] if rows else None, "typing": self.typing is not None}
        return {"ok": True, "state": {"menu": {"coop": coop}}}

    def resume(self):
        self.calls.append("resume")
        return {"ok": True}

    def act(self, line):
        self.calls.append("act " + line)
        if line == "menu open join":
            self.page, self.focused = "join", 0
        return {"ok": True}

    def input(self, buttons=(), frames=1, **kw):
        b = buttons[0]
        self.calls.append("press " + b)
        rows = self.rows()
        if b == "DOWN":
            self.focused = min(self.focused + 1, len(rows) - 1)
        elif b == "UP":
            self.focused = max(self.focused - 1, 0)
        elif b == "A":
            name = rows[self.focused]["name"]
            if name == "Type an address":
                self.page, self.focused = "address", 0
            elif name == kit_join.ROW_JOIN:
                self.joined = dict(self.fields)
            else:
                self.typing = name
        return {"ok": True}

    def request(self, cmd, **kw):
        self.calls.append("%s %s" % (cmd, sorted(kw)))
        if cmd == "key" and "text" in kw:
            if self.typing is None or not self.take:
                return {"ok": True, "text": kw["text"], "taken": 0}
            self.fields[self.typing] = self.fields.get(self.typing, "") + kw["text"]
            return {"ok": True, "text": kw["text"], "taken": len(kw["text"])}
        if cmd == "key" and kw.get("key") == "Enter":
            self.typing = None
            return {"ok": True, "taken": True}
        raise AssertionError(cmd)


def drive(menu, *args, **kw):
    return kit_join.drive(menu, *args, sleep=lambda s: None, **kw)


class Drive(unittest.TestCase):
    def test_address_with_signs_port_and_password(self):
        m = FakeMenu()
        out = drive(m, "127.0.0.1:27510", password="s3cr-t.pw", port=27511)
        self.assertTrue(out["ok"])
        self.assertEqual(m.joined, {kit_join.ROW_ADDRESS: "127.0.0.1:27510", kit_join.ROW_PORT: "27511",
                                    kit_join.ROW_PASSWORD: "s3cr-t.pw"})
        self.assertEqual(m.calls[0], "act menu open join")
        self.assertFalse(any("s3cr-t.pw" in s for s in out["steps"]))   # (never the password)
        self.assertIn("Password: typed 9 characters, Enter", out["steps"])

    def test_invite_code_alone(self):
        m = FakeMenu()
        drive(m, "ABCD-EFGH-2345")
        self.assertEqual(m.joined, {kit_join.ROW_ADDRESS: "ABCD-EFGH-2345"})

    def test_reaches_the_row_with_presses_only(self):
        m = FakeMenu()
        drive(m, "my-room")
        presses = [c for c in m.calls if c.startswith("press")]
        self.assertEqual(presses[:4], ["press DOWN", "press DOWN", "press DOWN", "press A"])   # 'Type an address' is 4th

    def test_a_field_that_takes_nothing_is_an_error(self):
        with self.assertRaisesRegex(kit_join.JoinError, "took 0 of the 9"):
            drive(FakeMenu(take=False), "127.0.0.1")

    def test_a_fixed_join_row_is_an_error(self):
        with self.assertRaisesRegex(kit_join.JoinError, "cannot be used now"):
            drive(FakeMenu(join_fixed=True), "127.0.0.1")

    def test_a_page_that_never_comes_names_what_shows(self):
        m = FakeMenu()
        m.act = lambda line: {"ok": True}   # (menu open refused: no page)
        with self.assertRaisesRegex(kit_join.JoinError, "Join page.*did not come"):
            drive(m, "127.0.0.1")

    def test_bad_text_is_refused_before_anything_is_sent(self):
        for bad in ("", "has space", "x" * 65, "caf\u00e9"):
            m = FakeMenu()
            with self.assertRaises(kit_join.JoinError):
                drive(m, bad)
            self.assertEqual(m.calls, [])
        with self.assertRaisesRegex(kit_join.JoinError, "digits"):
            drive(FakeMenu(), "127.0.0.1", port="27a")


class LiveJoin(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = self.tmp.name
        with open(os.path.join(self.d, "session.json"), "w", encoding="utf-8") as f:
            json.dump({"games": {"A": {"log": "a.txt", "playtest_port": 5001},
                                 "B": {"log": "b.txt", "playtest_port": 5002}},
                       "runner": {"port": 27520, "password": "pw-of-session"}}, f)

    def tearDown(self):
        self.tmp.cleanup()

    def args(self, **kw):
        base = dict(session=self.d, player="B", target="127.0.0.1:27510", password="pw", join_port=None)
        base.update(kw)
        return argparse.Namespace(**base)

    def test_join_drives_the_page_of_the_game_named(self):
        m = FakeMenu()
        out = live.join(self.args(), client=m, sleep=lambda s: None)
        self.assertTrue(out["ok"], out)
        self.assertEqual(out["player"], "B")
        self.assertNotIn("pw", json.dumps(out["steps"]))

    def test_no_target_joins_the_sessions_own_host_with_its_password(self):
        m = FakeMenu()
        out = live.join(self.args(target=None, password=None), client=m, sleep=lambda s: None)
        self.assertTrue(out["ok"], out)
        self.assertEqual(m.joined, {kit_join.ROW_ADDRESS: "127.0.0.1:27520", kit_join.ROW_PASSWORD: "pw-of-session"})
        self.assertNotIn("pw-of-session", json.dumps(out))

    def test_runner_argv_passes_b_joins_in_game(self):
        sys.path.insert(0, HERE)
        from test_playtest import start_args
        argv = live.runner_argv(start_args(server=None, host_in_game=True, b_joins_in_game=True),
                                {"A": "ga", "B": "gb"}, 27520, "p", "dir")
        self.assertIn("--b-joins-in-game", argv)
        self.assertNotIn("--b-joins-in-game", live.runner_argv(start_args(server=None, host_in_game=True),
                                                               {"A": "ga", "B": "gb"}, 27520, "p", "dir"))

    def test_join_error_is_the_json_error(self):
        out = live.join(self.args(), client=FakeMenu(take=False), sleep=lambda s: None)
        self.assertIn("join: ", out["error"])

    def test_join_of_a_game_not_in_the_session(self):
        out = live.join(self.args(player="C"), client=FakeMenu(), sleep=lambda s: None)
        self.assertIn("not in this session", out["error"])

    def test_actors_lists_by_name_and_resumes(self):
        class C:
            resumed = 0

            def state(self):
                return {"state": {"pos": [1, 2, 3], "life": 12, "scene": "InsideTheDekuTree", "world": {"actors": [
                    {"id": 1, "name": "Obj_TBox_A_02", "pos": [6.51, 108.4, 7.25], "dist": 1.5, "x": 0},
                    {"id": 2, "name": "Enemy_Deku", "pos": [0, 0, 0], "dist": 9}]}}}

            def resume(self):
                C.resumed += 1
        out = live.actors(argparse.Namespace(session=self.d, player="A", names=["TBox"]), client=C())
        self.assertEqual(out["actors"], [{"id": 1, "name": "Obj_TBox_A_02", "pos": [6.51, 108.4, 7.25], "dist": 1.5}])
        self.assertEqual((out["pos"], out["life"]), ([1, 2, 3], 12))
        self.assertEqual(C.resumed, 1)
        self.assertEqual(len(live.actors(argparse.Namespace(session=self.d, player="A", names=[]), client=C())["actors"]), 2)

    def test_cli_parses_join(self):
        p = None
        try:
            live.main(["join", "--session", self.d, "Z", "x"])
        except SystemExit as e:
            p = e.code
        self.assertEqual(p, 2)   # (argparse: Z is no player)


if __name__ == "__main__":
    unittest.main()
