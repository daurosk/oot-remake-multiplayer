"""tools/dev/code_tree.py: the code tree hash (doc-only files left out), changed files, build.yml step reading,
the g++ flags from an MSVC compdb and the receipt lookup (design-dev-speed 3.2, row dev-speed-4)."""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import code_tree as ct  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))


def run(repo, *args):
    return subprocess.run(["git", "-C", repo] + list(args), capture_output=True, text=True, check=True).stdout.strip()


class TempRepo(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="code-tree-")
        run(self.d, "init", "-q", "-b", "main")
        run(self.d, "config", "user.email", "t@example.invalid")
        run(self.d, "config", "user.name", "t")
        run(self.d, "config", "commit.gpgsign", "false")
        self.put("src/a.cpp", "int a;\n")
        self.put("docs/plan.md", "plan\n")
        self.put("docs/known-issues.md", "issues\n")
        self.put("docs/sync-coverage.md", "rows\n")
        self.put("README.md", "readme\n")
        self.put("tools/kit/README.md", "kit\n")
        self.put("tools/release/make_kit.ps1", "Copy-Item docs/known-issues.md $kit\n")
        self.put("tools/autotest/sync_rows.py", "DOC = os.path.join(ROOT, 'docs', 'sync-coverage.md')\n# docs/plan.md in a comment\n")
        self.base = self.commit("base")

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def put(self, path, text):
        p = os.path.join(self.d, path)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def commit(self, msg):
        run(self.d, "add", "-A")
        run(self.d, "commit", "-q", "-m", msg)
        return run(self.d, "rev-parse", "HEAD")

    def tree(self, rev="HEAD"):
        return ct.Tree(self.d, rev).code_tree()


class CodeTree(TempRepo):
    def test_doc_patterns_are_ci_scope_scoped(self):
        for p in ct.DOC_PATTERNS:
            self.assertIn(p, ct.cs.SCOPED)

    def test_doc_only_edit_keeps_the_hash(self):
        h = self.tree()
        self.put("docs/plan.md", "plan 2\n")
        self.put("README.md", "readme 2\n")
        self.put("tools/kit/README.md", "kit 2\n")
        self.commit("docs")
        self.assertEqual(h, self.tree())
        self.assertEqual(64, len(h))

    def test_code_edit_changes_the_hash(self):
        h = self.tree()
        self.put("src/a.cpp", "int a = 1;\n")
        self.commit("code")
        self.assertNotEqual(h, self.tree())

    def test_kit_read_doc_is_code(self):
        h = self.tree()
        self.put("docs/known-issues.md", "issues 2\n")
        self.commit("kit doc")
        self.assertNotEqual(h, self.tree())
        self.assertEqual("code", ct.Tree(self.d, "HEAD").kind("docs/known-issues.md"))

    def test_python_read_doc_is_code(self):
        h = self.tree()
        self.put("docs/sync-coverage.md", "rows 2\n")
        self.commit("python-read doc")
        self.assertNotEqual(h, self.tree())
        t = ct.Tree(self.d, "HEAD")
        self.assertEqual("code", t.kind("docs/sync-coverage.md"))
        self.assertEqual("doc", t.kind("docs/plan.md"))           # named only in a comment

    def test_md_outside_docs_counts_by_name(self):
        h = self.tree()
        self.assertEqual("name", ct.Tree(self.d, "HEAD").kind("tools/kit/README.md"))
        os.remove(os.path.join(self.d, "tools", "kit", "README.md"))
        self.commit("drop a README")
        self.assertNotEqual(h, self.tree())

    def test_new_doc_in_docs_keeps_the_hash(self):
        h = self.tree()
        self.put("docs/release-notes-x.md", "notes\n")
        self.commit("notes")
        self.assertEqual(h, self.tree())

    def test_hash_is_the_same_from_another_clone(self):
        other = tempfile.mkdtemp(prefix="code-tree-clone-")
        try:
            subprocess.run(["git", "clone", "-q", self.d, other], check=True, capture_output=True)
            self.assertEqual(self.tree(), ct.Tree(other, "HEAD").code_tree())
        finally:
            shutil.rmtree(other, ignore_errors=True)

    def test_info_changed_against_a_named_base(self):
        run(self.d, "branch", "base-branch")
        self.put("src/b.cpp", "int b;\n")
        self.put("docs/plan.md", "plan 3\n")
        self.commit("work")
        i = ct.info(self.d, "HEAD", "base-branch")
        self.assertEqual(self.base, i["merge_base"])
        self.assertEqual(["docs/plan.md", "src/b.cpp"], sorted(i["changed"]))
        self.assertEqual(["src/b.cpp"], i["code_changed"])

    def test_auto_base_without_remotes_is_unknown(self):
        i = ct.info(self.d, "HEAD", "auto")
        self.assertIsNone(i["merge_base"])
        self.assertIsNone(i["changed"])          # unknown diff: the gate runs everything

    def test_auto_base_picks_the_newest_merge_base(self):
        run(self.d, "update-ref", "refs/remotes/origin/main", self.base)
        self.put("src/c.cpp", "int c;\n")
        newer = self.commit("integrate")
        run(self.d, "update-ref", "refs/remotes/origin/integrate-9", newer)
        self.put("src/d.cpp", "int d;\n")
        self.commit("fix")
        i = ct.info(self.d, "HEAD")
        self.assertEqual("origin/integrate-9", i["base"])
        self.assertEqual(["src/d.cpp"], i["changed"])


YML = """jobs:
  python-tools:
    runs-on: x
    steps:
      - uses: actions/checkout@abc  # v4
      - run: python -m pip install pytest   # deps
      - name: One
        run: python tools/a/tests/test_one.py -v
      - name: Block
        run: |
          python tools/b/tests/test_two.py -v
          python tools/b/tests/test_three.py -v
      - name: Linux only
        if: runner.os == 'Linux'
        run: python tools/c/build.py
      - name: Windows only
        if: runner.os == 'Windows'
        shell: powershell
        run: powershell -File tools/release/tests/x_test.ps1
      - name: Self-hosted
        if: runner.environment == 'self-hosted'
        run: echo hi
      - name: Optional
        if: hashFiles('tools/none/test_no.py') != ''
        run: python tools/none/test_no.py
      - name: With env
        run: python tools/puppet_pack/build.py --help
        working-directory: ${{ github.workspace }}
        env:
          PYTHONPATH: tools
  windows:
    steps:
      - run: python tools/never.py
"""


class Steps(unittest.TestCase):
    def test_reads_one_job(self):
        st = ct.workflow_steps(YML)
        self.assertEqual(["", "One", "Block", "Linux only", "Windows only", "Self-hosted", "Optional", "With env"],
                         [s["name"] for s in st])
        self.assertEqual("python tools/b/tests/test_two.py -v\npython tools/b/tests/test_three.py -v\n", st[2]["run"])
        self.assertEqual("powershell", st[4]["shell"])
        self.assertEqual({"PYTHONPATH": "tools"}, st[7]["env"])
        self.assertNotIn("never", "".join(s["run"] for s in st))

    def test_if_read_for_this_pc(self):
        st = {s["name"]: s for s in ct.workflow_steps(YML)}
        self.assertFalse(ct.step_runs_here(st["Linux only"], REPO))
        self.assertTrue(ct.step_runs_here(st["Windows only"], REPO))
        self.assertTrue(ct.step_runs_here(st["Linux only"], REPO, "Linux"))
        self.assertFalse(ct.step_runs_here(st["Self-hosted"], REPO))
        self.assertFalse(ct.step_runs_here(st["Optional"], REPO))
        self.assertTrue(ct.step_runs_here(st["One"], REPO))

    def test_selected_by_tools_area(self):
        st = {s["name"]: s for s in ct.workflow_steps(YML)}
        self.assertTrue(ct.step_selected(st["One"], ["tools/a/x.py"]))
        self.assertFalse(ct.step_selected(st["Block"], ["tools/a/x.py"]))
        self.assertTrue(ct.step_selected(st["Block"], ["hookshot/src/a.cpp"]))   # outside tools/: everything
        self.assertTrue(ct.step_selected(st["Block"], None))                      # unknown diff: everything
        self.assertTrue(ct.step_selected(st["Block"], []))

    def test_real_build_yml_covers_every_python_run_line(self):
        """Every 'python ...' line of build.yml's python-tools job is in a step the reader returns."""
        with open(os.path.join(REPO, ".github", "workflows", "build.yml"), encoding="utf-8") as f:
            text = f.read()
        runs = "\n".join(s["run"] for s in ct.workflow_steps(text))
        job = text.split("\n  python-tools:\n", 1)[1]
        job = re.split(r"\n  [A-Za-z][\w-]*:\n", job, maxsplit=1)[0]
        lines = [re.sub(r"^run: ", "", l.strip()) for l in job.splitlines() if re.match(r"^\s+(run: )?python ", l)]
        self.assertGreater(len(lines), 100)
        for l in lines:
            self.assertIn(re.sub(r"\s+#.*$", "", l), runs)
        self.assertIn("tools/dev/tests/test_code_tree.py", runs)


class RunStep(unittest.TestCase):
    """rc-kit-0141-2: a step that leaves a process behind must not hang pysteps; a timeout kills the whole tree."""

    def _step(self, code):
        return {"name": "t", "run": '"%s" -c "%s"' % (sys.executable.replace("\\", "/"), code), "shell": "bash", "env": {}}

    def setUp(self):
        if ct.bash_exe() == "bash" and not shutil.which("bash"):
            self.skipTest("no bash")

    def test_leftover_child_holding_output_does_not_hang(self):
        # the step's python starts a sleeper that inherits its stdout, prints, and exits at once
        code = ("import subprocess,sys; subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(40)']); "
                "print('done here')")
        t0 = time.time()
        r = ct.run_step(self._step(code), HERE, sys.executable, 60)
        self.assertLess(time.time() - t0, 20)
        self.assertEqual(r["exit"], 0)

    def test_timeout_kills_the_tree_and_keeps_the_output(self):
        code = ("import subprocess,sys; print('started', flush=True); "
                "subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(40)']).wait()")
        t0 = time.time()
        r = ct.run_step(self._step(code), HERE, sys.executable, 3)
        self.assertLess(time.time() - t0, 25)
        self.assertEqual(r["exit"], 124)
        self.assertIn("timeout after 3 s", r["tail"])
        self.assertIn("started", r["tail"])


class BashExe(unittest.TestCase):
    """fix-code-tree-bash-0141: on Windows a bare "bash" is WSL's System32 bash.exe (GitHub windows-latest: exit 1)."""

    def _with(self, which, files, nt=True):
        import ntpath
        import types
        from unittest import mock
        # Windows path rules whatever the host is: on Linux CI os.path would not split a backslash path.
        npath = types.SimpleNamespace(dirname=ntpath.dirname, join=ntpath.join,
                                      isfile=lambda p: p.replace("\\", "/") in files)
        with mock.patch.object(ct.os, "name", "nt" if nt else "posix"), \
                mock.patch.object(ct.shutil, "which", side_effect=lambda n: which.get(n)), \
                mock.patch.object(ct.os, "path", npath):
            return ct.bash_exe()

    def test_git_bash_beside_git_first(self):
        got = self._with({"git": "C:\\Git\\cmd\\git.exe", "bash": "C:\\Windows\\System32\\bash.exe"},
                         {"C:/Git/bin/bash.exe"})
        self.assertEqual(got.replace("\\", "/"), "C:/Git/bin/bash.exe")

    def test_wsl_bash_is_never_taken(self):
        self.assertEqual(self._with({"bash": "C:\\Windows\\System32\\bash.exe"}, set()), "bash")
        self.assertEqual(self._with({"bash": "C:\\Users\\u\\AppData\\Local\\Microsoft\\WindowsApps\\bash.exe"}, set()), "bash")

    def test_other_bash_on_path(self):
        self.assertEqual(self._with({"bash": "D:\\msys\\usr\\bin\\bash.exe"}, set()), "D:\\msys\\usr\\bin\\bash.exe")

    def test_posix_is_plain_bash(self):
        self.assertEqual(self._with({}, set(), nt=False), "bash")


class Flags(unittest.TestCase):
    CMD = ('C:\\sccache.exe "C:\\VC\\cl.exe" /nologo /TP -DCOOP_DEBUG_PANELS -DCOOP_TEST_SOURCE_DIR="\\"C:/R/wt-dev/tests\\"" '
           '-DNOMINMAX -I"C:\\R\\wt-dev\\coop\\include" -external:I"C:\\R\\dev-deps\\doctest" -external:W0 /DWIN32 '
           '/D_WINDOWS /EHsc /O2 -std:c++20 /W4 -c "C:\\R\\wt-dev\\tests\\a_test.cpp"')

    def test_gcc_args(self):
        a = ct.gcc_args(self.CMD)
        self.assertIn("-DCOOP_DEBUG_PANELS", a)
        self.assertIn("-DNOMINMAX", a)
        self.assertIn("-I/mnt/c/R/wt-dev/coop/include", a)
        self.assertEqual("/mnt/c/R/dev-deps/doctest", a[a.index("-isystem") + 1])
        self.assertFalse([x for x in a if "WIN32" in x or "_WINDOWS" in x])
        self.assertTrue([x for x in a if x.startswith("-DCOOP_TEST_SOURCE_DIR=")])

    def test_wsl_path(self):
        self.assertEqual("/mnt/d/x/y.cpp", ct.wsl_path("D:\\x\\y.cpp"))
        self.assertEqual("/already/posix", ct.wsl_path("/already/posix"))


class Receipts(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="gate-")

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def put(self, tree, **kw):
        doc = {"code_tree": tree, "tier": "fix", "result": "pass"}
        doc.update(kw)
        with open(os.path.join(self.d, tree + ".json"), "w", encoding="utf-8") as f:
            json.dump(doc, f)

    def test_tiers(self):
        self.put("a" * 64, tier="release")
        self.put("b" * 64, tier="fix")
        self.assertTrue(ct.find_receipt(self.d, "a" * 64, "fix"))
        self.assertTrue(ct.find_receipt(self.d, "a" * 64, "release"))
        self.assertTrue(ct.find_receipt(self.d, "b" * 64, "fix"))
        self.assertIsNone(ct.find_receipt(self.d, "b" * 64, "release"))

    def test_failed_missing_or_mismatched_is_none(self):
        self.put("c" * 64, result="fail")
        self.put("d" * 64, code_tree="e" * 64)
        self.assertIsNone(ct.find_receipt(self.d, "c" * 64, "fix"))
        self.assertIsNone(ct.find_receipt(self.d, "d" * 64, "fix"))
        self.assertIsNone(ct.find_receipt(self.d, "f" * 64, "fix"))

    def test_cli_exit_codes(self):
        self.put("a" * 64)
        self.assertEqual(0, ct.main(["receipt", "--tree", "a" * 64, "--dir", self.d]))
        self.assertEqual(1, ct.main(["receipt", "--tree", "a" * 64, "--tier", "release", "--dir", self.d]))


if __name__ == "__main__":
    unittest.main()
