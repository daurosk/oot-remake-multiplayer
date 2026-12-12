"""Build's one-run-per-code-tree check (design-dev-speed 3.3, row dev-speed-5).

A manual Build (workflow_dispatch) on a commit whose CODE TREE (tools/dev/code_tree.py: the tree without doc-only files)
equals the head of a full-tier Build that is green or still running does not build anything again: the scope job
prints that run here, every build/test job is skipped, and the job 'same-tree' waits for that run and ends with ITS
conclusion (green only when that run is green). So the dispatch run is never green on its own, and a publish script
that reads the dispatch run reads the real proof.

Full-tier runs only (a push or a manual run on main, integrate-* or release-*): they always run every job (ci_scope.py
ALWAYS_FULL_REF). A work-branch dispatch (branch tier, maybe python-only) or a pull request never counts as the proof.
A push to dev is NOT a full-tier Build (DEV TIERS in build.yml: its long legs run in Build full), so a manual Build never
points at it. A manual Build full (--workflow build-full.yml) looks only at Build full runs (push or manual, on dev, main,
integrate-* or release-*): FAST and FULL proofs never stand in for each other.
A red or cancelled run never counts (a rerun after a red is wanted). Any doubt (API error, commit not fetched) = no
match = the run builds as before. The 'full_run' input of build.yml turns the check off.

Same code tree, without reading other commits' files: two commits have the same code tree hash when every path that
differs between them (git diff --name-status --no-renames) is one code_tree.Tree.kind() calls 'doc', or a 'name'
entry that is only modified (present in both). Kind() of a path depends on the path and on the kit-scan and tools .py
text, which are code: if those differ the commits differ anyway, so judging every path by THIS commit's tree is exact.
That needs only the trees of the other commit (the scope job's checkout is blob:none).

  python3 tools/ci_dedup.py find --repo-slug O/R --run-id N --sha SHA     prints run=, url=, state= (for GITHUB_OUTPUT)
  python3 tools/ci_dedup.py wait --repo-slug O/R --run ID [--every 120]   exit 0 only when run ID ends green
Token: GH_TOKEN or GITHUB_TOKEN (needs actions: read).
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
FULL_BRANCH = re.compile(r"^(main|integrate-.*|release-.*)$")
FULL_EVENTS = ("push", "workflow_dispatch")
FULL_WORKFLOW = "build-full.yml"                  # Build full: every run of it is the FULL tier (the long legs)
FULL_WORKFLOW_BRANCH = re.compile(r"^(main|dev|integrate-.*|release-.*)$")
SHA_RUN_TITLE = "Build full of "                 # build-full.yml run-name with input sha: built that, not head_sha
MAX_SHAS = 40          # distinct candidate commits compared at most (newest first)


def api(slug, path, token=None):
    url = os.environ.get("GITHUB_API_URL", "https://api.github.com") + "/repos/" + slug + path
    req = urllib.request.Request(url, headers={"Accept": "application/vnd.github+json", "User-Agent": "squadala-ci"})
    tok = token or os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
    if tok:
        req.add_header("Authorization", "Bearer " + tok)
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.load(r)


def full_tier(run, workflow="build.yml"):
    """True for a run that is a full proof of its workflow: a Build push or manual run on main / integrate-* / release-*
    (every job; a dev push runs only the FAST tier), or a Build full push or manual run on dev / main / integrate-* /
    release-* (the long legs)."""
    branch = FULL_WORKFLOW_BRANCH if workflow == FULL_WORKFLOW else FULL_BRANCH
    if workflow == FULL_WORKFLOW and (run.get("display_title") or "").startswith(SHA_RUN_TITLE):
        return False
    return run.get("event") in FULL_EVENTS and bool(branch.match(run.get("head_branch") or ""))


def candidates(slug, workflow, own_id, get=api):
    """Full-tier Build runs other than own_id: green ones first (newest first), then queued / running ones."""
    green, live = [], []
    for status, out in (("success", green), ("in_progress", live), ("queued", live)):
        data = get(slug, "/actions/workflows/%s/runs?status=%s&per_page=100" % (workflow, status))
        for r in data.get("workflow_runs", []):
            if r.get("id") == own_id or not full_tier(r, workflow):
                continue
            if status == "success" and not (r.get("status") == "completed" and r.get("conclusion") == "success"):
                continue
            out.append(r)
    key = lambda r: r.get("created_at") or ""
    return sorted(green, key=key, reverse=True) + sorted(live, key=key, reverse=True)


def git(repo, *args):
    return subprocess.run(["git", "-C", repo] + list(args), capture_output=True, check=True).stdout.decode("utf-8", "surrogateescape")


def have_commit(repo, sha):
    if subprocess.run(["git", "-C", repo, "cat-file", "-e", sha + "^{commit}"], capture_output=True).returncode == 0:
        return True
    subprocess.run(["git", "-C", repo, "fetch", "-q", "--filter=blob:none", "--no-tags", "origin", sha], capture_output=True, timeout=120)
    return subprocess.run(["git", "-C", repo, "cat-file", "-e", sha + "^{commit}"], capture_output=True).returncode == 0


class Same:
    """Is another commit's code tree the same as this commit's (judged with this commit's code_tree.Tree)?"""

    def __init__(self, repo, sha):
        sys.path.insert(0, os.path.join(repo, "tools", "dev"))
        import code_tree   # noqa: E402  (tools/dev/code_tree.py, row dev-speed-4)
        self.repo = repo
        self.ct = code_tree
        self.tree = code_tree.Tree(repo, sha)
        self.sha = self.tree.sha

    def code_tree(self):
        return self.tree.code_tree()

    def differing_code(self, other, first=True):
        """The paths that make other's code tree differ from this one ([] = same code tree). first: stop at the first
        one (a non-doc path is found without the slow kind() regexes; far-apart commits differ in thousands of files)."""
        out = git(self.repo, "diff", "--name-status", "--no-renames", "-z", self.sha, other).split("\0")
        pairs = [(out[i], out[i + 1]) for i in range(0, len(out) - 1, 2)]
        bad = []
        for st, path in sorted(pairs, key=lambda p: self.ct._is_doc_pattern(p[1])):
            k = self.tree.kind(path)
            if k == "code" or (k == "name" and st[:1] != "M"):
                bad.append(path)
                if first:
                    break
        return bad


def find(repo, slug, own_id, sha, workflow="build.yml", get=api, same=None, log=sys.stderr):
    """(run, note): the first green, else running, full-tier Build on the same code tree as sha; (None, why) if none."""
    try:
        runs = candidates(slug, workflow, own_id, get)
    except Exception as e:      # noqa: BLE001  any API trouble = build as before
        return None, "no check (runs not listed: %s)" % e
    try:
        same = same or Same(repo, sha)
    except Exception as e:      # noqa: BLE001
        return None, "no check (code tree of %s: %s)" % (sha[:9], e)
    seen = {}
    for r in runs:
        h = r.get("head_sha") or ""
        if h not in seen:
            if len(seen) >= MAX_SHAS:
                continue
            if h == same.sha:
                seen[h] = []
            elif not h or not have_commit(repo, h):
                seen[h] = None
            else:
                try:
                    seen[h] = same.differing_code(h)
                except (subprocess.CalledProcessError, OSError):
                    seen[h] = None
        if seen[h] == []:
            return r, "same code tree as run %s (%s %s @ %s, %s)" % (
                r["id"], r.get("event"), r.get("head_branch"), h[:9], "green" if r.get("status") == "completed" else r.get("status"))
    return None, "no green or running full-tier Build on this code tree (%d runs, %d commits compared)" % (len(runs), len(seen))


def wait(slug, run_id, every=120, get=api, sleep=time.sleep, log=sys.stderr, limit=6 * 3600):
    """Wait for run_id to finish; 0 when it ended green, 1 otherwise. API errors are retried until limit."""
    t0 = time.time()
    while True:
        try:
            r = get(slug, "/actions/runs/%s" % run_id)
            if r.get("status") == "completed":
                c = r.get("conclusion")
                print("run %s ended: %s %s" % (run_id, c, r.get("html_url", "")), file=log, flush=True)
                return 0 if c == "success" else 1
            print("run %s: %s" % (run_id, r.get("status")), file=log, flush=True)
        except Exception as e:  # noqa: BLE001
            print("run %s: not read (%s), retry" % (run_id, e), file=log, flush=True)
        if time.time() - t0 > limit:
            print("run %s: still not finished after %d s" % (run_id, limit), file=log)
            return 1
        sleep(every)


def summary(line):
    p = os.environ.get("GITHUB_STEP_SUMMARY")
    if p:
        with open(p, "a", encoding="utf-8") as f:
            f.write(line + "\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--repo", default=REPO)
    ap.add_argument("--repo-slug", required=True)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("find")
    s.add_argument("--run-id", type=int, required=True)
    s.add_argument("--sha", required=True)
    s.add_argument("--workflow", default="build.yml")
    s = sub.add_parser("wait")
    s.add_argument("--run", required=True)
    s.add_argument("--every", type=int, default=120)
    a = ap.parse_args(argv)
    if a.cmd == "find":
        run, why = find(os.path.abspath(a.repo), a.repo_slug, a.run_id, a.sha, a.workflow)
        line = "same-tree: " + why + ("; nothing is built again, job same-tree ends with that run's result: " + run.get("html_url", "")
                                      if run else "; this run builds")
        print(line, file=sys.stderr)
        summary(line)
        print("run=%s" % (run["id"] if run else ""))
        print("url=%s" % (run.get("html_url", "") if run else ""))
        print("state=%s" % ((run.get("status") if run else "") or ""))
        return 0
    rc = wait(a.repo_slug, a.run, a.every)
    summary("same-tree: run %s %s" % (a.run, "ended green" if rc == 0 else "did NOT end green"))
    return rc


if __name__ == "__main__":
    sys.exit(main())
