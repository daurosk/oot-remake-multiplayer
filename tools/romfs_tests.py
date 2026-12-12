"""Run the tests that need the player's own game files, and say whether they ran.

These tests (tools/puppet_pack/tests, tools/hookshot/tests) skip themselves when COOP_TEST_ROMFS (the game's romfs,
read only) or COOP_GAME_MAIN (a decompressed main) is not set. CI never has the game files (they are never uploaded),
so there they skip and nothing said so. This script is for the offline build / rc gate on a PC that has the files
(tools/dev-check.sh and .ps1 call it). It prints one line:

    romfs tests: ran <n>, skipped <n>

and exits 1 when a test failed, or when a variable IS set and any test that needs it was skipped (a wrong path, a test
that no longer finds its file) or none of them ran. With neither variable set (CI) it prints the line (ran 0) and exits 0.

    python tools/romfs_tests.py [--dirs DIR ...]     (default: the two test folders above)

A "romfs test" is found by importing the test files with both variables removed: a test that then skips itself with a
reason naming COOP_TEST_ROMFS or COOP_GAME_MAIN. Whatever new test file has such a skip is counted without a list here.
"""
import argparse
import glob
import importlib.util
import json
import os
import subprocess
import sys
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_DIRS = [os.path.join(REPO, "tools", "puppet_pack", "tests"), os.path.join(REPO, "tools", "hookshot", "tests")]
VARS = ("COOP_TEST_ROMFS", "COOP_GAME_MAIN")


def var_of(reason):
    for v in VARS:
        if v in reason:
            return v
    return None


def _walk(suite):
    for t in suite:
        if isinstance(t, unittest.TestSuite):
            yield from _walk(t)
        else:
            yield t


def load_all(dirs):
    suite = unittest.TestSuite()
    loader = unittest.TestLoader()
    for d in dirs:
        sys.path.insert(0, d)
        for path in sorted(glob.glob(os.path.join(d, "test_*.py"))):
            name = os.path.splitext(os.path.basename(path))[0]
            spec = importlib.util.spec_from_file_location(name, path)
            mod = importlib.util.module_from_spec(spec)
            sys.modules[name] = mod
            spec.loader.exec_module(mod)
            suite.addTests(loader.loadTestsFromModule(mod))
    return suite


def skip_reason(test):
    method = getattr(test, test._testMethodName, None)
    for holder in (type(test), method):
        if getattr(holder, "__unittest_skip__", False):
            return getattr(holder, "__unittest_skip_why__", "")
    return None


def child_list(dirs):
    """With both variables removed: {test id: variable} of the tests that skip for want of one."""
    out = {}
    for t in _walk(load_all(dirs)):
        why = skip_reason(t)
        v = var_of(why) if why else None
        if v:
            out[t.id()] = v
    print(json.dumps(out))
    return 0


def child_run(dirs, ids_file):
    """With the caller's variables: run exactly the listed tests; one JSON line for the parent."""
    with open(ids_file, encoding="utf-8") as f:
        wanted = json.load(f)
    suite = unittest.TestSuite(t for t in _walk(load_all(dirs)) if t.id() in wanted)
    res = unittest.TextTestRunner(stream=sys.stderr, verbosity=1).run(suite)
    skipped = {t.id(): why for t, why in res.skipped}
    print(json.dumps({"run": res.testsRun, "skipped": skipped, "bad": len(res.failures) + len(res.errors)}))
    return 0


def last_json(text):
    for line in reversed(text.splitlines()):
        if line.startswith("{"):
            return json.loads(line)
    raise RuntimeError("no result from the child run:\n" + text)


def spawn(args, env):
    p = subprocess.run([sys.executable, "-I", os.path.abspath(__file__)] + args, env=env, capture_output=True, text=True)
    if p.stderr:
        sys.stderr.write(p.stderr)
    if p.returncode != 0:
        raise RuntimeError("child failed (%d):\n%s" % (p.returncode, p.stdout))
    return last_json(p.stdout)


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("--dirs", nargs="+", default=DEFAULT_DIRS)
    ap.add_argument("--child", choices=("list", "run"))
    ap.add_argument("--ids")
    a = ap.parse_args(argv)
    if a.child == "list":
        return child_list(a.dirs)
    if a.child == "run":
        return child_run(a.dirs, a.ids)

    bare = {k: v for k, v in os.environ.items() if k not in VARS}
    found = spawn(["--child", "list", "--dirs"] + a.dirs, bare)          # {id: variable}
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        ids = os.path.join(tmp, "ids.json")
        with open(ids, "w", encoding="utf-8") as f:
            json.dump(found, f)
        got = spawn(["--child", "run", "--dirs"] + a.dirs + ["--ids", ids], dict(os.environ))
    skipped = got["skipped"]
    ran = got["run"] - len(skipped)
    print("romfs tests: ran %d, skipped %d" % (ran, len(skipped)))
    bad = []
    if got["bad"]:
        bad.append("%d romfs test(s) failed" % got["bad"])
    for v in VARS:
        if not os.environ.get(v):
            continue
        mine = [i for i, w in found.items() if w == v]
        lost = [i for i in mine if i in skipped]
        if not mine:
            bad.append("%s is set but no test needs it" % v)
        elif len(lost) == len(mine) or lost:
            bad.append("%s is set but %d of its %d tests skipped: %s" % (v, len(lost), len(mine), "; ".join(
                "%s (%s)" % (i, skipped[i]) for i in lost[:5])))
    for b in bad:
        print("romfs tests: FAIL: " + b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
