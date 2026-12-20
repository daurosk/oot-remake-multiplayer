"""CI LOCAL (bs-10): tools/ci-runner/wsl/squadala-checkout.sh and git-mirror.sh against a local fake GitHub repo.

squadala-checkout checks a job's commit out from the WSL runners' git mirror; any non-zero exit makes the workflow
fall back to actions/checkout, so the cases below pin down when it succeeds, what the workspace holds afterwards
(same commit, clean tree, origin/* branches, tags, origin URL as GitHub's) and that it fails (never guesses) when the
commit cannot be had. Needs bash + git (Git for Windows' own bash on Windows, never WSL's); git-mirror.sh (root,
runuser) only on Linux.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
WSL = ROOT / "tools" / "ci-runner" / "wsl"
CHECKOUT = WSL / "squadala-checkout.sh"
MIRROR = WSL / "git-mirror.sh"


def find_bash():
    if os.name != "nt":
        return shutil.which("bash")
    git = shutil.which("git")
    if not git:
        return None
    # Git for Windows: <root>/cmd/git.exe or <root>/bin/git.exe -> <root>/bin/bash.exe (System32 bash is WSL: never)
    # (git.exe in <root>\cmd, <root>\bin, <root>\mingw64\bin or <root>\ucrt64\bin)
    for parent in list(pathlib.Path(git).resolve().parents)[:3]:
        cand = parent / "bin" / "bash.exe"
        if cand.is_file():
            return str(cand)
    return None


BASH = find_bash()


def git(cwd, *args):
    return subprocess.run(["git", "-C", str(cwd)] + list(args), check=True, capture_output=True, text=True).stdout.strip()


def p(path):
    return pathlib.Path(path).as_posix()


@unittest.skipUnless(BASH, "no bash")
class CheckoutTest(unittest.TestCase):
    def setUp(self):
        self.tmp = pathlib.Path(tempfile.mkdtemp(prefix="sq-checkout-"))
        self.up = self.tmp / "up"
        self.up.mkdir()
        git(self.up, "init", "-q", "-b", "dev")
        git(self.up, "config", "user.email", "t@example.invalid")
        git(self.up, "config", "user.name", "t")
        (self.up / "a.txt").write_text("one\n")
        git(self.up, "add", "a.txt")
        git(self.up, "commit", "-q", "-m", "one")
        git(self.up, "tag", "v1")
        self.c1 = git(self.up, "rev-parse", "HEAD")
        self.mirror = self.tmp / "repo.git"
        git(self.tmp, "clone", "-q", "--bare", str(self.up), str(self.mirror))
        git(self.mirror, "config", "--add", "remote.origin.fetch", "+refs/heads/*:refs/heads/*")
        git(self.mirror, "config", "--add", "remote.origin.fetch", "+refs/tags/*:refs/tags/*")
        self.ws = self.tmp / "ws"
        self.ws.mkdir()

    def tearDown(self):
        def onerr(func, path, _):
            os.chmod(path, 0o700)
            func(path)
        shutil.rmtree(self.tmp, onerror=onerr)

    def commit_up(self, text):
        (self.up / "a.txt").write_text(text)
        git(self.up, "commit", "-q", "-am", text.strip())
        return git(self.up, "rev-parse", "HEAD")

    def run_checkout(self, want, mirror=None):
        env = dict(os.environ, GITHUB_WORKSPACE=p(self.ws), GITHUB_SERVER_URL="https://example.invalid",
                   GITHUB_REPOSITORY="o/r", SQUADALA_GIT_MIRROR=p(mirror or self.mirror),
                   SQUADALA_CHECKOUT_BACKOFF="0")
        return subprocess.run([BASH, p(CHECKOUT), want], env=env, capture_output=True, text=True, timeout=300)

    def assert_at(self, sha):
        self.assertEqual(git(self.ws, "rev-parse", "HEAD"), sha)
        self.assertEqual(git(self.ws, "status", "--porcelain", "--ignored"), "")
        self.assertEqual(git(self.ws, "remote", "get-url", "origin"), "https://example.invalid/o/r")

    def test_no_mirror_exit_3(self):
        r = self.run_checkout(self.c1, mirror=self.tmp / "missing.git")
        self.assertEqual(r.returncode, 3, r.stdout + r.stderr)

    def test_sha_branches_tags(self):
        r = self.run_checkout(self.c1)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_at(self.c1)
        self.assertEqual(git(self.ws, "rev-parse", "origin/dev"), self.c1)
        self.assertEqual(git(self.ws, "rev-parse", "v1^{commit}"), self.c1)
        self.assertEqual((self.ws / "a.txt").read_text(), "one\n")
        self.assertIn("from the mirror", r.stdout)

    def test_new_commit_updates_mirror_and_reuses_workspace(self):
        self.assertEqual(self.run_checkout(self.c1).returncode, 0)
        c2 = self.commit_up("two\n")
        (self.ws / "stray.txt").write_text("x")
        (self.ws / "a.txt").write_text("dirty\n")
        r = self.run_checkout(c2)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_at(c2)
        self.assertFalse((self.ws / "stray.txt").exists())
        self.assertEqual(git(self.ws, "rev-parse", "origin/dev"), c2)
        self.assertEqual(git(self.mirror, "rev-parse", "dev"), c2)

    def test_branch_name(self):
        c2 = self.commit_up("two\n")
        r = self.run_checkout("dev")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_at(c2)

    def test_other_clone_in_workspace_is_replaced(self):
        git(self.tmp, "clone", "-q", str(self.up), str(self.ws / "sub"))
        git(self.ws, "init", "-q")
        (self.ws / "left.txt").write_text("x")
        r = self.run_checkout(self.c1)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_at(self.c1)
        self.assertFalse((self.ws / "left.txt").exists())
        self.assertFalse((self.ws / "sub").exists())

    def test_github_down_known_commit_still_checks_out(self):
        git(self.mirror, "config", "remote.origin.url", p(self.tmp / "gone"))
        r = self.run_checkout(self.c1)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_at(self.c1)
        self.assertIn("using the mirror as it is", r.stdout)

    def test_github_down_unknown_commit_fails(self):
        c2 = self.commit_up("two\n")
        git(self.mirror, "config", "remote.origin.url", p(self.tmp / "gone"))
        r = self.run_checkout(c2)
        self.assertNotIn(r.returncode, (0, 3), r.stdout + r.stderr)

    def test_github_down_branch_name_fails(self):
        git(self.mirror, "config", "remote.origin.url", p(self.tmp / "gone"))
        r = self.run_checkout("dev")   # the mirror's dev may be old: never guessed
        self.assertNotIn(r.returncode, (0, 3), r.stdout + r.stderr)

    def test_shallow_workspace_is_rebuilt(self):
        self.assertEqual(self.run_checkout(self.c1).returncode, 0)
        (self.ws / ".git" / "shallow").write_text(self.c1 + "\n")
        r = self.run_checkout(self.c1)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_at(self.c1)
        self.assertFalse((self.ws / ".git" / "shallow").exists())

    def test_sha_on_no_branch_is_fetched_by_id(self):
        c2 = self.commit_up("two\n")
        git(self.up, "reset", "-q", "--hard", self.c1)   # c2 on no branch upstream, still fetchable by id
        git(self.up, "config", "uploadpack.allowAnySHA1InWant", "true")
        r = self.run_checkout(c2)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assert_at(c2)


@unittest.skipUnless(BASH and sys.platform.startswith("linux") and shutil.which("runuser") is not None, "Linux only")
class GitMirrorTest(unittest.TestCase):
    def test_seed_then_fetch(self):
        tmp = pathlib.Path(tempfile.mkdtemp(prefix="sq-mirror-"))
        try:
            up = tmp / "up"
            up.mkdir()
            git(up, "init", "-q", "-b", "dev")
            git(up, "-c", "user.email=t@example.invalid", "-c", "user.name=t", "commit", "-q", "--allow-empty", "-m", "one")
            c1 = git(up, "rev-parse", "HEAD")
            clone = tmp / "clone"
            git(tmp, "clone", "-q", str(up), str(clone))
            bundle = tmp / "seed.bundle"
            git(clone, "bundle", "create", "-q", str(bundle), "--exclude=refs/remotes/origin/HEAD", "--remotes=origin", "--tags")
            git(up, "-c", "user.email=t@example.invalid", "-c", "user.name=t", "commit", "-q", "--allow-empty", "-m", "two")
            c2 = git(up, "rev-parse", "HEAD")
            import getpass
            env = dict(os.environ, MIRROR_USER=getpass.getuser(), MIRROR_DIR=str(tmp / "cache"), MIRROR_URL=str(up))
            r = subprocess.run([BASH, str(MIRROR), str(bundle)], env=env, capture_output=True, text=True, timeout=300)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("seeded from the bundle (1 branches)", r.stdout)
            m = tmp / "cache" / "repo.git"
            self.assertEqual(git(m, "rev-parse", "dev"), c2)
            self.assertNotEqual(c1, c2)
            self.assertEqual(git(m, "config", "gc.auto"), "0")
            self.assertFalse(bundle.exists())
            r = subprocess.run([BASH, str(MIRROR)], env=dict(env, MIRROR_FETCH="0"), capture_output=True, text=True, timeout=300)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(git(m, "config", "--get-all", "remote.origin.fetch").splitlines(),
                             ["+refs/heads/*:refs/heads/*", "+refs/tags/*:refs/tags/*"])
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
