#!/usr/bin/env python3
"""Run the python tool tests from the one list tools/dev/pytools.json (design-dev-speed 3.2 item 3).

  python tools/dev/pytools.py                     every step for this OS, in parallel
  python tools/dev/pytools.py --changed origin/release-0140   only the steps whose area globs match a changed path
  python tools/dev/pytools.py --shard 2/4         the 2nd of 4 shards (balanced by each step's 'cost' seconds)
  python tools/dev/pytools.py --list              print the selection, run nothing

Each step is one process, exactly the command build.yml's python-tools job ran ('python' = this interpreter, a
'*' argument is expanded from the repository root like the shell did). Steps run side by side (-j; default scales with
memory: 1 job per 3 GB of free commit (Linux: MemAvailable), at least 1, at most half the CPU threads and
COOP_PYTOOLS_MAX_JOBS); a step that runs pytest with '-n auto' uses pytest-xdist inside, and each such step gets at
most max(2, jobs) workers (with an explicit -j too). Exit 1 when any step failed.
--changed picks the whole list when a changed path matches a 'full' glob or matches no area at all.
Writes the seconds of each step to --times (default: build/pytools-times.json) so 'cost' can be refreshed.
Result cache (row bs-2, design-build-seconds-0144 3.2): a python step runs with tools/dev/pytrace on PYTHONPATH, which
records every file its python processes read; a PASS is stored under the command, its env, the python install and those
files' contents (--cache-dir, default <repo>/../pytools-cache, shared by every worktree). A later run whose inputs are all
unchanged prints "CACHED" instead of running it. Never stored: FAIL/TIMEOUT, a step that starts anything but a traced
python, a network step, a step with "cache": false, an input that changed while the step ran.
Off with --no-cache or COOP_PYTOOLS_NO_CACHE=1, and on CI (CI / GITHUB_ACTIONS set); gate.ps1 -Tier release runs uncached.
Standard library only."""
import argparse
import concurrent.futures as cf
import glob
import hashlib
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIST = os.path.join(ROOT, "tools", "dev", "pytools.json")
TRACER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pytrace")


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


GB_PER_JOB = 3.0


def free_memory_gb():
    """(GB, what) a new process tree can still commit: free commit on Windows, MemAvailable on Linux; else None."""
    try:
        if os.name == "nt":
            import ctypes

            class Status(ctypes.Structure):   # MEMORYSTATUSEX
                _fields_ = [("length", ctypes.c_uint32), ("load", ctypes.c_uint32)] + [
                    (n, ctypes.c_uint64) for n in ("total_phys", "avail_phys", "total_page", "avail_page",
                                                   "total_virtual", "avail_virtual", "avail_extended")]
            s = Status(length=ctypes.sizeof(Status))
            if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s)):
                return s.avail_page / 2.0 ** 30, "free commit"
        else:
            with open("/proc/meminfo", encoding="ascii") as f:
                for line in f:
                    if line.startswith("MemAvailable:"):
                        return int(line.split()[1]) / 2.0 ** 20, "MemAvailable"
    except (OSError, ValueError):
        pass
    return None


def auto_jobs(memory, cpus, cap=None):
    """(jobs, why) for a run without --jobs. memory: free_memory_gb(); cap: COOP_PYTOOLS_MAX_JOBS."""
    top = max(1, (cpus or 4) // 2)
    try:
        if int(cap or 0) > 0:
            top = min(top, int(cap))
    except ValueError:
        pass
    if memory is None:
        return top, "auto: free memory unknown, max %d" % top
    gb, what = memory
    return (max(1, min(top, int(gb // GB_PER_JOB))),
            "auto: %.1f GB %s, 1 job per %d GB, max %d" % (gb, what, GB_PER_JOB, top))


def limit_workers(jobs, env, cpus):
    """Each xdist step gets at most max(2, jobs) workers (auto or --jobs), so few jobs means a small whole tree."""
    for name, unset in (("COOP_XDIST_MAX", None), ("PYTEST_XDIST_AUTO_NUM_WORKERS", max(2, (cpus or 4) // 2))):
        try:
            now = int(env.get(name) or unset or 0)
        except ValueError:
            now = 0
        env[name] = str(min(now, max(2, jobs)) if now > 0 else max(2, jobs))


def xdist_workers(step):
    """A step's xdist workers, at most COOP_XDIST_MAX when set (tools/dev/gate.ps1 sets it: machine slots, 0143)."""
    n = int(step["xdist"])
    try:
        cap = int(os.environ.get("COOP_XDIST_MAX", "0"))
    except ValueError:
        cap = 0
    return max(1, min(n, cap)) if cap > 0 else n


def argv_of(step):
    if step.get("xdist"):
        # a plain unittest file ('python FILE -v') run by pytest with that many xdist workers: same TestCases,
        # proven equal counts (pytools_selftest checks the file has no load_tests)
        return [sys.executable, "-m", "pytest", step["run"][1], "-q", "-n", str(xdist_workers(step)), "-p", "no:cacheprovider"]
    out = []
    for k, a in enumerate(step["run"]):
        if k == 0 and a == "python":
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
    if CACHE is not None:
        t = time.monotonic()
        hit = CACHE.lookup(step)
        if hit is not None:
            return step, "CACHED", time.monotonic() - t, "PASS stored %s (ran %.1f s)" % (hit.get("at", "?"), hit.get("secs", 0))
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
    # 'python' on PATH is this interpreter, as setup-python makes it in CI (the .ps1 steps call plain 'python')
    env["PATH"] = os.path.dirname(sys.executable) + os.pathsep + env.get("PATH", "")
    trace = CACHE.start(step, env) if CACHE is not None else None
    start_ns = time.time_ns()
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
    secs = time.monotonic() - t
    if trace is not None:
        CACHE.finish(step, trace, rc == 0, start_ns, secs)
    if rc is None:
        return step, "TIMEOUT", secs, out
    return step, ("PASS" if rc == 0 else "FAIL(%d)" % rc), secs, out


# ---------- result cache by read files (row bs-2, design-build-seconds-0144 3.2) ----------
CACHE = None          # a ResultCache while main() runs with the cache on
CACHE_VERSION = 1
KEEP_ENTRIES = 8      # input sets kept per step (other branches' versions of the same step)
KEY_ENV_PREFIXES = ("COOP_", "OOT_", "LICHII_", "BT_", "KIT_", "LOG_", "HOS_", "LONGSHOT_", "SQUADALA_", "HOOKSHOT_",
                    "KOKIRI_", "PYTHON", "GITHUB_")
NOT_KEY_ENV = {"COOP_XDIST_MAX", "COOP_PYTOOLS_MAX_JOBS", "COOP_PYTOOLS_NO_CACHE", "COOP_PYTOOLS_CACHE",
               "COOP_PYTRACE_DIR", "COOP_GATE_SLOTS", "COOP_GATE_SLOT_DIR", "PYTEST_XDIST_AUTO_NUM_WORKERS"}
# read by python/pytest by a look only (no open, so the tracer cannot see them): always inputs
CONFIG_FILES = ("conftest.py", "pytest.ini", "setup.cfg", "pyproject.toml", "tox.ini", "sitecustomize.py")
# names left out of a listed folder: python and pytest make them, so a fresh worktree still matches a used one
LISTING_NOISE = {"__pycache__", ".pytest_cache"}


def cache_off_reason(no_cache, env):
    """Why the cache is off for this run, or None when it is on."""
    if no_cache:
        return "--no-cache"
    if (env.get("COOP_PYTOOLS_NO_CACHE") or "0").strip() not in ("", "0"):
        return "COOP_PYTOOLS_NO_CACHE"
    if env.get("CI") or env.get("GITHUB_ACTIONS"):
        return "CI (always runs every selected step)"
    if not hasattr(sys, "addaudithook"):
        return "python %d.%d has no audit hooks" % sys.version_info[:2]
    return None


def default_cache_dir(env):
    return env.get("COOP_PYTOOLS_CACHE") or os.path.join(os.path.dirname(ROOT), "pytools-cache")


def _sha(data):
    return hashlib.sha256(data).hexdigest()[:32]


def _under(path, folder):
    return path == folder or path.startswith(folder.rstrip(os.sep) + os.sep)


class ResultCache:
    """PASS results keyed by (command, env, python) and checked against the files the step read when it passed."""

    def __init__(self, folder, env=None):
        self.folder = folder
        self.env = dict(os.environ if env is None else env)
        self.root = os.path.normcase(os.path.abspath(ROOT))
        self.memo = {}
        self.lock = threading.Lock()
        self.stats = {"cached": 0, "saved": 0.0, "stored": 0, "why": {}}
        self.base = self.fingerprint()
        tmp = os.path.normcase(os.path.abspath(tempfile.gettempdir()))
        # paths the key covers (the python install) or that hold nothing lasting (temp); the cache folder last
        self.skip = sorted({os.path.normcase(os.path.abspath(p)) for p in (sys.prefix, sys.base_prefix, sys.exec_prefix)}
                           | {tmp}) + [os.path.normcase(os.path.abspath(folder))]

    # ----- the key -----
    def fingerprint(self):
        try:
            from importlib import metadata
            dists = sorted("%s==%s" % (str(d.metadata["Name"] or "?").lower(), d.version) for d in metadata.distributions())
        except Exception:   # an unreadable install: the key still names the python
            dists = ["?"]
        own = []
        for p in (os.path.abspath(__file__), os.path.join(TRACER, "sitecustomize.py")):
            with open(p, "rb") as f:
                own.append(_sha(f.read()))
        return [CACHE_VERSION, sys.version, os.path.normcase(sys.executable), this_os(), own, dists]

    def key_env(self, step):
        env = {k: v for k, v in self.env.items()
               if k.upper() not in NOT_KEY_ENV and (k.upper() == "CI" or k.upper().startswith(KEY_ENV_PREFIXES))}
        return sorted(env.items()) + [("step:" + k, v) for k, v in sorted(step.get("env", {}).items())]

    def key(self, step):
        cmd = list(step["run"]) if step.get("xdist") else ["python"] + argv_of(step)[1:]
        return _sha(json.dumps([self.base, cmd, self.key_env(step), step.get("os")], sort_keys=True).encode("utf-8"))

    def why_not(self, step):
        """Why a step is never cached, or None."""
        if step.get("cache") is False:
            return 'pytools.json "cache": false'
        if step.get("network"):
            return "network step"
        if not step["run"] or step["run"][0] != "python":
            return "not a python step"
        return None

    def entry_file(self, step):
        return os.path.join(self.folder, "steps", self.key(step) + ".json")

    # ----- what an input is now -----
    def digest(self, name):
        """f:<repo path> content, a:<path> size+mtime, d:<repo dir>/e:<dir> names in it; '-' missing."""
        kind, path = name[0], name[2:]
        full = os.path.join(ROOT, path) if kind in "fd" else path
        try:
            st = os.stat(full)
        except OSError:
            return "-"
        if kind in "de":
            if not stat.S_ISDIR(st.st_mode):
                return "file"
            try:
                names = sorted(n for n in os.listdir(full) if n not in LISTING_NOISE)
                return _sha("\n".join(names).encode("utf-8", "surrogateescape"))
            except OSError:
                return "unreadable"
        if stat.S_ISDIR(st.st_mode):
            return "dir"
        if kind == "a":
            return "s:%d:%d" % (st.st_size, st.st_mtime_ns)
        memo = (full, st.st_size, st.st_mtime_ns)
        got = self.memo.get(memo)
        if got is None:
            h = hashlib.sha256()
            try:
                with open(full, "rb") as f:
                    for block in iter(lambda: f.read(1 << 20), b""):
                        h.update(block)
            except OSError:
                return "unreadable"
            got = self.memo[memo] = h.hexdigest()[:32]
        return got

    def name_of(self, path, listing=False):
        """The input name of an absolute path, or None for one the key already covers (python, temp, cache)."""
        p = os.path.normcase(os.path.abspath(path))
        if os.sep + "__pycache__" + os.sep in p + os.sep or _under(p, self.skip[-1]):
            return None
        if _under(p, self.root):
            rel = os.path.relpath(p, self.root).replace(os.sep, "/")
            if rel == "." and not listing:
                return None
            return ("d:" if listing else "f:") + rel
        if any(_under(p, s) for s in self.skip):
            return None
        return ("e:" if listing else "a:") + p

    def fixed_inputs(self, step):
        """Files a step depends on that a trace may miss: its own files and pytest/python config by look-up only."""
        out = {self.name_of(os.path.join(ROOT, c)) for c in CONFIG_FILES}
        for a in argv_of(step)[1:]:
            p = os.path.abspath(os.path.join(ROOT, a))
            if a.startswith("-") or not os.path.isfile(p):
                continue
            out.add(self.name_of(p))
            d = os.path.dirname(p)
            while _under(os.path.normcase(d), self.root) and os.path.normcase(d) != self.root:
                out.add(self.name_of(os.path.join(d, "conftest.py")))
                d = os.path.dirname(d)
        out.discard(None)
        return out

    # ----- lookup -----
    def lookup(self, step):
        if self.why_not(step):
            return None
        try:
            with open(self.entry_file(step), encoding="utf-8") as f:
                entries = json.load(f)["entries"]
        except (OSError, ValueError, KeyError, TypeError):
            return None
        for e in entries:
            try:
                if all(self.digest(n) == d for n, d in e["inputs"].items()):
                    with self.lock:
                        self.stats["cached"] += 1
                        self.stats["saved"] += float(e.get("secs", 0))
                    return e
            except (KeyError, TypeError, AttributeError):
                continue
        return None

    # ----- one traced run -----
    def start(self, step, env):
        """Set env up to trace this step; the trace folder, or None for a step that is never cached."""
        why = self.why_not(step)
        if why:
            self.note(why)
            return None
        folder = tempfile.mkdtemp(prefix="pytrace-")
        env["COOP_PYTRACE_DIR"] = folder
        env["PYTHONPATH"] = TRACER + (os.pathsep + env["PYTHONPATH"] if env.get("PYTHONPATH") else "")
        return folder

    def note(self, why):
        with self.lock:
            self.stats["why"][why] = self.stats["why"].get(why, 0) + 1

    def finish(self, step, folder, passed, start_ns, secs):
        try:
            why = self.store(step, folder, start_ns, secs) if passed else "did not pass"
        except Exception as e:   # a cache that cannot write never fails the step
            why = "cache error %s: %s" % (type(e).__name__, e)
        finally:
            shutil.rmtree(folder, ignore_errors=True)
        if why:
            self.note(why)
        else:
            with self.lock:
                self.stats["stored"] += 1

    def read_trace(self, folder):
        reads, writes, dirs, blind, n = set(), set(), set(), [], 0
        for name in sorted(os.listdir(folder)):
            n += 1
            with open(os.path.join(folder, name), encoding="utf-8", errors="surrogateescape") as f:
                for line in f:
                    kind, _, path = line.rstrip("\n").partition("\t")
                    if kind == "R":
                        reads.add(path)
                    elif kind == "W":
                        writes.add(os.path.normcase(os.path.abspath(path)))
                    elif kind == "D":
                        dirs.add(path)
                    elif kind == "U":
                        blind.append(path)
        return n, reads, writes, dirs, blind

    def store(self, step, folder, start_ns, secs):
        """Store a PASS; returns why it was not stored, or None."""
        n, reads, writes, dirs, blind = self.read_trace(folder)
        if not n:
            return "no trace (the step's python did not load tools/dev/pytrace)"
        if blind:
            return "untraced " + sorted(blind)[0]
        names = self.fixed_inputs(step)
        for p in reads:
            if os.path.normcase(os.path.abspath(p)) not in writes:
                names.add(self.name_of(p))
        for p in dirs:
            names.add(self.name_of(p, listing=True))
        names.discard(None)
        inputs = {}
        for name in sorted(names):
            full = os.path.join(ROOT, name[2:]) if name[0] in "fd" else name[2:]
            try:
                # a file written while the step ran (by another step or by hand): the step may have seen the old one.
                # Folders are compared by their names only (a new __pycache__ moves a folder's time, not its names).
                if name[0] in "fa" and os.stat(full).st_mtime_ns > start_ns:
                    return "an input changed while it ran (%s)" % name[2:]
            except OSError:
                pass
            inputs[name] = self.digest(name)
        entry = {"inputs": inputs, "secs": round(secs, 1), "at": time.strftime("%Y-%m-%d %H:%M:%S"),
                 "run": " ".join(step["run"])}
        path = self.entry_file(step)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with self.lock:
            try:
                with open(path, encoding="utf-8") as f:
                    old = [e for e in json.load(f)["entries"] if e.get("inputs") != inputs]
            except (OSError, ValueError, KeyError, TypeError):
                old = []
            tmp = "%s.%d.%d.tmp" % (path, os.getpid(), threading.get_ident())
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump({"run": " ".join(step["run"]), "entries": [entry] + old[:KEEP_ENTRIES - 1]}, f)
            os.replace(tmp, path)
        return None

    def summary(self):
        s = self.stats
        out = ["pytools: cache %s: %d cached PASS (%.0f s of runs saved), %d stored, %d ran uncached"
               % (self.folder, s["cached"], s["saved"], s["stored"], sum(s["why"].values()))]
        for why, k in sorted(s["why"].items(), key=lambda x: (-x[1], x[0])):
            out.append("pytools:   uncached %3d  %s" % (k, why))
        return out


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
    ap.add_argument("-j", "--jobs", type=int,
                    help="steps side by side (default: by free memory, 1 per 3 GB, at most half the CPU threads)")
    ap.add_argument("--timeout", type=int, default=1200, help="seconds per step")
    ap.add_argument("--list", action="store_true", help="print the selection, run nothing")
    ap.add_argument("--only", metavar="REGEX", help="only steps whose command matches REGEX")
    ap.add_argument("--skip", metavar="REGEX", help="leave out steps whose command matches REGEX")
    ap.add_argument("--no-network", action="store_true", help="skip steps marked network (they download)")
    ap.add_argument("--times", default=os.path.join(ROOT, "build", "pytools-times.json"))
    ap.add_argument("--no-cache", action="store_true",
                    help="run every selected step, read and store no cached PASS (also COOP_PYTOOLS_NO_CACHE=1)")
    ap.add_argument("--cache-dir", help="where PASS results are kept (default COOP_PYTOOLS_CACHE or <repo>/../pytools-cache)")
    ap.add_argument("--write-costs", action="store_true",
                    help="after a full run, store each step's measured seconds as its 'cost' in pytools.json")
    a = ap.parse_args(argv)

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

    if a.jobs is None:
        a.jobs, why = auto_jobs(free_memory_gb(), os.cpu_count(), os.environ.get("COOP_PYTOOLS_MAX_JOBS"))
    else:
        why = "--jobs"
    limit_workers(a.jobs, os.environ, os.cpu_count())   # --jobs alone does not bound the tree: its xdist workers would
    print("pytools: -j %d (%s)" % (a.jobs, why), flush=True)
    global CACHE
    off = cache_off_reason(a.no_cache, os.environ)
    CACHE = None if off else ResultCache(a.cache_dir or default_cache_dir(os.environ))
    print("pytools: cache %s" % ("off (%s)" % off if off else "on: " + CACHE.folder), flush=True)
    t0, results = time.monotonic(), []
    order = sorted(steps, key=lambda s: -float(s.get("cost", 1)))   # longest first: the wall time is the longest step
    with cf.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        for step, status, secs, out in (f.result() for f in cf.as_completed([ex.submit(run_step, s, a.timeout)
                                                                             for s in order])):
            results.append((step, status, secs, out))
            print("%-9s %6.1fs  %s" % (status, secs, " ".join(step["run"])), flush=True)
    wall = time.monotonic() - t0
    bad = [r for r in results if r[1] not in ("PASS", "SKIP", "CACHED")]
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
    if CACHE is not None:
        for line in CACHE.summary():
            print(line)
        CACHE = None
    print("pytools: %d passed, %d failed, %d skipped in %.1f s wall (%.1f s of step time, -j %d: %s)"
          % (len(results) - len(bad) - skipped, len(bad), skipped, wall, sum(r[2] for r in results), a.jobs, why))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
