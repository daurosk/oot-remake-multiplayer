"""Tests for hookshot/patches-v4 0071 (build-hook-api-prs-0144, design-longshot-hook-api r15 PR 9): player.input, pad
ownership and the key claim for built-in Rust mods.

Checked on the patch's text (the Rust is tested by Longshot's own cargo tests the patch adds, which CI does not run:
`cargo test -p game-sites --features fake named`, `-p host-sys input_claim`, `-p api native_input` on the patched tree):
player.input names the pad read's registers as hookshot's own pad sites read them (lichii/hook/coop_player_input.h), the
key claim goes through the one funnel the host asks, and the claims are the api's.

    python tools/hookshot/tests/test_hook_api_9_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0071-coop-v4-hook-api-9.patch")
PAD_H = os.path.join(REPO, "lichii", "hook", "coop_player_input.h")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


class HookApi9(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()

    def test_base_is_named(self):
        self.assertIn("Base: Longshot v4.2.0 (2843429fd) + patches-v4 0001-0070", self.text)

    def test_player_input_names_the_pad_reads_registers(self):
        named = added(file_part(self.text, "game/crates/game-sites/src/named.rs"))
        self.assertIn('name: "player.input",', named)
        self.assertIn('sources: &[Site("coop.padButtons"), Site("coop.padSticks"), Site("coop.padOffButtons"), '
                      'Site("coop.padOffSticks")],', named)
        with open(PAD_H, encoding="utf-8") as f:
            pad = f.read()
        self.assertIn("w10 pressed, w9 held, w8 released", pad)
        self.assertIn("s0/s1 the move stick, s12/s11 the other", pad)
        for arg, kind, reg, src in (("pressed", "U32", 10, "0b0001"), ("held", "U32", 9, "0b0001"),
                                    ("released", "U32", 8, "0b0001"), ("move_x", "F32", 0, "0b0010"),
                                    ("move_y", "F32", 1, "0b0010"), ("camera_x", "F32", 12, "0b0010"),
                                    ("camera_y", "F32", 11, "0b0010"), ("input_off", "U64", 9, "0b1100")):
            self.assertIn('at("%s", %s, %d, %s),' % (arg, kind, reg, src), named, arg)
        self.assertIn('a("player", Ptr, 19),', named)

    def test_the_key_claim_goes_through_the_hosts_one_funnel(self):
        c = added(file_part(self.text, "host/coop_bridge.c"))
        self.assertIn("if (hos_keys_claimed) return 1;", c)
        self.assertIn("if (hos_keys_claimed && hos_keys_claim_char(ch)) return 1;", c)
        claim = added(file_part(self.text, "game/crates/host-sys/src/input_claim.rs"))
        self.assertIn("pub static hos_keys_claimed: AtomicU8", claim)
        self.assertIn('pub extern "C" fn hos_keys_claim_char(ch: u32) -> c_int', claim)

    def test_claims_and_permissions_are_the_apis(self):
        api = added(file_part(self.text, "game/crates/api/src/services/native_input.rs"))
        self.assertIn('pub const KEYS_CLAIM: &str = "input.keys";', api)
        self.assertIn('format!("input.pad.{npad}")', api)
        self.assertEqual(len(re.findall(r"self\.require\(Permission::InputWrite\)\?;", api)), 2)
        self.assertIn("self.require(Permission::InputRead)?;", api)
        self.assertEqual(api.count("self.services.live_add("), 2, "both given back when the mod stops")


if __name__ == "__main__":
    unittest.main()
