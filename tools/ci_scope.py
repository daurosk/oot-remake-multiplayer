"""Build's scope job: does this run need the C++ jobs (windows, linux, linux-longshot) or only python-tools?

B #131 2026-11-26: ~10 full Builds queued, most for branches that touch only tools/autotest python, each running the
whole C++ matrix. A manual run on a work branch whose diff (vs its merge-base with --base) touches only the paths in
SCOPED runs python-tools only; everything else runs the full matrix. main, integrate-*, release-*, tags and pull
requests always run full (they are the proofs a release rests on).

SCOPED is the one table: folders whose files no C++ job, kit script or kit test reads (checked 2026-11-26 against
build.yml's windows/linux/linux-longshot steps, tools/release/*.ps1|*.sh and CMakeLists.txt). tools/hookshot,
tools/puppet_pack, tools/release, tools/nucleus, tools/ci-runner, tools/coop_test and tools/playtest are NOT in it:
the kit or a C++/windows job uses them. Adding a folder here needs that same check.

BRANCH TIER (OWNER 2026-11-28 00:16 UTC via B #160): a manual run on a work branch is the branch tier (build.yml: scope,
python-tools ubuntu+windows 3.12, windows, linux (clang), and linux-longshot unless EVERY changed file is one that job
never reads: LONGSHOT_NEVER_READ). asan, tsan, gcc and Python 3.10 run only on integrate-*/main/release-*/tag Builds.
`longshot=true|false` says whether linux-longshot runs (any doubt = true).

BASE (same go): --base auto (the default) picks the origin/integrate-* whose merge-base with HEAD is the newest commit
(committer time), so a branch off integrate-0121 is not diffed against a stale integrate-0120 (that sent every tests-only
branch to the full Build). A named --base (the workflow's `base` input) overrides it.

KIT AND BUILDER (design-dev-speed 3.3, row dev-speed-9): `kit=true|false` says whether build.yml's windows-kit job (the
Windows kit tests) runs; `builder=true|false` whether squadala-builder.yml builds (its own scope job runs this script).
Each is false only when a KNOWN, NON-EMPTY diff touches none of that job's inputs:
  - windows-kit is skipped when every changed file is one it never reads (KIT_NEVER_READ_*: the C++-only folders, which
    no kit test or kit script reads from the repo; hookshot/src IS read, by local_coop_test.ps1);
  - the builder is skipped when no changed file is a builder input (BUILDER_INPUTS: PIN-v4, patches-v4, mods/,
    tools/release, tools/hookshot, tools/squadala_ui_mod.py and the workflow itself).
The diff: a manual run on a work branch, the merge-base diff above; a PUSH to integrate-* or dev,
--before..HEAD (the push's own commits; GitHub's github.event.before). main, release-*, tags, pull requests, a manual
run on main / integrate-* / release-* and a push whose before is unknown (new branch, all zeros, not fetched) run both.
A Build that skipped windows-kit is no publish proof (publish.ps1 -ProofJobs): a manual run with full_run, or a
release-tier gate receipt (it runs the kit tests), proves such a code tree.

Prints `full=`, `longshot=`, `kit=` and `builder=` true|false (for $GITHUB_OUTPUT) on stdout and one `scope: ...` line on
stderr and in $GITHUB_STEP_SUMMARY.
Any doubt (unknown event, no merge-base, git error, empty diff) = full.
"""
import argparse
import fnmatch
import os
import re
import subprocess
import sys

SCOPED = (
    "docs/**",
    "**.md",
    "tools/autotest/**",
    "tools/game_scan/**",
    "tools/netsim/**",
    "tools/discord-bot/**",
    "tools/rando/**",
    "tools/tests/**",
    "tools/ci_scope.py",
    "tools/check_content.py",
    "tools/address_index.py",
    "tools/check_actions.py",
    "tools/check_actions_test.py",
)

ALWAYS_FULL_REF = re.compile(r"^refs/(heads/(main|dev|integrate-.*|release-.*)|tags/.*)$")
# linux-longshot is skipped in the branch tier only when EVERY changed file is one it never reads (review-mod-153-2
# 2026-11-28 00:23: it builds CMakeLists.txt, cmake/, coop/, server/, hookshot/, reads tools/release (make_kit_linux.sh,
# linux_longshot_kit_test.sh, linux_longshot_find_test.sh (it reads hookshot/PIN-v4), kit-paths.ps1, tests/fixtures),
# tools/puppet_pack, tools/hookshot and build.yml itself).
# The SCOPED python-only paths, plus: the Windows-only test scripts directly in tools/release/tests (*.ps1, none named by
# make_kit_linux.sh, linux_longshot_kit_test.sh, linux_longshot_find_test.sh, host_compile_check.sh or kit_pack_check.py;
# fixtures/ excluded), and the content guard workflow. Adding a path here needs that same check; any doubt = linux-longshot runs.
LONGSHOT_NEVER_READ_FILES = (".github/workflows/content-guard.yml",)
LONGSHOT_NEVER_READ_DIR_EXT = (("tools/release/tests", ".ps1"),)
BASE_NAME = re.compile(r"^[A-Za-z0-9._/-]+$")

# windows-kit (build.yml) never reads these (checked 2026-12-10, row dev-speed-9, against every script the job runs:
# tools/release/tests/*.ps1, tools/nucleus/test_handler.js, tools/ci-runner/*_test.ps1 and what they dot-source from
# tools/release/kit/scripts; their 'server\...', 'hookshot\patches\...' names are paths inside a made-up kit, not the
# repo). NOT here: hookshot/src (local_coop_test.ps1 reads its .cpp/.h), hookshot/PIN*, hookshot/patches*, tools/**,
# mods/**, kit-read docs. Adding a path needs that same check; any doubt = windows-kit runs.
KIT_NEVER_READ_DIRS = ("coop/", "server/", "lichii/", "switch/", "tests/", "cmake/", "hookshot/compat/", "hookshot/dropin/")
KIT_NEVER_READ_FILES = ("CMakeLists.txt", "hookshot/CMakeLists.txt", ".github/workflows/content-guard.yml",
                        ".github/workflows/msvc-hook.yml")
# Everything squadala-builder.yml reads from the repo (a folder ends in '/'). tools/tests/test_ci_scope.py checks that
# every repo path the workflow names is under one of these. Any doubt = the builder runs.
BUILDER_INPUTS = ("hookshot/PIN-v4", "hookshot/patches-v4/", "mods/", "tools/release/", "tools/hookshot/",
                  "tools/squadala_ui_mod.py", ".github/workflows/squadala-builder.yml")
# A push to one of these is diffed against its github.event.before (kit / builder); main stays the full proof.
# Not squadala-builder/*: a push there asks for a build, and its newer push cancels the older run (never skip it).
PUSH_DIFF_REF = re.compile(r"^refs/heads/(dev|integrate-.*)$")
SHA = re.compile(r"^[0-9a-f]{40}$")

# KIT-READ docs (review-mod-153-2 2026-11-28 00:26): SCOPED has docs/** and **.md, but the kits copy or read some of them
# (make_kit_linux.sh: docs/setup-linux.md, docs/known-issues.md, THIRD_PARTY_NOTICES.md; make_kit_hookshot.ps1 $KitDocs:
# setup.md, known-issues.md; linux_longshot_kit_test.sh: docs/problem-send-address.txt; ...). Such a file is never
# python-only (the windows job builds the Windows kit) and never skips linux-longshot. The list is not typed in here: it is
# derived at run time from the files that build or test a kit (KIT_SCAN), so it cannot drift from them. A docs/ file or
# repo-root file is kit-read when its repo path (/ or \), its docs\ path or its bare name (any case, as one token) occurs
# in any of them. Over-matching (e.g. README.md) only costs a full run; any doubt = kit-read.
KIT_SCAN = ("tools/release/", "tools/hookshot/", "tools/puppet_pack/", "cmake/", "CMakeLists.txt",
            ".github/workflows/build.yml")
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_kit_blob = {}


def kit_scan_text(repo=None):
    """The lower-cased text of every tracked file under KIT_SCAN (cached per repo); None when git lists nothing."""
    root = repo or REPO
    if root in _kit_blob:
        return _kit_blob[root]
    try:
        files = subprocess.run(["git", "-C", root, "ls-files"], capture_output=True, text=True, check=True).stdout.splitlines()
    except (OSError, subprocess.CalledProcessError):
        files = []
    text = []
    for f in files:
        if f.startswith(KIT_SCAN) or f in KIT_SCAN:
            try:
                with open(os.path.join(root, f), encoding="utf-8", errors="replace") as fh:
                    text.append(fh.read())
            except OSError:
                pass
    blob = "\n".join(text).lower() if files else None
    _kit_blob[root] = blob
    return blob


def kit_named(path, blob):
    """True when blob names path: its repo path (/ or \), or its bare name (any case) as one token."""
    lp = path.lower()
    name = lp.rsplit("/", 1)[-1]
    return lp in blob or lp.replace("/", "\\") in blob or \
        re.search(r"(?<![a-z0-9_.-])" + re.escape(name) + r"(?![a-z0-9_-])", blob) is not None


def kit_read(path, repo=None):
    """True when a kit script or kit test may read path (docs/** or a repo-root file). The CHANGED path itself is
    matched, so a deleted or renamed kit doc (gone from the tree, still named by a kit script) counts too
    (review-mod-153-2 00:28). No git listing = True."""
    if not (path.startswith("docs/") or "/" not in path):
        return False
    blob = kit_scan_text(repo)
    return blob is None or kit_named(path, blob)


def kit_read_paths(repo=None):
    """The tracked docs/** and repo-root files kit_read() says yes to (for the drift test and the report)."""
    root = repo or REPO
    try:
        files = subprocess.run(["git", "-C", root, "ls-files"], capture_output=True, text=True, check=True).stdout.splitlines()
    except (OSError, subprocess.CalledProcessError):
        return None
    return {f for f in files if kit_read(f, repo)}


def scoped_path(path):
    """True when path matches a SCOPED pattern ('**' = any depth, '**.md' = any .md file) and is not kit-read."""
    if kit_read(path):
        return False
    for pat in SCOPED:
        if pat == "**.md":
            if path.lower().endswith(".md"):
                return True
        elif pat.endswith("/**"):
            if path.startswith(pat[:-2]):
                return True
        elif fnmatch.fnmatchcase(path, pat):
            return True
    return False


def decide(event, ref, files):
    """(full, reason). Only a workflow_dispatch on a work branch can be python-only."""
    if event != "workflow_dispatch":
        return True, "full (event %s)" % (event or "?")
    if ALWAYS_FULL_REF.match(ref or ""):
        return True, "full (%s always runs full)" % ref
    if files is None:
        return True, "full (no diff: merge-base not found)"
    if not files:
        return True, "full (empty diff)"
    outside = [f for f in files if not scoped_path(f)]
    if outside:
        return True, "full (files outside the python-only paths: %s)" % ", ".join(outside[:10])
    return False, "python-only (files: %s)" % ", ".join(files[:20]) + (" +%d more" % (len(files) - 20) if len(files) > 20 else "")


def longshot_never_read(path):
    """True when linux-longshot never reads path (see LONGSHOT_NEVER_READ_*)."""
    if scoped_path(path) or path in LONGSHOT_NEVER_READ_FILES:
        return True
    d, _, name = path.rpartition("/")
    return any(d == folder and name.lower().endswith(ext) for folder, ext in LONGSHOT_NEVER_READ_DIR_EXT)


def kit_never_read(path):
    """True when build.yml's windows-kit job never reads path (see KIT_NEVER_READ_*)."""
    if scoped_path(path) or path in KIT_NEVER_READ_FILES:
        return True
    return path.startswith(KIT_NEVER_READ_DIRS)


def kit_needed(files):
    """True when windows-kit must run: unknown/empty diff, or any file it may read."""
    if not files:
        return True
    return not all(kit_never_read(f) for f in files)


def builder_input(path):
    """True when squadala-builder.yml may read path (BUILDER_INPUTS)."""
    return any(path == p or (p.endswith("/") and path.startswith(p)) for p in BUILDER_INPUTS)


def builder_needed(files):
    """True when the Squadala builder must build: unknown/empty diff, or any builder input changed."""
    if not files:
        return True
    return any(builder_input(f) for f in files)


def longshot_needed(files):
    """True when linux-longshot must run in the branch tier: unknown/empty diff, or any file it may read."""
    if not files:
        return True
    return not all(longshot_never_read(f) for f in files)


def git(*args):
    return subprocess.run(["git"] + list(args), capture_output=True, text=True, check=True).stdout


def changed_files(base):
    """Files changed between HEAD and its merge-base with origin/<base>, or None when that is not known.
    --no-renames: a file moved out of a C++ path lists its old path too (review-c123-8 10:47), so the move runs full."""
    if not BASE_NAME.match(base or ""):
        return None
    try:
        git("fetch", "--no-tags", "--filter=blob:none", "origin", "+refs/heads/%s:refs/remotes/origin/%s" % (base, base))
        mb = git("merge-base", "HEAD", "origin/" + base).strip()
        return [l for l in git("diff", "--name-only", "--no-renames", mb, "HEAD").splitlines() if l]
    except (subprocess.CalledProcessError, OSError):
        return None


def pushed_files(before):
    """Files changed by a push: --before..HEAD, or None when before is not a known commit (new branch: all zeros)."""
    if not SHA.match(before or "") or before == "0" * 40:
        return None
    try:
        try:
            git("cat-file", "-e", before + "^{commit}")
        except subprocess.CalledProcessError:
            git("fetch", "--no-tags", "--filter=blob:none", "origin", before)
        return [l for l in git("diff", "--name-only", "--no-renames", before, "HEAD").splitlines() if l]
    except (subprocess.CalledProcessError, OSError):
        return None


def auto_base():
    """The dev or integrate-* branch whose merge-base with HEAD is the newest commit (committer time), or None."""
    try:
        heads = [l.split("refs/heads/", 1)[1] for l in git("ls-remote", "--heads", "origin", "integrate-*", "dev").splitlines()
                 if "refs/heads/" in l]
        heads = [h for h in heads if h == "dev" or h.startswith("integrate-")]
    except (subprocess.CalledProcessError, OSError):
        return None
    best = None
    for b in heads:
        if not BASE_NAME.match(b):
            continue
        try:
            git("fetch", "--no-tags", "--filter=blob:none", "origin", "+refs/heads/%s:refs/remotes/origin/%s" % (b, b))
            mb = git("merge-base", "HEAD", "origin/" + b).strip()
            t = int(git("show", "-s", "--format=%ct", mb).strip())
        except (subprocess.CalledProcessError, OSError, ValueError):
            continue
        # A tie in committer seconds (commits made in the same second: CI's test repos) goes to the merge-base that
        # descends from the other one, then to the later name (integrate-0121 over integrate-0120).
        if best is None or t > best[0] or (t == best[0] and (_descends(mb, best[2]) or (mb == best[2] and b > best[1]))):
            best = (t, b, mb)
    return best[1] if best else None


def _descends(new, old):
    """new is a later commit than old on old's line (old is its ancestor, not the same commit)."""
    if new == old:
        return False
    try:
        git("merge-base", "--is-ancestor", old, new)
        return True
    except (subprocess.CalledProcessError, OSError):
        return False


def parts_files(event, ref, branch, files, before):
    """The diff windows-kit and the builder are judged on: a work-branch manual run's merge-base diff, a push to a
    PUSH_DIFF_REF's before..HEAD; None (both run) for everything else."""
    if branch:
        return files
    if event == "push" and PUSH_DIFF_REF.match(ref or ""):
        return pushed_files(before)
    return None


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--event", default=os.environ.get("GITHUB_EVENT_NAME", ""))
    p.add_argument("--ref", default=os.environ.get("GITHUB_REF", ""))
    p.add_argument("--base", default="auto", help="dev or integrate-* branch to diff against; auto = newest merge-base")
    p.add_argument("--before", default="", help="a push's github.event.before (kit / builder diff of a push)")
    a = p.parse_args(argv)
    branch = a.event == "workflow_dispatch" and not ALWAYS_FULL_REF.match(a.ref)
    base = a.base
    if branch and base in ("", "auto"):
        base = auto_base() or "?"
    files = changed_files(base) if branch else []
    full, reason = decide(a.event, a.ref, files)
    longshot = (not branch) or longshot_needed(files)
    jobs_files = parts_files(a.event, a.ref, branch, files, a.before)
    kit = kit_needed(jobs_files)
    builder = builder_needed(jobs_files)
    line = "scope: %s (base %s%s); linux-longshot %s; windows-kit %s; builder %s" % (
        reason, base, " auto" if a.base in ("", "auto") and branch else "",
        "runs" if longshot else "skipped (every file is one it never reads)",
        "runs" if kit else "skipped (no kit input changed)",
        "builds" if builder else "skipped (no builder input changed)")
    print("full=%s" % ("true" if full else "false"))
    print("longshot=%s" % ("true" if longshot else "false"))
    print("kit=%s" % ("true" if kit else "false"))
    print("builder=%s" % ("true" if builder else "false"))
    print(line, file=sys.stderr)
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as fh:
            fh.write(line + ("\n\nC++ jobs (windows, linux, linux-longshot) SKIPPED: python-only diff.\n" if not full else "\n"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
