"""Selftest of the smoke's create check (smoke-drop-check, B #203 11:35): ingame/create_check.py on the real module
lines, and test_smoke.test_coop_creates / test_title_and_load_again on the fake games (ingame/fakes/coop_creates.py,
BT_FAKE_CREATES). Before the check, the smoke PASSED with the other player's CoopNative creates dropped by the game
(the rc17d smoke and the rc17b shot tour: no test read those lines): test_coop_creates did not exist, so every
'FAIL' asserted here fails on the old smoke."""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_ingame as T   # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "ingame"))
import create_check as C   # noqa: E402

TEST = "test_coop_creates"
H = "[hos sead::MainThread] "
SETTINGS = H + ("coop: puppets on, actor by age, native player: a Link with the game's own look moves as the game's "
                "own Link where the game has the input wraps (LICHII_COOP_NATIVE_PLAYER=0 turns it off)")
WRAPS = "[hos ModuleSystemWorker3] coop: native player: this game has the input wraps (patch 0017): a Link ..."
NATIVE_CREATE = H + "coop: puppet: P2: create CoopNative_Child requested (returned 0x1), handle slot 0x1000030120"
NATIVE_DROP = H + "coop: puppet: P2: request 0x104cbc24b8 dropped (state 4); trying again in 5 s"   # rc17b A :11985
NATIVE_MADE = H + ("coop: puppet: P2 CoopNative_Child spawned after 1058 ms: request 0x104cbc2788, actor 0x10525a2c30, "
                   "state 4, at (-35.11, 98.05, 8.33)")                     # rc15 smoke2 A :4414
NATIVE_TIMEOUT = H + "coop: puppet: P1 CoopNative_Child not spawned after 10000 ms (actor 0, state -); trying again in 5 s"
FAIRY_CREATE = H + "fairy coop: puppet: P2: create Dm_Npc_Navi_Look1 requested (returned 0x1), handle slot 0x1000030aa0"
FAIRY_DROP = H + "fairy coop: puppet: P2: request 0x104cbc1bb8 dropped (state 4); trying again in 5 s"
PVP = "[hos Presentation Thread] coop: pvp native: _Pvp copies for players 0x2 (PvP on)"     # rc17d A :1285
PVP_OFF = "[hos Presentation Thread] coop: pvp native: _Pvp copies for players 0x0 (PvP on)"  # rc17b A :11944
PVP_MADE = H + ("coop: puppet: P2 CoopPuppet_Child_Red_Carry_Pvp spawned after 185 ms: request 0x104cbc1cd8, actor "
                "0x1055d17fb8, state 4, at (-119.08, 96.67, 58.70), sound list CoopPuppet_Child")
SEED_DROP = H + "coop: spawn: CoopShotTrail_Seed: request dropped"   # rc17 shot tour
FALLBACK = H + "coop: native player: P2's real Player was not made in 10000 ms, 2x"


class Read(unittest.TestCase):
    """create_check.read on the real lines (sources in its docstring)."""

    def test_a_dropped_native_create_is_a_drop_and_no_native_copy(self):
        r = C.read([SETTINGS, WRAPS, NATIVE_CREATE, NATIVE_DROP])
        self.assertEqual(len(r["drops"]), 1)
        self.assertIn("P2 CoopNative_Child: request dropped by the game (state 4)", r["drops"][0])
        self.assertTrue(r["native_expected"])
        self.assertEqual(len(C.problems("A", r)), 2)          # (the drop, and no native copy)

    def test_clean_native(self):
        r = C.read([SETTINGS, WRAPS, NATIVE_CREATE, NATIVE_MADE])
        self.assertEqual(C.problems("A", r), [])
        self.assertEqual(r["native_made"], ["P2 CoopNative_Child"])

    def test_a_drop_then_a_made_copy_is_still_a_fail(self):
        self.assertEqual(len(C.read([SETTINGS, WRAPS, NATIVE_CREATE, NATIVE_DROP, NATIVE_CREATE, NATIVE_MADE])["drops"]), 1)

    def test_the_fairy_is_no_coop_create(self):
        self.assertEqual(C.read([FAIRY_CREATE, FAIRY_DROP])["drops"], [])

    def test_a_timeout_made_later_is_no_fail_one_never_made_is(self):
        made = H + "coop: puppet: P1 CoopNative_Child spawned after 24255 ms: request 0x1, actor 0x2, state 4, at (0, 0, 0)"
        self.assertEqual(C.read([NATIVE_TIMEOUT, made])["pending"], [])
        self.assertEqual(len(C.read([NATIVE_TIMEOUT])["pending"]), 1)
        late = H + "coop: puppet: P1: late request 0x104cbc2cf8 (CoopNative_Child) landed 300 ms after its timeout: actor 0x1"
        self.assertEqual(C.read([NATIVE_TIMEOUT, late])["pending"], [])

    def test_pvp_copies_expect_the_native_copy_too(self):
        """B #203 11:52 (with native-pvp-0130): PvP on no longer exempts: the plain _Pvp puppet alone is a FAIL (the
        rc17d smoke), the CoopNative_<Age>_Pvp copy counts as made."""
        r = C.read([SETTINGS, WRAPS, PVP, PVP_MADE])
        self.assertTrue(r["native_expected"])
        self.assertEqual(len(C.problems("A", r)), 1)
        made = NATIVE_MADE.replace("CoopNative_Child", "CoopNative_Child_Pvp")
        r = C.read([SETTINGS, WRAPS, PVP, made])
        self.assertEqual(C.problems("A", r), [])
        self.assertEqual(r["native_made"], ["P2 CoopNative_Child_Pvp"])

    def test_native_off_or_fallback_expect_no_native_copy(self):
        self.assertFalse(C.read([PVP_MADE])["native_expected"])
        self.assertFalse(C.read([SETTINGS, PVP_MADE])["native_expected"])       # (no input wraps line)
        self.assertFalse(C.read([SETTINGS, WRAPS, FALLBACK])["native_expected"])

    def test_spawn_drop_and_failed_create(self):
        r = C.read([SEED_DROP, H + "coop: spawn: CoopHit_Seed: create failed (state 5)",
                    H + "coop: spawn: Obj_Something: request dropped"])
        self.assertEqual(len(r["drops"]), 2)                                  # (only Coop* actors)
        self.assertEqual(len(C.read([H + "coop: spawn: CoopShotFx_Seed: create timed out"])["pending"]), 1)
        self.assertEqual(C.read([H + "coop: spawn: CoopShotFx_Seed: create timed out",
                                 H + "coop: spawn: CoopShotFx_Seed: copy 2 is actor 0x105"])["pending"], [])

    def test_spawn_still_loading(self):
        # design-copy-giveup-retry-0141: a request still loading is pending until its copy is made.
        loading = H + "coop: spawn: CoopForm_Stalchild: copy 9 still loading after 3 s of play (request state 2)"
        self.assertEqual(len(C.read([loading])["pending"]), 1)
        self.assertEqual(C.read([loading, H + "coop: spawn: CoopForm_Stalchild: copy 9 is actor 0x105"])["pending"], [])


class SmokeOnFakes(unittest.TestCase):
    """test_coop_creates (and the whole smoke for the clean case) on the fake games."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_fake(self, name, mode, k=TEST):
        out = os.path.join(self.tmp, name)
        env = {"BT_FAKE_REFS": os.path.join(self.tmp, "no-refs"), "BT_FAKE_CREATES": mode}
        p = T.pytest_run([".", "--fake", "--out", out, "-q", "-p", "no:cacheprovider", "-k", k, "--no-smoke-gate",
                          "--no-rerun"], env=env)
        return p, T.summary(out)

    def row(self, s, test=TEST):
        rows = [r for r in s["tests"] if r["test"].split("::")[-1] == test]
        self.assertEqual(len(rows), 1, s)
        return rows[0]

    def test_clean_passes(self):
        p, s = self.run_fake("clean", "clean")
        r = self.row(s)
        self.assertEqual(r["result"], "PASS", p.stdout[-2000:])
        self.assertIn("A creates: native expected (native player on, no fallback (PvP on or off: its copy is CoopNative_<Age>_Pvp)), "
                      "made P2 CoopNative_Child",
                      r["notes"])

    def test_a_dropped_native_create_fails(self):
        p, s = self.run_fake("drop", "A:drop,B:clean")
        r = self.row(s)
        self.assertEqual(r["result"], "FAIL", p.stdout[-2000:])
        self.assertIn("a co-op create the game dropped: A: P2 CoopNative_Child: request dropped by the game (state 4)",
                      r["why"])
        self.assertNotIn("B: ", r["why"].split("dropped:", 1)[1])

    def test_a_timeout_never_made_fails(self):
        p, s = self.run_fake("timeout", "B:timeout,A:clean")
        r = self.row(s)
        self.assertEqual(r["result"], "FAIL", p.stdout[-2000:])
        self.assertIn("B: a create timed out and was never made", r["why"])

    def test_no_native_copy_fails(self):
        p, s = self.run_fake("nonative", "nonative")
        r = self.row(s)
        self.assertEqual(r["result"], "FAIL", p.stdout[-2000:])
        self.assertIn("never made the other player's native copy", r["why"])

    def test_pvp_copies_without_a_native_copy_fail(self):
        """The rc17d smoke's games (PvP on by default, only the plain _Pvp puppet made): FAIL since native-pvp-0130."""
        p, s = self.run_fake("pvp", "pvp")
        r = self.row(s)
        self.assertEqual(r["result"], "FAIL", p.stdout[-2000:])
        self.assertIn("never made the other player's native copy", r["why"])

    def test_pvp_native_copies_pass(self):
        p, s = self.run_fake("pvpnative", "pvpnative")
        r = self.row(s)
        self.assertEqual(r["result"], "PASS", p.stdout[-2000:])
        self.assertTrue(any("made P2 CoopNative_Child_Pvp" in n for n in r["notes"]), r["notes"])

    def test_whole_smoke_pvp_native_passes_its_end_check(self):
        p, s = self.run_fake("wholepvp", "pvpnative", k="test_smoke.py")
        self.assertIn(self.row(s, "test_title_and_load_again")["result"], ("PASS", "NO-REF"), p.stdout[-3000:])

    def test_a_dropped_effect_create_fails(self):
        p, s = self.run_fake("spawndrop", "spawndrop")
        self.assertEqual(self.row(s)["result"], "FAIL", p.stdout[-2000:])
        self.assertIn("CoopShotTrail_Seed: request dropped by the game", self.row(s)["why"])

    def test_whole_smoke_clean_passes_its_end_check(self):
        """The end of test_title_and_load_again: the native copy made again after the load (the fake's A at the title)."""
        p, s = self.run_fake("whole", "clean", k="test_smoke.py")
        r = self.row(s, "test_title_and_load_again")
        self.assertIn(r["result"], ("PASS", "NO-REF"), p.stdout[-3000:])
        self.assertEqual(self.row(s)["result"], "PASS", p.stdout[-2000:])

    def test_whole_smoke_drop_after_the_load_fails_its_end_check(self):
        """A drop logged after test_coop_creates (none at the boot, one at the load from the title) FAILs the end check."""
        p, s = self.run_fake("late", "B:dropload,A:clean", k="test_smoke.py")
        self.assertEqual(self.row(s)["result"], "PASS", p.stdout[-2000:])
        r = self.row(s, "test_title_and_load_again")
        self.assertEqual(r["result"], "FAIL", p.stdout[-3000:])
        self.assertIn("a co-op create the game dropped: B: P1 CoopNative_Child", r["why"])


if __name__ == "__main__":
    unittest.main()
