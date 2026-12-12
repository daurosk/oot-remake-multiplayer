"""tools/ci_scope.py: which Build runs may skip the C++ jobs (B #131 2026-11-26)."""
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import ci_scope as cs  # noqa: E402

WORK = "refs/heads/test-speed-boot-key"
D = "workflow_dispatch"


class Decide(unittest.TestCase):
    def test_python_only_diff_is_scoped(self):
        full, why = cs.decide(D, WORK, ["tools/autotest/rc_tests.py", "tools/autotest/tests/test_rc_tests.py", "docs/plan.md"])
        self.assertFalse(full)
        self.assertTrue(why.startswith("python-only (files: tools/autotest/rc_tests.py"), why)

    def test_one_cpp_file_is_full(self):
        full, why = cs.decide(D, WORK, ["tools/autotest/rc_tests.py", "hookshot/src/coop_menu.cpp"])
        self.assertTrue(full)
        self.assertIn("hookshot/src/coop_menu.cpp", why)

    def test_workflow_change_is_full(self):
        self.assertTrue(cs.decide(D, WORK, ["tools/autotest/rc_tests.py", ".github/workflows/build.yml"])[0])

    def test_kit_and_cpp_side_tool_folders_are_full(self):
        for f in ("tools/hookshot/hs.py", "tools/puppet_pack/pack.py", "tools/release/kit_pack.ps1", "tools/nucleus/handler.js",
                  "tools/ci-runner/x.ps1", "tools/coop_test/main.cpp", "tools/playtest/scripts/a.txt", "lichii/PIN",
                  "hookshot/patches/0001.patch", "CMakeLists.txt", "server/main.cpp", "tools/dev-check.ps1"):
            self.assertTrue(cs.decide(D, WORK, [f])[0], f)

    def test_md_anywhere_is_scoped(self):
        self.assertFalse(cs.decide(D, WORK, ["hookshot/README.md", "docs/plan.md"])[0])

    def test_kit_read_docs_are_full_and_run_longshot(self):
        # review-mod-153-2 00:26: the kits read these; a change to one must build both kits
        for f in ("THIRD_PARTY_NOTICES.md", "docs/known-issues.md", "docs/setup-linux.md", "docs/problem-send-address.txt",
                  "docs/setup.md"):
            self.assertTrue(cs.kit_read(f), f)
            self.assertTrue(cs.decide(D, WORK, ["tools/autotest/a.py", f])[0], f)
            self.assertTrue(cs.longshot_needed(["docs/plan.md", f]), f)
        # a deleted or renamed kit doc: gone from the tree, still named by make_kit_linux.sh (review-mod-153-2 00:28)
        self.assertTrue(cs.kit_named("docs/known-issues.md", cs.kit_scan_text()))
        self.assertFalse(cs.kit_named("docs/no-such-doc-xyz.md", cs.kit_scan_text()))
        self.assertFalse(cs.kit_read("docs/plan.md"))
        self.assertFalse(cs.kit_read("tools/autotest/README.md"))

    def test_kit_read_list_follows_the_kit_scripts(self):
        # drift check: every repo doc a kit script names by "$repo/<path>" (make_kit_linux.sh, the kit tests) or in
        # make_kit_hookshot.ps1's $KitDocs is in the derived list
        import re
        rel = os.path.join(cs.REPO, "tools", "release")
        named = set()
        for name in ("make_kit_linux.sh", os.path.join("tests", "linux_longshot_kit_test.sh"),
                     os.path.join("tests", "linux_longshot_find_test.sh")):
            with open(os.path.join(rel, name), encoding="utf-8") as fh:
                for m in re.finditer(r'\$repo/((?:docs/)?[A-Za-z0-9_.-]+\.(?:md|txt))', fh.read()):
                    named.add(m.group(1))
        with open(os.path.join(rel, "make_kit_hookshot.ps1"), encoding="utf-8") as fh:
            kd = re.search(r"^\$KitDocs = (.*)$", fh.read(), re.M).group(1)
        named.update("docs/" + n for n in re.findall(r"@\('([^']+)'", kd))
        self.assertIn("docs/known-issues.md", named)
        self.assertIn("THIRD_PARTY_NOTICES.md", named)
        missing = sorted(n for n in named if os.path.exists(os.path.join(cs.REPO, n)) and n not in cs.kit_read_paths())
        self.assertEqual(missing, [])

    def test_main_integrate_release_tags_always_full(self):
        for ref in ("refs/heads/main", "refs/heads/dev", "refs/heads/integrate-0120", "refs/heads/release-01112", "refs/tags/v0.12.0"):
            self.assertTrue(cs.decide(D, ref, ["docs/a.md"])[0], ref)

    def test_other_events_always_full(self):
        for ev in ("push", "pull_request", "", "schedule"):
            self.assertTrue(cs.decide(ev, WORK, ["docs/a.md"])[0], ev)

    def test_unknown_or_empty_diff_is_full(self):
        self.assertTrue(cs.decide(D, WORK, None)[0])
        self.assertTrue(cs.decide(D, WORK, [])[0])

    def test_prefix_is_a_folder_not_a_name_start(self):
        self.assertTrue(cs.decide(D, WORK, ["tools/autotest_extra.cpp"])[0])
        self.assertTrue(cs.decide(D, WORK, ["tools/rando.cpp"])[0])

    def test_bad_base_name_gives_no_diff(self):
        self.assertIsNone(cs.changed_files("x; rm -rf /"))


class KitAndBuilder(unittest.TestCase):
    """row dev-speed-9: windows-kit and the Squadala builder run only when one of their inputs changed."""

    def test_kit_skipped_only_for_files_it_never_reads(self):
        for f in ("coop/net/x.cpp", "server/main.cpp", "lichii/hook/coop_hook.cpp", "switch/x.c", "tests/hookshot/a.cpp",
                  "cmake/enet.cmake", "CMakeLists.txt", "hookshot/CMakeLists.txt", "hookshot/compat/a.h",
                  "hookshot/dropin/d.c", "tools/autotest/a.py", "docs/plan.md", ".github/workflows/msvc-hook.yml"):
            self.assertFalse(cs.kit_needed([f]), f)
        for f in ("hookshot/src/coop_pause_menu.cpp", "hookshot/PIN-v4", "hookshot/PIN", "hookshot/patches-v4/0001.patch",
                  "hookshot/patches/0001.patch", "tools/release/kit/scripts/play.ps1", "tools/nucleus/OoTCoop.js",
                  "tools/ci-runner/x.ps1", "tools/puppet_pack/pack.py", "mods/squadala-ui/a.lua", "docs/setup.md",
                  "THIRD_PARTY_NOTICES.md", ".github/workflows/build.yml", "newdir/x", "coopx/a.cpp"):
            self.assertTrue(cs.kit_needed([f]), f)
            self.assertTrue(cs.kit_needed(["coop/a.cpp", f]), f)
        self.assertTrue(cs.kit_needed(None))
        self.assertTrue(cs.kit_needed([]))

    def test_builder_only_for_its_inputs(self):
        for f in ("hookshot/PIN-v4", "hookshot/patches-v4/0040-x.patch", "mods/squadala-ui/init.lua",
                  "tools/squadala_ui_mod.py", "tools/release/squadala_builder.py", "tools/hookshot/zs_shared_test.py",
                  ".github/workflows/squadala-builder.yml"):
            self.assertTrue(cs.builder_needed(["coop/a.cpp", f]), f)
        for f in ("coop/a.cpp", "hookshot/src/a.cpp", "hookshot/PIN", "hookshot/PIN-v4.bak", "hookshot/patches/0001.patch",
                  "docs/plan.md", ".github/workflows/build.yml", "tools/autotest/a.py"):
            self.assertFalse(cs.builder_needed([f]), f)
        self.assertTrue(cs.builder_needed(None))
        self.assertTrue(cs.builder_needed([]))

    def test_builder_inputs_cover_every_path_the_workflow_names(self):
        # drift check: a repo path squadala-builder.yml names (tools/, hookshot/, mods/) is a builder input
        import re
        with open(os.path.join(cs.REPO, ".github", "workflows", "squadala-builder.yml"), encoding="utf-8") as fh:
            text = fh.read()
        named = set(re.findall(r"(?<![A-Za-z0-9_./$-])((?:tools|hookshot|mods)/[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*)", text))
        self.assertIn("hookshot/PIN-v4", named)
        self.assertIn("tools/release/squadala_builder.py", named)
        # (tools/ci_scope.py: the scope job's own tool, it decides whether to build and is no input of the build)
        missing = sorted(n for n in named if not cs.builder_input(n) and not cs.builder_input(n + "/")
                         and n != "tools/ci_scope.py")
        self.assertEqual(missing, [])

    def test_windows_kit_runs_only_scripts_under_the_checked_folders(self):
        # drift check for KIT_NEVER_READ_*: every file the windows-kit job runs is under the folders checked for it
        import re
        with open(os.path.join(cs.REPO, ".github", "workflows", "build.yml"), encoding="utf-8") as fh:
            text = fh.read()
        job = re.search(r"^  windows-kit:\n(.*?)(?=^  [A-Za-z0-9_-]+:\n)", text, re.M | re.S).group(1)
        self.assertIn("needs.scope.outputs.kit == 'true'", job)
        runs = re.findall(r"^\s+run: (.*)$", job, re.M)
        self.assertGreater(len(runs), 20)
        for r in runs:
            for p in re.findall(r"(?:-File |jscript )(\S+)", r):
                self.assertTrue(p.startswith(("tools/release/tests/", "tools/nucleus/", "tools/ci-runner/")), p)

    def test_parts_files(self):
        self.assertEqual(cs.parts_files(D, WORK, True, ["a"], ""), ["a"])
        for event, ref in (("push", "refs/heads/main"), ("push", "refs/tags/v1"), ("pull_request", "refs/pull/1/merge"),
                           (D, "refs/heads/integrate-0141"), ("push", "refs/heads/release-0141"),
                           ("push", "refs/heads/squadala-builder/x")):
            self.assertIsNone(cs.parts_files(event, ref, False, [], "a" * 40), (event, ref))
        self.assertIsNone(cs.pushed_files("0" * 40))
        self.assertIsNone(cs.pushed_files("HEAD; rm -rf /"))


def run(cwd, *args):
    subprocess.run(list(args), cwd=cwd, check=True, capture_output=True, text=True)


class RealGit(unittest.TestCase):
    """changed_files + main on a throwaway repo with its own 'origin'."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = self.tmp.name
        self.origin = os.path.join(t, "origin.git")
        self.repo = os.path.join(t, "repo")
        run(t, "git", "init", "-q", "--bare", self.origin)
        run(t, "git", "init", "-q", self.repo)
        for k, v in (("user.name", "t"), ("user.email", "t@example.invalid"), ("commit.gpgsign", "false")):
            run(self.repo, "git", "config", k, v)
        self.write("hookshot/src/a.cpp", "int a;\n")
        run(self.repo, "git", "add", "-A")
        run(self.repo, "git", "commit", "-q", "-m", "base")
        run(self.repo, "git", "remote", "add", "origin", self.origin)
        run(self.repo, "git", "push", "-q", "origin", "HEAD:refs/heads/integrate-0120")
        run(self.repo, "git", "checkout", "-q", "-b", "work")
        self.cwd = os.getcwd()
        os.chdir(self.repo)

    def tearDown(self):
        os.chdir(self.cwd)
        self.tmp.cleanup()

    def write(self, rel, text):
        p = os.path.join(self.repo, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as fh:
            fh.write(text)

    def commit(self, rel):
        self.write(rel, "x\n")
        run(self.repo, "git", "add", "-A")
        run(self.repo, "git", "commit", "-q", "-m", rel)

    def main_out(self, base="integrate-0120", event=D, ref="refs/heads/work", before=""):
        from io import StringIO
        out, err = StringIO(), StringIO()
        old = sys.stdout, sys.stderr
        sys.stdout, sys.stderr = out, err
        os.environ.pop("GITHUB_STEP_SUMMARY", None)
        try:
            cs.main(["--event", event, "--ref", ref, "--base", base, "--before", before])
        finally:
            sys.stdout, sys.stderr = old
        return out.getvalue().strip(), err.getvalue().strip()

    def test_python_only_branch(self):
        self.commit("tools/autotest/x.py")
        self.assertEqual(cs.changed_files("integrate-0120"), ["tools/autotest/x.py"])
        out, err = self.main_out()
        self.assertEqual(out, "full=false\nlongshot=false\nkit=false\nbuilder=false")
        self.assertEqual(err, "scope: python-only (files: tools/autotest/x.py) (base integrate-0120); "
                              "linux-longshot skipped (every file is one it never reads); "
                              "windows-kit skipped (no kit input changed); builder skipped (no builder input changed)")

    def test_cpp_branch(self):
        self.commit("tools/autotest/x.py")
        self.commit("hookshot/src/b.cpp")
        # local_coop_test.ps1 reads hookshot/src: windows-kit runs
        self.assertEqual(self.main_out()[0], "full=true\nlongshot=true\nkit=true\nbuilder=false")

    def test_windows_only_test_skips_longshot(self):
        self.commit("tools/release/tests/launch_test.ps1")
        self.assertEqual(self.main_out()[0], "full=true\nlongshot=false\nkit=true\nbuilder=true")

    def test_deleted_kit_doc_is_full_and_runs_longshot(self):
        # review-mod-153-2 00:28: the doc is gone from HEAD, the real kit scripts still name it
        self.commit("docs/known-issues.md")
        run(self.repo, "git", "push", "-q", "origin", "HEAD:refs/heads/integrate-0120")
        run(self.repo, "git", "rm", "-q", "docs/known-issues.md")
        run(self.repo, "git", "commit", "-q", "-m", "rm")
        self.assertEqual(cs.changed_files("integrate-0120"), ["docs/known-issues.md"])
        self.assertEqual(self.main_out()[0], "full=true\nlongshot=true\nkit=true\nbuilder=false")

    def test_cpp_outside_hookshot_runs_longshot(self):
        self.commit("coop/net/x.cpp")
        self.assertEqual(self.main_out()[0], "full=true\nlongshot=true\nkit=false\nbuilder=false")

    def test_auto_base_picks_the_newest_integrate(self):
        # integrate-0120 = the base commit; integrate-0121 = one commit later, and work branches off integrate-0121:
        # auto must diff against integrate-0121 (only the work commit), not the stale integrate-0120 (both commits).
        self.commit("hookshot/src/later.cpp")
        run(self.repo, "git", "push", "-q", "origin", "HEAD:refs/heads/integrate-0121")
        self.commit("tools/autotest/x.py")
        self.assertEqual(cs.auto_base(), "integrate-0121")
        out, err = self.main_out("auto")
        self.assertEqual(out, "full=false\nlongshot=false\nkit=false\nbuilder=false")
        self.assertIn("(base integrate-0121 auto)", err)
        # the named base still overrides auto
        self.assertEqual(self.main_out("integrate-0120")[0], "full=true\nlongshot=true\nkit=true\nbuilder=false")

    def test_auto_base_picks_dev_when_newest(self):
        # dev-speed-12: dev is the one integration branch; a branch off dev diffs against dev, not a frozen integrate-*.
        # A branch merely ending in /dev is not a base.
        self.commit("hookshot/src/later.cpp")
        run(self.repo, "git", "push", "-q", "origin", "HEAD:refs/heads/dev")
        self.commit("tools/autotest/x.py")
        run(self.repo, "git", "push", "-q", "origin", "HEAD:refs/heads/work/dev")
        self.assertEqual(cs.auto_base(), "dev")
        out, err = self.main_out("auto")
        self.assertEqual(out, "full=false\nlongshot=false\nkit=false\nbuilder=false")
        self.assertIn("(base dev auto)", err)

    def test_auto_base_same_second_picks_the_later_commit(self):
        # Commits made in the same second (fast CI runners): dev's merge-base descends from integrate-0120's, so dev
        # wins the tie, though "integrate-0120" sorts after "dev".
        ct = subprocess.run(["git", "show", "-s", "--format=%ct", "HEAD"], cwd=self.repo, capture_output=True,
                            text=True, check=True).stdout.strip()
        old = {k: os.environ.get(k) for k in ("GIT_COMMITTER_DATE", "GIT_AUTHOR_DATE")}
        os.environ["GIT_COMMITTER_DATE"] = os.environ["GIT_AUTHOR_DATE"] = "@%s +0000" % ct
        try:
            self.commit("hookshot/src/later.cpp")
            run(self.repo, "git", "push", "-q", "origin", "HEAD:refs/heads/dev")
            self.commit("tools/autotest/x.py")
        finally:
            for k, v in old.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v
        self.assertEqual(cs.auto_base(), "dev")

    def test_auto_base_none_is_full(self):
        run(self.repo, "git", "push", "-q", "origin", ":refs/heads/integrate-0120")
        self.commit("tools/autotest/x.py")
        self.assertIsNone(cs.auto_base())
        self.assertEqual(self.main_out("auto")[0], "full=true\nlongshot=true\nkit=true\nbuilder=true")

    def test_base_moved_on_counts_only_own_commits(self):
        self.commit("tools/autotest/x.py")
        run(self.repo, "git", "checkout", "-q", "-b", "other", "HEAD~1")
        self.commit("hookshot/src/c.cpp")
        run(self.repo, "git", "push", "-q", "origin", "HEAD:refs/heads/integrate-0120")
        run(self.repo, "git", "checkout", "-q", "work")
        self.assertEqual(cs.changed_files("integrate-0120"), ["tools/autotest/x.py"])

    def test_move_out_of_cpp_path_is_full(self):
        os.makedirs(os.path.join(self.repo, "tools", "autotest"))
        run(self.repo, "git", "mv", "hookshot/src/a.cpp", "tools/autotest/a.cpp")
        run(self.repo, "git", "commit", "-q", "-m", "move")
        self.assertEqual(sorted(cs.changed_files("integrate-0120")), ["hookshot/src/a.cpp", "tools/autotest/a.cpp"])
        self.assertEqual(self.main_out()[0].splitlines()[0], "full=true")

    def test_longshot_paths(self):
        for f in ("hookshot/src/a.cpp", "lichii/hook/coop_hook.cpp", "patches/x.ips", "hookshot/patches/0012.ips", "x/patches/y"):
            self.assertTrue(cs.longshot_needed([f]), f)
        # every path the job builds or reads (review-mod-153-2 00:23), and anything unknown
        for f in ("coop/host/a.hpp", "coop/net/b.cpp", "server/main.cpp", "cmake/enet.cmake", "CMakeLists.txt",
                  "tools/release/make_kit_linux.sh", "tools/release/x.sh", "tools/release/kit/scripts/kit-paths.ps1",
                  "tools/release/tests/fixtures/linux-longshot-v0.11.2/x.ps1", "tools/release/tests/kit_pack_check.py",
                  "tools/puppet_pack/charsel/data/x", "tools/hookshot/x.py", "tools/hookshot/host_compile_check.sh",
                  ".github/workflows/build.yml", "tests/hookshot/load_module.c", "src/net/x.cpp", "newdir/x"):
            self.assertTrue(cs.longshot_needed([f]), f)
            self.assertTrue(cs.longshot_needed(["docs/a.md", f]), f)
        for f in ("tools/autotest/a.py", "docs/plan.md", "tools/autotest/README.md", "tools/release/tests/launch_test.ps1",
                  ".github/workflows/content-guard.yml"):
            self.assertFalse(cs.longshot_needed([f]), f)
        self.assertTrue(cs.longshot_needed(None))
        self.assertTrue(cs.longshot_needed([]))

    def head(self):
        return subprocess.run(["git", "rev-parse", "HEAD"], cwd=self.repo, check=True, capture_output=True,
                              text=True).stdout.strip()

    def test_push_to_integrate_judges_kit_and_builder_on_its_own_commits(self):
        # row dev-speed-9: a push of C++-only commits skips windows-kit and the builder; full and longshot stay true
        before = self.head()
        self.commit("coop/net/x.cpp")
        self.commit("server/main.cpp")
        push = dict(event="push", ref="refs/heads/integrate-0141", before=before)
        self.assertEqual(cs.pushed_files(before), ["coop/net/x.cpp", "server/main.cpp"])
        out, err = self.main_out(**push)
        self.assertEqual(out, "full=true\nlongshot=true\nkit=false\nbuilder=false")
        self.assertIn("windows-kit skipped (no kit input changed); builder skipped (no builder input changed)", err)
        self.commit("hookshot/patches-v4/0001-x.patch")
        self.assertEqual(self.main_out(**push)[0], "full=true\nlongshot=true\nkit=true\nbuilder=true")

    def test_push_with_unknown_before_runs_both(self):
        self.commit("coop/net/x.cpp")
        for before in ("", "0" * 40, "f" * 40, "not-a-sha"):
            self.assertEqual(self.main_out(event="push", ref="refs/heads/integrate-0141", before=before)[0],
                             "full=true\nlongshot=true\nkit=true\nbuilder=true", before)

    def test_main_tags_release_and_prs_run_both(self):
        before = self.head()
        self.commit("coop/net/x.cpp")
        for event, ref in (("push", "refs/heads/main"), ("push", "refs/tags/v0.14.1"), ("push", "refs/heads/release-0141"),
                           ("pull_request", "refs/pull/7/merge"), (D, "refs/heads/integrate-0141"), (D, "refs/heads/main")):
            self.assertEqual(self.main_out(event=event, ref=ref, before=before)[0].splitlines()[2:],
                             ["kit=true", "builder=true"], (event, ref))

    def test_missing_base_is_full(self):
        self.commit("tools/autotest/x.py")
        self.assertIsNone(cs.changed_files("no-such-branch"))
        self.assertTrue(cs.decide(D, "refs/heads/work", None)[0])


if __name__ == "__main__":
    unittest.main()
