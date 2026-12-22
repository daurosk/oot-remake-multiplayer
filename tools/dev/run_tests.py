#!/usr/bin/env python3
"""tools/dev/run_tests.py: the C++ tests of a build folder in seconds (design-build-seconds-0144 3.1, row bs-1).

ctest with doctest_discover_tests starts a test program once per case (7,274 starts, 157-2,117 s). Configured with
-DCOOP_CTEST_DISCOVER=OFF (tools/dev/dev-build.ps1 does), each doctest program is ONE ctest test labelled
doctest_program. This runner reads ctest's own list (ctest --show-only=json-v1), lists the cases of each such program
(--list-test-cases, 0.1 s), cuts them into contiguous --first/--last ranges balanced by the case times of the last run
(<build>/run-tests-times.json, from doctest's --duration), and runs the ranges largest first on --jobs processes. Every
other ctest test (server start/stop, coop_test, exefs join) runs through ctest -LE doctest_program -j 1 in one of the
--jobs slots (first: exefs alone takes a minute or more; never more than --jobs processes at once, as ctest -j), with
its own properties (PASS_REGULAR_EXPRESSION, WILL_FAIL, ENVIRONMENT, TIMEOUT). A range that ran fewer cases than it
holds fails (a crash loses no case silently). A failed range runs once more in the same order (same neighbours, so a
case that leaks state fails again); passing then, it counts as passed and its first failure is printed as RETRIED
(timing cases on a full PC). --no-retry: no second run.

With no doctest_program test (a build configured with discovery ON) it runs plain ctest, as before.
-tc/--test-case <doctest wildcards> replaces 'ctest -R' (the ctest-only tests are then skipped).
Prints at the end: run_tests: <pct>% tests passed, <failed> tests failed out of <total> (...)
Exit: 0 all passed, 1 a test failed, 2 usage / no build. Standard library only."""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

LABEL = "doctest_program"
TIMES_FILE = "run-tests-times.json"
LOG_DIR = "run-tests"
DURATION_RE = re.compile(r"^(\d+\.\d+) s: (.*)$")
SEPARATOR_RE = re.compile(r"^={20,}\s*$")
SUMMARY_RE = re.compile(r"test cases:\s*(\d+)\s*\|\s*(\d+) passed\s*\|\s*(\d+) failed")
# (ctest 3.x/4.x print "100% tests passed, 0 tests failed out of 13"; newer ones "100% tests passed out of 13")
CTEST_SUMMARY_RE = re.compile(r"(\d+)% tests passed(?:, (\d+) tests? failed)? out of (\d+)")
DEFAULT_COST = 0.01


def ctest_tests(data):
    """(programs, others) from ctest --show-only=json-v1: programs = doctest_program tests as dicts."""
    programs, others = [], []
    for t in data.get("tests", []):
        props = {p.get("name"): p.get("value") for p in t.get("properties", [])}
        labels = props.get("LABELS") or []
        if isinstance(labels, str):
            labels = [labels]
        if LABEL not in labels:
            others.append(t.get("name", "?"))
            continue
        command = t.get("command") or []
        env = props.get("ENVIRONMENT") or []
        if isinstance(env, str):
            env = [env]
        cwd = props.get("WORKING_DIRECTORY") or (os.path.dirname(command[0]) if command else None)
        timeout = props.get("TIMEOUT")
        programs.append({"name": t.get("name", "?"), "command": command, "cwd": cwd, "env": env,
                         "timeout": float(timeout) if timeout else None})
    return programs, others


def parse_list(text):
    """The case names doctest's --list-test-cases printed, in run order."""
    lines = text.splitlines()
    try:
        k = next(i for i, l in enumerate(lines) if "listing all test case names" in l)
    except StopIteration:
        raise ValueError("no doctest case list in the output:\n" + text[-2000:])
    k += 1
    if k < len(lines) and SEPARATOR_RE.match(lines[k]):
        k += 1
    names = []
    while k < len(lines) and not SEPARATOR_RE.match(lines[k]):
        names.append(lines[k])
        k += 1
    return names


def parse_durations(text):
    """[(name, seconds)] of every case the output says ended (doctest --duration=true)."""
    out = []
    for line in text.splitlines():
        m = DURATION_RE.match(line.rstrip("\r"))
        if m:
            out.append((m.group(2), float(m.group(1))))
    return out


def without_subcase_stack(block):
    """A case's lines without doctest's "DEEPEST SUBCASE STACK REACHED" header and the indented names under it."""
    out, stack = [], False
    for line in block:
        if line.startswith("DEEPEST SUBCASE STACK REACHED"):
            stack = True
        elif not (stack and line.startswith("  ")):
            stack = False
            out.append(line)
    return out


def failure_text(text):
    """The output without the per-case duration lines and the case headers that carry nothing else. A passed case with
    subcases has more header under --duration ("DEEPEST SUBCASE STACK REACHED ..." and the subcases' names): that is no
    failure either (it read as one: "rogue_hud_test 544 failed", fix-flaky-ctest-trio-0152)."""
    blocks, cur = [], []
    for line in text.splitlines():
        if SEPARATOR_RE.match(line):
            blocks.append(cur)
            cur = []
        else:
            cur.append(line)
    blocks.append(cur)
    keep = []
    for b in blocks:
        rest = [l for l in without_subcase_stack(b) if l.strip() and not DURATION_RE.match(l.rstrip("\r"))
                and not l.startswith("TEST CASE:") and not re.match(r"^.+(\(\d+\)|:\d+):\s*$", l)]
        if any("): MESSAGE: " in l for l in rest) and not any("ERROR:" in l for l in rest):
            continue   # (what a passed case says: enough of them pushed the failure itself out of the printed tail)
        if rest:
            keep.append("\n".join(l for l in b if not DURATION_RE.match(l.rstrip("\r"))).strip("\n"))
    return ("\n" + "=" * 79 + "\n").join(keep)


def partition(costs, pieces):
    """Contiguous [(first, last, cost)] (0-based, inclusive) with about equal cost: no piece past the one case that is
    longer than the share. Every index is in exactly one range."""
    n = len(costs)
    if n == 0:
        return []
    pieces = max(1, min(pieces, n))
    total = float(sum(costs))
    ranges, start, acc, done = [], 0, 0.0, 0.0
    for i, c in enumerate(costs):
        left = pieces - len(ranges)
        if acc > 0 and left > 1 and n - i >= left - 1:
            target = (total - done) / left
            if acc + c - target > target - acc:   # this case would overshoot more than stopping short
                ranges.append((start, i - 1, acc))
                done += acc
                start, acc = i, 0.0
        acc += c
    ranges.append((start, n - 1, acc))
    return ranges


def range_ok(rc, out, size):
    """A range passed: exit 0, doctest's summary, and every case of it ended."""
    return rc == 0 and bool(SUMMARY_RE.findall(out)) and len(parse_durations(out)) == size


def costs_of(names, times):
    known = sorted(times[n] for n in names if n in times)
    default = known[len(known) // 2] if known else DEFAULT_COST
    return [max(times.get(n, default), 0.001) for n in names]


def load_times(path):
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def save_times(path, data):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=0, sort_keys=True)
    for attempt in range(5):   # (Windows: a scanner may hold the old file for a moment)
        try:
            os.replace(tmp, path)
            return
        except PermissionError:
            if attempt == 4:
                raise
            time.sleep(0.2)


def child_env(extra):
    env = dict(os.environ)
    for kv in extra:
        k, _, v = kv.partition("=")
        if k:
            env[k] = v
    return env


def run(cmd, cwd, env, timeout):
    t0 = time.monotonic()
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
        rc, out = p.returncode, p.stdout
    except subprocess.TimeoutExpired as e:
        rc, out = "timeout", (e.stdout or b"") + ("\n[run_tests] TIMEOUT after %s s\n" % timeout).encode()
    except OSError as e:
        rc, out = "start", ("[run_tests] could not start %s: %s\n" % (cmd[0], e)).encode()
    return rc, out.decode("utf-8", "replace"), time.monotonic() - t0


def no_error_boxes():
    """No Windows hard-error boxes (they take focus from the owner's game): every test program inherits the mode."""
    if sys.platform == "win32":
        import ctypes
        k32 = ctypes.windll.kernel32
        k32.SetErrorMode(k32.SetErrorMode(0x8003) | 0x8003)


def main(argv=None, runner=run):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--jobs", "-j", type=int, default=min(8, os.cpu_count() or 2))
    ap.add_argument("-tc", "--test-case", default="", help="doctest case wildcards (comma separated), like 'ctest -R'")
    ap.add_argument("--timeout", type=float, default=1500.0, help="seconds per process (ctest's default)")
    ap.add_argument("--pieces", type=int, default=0, help="ranges in all (default 3 per job)")
    ap.add_argument("--no-retry", dest="retry", action="store_false",
                    help="a failed range is not run again (default: once more, same order, to tell timing from state)")
    ap.add_argument("--ctest", default=shutil.which("ctest") or "ctest")
    ap.add_argument("-R", dest="ctest_regex", default=None, help=argparse.SUPPRESS)
    a = ap.parse_args(argv)
    if a.ctest_regex is not None:
        print("run_tests: -R is ctest's; give -tc '<doctest wildcard>' (or set COOP_CTEST_DISCOVER=1 for ctest)")
        return 2
    build = os.path.abspath(a.build_dir)
    jobs = max(1, a.jobs)
    no_error_boxes()
    t0 = time.monotonic()
    ctest_base = [a.ctest, "--test-dir", build]

    rc, out, _ = runner(ctest_base + ["--show-only=json-v1"], build, None, 120)
    try:
        programs, others = ctest_tests(json.loads(out[out.index("{"):]))
    except ValueError:
        print("run_tests: ctest --show-only=json-v1 failed in %s:\n%s" % (build, out[-2000:]))
        return 2
    if not programs:
        # discovery ON (or an older tree): ctest as before
        print("run_tests: no %s test in %s: plain ctest -j %d" % (LABEL, build, jobs))
        cmd = ctest_base + ["--output-on-failure", "--interactive-debug-mode", "0", "-j", str(jobs)]
        if a.test_case:
            cmd += ["-R", a.test_case]
        rc, out, _ = runner(cmd, build, None, None)
        print(out, end="")
        return 0 if rc == 0 else 1

    times_path = os.path.join(build, TIMES_FILE)
    times = load_times(times_path)
    logs = os.path.join(build, LOG_DIR)
    os.makedirs(logs, exist_ok=True)
    for f in os.listdir(logs):
        if f.endswith(".log"):
            os.remove(os.path.join(logs, f))
    filt = ["--test-case=" + a.test_case] if a.test_case else []

    # 1. list every program's cases (in the order the ranges count them)
    listed, failed_lines = [], []
    for p in programs:
        if not p["command"]:
            failed_lines.append("%s: not built (ctest has no command for it)" % p["name"])
            continue
        rc, out, _ = runner(p["command"] + ["--list-test-cases", "--no-colors=true"] + filt, p["cwd"],
                            child_env(p["env"]), 120)
        try:
            names = parse_list(out)
        except ValueError as e:
            failed_lines.append("%s: listing failed (exit %s): %s" % (p["name"], rc, e))
            continue
        key = p["name"]
        listed.append((p, names, costs_of(names, times.get(key, {})), key))

    # 2. ranges: pieces shared by the programs' total cost
    grand = sum(sum(c) for _, _, c, _ in listed) or 1.0
    want = a.pieces or jobs * 3
    tasks = []
    for p, names, costs, key in listed:
        k = max(1, round(want * sum(costs) / grand))
        for first, last, cost in partition(costs, k):
            tasks.append((cost, p, names, key, first, last))
    tasks.sort(key=lambda t: -t[0])

    def shard(i, task):
        cost, p, names, key, first, last = task
        cmd = p["command"] + ["--first=%d" % (first + 1), "--last=%d" % (last + 1), "--duration=true",
                              "--no-colors=true", "--no-intro=true"] + filt
        rc, out, secs = runner(cmd, p["cwd"], child_env(p["env"]), p["timeout"] or a.timeout)
        with open(os.path.join(logs, "%s-%03d.log" % (key, i)), "w", encoding="utf-8") as f:
            f.write(" ".join(cmd) + "\n" + out)
        first_try = None
        if a.retry and not range_ok(rc, out, last - first + 1):
            # The same range again, same order, same neighbours: a case that leaks state into a later one fails
            # again; one that passes now failed on time (a full PC). Its first failure is still printed (RETRIED).
            first_try = (rc, out)
            rc, out, more = runner(cmd, p["cwd"], child_env(p["env"]), p["timeout"] or a.timeout)
            secs += more
            with open(os.path.join(logs, "%s-%03d-retry.log" % (key, i)), "w", encoding="utf-8") as f:
                f.write(" ".join(cmd) + "\n" + out)
        return task, rc, out, secs, first_try

    def others_run():
        if not others or a.test_case:
            return None
        cmd = ctest_base + ["--output-on-failure", "--interactive-debug-mode", "0", "-LE", LABEL,
                            "-j", "1"]
        return runner(cmd, build, None, None)

    with ThreadPoolExecutor(max_workers=jobs) as shards:
        # one slot of the --jobs, taken first (the longest task): at most --jobs processes at once, as ctest -j had;
        # a third busy process beside two ranges starved timing cases on a full PC (playtest Pause(2s), 12-14)
        other_f = shards.submit(others_run)
        futs = [shards.submit(shard, i, t) for i, t in enumerate(tasks)]
        results = [f.result() for f in futs]
        doctest_s = time.monotonic() - t0
        other = other_f.result()

    # 3. results
    cases = failed = 0
    new_times = {}
    retried = []
    for (cost, p, names, key, first, last), rc, out, secs, first_try in results:
        size = last - first + 1
        if first_try is not None and range_ok(rc, out, size):
            retried.append("%s cases %d-%d: failed (exit %s), passed when run again in the same order\n%s" % (
                p["name"], first + 1, last + 1, first_try[0], failure_text(first_try[1])[-3000:]))
        ended = parse_durations(out)
        for n, s in ended:
            new_times.setdefault(key, {})[n] = s
        m = SUMMARY_RE.findall(out)
        bad = int(m[-1][2]) if m else 0
        if rc != 0 or len(ended) != size or not m:
            bad = max(bad, size - len(ended), 1)
            failed_lines.append("%s cases %d-%d (%s ... %s): exit %s, %d of %d ended, %.1f s\n%s" % (
                p["name"], first + 1, last + 1, names[first], names[last], rc, len(ended), size, secs,
                failure_text(out)[-6000:]))
        cases += size
        failed += min(bad, size)
    for key, t in new_times.items():
        times.setdefault(key, {}).update(t)
    if new_times:
        try:
            save_times(times_path, times)
        except OSError as e:
            print("run_tests: times not saved: %s" % e)
    failed += sum(1 for l in failed_lines if ": not built" in l or "listing failed" in l)

    other_total = 0
    if other is not None:
        rc, out, _ = other
        m = CTEST_SUMMARY_RE.findall(out)
        if m:
            other_total, other_failed = int(m[-1][2]), int(m[-1][1] or 0)
        else:
            other_total, other_failed = len(others), len(others)
        if rc != 0:
            other_failed = max(other_failed, 1)
            failed_lines.append("ctest -LE %s: exit %s\n%s" % (LABEL, rc, out[-6000:]))
        failed += other_failed
    for l in retried:
        print("RETRIED " + l + "\n")
    for l in failed_lines:
        print("FAILED " + l + "\n")
    total = cases + other_total
    pct = 100 if total == 0 else int((total - failed) * 100 // total)
    print("run_tests: %d%% tests passed, %d tests failed out of %d (%d doctest cases of %d programs in %d ranges on "
          "%d processes, %d ctest tests%s%s) %.1f s (doctest cases done at %.1f s)" % (
              pct, failed, total, cases, len(listed), len(tasks), jobs, other_total,
              ", -tc " + a.test_case if a.test_case else "",
              # (in the one line dev-build and the gate print: a pass that needed a second run is never silent)
              ", %d range%s RETRIED" % (len(retried), "" if len(retried) == 1 else "s") if retried else "",
              time.monotonic() - t0, doctest_s))
    return 1 if failed or failed_lines else 0


if __name__ == "__main__":
    sys.exit(main())
