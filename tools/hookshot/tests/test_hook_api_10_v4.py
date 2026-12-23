"""Tests for hookshot/patches-v4 0072 (build-hook-api-prs-0144, design-longshot-hook-api r15 PR 10): players.primary /
player.role in the engine.

Checked on the patch's text (the Rust is tested by Longshot's own cargo tests the patch adds, which CI does not run:
`cargo test -p host-sys players`, `-p game-core player::`, `-p api native_players` on the patched tree): every one-Link place
of co-op's C (other_player's callers and the HUD's three sites) asks the role first, and the core's own Link is the
primary's only.

    python tools/hookshot/tests/test_hook_api_10_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0072-coop-v4-hook-api-10.patch")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


class HookApi10(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()

    def test_base_is_named(self):
        self.assertIn("Base: Longshot v4.3.0 (19d540587) + patches-v4 0001-0071", self.text)

    def test_other_player_asks_the_role_first(self):
        c = added(file_part(self.text, "host/coop_bridge.c"))
        self.assertIn("int hos_player_role(uint64_t actor);", c)
        self.assertIn("    if (hos_player_role(a) != 0) return 1;", c)
        self.assertEqual(c.count("if (!copy) copy = role_player(c, &a);"), 3, "copySkip, guide.choice, guide.remove")

    def test_the_cores_link_is_the_primarys(self):
        player = added(file_part(self.text, "game/crates/game-core/src/player.rs"))
        self.assertIn("if host_sys::players::role(actor) != host_sys::players::Role::Primary {\n        return;\n    }",
                      player)
        self.assertIn("pub fn primary() -> Option<u64>", player)
        debug = added(file_part(self.text, "game/crates/game-core/src/debug.rs"))
        self.assertIn("if host_sys::players::role(actor) != host_sys::players::Role::Primary {", debug)

    def test_roles_and_the_api(self):
        roles = added(file_part(self.text, "game/crates/host-sys/src/players.rs"))
        self.assertIn('pub extern "C" fn hos_player_role(actor: u64) -> c_int', roles)
        self.assertRegex(roles, re.compile(r"Role::Primary => 0,\s+Role::LocalExtra => 1,\s+Role::Remote => 2,"))
        api = added(file_part(self.text, "game/crates/api/src/services/native_players.rs"))
        self.assertIn("self.require(Permission::StateWrite)?;", api)
        self.assertEqual(api.count("self.require(Permission::StateRead)?;"), 2)
        self.assertIn("players::set_role(actor, Role::Primary);", api, "the journal's undo")


if __name__ == "__main__":
    unittest.main()
