"""The kit's needs against the module's list (kit_needs.py). No game."""
import contextlib
import io
import os
import re
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import kit_needs  # noqa: E402
import mcp_playtest  # noqa: E402

ROOT = os.path.join(HERE, "..", "..", "..")


def source(*path):
    with open(os.path.join(ROOT, *path), encoding="utf-8") as f:
        return f.read()


def module_list():
    text = source("hookshot", "src", "coop_playtest_core.h")
    body = re.search(r"kHas =(.*?);", text, re.S).group(1)
    return kit_needs.words("".join(re.findall(r'"([^"]*)"', body)))


class Module:
    """A game's client whose hello has this list (None: a module older than it)."""
    def __init__(self, has):
        self.has, self.asked = has, 0

    def hello(self):
        self.asked += 1
        return {} if self.has is None else {"has": " ".join([kit_needs.MARK, *self.has])}


class Halves(unittest.TestCase):
    def test_this_source_matches_itself(self):
        self.assertEqual(kit_needs.missing(module_list()), [])

    def test_every_command_the_client_sends_is_in_the_modules_list(self):
        sent = set(re.findall(r'self\.request\(\s*"([a-z_]+)"', source("tools", "autotest", "playtest_client.py")))
        self.assertIn("hello", sent)
        self.assertEqual(sorted(c for c in sent if "cmd:" + c not in module_list()), [])

    def test_the_menu_words_are_in_the_modules_list(self):
        m = re.search(r"kMenuWords\{(.*?)\}", source("lichii", "hook", "coop_testinput.h"), re.S)
        for w in re.findall(r'"(\w+)"', m.group(1)):
            self.assertIn("menu:" + w, module_list())

    def test_an_older_module_names_the_tools(self):
        ok, lines = kit_needs.report("A", None)
        self.assertFalse(ok)
        self.assertEqual(len(lines), 1 + len(kit_needs.NEEDS))
        self.assertTrue(any("menu window" in ln and "DO NOT USE" in ln for ln in lines))
        has = module_list() - {"act:bossvar"}
        self.assertEqual(kit_needs.missing(has), ["act:bossvar"])

    def test_the_module_file_is_read_without_a_game(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "m.dll")
            with open(p, "wb") as f:
                f.write(b"\0MZ\x90" + (kit_needs.MARK + " " + " ".join(sorted(module_list()))).encode() + b"\0rest a b")
            self.assertEqual(kit_needs.of_dll(p), module_list())
            with open(p, "wb") as f:
                f.write(b"\0MZ\x90 nothing here")
            self.assertIsNone(kit_needs.of_dll(p))
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(kit_needs.main(["--dll", p]), 1)
                self.assertEqual(kit_needs.main(["--dll", p + "x"]), 2)
            self.assertIn("NO MATCH", out.getvalue())

    def test_the_rules_of_the_kit(self):
        with tempfile.TemporaryDirectory() as d:
            rules = os.path.join(d, "RULES-MCP.md")
            with open(rules, "wb") as f:
                f.write(b"a\r\nb\r\n")
            self.assertFalse(kit_needs.rules_line(rules, d)[0])   # no mark: not known, never a pass
            with open(os.path.join(d, "RULES.sha256"), "w", encoding="utf-8") as f:
                f.write(kit_needs.rules_sum(rules) + "\n")
            with open(rules, "wb") as f:
                f.write(b"a\nb\n")
            self.assertTrue(kit_needs.rules_line(rules, d)[0])    # (line ends do not count)
            with open(rules, "ab") as f:
                f.write(b"c\n")
            self.assertFalse(kit_needs.rules_line(rules, d)[0])


class Calls(unittest.TestCase):
    def test_a_tool_the_build_lacks_is_refused_before_anything_is_sent(self):
        for tool, args in (("to_title", {}), ("menu", {"page": "window"})):
            with self.assertRaises(ValueError) as e:
                kit_needs.refuse_older(Module(None), kit_needs.call_needs(tool, args), tool)
            self.assertIn("needs a newer build", str(e.exception))
            kit_needs.refuse_older(Module(module_list()), kit_needs.call_needs(tool, args), tool)
        self.assertEqual(kit_needs.script_needs("wait 5; BossVar X Y 1 # z\nmenu window; menu open main"),
                         ["act:bossvar", "menu:window"])

    def test_other_calls_ask_the_game_nothing(self):
        m = Module(None)
        kit_needs.refuse_older(m, kit_needs.call_needs("menu", {"page": "main"}), "menu")
        self.assertIsNone(kit_needs.note_older(m, "give"))
        self.assertEqual(m.asked, 0)

    def test_a_flag_write_on_an_older_build_says_read_it_back(self):
        self.assertIn("flag_read", kit_needs.note_older(Module(None), "flag"))
        self.assertIsNone(kit_needs.note_older(Module(module_list()), "flag"))

    def test_the_tool_server_asks_first(self):
        g = mcp_playtest.Game.__new__(mcp_playtest.Game)
        g.client = Module(None)
        sent = []
        g._run_tool = lambda name, args: sent.append(name) or {"ok": True}
        with self.assertRaisesRegex(ValueError, "needs a newer build"):
            g._call("menu", {"page": "window"})
        self.assertEqual(sent, [])
        self.assertIn("older_build", g._call("flag", {"name": "F", "value": 1}))
        self.assertEqual(g._call("give", {}), {"ok": True})


if __name__ == "__main__":
    unittest.main()
