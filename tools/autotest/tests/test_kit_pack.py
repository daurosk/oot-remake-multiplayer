"""kit_pack.py (tooling-live-kit-reach-0145): the two homes' puppet packs compared before any game starts (live.py start
and --dry-run SETUP-FAIL, kit_doctor's 'puppet packs' line). Temp homes only; no game."""
import argparse
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import hookshot  # noqa: E402
import kit_doctor  # noqa: E402
import kit_pack  # noqa: E402
import live  # noqa: E402


def emu_home(root, name, manifest=None):
    """An emulator-layout game folder with its pack (mods/contents/<title>/coop-puppet/coop_puppet.json)."""
    home = os.path.join(root, name)
    os.makedirs(home)
    if manifest is not None:
        pack = os.path.join(home, *hookshot.PACK_REL)
        os.makedirs(pack)
        with open(os.path.join(pack, kit_pack.MANIFEST), "w", encoding="utf-8") as f:
            json.dump(manifest, f)
    return home


def v4_home(root, name, manifest=None):
    """A Longshot 4 home (install.json, version folder, profile) with its profile mod <profile>/mods/coop-puppet."""
    home = os.path.join(root, name)
    ver = os.path.join(home, "longshot-4.1.0")
    os.makedirs(ver)
    open(os.path.join(ver, "Longshot.exe" if hookshot.WINDOWS else "Longshot"), "w").close()
    os.makedirs(os.path.join(home, "profile"))
    open(os.path.join(home, "profile", "profile.json"), "w").close()
    with open(os.path.join(home, "install.json"), "w", encoding="utf-8") as f:
        json.dump({"version_dir": ver}, f)
    if manifest is not None:
        pack = os.path.join(home, "profile", "mods", "coop-puppet")
        os.makedirs(pack)
        with open(os.path.join(pack, kit_pack.MANIFEST), "w", encoding="utf-8") as f:
            json.dump(manifest, f)
    return home


NEW = {"tool_sha256": "a" * 64, "models_key": "m1", "game_key": "g1", "other": 1}
OLD = {"tool_sha256": "b" * 64, "models_key": "m1", "game_key": "g1"}


class Problem(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.r = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def test_same_pack_is_fine_whatever_else_the_manifest_holds(self):
        a = emu_home(self.r, "A", NEW)
        b = emu_home(self.r, "B", dict(NEW, other=2))   # (a per-game key outside the identity)
        self.assertIsNone(kit_pack.problem(a, b))

    def test_an_older_pack_tool_in_one_home_is_named(self):
        why = kit_pack.problem(emu_home(self.r, "A", NEW), emu_home(self.r, "B", OLD))
        self.assertIn("different puppet packs (tool_sha256)", why)
        self.assertIn("A tool_sha256=aaaaaaaaaaaa", why)
        self.assertIn("B tool_sha256=bbbbbbbbbbbb", why)

    def test_one_home_without_a_pack(self):
        why = kit_pack.problem(emu_home(self.r, "A", NEW), emu_home(self.r, "B"))
        self.assertTrue(why.startswith("game B: no puppet pack"), why)

    def test_a_pack_with_no_tool_hash_is_an_older_pack(self):
        why = kit_pack.problem(emu_home(self.r, "A", NEW), emu_home(self.r, "B", {"models_key": "m1"}))
        self.assertIn("no tool_sha256", why)

    def test_no_pack_in_either_home_is_no_check(self):
        self.assertIsNone(kit_pack.problem(emu_home(self.r, "A"), emu_home(self.r, "B")))

    def test_longshot4_homes_read_the_profile_mod(self):
        a, b = v4_home(self.r, "A", NEW), v4_home(self.r, "B", OLD)
        self.assertTrue(kit_pack.manifest_path(a).endswith(os.path.join("profile", "mods", "coop-puppet", kit_pack.MANIFEST)))
        self.assertIn("tool_sha256", kit_pack.problem(a, b))
        self.assertIsNone(kit_pack.problem(a, v4_home(self.r, "C", NEW)))


class Gates(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.r = self.tmp.name
        self.a, self.b = emu_home(self.r, "A", NEW), emu_home(self.r, "B", OLD)

    def tearDown(self):
        self.tmp.cleanup()

    def test_live_start_setup_fails_before_any_game(self):
        a = argparse.Namespace(allow_pack_diff=False)
        why = live.pack_setup_fail(a, {"A": self.a, "B": self.b})
        self.assertTrue(why.startswith("SETUP-FAIL: the two homes have different puppet packs"), why)
        self.assertIsNone(live.pack_setup_fail(argparse.Namespace(allow_pack_diff=True), {"A": self.a, "B": self.b}))
        self.assertIsNone(live.pack_setup_fail(a, {"A": self.a}))   # (one game alone: nothing to compare)

    def test_live_start_refuses_and_takes_no_lock(self):
        s = os.path.join(self.r, "session")
        args = live.main.__globals__["argparse"].Namespace(
            dry_run=False, dll=None, session=s, lane=None, game_a=self.a, game_b=self.b, port=None, only=None,
            allow_pack_diff=False)
        out = live.start(args)
        self.assertFalse(out["ok"])
        self.assertEqual(out["lock"], "not taken")
        self.assertIn("SETUP-FAIL", out["error"])

    def test_kit_doctor_fails_the_pair(self):
        r = kit_doctor.Report()
        kit_doctor.check_packs(r, self.a, self.b)
        self.assertTrue(r.failed())
        self.assertIn("puppet packs", r.text())
        r = kit_doctor.Report()
        kit_doctor.check_packs(r, self.a, emu_home(self.r, "C", NEW))
        self.assertFalse(r.failed())


if __name__ == "__main__":
    unittest.main()
