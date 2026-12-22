"""tools/ci/longshot_crate_tests.py: which crates it tests (made-up tree and patches; no Rust, no network)."""
import contextlib
import io
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "ci"))
import longshot_crate_tests as t  # noqa: E402

PATCH = """diff --git a/builder/crates/sites/src/a.rs b/builder/crates/sites/src/a.rs
--- a/builder/crates/sites/src/a.rs
+++ b/builder/crates/sites/src/a.rs
diff --git a/crates/host-sys/src/x.rs b/game/crates/host-sys/src/x.rs
--- /dev/null
+++ b/game/crates/host-sys/src/x.rs
diff --git a/host/coop_bridge.c b/host/coop_bridge.c
--- a/host/coop_bridge.c
+++ b/host/coop_bridge.c
diff --git a/crates/gone/src/y.rs b/game/crates/gone/src/y.rs
--- a/crates/gone/src/y.rs
+++ b/game/crates/gone/src/y.rs
"""


def crate(root, folder, name):
    os.makedirs(os.path.join(root, folder))
    with open(os.path.join(root, folder, "Cargo.toml"), "w") as f:
        f.write('[package]\nname = "%s"\nversion = "0.1.0"\n\n[dependencies]\nname = "no"\n' % name)


class CrateList(unittest.TestCase):
    def test_crash_plus_touched_crates(self):
        with tempfile.TemporaryDirectory() as d:
            src, pat = os.path.join(d, "src"), os.path.join(d, "patches")
            os.makedirs(pat)
            with open(os.path.join(pat, "0001-x.patch"), "w") as f:
                f.write(PATCH)
            crate(src, "builder/crates/crash", "crash")
            crate(src, "builder/crates/sites", "longshot-sites")
            crate(src, "game/crates/host-sys", "host-sys")
            self.assertEqual(t.touched_dirs(pat), ["builder/crates/sites", "game/crates/gone", "game/crates/host-sys"])
            names, missing = t.crates(src, pat)
            self.assertEqual(names, ["crash", "longshot-sites", "host-sys"])
            self.assertEqual(missing, ["game/crates/gone"])

    def test_waits_are_put_in_and_put_back(self):
        path, old, new, why = t.WAITS["longshot-builder"][0]
        self.assertIn("take_within(", new)  # a wait for the lock, never a sleep
        self.assertTrue(why)
        with tempfile.TemporaryDirectory() as root:
            full = os.path.join(root, *path.split("/"))
            os.makedirs(os.path.dirname(full))

            def put(text):
                with open(full, "wb") as f:
                    f.write(text.encode())

            def got():
                with open(full, "rb") as f:
                    return f.read().decode()
            before = "a\r\n  %s\n  %s\n" % (old.replace("is_some", "is_none"), old)
            put(before)
            self.assertEqual(t.put_waits(root, ["crash"]), {})
            self.assertEqual(got(), before)
            changed = t.put_waits(root, ["crash", "longshot-builder"])
            self.assertEqual(got(), before.replace(old, new))
            self.assertEqual(t.put_waits(root, ["longshot-builder"]), changed)  # after a killed run too
            t.restore_waits(changed)
            self.assertEqual(got(), before)
            for text in ("gone\n", old + old, old + new):
                put(text)
                with self.assertRaises(ValueError):
                    t.put_waits(root, ["longshot-builder"])
                self.assertEqual(got(), text)

    def test_only_the_two_broken_examples_are_left_out(self):
        import tempfile
        self.assertNotIn("testing_game::tests::every_example_passes_its_tests_5", [n for n, _ in t.SKIP["modtool"]])
        with tempfile.TemporaryDirectory() as root:
            for n in ("expressions", "statues", "other"):
                os.makedirs(os.path.join(root, t.EXAMPLES_DIR, n, "test"))
            moved = t.hide_examples(root)
            ex = os.path.join(root, t.EXAMPLES_DIR)
            self.assertEqual(sorted(os.path.basename(d) for d in moved), ["expressions", "statues"])
            self.assertTrue(os.path.isdir(os.path.join(ex, "other", "test")))
            self.assertFalse(os.path.exists(os.path.join(ex, "statues", "test")))
            self.assertEqual(len(t.hide_examples(root)), 2)  # a second run after a killed one still works
            t.restore_examples(moved)
            self.assertTrue(os.path.isdir(os.path.join(ex, "statues", "test")))
            self.assertTrue(os.path.isdir(os.path.join(ex, "expressions", "test")))

    def test_skips_are_exact_names_with_reasons(self):
        cmd = t.cargo_cmd("cargo", "modtool", "x86_64-unknown-linux-gnu", 4)
        self.assertEqual(cmd[:9], ["cargo", "test", "--locked", "--offline", "-p", "modtool", "--target",
                                   "x86_64-unknown-linux-gnu", "--jobs"])
        tail = cmd[cmd.index("--"):]
        self.assertEqual(tail[:2], ["--", "--exact"])
        self.assertEqual(tail[2::2], ["--skip"] * len(t.SKIP["modtool"]))
        self.assertEqual(tail[3::2], [n for n, _ in t.SKIP["modtool"]])
        self.assertNotIn("--", t.cargo_cmd("cargo", "crash", "x"), "a crate with no skips: no test arguments")
        for crate, tests in t.SKIP.items():
            for name, why in tests:
                self.assertIn("::tests::", name, crate)
                self.assertGreater(len(why), 40, "%s: %s has its reason" % (crate, name))

    @unittest.skipIf(os.name == "nt", "symlinks and executable bits: POSIX (the job's runner)")
    def test_llvm_path_puts_the_bundle_first_with_an_lld_link(self):
        with tempfile.TemporaryDirectory() as d:
            llvm, work = os.path.join(d, "llvm", "bin"), os.path.join(d, "work")
            os.makedirs(llvm)
            for name in ("clang", "lld"):
                with open(os.path.join(llvm, name), "w") as f:
                    f.write("#!/bin/sh\n")
                os.chmod(os.path.join(llvm, name), 0o755)
            path, no = t.llvm_path(llvm, work, "/usr/bin")
            self.assertEqual((path, no), ("/usr/bin", True), "no ld.lld: the switch, the PATH as it was")
            os.symlink("lld", os.path.join(llvm, "ld.lld"))
            path, no = t.llvm_path(llvm, work, "/usr/bin")
            alias = os.path.join(work, "lld-link-bin")
            self.assertEqual((path, no), (os.pathsep.join([llvm, alias, "/usr/bin"]), False))
            self.assertEqual(os.path.realpath(os.path.join(alias, "lld-link")), os.path.realpath(os.path.join(llvm, "lld")))
            self.assertEqual(t.llvm_path(llvm, work, "/usr/bin"), (path, False), "again: the alias kept")

    def test_no_crash_crate(self):
        with tempfile.TemporaryDirectory() as d:
            names, missing = t.crates(d, d)
            self.assertEqual((names, missing), ([], ["builder/crates/crash"]))


MENU = "testing_game::tests::the_menu_passes_its_tests"
OTHER = "testing_game::tests::the_mods_tab_passes_its_tests"


COST = "menu: a held scroll costs nothing: AssertionError: every frame's script under 3.54 ms: dropdown 0.000\n"
LAYOUT = "menu: every row is there: AssertionError: row 3 is missing\n"


def output(*failed, passed=288, cases=COST):
    """What cargo test --no-fail-fast prints for these failed tests in one target"""
    text = "".join("test %s ... FAILED\n" % f for f in failed)
    if MENU in failed:
        text += cases
    text += "test result: %s. %d passed; %d failed; 0 ignored; 0 measured\n" % (
        "FAILED" if failed else "ok", passed, len(failed))
    if failed:
        text += "error: test failed, to rerun pass `-p modtool --lib`\nerror: 1 target failed:\n    `-p modtool --lib`\n"
    return (101 if failed else 0), text


COMPILE = (101, "error[E0308]: mismatched types\nerror: could not compile `modtool` (lib test)\n")
FLAKE = output(MENU)
GREEN = output(passed=1)


class Rerun(unittest.TestCase):
    def go(self, *results, name="modtool"):
        calls, left = [], list(results)

        def run(cmd):
            calls.append(cmd)
            return left.pop(0)

        with contextlib.redirect_stdout(io.StringIO()) as log:
            code = t.run_crate(name, "cargo", "x", 4, run)
        self.assertEqual(left, [], "every expected run happened")
        return code, calls, log.getvalue()

    def test_sole_flake_passes_on_rerun_alone(self):
        code, calls, log = self.go(FLAKE, GREEN)
        self.assertEqual(code, 0)
        self.assertIn("--no-fail-fast", calls[0])
        self.assertEqual(calls[1][-3:], ["--", "--exact", MENU])
        self.assertIn("RERUN 1 of 2", log)

    def test_flake_and_another_failure_is_red_at_once(self):
        self.assertEqual(self.go(output(MENU, OTHER))[0], 101)

    def test_other_failure_alone_is_red_at_once(self):
        self.assertEqual(self.go(output(OTHER))[0], 101)

    def test_compile_error_is_red_at_once(self):
        self.assertEqual(self.go(COMPILE)[0], 101)
        self.assertEqual(self.go((101, FLAKE[1] + COMPILE[1]))[0], 101)

    def test_crashed_target_beside_the_flake_is_red_at_once(self):
        crash = FLAKE[1].replace("1 target failed", "2 targets failed")
        self.assertEqual(self.go((101, crash))[0], 101)
        self.assertEqual(self.go((101, FLAKE[1] + "  process didn't exit successfully: x (signal: 11)\n"))[0], 101)

    def test_menu_test_failing_for_another_reason_is_red(self):
        self.assertEqual(self.go(output(MENU, cases=LAYOUT))[0], 101)
        self.assertEqual(self.go(output(MENU, cases=COST + LAYOUT))[0], 101)

    def test_rerun_failing_another_way_stops(self):
        code, calls, _ = self.go(FLAKE, output(MENU, cases=LAYOUT))
        self.assertEqual((code, len(calls)), (101, 2))

    def test_three_reds(self):
        code, calls, log = self.go(FLAKE, FLAKE, FLAKE)
        self.assertEqual((code, len(calls)), (101, 3))
        self.assertIn("RERUN 2 of 2", log)

    def test_rerun_that_ran_no_test_is_red(self):
        self.assertEqual(self.go(FLAKE, output(passed=0))[0], 1)

    def test_no_rerun_for_another_crate(self):
        self.assertEqual(self.go(FLAKE, name="crash")[0], 101)


# Build full 50491782448 (dev 2aaf7bf54), job longshot-crates: the api crate's one failure, its real panic lines
ASPECT = "settings::service::tests::a_saved_aspect_ratio_past_the_monitors_shape_reads_as_the_monitors_shape"
RACE = ("thread '%s' (22745) panicked at game/crates/api/src/settings/service.rs:2348:13:\n"
        "assertion `left == right` failed: 1728x1080, ultrawide=9\n  left: Some(Number(1))\n right: Some(Number(3))\n" % ASPECT)
WRITE = ("thread '%s' (22745) panicked at game/crates/api/src/settings/service.rs:2352:13:\n"
         "assertion `left == right` failed: 4\n  left: true\n right: false\n" % ASPECT)


def api_output(cases, passed=1045):
    code, text = output(ASPECT, passed=passed, cases="")
    return code, text.replace("test result:", cases + "test result:", 1)


class AspectRace(unittest.TestCase):
    go = Rerun.go

    def test_the_race_alone_passes_on_a_rerun_alone(self):
        code, calls, log = self.go(api_output(RACE), GREEN, name="api")
        self.assertEqual(code, 0)
        self.assertIn("--no-fail-fast", calls[0])
        self.assertEqual(calls[1][-3:], ["--", "--exact", ASPECT])
        self.assertIn("passed on rerun 1", log)

    def test_its_write_checks_failing_is_red_at_once(self):
        code, calls, _ = self.go(api_output(WRITE), name="api")
        self.assertEqual((code, len(calls)), (101, 1))

    def test_red_alone_too_is_red(self):
        code, calls, _ = self.go(api_output(RACE), api_output(RACE, 0), api_output(RACE, 0), name="api")
        self.assertEqual((code, len(calls)), (101, 3))

    def test_beside_another_failure_is_red_at_once(self):
        self.assertEqual(self.go(output(ASPECT, OTHER, cases=RACE), name="api")[0], 101)


# Build full 50044092952 (dev 1efa9a25c), job longshot-crates: the first run and both reruns, their real case lines
REAL = ("menu: a held scroll, an open dropdown, the pointer moving and typing cost the script almost nothing a frame "
        "(the engine's): AssertionError: every frame's script under %s ms: dropdown 0.000/0.000, held scroll "
        "0.000/0.000, hover 0.000/0.000, typing 0.000/0.000, search %s, narrowing %s\n")
RUNS = [output(MENU, cases=REAL % ("2.35", "0.120/3.878", "0.012/1.934")),
        output(MENU, passed=0, cases=REAL % ("3.93", "0.138/4.303", "0.016/1.996")),
        output(MENU, passed=0, cases=REAL % ("2.37", "0.126/3.840", "0.012/2.029"))]


class WorstFrameOnly(unittest.TestCase):
    go = Rerun.go

    def test_real_runs_pass_with_a_warning_of_the_numbers(self):
        code, calls, log = self.go(*RUNS)
        self.assertEqual((code, len(calls)), (0, 3))
        warning = [line for line in log.splitlines() if line.startswith("::warning::") and "single frames" in line]
        self.assertEqual(len(warning), 1, log)
        for text in ("run 1: limit 2.35 ms", "search 0.120/3.878", "run 2: limit 3.93 ms", "search 0.138/4.303",
                     "run 3: limit 2.37 ms", "narrowing 0.012/2.029"):
            self.assertIn(text, warning[0])

    def test_a_median_over_a_fifth_of_the_limit_is_red(self):
        grown = output(MENU, passed=0, cases=REAL % ("2.37", "0.600/3.840", "0.012/2.029"))
        for runs in ([grown, RUNS[1], RUNS[2]], [RUNS[0], grown, RUNS[2]], [RUNS[0], RUNS[1], grown]):
            code, _, log = self.go(*runs)
            self.assertEqual(code, 101)
            self.assertNotIn("single frames", log)

    def test_a_median_over_the_limit_is_red(self):
        over = output(MENU, cases=REAL % ("2.35", "2.500/3.878", "0.012/1.934"))
        self.assertEqual(self.go(over, RUNS[1], RUNS[2])[0], 101)

    def test_a_big_single_frame_is_red(self):
        hitch = output(MENU, passed=0, cases=REAL % ("2.37", "0.126/40.000", "0.012/2.029"))
        self.assertEqual(self.go(RUNS[0], RUNS[1], hitch)[0], 101)

    def test_another_assertion_or_failure_is_still_red(self):
        self.assertEqual(self.go(RUNS[0], output(MENU, passed=0, cases=LAYOUT))[0], 101)
        self.assertEqual(self.go(output(MENU, OTHER, cases=RUNS[0][1].split("test result")[0]))[0], 101)
        self.assertEqual(self.go((101, RUNS[0][1] + RUNS[0][1].splitlines()[1] + "\n"), )[0], 101)

    def test_an_unreadable_cost_line_is_red(self):
        odd = output(MENU, cases=REAL % ("2.35", "0.120/3.878", "n/a"))
        self.assertEqual(self.go(odd, RUNS[1], RUNS[2])[0], 101)

    def test_green_on_a_rerun_needs_no_warning(self):
        code, _, log = self.go(RUNS[0], GREEN)
        self.assertEqual(code, 0)
        self.assertNotIn("single frames", log)


if __name__ == "__main__":
    unittest.main()
