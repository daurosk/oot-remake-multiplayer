#!/usr/bin/env python3
"""Tests of tools/dev/run_tests.py (row bs-1): the ranges cover every case once and are balanced by time, a failing or
crashing range fails the run with its output, the other ctest tests run beside, a build without doctest_program
tests is plain ctest. A python stand-in plays the doctest program. Standard library only."""
import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import run_tests  # noqa: E402

FAKE = textwrap.dedent('''
    import fnmatch, os, sys
    n = int(os.environ.get("FAKE_N", "10"))
    names = ["case %d" % i for i in range(1, n + 1)]
    args = dict(a[2:].split("=", 1) if "=" in a else (a[2:], "") for a in sys.argv[1:])
    if "test-case" in args:
        pats = args["test-case"].split(",")
        names = [x for x in names if any(fnmatch.fnmatchcase(x, p) for p in pats)]
    bar = "=" * 79
    if "list-test-cases" in args:
        print("[doctest] doctest version is \\"2.4.11\\"")
        print("[doctest] listing all test case names")
        print(bar)
        for x in names:
            print(x)
        print(bar)
        print("[doctest] unskipped test cases passing the current filters: %d" % len(names))
        sys.exit(0)
    first, last = int(args.get("first", "1")), int(args.get("last", str(len(names))))
    ran = bad = 0
    with open(os.path.join(os.environ["FAKE_RAN"], "ran-%d.txt" % os.getpid()), "w") as f:   # (one file each)
        for i, x in enumerate(names, 1):
            if not first <= i <= last:
                continue
            if x == os.environ.get("FAKE_CRASH"):
                sys.stdout.flush()
                os._exit(3)
            f.write(x + "\\n")
            print(bar)
            print("x_test.cpp(%d):" % i)
            print("TEST CASE:  " + x)
            print()
            once = os.environ.get("FAKE_FAIL_ONCE")
            if x == once and not os.path.exists(os.path.join(os.environ["FAKE_RAN"], "once")):
                open(os.path.join(os.environ["FAKE_RAN"], "once"), "w").close()
                print("x_test.cpp(%d): ERROR: CHECK( took < 2s ) is NOT correct!" % i)
                bad += 1
            if x == os.environ.get("FAKE_FAIL"):
                print("x_test.cpp(%d): ERROR: CHECK( 1 == 2 ) is NOT correct!" % i)
                bad += 1
            print("%.6f s: %s" % (0.5 if x == "case 3" else 0.01, x))
            ran += 1
    print("[doctest] test cases: %d | %d passed | %d failed | 0 skipped" % (ran, ran - bad, bad))
    sys.exit(1 if bad else 0)
''')


class Pure(unittest.TestCase):
    def test_partition_covers_once_and_balances(self):
        costs = [0.01] * 50 + [5.0] + [0.01] * 49 + [1.0] * 10
        for k in (1, 2, 3, 8, 16, 200):
            r = run_tests.partition(costs, k)
            self.assertEqual(r[0][0], 0)
            self.assertEqual(r[-1][1], len(costs) - 1)
            for (a, b, _), (c, _, _) in zip(r, r[1:]):
                self.assertEqual(b + 1, c)
            self.assertLessEqual(len(r), min(k, len(costs)))
        r = run_tests.partition(costs, 8)
        self.assertIn((50, 50, 5.0), r)           # the long case alone
        self.assertLess(max(c for _, _, c in r), 5.0 + 1e-9)
        self.assertEqual(run_tests.partition([], 4), [])

    def test_partition_equal_costs_equal_sizes(self):
        sizes = [b - a + 1 for a, b, _ in run_tests.partition([1.0] * 100, 4)]
        self.assertEqual(sizes, [25, 25, 25, 25])

    def test_parse_list_and_durations(self):
        out = "[doctest] doctest version\n[doctest] listing all test case names\n" + "=" * 79 + "\na\nb c\n" + \
              "=" * 79 + "\n[doctest] unskipped test cases passing the current filters: 2\n"
        self.assertEqual(run_tests.parse_list(out), ["a", "b c"])
        with self.assertRaises(ValueError):
            run_tests.parse_list("crashed")
        self.assertEqual(run_tests.parse_durations("0.250000 s: x y\r\nnoise\n1.000000 s: z\n"),
                         [("x y", 0.25), ("z", 1.0)])

    def test_ctest_summary_both_forms(self):
        self.assertEqual(run_tests.CTEST_SUMMARY_RE.findall("100% tests passed out of 13"), [("100", "", "13")])
        self.assertEqual(run_tests.CTEST_SUMMARY_RE.findall("92% tests passed, 1 tests failed out of 13"),
                         [("92", "1", "13")])

    def test_failure_text_keeps_only_blocks_with_news(self):
        bar = "=" * 79
        out = "\n".join([bar, "a.cpp(1):", "TEST CASE:  ok", "", "0.010000 s: ok",
                         bar, "a.cpp(9):", "TEST CASE:  bad", "", "a.cpp(12): ERROR: CHECK( x ) is NOT correct!",
                         "0.010000 s: bad", bar, "[doctest] test cases: 2 | 1 passed | 1 failed"])
        t = run_tests.failure_text(out)
        self.assertIn("TEST CASE:  bad", t)
        self.assertIn("ERROR: CHECK", t)
        self.assertNotIn("TEST CASE:  ok", t)
        self.assertNotIn(" s: bad", t)

    def test_failure_text_leaves_out_a_passed_case_with_subcases(self):
        bar = "=" * 79
        stack = "DEEPEST SUBCASE STACK REACHED (DIFFERENT FROM THE CURRENT ONE):"
        out = "\n".join([bar, "tests\\a.cpp(544):", "TEST CASE:  passed", "", stack, "  the last subcase", "",
                         "0.010000 s: passed",
                         bar, "tests\\a.cpp(9):", "TEST CASE:  bad", "  one subcase", "",
                         "tests\\a.cpp(12): ERROR: CHECK( x ) is NOT correct!", "  values: CHECK( 1 == 2 )", "",
                         stack, "  another", "", "0.010000 s: bad",
                         bar, "tests\\a.cpp(20):", "TEST CASE:  threw", "", stack, "  third", "",
                         "tests\\a.cpp(20): ERROR: test case THREW exception: no", "",
                         bar, "[doctest] test cases: 3 | 1 passed | 2 failed"])
        t = run_tests.failure_text(out)
        self.assertNotIn("a.cpp(544)", t)
        self.assertNotIn("the last subcase", t)
        self.assertIn("  one subcase", t)
        self.assertIn("values: CHECK( 1 == 2 )", t)
        self.assertIn("THREW exception: no", t)

    def test_failure_text_leaves_out_what_passed_cases_say(self):
        bar = "=" * 79
        out = "\n".join([bar, "a.cpp(1):", "TEST CASE:  says", "", "a.cpp(3): MESSAGE: 12 dB", "  logged: delay := 30",
                         "0.010000 s: says",
                         bar, "a.cpp(9):", "TEST CASE:  bad", "", "a.cpp(11): MESSAGE: waited 3000 ms",
                         "a.cpp(12): FATAL ERROR: REQUIRE( x ) is NOT correct!", "0.010000 s: bad"])
        t = run_tests.failure_text(out)
        self.assertNotIn("12 dB", t)
        self.assertIn("waited 3000 ms", t)
        self.assertIn("FATAL ERROR", t)

    def test_ctest_tests_splits_programs(self):
        data = {"tests": [
            {"name": "coop_tests", "command": ["/b/tests/coop_tests"],
             "properties": [{"name": "LABELS", "value": ["doctest_program"]},
                            {"name": "WORKING_DIRECTORY", "value": "/b/tests"}]},
            {"name": "server_starts", "command": ["/b/server"], "properties": []},
            {"name": "exefs", "command": ["py"], "properties": [{"name": "LABELS", "value": ["exefs"]}]}]}
        progs, others = run_tests.ctest_tests(data)
        self.assertEqual([p["name"] for p in progs], ["coop_tests"])
        self.assertEqual(progs[0]["cwd"], "/b/tests")
        self.assertEqual(others, ["server_starts", "exefs"])


class EndToEnd(unittest.TestCase):
    def setUp(self):
        self.build = tempfile.mkdtemp()
        self.fake = os.path.join(self.build, "fake_doctest.py")
        with open(self.fake, "w") as f:
            f.write(FAKE)
        self.ran = os.path.join(self.build, "ran")
        os.makedirs(self.ran)
        self.others = ["server_starts"]
        self.calls = []
        self.env = {"FAKE_N": "40", "FAKE_RAN": self.ran}
        os.environ.update(self.env)

    def tearDown(self):
        for k in ("FAKE_N", "FAKE_RAN", "FAKE_FAIL", "FAKE_CRASH", "FAKE_FAIL_ONCE"):
            os.environ.pop(k, None)
        shutil.rmtree(self.build, ignore_errors=True)   # (Windows: a scanner may still hold a file)

    def json(self, programs=True):
        tests = [{"name": "coop_tests", "command": [sys.executable, self.fake],
                  "properties": [{"name": "LABELS", "value": ["doctest_program"]},
                                 {"name": "WORKING_DIRECTORY", "value": self.build}]}] if programs else []
        tests += [{"name": n, "command": ["x"], "properties": []} for n in self.others]
        return json.dumps({"kind": "ctestInfo", "tests": tests})

    def runner(self, programs=True, other_rc=0):
        def fake(cmd, cwd, env, timeout):
            self.calls.append(cmd)
            if cmd[0] == "ctest-fake":
                if "--show-only=json-v1" in cmd:
                    return 0, self.json(programs), 0.0
                if other_rc:
                    return other_rc, "0% tests passed, 1 tests failed out of 1\n", 0.0
                return 0, "100% tests passed out of 1\n", 0.0   # (newer ctest: no "0 tests failed")
            return run_tests.run(cmd, cwd, env, timeout)
        return fake

    def main(self, *args, **kw):
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = run_tests.main(["--build-dir", self.build, "--ctest", "ctest-fake"] + list(args), self.runner(**kw))
        return rc, buf.getvalue()

    def ran_cases(self):
        out = []
        for name in os.listdir(self.ran):
            if not name.startswith("ran-"):
                continue
            with open(os.path.join(self.ran, name)) as f:
                out += f.read().split("\n")[:-1]
        return out

    def test_every_case_once_then_balanced_by_time(self):
        rc, out = self.main("--jobs", "3")
        self.assertEqual(rc, 0, out)
        self.assertEqual(sorted(self.ran_cases()), sorted("case %d" % i for i in range(1, 41)))
        self.assertIn("run_tests: 100% tests passed, 0 tests failed out of 41", out)
        self.assertTrue(any("-LE" in c for c in self.calls))
        with open(os.path.join(self.build, run_tests.TIMES_FILE)) as f:
            times = json.load(f)
        self.assertEqual(times["coop_tests"]["case 3"], 0.5)
        for name in os.listdir(self.ran):
            os.remove(os.path.join(self.ran, name))
        self.calls.clear()
        rc, out = self.main("--jobs", "3")
        self.assertEqual(rc, 0, out)
        self.assertEqual(sorted(self.ran_cases()), sorted("case %d" % i for i in range(1, 41)))
        ranges = [c for c in self.calls if any(a.startswith("--first=") for a in c)]
        self.assertIn(["--first=3", "--last=3"], [c[2:4] for c in ranges])   # the slow case got its own range

    def test_a_failing_case_fails_the_run_with_its_output(self):
        os.environ["FAKE_FAIL"] = "case 7"
        rc, out = self.main("--jobs", "2")
        self.assertEqual(rc, 1)
        self.assertIn("ERROR: CHECK( 1 == 2 )", out)
        self.assertIn("tests failed out of 41", out)
        self.assertIn("1 tests failed", out)

    def test_a_timing_failure_passes_on_the_same_range_and_is_shown(self):
        os.environ["FAKE_FAIL_ONCE"] = "case 7"
        rc, out = self.main("--jobs", "2")
        self.assertEqual(rc, 0, out)
        self.assertIn("RETRIED coop_tests cases", out)
        self.assertIn("CHECK( took < 2s )", out)
        self.assertIn("100% tests passed, 0 tests failed out of 41", out)
        self.assertIn("1 range RETRIED)", out.splitlines()[-1])   # in the summary line dev-build prints
        reruns = [c for c in self.calls if any(a.startswith("--first=") for a in c)]
        self.assertEqual(len(reruns), len({tuple(c) for c in reruns}) + 1)   # one range ran twice, the same way

    def test_no_retry_fails_at_once(self):
        os.environ["FAKE_FAIL_ONCE"] = "case 7"
        rc, out = self.main("--jobs", "2", "--no-retry")
        self.assertEqual(rc, 1)
        self.assertNotIn("RETRIED", out)

    def test_a_crash_loses_no_case_silently(self):
        os.environ["FAKE_CRASH"] = "case 20"
        rc, out = self.main("--jobs", "2")
        self.assertEqual(rc, 1)
        self.assertIn("FAILED coop_tests cases", out)
        self.assertRegex(out, r"exit 3, \d+ of \d+ ended")

    def test_other_ctest_failure_fails(self):
        rc, out = self.main("--jobs", "2", other_rc=8)
        self.assertEqual(rc, 1)
        self.assertIn("ctest -LE doctest_program", out)

    def test_filter_runs_only_matching_and_skips_ctest_only(self):
        rc, out = self.main("--jobs", "2", "-tc", "case 1*")
        self.assertEqual(rc, 0, out)
        self.assertEqual(sorted(self.ran_cases()), sorted(["case 1"] + ["case 1%d" % i for i in range(10)]))
        self.assertFalse(any("-LE" in c for c in self.calls))

    def test_no_programs_is_plain_ctest(self):
        rc, out = self.main("--jobs", "4", programs=False)
        self.assertEqual(rc, 0, out)
        self.assertIn("plain ctest -j 4", out)
        self.assertIn(["-j", "4"], [c[-2:] for c in self.calls])

    def test_ctest_regex_is_refused_with_the_new_way(self):
        rc, out = self.main("-R", "x")
        self.assertEqual(rc, 2)
        self.assertIn("-tc", out)


if __name__ == "__main__":
    unittest.main()
