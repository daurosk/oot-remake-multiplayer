#!/usr/bin/env python3
"""Run the python tool tests from the one list tools/dev/pytools.json (design-dev-speed 3.2 item 3).

  python tools/dev/pytools.py                     every step for this OS, in parallel
  python tools/dev/pytools.py --changed origin/release-0140   only the steps whose area globs match a changed path
  python tools/dev/pytools.py --shard 2/4         the 2nd of 4 shards (balanced by each step's 'cost' seconds)
  python tools/dev/pytools.py --list              print the selection, run nothing

Each step is one process, exactly the command build.yml's python-tools job ran ('python' = this interpreter, a
'*' argument is expanded from the repository root like the shell did). Steps run side by side (-j, default the
number of CPU threads); a step that runs pytest with '-n auto' uses pytest-xdist inside. Exit 1 when any step failed.
--changed picks the whole list when a changed path matches a 'full' glob or matches no area at all.
Writes the seconds of each step to --times (default: build/pytools-times.json) so 'cost' can be refreshed.
Standard library only."""
import argparse
import concurrent.futures as cf
import glob
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIST = os.path.join(ROOT, "tools", "dev", "pytools.json")


def load(path=LIST):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def glob_re(pattern):
    """A path glob as a regex: '**' any depth (also none), '*' within one folder, '?' one character."""
    out, i = "", 0
    while i < len(pattern):
        if pattern.startswith("**/", i):
            out += "(?:.*/)?"
            i += 3
        elif pattern.startswith("**", i):
            out += ".*"
            i += 2
        elif pattern[i] == "*":
            out += "[^/]*"
            i += 1
        elif pattern[i] == "?":
            out += "[^/]"
            i += 1
        else:
            out += re.escape(pattern[i])
            i += 1
    return re.compile("^" + out + "$")


def matches(path, globs):
    return any(glob_re(g).match(path) for g in globs)


def this_os():
    return {"Windows": "windows", "Linux": "linux", "Darwin": "macos"}.get(platform.system(), platform.system().lower())


def for_os(steps, os_name):
    return [s for s in steps if s.get("os") in (None, os_name)]


def select_changed(data, steps, changed):
    """Steps whose area globs match a changed path; all steps when a path hits 'full' or no area (unknown input)."""
    changed = [p.replace("\\", "/") for p in changed if p.strip()]
    areas = data["areas"]
    hit = set()
    for p in changed:
        if matches(p, data.get("full", [])):
            return list(steps)
        found = {a for a, globs in areas.items() if matches(p, globs)}
        if not found:
            return list(steps)
        hit |= found
    return [s for s in steps if s["area"] in hit]


def shard(steps, i, n):
    """Shard i of n (1-based): longest-cost-first onto the least loaded shard; same input, same split."""
    if not 1 <= i <= n:
        raise ValueError("shard %d/%d out of range" % (i, n))
    load_, part = [0.0] * n, [[] for _ in range(n)]
    order = sorted(range(len(steps)), key=lambda k: (-float(steps[k].get("cost", 1)), k))
    for k in order:
        j = min(range(n), key=lambda x: (load_[x], x))
        part[j].append(k)
        load_[j] += float(steps[k].get("cost", 1))
    return [steps[k] for k in sorted(part[i - 1])]


def xdist_max():
    """The cap on xdist workers per pytest process: SQUADALA_XDIST_MAX (tools/dev/gate.ps1 sets it, default 4; ~30 gates
    at once with 8-16 workers each ran the machine out of commit, WinError 1455). 0 = no cap."""
    try:
        return max(0, int(os.environ.get("SQUADALA_XDIST_MAX", "0")))
    except ValueError:
        return 0


def capped(n):
    cap = xdist_max()
    return min(n, cap) if cap else n


def argv_of(step):
    if step.get("xdist"):
        # a plain unittest file ('python FILE -v') run by pytest with that many xdist workers: same TestCases,
        # proven equal counts (pytools_selftest checks the file has no load_tests)
        return [sys.executable, "-m", "pytest", step["run"][1], "-q", "-n", str(capped(int(step["xdist"]))), "-p", "no:cacheprovider"]
    out = []
    for k, a in enumerate(step["run"]):
        if k > 0 and step["run"][k - 1] in ("-n", "--numprocesses") and a.isdigit():
            out.append(str(capped(int(a))))
        elif k == 0 and a == "python":
            out.append(sys.executable)
        elif "*" in a and not a.startswith("-"):
            hits = sorted(os.path.relpath(p, ROOT).replace("\\", "/") for p in glob.glob(os.path.join(ROOT, a)))
            out.extend(hits or [a])
        else:
            out.append(a)
    return out


def skip_reason(step):
    if step.get("if_exists") and not os.path.exists(os.path.join(ROOT, step["if_exists"])):
        return "no " + step["if_exists"]
    for tool in step.get("needs", []):
        if not shutil.which(tool):
            return "no " + tool + " on PATH"
    return None


LOCKS = {}


def run_step(step, timeout):
    timeout = max(timeout, step.get("timeout", 0))   # a step may need longer than --timeout (pytools.json "timeout")
    why = skip_reason(step)
    if why:
        return step, "SKIP", 0.0, why
    if step.get("lock"):   # steps that share a folder they write and read (never side by side)
        with LOCKS.setdefault(step["lock"], threading.Lock()):
            return run_unlocked(step, timeout)
    return run_unlocked(step, timeout)


def run_unlocked(step, timeout):
    env = dict(os.environ)
    for k, v in step.get("env", {}).items():
        env[k] = os.pathsep.join(os.path.join(ROOT, x) for x in v.split(":")) if k == "PYTHONPATH" else v
    env.setdefault("PYTHONIOENCODING", "utf-8")
    env.setdefault("PYTEST_XDIST_AUTO_NUM_WORKERS", str(max(2, (os.cpu_count() or 4) // 2)))   # '-n auto' steps
    env["PYTEST_XDIST_AUTO_NUM_WORKERS"] = str(capped(int(env["PYTEST_XDIST_AUTO_NUM_WORKERS"])))
    # 'python' on PATH is this interpreter, as setup-python makes it in CI (the .ps1 steps call plain 'python')
    env["PATH"] = os.path.dirname(sys.executable) + os.pathsep + env.get("PATH", "")
    t = time.monotonic()
    # Output to a file, not a pipe: a process the step leaves behind keeps a pipe open and subprocess.run waits for it
    # forever (after a timeout too, on Windows); a timeout kills the step's whole tree (rc-kit-0141-2, code_tree.py).
    with tempfile.TemporaryFile() as f:
        p = subprocess.Popen(argv_of(step), cwd=ROOT, env=env, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
        try:
            rc = p.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            rc = None
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            else:
                p.kill()
            try:
                p.wait(timeout=30)
            except subprocess.TimeoutExpired:
                pass
        f.seek(0)
        out = f.read().decode("utf-8", "replace")
    if rc is None:
        return step, "TIMEOUT", time.monotonic() - t, out
    return step, ("PASS" if rc == 0 else "FAIL(%d)" % rc), time.monotonic() - t, out


def write_costs(seconds, path=LIST):
    """Rewrite pytools.json with 'cost' = the measured seconds (one decimal, at least 0.1); one step per line."""
    data = load(path)
    for s in data["steps"]:
        t = seconds.get(" ".join(s["run"]))
        if t is not None:
            s["cost"] = max(0.1, round(t, 1))
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(dumps(data))


def dumps(data):
    out = ["{"]
    keys = [k for k in data if k not in ("areas", "steps")]
    for k in keys:
        out.append(" %s: %s," % (json.dumps(k), json.dumps(data[k])))
    out.append(' "areas": {')
    out.append(",\n".join("  %s: %s" % (json.dumps(k), json.dumps(v)) for k, v in data["areas"].items()))
    out.append(" },")
    out.append(' "steps": [')
    out.append(",\n".join("  " + json.dumps(s) for s in data["steps"]))
    out.append(" ]")
    out.append("}")
    return "\n".join(out) + "\n"


def changed_paths(base):
    def git(*a):
        return subprocess.run(["git", "-C", ROOT] + list(a), check=True, stdout=subprocess.PIPE,
                              text=True).stdout.splitlines()
    mb = git("merge-base", base, "HEAD")[0]
    return sorted(set(git("diff", "--name-only", mb)))   # committed since the fork point + not yet committed


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--changed", metavar="BASE", help="only steps matching paths changed since BASE's merge base")
    ap.add_argument("--shard", metavar="I/N", help="run shard I of N")
    ap.add_argument("--os", default=this_os(), help="steps for this OS (default: this machine's)")
    ap.add_argument("-j", "--jobs", type=int, default=max(2, (os.cpu_count() or 4) // 2),
                    help="steps side by side (default half the CPU threads: the xdist steps use the rest)")
    ap.add_argument("--timeout", type=int, default=1200, help="seconds per step")
    ap.add_argument("--xdist-max", type=int, help="at most this many xdist workers per pytest (default $SQUADALA_XDIST_MAX, else no cap)")
    ap.add_argument("--list", action="store_true", help="print the selection, run nothing")
    ap.add_argument("--only", metavar="REGEX", help="only steps whose command matches REGEX")
    ap.add_argument("--skip", metavar="REGEX", help="leave out steps whose command matches REGEX")
    ap.add_argument("--no-network", action="store_true", help="skip steps marked network (they download)")
    ap.add_argument("--times", default=os.path.join(ROOT, "build", "pytools-times.json"))
    ap.add_argument("--write-costs", action="store_true",
                    help="after a full run, store each step's measured seconds as its 'cost' in pytools.json")
    a = ap.parse_args(argv)
    if a.xdist_max is not None:
        os.environ["SQUADALA_XDIST_MAX"] = str(a.xdist_max)

    data = load()
    steps = for_os(data["steps"], a.os)
    if a.no_network:
        steps = [s for s in steps if not s.get("network")]
    if a.only:
        steps = [s for s in steps if re.search(a.only, " ".join(s["run"]))]
    if a.skip:
        steps = [s for s in steps if not re.search(a.skip, " ".join(s["run"]))]
    if a.changed:
        paths = changed_paths(a.changed)
        steps = select_changed(data, steps, paths)
        print("pytools: %d changed path(s) since %s -> %d step(s)" % (len(paths), a.changed, len(steps)))
    if a.shard:
        i, n = (int(x) for x in a.shard.split("/"))
        steps = shard(steps, i, n)
    if a.list:
        for s in steps:
            print("%-6s %s" % (s.get("cost", "?"), " ".join(s["run"])))
        print("pytools: %d step(s)" % len(steps))
        return 0
    if not steps:
        print("pytools: nothing to run")
        return 0

    t0, results = time.monotonic(), []
    order = sorted(steps, key=lambda s: -float(s.get("cost", 1)))   # longest first: the wall time is the longest step
    with cf.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        for step, status, secs, out in (f.result() for f in cf.as_completed([ex.submit(run_step, s, a.timeout)
                                                                             for s in order])):
            results.append((step, status, secs, out))
            print("%-9s %6.1fs  %s" % (status, secs, " ".join(step["run"])), flush=True)
    wall = time.monotonic() - t0
    bad = [r for r in results if r[1] not in ("PASS", "SKIP")]
    for step, status, secs, out in bad:
        print("\n===== %s: %s\n%s" % (status, " ".join(step["run"]), out[-6000:]))
    try:
        os.makedirs(os.path.dirname(a.times), exist_ok=True)
        with open(a.times, "w", encoding="utf-8") as f:
            json.dump({"wall": round(wall, 1), "jobs": a.jobs, "steps": {" ".join(s["run"]): round(t, 1)
                                                                        for s, st, t, _ in results}}, f, indent=1)
    except OSError:
        pass
    if a.write_costs:
        write_costs({" ".join(s["run"]): t for s, st, t, _ in results if st == "PASS"})
    skipped = sum(1 for r in results if r[1] == "SKIP")
    print("pytools: %d passed, %d failed, %d skipped in %.1f s wall (%.1f s of step time, -j %d)"
          % (len(results) - len(bad) - skipped, len(bad), skipped, wall, sum(r[2] for r in results), a.jobs))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
