"""tools/ci_dedup.py: Build's one run per code tree (design-dev-speed 3.3, row dev-speed-5)."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "dev"))
import ci_dedup as cd  # noqa: E402
import code_tree as ct  # noqa: E402


def git(repo, *args):
    return subprocess.run(["git", "-C", repo] + list(args), capture_output=True, text=True, check=True).stdout.strip()


class Repo(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="ci-dedup-")
        git(self.d, "init", "-q", "-b", "main")
        git(self.d, "config", "user.email", "t@example.invalid")
        git(self.d, "config", "user.name", "t")
        git(self.d, "config", "commit.gpgsign", "false")
        os.makedirs(os.path.join(self.d, "tools", "dev"))
        shutil.copy(os.path.join(os.path.dirname(HERE), "dev", "code_tree.py"), os.path.join(self.d, "tools", "dev"))
        shutil.copy(os.path.join(os.path.dirname(HERE), "ci_scope.py"), os.path.join(self.d, "tools"))
        self.put("src/a.cpp", "int a;\n")
        self.put("docs/plan.md", "plan\n")
        self.put("docs/known-issues.md", "issues\n")
        self.put("README.md", "readme\n")
        self.put("tools/kit/README.md", "kit\n")
        self.put("tools/release/make_kit.ps1", "Copy-Item docs/known-issues.md $kit\n")
        self.base = self.commit("base")

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def put(self, path, text):
        p = os.path.join(self.d, path)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def rm(self, path):
        git(self.d, "rm", "-q", path)

    def commit(self, msg):
        git(self.d, "add", "-A")
        git(self.d, "commit", "-q", "-m", msg)
        return git(self.d, "rev-parse", "HEAD")


class SameTree(Repo):
    def check(self, change, want_same):
        """Same.differing_code agrees with code_tree's hash, both ways round."""
        git(self.d, "checkout", "-q", self.base)
        change()
        other = self.commit("change")
        for mine, theirs in ((self.base, other), (other, self.base)):
            same = cd.Same(self.d, mine)
            equal = ct.Tree(self.d, mine).code_tree() == ct.Tree(self.d, theirs).code_tree()
            self.assertEqual(want_same, equal)
            self.assertEqual(want_same, same.differing_code(theirs) == [], same.differing_code(theirs))
            self.assertEqual(want_same, same.differing_code(theirs, first=False) == [])

    def test_doc_edits_are_the_same_tree(self):
        self.check(lambda: (self.put("docs/plan.md", "plan 2\n"), self.put("README.md", "r2\n"),
                            self.put("tools/kit/README.md", "k2\n")), True)

    def test_new_or_deleted_plain_doc_is_the_same_tree(self):
        self.check(lambda: self.put("docs/new.md", "x\n"), True)
        self.check(lambda: self.rm("docs/plan.md"), True)

    def test_code_edit_differs(self):
        self.check(lambda: self.put("src/a.cpp", "int a = 1;\n"), False)

    def test_kit_read_doc_differs(self):
        self.check(lambda: self.put("docs/known-issues.md", "issues 2\n"), False)

    def test_md_outside_docs_added_or_deleted_differs(self):
        self.check(lambda: self.put("tools/other/README.md", "x\n"), False)
        self.check(lambda: self.rm("tools/kit/README.md"), False)

    def test_kit_script_naming_a_doc_differs(self):
        self.check(lambda: self.put("tools/release/make_kit.ps1", "Copy-Item docs/plan.md $kit\n"), False)


def run(rid, sha, branch="integrate-0141", event="push", status="completed", conclusion="success", created="2026-12-10T10:00:00Z"):
    return {"id": rid, "head_sha": sha, "head_branch": branch, "event": event, "status": status, "conclusion": conclusion,
            "created_at": created, "html_url": "https://x/runs/%d" % rid}


class FakeApi:
    def __init__(self, green=(), running=(), queued=(), fail=False):
        self.lists = {"success": list(green), "in_progress": list(running), "queued": list(queued)}
        self.fail = fail
        self.calls = []

    def __call__(self, slug, path, token=None):
        self.calls.append(path)
        if self.fail:
            raise OSError("HTTP 403")
        status = path.split("status=")[1].split("&")[0]
        return {"workflow_runs": self.lists[status]}


class Find(Repo):
    def setUp(self):
        super().setUp()
        self.put("docs/plan.md", "notes for the release\n")
        self.docs = self.commit("release notes")
        git(self.d, "checkout", "-q", self.base)
        self.put("src/a.cpp", "int a = 2;\n")
        self.code = self.commit("code")

    def find(self, api, sha=None, own=1):
        return cd.find(self.d, "o/r", own, sha or self.docs, get=api)

    def test_full_tier(self):
        self.assertTrue(cd.full_tier(run(1, "x")))
        self.assertTrue(cd.full_tier(run(1, "x", "release-0141", "workflow_dispatch")))
        self.assertTrue(cd.full_tier(run(1, "x", "main")))
        self.assertFalse(cd.full_tier(run(1, "x", "fix-crash-0141", "workflow_dispatch")))
        self.assertFalse(cd.full_tier(run(1, "x", "main", "pull_request")))
        self.assertFalse(cd.full_tier(run(1, "x", "v0.14.0", "push")))

    def test_fast_and_full_proofs_stay_apart(self):
        # DEV TIERS (build.yml): a dev push Build is the FAST tier, never a manual Build's proof; Build full runs prove
        # only Build full (its own workflow's run list), on dev too.
        self.assertFalse(cd.full_tier(run(1, "x", "dev")))
        self.assertFalse(cd.full_tier(run(1, "x", "dev"), "build.yml"))
        self.assertTrue(cd.full_tier(run(1, "x", "dev"), "build-full.yml"))
        self.assertTrue(cd.full_tier(run(1, "x", "dev", "workflow_dispatch"), "build-full.yml"))
        self.assertFalse(cd.full_tier(run(1, "x", "fix-x", "workflow_dispatch"), "build-full.yml"))
        self.assertFalse(cd.full_tier(run(1, "x", "dev", "pull_request"), "build-full.yml"))
        api = FakeApi(green=[run(7, self.base, "dev")])
        r, why = cd.find(self.d, "o/r", 1, self.docs, workflow="build-full.yml", get=api)
        self.assertEqual(7, r["id"], why)
        self.assertTrue(all(p.startswith("/actions/workflows/build-full.yml/runs") for p in api.calls), api.calls)
        r, why = cd.find(self.d, "o/r", 1, self.docs, get=FakeApi(green=[run(7, self.base, "dev")]))
        self.assertIsNone(r, why)

    def test_a_build_full_of_another_sha_is_no_proof_of_its_head(self):
        r = dict(run(1, self.base, "dev", "workflow_dispatch"), display_title="Build full of " + "a" * 40)
        self.assertFalse(cd.full_tier(r, "build-full.yml"))
        with open(os.path.join(os.path.dirname(cd.HERE), ".github", "workflows", "build-full.yml"), encoding="utf-8") as f:
            self.assertIn("format('%s{0}', inputs.sha)" % cd.SHA_RUN_TITLE, f.read())

    def test_green_run_on_a_docs_parent_is_the_proof(self):
        r, why = self.find(FakeApi(green=[run(7, self.base)]))
        self.assertEqual(7, r["id"], why)
        self.assertIn("same code tree as run 7", why)

    def test_same_sha_matches(self):
        r, _ = self.find(FakeApi(running=[run(8, self.docs, status="in_progress", conclusion=None)]))
        self.assertEqual(8, r["id"])

    def test_green_is_preferred_to_running(self):
        r, _ = self.find(FakeApi(green=[run(7, self.base, created="2026-12-10T09:00:00Z")],
                                 running=[run(8, self.docs, status="in_progress", conclusion=None, created="2026-12-10T11:00:00Z")]))
        self.assertEqual(7, r["id"])

    def test_other_code_tree_does_not_match(self):
        r, why = self.find(FakeApi(green=[run(7, self.code)]))
        self.assertIsNone(r, why)

    def test_own_run_branch_tier_and_unknown_commits_never_match(self):
        api = FakeApi(green=[run(1, self.docs), run(2, self.docs, "fix-x", "workflow_dispatch"), run(3, "0" * 40)],
                      running=[run(4, self.base, "fix-x", "workflow_dispatch", "in_progress", None)])
        r, why = self.find(api, own=1)
        self.assertIsNone(r, why)

    def test_listed_green_must_be_completed_success(self):
        r, _ = self.find(FakeApi(green=[run(7, self.base, conclusion="failure")]))
        self.assertIsNone(r)

    def test_api_error_means_build(self):
        r, why = self.find(FakeApi(fail=True))
        self.assertIsNone(r)
        self.assertTrue(why.startswith("no check"), why)


class Wait(unittest.TestCase):
    def wait(self, states):
        seq = iter(states)

        def get(slug, path, token=None):
            s = next(seq)
            if isinstance(s, Exception):
                raise s
            return s
        slept = []
        with open(os.devnull, "w") as log:
            rc = cd.wait("o/r", 5, every=60, get=get, sleep=slept.append, log=log)
        return rc, slept

    def test_green_after_running(self):
        rc, slept = self.wait([{"status": "in_progress"}, OSError("x"), {"status": "completed", "conclusion": "success"}])
        self.assertEqual(0, rc)
        self.assertEqual([60, 60], slept)

    def test_red_or_cancelled_is_red(self):
        for c in ("failure", "cancelled", None):
            self.assertEqual(1, self.wait([{"status": "completed", "conclusion": c}])[0], c)


if __name__ == "__main__":
    unittest.main()
