"""docs/playtest-agents.md names every play-test tool, and every tool it names exists.

A tester picks a tool from that page's "Which tool for which step" tables, so a tool without a row is one nobody uses.
Run: python tools/autotest/tests/test_playtest_tool_page.py
"""
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

import mcp_playtest  # noqa: E402

PAGE = os.path.join(HERE, "..", "..", "..", "docs", "playtest-agents.md")


def tools_in_table(heading):
    """The backticked words of the Tool column of the table under the `### heading...` line."""
    with open(PAGE, encoding="utf-8") as f:
        text = f.read()
    start = text.index("\n### " + heading)
    body = text[start + 1:].split("\n", 1)[1]
    names = set()
    in_table = False
    for line in body.split("\n"):
        if line.startswith("|"):
            in_table = True
            names.update(re.findall(r"`([^`]+)`", line.strip().strip("|").split("|")[-1]))
        elif in_table:
            break
    return names


class ToolPage(unittest.TestCase):
    def check(self, heading, tools):
        real = {t["name"] for t in tools}
        named = tools_in_table(heading)
        self.assertEqual(sorted(real - named), [], "tools with no row under '%s' in playtest-agents.md" % heading)
        self.assertEqual(sorted(named - real), [], "rows under '%s' name tools that do not exist" % heading)

    def test_one_game_tools(self):
        self.check("One game", mcp_playtest.PLAYER_TOOLS)

    def test_two_game_tools(self):
        self.check("Both games", mcp_playtest.TOOLS)


if __name__ == "__main__":
    unittest.main()
