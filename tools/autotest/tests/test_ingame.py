"""Selftests of the in-game test system (tools/autotest/ingame, docs/ingame-tests.md), no game: fake bridges.

Needs pytest, pytest-xdist, pytest-timeout, Pillow and scikit-image (the tools venv and CI's python-tools job have them).
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
INGAME = os.path.join(os.path.dirname(HERE), "ingame")
sys.path.insert(0, INGAME)
import pair as P          # noqa: E402
import imagecheck         # noqa: E402


def pytest_run(args, cwd=INGAME, env=None):
    e = dict(os.environ)
    e.update(env or {})
    p = subprocess.run([sys.executable, "-m", "pytest"] + args, cwd=cwd, capture_output=True, text=True, timeout=600,
                       env=e)
    return p


def suite_ids(marks=None):
    """The real suite's nodeids (its own --collect-only), e.g. the look tests: suite_ids("look")."""
    out = tempfile.mkdtemp()
    args = [".", "--fake", "--collect-only", "-q", "-p", "no:cacheprovider", "--out", out] + (["-m", marks] if marks else [])
    p = pytest_run(args)
    shutil.rmtree(out, ignore_errors=True)
    return [ln.strip() for ln in p.stdout.splitlines() if "::" in ln and not ln.startswith("deselected")]


def suite_size(marks=None):
    """How many tests the real suite runs (its own collection, as a run with no --env deselects): the counts below
    follow every row added to ingame/, so a new row port does not break these selftests (row-53-ocarina-5)."""
    out = tempfile.mkdtemp()
    args = [".", "--fake", "--collect-only", "-q", "-p", "no:cacheprovider", "--out", out] + (["-m", marks] if marks else [])
    p = pytest_run(args)
    shutil.rmtree(out, ignore_errors=True)
    return sum(1 for ln in p.stdout.splitlines() if "::" in ln and not ln.startswith("deselected"))


MISSING_REF = "NO-REF: no stored reference"    # (bt_plugin's pair fixture: the text of a missing reference's NoRef)


def summary(out):
    with open(os.path.join(out, "summary.json"), encoding="utf-8") as f:
        return json.load(f)


def results(s):
    return {r["test"].split("::")[-1]: r["result"] for r in s["tests"]}


class FakeIsolation(unittest.TestCase):
    """B #149 (banner-steady-0121 b5abb38eb, chartab-0121): fake modules (ingame/fakes) act only while their own row
    runs. Two fakes broke other rows only in a whole-suite run (dbno_banner's st['banner'] overwrote chat_typing's;
    its `text` answer hid regress_ui's SystemWindow_00 text; f1_event's st['menu'] wiped chartab's). Here: (1) no
    'fake-guard:' line (fakegame.py: a state key replaced by a second module) in a whole fake suite, (2) every test
    file's results alone == its results in that whole suite (any other way one fake steps on another row)."""

    def test_each_file_alone_as_in_the_suite(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        refs = os.path.join(tmp, "refs")
        os.makedirs(refs)
        env = {"BT_FAKE_REFS": refs}
        whole = os.path.join(tmp, "whole")
        p = pytest_run([".", "--fake", "--out", whole, "-q", "-p", "no:cacheprovider"], env=env)
        guards = []
        for root, _, files in os.walk(whole):
            if "fake-guard.txt" in files:
                with open(os.path.join(root, "fake-guard.txt"), encoding="utf-8") as f:
                    guards += f.read().splitlines()
        self.assertEqual(guards, [], "fake modules step on each other's state (fakegame.py guard 1)")
        in_suite = {r["test"]: r["result"] for r in summary(whole)["tests"]}
        self.assertTrue(in_suite, p.stdout[-2000:])
        by_file = {}
        for t, res in in_suite.items():
            by_file.setdefault(t.split("::")[0], {})[t] = res
        diffs = {}
        for name in sorted(by_file):
            out = os.path.join(tmp, "alone-" + name[:-3])
            q = pytest_run([name, "--fake", "--out", out, "-q", "-p", "no:cacheprovider"], env=env)
            alone = {r["test"]: r["result"] for r in summary(out)["tests"]} if os.path.exists(
                os.path.join(out, "summary.json")) else {"(no summary)": q.stdout[-500:]}
            if alone != by_file[name]:
                diffs[name] = {"suite": by_file[name], "alone": alone}
        self.assertEqual(diffs, {}, "a test's result depends on the other rows' fakes")


class Suite(unittest.TestCase):
    """The real suite (smoke + pilot rows) against two fake games."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_no_refs_then_refs(self):
        out1, refs = os.path.join(self.tmp, "o1"), os.path.join(self.tmp, "refs")
        os.makedirs(refs)
        p = pytest_run([".", "--fake", "--out", out1, "-q"], env={"BT_FAKE_REFS": refs})
        s = summary(out1)
        total, looks = suite_size(), suite_size("look")
        # (vest-link-2 11:27) a NO-REF is either a missing stored reference (bt_plugin's 'NO-REF: no stored reference')
        # or a test that cannot prove its row yet (pair.unproven): only the first kind goes away once refs exist
        missing = [r["test"] for r in s["tests"] if r["result"] == "NO-REF" and MISSING_REF in r["why"]]
        unproven = [r["test"] for r in s["tests"] if r["result"] == "NO-REF" and MISSING_REF not in r["why"]]
        self.assertLessEqual(len(missing), looks, p.stdout[-2000:])
        # (review-c123-9 on 423c5e3d9) exact: EVERY look test is missing its ref or unproven on run 1, so a look test
        # that PASSes with no stored reference is still caught (the screenshot rule's guard)
        look_ids = suite_ids("look")
        self.assertEqual(len(look_ids), looks)
        self.assertLessEqual(set(look_ids), set(missing) | set(unproven), (look_ids, missing, unproven))
        self.assertEqual(s["counts"]["NO-REF"], len(missing) + len(unproven), p.stdout[-2000:])
        self.assertEqual(s["counts"]["PASS"], total - len(missing) - len(unproven), p.stdout[-2000:])
        self.assertEqual(s["verdict"], "NOT PASS")
        self.assertNotEqual(p.returncode, 0)
        new = os.path.join(out1, "lane1", "new")
        for f in os.listdir(new):                  # (a person approves the candidates: here, all of them)
            shutil.copyfile(os.path.join(new, f), os.path.join(refs, f))
        out2 = os.path.join(self.tmp, "o2")
        p = pytest_run([".", "--fake", "--out", out2, "-q"], env={"BT_FAKE_REFS": refs})
        s = summary(out2)
        self.assertFalse([r["test"] for r in s["tests"] if MISSING_REF in r["why"]], p.stdout[-2000:])
        still = sorted(r["test"] for r in s["tests"] if r["result"] == "NO-REF")
        self.assertEqual(still, sorted(unproven), p.stdout[-2000:])      # (only the unproven ones stay NO-REF)
        self.assertEqual(s["counts"]["PASS"], total - len(unproven), p.stdout[-2000:])
        self.assertEqual(s["verdict"], "PASS" if not unproven else "NOT PASS")
        self.assertEqual(p.returncode == 0, not unproven)
        # (derived, not a fixed total, so a row port's look test never edits this: crawl-337-9) every look test kept
        # shots, each test that shot did so on BOTH games, a few per test (not hundreds), all matching their refs
        shots = [sh for r in s["tests"] for sh in r["shots"]]
        by_test = {r["test"]: r["shots"] for r in s["tests"] if r["shots"]}
        self.assertGreaterEqual(len(by_test), looks, by_test.keys())
        for t, sh in by_test.items():
            self.assertEqual({x["game"] for x in sh}, {"A", "B"}, t)
            self.assertLessEqual(len(sh), 8, t)
        self.assertTrue(all(sh["ok"] and sh["score"] >= sh["tolerance"] for sh in shots))

    def test_default_suite_has_no_setup_fail(self):
        """The default run (no --env) of the real suite: 0 SETUP-FAIL (a needs_env test is deselected, B #129)."""
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-m", "not look"])
        s = summary(out)
        self.assertEqual(s["counts"]["SETUP-FAIL"], 0, p.stdout[-2000:])
        self.assertTrue(s["tests"])
        for d in s["deselected"]:
            self.assertTrue(d["needs_env"] or d.get("needs_boot") or d.get("needs_pack") or d.get("needs_solo")
                            or d.get("needs_kit"), d)
            # (a boss row's boot; a --pack test: port-sweep-c131-6 11:46; needs_kit: the gate's kit pair)

    def test_solo_run_of_the_real_suite(self):
        """--solo on the real suite (gear-link-2): only needs_solo tests run (gear-link's solo row among them), each
        with no stored reference NO-REF (never PASS), none SETUP-FAIL; every pair test is deselected (needs_pair)."""
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--solo", "--out", out, "-q"], env={"BT_FAKE_REFS": os.path.join(self.tmp, "r")})
        s = summary(out)
        r = results(s)
        self.assertEqual(r.get("test_gear_hidden_solo"), "NO-REF", p.stdout[-2000:])
        self.assertEqual(s["counts"]["SETUP-FAIL"], 0, p.stdout[-2000:])
        # (every pair test is needs_pair; a solo test is left out only for a switch this run's --env lacks, e.g.
        # test_arms_cs_314's test_arms_adult_solo needs LICHII_COOP_DEBUG_POSE=1: bt_plugin._deselect_needs_env)
        self.assertTrue(all(d.get("needs_pair") or (set(d) == {"test", "needs_env"} and d["needs_env"])
                            for d in s["deselected"]), s["deselected"])
        self.assertGreaterEqual(len(s["deselected"]), suite_size())   # (every test a default run runs is a pair test)

    def test_repeat_keeps_one_boot_and_orders_by_round(self):
        out = os.path.join(self.tmp, "o")
        pytest_run([".", "--fake", "--out", out, "-q", "--repeat", "2", "--no-smoke-gate"])
        s = summary(out)
        names = [r["test"] for r in s["tests"]]
        n = suite_size()
        self.assertEqual(len(names), 2 * n)
        self.assertTrue(all("[r1]" in m for m in names[:n]) and all("[r2]" in m for m in names[n:]), names)
        self.assertIn("test_boot", names[0])     # smoke first in each round
        self.assertIn("test_boot", names[n])

    def test_two_lanes_at_once(self):
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-n", "2", "--lanes", "1,2", "-m", "not look"])
        s = summary(out)
        self.assertEqual(s["counts"]["PASS"], len(s["tests"]), p.stdout[-2000:])
        self.assertEqual(len(s["tests"]), suite_size("not look"))
        self.assertTrue(os.path.isdir(os.path.join(out, "lane1")) and os.path.isdir(os.path.join(out, "lane2")))


LABEL_TESTS = '''
import os, pytest, pair as P

def _count(name):
    f = os.path.join(os.environ["BT_COUNT_DIR"], name)
    n = int(open(f).read()) if os.path.exists(f) else 0
    open(f, "w").write(str(n + 1))
    return n

def test_ok(pair):
    pair.step_both(5)

def test_flaky(pair):
    assert _count("flaky") > 0, "fails the first time only"

def test_always_fails(pair):
    _count("always")
    assert False, "never holds"

def test_setup_fails(pair):
    with pair.setup():
        raise RuntimeError("no such scene")

@pytest.mark.budget(1)
def test_times_out(pair):
    pair.until("never", lambda: False, max_frames=10 ** 9)

@pytest.mark.smoke
def test_smoke_ok(pair):
    pass

def test_fails_then_skips(pair):
    if _count("fskip") > 0:
        pytest.skip("the rerun skips (a test that changed the boot)")
    assert False, "the first run's own reason"

def test_unproven(pair):
    pair.unproven("no measured value yet (selftest)")

def test_fail_naming_noref(pair):
    assert False, "NO-REF SetupFail GameCrash AssertionError: words in a FAIL's own message"
'''


class Labels(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        d = os.path.join(self.tmp, "t")
        os.makedirs(d)
        with open(os.path.join(d, "conftest.py"), "w", encoding="utf-8") as f:
            f.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(d, "test_labels.py"), "w", encoding="utf-8") as f:
            f.write(LABEL_TESTS)
        self.dir, self.out = d, os.path.join(self.tmp, "o")
        self.env = {"BT_COUNT_DIR": self.tmp}

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_every_label(self):
        p = pytest_run([".", "--fake", "--out", self.out, "-q", "-p", "no:cacheprovider"], cwd=self.dir, env=self.env)
        r = results(summary(self.out))
        self.assertEqual(r, {"test_smoke_ok": "PASS", "test_ok": "PASS", "test_flaky": "FLAKY",
                             "test_always_fails": "FAIL", "test_setup_fails": "SETUP-FAIL",
                             "test_times_out": "FAIL", "test_fail_naming_noref": "FAIL", "test_unproven": "NO-REF",
                             "test_fails_then_skips": "FAIL"},
                         p.stdout[-3000:])
        rows = {x["test"].split("::")[-1]: x for x in summary(self.out)["tests"]}
        self.assertIn("timeout", rows["test_times_out"]["why"])
        self.assertIn("set-up: RuntimeError: no such scene", rows["test_setup_fails"]["why"])
        self.assertIn("the first run's own reason", rows["test_fails_then_skips"]["why"])   # (review-rows-c130 11:10)
        self.assertTrue(rows["test_fails_then_skips"]["rerun"].startswith("SKIP"), rows["test_fails_then_skips"])
        self.assertEqual(rows["test_fails_then_skips"]["rerun"],                    # (the skip's message, not a tuple)
                         "SKIP: Skipped: the rerun skips (a test that changed the boot)")
        self.assertIn("fails the first time only", rows["test_flaky"]["why"])                # (FLAKY: the first failure)
        self.assertTrue(rows["test_flaky"]["rerun"].startswith("PASS"), rows["test_flaky"])
        self.assertEqual(open(os.path.join(self.tmp, "always")).read(), "2")   # rerun once, no more
        self.assertNotEqual(p.returncode, 0)
        self.assertEqual(summary(self.out)["tests"][0]["test"].split("::")[-1], "test_smoke_ok")   # smoke first

    def test_smoke_gate_stops_the_run(self):
        with open(os.path.join(self.dir, "test_labels.py"), "a", encoding="utf-8") as f:
            f.write("\n@pytest.mark.smoke\ndef test_smoke_bad(pair):\n    assert False\n")
        pytest_run([".", "--fake", "--out", self.out, "-q"], cwd=self.dir, env=self.env)
        r = results(summary(self.out))
        self.assertEqual(r, {"test_smoke_ok": "PASS", "test_smoke_bad": "FAIL"})


class LaneCheckOnly(unittest.TestCase):
    """--lane-check-only: the setup proof without a boot (no test runs, no summary.json)."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_fake_lane_ok(self):
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--lane-check-only", "--out", out, "-q"])
        self.assertEqual(p.returncode, 0, p.stdout[-2000:])
        self.assertIn("RESULT: SETUP-ONLY OK", p.stdout)
        with open(os.path.join(out, "setup.json"), encoding="utf-8") as f:
            s = json.load(f)
        self.assertTrue(s["ok"])
        self.assertEqual(s["collected"], suite_size())
        self.assertFalse(os.path.exists(os.path.join(out, "summary.json")))

    def test_real_lane_needs_expect_commit(self):
        out, ls = os.path.join(self.tmp, "o"), os.path.join(self.tmp, "ls")   # (an empty lanes folder)
        os.makedirs(ls)
        p = pytest_run([".", "--lane-check-only", "--kit-ls", ls, "--out", out, "-q"])
        self.assertEqual(p.returncode, 1, p.stdout[-2000:])
        self.assertIn("RESULT: SETUP-FAIL", p.stdout)
        self.assertIn("lane-server.txt", p.stdout)       # lane_check first: the lane is not installed


ENV_TESTS = """
import pytest

@pytest.mark.needs_env("LICHII_COOP_X=1")
def test_needs_x_both(pair):
    pass

@pytest.mark.needs_env("A:LICHII_COOP_Y=2")
def test_needs_y_on_a(pair):
    pass
"""


class BootEnv(unittest.TestCase):
    """--env: game switches per boot (both games, or A:/B: one), needs_env, kept in summary.json identity."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        d = os.path.join(self.tmp, "t")
        os.makedirs(d)
        with open(os.path.join(d, "conftest.py"), "w", encoding="utf-8") as f:
            f.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(d, "test_env.py"), "w", encoding="utf-8") as f:
            f.write(ENV_TESTS)
        self.dir, self.out = d, os.path.join(self.tmp, "o")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_boot_crash_reason(self):
        import bt_plugin as B
        ses = os.path.join(self.tmp, "ses")
        os.makedirs(ses)
        la, lb = os.path.join(ses, "game-out-A.txt"), os.path.join(ses, "game-out-B.txt")
        with open(la, "w", encoding="utf-8") as f:
            f.write("coop: start\nCRASH: exception 0xc0000005 at hookshot_coop.dll+0x50594\nmore\n")
        with open(lb, "w", encoding="utf-8") as f:
            f.write("coop: start\n")
        with open(os.path.join(ses, "session.json"), "w", encoding="utf-8") as f:
            json.dump({"games": {"A": {"log": la}, "B": {"log": lb}}}, f)
        self.assertEqual(B._crash_why(ses), "; A: CRASH: exception 0xc0000005 at hookshot_coop.dll+0x50594")
        self.assertEqual(B._crash_why(os.path.join(self.tmp, "none")), "")

    def test_boot_crash_report_file(self):
        """A game that crashed with no module line: its new bug-reports/pending/crash-*.txt names the crash; an older
        one (before the session started) does not (pganon-cct-287-3 10:23)."""
        import time as _t
        import bt_plugin as B
        ses, game = os.path.join(self.tmp, "ses2"), os.path.join(self.tmp, "gameA")
        pend = os.path.join(game, "bug-reports", "pending")
        os.makedirs(ses)
        os.makedirs(pend)
        old = os.path.join(pend, "crash-20261126T000000Z.txt")
        with open(old, "w", encoding="utf-8") as f:
            f.write("old")
        os.utime(old, (_t.time() - 3600, _t.time() - 3600))
        log = os.path.join(ses, "game-out-A.txt")
        open(log, "w").close()
        with open(os.path.join(ses, "session.json"), "w", encoding="utf-8") as f:
            json.dump({"started": _t.time() - 60, "games": {"A": {"log": log, "folder": game}}}, f)
        self.assertEqual(B._crash_why(ses), "")
        with open(os.path.join(pend, "crash-20261126T095000Z.txt"), "w", encoding="utf-8") as f:
            f.write("new")
        self.assertIn("A: crash report ", B._crash_why(ses))
        self.assertIn("crash-20261126T095000Z.txt", B._crash_why(ses))

    def test_deselected_under_xdist(self):
        out = os.path.join(self.tmp, "ox")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-n", "2", "--lanes", "1,2", "--env", "LICHII_COOP_X=1"],
                       cwd=self.dir)
        s = summary(out)
        self.assertEqual(results(s), {"test_needs_x_both": "PASS"}, p.stdout[-2000:])
        self.assertEqual(s["deselected"], [{"test": "test_env.py::test_needs_y_on_a", "needs_env": ["A:LICHII_COOP_Y=2"]}])
        self.assertEqual(p.stdout.count("deselected: needs_env A:LICHII_COOP_Y=2 test_env.py::test_needs_y_on_a"), 1,
                         p.stdout[-2000:])

    def test_boot_crash_is_fail_not_setup_fail(self):
        out = os.path.join(self.tmp, "oc")
        boots = os.path.join(self.tmp, "boots.txt")
        p = pytest_run([".", "--fake", "--out", out, "-q", "--env", "LICHII_COOP_X=1", "--env", "A:LICHII_COOP_Y=2"],
                       cwd=self.dir, env={"BT_FAKE_BOOT_CRASH": "CRASH: exception 0xc0000005", "BT_FAKE_BOOT_LOG": boots})
        with open(boots, encoding="utf-8") as f:     # (a FAIL from the lane's boot is never rerun: one boot only)
            self.assertEqual(f.read().count("boot"), 1, p.stdout[-1500:])
        s = summary(out)
        self.assertEqual(results(s), {"test_needs_x_both": "FAIL", "test_needs_y_on_a": "FAIL"}, p.stdout[-2000:])
        self.assertTrue(all("CRASH: exception 0xc0000005" in r["why"] for r in s["tests"]), s["tests"])
        self.assertNotEqual(p.returncode, 0)

    def test_env_has(self):
        import bt_plugin as B
        self.assertTrue(B.env_has(["X=1"], "X=1"))
        self.assertTrue(B.env_has(["A:X=1", "B:X=1"], "X=1"))
        self.assertFalse(B.env_has(["A:X=1"], "X=1"))
        self.assertTrue(B.env_has(["X=1"], "A:X=1"))
        self.assertFalse(B.env_has(["X=1", "A:X=0"], "A:X=1"))     # the last setting on a game wins
        self.assertFalse(B.env_has(["X=2"], "X=1"))

    def test_missing_switch_is_setup_fail_and_given_is_pass(self):
        p = pytest_run([".", "--fake", "--no-rerun", "--out", self.out, "-q", "--env", "LICHII_COOP_X=1"], cwd=self.dir)
        s = summary(self.out)       # (B #129: lacking a switch = deselected, named, never SETUP-FAIL and never hidden)
        self.assertEqual(results(s), {"test_needs_x_both": "PASS"}, p.stdout[-2000:])
        self.assertEqual(s["deselected"], [{"test": "test_env.py::test_needs_y_on_a", "needs_env": ["A:LICHII_COOP_Y=2"]}])
        self.assertIn("deselected: needs_env A:LICHII_COOP_Y=2 test_env.py::test_needs_y_on_a", p.stdout)
        out0 = os.path.join(self.tmp, "o0")
        pytest_run([".", "--fake", "--out", out0, "-q"], cwd=self.dir)
        s = summary(out0)
        self.assertEqual(s["tests"], [])
        self.assertEqual(len(s["deselected"]), 2)
        self.assertEqual(s["verdict"], "NOT PASS")      # (nothing ran: never a pass)
        out2 = os.path.join(self.tmp, "o2")
        p = pytest_run([".", "--fake", "--out", out2, "-q", "--env", "LICHII_COOP_X=1", "--env", "A:LICHII_COOP_Y=2"],
                       cwd=self.dir)
        s = summary(out2)
        self.assertEqual(s["counts"]["PASS"], 2, p.stdout[-2000:])
        self.assertEqual(s["identity"]["env"][-2:], ["LICHII_COOP_X=1", "A:LICHII_COOP_Y=2"])

    def test_bad_env_and_n_with_lane_check_only_are_refused(self):
        p = pytest_run([".", "--fake", "--out", self.out, "-q", "--env", "C:X=1"], cwd=self.dir)
        self.assertEqual(p.returncode, 4, p.stdout[-1000:] + p.stderr[-1000:])     # pytest's usage error
        p = pytest_run([".", "--fake", "--out", self.out, "-q", "--lane-check-only", "-n", "2", "--lanes", "1,2"],
                       cwd=self.dir)
        self.assertEqual(p.returncode, 4, p.stdout[-1000:] + p.stderr[-1000:])
        self.assertIn("leave out -n", p.stdout + p.stderr)


DEADLINE_TESTS = """
import pytest

@pytest.mark.smoke
def test_first(pair, request):
    # The run's clock carried past --deadline-min here, during the first test: no wall clock. (Was a 2 s sleep under
    # --deadline-min 0.02: 1.2 s from configure, which a loaded runner's own pytest start-up used up before test_first
    # began, Build full fe0bfc893 py3.10: test_first NOT-RUN too.)
    request.config._bt_started -= 3600

def test_second(pair):
    pass

def test_third(pair):
    pass
"""


class DeadlineMin(unittest.TestCase):
    """--deadline-min: past it no test starts, the rest are NOT-RUN (never PASS), the lane is closed, summary written."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        d = os.path.join(self.tmp, "t")
        os.makedirs(d)
        with open(os.path.join(d, "conftest.py"), "w", encoding="utf-8") as f:
            f.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(d, "test_deadline.py"), "w", encoding="utf-8") as f:
            f.write(DEADLINE_TESTS)
        self.dir, self.out = d, os.path.join(self.tmp, "o")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_rest_not_run_lane_closed_summary_written(self):
        p = pytest_run([".", "--fake", "--out", self.out, "-q", "--deadline-min", "5"], cwd=self.dir)
        s = summary(self.out)
        self.assertEqual(results(s), {"test_first": "PASS", "test_second": "NOT-RUN", "test_third": "NOT-RUN"},
                         p.stdout[-2000:])
        self.assertEqual(s["counts"]["NOT-RUN"], 2)
        self.assertEqual(s["verdict"], "NOT PASS")
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("--deadline-min 5", s["stopped"])
        self.assertTrue(s["lane_closed"])          # (the lane's fixture ran its teardown before the summary)
        self.assertIn("NOT-RUN", [r for r in s["tests"] if r["test"].endswith("test_third")][0]["why"])

    def test_no_deadline_runs_all(self):
        p = pytest_run([".", "--fake", "--out", self.out, "-q"], cwd=self.dir)
        s = summary(self.out)
        self.assertEqual(s["counts"]["PASS"], 3, p.stdout[-2000:])
        self.assertIsNone(s["stopped"])


STOP_CONFTEST = """import json, os, subprocess, sys, time
sys.path.insert(0, %r)
import bt_plugin as B
pytest_plugins = ['bt_plugin']
LOG, MODE = os.environ['BT_STOP_LOG'], os.environ['BT_START_MODE']

def fake_live(args, timeout):
    with open(LOG, 'a') as f:
        f.write(args[0] + ' ')
    if args[0] != 'start':
        return {'ok': True, 'ended': 'stop asked'}
    sess = args[args.index('--session') + 1]
    if MODE not in ('refused', 'stale'):          # (live.py start wrote its session: games may be up)
        os.makedirs(sess, exist_ok=True)
        with open(os.path.join(sess, 'session.json'), 'w') as f:
            json.dump({'started': time.time(), 'games': {}}, f)
    if MODE == 'timeout':
        raise subprocess.TimeoutExpired('live.py start', timeout)
    if MODE == 'misread':                         # (C #132 11:05: games booted, the answer not read)
        return {'ok': False, 'error': 'live.py start: exit 0, no JSON answer: ... renderer ready'}
    if MODE == 'played':
        return {'ok': False, 'boot': 'FAILED (see steps.txt): the session is closed'}
    if MODE in ('notready', 'nomodule'):          # (started; the boot proof finds B elsewhere, or B has no module)
        with open(os.path.join(sess, 'steps.txt'), 'w') as f:   # (as hookshot.py run: the lane files put back)
            f.write('18:00:20 A: lane files: the known set (nothing changed)\\n'
                    '18:00:33 B: lane files: the known set (nothing changed)\\n')
        return {'ok': True}
    return {'ok': False, 'lock': 'not taken', 'error': 'refused before the session'}

B._live = fake_live
B._real_lane_info = lambda config, lane: {'server': 'srv', 'commit': 'abc'}

class _Hello:
    def hello(self):
        return {'control': True}

class _NotReadyPair:                              # (test-bridge-pilot-fa63e90f r1: B in Graveyard_Child in an event)
    def __init__(self, *a, **k):
        self.c, self.notes = {'A': _Hello(), 'B': _Hello()}, []
    def begin(self, seconds):
        pass
    def module_started(self):
        if MODE == 'nomodule':                   # (B #137: party-hud-bridge-85e3b255, B's module never started)
            raise B.P.SetupFail('B: the module never started (no listening line)')
        return True
    def boot_ready(self, scene):
        raise B.P.SetupFail('boot: not in the boot scene ' + str(scene) + ': B: scene=Graveyard_Child event=True')
    def close(self):
        pass

if MODE in ('notready', 'nomodule'):
    B.P.read_session = lambda session: {}
    B.P.Pair = _NotReadyPair
"""


class BootStopsSession(unittest.TestCase):
    """C #133 (party-hud-bridge-fa63e90f 11:05: a SETUP-FAIL boot left both lane-2 games running): every way out of
    lane_pair's boot runs live.py stop on the session its start wrote; none when the start wrote no session, or the
    session.json there is an earlier run's (its pids may be another program's now)."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.dir, self.out = os.path.join(self.tmp, "t"), os.path.join(self.tmp, "o")
        os.makedirs(self.dir)
        with open(os.path.join(self.dir, "conftest.py"), "w", encoding="utf-8") as f:
            f.write(STOP_CONFTEST % INGAME)
        with open(os.path.join(self.dir, "test_boot.py"), "w", encoding="utf-8") as f:
            f.write("def test_one(pair):\n    pass\n\ndef test_two(pair):\n    pass\n")
        self.log = os.path.join(self.tmp, "calls.txt")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_mode(self, mode):
        p = pytest_run([".", "--out", self.out, "-q", "-p", "no:cacheprovider", "--expect-commit", "abc"],
                       cwd=self.dir, env={"BT_STOP_LOG": self.log, "BT_START_MODE": mode})
        calls = open(self.log).read().split() if os.path.exists(self.log) else []
        return p, calls, summary(self.out)

    def test_every_failed_start_that_wrote_a_session_is_stopped(self):
        for mode in ("misread", "played", "timeout"):
            shutil.rmtree(self.out, ignore_errors=True)
            if os.path.exists(self.log):
                os.remove(self.log)
            p, calls, s = self.run_mode(mode)
            self.assertEqual(calls, ["start", "stop"], (mode, p.stdout[-2000:]))   # one boot, one stop
            self.assertNotEqual(s["verdict"], "PASS", mode)
            self.assertEqual(s["lane_closed"], {"ok": True, "ended": "stop asked"}, mode)

    def test_a_boot_not_in_play_is_stopped_and_setup_fail_boot(self):
        """review-c123-9 12:10: the boot proof (Pair.boot_ready) runs inside lane_pair's try, so its SetupFail ends
        with the session stopped like a failed start."""
        p, calls, s = self.run_mode("notready")
        self.assertEqual(calls, ["start", "stop"], p.stdout[-2000:])
        self.assertEqual(set(results(s).values()), {"SETUP-FAIL"}, p.stdout[-2000:])
        self.assertTrue(all("lane1 boot: not in the boot scene" in r["why"] for r in s["tests"]), s["tests"])
        self.assertEqual(s["lane_closed"], {"ok": True, "ended": "stop asked"})

    def test_a_game_with_no_module_is_stopped_and_setup_fail_boot(self):
        """B #137 14:57: the module proof runs before any bridge call, inside lane_pair's try: its SetupFail ends with
        the session stopped, every test SETUP-FAIL 'lane1 boot: B: the module never started'."""
        p, calls, s = self.run_mode("nomodule")
        self.assertEqual(calls, ["start", "stop"], p.stdout[-2000:])
        self.assertEqual(set(results(s).values()), {"SETUP-FAIL"}, p.stdout[-2000:])
        self.assertTrue(all("lane1 boot: B: the module never started" in r["why"] for r in s["tests"]), s["tests"])

    def test_no_session_written_no_stop(self):
        p, calls, s = self.run_mode("refused")
        self.assertEqual(calls, ["start"], p.stdout[-2000:])
        self.assertEqual(set(results(s).values()), {"SETUP-FAIL"})

    def test_an_earlier_runs_session_is_not_stopped(self):
        sess = os.path.join(self.out, "lane1", "session")
        os.makedirs(sess)
        with open(os.path.join(sess, "session.json"), "w") as f:
            json.dump({"started": 1000.0, "games": {}}, f)
        p, calls, s = self.run_mode("stale")
        self.assertEqual(calls, ["start"], p.stdout[-2000:])


class HookOrder(unittest.TestCase):
    """bt_plugin's runtest protocol must answer before pytest's own (both are firstresult): without tryfirst the FLAKY
    rerun, NOT-RUN and --deadline-min logic could be skipped silently (review-c123-6, 646484a63)."""

    def test_runtest_protocol_is_tryfirst(self):
        import bt_plugin as B
        opts = getattr(B.pytest_runtest_protocol, "pytest_impl", None) or {}
        self.assertTrue(opts.get("tryfirst"), "bt_plugin.pytest_runtest_protocol lost @pytest.hookimpl(tryfirst=True)")
        self.assertFalse(hasattr(B._past_deadline, "pytest_impl"), "the hookimpl decorator sits on a helper")


AUTOTEST = os.path.dirname(HERE)
START_DRIVER = 'import sys\nsys.path.insert(0, sys.argv[1])\nimport hookshot, live\ndef fake_main(argv):\n    if "--check-args" in argv:\n        return 0\n    print("00:00:01 A: started pid 1, bridge coop-x-A")          # (hookshot.py run\'s step log: Log(echo=print))\n    print("00:02:13 A: renderer ready (133 s waited)")\n    print("00:03:00 scenario played", end=" ")                   # (no newline before the JSON: the 11:05 shape)\n    return 0\nhookshot.main = fake_main\nlive.spawn_watchdog = lambda d: None\nlive.wait_lock = lambda d, proc, timeout: "none"\nsys.exit(live.main(sys.argv[2:]))\n'


class BootCommand(unittest.TestCase):
    """The lane's boot command is proven before any run (pilot test-bridge-pilot-967cac67 VOID 11-26: live.py start had
    no --boot-a, hookshot.py run refused it, and the refused start kept lane1.lock with no games)."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        for x in ("a", "b"):
            os.makedirs(os.path.join(self.tmp, x))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def live(self, *args):
        p = subprocess.run([sys.executable, "-I", os.path.join(AUTOTEST, "live.py"), "start"] + list(args),
                           capture_output=True, text=True, timeout=120)
        return json.loads(p.stdout)

    def games(self):
        return ["--game-a", os.path.join(self.tmp, "a"), "--game-b", os.path.join(self.tmp, "b")]

    def test_check_args(self):
        hs = [sys.executable, "-I", os.path.join(AUTOTEST, "hookshot.py"), "run", "--out", self.tmp] + self.games()
        p = subprocess.run(hs + ["--check-args"], capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 2, p.stdout + p.stderr)
        self.assertIn("--script-a", p.stderr)
        bad = os.path.join(self.tmp, "bad.txt")
        with open(bad, "w", encoding="utf-8") as f:
            f.write("frobnicate 3\n")
        p = subprocess.run(hs + ["--script-a", bad, "--check-args"], capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 2, p.stdout + p.stderr)
        import bt_plugin as B
        p = subprocess.run(hs + ["--script-a", B.BOOT_A, "--script-b", B.BOOT_B, "--check-args"], capture_output=True,
                           text=True, timeout=60)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)

    def test_result_line(self):
        import bt_plugin as B
        c = {k: 0 for k in B.RESULTS}
        row = lambda t, r, why="": {"test": t, "result": r, "why": why}
        self.assertEqual(B.result_line({"tests": [row("t1", "PASS")], "counts": dict(c, PASS=1), "minutes": 1.5}),
                         "RESULT: PASS (1 tests, 1.5 min)")
        s = {"tests": [row("t1", "SETUP-FAIL", "lane1 boot: no"), row("t2", "SETUP-FAIL", "lane1 boot: no")],
             "counts": dict(c, **{"SETUP-FAIL": 2}), "minutes": 0}
        self.assertEqual(B.result_line(s), "RESULT: SETUP-FAIL lane1 boot: no")
        s = {"tests": [row("t1", "PASS"), row("t2", "FLAKY", "x")], "counts": dict(c, PASS=1, FLAKY=1), "minutes": 0}
        self.assertEqual(B.result_line(s), "RESULT: NOT PASS (PASS 1, FLAKY 1); first: t2 FLAKY x")

    def test_crash_line_needs_crash_exception(self):
        import bt_plugin as B
        ses = os.path.join(self.tmp, "ses")
        os.makedirs(ses)
        la = os.path.join(ses, "game-out-A.txt")
        with open(la, "w", encoding="utf-8") as f:
            f.write("coop: CRASH handler installed\n")      # (a mention, not a crash: a plain boot failure stays SETUP-FAIL)
        with open(os.path.join(ses, "session.json"), "w", encoding="utf-8") as f:
            json.dump({"games": {"A": {"log": la}}}, f)
        self.assertEqual(B._crash_why(ses), "")

    def test_start_stdout_is_one_json_answer(self):
        """C #132 11:05 (party-hud-bridge-fa63e90f VOID): live.py start ran hookshot.main in-process, whose step log
        echoes to stdout, so stdout was boot lines + the JSON and _live read ok false. The REAL live.py start path
        (only the runner, watchdog and lock stubbed): its stdout is now ONLY the JSON answer, and _live reads it."""
        import bt_plugin as B
        drv = os.path.join(self.tmp, "drv.py")
        with open(drv, "w", encoding="utf-8") as f:
            f.write(START_DRIVER)
        ses = os.path.join(self.tmp, "s")
        p = subprocess.run([sys.executable, "-I", drv, AUTOTEST, "start", "--session", ses] + self.games() +
                           ["--boot-a", B.BOOT_A, "--boot-b", B.BOOT_B, "--no-load"],
                           capture_output=True, text=True, timeout=120)
        out = json.loads(p.stdout)                   # (the whole stdout: one JSON object)
        self.assertTrue(out["ok"], (out, p.stderr[-800:]))
        self.assertIn("renderer ready", p.stderr)    # (the boot lines went to stderr)

    def test_last_json_reads_the_old_mixed_shape(self):
        import bt_plugin as B
        mixed = 'A: started\nA: renderer ready (133 s)\nscenario played { "ok": true,\n "session": "s", "lane": 1}\n'
        self.assertEqual(B.last_json(mixed), {"ok": True, "session": "s", "lane": 1})
        self.assertEqual(B.last_json('{"ok": true}\nlog line after it'), None)    # (must end the output)
        self.assertEqual(B.last_json('{"a": {"b": 1}}'), {"a": {"b": 1}})          # (an inner '{' is not the answer)
        self.assertIsNone(B.last_json("no json at all"))

    def test_refused_start_leaves_no_watchdog_or_lock(self):
        # (a start with no boot is no longer refused: it plays the Kakariko boot, live.DEFAULT_BOOT. A boot script the
        # runner refuses is.)
        ses = os.path.join(self.tmp, "s")
        bad = os.path.join(self.tmp, "bad.txt")
        with open(bad, "w", encoding="utf-8") as f:
            f.write("frobnicate 3\n")
        out = self.live("--session", ses, "--playtest", *self.games(), "--boot-a", bad, "--boot-b", bad)
        self.assertFalse(out["ok"])
        self.assertEqual(out["lock"], "not taken")
        self.assertIn("unknown command frobnicate", out["error"])
        self.assertFalse(os.path.exists(os.path.join(ses, "watchdog.json")))
        self.assertFalse(os.path.exists(os.path.join(ses, "session.json")))

    def test_boot_identity(self):
        """The boot scripts and their switches are part of summary.json identity (the proof key sees the boot)."""
        import bt_plugin as B
        idn = B.boot_identity()
        self.assertEqual(idn["A"]["script"], "tools/autotest/scenarios/live-kakariko-child.A.txt")
        self.assertIn("LICHII_COOP_CHEATS=1", idn["A"]["switches"])
        self.assertEqual(len(idn["B"]["sha256"]), 64)
        out = os.path.join(self.tmp, "o")
        pytest_run([".", "--fake", "--out", out, "-q", "-m", "not look", "-k", "test_boot"])
        self.assertEqual(summary(out)["identity"]["boot"], dict(idn, name="live-kakariko-child"))

    def test_needs_boot(self):
        """--boot NAME: only tests of that boot run (needs_boot(NAME); unmarked = the default boot); the rest are
        deselected and named. An unknown boot is a usage error before any boot."""
        d = os.path.join(self.tmp, "nb")
        os.makedirs(d)
        with open(os.path.join(d, "conftest.py"), "w", encoding="utf-8") as f:
            f.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(d, "test_nb.py"), "w", encoding="utf-8") as f:
            f.write("import pytest\n\ndef test_plain(pair):\n    pass\n\n"
                    "@pytest.mark.needs_boot('live-twinrova-room')\ndef test_boss(pair):\n    pass\n")
        out = os.path.join(self.tmp, "o1")
        p = pytest_run([".", "--fake", "--out", out, "-q"], cwd=d)
        s = summary(out)
        self.assertEqual(results(s), {"test_plain": "PASS"}, p.stdout[-2000:])
        self.assertEqual(s["deselected"], [{"test": "test_nb.py::test_boss", "needs_boot": "live-twinrova-room",
                                            "needs_env": []}])
        self.assertIn("deselected: needs_boot live-twinrova-room test_nb.py::test_boss", p.stdout)
        out = os.path.join(self.tmp, "o2")
        p = pytest_run([".", "--fake", "--out", out, "-q", "--boot", "live-twinrova-room"], cwd=d)
        s = summary(out)
        self.assertEqual(results(s), {"test_boss": "PASS"}, p.stdout[-2000:])
        self.assertEqual(s["identity"]["boot"]["name"], "live-twinrova-room")
        self.assertTrue(s["identity"]["boot"]["A"]["script"].endswith("live-twinrova-room.A.txt"))
        p = pytest_run([".", "--fake", "--out", out, "-q", "--boot", "no-such-boot"], cwd=d)
        self.assertEqual(p.returncode, 4, p.stdout[-1000:] + p.stderr[-1000:])

    def test_every_live_boot_parses(self):
        """Every --boot NAME a test can ask (scenarios/live-*.A.txt with its .B.txt) through live.py start --dry-run:
        hookshot.py run's own parser + a parse of both scripts (pganon-cct-287-3: a broken boot is caught here)."""
        import glob
        import bt_plugin as B
        names = sorted(os.path.basename(f)[:-len(".A.txt")] for f in glob.glob(os.path.join(AUTOTEST, "scenarios",
                                                                                              "live-*.A.txt")))
        names = [n for n in names if os.path.isfile(os.path.join(AUTOTEST, "scenarios", n + ".B.txt"))]
        self.assertIn(B.DEFAULT_BOOT, names)
        for name in names:
            class Cfg:
                def getoption(self, opt, name=name):
                    return {"env": [], "session_minutes": 60, "boot": name, "kit_ls": None}[opt]
            args = B.boot_args(Cfg(), 1, os.path.join(self.tmp, "coop_server.exe"), os.path.join(self.tmp, "s"))
            i = args.index("--lane")
            args[i:i + 2] = self.games()
            with self.subTest(boot=name):
                out = self.live(*(args + ["--dry-run"]))
                self.assertTrue(out["ok"], out)

    def test_real_boot_args_parse(self):
        """bt_plugin.boot_args (what lane_pair boots with) through live.py start --dry-run: hookshot.py run's own
        parser + a parse of both boot scripts. The lane pair is swapped for two folders (CI has no lanes)."""
        import bt_plugin as B

        class Cfg:
            def getoption(self, name):
                return {"env": ["LICHII_COOP_PARTY_HUD_PROBE=1"], "session_minutes": 175, "boot": B.DEFAULT_BOOT,
                        "kit_ls": None}[name]
        args = B.boot_args(Cfg(), 1, os.path.join(self.tmp, "coop_server.exe"), os.path.join(self.tmp, "s"))
        i = args.index("--lane")
        args[i:i + 2] = self.games()
        out = self.live(*(args + ["--dry-run"]))
        self.assertTrue(out["ok"], out)
        for want in ("--script-a", B.BOOT_A, "--script-b", B.BOOT_B, "--no-load", "LICHII_COOP_PARTY_HUD_PROBE=1"):
            self.assertIn(want, out["runner"])

    def test_solo_boot_args_parse_with_game_a_only_and_no_server(self):
        """--solo through live.py start --dry-run: game A only, no --server (so hookshot.py run gives it no
        LICHII_COOP_SERVER: co-op idle), no script B."""
        import bt_plugin as B

        class Cfg:
            def getoption(self, name):
                return {"env": [], "session_minutes": 60, "boot": B.DEFAULT_BOOT, "solo": True, "kit_ls": None}[name]
        args = B.boot_args(Cfg(), 1, os.path.join(self.tmp, "coop_server.exe"), os.path.join(self.tmp, "s"))
        self.assertNotIn("--server", args)
        self.assertNotIn("--boot-b", args)
        i = args.index("--lane")
        args[i:i + 2] = self.games()[:2]               # (--game-a <folder>: CI has no lanes)
        j = args.index("--only")
        del args[j:j + 2]
        out = self.live(*(args + ["--dry-run"]))
        self.assertTrue(out["ok"], out)
        self.assertNotIn("--server", out["runner"])
        self.assertNotIn("--game-b", out["runner"])
        self.assertNotIn("--script-b", out["runner"])

    def test_nocs_switch_boots_b_from_lane_b_nocs(self):
        """--env B:COOP_TEST_NO_CHARACTER_SELECT=1 (no_cs.py's switch): game B boots from lane<N>-B-nocs (--game-b,
        which live.py resolve takes over the lane's B); without it and without --kit-ls, no --game-b. With --kit-ls:
        --game-a kit/lane<N>-A and exactly ONE --game-b = kit/lane<N>-B, or kit/lane<N>-B-nocs with the switch (the
        folder P.lane_check(kit_ls, lane, nocs) proves)."""
        import bt_plugin as B
        import lanes as L
        kit = os.path.join(self.tmp, "coop-kit", "ls")
        odd = os.path.join(self.tmp, "kit-pair")      # (a --kit-ls whose leaf is not 'ls': review-c123-13 nit)
        for kit_ls in (None, kit, odd):
            for env, nocs in (([], False), ([B.NOCS_ENV], True), (["COOP_TEST_NO_CHARACTER_SELECT=1"], True),
                              (["A:COOP_TEST_NO_CHARACTER_SELECT=1"], False)):
                class Cfg:
                    def getoption(self, name, env=env, kit_ls=kit_ls):
                        return {"env": env, "session_minutes": 60, "boot": B.DEFAULT_BOOT, "kit_ls": kit_ls}[name]
                args = B.boot_args(Cfg(), 2, "srv", "s")
                with self.subTest(env=env, kit_ls=kit_ls):
                    self.assertEqual(B.nocs_wanted(Cfg()), nocs)
                    base = kit_ls or os.path.join(L.kit_root(), "ls")
                    if kit_ls:
                        self.assertEqual(args.count("--game-a"), 1)
                        self.assertEqual(args[args.index("--game-a") + 1], os.path.join(kit_ls, "lane2-A"))
                    else:
                        self.assertNotIn("--game-a", args)
                    if nocs or kit_ls:
                        self.assertEqual(args.count("--game-b"), 1, args)
                        self.assertEqual(args[args.index("--game-b") + 1],
                                         os.path.join(base, "lane2-B" + ("-nocs" if nocs else "")))
                        self.assertEqual(args[args.index("--game-b") + 1], B.game_b_folder(Cfg(), 2))
                    else:
                        self.assertNotIn("--game-b", args)
                    # (lane_pair packs into game_a_folder/game_b_folder: the same folders the boot names)
                    self.assertEqual(B.game_a_folder(Cfg(), 2), os.path.join(base, "lane2-A"))
                    self.assertEqual(B.game_b_folder(Cfg(), 2), os.path.join(base, "lane2-B" + ("-nocs" if nocs else "")))

HOOK_TESTS = 'import pytest\n\ndef test_hooks(pair):\n    pair.act("A", "frob 3")\n    pair.expect_log("A", r"fake hook: frob 3 on A", max_frames=30)\n    st = pair.state("B")\n    assert any(a.get("name") == "HookActor_B" for a in st["world"]["actors"]), st["world"]\n    assert st.get("hooked") == "shared-1"\n    r = pair.call("A", "ping_hook")\n    assert r.get("pong") is True\n    pair.press("A", ["ZR"], frames=2)\n    pair.expect_log("A", r"fake hook: pressed ZR", max_frames=30)\n\n    import playtest_client as pc\n    with pytest.raises(pc.BridgeError):           # (a plain warp: the boss intro event makes it a timeout)\n        pair.warp_both("BossStage_Test")\n    st = pair.warp_both("BossStage_Test", arrive_in_event=True)\n    assert st["A"]["scene"] == st["B"]["scene"] == "BossStage_Test"\n    assert any("answered timeout in the arrival event" in n for n in pair.notes), pair.notes\n    pair.act("A", "place 0 0 0")\n    pair.call("A", "move", yaw=90, strength=1.0, frames=30)\n    assert pair.state("A")["pos"][0] == 1.0, pair.state("A")["pos"]      # (move_step: the wall at x 1.0)\n    with pytest.raises(pc.BridgeError):           # (a timeout with NO event is not an arrival: review-c123-8)\n        pair.warp_both("NoEventStage_Test", arrive_in_event=True)\n    a_scene, a_frame = pair.state("A")["scene"], pair.state("A")["frame"]\n    st = pair.warp_one("B", "KakarikoVillage_Child")      # (one game; the other stepped the same frames)\n    assert st["scene"] == "KakarikoVillage_Child" and pair.state("A")["scene"] == a_scene\n    assert pair.state("A")["frame"] > a_frame              # (A ran the frames B\'s warp took)\n'
HOOK_MODULE = 'def setup(game):\n    game.hook_seen = []\n\ndef lane(fl):\n    fl.g["A"].shared = fl.g["B"].shared = {"n": 1}\n\ndef command(game, m):\n    if m.get("cmd") == "ping_hook":\n        return {"ok": True, "pong": True}\n    if m.get("cmd") == "warp" and m.get("scene") in ("BossStage_Test", "NoEventStage_Test"):\n        game.run(40)\n        game.scene = m["scene"]                 # (there, but the bridge says timeout: an intro event, or not)\n        return {"ok": False, "error": "timeout", "message": "still in an event"}\n    return None\n\ndef move_step(game, pos):\n    if game.scene == "BossStage_Test" and pos[0] > 1.0:\n        return [1.0, pos[1], pos[2]]\n    return None\n\ndef after(game, m, r):\n    if m.get("cmd") == "state":\n        r["hooked"] = "shared-%d" % game.shared["n"]\n\ndef press(game, buttons):\n    if "ZR" in buttons:\n        game.say("fake hook: pressed ZR")\n        return True\n    return False\n\ndef act(game, words):\n    if words[0] == "frob":\n        game.say("fake hook: frob %s on %s" % (words[1], game.tag))\n        return True\n    return False\n\ndef actors(game):\n    return [{"id": 99, "name": "HookActor_%s" % game.tag, "kind": "enemy", "pos": [0.0, 0.0, 0.0]}]\n\ndef state(game, st):\n    if game.scene == "BossStage_Test":\n        st["event"] = True                      # (its intro event runs)\n'


PACK_MAKER = """import os

def make(out, ctx):
    mode = os.environ.get("BT_PACK_MODE", "ok")
    if mode == "boom":
        raise RuntimeError("no such texture")
    for n, t in (("map-arrow.png", "new arrow"), ("heart-0.png", "new heart")):
        with open(os.path.join(out, n), "w") as f:
            f.write(t)
    ctx.say("selftest pack made in %s (lane %d)" % (out, ctx.lane))
    rel = "../escape.png" if mode == "badrel" else "coop_hud/map-arrow.png"
    return {rel: os.path.join(out, "map-arrow.png"), "coop_hud/heart-0.png": os.path.join(out, "heart-0.png")}
"""

PACK_TESTS = """import os, pytest

def _hud(pair, x):
    return os.path.join(pair.games[x]["folder"], "mods", "contents", "0400486024DEC000", "coop-puppet", "coop_hud")

@pytest.mark.needs_pack("sel")
def test_pack_is_in(pair):
    for x in ("A", "B"):
        assert open(os.path.join(_hud(pair, x), "map-arrow.png")).read() == "new arrow"
        assert open(os.path.join(_hud(pair, x), "heart-0.png")).read() == "new heart"
        assert open(os.path.join(_hud(pair, x), "font-regular.otf")).read() == "font"   # (untouched)

def test_plain(pair):
    pass
"""


SOLO_TESTS = '''import solo

@solo.MARK
def test_alone(pair):
    with pair.setup():
        solo.prove(pair)
    assert set(pair.c) == {"A"}
    pair.step_both(30)
    pair.press("A", ["A"], frames=4)

def test_plain(pair):
    pass
'''


class SoloBoot(unittest.TestCase):
    """--solo (solo.py): game A alone with co-op idle; needs_solo tests run only there, every other test is
    deselected there (needs_pair); the idle line is the setup proof."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.dir, self.out = os.path.join(self.tmp, "t"), os.path.join(self.tmp, "o")
        os.makedirs(self.dir)
        with open(os.path.join(self.dir, "conftest.py"), "w", encoding="utf-8") as f:
            f.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(self.dir, "test_solo.py"), "w", encoding="utf-8") as f:
            f.write(SOLO_TESTS)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_(self, extra=(), env=None):
        return pytest_run([".", "--fake", "--out", self.out, "-q", "-p", "no:cacheprovider"] + list(extra),
                          cwd=self.dir, env=env or {})

    def test_solo_runs_only_the_solo_tests(self):
        p = self.run_(["--solo"])
        s = summary(self.out)
        self.assertEqual(results(s), {"test_alone": "PASS"}, p.stdout[-3000:] + p.stderr[-2000:])
        self.assertEqual([d.get("needs_pair") for d in s["deselected"]], [True])
        self.assertIn("deselected: needs_pair (a --solo run)", p.stdout)
        self.assertTrue(s["identity"]["solo"])

    def test_without_solo_the_solo_test_is_deselected(self):
        p = self.run_()
        s = summary(self.out)
        self.assertEqual(results(s), {"test_plain": "PASS"}, p.stdout[-2000:])
        self.assertEqual([d.get("needs_solo") for d in s["deselected"]], [True])

    def test_a_session_line_is_setup_fail(self):
        p = self.run_(["--solo"], env={"BT_FAKE_SOLO_LOG": "coop: on, server 127.0.0.1:27530, name 'A'"})
        s = summary(self.out)
        self.assertEqual(results(s), {"test_alone": "SETUP-FAIL"}, p.stdout[-2000:])
        self.assertIn("not co-op idle", s["tests"][0]["why"])

    def test_solo_with_the_nocs_switch_is_refused(self):
        p = self.run_(["--solo", "--env", "B:COOP_TEST_NO_CHARACTER_SELECT=1"])
        self.assertEqual(p.returncode, 4, p.stdout[-1000:] + p.stderr[-1000:])


SAVE_TESTS = '''import os
import pytest
import save_flags as SF

def flag(x):
    p = os.path.join(os.environ["BT_T_OUT"], "lane1", "fake", "lane1-" + x, "autotest-save", "slot_00", "progress.sav")
    return SF.get(SF.read_file(p), 0, 0x6b093b51)

@pytest.mark.needs_save("boss")
def test_save_is_in(pair):
    assert flag("A") == 0 and flag("B") == 0

def test_plain(pair):
    pass
'''
SAVE_PROFILE = 'FLAGS = ["bool:0x6b093b51=0", "enum:0x7d776b61=0xb5df43cb"]  # (Gohma_DefeatBoss, quest step)\n'


class SaveProfile(unittest.TestCase):
    """--save NAME (testsave.py): FLAGS set in BOTH games' autotest-save before the boot, the baseline back after; a
    profile left by a run that died is undone at the next boot; needs_save deselects."""

    def setUp(self):
        sys.path.insert(0, HERE)
        from test_save_flags import make_save
        self.tmp = tempfile.mkdtemp()
        self.dir, self.out = os.path.join(self.tmp, "t"), os.path.join(self.tmp, "o")
        self.saves, self.tpl = os.path.join(self.tmp, "saves"), os.path.join(self.tmp, "tpl")
        self.base = bytes(make_save({0: [(0x6b093b51, 1)], 6: [(0x7d776b61, 0x11111111)]}))
        for d in (self.dir, self.saves, os.path.join(self.tpl, "slot_00"), os.path.join(self.tpl, "slot_01")):
            os.makedirs(d)
        for s in ("slot_00", "slot_01"):
            with open(os.path.join(self.tpl, s, "progress.sav"), "wb") as f:
                f.write(self.base)
        with open(os.path.join(self.dir, "conftest.py"), "w", encoding="utf-8") as f:
            f.write("import sys\nsys.path.insert(0, %r)\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n"
                    % (INGAME, os.path.dirname(INGAME)))
        with open(os.path.join(self.dir, "test_save.py"), "w", encoding="utf-8") as f:
            f.write(SAVE_TESTS)
        with open(os.path.join(self.saves, "boss.py"), "w", encoding="utf-8") as f:
            f.write(SAVE_PROFILE)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def game(self, x):
        return os.path.join(self.out, "lane1", "fake", "lane1-%s" % x)

    def run_(self, extra=()):
        return pytest_run([".", "--fake", "--out", self.out, "-q", "-p", "no:cacheprovider"] + list(extra),
                          cwd=self.dir, env={"BT_SAVES_DIR": self.saves, "BT_FAKE_SAVE_DIR": self.tpl,
                                             "BT_T_OUT": self.out})

    def assert_as_before(self):
        import testsave
        for x in ("A", "B"):
            for s in ("slot_00", "slot_01"):
                with open(os.path.join(self.game(x), "autotest-save", s, "progress.sav"), "rb") as f:
                    self.assertEqual(f.read(), self.base, (x, s))
            self.assertFalse(os.path.exists(os.path.join(self.game(x), testsave.MANIFEST)), x)
            self.assertFalse(os.path.exists(os.path.join(self.game(x), testsave.KEPT)), x)

    def test_save_in_for_the_run_and_out_after(self):
        p = self.run_(["--save", "boss"])
        s = summary(self.out)
        self.assertEqual(results(s), {"test_save_is_in": "PASS", "test_plain": "PASS"}, p.stdout[-3000:] + p.stderr[-2000:])
        self.assertEqual(s["identity"]["save"]["name"], "boss")
        self.assertEqual(sorted(s["identity"]["save"]["sha256"]), ["lane1-A", "lane1-B"])
        self.assertEqual(len(s["identity"]["save"]["sha256"]["lane1-A"]), 2)
        self.assert_as_before()

    def test_without_save_the_test_is_deselected(self):
        p = self.run_()
        s = summary(self.out)
        self.assertEqual(results(s), {"test_plain": "PASS"}, p.stdout[-2000:])
        self.assertEqual([d.get("needs_save") for d in s["deselected"]], ["boss"])
        self.assertIn("deselected: needs_save boss", p.stdout)

    def test_a_flag_not_in_the_save_or_no_profile_is_setup_fail_lane_unchanged(self):
        with open(os.path.join(self.saves, "bad.py"), "w", encoding="utf-8") as f:
            f.write('FLAGS = ["bool:0x6b093b51=0", "bool:0x12345678=1"]\n')
        for name, why in (("bad", "not in this save"), ("none", "no ")):
            p = self.run_(["--save", name])
            s = summary(self.out)
            self.assertEqual(set(results(s).values()), {"SETUP-FAIL"}, p.stdout[-2000:])
            self.assertIn(why, " ".join(r["why"] for r in s["tests"]))
            self.assert_as_before()

    def test_a_dead_runs_profile_is_undone_at_the_next_boot(self):
        import testsave
        g = self.game("A")
        shutil.copytree(self.tpl, os.path.join(g, "autotest-save"))
        testsave.put_in([g], "boss", testsave.load("boss", self.saves), say=lambda m: None)
        self.assertNotEqual(open(os.path.join(g, "autotest-save", "slot_00", "progress.sav"), "rb").read(), self.base)
        self.run_()                                         # (no --save: still undone first)
        self.assert_as_before()
        testsave.undo(g)                                    # (again: nothing left, no error)


class PackFiles(unittest.TestCase):
    """--pack NAME (testpack.py): a maker's files go into BOTH games' co-op pack before the boot and come out after;
    a replaced file is put back; a pack left by a run that died is undone at the next boot; needs_pack deselects."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.dir, self.out = os.path.join(self.tmp, "t"), os.path.join(self.tmp, "o")
        self.packs, self.tpl = os.path.join(self.tmp, "packs"), os.path.join(self.tmp, "tpl")
        for d in (self.dir, self.packs, os.path.join(self.tpl, "coop_hud")):
            os.makedirs(d)
        with open(os.path.join(self.dir, "conftest.py"), "w", encoding="utf-8") as f:
            f.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(self.dir, "test_pack.py"), "w", encoding="utf-8") as f:
            f.write(PACK_TESTS)
        with open(os.path.join(self.packs, "sel.py"), "w", encoding="utf-8") as f:
            f.write(PACK_MAKER)
        for n, t in (("heart-0.png", "old heart"), ("font-regular.otf", "font")):
            with open(os.path.join(self.tpl, "coop_hud", n), "w") as f:
                f.write(t)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def hud(self, x):
        return os.path.join(self.out, "lane1", "fake", "lane1-%s" % x, P.__dict__.get("PACK_REL", "") or
                            os.path.join("mods", "contents", "0400486024DEC000", "coop-puppet"), "coop_hud")

    def run_(self, extra=(), mode="ok"):
        return pytest_run([".", "--fake", "--out", self.out, "-q", "-p", "no:cacheprovider"] + list(extra),
                          cwd=self.dir, env={"BT_PACKS_DIR": self.packs, "BT_FAKE_PACK_DIR": self.tpl,
                                             "BT_PACK_MODE": mode})

    def assert_as_before(self):
        for x in ("A", "B"):
            g = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(self.hud(x))))))
            self.assertEqual(open(os.path.join(self.hud(x), "heart-0.png")).read(), "old heart", x)
            self.assertFalse(os.path.exists(os.path.join(self.hud(x), "map-arrow.png")), x)
            self.assertFalse(os.path.exists(os.path.join(g, "coop-test-pack.json")), x)
            self.assertFalse(os.path.exists(os.path.join(g, "coop-test-pack-kept")), x)

    def test_undo_removes_only_the_folders_it_made(self):
        """review-c123-9 11:36 nit b: the new folders put_in made go again once empty; a folder that was there
        before stays, even when empty."""
        import testpack
        g = os.path.join(self.tmp, "g")
        pack = os.path.join(g, testpack.PACK_REL)
        os.makedirs(os.path.join(pack, "was_empty"))
        src = os.path.join(self.tmp, "f.bin")
        with open(src, "w") as f:
            f.write("x")
        testpack.put_in([g], {"p": {"new/sub/a.bin": src, "was_empty/b.bin": src}}, say=lambda m: None)
        self.assertTrue(os.path.isfile(os.path.join(pack, "new", "sub", "a.bin")))
        testpack.undo(g, say=lambda m: None)
        self.assertFalse(os.path.exists(os.path.join(pack, "new")))
        self.assertTrue(os.path.isdir(os.path.join(pack, "was_empty")))

    def test_pack_rel_is_hs_pack_dir(self):
        import testpack
        sys.path.insert(0, os.path.join(os.path.dirname(HERE), "..", "hookshot"))
        import hs
        self.assertEqual(testpack.PACK_REL, hs.PACK_DIR)

    def test_pack_in_for_the_run_and_out_after(self):
        p = self.run_(["--pack", "sel"])
        s = summary(self.out)
        self.assertEqual(results(s), {"test_pack_is_in": "PASS", "test_plain": "PASS"}, p.stdout[-3000:] + p.stderr[-2000:])
        import hashlib
        self.assertEqual(s["identity"]["pack"], {"sel": {
            "coop_hud/heart-0.png": hashlib.sha256(b"new heart").hexdigest(),
            "coop_hud/map-arrow.png": hashlib.sha256(b"new arrow").hexdigest()}})
        self.assertIsNone(s["pack_out_errors"])
        self.assert_as_before()

    def test_without_pack_the_test_is_deselected(self):
        p = self.run_()
        s = summary(self.out)
        self.assertEqual(results(s), {"test_plain": "PASS"})
        self.assertEqual([d["needs_pack"] for d in s["deselected"]], [["sel"]])
        self.assertIn("deselected: needs_pack sel", p.stdout)
        self.assertEqual(s["identity"]["pack"], {})

    def test_a_pack_left_by_a_dead_run_is_undone_at_the_next_boot(self):
        import testpack
        g = {x: os.path.join(self.out, "lane1", "fake", "lane1-%s" % x) for x in ("A", "B")}
        made = {"sel": {"coop_hud/map-arrow.png": os.path.join(self.tmp, "arrow"),
                        "coop_hud/heart-0.png": os.path.join(self.tmp, "heart")}}
        for f, t in (("arrow", "new arrow"), ("heart", "new heart")):
            with open(os.path.join(self.tmp, f), "w") as fh:
                fh.write(t)
        for x in g:
            shutil.copytree(self.tpl, os.path.join(g[x], testpack.PACK_REL))
        testpack.put_in(list(g.values()), made, say=lambda m: None)      # (a run that died here: never taken out)
        self.assertEqual(open(os.path.join(self.hud("A"), "heart-0.png")).read(), "new heart")
        p = self.run_()                                                  # (the next run, no --pack)
        self.assertEqual(results(summary(self.out)), {"test_plain": "PASS"}, p.stdout[-2000:])
        self.assert_as_before()

    def test_a_failing_maker_is_setup_fail_and_leaves_the_lane_as_it_was(self):
        for mode, word in (("boom", "make failed: RuntimeError: no such texture"), ("badrel", "not a path under")):
            shutil.rmtree(self.out, ignore_errors=True)
            p = self.run_(["--pack", "sel"], mode=mode)
            s = summary(self.out)
            self.assertEqual(set(results(s).values()), {"SETUP-FAIL"}, (mode, p.stdout[-2000:]))
            self.assertIn(word, s["tests"][0]["why"], mode)
            self.assert_as_before()

    def test_unknown_pack_is_setup_fail(self):
        p = self.run_(["--pack", "nope"])
        s = summary(self.out)
        self.assertEqual(set(results(s).values()), {"SETUP-FAIL"}, p.stdout[-2000:])
        self.assertIn("--pack nope: no ", s["tests"][0]["why"])

    def test_pack_check_catches_a_changed_file(self):
        import testpack
        g = os.path.join(self.tmp, "g")
        shutil.copytree(self.tpl, os.path.join(g, testpack.PACK_REL))
        src = os.path.join(self.tmp, "src.png")
        with open(src, "w") as f:
            f.write("x")
        real_copy = shutil.copyfile
        try:
            shutil.copyfile = lambda a, b: open(b, "w").write("not x")   # (a copy that went wrong)
            with self.assertRaises(testpack.PackError):
                testpack.put_in([g], {"sel": {"coop_hud/x.png": src}}, say=lambda m: None)
        finally:
            shutil.copyfile = real_copy
        self.assertTrue(testpack.undo(g, say=lambda m: None))
        self.assertFalse(os.path.exists(os.path.join(g, testpack.PACK_REL, "coop_hud", "x.png")))


class FakeHooks(unittest.TestCase):
    """A row port's fake reactions live in ingame/fakes/<name>.py (fakegame.py hooks), never in fakegame.py itself."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        d, f = os.path.join(self.tmp, "t"), os.path.join(self.tmp, "fakes")
        os.makedirs(d)
        os.makedirs(f)
        with open(os.path.join(d, "conftest.py"), "w", encoding="utf-8") as fh:
            fh.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(d, "test_hooks.py"), "w", encoding="utf-8") as fh:
            fh.write(HOOK_TESTS)
        with open(os.path.join(f, "myrow.py"), "w", encoding="utf-8") as fh:
            fh.write(HOOK_MODULE)
        with open(os.path.join(f, "_helper.py"), "w", encoding="utf-8") as fh:
            fh.write("raise RuntimeError('a _ module is not a hook module')\n")
        self.dir, self.fakes = d, f

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_every_hook(self):
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-p", "no:cacheprovider"], cwd=self.dir,
                       env={"BT_FAKE_FAKES_DIR": self.fakes})
        self.assertEqual(results(summary(out)), {"test_hooks": "PASS"}, p.stdout[-2000:])

    def test_without_the_module_the_test_fails(self):
        os.remove(os.path.join(self.fakes, "myrow.py"))
        out = os.path.join(self.tmp, "o")
        pytest_run([".", "--fake", "--no-rerun", "--out", out, "-q", "-p", "no:cacheprovider"], cwd=self.dir,
                   env={"BT_FAKE_FAKES_DIR": self.fakes})
        self.assertNotEqual(results(summary(out))["test_hooks"], "PASS")

    def test_repo_fakes_folder_loads(self):
        sys.path.insert(0, INGAME)
        import fakegame
        for m in fakegame.load_fakes():          # (every port's module imports without error)
            self.assertTrue(m.__name__.startswith("fakes_"))


STOP_TESTS = (
    "import os\n\n"
    "def test_1_writes_the_stop(pair):\n"
    "    pair.step_both(5)\n"
    "    if os.environ.get('STOP_LINE'):\n"
    "        with open(os.environ['BT_STOP_FILE'], 'w', encoding='utf-8') as f:\n"
    "            f.write(os.environ['STOP_LINE'] + '\\n')\n\n"
    "def test_2_after(pair):\n    pair.step_both(5)\n\n"
    "def test_3_after(pair):\n    pair.step_both(5)\n")


class MemwatchStop(unittest.TestCase):
    """B #141 17:5x (songs-frogs-175889ac booted the lane pair again at 17:51 after the memwatch STOP and the games'
    close at 17:50): a memory STOP-OFFLINE-QUEUE ends the run (SETUP-FAIL memwatch-stop, then NOT-RUN, the lane closed),
    a lane's games closed from outside do the same, and a run never boots its lane twice."""

    MEM = "preflight-b2-3 memwatch 17:50:03 UTC: free commit under 4 GB for 30 s"

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, True)
        d = os.path.join(self.tmp, "t")
        os.makedirs(d)
        with open(os.path.join(d, "conftest.py"), "w", encoding="utf-8") as fh:
            fh.write("import sys\nsys.path.insert(0, %r)\npytest_plugins = ['bt_plugin']\n" % INGAME)
        with open(os.path.join(d, "test_stop.py"), "w", encoding="utf-8") as fh:
            fh.write(STOP_TESTS)
        self.dir, self.stop = d, os.path.join(self.tmp, "STOP-OFFLINE-QUEUE")

    def run_tests(self, line=None, before=None):
        if before is not None:
            with open(self.stop, "w", encoding="utf-8") as f:
                f.write(before + "\n")
        out = os.path.join(self.tmp, "o")
        env = {"BT_STOP_FILE": self.stop}
        if line:
            env["STOP_LINE"] = line
        p = pytest_run([".", "--fake", "--no-rerun", "--out", out, "-q", "-p", "no:cacheprovider"], cwd=self.dir,
                       env=env)
        return summary(out), p

    def test_a_memory_stop_during_the_run_ends_it(self):
        s, p = self.run_tests(line=self.MEM)
        r = results(s)
        self.assertEqual(r, {"test_1_writes_the_stop": "PASS", "test_2_after": "SETUP-FAIL",
                             "test_3_after": "NOT-RUN"}, p.stdout[-2000:])
        row = next(t for t in s["tests"] if t["test"].endswith("test_2_after"))
        self.assertIn("memwatch-stop: " + self.MEM, row["why"])
        self.assertTrue(s["stopped"].startswith("memwatch-stop"), s["stopped"])
        self.assertTrue(s["lane_closed"], s)          # (the lane's session torn down at once)

    def test_a_memory_stop_before_the_run_boots_nothing(self):
        s, p = self.run_tests(before=self.MEM)
        r = results(s)
        self.assertEqual(r["test_1_writes_the_stop"], "SETUP-FAIL", p.stdout[-2000:])
        self.assertEqual({r["test_2_after"], r["test_3_after"]}, {"NOT-RUN"})
        self.assertFalse(os.path.isdir(os.path.join(self.tmp, "o", "fake")), "the fake lane was booted")

    def test_a_capitalised_memory_stop_counts_too(self):
        """offline-queue.ps1:207's -match ignores case, so the pytest side must too (review-c123-13 18:03)."""
        s, p = self.run_tests(line="Memwatch: Free Commit under 4 GB")
        self.assertEqual(results(s)["test_2_after"], "SETUP-FAIL", p.stdout[-2000:])

    def test_another_stop_lets_the_run_go_on(self):
        s, p = self.run_tests(line="stop asked by hand (runner exit)")
        self.assertEqual(set(results(s).values()), {"PASS"}, p.stdout[-2000:])

    def test_no_second_boot_in_one_run(self):
        import bt_plugin
        from unittest import mock
        cfg = type("C", (), {})()
        with mock.patch.dict(os.environ, {"BT_STOP_FILE": self.stop}):
            bt_plugin._one_boot(cfg, 2)
            with self.assertRaisesRegex(P.SetupFail, r"lane2: no second boot in one run"):
                bt_plugin._one_boot(cfg, 2)

    def test_games_closed_from_outside_not_a_crash(self):
        import bt_plugin
        sess = os.path.join(self.tmp, "session")
        os.makedirs(sess)
        log = os.path.join(sess, "game-out-B.txt")
        with open(log, "w", encoding="utf-8") as f:
            f.write("coop: fine\n")
        with open(os.path.join(sess, "pids.json"), "w", encoding="utf-8") as f:
            json.dump({"games": {"A": 11, "B": 22}, "server": 33}, f)
        with open(os.path.join(sess, "session.json"), "w", encoding="utf-8") as f:
            json.dump({"started": 0, "games": {"B": {"log": log}}}, f)
        self.assertIsNone(bt_plugin.games_closed(sess, alive=lambda pid: True))
        self.assertRegex(bt_plugin.games_closed(sess, alive=lambda pid: pid != 22) or "",
                         r"^games-closed: game B \(pid 22\)")
        with open(log, "a", encoding="utf-8") as f:
            f.write("CRASH: exception 0xc0000005\n")        # (a crash stays the crash handling's: FAIL)
        self.assertIsNone(bt_plugin.games_closed(sess, alive=lambda pid: pid != 22))

class ReplyWait(unittest.TestCase):
    """boss-respawn-bridge-e3e6e253 CAUSE 2: a call sent with the 0.2 s left of a spent deadline timed the socket out,
    the client closed it, the game ran free mid-arrival and every later recovery SETUP-FAILed ('teleport still in
    progress'). Now: never sent short (TestTimeout naming it, nothing sent), a long step gets its frames' wait, a lost
    reply re-holds the game at once, and a warp met by Longshot's 8 s teleport gap waits it out and asks once more."""

    class Clock:
        t = 0.0

        def __call__(self):
            return self.t

    class Scripted:
        """A client: warps answer from `warps` in turn; state says KokiriForest_Child in play; step advances the clock."""

        def __init__(self, clock, warps=()):
            self.clock, self.warps, self.calls, self.last_frame = clock, list(warps), [], 100

        def request(self, cmd, reply_timeout=None, check=True, **args):
            self.calls.append((cmd, reply_timeout, args))
            if cmd == "step":
                self.clock.t += 0.5
                self.last_frame += int(args.get("frames", 1))
                return {"ok": True, "frame": self.last_frame}
            if cmd == "warp":
                r = self.warps.pop(0)
                if check and not r.get("ok"):
                    raise P.pc.BridgeError(r)
                return r
            return {"ok": True, "frame": self.last_frame, "scene": "KokiriForest_Child", "loading": False,
                    "event": False, "not_ready": None}

    def make(self, budget, warps=()):
        clock = self.Clock()
        pair = P.Pair.__new__(P.Pair)
        pair.c = {"A": self.Scripted(clock, warps)}
        pair.log, pair.shots, pair.notes = {}, [], []
        pair.deadline = P.Deadline(budget, clock=clock)
        return pair, clock

    def test_a_call_is_never_sent_short(self):
        pair, clock = self.make(1.0)
        with self.assertRaisesRegex(P.TestTimeout, r"state not sent \(1\.0 s left, its reply needs 2\.0 s; the game "
                                                   r"stays held\)"):
            pair.state("A")
        self.assertEqual(pair.c["A"].calls, [])            # (nothing went out: the connection and the hold are kept)

    def test_a_long_step_gets_its_frames_wait(self):
        pair, clock = self.make(300)
        pair.call("A", "step", frames=1200)
        wait = pair.c["A"].calls[0][1]
        self.assertGreaterEqual(wait, P.REPLY_MIN_S + 1200 / P.CLIENT_FPS)   # 62 s (was capped at 60: a step of 1200
        self.assertLessEqual(wait, 300)                                        # frames at 20 fps timed out)

    def test_a_step_its_deadline_cannot_carry_is_not_sent(self):
        pair, clock = self.make(30)
        with self.assertRaisesRegex(P.TestTimeout, r"step not sent"):
            pair.call("A", "step", frames=1200)
        self.assertEqual(pair.c["A"].calls, [])

    def test_a_warp_is_never_sent_short_of_its_own_timeout(self):
        pair, clock = self.make(2.5, warps=[{"ok": True}])
        with self.assertRaisesRegex(P.TestTimeout, r"warp not sent"):
            pair.warp_one("A", "KakarikoVillage_Child")
        self.assertEqual(pair.c["A"].calls, [])

    def test_a_teleport_gap_is_waited_out_and_asked_once_more(self):
        busy = {"ok": False, "error": "failed", "message": "Longshot's teleport: another teleport is still in progress"}
        pair, clock = self.make(120, warps=[busy, {"ok": True, "arrived": True}])
        pair.warp_one("A", "KakarikoVillage_Child")
        self.assertEqual([c for c, _, _ in pair.c["A"].calls].count("warp"), 2)
        self.assertGreaterEqual(clock.t, P.Pair.TELEPORT_GAP_S)
        self.assertTrue(any("the gap waited out" in n for n in pair.notes), pair.notes)

    def test_a_second_teleport_gap_raises(self):
        busy = {"ok": False, "error": "failed", "message": "another teleport is still in progress"}
        pair, clock = self.make(120, warps=[busy, busy])
        with self.assertRaisesRegex(P.pc.BridgeError, r"still in progress"):
            pair.warp_one("A", "KakarikoVillage_Child")

    def test_a_lost_reply_holds_the_game_again(self):
        """A real fake lane: the reply of one state is lost (socket timeout), the client closes, the fake game runs
        free; Pair re-holds it at once (a reconnect holds), noted, and the error goes on."""
        import socket
        import fakegame
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        lane = fakegame.FakeLane(tmp)
        self.addCleanup(lane.close)
        pair = P.Pair(lane.games(), out_dir=tmp)
        self.addCleanup(pair.close)
        pair.begin(60)
        pair.state("A")
        self.assertTrue(lane.g["A"].paused)
        client = pair.c["A"]
        real = client._send
        def lost(cmd, wait, args):
            if cmd == "state":
                raise socket.timeout("timed out")
            return real(cmd, wait, args)
        client._send = lost
        with self.assertRaises(OSError):
            pair.state("A")
        client._send = real
        self.assertTrue(any("A: held again after state: TimeoutError" in n for n in pair.notes), pair.notes)
        self.assertTrue(client.held)
        self.assertTrue(lane.g["A"].paused)


class OcarinaReady(unittest.TestCase):
    """Pair.need_ocarina + Pair.ocarina_out (songs-frogs-733c4d8f / -58f13b22 SETUP-FAIL, probe-ocarina-2f14b333): the
    re-equip after a load first; then D-pad Left's free-Ocarina line, the first-use box closed with B, the plays line."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def lane(self, late):
        import fakegame
        from unittest import mock
        with mock.patch.dict(os.environ, {"BT_FAKE_OCARINA_LATE": str(late)}):
            lane = fakegame.FakeLane(self.tmp)
        self.addCleanup(lane.close)
        pair = P.Pair(lane.games(), out_dir=self.tmp)
        self.addCleanup(pair.close)
        pair.begin(60)
        return pair

    def test_a_press_before_the_re_equip_takes_nothing_out(self):
        pair = self.lane(200)
        self.assertFalse(pair.ocarina_ready("B"))
        pair.press("B", ["LEFT"], frames=12)
        pair.step_both(40)
        self.assertIsNone(pair.log["B"].find(r"ocarina probe: our Link plays the ocarina", pos=0))  # (the 733c4d8f fail)

    def test_need_ocarina_steps_to_the_re_equip(self):
        pair = self.lane(200)
        pair.need_ocarina("B")
        self.assertTrue(pair.ocarina_ready("B"))
        pair.press("B", ["LEFT"], frames=12)
        pair.step_both(40)
        self.assertTrue(pair.log["B"].find(P.OCARINA_FREE, pos=0))

    def test_the_old_set_up_never_sees_the_plays_line_behind_the_first_use_box(self):
        """songs-frogs-733c4d8f / -58f13b22: LEFT, 240 frames, 'plays the ocarina' wanted: the box is up, so never."""
        pair = self.lane(0)
        pair.need_ocarina("B")
        pair.press("B", ["LEFT"], frames=12)
        pair.step_both(240)
        self.assertTrue(pair.log["B"].find(P.OCARINA_FREE, pos=0))
        self.assertIsNone(pair.log["B"].find(P.OCARINA_PLAYS, pos=0))

    def test_ocarina_out_closes_the_first_use_box_with_b_then_plays(self):
        pair = self.lane(200)
        self.assertTrue(pair.ocarina_out("B"))
        self.assertTrue(any("first-use 'Ocarina Audio Input' box up: closed with B" in n for n in pair.notes), pair.notes)
        pair.press("B", ["X"], frames=4)              # (Link plays: a note key now sends its note)
        pair.step_both(10)
        self.assertTrue(pair.log["B"].find(r"ocarina note 16", pos=0))

    def test_ocarina_out_again_has_no_box_and_presses_no_b(self):
        pair = self.lane(0)
        pair.ocarina_out("B")
        pair.press("B", ["B"], frames=8)              # (away)
        pair.step_both(60)
        pair.notes.clear()
        self.assertTrue(pair.ocarina_out("B"))
        self.assertEqual([n for n in pair.notes if "first-use" in n], [])

    def test_a_box_b_does_not_close_is_named_never_passed(self):
        """The plays line must come after the B press (review-c123-13 17:47): a box B leaves up raises."""
        from unittest import mock
        with mock.patch.dict(os.environ, {"BT_FAKE_OCARINA_BOX_STUCK": "B"}):
            pair = self.lane(0)
            with self.assertRaisesRegex(AssertionError, r"B: 'ocarina probe: our Link plays the ocarina' after B closed"):
                pair.ocarina_out("B")

    def test_ocarina_out_without_the_probe_switch_is_setup_fail_before_any_press(self):
        """tb-pilot-f9f3b9c2: no LICHII_COOP_OCARINA_PROBE=1 on the boot, so no game logs OCARINA_PLAYS: SetupFail at
        once, naming the switch; no D-pad press is sent."""
        pair = self.lane(0)
        pair.has_switch = lambda want: False
        at = pair.log["B"].mark()
        with self.assertRaisesRegex(P.SetupFail, r"B: ocarina_out needs LICHII_COOP_OCARINA_PROBE=1"):
            pair.ocarina_out("B")
        self.assertIsNone(pair.log["B"].find(P.OCARINA_FREE, pos=at))

    def test_ocarina_out_asks_for_the_probe_on_its_own_game(self):
        pair = self.lane(0)
        asked = []
        pair.has_switch = lambda want: asked.append(want) or True
        self.assertTrue(pair.ocarina_out("B"))
        self.assertEqual(asked, ["B:LICHII_COOP_OCARINA_PROBE=1"])

    def test_boot_switch_check_reads_the_boot_header_and_env(self):
        import bt_plugin

        class Cfg:
            def __init__(self, env, boot=bt_plugin.DEFAULT_BOOT):
                self.o = {"env": env, "boot": boot}

            def getoption(self, k):
                return self.o[k]
        self.assertFalse(bt_plugin.boot_switch_check(Cfg([]))("B:LICHII_COOP_OCARINA_PROBE=1"))
        self.assertTrue(bt_plugin.boot_switch_check(Cfg(["LICHII_COOP_OCARINA_PROBE=1"]))("B:LICHII_COOP_OCARINA_PROBE=1"))
        self.assertFalse(bt_plugin.boot_switch_check(Cfg(["A:LICHII_COOP_OCARINA_PROBE=1"]))("B:LICHII_COOP_OCARINA_PROBE=1"))
        # the default boot's own header (live-kakariko-child.A.txt '#! switches LICHII_COOP_CHEATS=1') counts too
        self.assertTrue(bt_plugin.boot_switch_check(Cfg([]))("B:LICHII_COOP_CHEATS=1"))

    def test_ocarina_out_with_nothing_on_the_d_pad_names_it(self):
        pair = self.lane(5000)
        with self.assertRaisesRegex(AssertionError, r"B: the ocarina back on the D-pad"):
            pair.ocarina_out("B")

    def test_a_warp_needs_a_new_re_equip(self):
        pair = self.lane(200)
        pair.need_ocarina("B")
        pair.warp_one("B", "ZoraRiver_Child")
        self.assertFalse(pair.ocarina_ready("B"))     # (the equip line before the load no longer counts)
        pair.need_ocarina("B")
        self.assertTrue(pair.ocarina_ready("B"))

    def test_no_re_equip_names_it(self):
        pair = self.lane(5000)
        with self.assertRaisesRegex(AssertionError, r"B: the ocarina back on the D-pad after the load.*not after 600"):
            pair.need_ocarina("B")

    def test_the_ocarina_tests_pass_on_a_late_re_equip(self):
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--no-rerun", "--out", out, "-q", "-p", "no:cacheprovider",
                        "-k", "ocarina or frog or epona_seen",
                        "--env", "LICHII_COOP_OCARINA_PROBE=1"],   # (test_ocarina_notes needs it: pair.OCARINA_PROBE)
                       env={"BT_FAKE_OCARINA_LATE": "200"})
        r = results(summary(out))
        self.assertTrue(r, p.stdout[-2000:])
        for name, res in r.items():
            self.assertIn(res, ("PASS", "NO-REF", "SKIP"), (name, res, p.stdout[-2000:]))


class WarpPlayUi(unittest.TestCase):
    """A warp returns only once the game that warped shows its play UI up again (crawl-337-12: pause-warp-34950797, B's
    + right after warp_both was refused in its arrival tail; pause-warp-826f66cb, 300 frames later it paused)."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def lane(self, **env):
        import fakegame
        from unittest import mock
        with mock.patch.dict(os.environ, env):
            lane = fakegame.FakeLane(self.tmp)
        self.addCleanup(lane.close)
        pair = P.Pair(lane.games(), out_dir=self.tmp)
        self.addCleanup(pair.close)
        pair.begin(120)
        return pair

    def up_lines(self, pair, x):
        return [ln for ln in pair.log[x].since(0) if "the game's play UI is up" in ln]

    def test_warp_both_returns_with_each_play_ui_up(self):
        pair = self.lane(BT_FAKE_UI_LATE="150")
        pair.warp_both("KakarikoVillage_Child")
        for x in ("A", "B"):
            self.assertEqual(len(self.up_lines(pair, x)), 1, x)
            self.assertTrue(any(n.startswith("%s: warp KakarikoVillage_Child: play UI up again after" % x)
                                for n in pair.notes), pair.notes)

    def test_the_test_s_own_log_start_stays(self):
        pair = self.lane()
        pos = pair.log["A"].pos
        pair.warp_both("KakarikoVillage_Child")
        self.assertEqual(pair.log["A"].pos, pos)      # (expect_log still reads from the test's start)
        self.assertIsNotNone(pair.log["A"].find(r"scene load ended"))

    def test_a_play_ui_never_up_is_setup_fail_naming_the_game(self):
        pair = self.lane(BT_FAKE_UI_NEVER="B")
        with self.assertRaisesRegex(P.SetupFail, r"^B: warp KakarikoVillage_Child: the game's play UI not up %d"
                                    % P.PLAY_UI_FRAMES):
            pair.warp_both("KakarikoVillage_Child")
        self.assertEqual(len(self.up_lines(pair, "A")), 1)

    def test_arrive_in_event_has_no_play_ui_wait(self):
        # (row-215-confirm-4, probe-intro-53d40ab3-2: a boss stage's intro holds the play UI down after the bridge's ok;
        # arrive_in_event=True leaves the game in its event, never a SETUP-FAIL on the UI)
        pair = self.lane(BT_FAKE_UI_NEVER="A")
        pair.warp_one("A", "KakarikoVillage_Child", arrive_in_event=True)
        self.assertIn("A: warp KakarikoVillage_Child: arrive_in_event, no play UI wait (the arrival's event holds it "
                      "down)", pair.notes)
        with self.assertRaisesRegex(P.SetupFail, r"^A: warp KakarikoVillage_Child: the game's play UI not up"):
            pair.warp_one("A", "KakarikoVillage_Child")      # (free play: the wait stays)

    def test_no_play_ui_line_is_no_wait(self):
        pair = self.lane()
        before = pair.c["A"].last_frame
        pair._until_play_ui("A", "Nowhere", pair.log["A"].size())
        self.assertEqual(pair.c["A"].last_frame, before)



class BootPlayUi(unittest.TestCase):
    """'In play' for a set-up also needs each game's play UI not down (Pair.ready; pause-press-0121): gate-pause-309d7180,
    S 309d7180c, A's boot left its play UI down (game-out-A.txt :4323 down, :5052 up) after the bridge said in play;
    test_pause's + came in between, A never paused. BT_FAKE_BOOT_UI_DOWN=A: the fake's A the same, + refused until up."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def lane(self, **env):
        import fakegame
        from unittest import mock
        with mock.patch.dict(os.environ, env):
            lane = fakegame.FakeLane(self.tmp)
        self.addCleanup(lane.close)
        pair = P.Pair(lane.games(), out_dir=self.tmp)
        self.addCleanup(pair.close)
        pair.begin(120)
        return pair

    def test_until_in_play_waits_for_the_play_ui_and_says_so(self):
        pair = self.lane(BT_FAKE_BOOT_UI_DOWN="A", BT_FAKE_BOOT_UI_FRAMES="150")
        self.assertEqual(pair.play_ui("A"), "down")
        self.assertTrue(pair.in_play(pair.state("A")))      # (the bridge's state alone: in play, the gate's A)
        self.assertFalse(pair.ready("A"))
        pair.until_in_play("both", max_frames=P.READY_FRAMES)
        self.assertEqual(pair.play_ui("A"), "up")
        self.assertIsNone(pair.play_ui("B"))                # (no line: nothing waited for)
        said = [n for n in pair.notes if n.startswith("A: in play with its play UI down: waited ")]
        self.assertEqual(len(said), 1, pair.notes)
        self.assertFalse(any(n.startswith("B: in play with its play UI down") for n in pair.notes), pair.notes)

    def test_boot_ready_waits_for_the_play_ui(self):
        pair = self.lane(BT_FAKE_BOOT_UI_DOWN="A", BT_FAKE_BOOT_UI_FRAMES="150")
        pair.boot_ready()
        self.assertEqual(pair.play_ui("A"), "up")
        pair.press("A", ["PLUS"], frames=4)
        pair.step_both(10)
        self.assertIsNotNone(pair.state("A").get("not_ready"))     # (paused: + taken once the UI was up)

    def test_play_ui_never_up_names_it_in_the_fail(self):
        pair = self.lane(BT_FAKE_BOOT_UI_DOWN="A", BT_FAKE_BOOT_UI_FRAMES="100000")
        with self.assertRaisesRegex(AssertionError, r"A: scene=\S+ loading=\S+ event=\S+ not_ready=None play_ui=down"):
            pair.until_in_play("both", max_frames=60)

    def test_play_ui_reads_on_and_starts_again_on_a_new_log(self):
        pair = self.lane()
        self.assertIsNone(pair.play_ui("A"))
        game_log = pair.log["A"].path
        with open(game_log, "a", encoding="utf-8") as f:
            f.write("[hos x] coop: native ui: the game's play UI is down (a scene load or the title): no screen\n")
            f.write("[hos x] coop: native ui: the game's play UI is u")      # (half a line: not read yet)
        self.assertEqual(pair.play_ui("A"), "down")
        with open(game_log, "a", encoding="utf-8") as f:
            f.write("p (patch 0018's HUD screen ran since the load)\n")
        self.assertEqual(pair.play_ui("A"), "up")
        pair.log["A"] = P.Log(game_log)                     # (Pair.rejoin's new Log: read again from 0)
        self.assertEqual(pair.play_ui("A"), "up")

    def test_suite_test_pause_passes_with_a_s_play_ui_down_after_the_boot(self):
        """The fake suite's test_pause with A's boot play UI down (refusing +): PASS or NO-REF, and the boot proof's
        or the set-up's note says the wait. Before the fix: FAIL 'both games paused (no fresh Link sample)', the gate's."""
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        out = os.path.join(tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-k", "test_pause", "--no-smoke-gate", "--no-rerun"],
                       env={"BT_FAKE_BOOT_UI_DOWN": "A", "BT_FAKE_BOOT_UI_FRAMES": "1200"})
        rows = [r for r in summary(out)["tests"] if r["test"].split("::")[-1] == "test_pause"]
        self.assertEqual(len(rows), 1, p.stdout[-3000:])
        self.assertIn(rows[0]["result"], ("PASS", "NO-REF"), (rows[0], p.stdout[-3000:]))
        proof = (summary(out).get("boot_proof") or {}).get("lane1") or ""
        self.assertIn("A: in play with its play UI down: waited ", proof)    # (the boot proof's wait, said)
        self.assertNotIn("B: in play with its play UI down", proof)

    def test_suite_test_pause_presses_again_after_a_plus_that_went_into_an_event(self):
        """pause-close-0121 (rc4 smoke: B's + landed as the Kakariko soldier's talk event began, the game ignored it,
        test_pause FAILed twice): the fake's B ignores its first + and runs a 90-frame event (BT_FAKE_PAUSE_EVENT=B).
        test_pause waits for B in play again, presses again: PASS or NO-REF, the note names the second try. Before the
        fix: FAIL 'both games in the pause menu' (one + per game, never checked)."""
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        out = os.path.join(tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-k", "test_pause", "--no-smoke-gate", "--no-rerun"],
                       env={"BT_FAKE_PAUSE_EVENT": "B"})
        rows = [r for r in summary(out)["tests"] if r["test"].split("::")[-1] == "test_pause"]
        self.assertEqual(len(rows), 1, p.stdout[-3000:])
        self.assertIn(rows[0]["result"], ("PASS", "NO-REF"), (rows[0], p.stdout[-3000:]))
        notes = rows[0]["notes"]
        self.assertTrue(any(n.startswith("B: try 1's + went into an event or a load") for n in notes), notes)
        self.assertIn("B: the menu came up on try 2", notes)
        self.assertFalse(any(n.startswith("A: try") for n in notes), notes)   # (A's first + opened its menu)

    def test_suite_test_pause_waits_out_an_event_past_ready_frames(self):
        """smoke-pause-wait-0121 (rc8 smoke: B's soldier event outlasted the 300-frame in-play wait, FAIL 'B in play
        before its + (try 2): not after 300 frames'): the fake's B event runs 600 frames (BT_FAKE_PAUSE_EVENT_FRAMES).
        test_pause waits on by the event rule and presses again: PASS or NO-REF, the wait is noted. Before the fix:
        FAIL at 300 frames."""
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        out = os.path.join(tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-k", "test_pause", "--no-smoke-gate", "--no-rerun"],
                       env={"BT_FAKE_PAUSE_EVENT": "B", "BT_FAKE_PAUSE_EVENT_FRAMES": "600"})
        rows = [r for r in summary(out)["tests"] if r["test"].split("::")[-1] == "test_pause"]
        self.assertEqual(len(rows), 1, p.stdout[-3000:])
        self.assertIn(rows[0]["result"], ("PASS", "NO-REF"), (rows[0], p.stdout[-3000:]))
        notes = rows[0]["notes"]
        self.assertTrue(any(n.startswith("B: in an event past 300 frames before its + (try 2)") for n in notes), notes)
        self.assertIn("B: the menu came up on try 2", notes)
        self.assertFalse(any(n.startswith("A: ") and "event" in n for n in notes), notes)

    def test_an_event_wait_in_a_set_up_grows_its_limit_and_the_test_deadline(self):
        """smoke-pause-wait-0121 (B #192, related case: test_pause's set-up wait): the event rule inside Pair.setup.
        B's event runs 600 frames, one wall second per 10-frame step (60 s: past SETUP_LIMIT_S 30). The set-up ends
        normally, its note names the growth, the test's deadline grew too. Before: SetupFail 'set-up took 60.0 s'."""
        from unittest import mock
        env = {"BT_FAKE_PAUSE_EVENT": "B", "BT_FAKE_PAUSE_EVENT_FRAMES": "600"}
        patch = mock.patch.dict(os.environ, env)      # (the fake reads these at the press, not at its start)
        patch.start()
        self.addCleanup(patch.stop)
        clock = SetupLimit.Clock()
        pair = self.lane(**env)
        pair.until_in_play("both", max_frames=P.READY_FRAMES)
        pair.press("B", ["PLUS"], frames=4)                       # (the fake's B: an event begins, + ignored)
        self.assertTrue(pair.state("B").get("event"))
        step = pair.step_both

        def timed(n):
            clock.t += n / 10.0
            return step(n)
        pair.step_both = timed
        pair.deadline = P.Deadline(50, clock=clock)            # (50 s: the 60 s event must grow it too)
        end0 = pair.deadline.end
        with pair.setup():
            pair.until_in_play("both before", max_frames=P.READY_FRAMES, event_frames=1800, cap=end0 + 240)
        self.assertEqual(pair.event_growth.get("games"), ["B"])
        self.assertTrue(any(n.startswith("set-up 6") and "grown for an event" in n for n in pair.notes), pair.notes)
        self.assertGreater(pair.deadline.end, end0)
        self.assertLessEqual(pair.deadline.end, end0 + 240 + 1e-6)

    def test_warp_without_the_ui_wait_leaves_the_case_and_until_in_play_waits(self):
        """pause-press-0121-3 (B #158: force the case, do not wait for luck): warp_one(ui_wait=False) returns with A in
        play and its play UI down (the fake's warp: down, up BT_FAKE_UI_LATE frames later); until_in_play then waits
        and says so. The default warp_one still waits for the play UI (crawl-337-12)."""
        pair = self.lane(BT_FAKE_UI_LATE="60")
        pair.until_in_play("both", max_frames=P.READY_FRAMES)
        pair.warp_one("A", "KakarikoVillage_Child", "Kakariko_WellSide", ui_wait=False)
        self.assertEqual(pair.play_ui("A"), "down")
        self.assertTrue(pair.in_play(pair.state("A")))
        pair.until_in_play("both", max_frames=P.READY_FRAMES)
        self.assertEqual(pair.play_ui("A"), "up")
        self.assertTrue(any(n.startswith("A: in play with its play UI down: waited ") for n in pair.notes), pair.notes)
        pair.warp_one("A", "KakarikoVillage_Child", "Kakariko_WellSide")
        self.assertEqual(pair.play_ui("A"), "up")

    def test_suite_forced_case_test_passes(self):
        """The fake suite's test_pause_after_play_ui_down: PASS, its set-up note names the hit, the wait is noted."""
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        out = os.path.join(tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-k", "test_pause_after_play_ui_down", "--no-smoke-gate",
                        "--no-rerun"], env={"BT_FAKE_UI_LATE": "60"})
        rows = [r for r in summary(out)["tests"] if r["test"].split("::")[-1] == "test_pause_after_play_ui_down"]
        self.assertEqual(len(rows), 1, p.stdout[-3000:])
        self.assertEqual(rows[0]["result"], "PASS", (rows[0], p.stdout[-3000:]))
        notes = " | ".join(rows[0].get("notes") or [])
        self.assertIn("forced case hit: A in play at frame ", notes)
        self.assertIn("A: in play with its play UI down: waited ", notes)


class SetupLimit(unittest.TestCase):
    """Pair.setup's 30 s limit holds for the calls inside it (review-c123-6 point 2): a hung bridge in a set-up is a
    SETUP-FAIL at the limit, not a FAIL at the test's budget. A fake clock: no real waiting."""

    class Clock:
        t = 0.0

        def __call__(self):
            return self.t

    class HungClient:
        def __init__(self, clock):
            self.clock, self.waits, self.last_frame = clock, [], 0

        def request(self, cmd, reply_timeout=None, **args):
            self.waits.append(reply_timeout)
            self.clock.t += reply_timeout       # waits its whole reply time, then no answer
            raise TimeoutError("no reply to %s in %.1f s" % (cmd, reply_timeout))

        def close(self):
            pass

    def make(self, budget):
        clock = self.Clock()
        pair = P.Pair.__new__(P.Pair)
        pair.c = {"A": self.HungClient(clock)}
        pair.log, pair.shots, pair.notes = {}, [], []
        pair.deadline = P.Deadline(budget, clock=clock)
        return pair, clock

    def test_hung_call_stops_at_the_limit(self):
        pair, clock = self.make(240)
        with self.assertRaises(P.SetupFail) as cm:
            with pair.setup():
                pair.state("A")
        self.assertLessEqual(pair.c["A"].waits[0], P.SETUP_LIMIT_S)
        # (+ the re-hold after the lost reply, at most REPLY_MIN_S: no game runs free; on a hung bridge it fails too)
        self.assertLessEqual(clock.t, P.SETUP_LIMIT_S + P.REPLY_MIN_S)
        self.assertEqual(pair.c["A"].waits[1:], [P.REPLY_MIN_S])
        self.assertTrue(any("NOT held again" in n for n in pair.notes), pair.notes)
        self.assertIn("TimeoutError", str(cm.exception))
        self.assertEqual(pair.deadline.left(), 240 - clock.t)      # the test's own deadline is back after it

    def test_many_slow_calls_stop_at_the_limit(self):
        pair, clock = self.make(240)
        def slow(cmd, reply_timeout=None, **a):
            clock.t += 7.0
            return {"ok": True}
        pair.c["A"].request = slow
        with self.assertRaises(P.SetupFail) as cm:
            with pair.setup():
                while True:
                    pair.state("A")
        self.assertIn("timeout after 30 s", str(cm.exception))
        self.assertLessEqual(clock.t, P.SETUP_LIMIT_S + 7.0)

    def test_hung_warp_stops_at_the_limit(self):
        """warp_both's own bridge call (not Pair.call) keeps its reply wait inside the deadline (review-c123-8)."""
        pair, clock = self.make(240)
        with self.assertRaises(P.SetupFail):
            with pair.setup():
                pair.warp_both("PhantomGanonStage", arrive_in_event=True)
        # (the warp's own allowance on top of the 30 s, SETUP_WARP_S; + the re-hold, as above)
        self.assertLessEqual(clock.t, P.SETUP_LIMIT_S + P.SETUP_WARP_S + P.REPLY_MIN_S)
        self.assertTrue(all(w <= P.SETUP_LIMIT_S + P.SETUP_WARP_S for w in pair.c["A"].waits), pair.c["A"].waits)

    def test_short_test_budget_wins(self):
        pair, clock = self.make(10)
        with self.assertRaises(P.SetupFail):
            with pair.setup():
                pair.state("A")
        self.assertLessEqual(pair.c["A"].waits[0], 10)


class SetupWarp(unittest.TestCase):
    """A warp inside a set-up adds SETUP_WARP_S to its 30 s (tb-gate-look-f9f3b9c2-2 SETUP-FAIL: warp_both in a set-up,
    warp_one(A) ~16 s, then step_other(B) needed 14.5 s with 13.5 s left; 12+ tests warp in their set-up). The 30 s
    still bounds everything that is not a warp, and the test's own deadline caps it all. Fake clock, RecoverOnState's
    fake bridge (a warp costs warp_s of the clock): no real waiting."""

    def make(self, budget, warp_s, step_s=0.0):
        clock = RecoverOnState.Clock()
        pair = P.Pair.__new__(P.Pair)
        pair.c = {x: RecoverOnState.SlowWarp(clock, scene="KakarikoVillage_Child", warp_s=warp_s) for x in "AB"}
        pair.log, pair.shots, pair.notes = {}, [], []
        pair.deadline = P.Deadline(budget, clock=clock)
        return pair, clock

    def test_a_measured_two_game_warp_in_a_set_up_passes(self):
        pair, clock = self.make(420, warp_s=15.5)
        with pair.setup():
            pair.warp_both("KokiriForest_Child", "FrontDekuTree")
            pair.step_both(30)
        self.assertGreater(clock.t, P.SETUP_LIMIT_S)               # (the VOIDed set-up: more than 30 s, and it passes)
        self.assertTrue(any("incl 2 warp(s)" in n for n in pair.notes), pair.notes)
        self.assertEqual(pair.deadline.left(), 420 - clock.t)      # the test's own deadline is back after it

    def test_twice_the_measured_warp_in_a_set_up_still_passes(self):
        pair, clock = self.make(420, warp_s=P.WARP_PAIR_MEASURED_S)    # (the margin: each game as slow as two)
        with pair.setup():
            pair.warp_both("KokiriForest_Child", "FrontDekuTree")
        self.assertLessEqual(clock.t, P.SETUP_LIMIT_S + 2 * P.SETUP_WARP_S)

    def test_the_30_s_still_bounds_what_is_not_a_warp(self):
        pair, clock = self.make(420, warp_s=1.0)
        with self.assertRaises(P.SetupFail) as cm:
            with pair.setup():
                pair.warp_one("A", "KokiriForest_Child")
                while True:                                        # a set-up that hangs after its warp
                    pair.call("A", "step", frames=100)            # (1 s of the fake clock each)
        self.assertIn("timeout", str(cm.exception))
        self.assertLessEqual(clock.t, P.SETUP_LIMIT_S + P.SETUP_WARP_S + 1.0)

    def test_no_warp_no_extra_time(self):
        pair, clock = self.make(420, warp_s=0)
        with self.assertRaises(P.SetupFail):
            with pair.setup():
                while True:
                    pair.call("A", "step", frames=100)
        self.assertLessEqual(clock.t, P.SETUP_LIMIT_S + 1.0)

    def test_the_tests_deadline_caps_the_warp_allowance(self):
        pair, clock = self.make(40, warp_s=15.5)
        with self.assertRaises(P.SetupFail):
            with pair.setup():
                pair.warp_both("KokiriForest_Child")
                pair.warp_both("KakarikoVillage_Child")
        self.assertLessEqual(clock.t, 40 + P.REPLY_MIN_S)

    def test_a_warp_outside_a_set_up_changes_no_deadline(self):
        pair, clock = self.make(420, warp_s=15.5)
        end = pair.deadline.end
        pair.warp_both("KokiriForest_Child")
        self.assertEqual(pair.deadline.end, end)


class RecoverOnState(unittest.TestCase):
    """The lane's recovery (Pair.recover) waits on game state, bounded per warp it needs: a warp takes the game's wall
    time (party-hud-bridge-6947aa3d: warp_both 26.9-31.0 s, 3 recoveries SETUP-FAIL at the old fixed 30 s). Fake
    clock and a fake bridge whose warp costs WARP_S of wall time: no real waiting."""

    class Clock:
        t = 0.0

        def __call__(self):
            return self.t

    class SlowWarp:
        """One game: in `scene`, in play. warp costs `warp_s` s of the clock and `warp_frames` frames; `hang` = the
        warp never answers (waits its whole reply time). load_frames > 0: the warp answers 'timeout' (an
        arrive_in_event warp) with the game still loading for that many frames, then in the scene in an event."""

        def __init__(self, clock, scene, warp_s, warp_frames=150, hang=False, load_frames=0):
            self.clock, self.scene, self.warp_s, self.hang = clock, scene, warp_s, hang
            self.warp_frames, self.load_frames = warp_frames, load_frames
            self.frame, self.last_frame, self.loading_until, self.event = 0, 0, 0, False
            self.waits = []

        def st(self):
            return {"scene": self.scene, "loading": self.frame < self.loading_until, "event": self.event,
                    "not_ready": None}

        def request(self, cmd, reply_timeout=None, check=True, **a):
            self.waits.append(reply_timeout)
            if cmd == "warp":
                if self.hang:
                    self.clock.t += reply_timeout
                    raise TimeoutError("timed out")
                self.clock.t += min(self.warp_s, a["timeout"])
                self.frame += self.warp_frames
                self.last_frame = self.frame
                self.scene = a["scene"]
                if self.load_frames:
                    self.loading_until, self.event = self.frame + self.load_frames, True
                    return {"ok": False, "error": "timeout", "message": "held", "frame": self.frame}
                return {"ok": True, "arrived": True, "frame": self.frame, "state": self.st()}
            if cmd == "step":
                self.frame += a["frames"]
                self.clock.t += 0.01 * a["frames"]
            self.last_frame = self.frame
            return dict(self.st(), ok=True, frame=self.frame)

        def close(self):
            pass

    BOOT = "KakarikoVillage_Child"
    WARP_S = 15.5        # one game's warp: the worst measured warp_both (31.0 s, test_warp r3) over two games

    def make(self, budget, **games):
        clock = self.Clock()
        pair = P.Pair.__new__(P.Pair)
        pair.c = {x: self.SlowWarp(clock, **kw) for x, kw in games.items()}
        pair.log, pair.shots, pair.notes = {}, [], []
        pair.deadline = P.Deadline(budget, clock=clock)
        return pair, clock

    def test_two_measured_warps_recover(self):
        """Both games in the save's scene (after a title test): two 15.5 s warps = 31 s, over the old 30 s limit."""
        import bt_plugin
        pair, clock = self.make(bt_plugin.RECOVER_S + 5, A=dict(scene="Graveyard_Child", warp_s=self.WARP_S),
                                B=dict(scene="Graveyard_Child", warp_s=self.WARP_S))
        st = pair.recover(self.BOOT)
        self.assertTrue(all(s["scene"] == self.BOOT for s in st.values()), st)
        self.assertGreater(clock.t, P.SETUP_LIMIT_S)         # (the run that failed 3/3: more than 30 s, and it passes)
        self.assertTrue(any("2 warps" in n for n in pair.notes), pair.notes)
        self.assertEqual(pair.c["A"].frame, pair.c["B"].frame)   # (the other game is stepped to the same frames)

    def test_twice_the_measured_warp_still_recovers(self):
        """The margin: one game's warp as long as the worst two-game warp measured (31 s each)."""
        import bt_plugin
        pair, clock = self.make(bt_plugin.RECOVER_S + 5, A=dict(scene="Graveyard_Child", warp_s=31.0),
                                B=dict(scene="Graveyard_Child", warp_s=31.0))
        pair.recover(self.BOOT)
        self.assertLessEqual(clock.t, bt_plugin.RECOVER_S)

    def test_a_hung_warp_is_setup_fail_inside_the_bound(self):
        import bt_plugin
        pair, clock = self.make(bt_plugin.RECOVER_S + 5, A=dict(scene="Graveyard_Child", warp_s=0, hang=True),
                                B=dict(scene=self.BOOT, warp_s=0))
        with self.assertRaisesRegex(P.SetupFail, r"^boot: TimeoutError"):
            pair.recover(self.BOOT)
        self.assertLessEqual(clock.t, P.RECOVER_BASE_S + P.RECOVER_WARP_S)   # (one game away: one warp's bound)
        self.assertTrue(all(w <= P.RECOVER_BASE_S + P.RECOVER_WARP_S for w in pair.c["A"].waits), pair.c["A"].waits)
        self.assertEqual(pair.deadline.seconds, bt_plugin.RECOVER_S + 5)    # (the outer deadline is back)

    def test_nothing_away_is_bounded_like_a_set_up(self):
        pair, clock = self.make(240, A=dict(scene=self.BOOT, warp_s=0, hang=True), B=dict(scene=self.BOOT, warp_s=0))
        pair.recover(self.BOOT)                               # (no warp asked: the hung warp is never called)
        self.assertTrue(any("bound 30 s, 0 warps" in n for n in pair.notes), pair.notes)

    def test_recover_s_covers_both_warps(self):
        import bt_plugin
        self.assertGreaterEqual(bt_plugin.RECOVER_S, P.RECOVER_BASE_S + 2 * P.WARP_PAIR_MEASURED_S)
        self.assertLessEqual(bt_plugin.RECOVER_S, bt_plugin.BOOT_READY_S)  # (never more than the boot proof's own)

    def test_arrive_in_event_still_loading_is_stepped_to_the_arrival(self):
        """The bridge's ARRIVE_IN_EVENT_WAIT is over while the game still loads (a warp is longer than 12 s under
        load): stepped until in the scene, not loading, in the event; was one read, raised at once."""
        pair, clock = self.make(120, A=dict(scene=self.BOOT, warp_s=12, load_frames=200),
                                B=dict(scene=self.BOOT, warp_s=12, load_frames=200))
        st = pair.warp_both("PhantomGanonStage", arrive_in_event=True)
        self.assertTrue(all(s["scene"] == "PhantomGanonStage" and s["event"] and not s["loading"]
                            for s in st.values()), st)
        self.assertEqual(pair.c["A"].frame, pair.c["B"].frame)

    def test_arrive_in_event_never_arriving_raises(self):
        pair, clock = self.make(600, A=dict(scene=self.BOOT, warp_s=12, load_frames=10 ** 6),
                                B=dict(scene=self.BOOT, warp_s=12))
        with self.assertRaisesRegex(P.pc.BridgeError, r"^timeout: held; then \d+ frames: A: scene=PhantomGanonStage"):
            pair.warp_one("A", "PhantomGanonStage", arrive_in_event=True)


class RecoveryCascade(unittest.TestCase):
    """crawl-337-11 (tb-pilot-f9f3b9c2: test_ocarina_notes SETUP-FAIL, then all 26 later tests SETUP-FAIL 'recovery
    after the test before: boot: TestTimeout: timeout after 28 s: state not sent', notes []): (1) a timeout keeps its
    reason and names each game's state; (2) a game left waiting for input (a pause page) is relaunched once by the
    recovery; (3) a relaunch that fails loses the lane, and every later test SETUP-FAILs at once with the notes kept."""

    BOOT = RecoverOnState.BOOT

    class Stuck(RecoverOnState.SlowWarp):
        """A game left on a pause page: never in play by stepping (not_ready, as the real bridge's paused game)."""

        def __init__(self, clock, scene, stuck=False, step_s=0.0):
            super().__init__(clock, scene, warp_s=0)
            self.stuck, self.step_s = stuck, step_s

        def request(self, cmd, reply_timeout=None, check=True, **a):
            if cmd == "step":
                self.clock.t += self.step_s            # (a slow step: the next state read finds < REPLY_MIN_S left)
            return super().request(cmd, reply_timeout=reply_timeout, check=check, **a)

        def st(self):
            return dict(super().st(), not_ready="no fresh Link sample (fake: pause page)" if self.stuck else None)

    def make(self, budget, stuck="B", step_s=0.0):
        clock = RecoverOnState.Clock()
        pair = P.Pair.__new__(P.Pair)
        pair.c = {x: self.Stuck(clock, self.BOOT, stuck=x in stuck, step_s=step_s) for x in "AB"}
        pair.log, pair.shots, pair.notes = {}, [], []
        pair.deadline = P.Deadline(budget, clock=clock)
        return pair, clock

    def test_a_spent_deadline_keeps_its_reason_and_names_each_game(self):
        # (each game's 10-frame step costs 0.8 s: 5.0 -> 3.4 -> A 2.6 -> B 1.8 s left, under a state read's REPLY_MIN_S
        # 2.0, so the deadline ends in a 'state not sent', the real runs' case; the old why_not read hit the same)
        pair, clock = self.make(5.0, step_s=0.7)
        with self.assertRaises(P.TestTimeout) as cm:
            pair.until_in_play("both games in play", max_frames=10 ** 6)
        msg = str(cm.exception)
        self.assertTrue(msg.startswith("timeout after 5 s: state not sent"), msg)
        self.assertIn("B: scene=%s loading=False event=False not_ready=no fresh Link sample (fake: pause page)"
                      % self.BOOT, msg)
        self.assertIn("A: scene=%s" % self.BOOT, msg)
        self.assertEqual(pair.deadline.seconds, 5.0)                   # (the test's deadline is back)

    def test_a_game_on_a_pause_page_is_relaunched_once(self):
        import bt_plugin
        pair, clock = self.make(P.Pair.RECOVER_RELAUNCH_S + 5)
        asked = []

        def rejoin(x):
            asked.append(x)
            clock.t += 100                                             # (a relaunch's wall time, inside its bound)
            pair.c[x].stuck = False
        pair.rejoin = rejoin
        st = pair.recover(self.BOOT)
        self.assertEqual(asked, ["B"])                                 # (only the stuck game, once)
        self.assertTrue(all(pair.in_play(s) for s in st.values()), st)
        self.assertTrue(any(n.startswith("recovery: B stuck (B: scene=") and n.endswith("): relaunched")
                            and "pause page" in n for n in pair.notes), pair.notes)
        self.assertLessEqual(clock.t, P.Pair.RECOVER_RELAUNCH_S)
        self.assertGreater(P.Pair.RECOVER_RELAUNCH_S, bt_plugin.RECOVER_S + 2 * (P.Pair.REJOIN_QUIT_S + P.Pair.REJOIN_BOOT_S))

    def test_a_failed_relaunch_loses_the_lane_with_its_reason(self):
        pair, clock = self.make(P.Pair.RECOVER_RELAUNCH_S + 5)
        # (no live.py session: Pair.rejoin's own SetupFail, as on the fake lane)
        with self.assertRaises(P.LaneLost) as cm:
            pair.recover(self.BOOT)
        msg = str(cm.exception)
        self.assertIn("relaunch of B (stuck: B: scene=", msg)
        self.assertIn("pause page", msg)
        self.assertNotIn("relaunch of A", msg)
        self.assertTrue(any("relaunch failed" in n for n in pair.notes), pair.notes)
        self.assertTrue(any(n.startswith("recovery: stepped part failed: ") for n in pair.notes), pair.notes)

    def test_the_in_game_host_is_never_relaunched(self):
        """A host-in-game boot (bt_plugin HOST_IN_GAME_BOOTS): A hosts the session, so its relaunch would end B's
        session and boot_ready would still read both in play (review-c123-15 22:37): LaneLost, rejoin never asked."""
        pair, clock = self.make(P.Pair.RECOVER_RELAUNCH_S + 5, stuck="A")
        pair.no_relaunch = {"A": "A hosts the session in game"}
        asked = []
        pair.rejoin = lambda x: asked.append(x)
        with self.assertRaises(P.LaneLost) as cm:
            pair.recover(self.BOOT)
        self.assertEqual(asked, [])
        self.assertIn("A stuck (A: scene=", str(cm.exception))
        self.assertIn("not relaunched: A hosts the session in game", str(cm.exception))

    def test_backstop_is_above_every_budget_and_skips_the_recovery(self):
        """pytest-timeout (thread method: ends the worker) must never fire before a test's own budget: it times the
        function only (the recovery is in the pair fixture) and each test's is its budget + BACKSTOP_MARGIN_S."""
        import configparser
        import pytest
        import bt_plugin
        ini = configparser.ConfigParser()
        ini.read(os.path.join(INGAME, "pytest.ini"))
        self.assertEqual(ini["pytest"]["timeout_func_only"].strip(), "true")
        floor = float(ini["pytest"]["timeout"])

        class Item:
            def __init__(self, budget=None):
                self.marks = {"budget": pytest.mark.budget(budget).mark} if budget else {}

            def get_closest_marker(self, name):
                return self.marks.get(name)

            def add_marker(self, m):
                self.marks[m.mark.name] = m.mark

        class Config:
            def getini(self, name):
                return str(floor)

        items = [Item(3000), Item(2400), Item(), Item(90)]
        bt_plugin._backstop(Config(), items)
        got = [it.marks["timeout"].args[0] for it in items]
        self.assertEqual(got, [3000 + bt_plugin.BACKSTOP_MARGIN_S, 2400 + bt_plugin.BACKSTOP_MARGIN_S, floor, floor])
        self.assertGreaterEqual(bt_plugin.BACKSTOP_MARGIN_S, 60)

    def test_suite_lane_lost_once_then_every_later_test_at_once(self):
        """The fake lane: B's pause page never closes after test_pause (BT_FAKE_PAUSE_STUCK=B). test_pause FAILs, the
        next test's recovery cannot relaunch B on the fake lane (no live.py): SETUP-FAIL naming B's state, with its
        notes; every later test SETUP-FAILs 'lane lost after <that test>' without another recovery."""
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        out = os.path.join(tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-m", "smoke", "--repeat", "2", "--no-smoke-gate",
                        "--no-rerun"], env={"BT_FAKE_PAUSE_STUCK": "B"})
        rows = summary(out)["tests"]
        names = [r["test"].split("::")[-1] for r in rows]
        i = next(k for k, n in enumerate(names) if n.startswith("test_pause"))
        self.assertEqual(rows[i]["result"], "FAIL", p.stdout[-3000:])
        later = rows[i + 1:]
        self.assertGreaterEqual(len(later), 2, names)
        first = later[0]
        self.assertEqual(first["result"], "SETUP-FAIL", first)
        self.assertIn("recovery after the test before:", first["why"])
        self.assertIn("not_ready=no fresh Link sample", first["why"])
        self.assertIn("relaunch of B", first["why"])
        self.assertTrue(any("relaunch failed" in n for n in first["notes"]), first)
        lost_after = names[i + 1]
        for r in later[1:]:
            self.assertEqual(r["result"], "SETUP-FAIL", r)
            self.assertIn("lane lost after %s: " % lost_after, r["why"])
            self.assertLess(r["seconds"], 5, r)


class LaneCheck(unittest.TestCase):
    def make(self, root, x, dll=b"module", patches="patches=abc", server=None, **over):
        d = os.path.join(root, "lane1-%s" % x)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "hookshot_coop.dll"), "wb") as f:
            f.write(dll)
        with open(os.path.join(d, "coop-built-from.txt"), "w", encoding="utf-8") as f:
            f.write("commit=1\n%s\n" % patches)
        fields = {"server": server, "dll_sha256": hashlib.sha256(dll).hexdigest().upper(), "commit": "ae97cc772",
                  "patches_line_sha256": hashlib.sha256(patches.encode()).hexdigest().upper()}
        fields.update(over)
        with open(os.path.join(d, "lane-server.txt"), "w", encoding="utf-8") as f:
            f.write("".join("%s=%s\n" % kv for kv in fields.items()))

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.server = os.path.join(self.tmp, "coop_server.exe")
        open(self.server, "w").close()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_good_lane(self):
        for x in "AB":
            self.make(self.tmp, x, server=self.server)
        self.assertEqual(P.lane_check(self.tmp, 1)["commit"], "ae97cc772")

    def test_module_changed_after_install(self):
        for x in "AB":
            self.make(self.tmp, x, server=self.server)
        with open(os.path.join(self.tmp, "lane1-B", "hookshot_coop.dll"), "wb") as f:
            f.write(b"other")
        with self.assertRaisesRegex(P.SetupFail, "lane1-B hookshot_coop.dll .* is not lane-server.txt's"):
            P.lane_check(self.tmp, 1)

    def test_game_rebuilt_after_install(self):
        self.make(self.tmp, "A", server=self.server)
        self.make(self.tmp, "B", server=self.server, patches="patches=new",
                  patches_line_sha256=hashlib.sha256(b"patches=abc").hexdigest().upper())
        with self.assertRaisesRegex(P.SetupFail, "game patches line"):
            P.lane_check(self.tmp, 1)

    def test_no_server(self):
        for x in "AB":
            self.make(self.tmp, x, server=os.path.join(self.tmp, "gone.exe"))
        with self.assertRaisesRegex(P.SetupFail, "no server"):
            P.lane_check(self.tmp, 1)

    def test_kept_difficulty_left_by_an_earlier_run(self):
        """A game folder with a coop-difficulty.ini (a kept difficulty, read once at game start, offered to every
        automatic session; lane1-A/lane2-A 2026-11-26 kept Custom hp=300, B #148): lane_check names it (the boot puts
        it aside: lane_files.py, B #149 tunic-look-0121), and kept_difficulty, the check after the boot
        (bt_plugin._lane_files_proof), still SETUP-FAILs on it."""
        for x in "AB":
            self.make(self.tmp, x, server=self.server)
        f = os.path.join(self.tmp, "lane1-A", "coop-difficulty.ini")
        with open(f, "w", encoding="utf-8") as fh:
            fh.write("# kept\nauto = 0\npreset = custom\nhp = 300\n")
        info = P.lane_check(self.tmp, 1)
        self.assertIn("coop-difficulty.ini present", info["lane_files"]["A"])
        self.assertNotIn("coop-difficulty.ini present", info["lane_files"]["B"])
        with self.assertRaisesRegex(P.SetupFail, r"lane1-A.coop-difficulty\.ini holds a kept difficulty from an "
                                                 r"earlier run \(auto = 0 preset = custom hp = 300\)"):
            P.kept_difficulty(os.path.dirname(f))
        os.remove(f)
        self.assertEqual(P.lane_check(self.tmp, 1)["commit"], "ae97cc772")

    def test_not_installed(self):
        with self.assertRaisesRegex(P.SetupFail, "not installed by lane-game-for"):
            P.lane_check(self.tmp, 1)

    # lane<N>-B-nocs (lanes.py nocs): game B without Character Select
    def nocs_lane(self, exefs="exefs=contents/0400486024DEC000/coop-puppet/exefs/E0.ips:aa;list=none", **over):
        for x in "AB":
            self.make(self.tmp, x, server=self.server)
        self.make(self.tmp, "B-nocs", server=self.server, nocs_of="lane1-B", **over)
        with open(os.path.join(self.tmp, "lane1-B-nocs", "coop-built-from.txt"), "a", encoding="utf-8") as f:
            f.write(exefs + "\n")

    def test_nocs_good(self):
        self.nocs_lane()
        info = P.lane_check(self.tmp, 1, nocs=True)
        self.assertEqual(os.path.basename(info["game_b"]), "lane1-B-nocs")
        self.assertIn("coop-puppet/exefs", info["game_b_exefs"])
        self.assertEqual(os.path.basename(P.lane_check(self.tmp, 1)["game_b"]), "lane1-B")   # (off by default)

    def test_nocs_missing_or_not_made_from_this_lane(self):
        for x in "AB":
            self.make(self.tmp, x, server=self.server)
        with self.assertRaisesRegex(P.SetupFail, "lane1-B-nocs.*not installed"):
            P.lane_check(self.tmp, 1, nocs=True)
        self.make(self.tmp, "B-nocs", server=self.server, nocs_of="lane2-B")
        with self.assertRaisesRegex(P.SetupFail, "nocs_of=lane2-B"):
            P.lane_check(self.tmp, 1, nocs=True)

    def test_nocs_other_module_commit_or_cs_code(self):
        self.nocs_lane(commit="0000000")
        with self.assertRaisesRegex(P.SetupFail, "commit .* is not lane1-B's"):
            P.lane_check(self.tmp, 1, nocs=True)
        shutil.rmtree(os.path.join(self.tmp, "lane1-B-nocs"))
        self.nocs_lane(exefs="exefs=OoT Character Select/exefs/E0.ips:bb;list=none")
        with self.assertRaisesRegex(P.SetupFail, "built with Character Select's code"):
            P.lane_check(self.tmp, 1, nocs=True)
        shutil.rmtree(os.path.join(self.tmp, "lane1-B-nocs"))
        self.nocs_lane()
        with open(os.path.join(self.tmp, "lane1-B-nocs", "exefs_patches.txt"), "w", encoding="utf-8") as f:
            f.write("# list\nOoT Character Select\tE0.ips\t27e24366\tcode\t\n")
        with self.assertRaisesRegex(P.SetupFail, "exefs_patches.txt still lists"):
            P.lane_check(self.tmp, 1, nocs=True)


class ImageCompare(unittest.TestCase):
    def setUp(self):
        from PIL import Image, ImageDraw
        self.tmp = tempfile.mkdtemp()
        self.paths = {}
        for name, box in (("a", (40, 40, 120, 100)), ("a2", (41, 40, 121, 100)), ("b", (200, 20, 300, 160))):
            im = Image.new("RGB", (640, 360), (30, 80, 30))
            ImageDraw.Draw(im).rectangle(box, fill=(220, 30, 30))
            self.paths[name] = os.path.join(self.tmp, name + ".png")
            im.save(self.paths[name])

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_same_close_and_different(self):
        p = self.paths
        self.assertTrue(imagecheck.compare(p["a"], p["a"], 0.99)["ok"])
        self.assertTrue(imagecheck.compare(p["a2"], p["a"], 0.90)["ok"])      # a pixel of animation
        r = imagecheck.compare(p["b"], p["a"], 0.90)
        self.assertFalse(r["ok"])
        self.assertIn("<", r["why"])

    def test_colour_fault_fails(self):
        """review-rows-c130 10:38 / B #131: a recoloured thing at the same grey value (green tunic (0,91,0) -> blue
        (0,60,160), both grey 53.4 by ITU-R 601) passes a grey SSIM but must FAIL the colour compare at the rows'
        0.80; the same shot passes; a hue-shifted copy of the whole picture fails."""
        from PIL import Image, ImageDraw
        def pic(name, link, bg=(30, 80, 30)):
            im = Image.new("RGB", (640, 360), bg)
            d = ImageDraw.Draw(im)
            d.rectangle((100, 60, 180, 220), fill=link)              # "Link's tunic"
            d.rectangle((400, 40, 600, 80), fill=(220, 30, 30))      # "hearts"
            path = os.path.join(self.tmp, name + ".png")
            im.save(path)
            return path
        green, blue = pic("green", (0, 91, 0)), pic("blue", (0, 60, 160))
        grey, _ = imagecheck.ssim(blue, green, colour=False)
        self.assertGreaterEqual(grey, 0.80)          # (why grey alone was blind: the stored ref would pass)
        r = imagecheck.compare(blue, green, 0.80)
        self.assertFalse(r["ok"], r)
        self.assertIn("colour SSIM", r["why"])
        self.assertTrue(imagecheck.compare(green, green, 0.99)["ok"])
        from PIL import Image as _I
        with _I.open(green) as im:
            r_, g_, b_ = im.split()
            _I.merge("RGB", (b_, r_, g_)).save(os.path.join(self.tmp, "hue.png"))   # (channels rotated: a hue shift)
        self.assertFalse(imagecheck.compare(os.path.join(self.tmp, "hue.png"), green, 0.80)["ok"])

    def test_box_compares_only_its_part(self):
        """pause-press-0121-3: the pause page's right half shows the live world behind it (it moves); test_pause compares
        only the page's own part (check_shot box). A change outside the box is not seen, one inside it still fails."""
        from PIL import Image, ImageDraw
        def pic(name, left, right):
            im = Image.new("RGB", (640, 360), (30, 80, 30))
            d = ImageDraw.Draw(im)
            d.rectangle(left, fill=(220, 30, 30))
            d.rectangle(right, fill=(40, 40, 200))
            path = os.path.join(self.tmp, name + ".png")
            im.save(path)
            return path
        box = (0.0, 0.0, 0.56, 1.0)
        ref = pic("ref", (40, 40, 120, 100), (420, 40, 600, 300))
        world = pic("world", (40, 40, 120, 100), (380, 200, 630, 350))     # (only the "world" right of the box moved)
        page = pic("page", (40, 200, 120, 260), (420, 40, 600, 300))       # (the page itself changed)
        self.assertFalse(imagecheck.compare(world, ref, 0.90)["ok"])        # (whole picture: the world fails it)
        r = imagecheck.compare(world, ref, 0.90, box=box)
        self.assertTrue(r["ok"], r)
        self.assertIn("(box [0.0, 0.0, 0.56, 1.0])", r["why"])
        self.assertEqual(r["box"], list(box))
        self.assertFalse(imagecheck.compare(page, ref, 0.90, box=box)["ok"])
        # (several boxes: the lowest one counts; a change in the second box fails though the first matches)
        bar = pic("bar", (40, 40, 120, 100), (420, 0, 600, 30))
        two = [box, (0.0, 0.0, 1.0, 0.10)]
        self.assertTrue(imagecheck.compare(world, ref, 0.90, box=two)["ok"])
        r = imagecheck.compare(bar, ref, 0.90, box=two)
        self.assertFalse(r["ok"], r)
        self.assertEqual(r["box"], [list(box), [0.0, 0.0, 1.0, 0.10]])

    def test_no_reference_is_never_ok(self):
        keep = os.path.join(self.tmp, "keep")
        r = imagecheck.compare(self.paths["a"], os.path.join(self.tmp, "refs", "x-A.png"), 0.5, keep_dir=keep)
        self.assertFalse(r["ok"])
        self.assertTrue(r["why"].startswith("NO-REF"))
        self.assertTrue(os.path.exists(os.path.join(keep, "new", "x-A.png")))


def load_tests(loader, tests, pattern):
    """unittest (CI: python tools/autotest/tests/test_ingame.py) also runs every row port's own selftests,
    tests/test_ingame_<row>.py: a port adds its file and never edits this one (one owner per file)."""
    import glob
    import importlib.util
    for path in sorted(glob.glob(os.path.join(HERE, "test_ingame_*.py"))):
        name = os.path.splitext(os.path.basename(path))[0]
        spec = importlib.util.spec_from_file_location(name, path)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        tests.addTests(loader.loadTestsFromModule(mod))
    return tests


class BootProof(unittest.TestCase):
    """NO REPEAT VOIDS after test-bridge-pilot-fa63e90f r1 (B left in Graveyard_Child in an event: every test after it
    failed) and party-hud-bridge r1 (test_boot read 'no Link sample has been taken yet' once): the lane's boot ends
    only with both games in play, no event, in the boot's scene (else SETUP-FAIL boot), and set-up checks step frames
    until ready instead of judging one read."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def lane(self, **env):
        import fakegame
        from unittest import mock
        with mock.patch.dict(os.environ, {k: str(v) for k, v in env.items()}):
            lane = fakegame.FakeLane(self.tmp)
        self.addCleanup(lane.close)
        pair = P.Pair(lane.games(), out_dir=self.tmp)
        self.addCleanup(pair.close)
        pair.begin(60)
        return pair

    def test_boot_scene_is_the_scripts_warp(self):
        import bt_plugin
        self.assertEqual(bt_plugin.boot_scene(), "KakarikoVillage_Child")
        self.assertEqual(bt_plugin.boot_scene("live-twinrova-room"), "TwinrovaStage")
        self.assertIsNone(bt_plugin.boot_scene("live-leave-solo"))

    def test_a_game_left_in_an_event_elsewhere_is_warped_to_the_boot_scene(self):
        pair = self.lane(BT_FAKE_BOOT_EVENT="B")
        self.assertTrue(pair.state("B")["event"])
        st = pair.boot_ready("KakarikoVillage_Child")
        for x in ("A", "B"):
            self.assertTrue(pair.in_play(st[x]), st[x])
            self.assertEqual(st[x]["scene"], "KakarikoVillage_Child")
        self.assertTrue(any("B in Graveyard_Child" in n for n in pair.notes), pair.notes)

    def test_a_game_left_at_the_title_by_its_boot_script_is_loaded(self):
        """smoke-load-0130: rc13 d08907ee1 / rc14 7ed4fd5e3 smoke, B's boot script's last A (Load) did not land and B
        sat on the Load confirm until the boot proof's 240 s ran out. The proof presses A on that game until it loads;
        a game in play (A here) is never pressed."""
        pair = self.lane(BT_FAKE_BOOT_AT_TITLE="B")
        self.assertIsNone(pair.state("B")["scene"])
        st = pair.boot_ready("KakarikoVillage_Child")
        for x in ("A", "B"):
            self.assertTrue(pair.in_play(st[x]), st[x])
        self.assertTrue(any("B was left at the title" in n for n in pair.notes), pair.notes)
        self.assertFalse(any("A was left" in n for n in pair.notes), pair.notes)
        self.assertIsNone(pair.log["A"].find("fake: A pressed in play"), "A was pressed in play")

    def test_a_game_in_play_with_no_map_is_never_pressed_and_is_named(self):
        """puppet-split-423-2 (rc12c d98cb3364 smoke2): A loaded its save and played, but the bridge had no map
        (Longshot's per-player hook did not see our Link), so the state's scene was None and the boot proof took A for
        a game at the title: A every 2 s in play. Now A is never pressed and the SETUP-FAIL names the missing map."""
        pair = self.lane(BT_FAKE_BOOT_NO_MAP="A")
        self.assertIsNone(pair.state("A")["scene"])
        with self.assertRaisesRegex(P.SetupFail, r"^boot: .*A loaded a save but the bridge has no map"):
            pair.boot_ready("KakarikoVillage_Child", max_frames=120)
        self.assertIsNone(pair.log["A"].find("fake: A pressed in play with no map", pos=0), "A was pressed in play")

    def test_a_game_that_stays_in_its_event_is_setup_fail_boot(self):
        pair = self.lane(BT_FAKE_BOOT_STUCK="B")
        with self.assertRaisesRegex(P.SetupFail, r"^boot: .*B"):
            pair.boot_ready("KakarikoVillage_Child", max_frames=100)

    INTRO_FAKE = (
        "def setup(game):\n    game.intro_until = 0\n"
        "def command(game, m):\n"
        "    if m.get('cmd') != 'warp' or m.get('scene') != 'BossStage':\n        return None\n"
        "    game.run(40)\n    game.scene, game.intro_until = m['scene'], game.frame + 300\n"
        "    return {'ok': False, 'error': 'timeout', 'message': 'not in BossStage; held (the intro event)'}\n"
        "def state(game, st):\n"
        "    if game.scene == 'BossStage' and game.frame < game.intro_until:\n        st['event'] = True\n")

    def intro_pair(self, fake):
        import fakegame
        d = os.path.join(self.tmp, "fakes")
        os.makedirs(d)
        with open(os.path.join(d, "intro.py"), "w", encoding="utf-8") as f:
            f.write(fake)
        lane = fakegame.FakeLane(self.tmp, fakes_dir=d)
        self.addCleanup(lane.close)
        pair = P.Pair(lane.games(), out_dir=self.tmp)
        self.addCleanup(pair.close)
        pair.begin(240)
        return pair

    def test_a_boot_scene_that_starts_an_event_on_arrival_is_waited_out(self):
        """A boss stage boot (live-twinrova-room, live-phantom-ganon): the bridge's warp answers 'timeout' with Link
        there, in the intro event (coop_playtest_core.cpp WarpArrived waits for no event). boot_ready takes that
        arrival on state and steps until the intro ends (was SETUP-FAIL 'boot: BridgeError: timeout': the four
        test_ingame_boss_wake selftests on integrate-0120 645a7dffd)."""
        pair = self.intro_pair(self.INTRO_FAKE)
        st = pair.boot_ready("BossStage")
        for x in ("A", "B"):
            self.assertTrue(pair.in_play(st[x]), st[x])
            self.assertEqual(st[x]["scene"], "BossStage")
        self.assertTrue(any("answered timeout in the arrival event" in n for n in pair.notes), pair.notes)

    def test_a_boot_warp_timeout_with_no_event_is_still_setup_fail_boot(self):
        """arrive_in_event=None is no pass for every timeout: in the scene with no event = SETUP-FAIL boot."""
        pair = self.intro_pair(self.INTRO_FAKE.replace("game.frame + 300", "0"))
        with self.assertRaisesRegex(P.SetupFail, r"^boot: BridgeError: timeout"):
            pair.boot_ready("BossStage", max_frames=100)

    def test_an_intro_longer_than_the_load_ceiling_is_waited_out(self):
        """row215-309d7180: Twinrova's intro ran on at the boot proof's 2400 frames, which bound a load, and was
        SETUP-FAIL boot. A game IN AN EVENT gets BOOT_EVENT_FRAMES (the 300-frame intro here, past max_frames 100),
        and the deadline grows once for those frames (BOOT_STEP_FPS)."""
        pair = self.intro_pair(self.INTRO_FAKE)
        before = pair.deadline.seconds
        st = pair.boot_ready("BossStage", max_frames=100)
        for x in ("A", "B"):
            self.assertTrue(pair.in_play(st[x]), st[x])
        self.assertTrue(any(n.startswith("boot: ") and "in an event after 100 frames: waited on up to %d"
                            % P.BOOT_EVENT_FRAMES in n for n in pair.notes), pair.notes)
        # (a fast lane: the deadline never ran low, so nothing grew; the growth is by time left, not a frame count)
        self.assertEqual(pair.deadline.seconds - before, 0)

    def slow(self, pair, seconds, s_per_frame=0.15):
        """A slow lane: pair's deadline on a fake clock that each step moves s_per_frame per frame (0.15 = 6.6 fps,
        row286-wake-182cd53b-3's lane 1: 1580 frames in BOOT_READY_S 240 s)."""
        now = [0.0]
        pair.deadline = P.Deadline(seconds, clock=lambda: now[0])
        real = pair.step_both

        def step_both(frames=1):
            real(frames)
            now[0] += frames * s_per_frame
        pair.step_both = step_both
        return now

    def test_a_slow_lane_steps_an_intro_past_the_boot_deadline(self):
        """row286-wake-182cd53b-3: on a 6.6 fps lane the boot proof hit BOOT_READY_S 240 s at ~1580 frames, before
        the old once-at-2400 growth; Twinrova's stepped intro is 2700 / 2880 frames (probe-intro-182cd53b). Now the
        deadline is kept EVENT_SLACK_S ahead while a game is in its event: a 3000-frame intro boots (2400 = 360 s
        here), and the growth stays bounded by the event's frames."""
        pair = self.intro_pair(self.INTRO_FAKE.replace("game.frame + 300", "game.frame + 3000"))
        now = self.slow(pair, P.BOOT_READY_S)
        st = pair.boot_ready("BossStage")
        for x in ("A", "B"):
            self.assertTrue(pair.in_play(st[x]), st[x])
        self.assertGreater(now[0], P.BOOT_READY_S)            # (it really ran past the old 240 s)
        grown = pair.deadline.seconds - P.BOOT_READY_S
        self.assertGreater(grown, 0)
        self.assertLessEqual(grown, now[0] - P.BOOT_READY_S + P.EVENT_SLACK_S + 1e-6)
        self.assertTrue(any(n.startswith("boot: A+B in an event before the frame ceiling") or
                            n.startswith("boot: A+B in an event after") for n in pair.notes), pair.notes)

    def test_a_slow_lane_event_that_never_ends_is_setup_fail_by_the_boot_cap(self):
        """review-tests-153-8: the lane's first boot has no enclosing deadline; a game stepping on in an event that
        never ends (frame ceiling out of reach: BOOT_EVENT_FRAMES raised) is SETUP-FAIL boot by BOOT_EVENT_CAP_S
        past the boot deadline, the event named, never an unbounded wait."""
        from unittest import mock
        pair = self.intro_pair(self.INTRO_FAKE.replace("game.frame + 300", "10 ** 9"))
        now = self.slow(pair, P.BOOT_READY_S)
        with mock.patch.object(P, "BOOT_EVENT_FRAMES", 10 ** 7):
            with self.assertRaisesRegex(P.SetupFail, r"^boot: TestTimeout: timeout after"):
                pair.boot_ready("BossStage")
        self.assertLessEqual(now[0], P.BOOT_READY_S + P.BOOT_EVENT_CAP_S + 5)
        self.assertGreater(now[0], P.BOOT_READY_S + P.BOOT_EVENT_CAP_S - P.EVENT_SLACK_S)
        self.assertTrue(any("capped by the boot's event cap" in n for n in pair.notes), pair.notes)

    def test_a_slow_lane_with_no_event_keeps_the_boot_deadline(self):
        """Only an event grows it: a slow lane whose games are loading (stale samples, no event) still times out at
        BOOT_READY_S, SETUP-FAIL boot, the deadline not grown."""
        pair = self.lane(BT_FAKE_STALE_FRAMES=100000)
        self.slow(pair, P.BOOT_READY_S)
        with self.assertRaisesRegex(P.SetupFail, r"^boot: TestTimeout: timeout after 240 s"):
            pair.boot_ready("KakarikoVillage_Child")
        self.assertEqual(pair.deadline.seconds, P.BOOT_READY_S)

    def test_the_event_growth_never_passes_an_enclosing_deadline(self):
        """review-rows-c130-8 S2: inside Pair.recover the growth is capped at the recovery's own deadline end."""
        pair = self.intro_pair(self.INTRO_FAKE)
        self.slow(pair, 20.0)                       # (20 s left < EVENT_SLACK_S: the rule wants to grow at once)
        cap = pair.deadline.end + 5.0
        pair._boot_grow_cap = cap
        with self.assertRaisesRegex(P.SetupFail, r"^boot: TestTimeout"):   # (the 300-frame intro needs 45 s here)
            pair.boot_ready("BossStage", max_frames=100)
        self.assertLessEqual(pair.deadline.end, cap + 1e-6)
        self.assertTrue(any("capped by the enclosing deadline" in n for n in pair.notes), pair.notes)

    def test_recover_sets_the_cap_to_its_outer_deadline_and_resets_it(self):
        pair = self.intro_pair(self.INTRO_FAKE)
        seen = {}

        def stepped(scene, max_frames, outer, t0, box):
            seen["cap"], seen["end"] = pair._boot_grow_cap, outer.end
            return {}
        pair._recover_stepped = stepped
        pair.recover("BossStage")
        self.assertEqual(seen["cap"], seen["end"])
        self.assertIsNone(pair._boot_grow_cap)

    def test_a_load_keeps_the_load_ceiling(self):
        """Only an event gets the longer wait: a stale sample past max_frames is SETUP-FAIL at max_frames."""
        pair = self.lane(BT_FAKE_STALE_FRAMES=5000)
        with self.assertRaisesRegex(P.SetupFail, r"^boot: AssertionError: both games in play after the boot: not "
                                                 r"after 100 frames \(~3 s of game\); A: scene=.*not_ready="):
            pair.boot_ready("KakarikoVillage_Child", max_frames=100)

    def test_an_event_past_its_ceiling_names_the_event_and_its_last_cut(self):
        """The catching check: the SETUP-FAIL's first line says which event each game waited on, how long the module
        saw it run and its last cut (row215-309d7180 said only 'event=True')."""
        fake = self.INTRO_FAKE.replace("game.frame + 300", "10 ** 9").replace(
            "    return {'ok': False",
            "    game.say(\"coop: event: our Link's event began: 0x106d8c0100 kind 0 (2 in the session); names seen: "
            "none\")\n    game.say(\"coop: event: our Link is still in its event after 211 s (0 actors claimed)\")\n"
            "    game.say(\"coop: objects: anim Enemy_DungeonBoss_Kotake 0x1 'AS-C07-Enemy_DungeonBoss_Kotake-0' "
            "(ours)\")\n    return {'ok': False")
        pair = self.intro_pair(fake)
        from unittest import mock
        with mock.patch.object(P, "BOOT_EVENT_FRAMES", 200):
            with self.assertRaises(P.SetupFail) as cm:
                pair.boot_ready("BossStage", max_frames=100)
        msg = str(cm.exception)
        self.assertRegex(msg, r"^boot: AssertionError: both games in play after the boot \(a game in an event at 100 "
                              r"frames: the event ceiling\): not after 100 frames \(~3 s of game\); A: scene=BossStage "
                              r".*event=True")
        for x in ("A", "B"):
            self.assertRegex(msg, r"; %s \(in its event since 'our Link's event began: 0x106d8c0100 "
                                  r"kind 0 \(2 in the session\); names seen: none', 'still in its event after 211 s', last cut "
                                  r"'AS-C07-Enemy_DungeonBoss_Kotake-0', 200 frames stepped here\)" % x)

    def test_an_event_that_ended_in_the_log_is_not_named(self):
        pair = self.intro_pair(self.INTRO_FAKE)
        pair.log["A"].mark()
        with open(pair.log["A"].path, "a", encoding="utf-8") as f:
            f.write("coop: event: our Link's event began: 0x1 kind 0 (1 in the session); names seen: none\n"
                    "coop: event: our Link's event ended after 0.6 s\n")
        self.assertEqual(pair.event_note("A", 10), "")
        with open(pair.log["A"].path, "a", encoding="utf-8") as f:
            f.write("coop: event: our Link's event began: 0x2 kind 0 (2 in the session); names seen: none\n")
        self.assertEqual(pair.event_note("A"), " (in its event since 'our Link's event began: 0x2 kind 0 (2 in the "
                                               "session); names seen: none')")

    def test_a_stale_sample_is_stepped_not_judged(self):
        pair = self.lane(BT_FAKE_STALE_FRAMES=50)
        self.assertFalse(pair.in_play(pair.state("A")))          # (the one read party-hud-bridge r1 failed on)
        pair.until_in_play("both in play", max_frames=P.READY_FRAMES)
        self.assertTrue(all(pair.in_play(pair.state(x)) for x in ("A", "B")))

    def test_not_ready_in_time_names_each_game(self):
        pair = self.lane(BT_FAKE_STALE_FRAMES=5000)
        with self.assertRaisesRegex(AssertionError, r"not after 300 frames.*A: scene=.*not_ready=.*B: scene="):
            pair.until_in_play("both in play", max_frames=P.READY_FRAMES)

    def test_suite_on_a_boot_left_in_an_event_passes(self):
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-m", "smoke and not look", "--no-smoke-gate"],
                       env={"BT_FAKE_BOOT_EVENT": "B", "BT_FAKE_STALE_FRAMES": "50"})
        s = summary(out)
        self.assertEqual(s["counts"]["PASS"], len(s["tests"]), p.stdout[-2000:])

    def test_suite_on_a_stuck_boot_is_setup_fail_boot_everywhere(self):
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-m", "smoke and not look", "--no-smoke-gate"],
                       env={"BT_FAKE_BOOT_STUCK": "B"})
        s = summary(out)
        self.assertTrue(s["tests"], p.stdout[-2000:])
        for r in s["tests"]:
            self.assertEqual(r["result"], "SETUP-FAIL", r)
            self.assertIn("lane1 boot:", r["why"], r)


class TitleAndRecovery(unittest.TestCase):
    """The title test (pilot test-bridge-pilot-fa63e90f: both games' way back 'given up' every round, then load_both
    pressed A on games in play for 3600 frames and every later test cascaded): it runs last in its round, FAILs at
    once on the given-up line, never presses A on a game in play, and the next test starts after the recovery."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_smoke(self, **env):
        out = os.path.join(self.tmp, "o")
        p = pytest_run([".", "--fake", "--out", out, "-q", "-m", "smoke and not look", "--repeat", "2",
                        "--no-smoke-gate", "--no-rerun"], env=env)
        return summary(out), p, out

    def logs(self, out):
        text = ""
        for x in ("A", "B"):
            with open(os.path.join(out, "lane1", "fake", "lane1-%s" % x, "game-out-%s.txt" % x), encoding="utf-8") as f:
                text += f.read()
        return text

    def test_title_runs_last_in_each_round(self):
        s, p, _ = self.run_smoke()
        names = [r["test"] for r in s["tests"]]
        n = len(names) // 2
        self.assertIn("test_title_and_load_again", names[n - 1], names)
        self.assertIn("test_title_and_load_again", names[-1], names)
        self.assertEqual(s["counts"]["PASS"], len(names), p.stdout[-2000:])

    def test_given_up_fails_at_once_and_does_not_cascade(self):
        s, p, out = self.run_smoke(BT_FAKE_TO_TITLE_GIVES_UP="AB")
        rows = {r["test"]: r for r in s["tests"]}
        title = [r for t, r in rows.items() if "test_title_and_load_again" in t]
        self.assertEqual([r["result"] for r in title], ["FAIL", "FAIL"], p.stdout[-2000:])
        self.assertTrue(all("the way back to the title gave up" in r["why"] for r in title), title)
        self.assertTrue(all(r["seconds"] < 60 for r in title), title)
        others = [r for t, r in rows.items() if "test_title_and_load_again" not in t]
        self.assertTrue(others and all(r["result"] == "PASS" for r in others), others)   # (round 2 after the recovery)
        self.assertNotIn("fake: A pressed in play", self.logs(out))


class CommitSampler(unittest.TestCase):
    """Each game's commit from the lane's boot start (C #134: target ~20 GB/game; pilot B ~30 GB from the boot)."""

    def test_samples_from_pids_json_and_summarises(self):
        import memsample
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        sess = os.path.join(tmp, "session")
        t = [0.0]
        m = memsample.Sampler(sess, tmp, every=30, read=lambda pid: {11: 19 * memsample.GB, 22: 30 * memsample.GB}[pid],
                              clock=lambda: t[0])
        self.assertIsNone(m.sample())                    # (no pids.json yet: the boot has not started the games)
        os.makedirs(sess)
        with open(os.path.join(sess, "pids.json"), "w") as f:
            json.dump({"games": {"A": 11, "B": 22}, "server": 5}, f)
        t[0] = 40.0
        self.assertEqual(m.sample()["B"], 30.0)
        t[0] = 70.0
        s = m.stop()                                     # (thread never started: one last sample)
        self.assertEqual(s["games"]["A"], {"first_gb": 19.0, "first_s": 40.0, "peak_gb": 19.0, "peak_s": 40.0,
                                           "last_gb": 19.0, "last_s": 70.0})
        self.assertEqual(s["games"]["B"]["peak_gb"], 30.0)
        with open(os.path.join(tmp, "commit.csv"), encoding="utf-8") as f:
            self.assertEqual(f.readline().strip(), "utc,s_after_boot_start,A_commit_gb,B_commit_gb")
        with open(os.path.join(tmp, "commit.json"), encoding="utf-8") as f:
            self.assertEqual(json.load(f)["samples"], 2)

    def test_own_process_reads_on_windows(self):
        import memsample
        b = memsample.private_bytes(os.getpid())
        if sys.platform == "win32":
            self.assertGreater(b, 1 << 20)
        else:
            self.assertIsNone(b)


class NoCs(unittest.TestCase):
    """no_cs.has_character_select reads the boot's mod list in the game's log, not the pick Int (hair-link-7,
    leather-nocs-309d7180: co-op's own Characters tab puts CharacterMenu_SelectedCharacter in the pack, so B without the
    mod still had it and every no-CS test SETUP-FAILed). Lines as that run's game-out-A/B.txt wrote them."""
    A_BOOT = ["[hos host] mods: contents/0400486024DEC000/coop-puppet: 41275 RomFS files (23 replace the game's)",
              "[hos host] mods: OoT Character Select: ExeFS E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips: built into the game",
              "[hos host] mods: OoT Character Select: 6903 RomFS files (20 replace the game's, 6883 added), ExeFS patches",
              "[hos host] mods: 2 mods from %USERPROFILE%\lane1-A\mods: 48190 RomFS entries"]
    B_BOOT = ["[hos host] mods: %USERPROFILE%\lane1-B-nocs\mods\coop-mods.list: 1 rows",
              "[hos host] mods: 1 mods from %USERPROFILE%\lane1-B-nocs\mods: 1789 RomFS entries",
              "[hos sead::MainThread] mods: Sequence/CharacterMenu.module.ainb <- ...\coop-puppet\romfs\Sequence\..."]

    def pair_with(self, logs):
        import no_cs
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)

        class _P:
            log = {}
        for x, lines in logs.items():
            path = os.path.join(d, "game-out-%s.txt" % x)
            with open(path, "w", encoding="utf-8") as fh:
                fh.write("\n".join(lines) + "\n")
            _P.log[x] = P.Log(path)
        return no_cs, _P

    def test_mod_list_not_pick_int(self):
        no_cs, p = self.pair_with({"A": self.A_BOOT, "B": self.B_BOOT})
        self.assertTrue(no_cs.has_character_select(p, "A"))
        self.assertFalse(no_cs.has_character_select(p, "B"))
        no_cs.prove(p)   # (the leather-nocs-309d7180 games: B without the mod, A with it)

    def test_b_with_the_mod_fails(self):
        no_cs, p = self.pair_with({"A": self.A_BOOT, "B": self.A_BOOT})
        with self.assertRaisesRegex(AssertionError, "B still has Character Select"):
            no_cs.prove(p)

    def test_a_without_the_mod_fails(self):
        no_cs, p = self.pair_with({"A": self.B_BOOT, "B": self.B_BOOT})
        with self.assertRaisesRegex(AssertionError, "A has no Character Select"):
            no_cs.prove(p)

    def test_last_boot_counts(self):
        # (a relaunch in the same log: only the last boot's block is read, both ways)
        no_cs, p = self.pair_with({"A": self.B_BOOT + self.A_BOOT, "B": self.A_BOOT + self.B_BOOT})
        self.assertTrue(no_cs.has_character_select(p, "A"))
        self.assertFalse(no_cs.has_character_select(p, "B"))

    def test_no_mod_list_is_not_a_guess(self):
        no_cs, p = self.pair_with({"A": ["[hos host] boot: image 96 MB"], "B": self.B_BOOT})
        with self.assertRaisesRegex(AssertionError, "its mod list is not known"):
            no_cs.has_character_select(p, "A")


class LaneFilesProof(unittest.TestCase):
    """bt_plugin._lane_files_proof (B #149, tunic-look-0121): the boot's steps.txt says each game's co-op files were put
    back (hookshot.py restore_lane_files) and no kept difficulty is left after it (pair.kept_difficulty, 9aef275d7)."""

    def setUp(self):
        import bt_plugin as B
        self.B = B
        self.tmp = tempfile.mkdtemp()
        self.folders = [os.path.join(self.tmp, "lane1-%s" % x) for x in "AB"]
        for d in self.folders:
            os.makedirs(d)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def steps(self, *lines):
        with open(os.path.join(self.tmp, "steps.txt"), "w", encoding="utf-8") as f:
            f.write("".join("18:00:20 %s\n" % ln for ln in lines))

    def test_both_said(self):
        self.steps("A: save baseline restored", "A: lane files: put back: coop-options.ini = the kit's (x)",
                   "B: save baseline restored", "B: lane files: the known set (nothing changed)")
        got = self.B._lane_files_proof(self.tmp, self.folders, 1)
        self.assertEqual(got["B"], "B: lane files: the known set (nothing changed)")
        self.assertTrue(got["A"].startswith("A: lane files: put back"))

    def test_a_game_not_said_is_setup_fail(self):
        """An older harness, or a boot with --no-restore: no line, SETUP-FAIL (never a run on the lane's leftovers)."""
        self.steps("A: save baseline restored", "A: lane files: the known set (nothing changed)",
                   "B: save baseline restored")
        with self.assertRaisesRegex(P.SetupFail, r"lane1 boot: B's co-op files were not put back"):
            self.B._lane_files_proof(self.tmp, self.folders, 1)

    def test_kept_by_switch_is_setup_fail(self):
        """--keep-lane-files (an old row's run script) is never a bridge run's boot."""
        self.steps("A: lane files: KEPT as they are (--keep-lane-files)", "B: lane files: the known set (nothing changed)")
        with self.assertRaisesRegex(P.SetupFail, r"lane1 boot: A's co-op files were not put back"):
            self.B._lane_files_proof(self.tmp, self.folders, 1)

    def test_solo_needs_a_only(self):
        self.steps("A: lane files: the known set (nothing changed)")
        self.assertEqual(list(self.B._lane_files_proof(self.tmp, self.folders[:1], 1)), ["A"])

    def test_kept_difficulty_after_the_boot_is_setup_fail(self):
        self.steps("A: lane files: the known set (nothing changed)", "B: lane files: the known set (nothing changed)")
        with open(os.path.join(self.folders[1], "coop-difficulty.ini"), "w", encoding="utf-8") as f:
            f.write("preset = hard\n")
        with self.assertRaisesRegex(P.SetupFail, r"lane1 boot: .*lane1-B.coop-difficulty\.ini holds a kept difficulty"):
            self.B._lane_files_proof(self.tmp, self.folders, 1)


class BootSaveOrderTest(unittest.TestCase):
    """smoke-pause-b-0130: Pair.boot_ready's save-order proof. rc17s 4ae70a92e smoke: the host's save came in on B
    (game-out-B.txt:1656) before B's own load (:1912 slot_03; A slot_00), so smoke-pause-B FAILED on B's other save's
    rupees and ammo. Such a boot is a SETUP-FAIL naming the race, never a later test's FAIL."""

    IN = "[hos host] coop: save: the host's save is in (172231 bytes, the host loaded a save, transfer 3128234533)"

    @staticmethod
    def plays(slot):
        return "[hos Presentation Thread] coop: save: our game plays %s (the game loaded it)" % slot

    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def pair(self, a_lines, b_lines):
        pair = P.Pair.__new__(P.Pair)
        pair.c, pair.log = {"A": None, "B": None}, {}
        for x, lines in (("A", a_lines), ("B", b_lines)):
            path = os.path.join(self.tmp, "game-out-%s.txt" % x)
            with open(path, "w", encoding="utf-8") as f:
                f.write("\n".join(lines) + "\n")
            pair.log[x] = P.Log(path)       # (from the end: the proof reads since 0, the whole boot)
        return pair

    def test_the_rc17s_race_is_a_setup_fail(self):
        pair = self.pair(["coop: title", self.plays("slot_00")], ["coop: title", self.IN, "x", self.plays("slot_03")])
        with self.assertRaisesRegex(P.SetupFail, r"boot: B played slot_03, A slot_00: the host's save came in on B "
                                                 r"\(its log line 2\) before B's own load \(line 4\)"):
            pair._boot_save_order()

    def test_the_passing_order_is_fine(self):
        # (rc17q f5c11a38c: B loaded slot_00 at :2780, the host's save came in at :2905)
        self.pair([self.plays("slot_00")], [self.plays("slot_00"), self.IN])._boot_save_order()

    def test_same_slot_or_no_lines_is_fine(self):
        self.pair([self.plays("slot_00")], [self.IN, self.plays("slot_00")])._boot_save_order()
        self.pair(["coop: title"], [self.IN, self.plays("slot_03")])._boot_save_order()   # (no patch 0025 line)
        # (another slot by the test's own choice, with no host's save before it: not this race)
        self.pair([self.plays("slot_00")], [self.plays("slot_03"), self.IN])._boot_save_order()

    def test_one_game_only_is_fine(self):
        pair = self.pair([self.plays("slot_00")], [self.IN, self.plays("slot_03")])
        pair.c = {"A": None}
        pair._boot_save_order()


if __name__ == "__main__":
    unittest.main()
