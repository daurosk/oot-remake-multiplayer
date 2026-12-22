#!/usr/bin/env python3
"""Longshot's own Rust crate tests on our patched tree (row tooling-ci-longshot-crates-0144).

  python3 -I tools/ci/longshot_crate_tests.py <patched Longshot source> --patches hookshot/patches-v4 --cache <folder>
         [--work <folder>] [--jobs N] [--list]

Runs `cargo test -p <crate>` for crash and for every Longshot crate a patch of --patches touches (the paths in its
diff headers: builder/crates/<dir>/ or game/crates/<dir>/), one crate per invocation (modtool turns on features the game's
crates must not see, so crates are never unified), with the pinned Rust and the crates Cargo.lock pins, offline, as
Longshot's own scripts/longshot_builder.py packages (same toolchain, linker, sysroot, shaderc). Every crate is run even
when an earlier one fails; exits 1 if any failed, naming each one. A FLAKY test that is a crate's only failure runs again
alone (at most twice), and the log says so. A WAITS test's one-shot check waits for its event while cargo runs.
--list prints the crates and runs nothing.
Python's standard library only (plus Longshot's scripts/, put on the path here)."""
import argparse
import glob
import os
import re
import shutil
import sys

ALWAYS = ("crash",)
# Upstream tests left out by name (cargo test's --skip), each with the reason it is no patch of ours: a test that fails
# on the unpatched pin too, or one that fails by the runner's timing. fix-ci-longshot-crates-tests-0144; re-check each at
# a new PIN-v4 (drop the entry once upstream fixed it).
SKIP = {
    "modtool": [
        ("testing_game::tests::a_system_mod_inspects_the_mods_beside_it_and_its_controls_are_listed",
         "stale upstream at the pin: Longshot 5d1c896db raised script::limits::MOD_FRAME_FAULT_NS from 8 to 50 ms and "
         "left this test's budgetUsed at 0.25 (2 ms of 8; 0.04 of 50); no patch touches game/crates/script or "
         "services/inspect.rs"),
        # (Longshot v4.2.0: the fps-counter case fails on the unpatched pin too, Build 50438888507 on stock v4.2.0)
        ("testing_game::tests::the_fps_counter_passes_its_tests_2",
         "stale upstream at the pin: v4.2.0's fps-counter 'Off by default' finds the renderer asked to measure on the "
         "fake game unpatched too; no patch touches game/mods/fps-counter or the testing game's renderer"),
    ],
    "longshot-game": [
        ("run_set::tests::a_benchmark_preset_fixes_the_graphics_tab",
         "the job's build has no glslang 16.6.0, so v4.2.0's api leaves system/crt out of the table (its warning) and "
         "the preset has no crt_filter row; fails on the unpatched pin too (Build 50438888507)"),
    ],
    "api": [
        ("settings::service::tests::the_aspect_ratio_and_the_output_resolution_move_each_other_from_the_menu",
         "upstream test race at the pin (fails on the unpatched v4.2.0 too, ('1920x1080', '1') for ('1440x1080', '3'), "
         "Build 50438888507): it reads host_sys::settings_link's process-wide fake capabilities that other api tests "
         "set and clear in parallel; alone and in a --test-threads=1 run of the whole lib it passes "
         "(fix-ci-crates-aspect-ratio-v4-tree-0144). Left out, not FLAKY: two FLAKY tests of one crate red in one run "
         "stay red"),
    ],
}
# Upstream examples whose own tests fail on the unpatched pin (v4.2.0, Build 50438888507: expressions has 6 cases with no
# slots, no Roll, no half speed; statues his head not tilted). The shard test of every example (every_example_passes_its_tests_N)
# takes the folders that have a test/ folder, so while cargo runs these two are left out by moving their test/ aside
# (restored after, no upstream file changed); the other examples of their shard run. Re-check at a new PIN-v4.
BROKEN_EXAMPLES = ("expressions", "statues")
EXAMPLES_DIR = os.path.join("docs", "modding", "examples")
ASIDE = "test.ci-skipped"

# Upstream test lines that ask once, at once, for something another test's child process may still hold: while cargo runs
# they wait for it with the product's own call (put back after, no upstream file changed; not a patches-v4 patch, which
# would change the players' builder for a test). crate -> [(file, the line's text, the text run, why)]. A text that is not
# there exactly once stops the job: re-check at a new PIN-v4 (drop the entry once upstream fixed it).
# fix-longshot-save-lock-flake-0153: Build full 51083787487 on dev 02ed8ea15, the only failure of 87, green on the re-run.
# On Linux the lock (flock) belongs to the open file, and a child another test is starting has a copy of it from its fork
# to its exec, so the lock lets go a moment after the drop (as upstream's own single.rs and build-driver's layout.rs
# tests say, and wait for). The game's start already waits so: build-driver play.rs takes it with take_within, SAVE_WAIT.
WAITS = {
    "longshot-builder": [
        ("builder/crates/longshot-builder/src/main.rs",
         "assert!(build_base::lock::SaveLock::take(&pack).unwrap().is_some());",
         "assert!(build_base::lock::SaveLock::take_within(&pack, build_base::lock::SAVE_WAIT).unwrap().is_some());",
         "game_serves_a_pack_under_the_same_save_lock_across_restarts waits for the save lock, as the game's start does"),
    ],
}


def put_waits(source, names, waits=None):
    """WAITS' lines of the crates names put in; what restore_waits takes. ValueError (nothing changed) when one is not
    there exactly once"""
    changed = {}
    for name in names:
        for path, old, new, _ in (WAITS if waits is None else waits).get(name, []):
            full = os.path.join(source, *path.split("/"))
            if full not in changed:
                with open(full, encoding="utf-8", newline="") as f:
                    text = f.read()
                changed[full] = [text, text]
            text = changed[full][1]
            if (text.count(old), text.count(new)) == (0, 1):  # a killed earlier local run left it in: put back after this one
                changed[full][0] = changed[full][0].replace(new, old)
            elif (text.count(old), text.count(new)) == (1, 0):
                changed[full][1] = text.replace(old, new)
            else:
                raise ValueError("%s: not there exactly once: %s" % (path, old))
    for full, (_, text) in changed.items():
        write_text(full, text)
    return {full: before for full, (before, _) in changed.items()}


def restore_waits(changed):
    for full, before in changed.items():
        write_text(full, before)


def write_text(path, text):
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def hide_examples(source, names=BROKEN_EXAMPLES):
    """Move each of names' test/ folder aside; the list of the ones moved"""
    moved = []
    for n in names:
        d = os.path.join(source, EXAMPLES_DIR, n)
        restore_examples([d])  # a killed earlier local run left its test/ aside: put it back first
        if os.path.isdir(os.path.join(d, "test")):
            os.rename(os.path.join(d, "test"), os.path.join(d, ASIDE))
            moved.append(d)
    return moved


def restore_examples(moved):
    for d in moved:
        if os.path.isdir(os.path.join(d, ASIDE)) and not os.path.exists(os.path.join(d, "test")):
            os.rename(os.path.join(d, ASIDE), os.path.join(d, "test"))


# Tests that fail by chance on a busy runner but also hold real checks, so they are not left out: when one is the ONLY
# failure of its crate it runs again, alone, at most RERUNS times; still red = the job is red. Re-check at a new PIN-v4.
FLAKY = {
    "api": [
        # (fix-ci-crates-aspect-ratio-v4-tree-0144: Build full 50491782448 on dev 2aaf7bf54, the only failure of 1046;
        # green on 60c24548b, the same pin, patches-v4 and skips. Its second and first loops read the stand-in renderer's
        # capabilities, one process-wide slot (host_sys::settings_link::fake_set) that upstream's settings_host, i18n and
        # loader tests set and clear under settings_host::FAKE_RENDERER, a lock this and the other service tests do not take,
        # on cargo's parallel test threads;
        # caps cleared under it read "1728x1080, ultrawide=9" as 1, not 3. No patch of patches-v4 calls fake_set.)
        ("settings::service::tests::a_saved_aspect_ratio_past_the_monitors_shape_reads_as_the_monitors_shape",
         "upstream test race: another api test sets or clears host_sys::settings_link's process-wide fake capabilities "
         "while it reads them; alone it holds"),
    ],
    "modtool": [
        ("testing_game::tests::the_menu_passes_its_tests",
         "upstream timing: a worst-frame cost limit beside the menu's layout checks (4.49 > 4.11 ms, 3.54 ms in Build "
         "full 50005080819)"),
    ],
}
RERUNS = 2
# After the reruns, the menu's frame cost still red only by single frames (tooling-modtool-time-flake-2-0144): the case
# prints each measure's "median/most" ms and the limit (2 ms x cpuScale). Build full 50044092952 (1efa9a25c) failed all
# three runs on search's worst frame (3.878 / 4.303 / 3.840 ms; medians 0.120 / 0.138 / 0.126 under 2.35 / 3.93 / 2.37)
# while 49eb60a3d, the same patches-v4, passed on another runner; no patch touches the menu's search. When EVERY run
# failed only so and every median is under MEDIAN_SHARE of its limit, the job passes with a warning; a median over it
# (the script's cost grew) stays red.
MEDIAN_SHARE = 0.2
# and no single frame may reach MOST_LIMITS x its limit (the real runs: at most 1.65 x): a big hitch a patch adds stays red
MOST_LIMITS = 3
COST_RE = re.compile(r"every frame's script under (\d+(?:\.\d+)?) ms: (.+?)\s*$")
MEASURE_RE = re.compile(r"^(.+?) (\d+(?:\.\d+)?)/(\d+(?:\.\d+)?)$")
# Each FLAKY test's one failure line (its prefix) and what that line must hold to be the flake: the menu test is a whole
# TypeScript suite, one "menu: " line per failed case, only its frame-cost limit, alone, is the flake; the aspect-ratio
# test's race shows only in an assertion of a "<size>, ultrawide=<line>" or "ultrawide=<line>" case (a failure of its
# options_lines checks, "{v}", is no race and stays red)
MENU = "testing_game::tests::the_menu_passes_its_tests"
ASPECT = "settings::service::tests::a_saved_aspect_ratio_past_the_monitors_shape_reads_as_the_monitors_shape"
ONLY = {MENU: ("menu: ", "every frame's script under "), ASPECT: ("assertion `left == right` failed: ", "ultrawide=")}
FAILED_RE = re.compile(r"^test (.+?) \.\.\. FAILED\s*$", re.M)
RESULT_RE = re.compile(r"^test result: \w+\. (\d+) passed; (\d+) failed;", re.M)
DIR_RE = re.compile(r"^(?:---|\+\+\+) [ab]/((?:builder|game)/crates/[^/\s]+)/")
NAME_RE = re.compile(r"^name\s*=\s*\"([^\"]+)\"", re.M)


def touched_dirs(patch_dir):
    """The crate folders (builder/crates/<dir>, crates/<dir>) any patch in patch_dir has a diff header in, sorted"""
    found = set()
    for path in sorted(glob.glob(os.path.join(patch_dir, "*.patch"))):
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = DIR_RE.match(line)
                if m:
                    found.add(m.group(1))
    return sorted(found)


def package_name(source, folder):
    """The [package] name in folder's Cargo.toml, or None when the folder has none (a crate the patch adds is there
    after patching; a missing one is a pin the patches no longer fit)"""
    toml = os.path.join(source, folder, "Cargo.toml")
    if not os.path.isfile(toml):
        return None
    with open(toml, encoding="utf-8") as f:
        text = f.read()
    package = text.split("[package]", 1)
    if len(package) < 2:
        return None
    m = NAME_RE.search(package[1])
    return m.group(1) if m else None


def crates(source, patch_dir):
    """(names to test, folders without a Cargo.toml): crash first, then what the patches touch"""
    names, missing = [], []
    for folder in ["builder/crates/" + c for c in ALWAYS] + touched_dirs(patch_dir):
        name = package_name(source, folder)
        if name is None:
            missing.append(folder)
        elif name not in names:
            names.append(name)
    return names, missing


def llvm_path(llvm_bin, work, path):
    """(PATH for the tests, whether LONGSHOT_NO_CLANG=1): tools.lock's llvm first, with an lld-link beside it.

    The tests that compile or link for real take the first "clang" on PATH and say LONGSHOT_NO_CLANG=1 only when there
    is none (build-compile's toolchain and prepare tests, longshot-builder's site_hooks). The ubuntu-22.04 runner HAS
    one, /usr/bin/clang 14: it cannot read the site hooks' opaque-pointer IR ("expected type", Build full 49795029657)
    and has no lld, so the switch alone never applies. tools.lock's llvm (clang + ld.lld: the packager's own) goes in
    front, and the Windows link's lld-link (clang -fuse-ld=lld for an msvc target; the bundle has none, posix_spawn
    failed in 49825125528) is its ld.lld by that name: lld picks its flavour by the name it is run as. A bundle with no
    clang or no ld.lld: the PATH as it was, and the switch."""
    clang, lld = (shutil.which(n, path=llvm_bin) for n in ("clang", "ld.lld"))
    if clang is None or lld is None:
        print("longshot_crate_tests: no clang and ld.lld in %s: LONGSHOT_NO_CLANG=1" % llvm_bin)
        return path, True
    alias = os.path.join(work, "lld-link-bin")
    os.makedirs(alias, exist_ok=True)
    link = os.path.join(alias, "lld-link")
    if not os.path.lexists(link):
        os.symlink(os.path.realpath(lld), link)
    print("longshot_crate_tests: clang, ld.lld from %s, lld-link -> %s" % (llvm_bin, os.path.realpath(lld)))
    return os.pathsep.join([llvm_bin, alias, path]), False


def cargo_env(lb, rt, cache, work):
    """The environment and cargo path of longshot_builder.cmd_packager (pinned Rust, offline crates, tools.lock's clang
    against its sysroot), for tests: same linker and shaderc, so what links in the packager links here"""
    triple = lb.TARGETS["linux"]
    tools = os.path.join(cache, "link-tools")
    linker = os.path.join(lb.lock_tool("llvm", "linux-x64", os.path.join(tools, "llvm"), cache), "bin", "clang")
    sysroot = lb.lock_tool("sysroot", "linux-x64", os.path.join(tools, "sysroot"), cache)
    bin_dir = rt.toolchain(cache, "linux")
    home = lb.offline_cargo_home(cache, work)
    under = triple.replace("-", "_")
    flags, cxx = lb.linux_link(linker, sysroot, work, under)
    env = dict(os.environ)
    path, no_clang = llvm_path(os.path.dirname(linker), work, env.get("PATH", ""))
    if no_clang:
        env["LONGSHOT_NO_CLANG"] = "1"
    env.update({
        "PATH": os.pathsep.join([bin_dir, path]),
        "RUSTC": os.path.join(bin_dir, "rustc"),
        "CARGO_HOME": home,
        "CARGO_TARGET_DIR": os.path.join(work, "target"),
        "CARGO_TARGET_%s_LINKER" % under.upper(): linker,
        "CXXSTDLIB_" + under: "",
        "SHADERC_LIB_DIR": lb.shaderc_lib("linux", cache),
        "CARGO_PROFILE_TEST_DEBUG": "false",
        "CARGO_PROFILE_DEV_DEBUG": "false",
        "CARGO_ENCODED_RUSTFLAGS": "\x1f".join(["-C", "link-arg=-Wl,--build-id=none"] + flags),
    })
    env.update(cxx)
    for k in ("RUSTUP_TOOLCHAIN", "CARGO_BUILD_TARGET", "RUSTFLAGS"):
        env.pop(k, None)
    return os.path.join(bin_dir, "cargo"), triple, env


def cargo_cmd(cargo, name, triple, jobs=0):
    """The cargo test command of crate name: SKIP's tests of it left out by their exact names"""
    cmd = [cargo, "test", "--locked", "--offline", "-p", name, "--target", triple] + (
        ["--jobs", str(jobs)] if jobs else [])
    skips = sum((["--skip", test] for test, _ in SKIP.get(name, [])), [])
    if name in FLAKY:
        cmd.append("--no-fail-fast")  # so a flaky failure in one target does not leave the later targets unrun
    return cmd + (["--", "--exact"] + skips if skips else [])


def sole_flake(name, output):
    """The FLAKY test that is the one and only thing wrong in output (cargo test --no-fail-fast of crate name), or None:
    exactly one test failed, it is in FLAKY, for its ONLY reason, its one target failed as tests do, and nothing crashed
    or failed to build"""
    failed = FAILED_RE.findall(output)
    if len(failed) != 1 or failed[0] not in [test for test, _ in FLAKY.get(name, [])]:
        return None
    if sum(int(n) for _, n in RESULT_RE.findall(output)) != 1 or "error: 1 target failed" not in output:
        return None
    if "could not compile" in output or "process didn't exit successfully" in output:
        return None
    prefix, marker = ONLY[failed[0]]
    cases = [line for line in output.splitlines() if line.startswith(prefix)]
    return failed[0] if len(cases) == 1 and marker in cases[0] else None


def worst_frame_only(output):
    """(limit ms, [(measure, median, most)]) of the one "menu: " frame-cost case in output when only single frames are
    over: every median under MEDIAN_SHARE of the limit, some most over it, none at MOST_LIMITS x it; else None"""
    cases = [line for line in output.splitlines() if line.startswith(ONLY[MENU][0])]
    m = COST_RE.search(cases[0]) if len(cases) == 1 else None
    if m is None:
        return None
    limit, measures = float(m.group(1)), []
    for part in m.group(2).split(", "):
        p = MEASURE_RE.match(part.strip())
        if p is None:
            return None
        measures.append((p.group(1), float(p.group(2)), float(p.group(3))))
    if not measures or any(med >= MEDIAN_SHARE * limit for _, med, _ in measures):
        return None
    if not limit <= max(most for _, _, most in measures) < MOST_LIMITS * limit:
        return None
    return limit, measures


def run_crate(name, cargo, triple, jobs, run):
    """The exit code of crate name's tests; run(cmd) -> (exit code, output). A sole FLAKY failure runs again alone"""
    code, output = run(cargo_cmd(cargo, name, triple, jobs))
    test = sole_flake(name, output) if code else None
    if test is None:
        return code
    why = dict(FLAKY[name])[test]
    costs = [worst_frame_only(output)] if test == MENU else [None]
    alone = [cargo, "test", "--locked", "--offline", "-p", name, "--target", triple] + (
        ["--jobs", str(jobs)] if jobs else []) + ["--no-fail-fast", "--", "--exact", test]
    for attempt in range(1, RERUNS + 1):
        print("::warning::RERUN %d of %d: %s: %s was the only failure (%s); running it again alone" % (
            attempt, RERUNS, name, test, why), flush=True)
        code, output = run(alone)
        passed = sum(int(n) for n, _ in RESULT_RE.findall(output))
        if code == 0 and passed == 1:
            print("longshot_crate_tests: %s: %s passed on rerun %d" % (name, test, attempt), flush=True)
            return 0
        if code == 0:
            print("::error::%s: the rerun of %s ran %d tests, not 1" % (name, test, passed))
            return 1
        if sole_flake(name, output) != test:
            return code  # the rerun failed in another way: not the flake
        costs.append(worst_frame_only(output) if test == MENU else None)
    if all(costs):
        print("::warning::%s: %s failed %d times only by single frames over its limit, every median under %g of it "
              "(upstream timing on this runner, not a patch): %s" % (
                  name, test, len(costs), MEDIAN_SHARE, "; ".join(
                      "run %d: limit %.2f ms, %s" % (i + 1, limit, ", ".join(
                          "%s %.3f/%.3f" % m for m in measures)) for i, (limit, measures) in enumerate(costs))),
              flush=True)
        return 0
    return code


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("source", help="Longshot's source with our patches applied")
    p.add_argument("--patches", default="hookshot/patches-v4")
    p.add_argument("--cache", default="")
    p.add_argument("--work", default="")
    p.add_argument("--jobs", type=int, default=0)
    p.add_argument("--list", action="store_true")
    a = p.parse_args(argv)
    source = os.path.abspath(a.source)
    names, missing = crates(source, a.patches)
    for folder in missing:
        print("longshot_crate_tests: %s has no Cargo.toml in the patched tree (skipped)" % folder)
    print("longshot_crate_tests: %d crates: %s" % (len(names), " ".join(names)), flush=True)
    if a.list:
        return 0
    if not names or "crash" not in names:
        print("::error::no crash crate in the patched tree: the pin and the patches no longer fit")
        return 1
    if not a.cache:
        print("--cache is needed to run")
        return 2
    import subprocess
    sys.path.insert(0, os.path.join(source, "scripts"))
    import longshot_builder as lb  # noqa: E402
    import rust_toolchain as rt  # noqa: E402
    cache = os.path.abspath(a.cache)
    work = os.path.abspath(a.work or cache + "-work")
    cargo, triple, env = cargo_env(lb, rt, cache, work)
    def run(cmd):
        """cmd's output printed as it comes and returned with its exit code"""
        lines = []
        with subprocess.Popen(cmd, cwd=source, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              encoding="utf-8", errors="replace") as proc:
            for line in proc.stdout:
                print(line, end="", flush=True)
                lines.append(line)
        return proc.returncode, "".join(lines)

    failed = []
    try:
        waits = put_waits(source, names)
    except (OSError, ValueError) as e:
        print("::error::longshot_crate_tests: WAITS no longer fits the pin: %s" % e)
        return 1
    moved = hide_examples(source) if "modtool" in names else []
    for d in moved:
        print("longshot_crate_tests: example %s left out (its tests fail on the unpatched pin too)" % os.path.basename(d))
    try:
        failed = run_all(names, run, cargo, triple, a.jobs)
    finally:
        restore_examples(moved)
        restore_waits(waits)
    print("longshot_crate_tests: %d of %d crates passed%s" % (
        len(names) - len(failed), len(names), "; FAILED: " + " ".join(failed) if failed else ""))
    return 1 if failed else 0


def run_all(names, run, cargo, triple, jobs):
    failed = []
    for name in names:
        for test, why in SKIP.get(name, []):
            print("longshot_crate_tests: %s: %s left out: %s" % (name, test, why))
        for _, _, _, why in WAITS.get(name, []):
            print("longshot_crate_tests: %s: %s" % (name, why))
        print("::group::cargo test -p %s" % name, flush=True)
        code = run_crate(name, cargo, triple, jobs, run)
        print("::endgroup::", flush=True)
        if code:
            failed.append(name)
            print("::error::cargo test -p %s failed (exit %d)" % (name, code), flush=True)
    return failed


if __name__ == "__main__":
    sys.exit(main())
