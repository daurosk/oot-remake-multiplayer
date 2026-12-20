"""FakeIsolation (B #149, banner-steady-0121 b5abb38eb, chartab-0121), split per file (bs-3, design-build-seconds-0144 3.3).

Fake modules (ingame/fakes) act only while their own row runs. Two fakes broke other rows only in a whole-suite run
(dbno_banner's st['banner'] overwrote chat_typing's; its `text` answer hid regress_ui's SystemWindow_00 text; f1_event's
st['menu'] wiped chartab's). Checked here: (1) no 'fake-guard:' line (fakegame.py: a state key replaced by a second
module) in a whole fake suite, (2) every ingame test file's results alone == its results in that whole suite.

Was one serial case in test_ingame.py (315 s on one xdist worker). Now:
- one test per ingame/test_*.py file (test_alone_as_in_the_suite_<file>), so xdist runs them side by side;
- the ONE whole fake suite run of a test run starts in the background when this module is collected (every xdist
  worker collects at its start; the first to take an mkdir lock starts it, as a detached child of this file with
  --whole), so it runs beside the rest of the suite;
- this file's name sorts last ('zz'), so its tests come at the end of the run, when the whole run is long done:
  no worker waits for it (the first version waited at the start and made the whole step slower).
Shared folder: %TEMP%/bt-fakeiso/<PYTEST_XDIST_TESTRUNUID, else this process id>/done.json.
Undo: revert the bs-3 commit (FakeIsolation returns to test_ingame.py as the one serial case).
"""
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
INGAME = os.path.join(os.path.dirname(HERE), "ingame")
ALONE_FILES = sorted(os.path.basename(p) for p in glob.glob(os.path.join(INGAME, "test_*.py")))
WHOLE_WAIT_S = 900                  # (the whole run's own pytest_run limit is 600 s; + margin)


def pytest_run(args, cwd=INGAME, env=None):
    e = dict(os.environ)
    e.update(env or {})
    return subprocess.run([sys.executable, "-m", "pytest"] + args, cwd=cwd, capture_output=True, text=True,
                          timeout=600, env=e)


def summary(out):
    with open(os.path.join(out, "summary.json"), encoding="utf-8") as f:
        return json.load(f)


def _run_dir():
    key = os.environ.get("PYTEST_XDIST_TESTRUNUID") or "pid%d" % os.getpid()
    base = os.path.join(tempfile.gettempdir(), "bt-fakeiso")
    os.makedirs(base, exist_ok=True)
    for old in os.listdir(base):                       # (runs older than a day: their workers are long gone)
        p = os.path.join(base, old)
        try:
            if time.time() - os.path.getmtime(p) > 86400:
                shutil.rmtree(p, True)
        except OSError:
            pass
    run = os.path.join(base, key)
    os.makedirs(run, exist_ok=True)
    return run


def whole_run(run):
    """The whole fake suite once; writes <run>/done.json (guards, results by test, output tail), whatever happens."""
    r = {"guards": [], "in_suite": {}, "tail": ""}
    try:
        refs = os.path.join(run, "refs")               # (empty: never written by a run, as before)
        os.makedirs(refs, exist_ok=True)
        whole = os.path.join(run, "whole")
        p = pytest_run([".", "--fake", "--out", whole, "-q", "-p", "no:cacheprovider"], env={"BT_FAKE_REFS": refs})
        r["tail"] = p.stdout[-2000:]
        for root, _, files in os.walk(whole):
            if "fake-guard.txt" in files:
                with open(os.path.join(root, "fake-guard.txt"), encoding="utf-8") as f:
                    r["guards"] += f.read().splitlines()
        if os.path.exists(os.path.join(whole, "summary.json")):
            r["in_suite"] = {t["test"]: t["result"] for t in summary(whole)["tests"]}
        shutil.rmtree(whole, True)
    except Exception as e:                             # (the waiting tests get the reason, never a hang)
        r["tail"] += "\nwhole run raised: %r" % (e,)
    done = os.path.join(run, "done.json")
    with open(done + ".tmp", "w", encoding="utf-8") as f:
        json.dump(r, f)
    os.replace(done + ".tmp", done)


def start_whole():
    """At collection: the first process of this test run to take the lock starts the whole run in the background."""
    run = _run_dir()
    try:
        os.mkdir(os.path.join(run, "lock"))
    except FileExistsError:
        return run
    subprocess.Popen([sys.executable, os.path.abspath(__file__), "--whole", run], cwd=HERE,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
    return run


_WHOLE = {}


def whole_result():
    if "r" not in _WHOLE:
        done = os.path.join(RUN, "done.json")
        limit = time.time() + WHOLE_WAIT_S
        while not os.path.exists(done):
            if time.time() > limit:
                raise AssertionError("the whole fake suite run wrote no %s in %d s" % (done, WHOLE_WAIT_S))
            time.sleep(0.5)
        with open(done, encoding="utf-8") as f:
            _WHOLE["r"] = json.load(f)
    return _WHOLE["r"]


RUN = start_whole() if __name__ != "__main__" or "--whole" not in sys.argv else None


class FakeIsolation(unittest.TestCase):
    """(1) and (2) of the module text; one alone test per ingame file is added below."""

    def test_no_fake_guard_in_the_whole_suite(self):
        self.assertEqual(whole_result()["guards"], [], "fake modules step on each other's state (fakegame.py guard 1)")

    def test_whole_suite_ran_and_every_file_has_its_alone_test(self):
        r = whole_result()
        self.assertTrue(r["in_suite"], r["tail"])
        files = {t.split("::")[0] for t in r["in_suite"]}
        self.assertLessEqual(files, set(ALONE_FILES), "a suite file with no per-file alone test")

    def _alone_as_in_the_suite(self, name):
        r = whole_result()                             # (done long before: this file's tests run last)
        self.assertTrue(r["in_suite"], r["tail"])
        in_suite = {t: res for t, res in r["in_suite"].items() if t.split("::")[0] == name}
        if not in_suite:
            return                                     # (as before: a file with no test in the whole run is not run alone)
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        refs = os.path.join(tmp, "refs")               # (empty, as the whole run's)
        os.makedirs(refs)
        out = os.path.join(tmp, "alone-" + name[:-3])
        q = pytest_run([name, "--fake", "--out", out, "-q", "-p", "no:cacheprovider"], env={"BT_FAKE_REFS": refs})
        alone = {r["test"]: r["result"] for r in summary(out)["tests"]} if os.path.exists(
            os.path.join(out, "summary.json")) else {"(no summary)": q.stdout[-500:]}
        self.assertEqual(alone, in_suite, "a test's result depends on the other rows' fakes: %s" % name)


def _add_alone_tests():
    for name in ALONE_FILES:
        def t(self, name=name):
            self._alone_as_in_the_suite(name)
        t.__name__ = "test_alone_as_in_the_suite_" + name[5:-3]
        setattr(FakeIsolation, t.__name__, t)


_add_alone_tests()


if __name__ == "__main__":
    if "--whole" in sys.argv:
        whole_run(sys.argv[sys.argv.index("--whole") + 1])
    else:
        unittest.main()
