"""Tests for hookshot/patches-v4 0082 (build-native-copies-uses-0144-u3, design-native-copies-uses-0144 U3): the Player's
shoot node (OneShotShooterShoot's work, main+0x29408a0) as wrap 62, sent to 0077's copy context filter, its refusal
taken.

Checked on the patch's text: one wrap site on f_<0x80020000 + 0x29408a0> under hos_coop_wrap_62 with a three-word
signature near the head and one owner line, COOP_WRAPPER(62), bit 62 in hos_coop_wrap_mask, host/coop_world.c sends
id 62 to the filter before the module, the filter takes the module's answer for it, the header is the module's own,
and no other patch uses wrap 62. The signature's uniqueness on the game's main is tools/hookshot/
check_site_signatures.py (it needs a builder work dir); the module's side is tests/hookshot copy_feel_test.cpp and
module_test.cpp.

    python tools/hookshot/tests/test_copy_shot_v4.py
"""
import os
import re
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_copy_ctx_v4 import V4, MAIN, added, file_part, new_file, read, sites  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = "0082-coop-v4-copy-shot.patch"


class CopyShotV4(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = read(os.path.join(V4, PATCH))

    def test_one_wrap_site_on_the_shoot_node(self):
        s = sites(self.text)
        self.assertEqual(len(s), 1)
        s = s[0]
        self.assertEqual(s["name"], "coop.copyCtx.shoot")
        self.assertEqual(s["at"], "wrap")
        self.assertEqual(s["wrapper"], "hos_coop_wrap_62")
        self.assertEqual(s["fn"] - MAIN, 0x29408A0)
        self.assertEqual(len(s["signature"].split()), 3)
        self.assertTrue(all(re.fullmatch(r"[0-9a-f]{8}", w) for w in s["signature"].split()))
        self.assertLess(s["signature_offset"], 0x50)
        owners = added(file_part(self.text, "builder/crates/sites/tests/site_owners.txt")).split("\n")
        self.assertIn("coop.copyCtx.shoot\tcore", owners)

    def test_wrapper_mask_route_and_answer(self):
        self.assertIn("COOP_WRAPPER(62)", added(file_part(self.text, "host/coop_bridge.c")))
        world = added(file_part(self.text, "host/coop_world.c"))
        self.assertIn("(1ull << 62)", world)
        self.assertIn('#include "hos_coop_copy_shot.h"', world)
        self.assertIn("if (id == HOS_COOP_WRAP_COPY_SHOOT) return hos_coop_copy_ctx_wrap(id, phase, c);", world)
        guard = added(file_part(self.text, "host/coop_native_guard.c"))
        self.assertIn("if (id == HOS_COOP_WRAP_COPY_SHOOT) return r == 1;", guard)

    def test_the_header_is_the_module_s_own(self):
        self.assertEqual(new_file(self.text, "host/hos_coop_copy_shot.h"),
                         read(os.path.join(REPO, "hookshot", "src", "hos_coop_copy_shot.h")))
        self.assertIn("#define HOS_COOP_WRAP_COPY_SHOOT 62u", self.text)

    def test_no_other_patch_uses_wrap_62(self):
        # Only added lines count: a later patch may show 0082's lines as unchanged context.
        for name in sorted(os.listdir(V4)):
            if name.endswith(".patch") and name != PATCH:
                added = "\n".join(l for l in read(os.path.join(V4, name)).splitlines()
                                   if l.startswith("+") and not l.startswith("+++"))
                self.assertNotIn("hos_coop_wrap_62", added, name)
                self.assertNotIn("COOP_WRAPPER(62)", added, name)


if __name__ == "__main__":
    unittest.main()
