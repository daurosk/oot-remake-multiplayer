"""tools/dev/code_tree.py: the code tree hash of a commit, its changed files, and the helpers tools/dev/gate.ps1 runs.

design-dev-speed 3.2 (row dev-speed-4). Two commits with the same code tree hash are the same program: a gate receipt
(gate.ps1) or a green Build on one is valid for the other. The hash covers every tracked file EXCEPT doc-only files:

  doc-only = a path matched by the doc entries of tools/ci_scope.py SCOPED ('docs/**', '**.md') that is NOT
             - kit-read (ci_scope.kit_read: a kit script or kit test names it; judged on the files AT THAT COMMIT), nor
             - python-read: a tools/**/*.py file at that commit opens it by a string literal ('docs/x.md',
               "docs", "x.md" joined; tools/autotest/sync_rows.py reads docs/sync-coverage.md).
  A doc-only .md OUTSIDE docs/ still counts by its NAME (not its text): tools look for README.md files being there
  (test_kit_library), so adding, deleting or renaming one changes the hash; editing its text does not.
  Everything else is code: test files, tools, workflows. Any doubt = code (costs a run, never a wrong proof).

The hash is sha256 over 'code-tree v1' + the sorted 'mode type blob<TAB>path' lines of the code entries
(+ 'name<TAB>path' for name-only entries). It is not a git tree id: it never needs objects written to the repo.

Subcommands (python tools/dev/code_tree.py <cmd> -h):
  hash     [--rev R]                       print the code tree hash
  info     [--rev R] [--base auto|REF]     JSON: sha, code_tree, base, merge_base, changed, code_changed
  content  FILE...                         check_content.py's per-file checks on FILES + its whole-tree list checks
  pysteps  [--changed F...] [--run] [--job J]  build.yml's python-tools (or J's) steps (until tools/dev/pytools.py exists)
  syntax   --build-dir D FILE...           g++-13 -fsyntax-only -Wall -Wextra -Wpedantic -Werror in WSL, flags from D's compdb
  receipt  --tree H --tier T --dir D       exit 0 when D holds a passing receipt for H at tier T or higher
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import warnings  # noqa: E402
with warnings.catch_warnings():                # ci_scope.py's docstring has a '\)' (SyntaxWarning on 3.12)
    warnings.simplefilter("ignore")
    import ci_scope as cs  # noqa: E402

REPO = os.path.dirname(TOOLS)
VERSION = "code-tree v1"
DOC_PATTERNS = ("docs/**", "**.md")          # the doc-only entries of ci_scope.SCOPED (test: both are in SCOPED)
TIERS = ("fix", "release")                    # a release receipt also proves the fix tier
AUTO_BASE_REFS = ("refs/remotes/origin/dev", "refs/remotes/origin/main", "refs/remotes/origin/integrate-*",
                  "refs/remotes/origin/release-*")


def git(repo, *args, inp=None):
    return subprocess.run(["git", "-C", repo] + list(args), input=inp, capture_output=True, check=True).stdout


def ls_tree(repo, rev):
    """[(mode, type, oid, path)] of every tracked entry at rev (recursive)."""
    out = []
    for rec in git(repo, "ls-tree", "-r", "-z", "--full-tree", rev).split(b"\0"):
        if not rec:
            continue
        meta, path = rec.split(b"\t", 1)
        mode, typ, oid = meta.decode().split(" ")
        out.append((mode, typ, oid, path.decode("utf-8", "surrogateescape")))
    return out


def blobs(repo, oids):
    """{oid: text} read in one git cat-file --batch."""
    oids = list(dict.fromkeys(oids))
    if not oids:
        return {}
    raw = git(repo, "cat-file", "--batch", inp=("\n".join(oids) + "\n").encode())
    res, i = {}, 0
    for oid in oids:
        nl = raw.index(b"\n", i)
        head = raw[i:nl].split(b" ")
        if len(head) < 3:                      # '<oid> missing'
            i = nl + 1
            continue
        size = int(head[2])
        res[oid] = raw[nl + 1:nl + 1 + size].decode("utf-8", "replace")
        i = nl + 1 + size + 1
    return res


def _is_doc_pattern(path):
    return path.startswith("docs/") or path.lower().endswith(".md")


def python_read(path, py_text):
    """True when a tools .py file opens path by a string literal (repo path, or 'docs', '<name>' joined)."""
    if not path.startswith("docs/"):
        return False
    rest = path[len("docs/"):]
    q = "[\"']"
    pats = [q + r"(?:\.\./)*" + re.escape(path) + q,
            q + "docs" + q + r"\s*,\s*" + q + re.escape(rest) + q]
    if "/" in rest:                           # os.path.join("docs", "sub", "x.md")
        pats.append(q + "docs" + q + r"\s*,\s*" + (r"\s*,\s*").join(q + re.escape(p) + q for p in rest.split("/")))
    return any(re.search(p, py_text) for p in pats)


class Tree:
    """One commit's tree with the doc-only decision made against the files AT that commit."""

    def __init__(self, repo, rev):
        self.repo = repo
        self.sha = git(repo, "rev-parse", "--verify", rev + "^{commit}").decode().strip()
        self.entries = ls_tree(repo, self.sha)
        want = [e for e in self.entries if e[1] == "blob" and (e[3].startswith(cs.KIT_SCAN) or e[3] in cs.KIT_SCAN
                or (e[3].startswith("tools/") and e[3].endswith(".py")))]
        text = blobs(repo, [e[2] for e in want])
        kit = "\n".join(text.get(e[2], "") for e in want if e[3].startswith(cs.KIT_SCAN) or e[3] in cs.KIT_SCAN)
        self.kit_blob = kit.lower() if self.entries else None
        self.py_text = "\n".join(l for e in want if e[3].startswith("tools/") and e[3].endswith(".py")
                                 for l in text.get(e[2], "").splitlines() if not l.lstrip().startswith("#"))

    def kind(self, path):
        """'code', 'name' (only its presence counts) or 'doc' (left out)."""
        if not _is_doc_pattern(path):
            return "code"
        if (path.startswith("docs/") or "/" not in path) and (self.kit_blob is None or cs.kit_named(path, self.kit_blob)):
            return "code"
        if python_read(path, self.py_text):
            return "code"
        return "doc" if path.startswith("docs/") else "name"

    def code_tree(self):
        h = hashlib.sha256((VERSION + "\n").encode())
        for mode, typ, oid, path in sorted(self.entries, key=lambda e: e[3]):
            k = self.kind(path)
            if k == "code":
                h.update(("%s %s %s\t%s\n" % (mode, typ, oid, path)).encode("utf-8", "surrogateescape"))
            elif k == "name":
                h.update(("name\t%s\n" % path).encode("utf-8", "surrogateescape"))
        return h.hexdigest()


def auto_base(repo, sha):
    """(ref, merge_base) of the origin/dev|main|integrate-*|release-* ref whose merge-base with sha is newest; or (None, None)."""
    try:
        refs = git(repo, "for-each-ref", "--format=%(refname)", *AUTO_BASE_REFS).decode().split()
    except subprocess.CalledProcessError:
        return None, None
    best = None
    for ref in refs:
        try:
            mb = git(repo, "merge-base", sha, ref).decode().strip()
            t = int(git(repo, "show", "-s", "--format=%ct", mb).decode().strip())
        except (subprocess.CalledProcessError, ValueError):
            continue
        if best is None or newer(repo, (t, ref, mb), best):
            best = (t, ref, mb)
    return (best[1].replace("refs/remotes/", ""), best[2]) if best else (None, None)


def newer(repo, a, b):
    """Is merge-base a = (time, ref, sha) newer than b? A descendant always is (same-second commits); else by time, then ref."""
    if a[2] == b[2]:
        return a[1] > b[1]
    if subprocess.run(["git", "-C", repo, "merge-base", "--is-ancestor", b[2], a[2]], capture_output=True).returncode == 0:
        return True
    if subprocess.run(["git", "-C", repo, "merge-base", "--is-ancestor", a[2], b[2]], capture_output=True).returncode == 0:
        return False
    return (a[0], a[1]) > (b[0], b[1])


def changed_files(repo, base_sha, sha):
    """Paths changed from base_sha to sha (--no-renames: a move lists the old path too), or None."""
    try:
        out = git(repo, "diff", "--name-only", "--no-renames", "-z", base_sha, sha).decode("utf-8", "surrogateescape")
    except subprocess.CalledProcessError:
        return None
    return [p for p in out.split("\0") if p]


def info(repo, rev, base="auto"):
    t = Tree(repo, rev)
    if base in ("", "auto"):
        ref, mb = auto_base(repo, t.sha)
    else:
        ref = base
        try:
            mb = git(repo, "merge-base", t.sha, base).decode().strip()
        except subprocess.CalledProcessError:
            mb = None
    files = changed_files(repo, mb, t.sha) if mb else None
    return {"sha": t.sha, "code_tree": t.code_tree(), "base": ref, "merge_base": mb, "changed": files,
            "code_changed": None if files is None else [f for f in files if t.kind(f) != "doc"]}


# ---------- content: check_content.py on chosen files ----------
def content(repo, files):
    sys.path.insert(0, os.path.join(repo, "tools"))
    import check_content as cc
    tracked = cc.tracked_files(repo)
    probs = []
    for p in files:
        if not os.path.isfile(os.path.join(repo, p)):
            continue                          # deleted in this diff
        r = cc.problem(repo, p)
        if r:
            probs.append("%s: %s" % (p, r))
        probs += ["%s: names a release: %s" % (p, l) for l in cc.release_names(repo, p)]
        probs += ["%s: private name at %s" % (p, w) for w in cc.private_names(repo, p)]
        probs += ["%s: test name: %s" % (p, w) for w in cc.test_name_problems(repo, p)]
        probs += ["%s: play-test library: %s" % (p, w) for w in cc.playtest_problems(repo, p)]
    if os.path.isdir(os.path.join(repo, ".github", "workflows")):
        probs += ["%s: python test named by no workflow" % p
                  for p in cc.unlisted_python_tests(tracked, cc.workflow_text(repo), cc.runner_text(repo, tracked))]
    probs += ["%s: C++ test in no CMakeLists.txt" % p for p in cc.unlisted_cpp_tests(tracked, cc.listed_cpp_tests(repo, tracked))]
    return probs


# ---------- pysteps: build.yml's python-tools steps (stand-in until tools/dev/pytools.py, row dev-speed-3) ----------
def workflow_steps(text, job="python-tools"):
    """[{name, run, if, shell, env, cwd}] of one job's steps, read line by line (no YAML library in tools-venv)."""
    lines = text.splitlines()
    i, n = 0, len(lines)
    while i < n and lines[i].rstrip() != "  %s:" % job:
        i += 1
    steps, cur, block, env = [], None, None, False
    for line in lines[i + 1:]:
        if re.match(r"^  \S", line):              # next job
            break
        if block is not None:
            if not line.strip() or len(line) - len(line.lstrip()) > 8:
                cur["run"] += line[10:] + "\n" if line.strip() else ""
                continue
            block = None
        m = re.match(r"^      - (\w[\w-]*):\s*(.*)$", line)
        if m:
            cur = {"name": "", "run": None, "if": "", "shell": "", "env": {}, "cwd": ""}
            steps.append(cur)
            env = False
        else:
            m = re.match(r"^        (\w[\w-]*):\s*(.*)$", line)
            if not m or cur is None:
                em = re.match(r"^          (\w+):\s*(.*)$", line)
                if env and em and cur is not None:
                    cur["env"][em.group(1)] = em.group(2).strip().strip("'\"")
                continue
        key, val = m.group(1), re.sub(r"\s+#.*$", "", m.group(2)).strip()
        env = key == "env"
        if key == "run":
            if val in ("|", "|-", ">"):
                cur["run"], block = "", True
            else:
                cur["run"] = val + "\n"
        elif key == "if":
            cur["if"] = val
        elif key == "shell":
            cur["shell"] = val
        elif key == "name":
            cur["name"] = val.strip("'\"")
        elif key == "working-directory":
            cur["cwd"] = val
    return [s for s in steps if s["run"]]


def step_runs_here(step, repo, os_name="Windows"):
    """The step's 'if' read for this PC: runner.os, self-hosted (no) and hashFiles; anything else = run."""
    cond = step["if"]
    if not cond:
        return True
    if "runner.environment == 'self-hosted'" in cond:
        return False
    m = re.search(r"runner\.os == '(\w+)'", cond)
    if m:
        return m.group(1) == os_name
    m = re.search(r"hashFiles\('([^']+)'\) != ''", cond)
    if m:
        return os.path.exists(os.path.join(repo, m.group(1)))
    return True


def step_selected(step, changed):
    """Fix tier: run when the change is unknown or touches anything outside tools/, else when the step names a changed
    tools area (tools/<dir>/; a file directly in tools/ maps to tools/tests/)."""
    if not changed:
        return True
    areas = set()
    for f in changed:
        if not f.startswith("tools/"):
            return True
        parts = f.split("/")
        areas.add("tools/tests/" if len(parts) == 2 else "tools/%s/" % parts[1])
    return any(a in step["run"] for a in areas)


def kill_tree(p):
    """The process and everything it started (taskkill /T on Windows), then reaped."""
    if os.name == "nt":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        p.kill()
    try:
        p.wait(timeout=30)
    except subprocess.TimeoutExpired:
        pass


def bash_exe():
    """The bash a bash step runs in. On Windows a bare "bash" is found by CreateProcess in System32 before PATH: there it
    is WSL's bash.exe (on GitHub's windows-latest too, with no distro: every step exits 1, fix-code-tree-bash-0141).
    Git for Windows' bash, beside git.exe, first; then a bash on PATH that is not WSL's; else the bare name."""
    if os.name != "nt":
        return "bash"
    git = shutil.which("git")
    if git:
        root = os.path.dirname(os.path.dirname(git))  # ...\Git\cmd\git.exe or ...\Git\bin\git.exe
        for rel in (("bin", "bash.exe"), ("usr", "bin", "bash.exe")):
            p = os.path.join(root, *rel)
            if os.path.isfile(p):
                return p
    found = shutil.which("bash")
    if found and not re.search(r"\\(system32|windowsapps)\\", found, re.I):
        return found
    return "bash"


def run_step(step, repo, python, timeout):
    t0 = time.time()
    env = dict(os.environ)
    env.update(step["env"])
    env["PATH"] = os.path.dirname(python) + os.pathsep + env.get("PATH", "")
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    cmd = step["run"].strip()
    if step["shell"] == "powershell":
        argv = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", cmd]
    else:
        argv = [bash_exe(), "-ec", cmd]
    # Output to a file, not a pipe: a process the step leaves behind (a fake game, a server) keeps a pipe open, and
    # subprocess.run waits for that pipe forever, after a timeout too on Windows (it reads it again after killing the
    # shell alone). A timeout kills the step's whole process tree. (rc-kit-0141-2: the release gate's kit step hung)
    with tempfile.TemporaryFile() as f:
        p = subprocess.Popen(argv, cwd=repo, env=env, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
        try:
            rc, note = p.wait(timeout=timeout), ""
        except subprocess.TimeoutExpired:
            kill_tree(p)
            rc, note = 124, "timeout after %d s\n" % timeout
        f.seek(0)
        out = note + f.read().decode("utf-8", errors="replace")
    return {"name": step["name"], "cmd": cmd, "exit": rc, "seconds": round(time.time() - t0, 1), "tail": out[-3000:] if rc else ""}


def pysteps(repo, changed=None, run=False, jobs=8, python=sys.executable, timeout=1800, log=None, job="python-tools"):
    with open(os.path.join(repo, ".github", "workflows", "build.yml"), encoding="utf-8") as f:
        steps = workflow_steps(f.read(), job)
    steps = [s for s in steps if not s["run"].lstrip().startswith("python -m pip install") and step_runs_here(s, repo)]
    steps = [s for s in steps if step_selected(s, changed)]
    if not run:
        return steps, []
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, jobs)) as ex:
        futs = [ex.submit(run_step, s, repo, python, timeout) for s in steps]
        for fu in concurrent.futures.as_completed(futs):
            r = fu.result()
            results.append(r)
            if log:
                print("%s %5.1fs %s" % ("ok  " if r["exit"] == 0 else "FAIL", r["seconds"], r["name"]), file=log, flush=True)
    return steps, results


# ---------- syntax: the linux -Werror class of miss (rule B #209) ----------
def wsl_path(p):
    p = p.replace("\\", "/")
    m = re.match(r"^([A-Za-z]):/(.*)$", p)
    return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2)) if m else p


def gcc_args(command):
    """-D/-I/-isystem of an MSVC compdb command, as g++ arguments (WSL paths); MSVC-only defines dropped."""
    toks = shlex.split(command.replace("\\", "/"), posix=True)
    out = []
    for t in toks:
        if t.startswith("-D") and not t.startswith(("-DWIN32", "-D_WINDOWS")):
            out.append(t)
        elif t.startswith("-external:I"):
            out += ["-isystem", wsl_path(t[len("-external:I"):])]
        elif t.startswith(("-I", "/I")) and len(t) > 2:
            out.append("-I" + wsl_path(t[2:]))
    return out


def compdb(build_dir):
    raw = subprocess.run(["ninja", "-C", build_dir, "-t", "compdb"], capture_output=True, text=True, check=True).stdout
    return {os.path.normcase(os.path.normpath(e["file"])): e for e in json.loads(raw)}


def syntax(build_dir, repo, files, distro="Ubuntu-24.04", cxx="g++-13"):
    db = compdb(build_dir)
    res = []
    for f in files:
        key = os.path.normcase(os.path.normpath(os.path.join(repo, f)))
        e = db.get(key)
        if not e:
            res.append({"file": f, "exit": 0, "note": "not compiled by this build (skipped)"})
            continue
        argv = ["wsl", "-d", distro, "--", cxx, "-std=c++20", "-fsyntax-only", "-Wall", "-Wextra", "-Wpedantic", "-Werror"] \
            + gcc_args(e["command"]) + [wsl_path(os.path.join(repo, f))]
        p = subprocess.run(argv, capture_output=True, text=True, errors="replace")
        res.append({"file": f, "exit": p.returncode, "note": (p.stdout + p.stderr)[-2000:] if p.returncode else ""})
    return res


def find_receipt(rdir, tree, tier):
    """Path of a passing receipt for tree at tier or higher, else None."""
    p = os.path.join(rdir, tree + ".json")
    try:
        with open(p, encoding="utf-8") as f:
            r = json.load(f)
    except (OSError, ValueError):
        return None
    ok = r.get("code_tree") == tree and r.get("result") == "pass" and r.get("tier") in TIERS
    return p if ok and TIERS.index(r["tier"]) >= TIERS.index(tier) else None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], fromfile_prefix_chars="@")   # @list = one arg per line
    ap.add_argument("--repo", default=REPO)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("hash"); s.add_argument("--rev", default="HEAD")
    s = sub.add_parser("info"); s.add_argument("--rev", default="HEAD"); s.add_argument("--base", default="auto")
    s = sub.add_parser("content"); s.add_argument("files", nargs="*")
    s = sub.add_parser("pysteps"); s.add_argument("--changed", nargs="*"); s.add_argument("--run", action="store_true")
    s.add_argument("--jobs", type=int, default=os.cpu_count() or 8); s.add_argument("--timeout", type=int, default=1800)
    s.add_argument("--json", help="write the results here")
    s.add_argument("--job", default="python-tools", help="build.yml job whose steps to read (windows-kit: the kit tests)")
    s = sub.add_parser("syntax"); s.add_argument("--build-dir", required=True); s.add_argument("files", nargs="*")
    s = sub.add_parser("receipt"); s.add_argument("--tree", required=True); s.add_argument("--tier", choices=TIERS, default="fix")
    s.add_argument("--dir", required=True)
    a = ap.parse_args(argv)
    repo = os.path.abspath(a.repo)
    if a.cmd == "hash":
        print(Tree(repo, a.rev).code_tree())
    elif a.cmd == "info":
        print(json.dumps(info(repo, a.rev, a.base)))
    elif a.cmd == "content":
        probs = content(repo, a.files)
        for p in probs:
            print("content: " + p)
        print("content: %d files, %d problems" % (len(a.files), len(probs)))
        return 1 if probs else 0
    elif a.cmd == "pysteps":
        steps, res = pysteps(repo, a.changed, a.run, a.jobs, timeout=a.timeout, log=sys.stdout, job=a.job)
        if not a.run:
            for st in steps:
                print(st["name"])
            print("pysteps: %d steps" % len(steps))
            return 0
        bad = [r for r in res if r["exit"]]
        for r in bad:
            print("---- FAIL %s (exit %d)\n%s" % (r["name"], r["exit"], r["tail"]))
        if a.json:
            with open(a.json, "w", encoding="utf-8") as f:
                json.dump(res, f, indent=1)
        print("pysteps: %d steps, %d failed" % (len(res), len(bad)))
        return 1 if bad else 0
    elif a.cmd == "syntax":
        res = syntax(a.build_dir, repo, a.files)
        for r in res:
            print("%s %s %s" % ("ok  " if r["exit"] == 0 else "FAIL", r["file"], r["note"]))
        return 1 if any(r["exit"] for r in res) else 0
    elif a.cmd == "receipt":
        p = find_receipt(a.dir, a.tree, a.tier)
        print(p or "no receipt")
        return 0 if p else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
