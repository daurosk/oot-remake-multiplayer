#!/usr/bin/env python3
"""Result cache by read files (tools/dev/pytools.py ResultCache + tools/dev/pytrace; row bs-2, design-build-seconds-0144
3.2). Each test makes a small fake repository, runs real python steps through pytools.run_step and checks when a PASS
is reused and when the step must run again. Standard library only."""
import contextlib
import importlib.util
import io
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import pytools  # noqa: E402


def write(path, text):
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


class CacheCase(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pytools-cache-test-")
        self.addCleanup(shutil.rmtree, self.root, True)
        patches = [mock.patch.object(pytools, "ROOT", self.root), mock.patch.object(pytools, "CACHE", None)]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)
        env = {k: v for k, v in os.environ.items() if k not in ("COOP_PYTRACE_DIR",)}
        store = tempfile.mkdtemp(prefix="pytools-cache-store-")   # outside the checkout, as the real one is
        self.addCleanup(shutil.rmtree, store, True)
        self.cache = pytools.ResultCache(store, env)
        pytools.CACHE = self.cache
        self.file("data.txt", "ok")
        self.file("helper.py", "VALUE = 1\n")
        self.file("main.py", "import helper\n"
                             "with open('data.txt') as f:\n"
                             "    raise SystemExit(0 if f.read() == 'ok' else 1)\n")

    def file(self, rel, text):
        write(os.path.join(self.root, rel), text)

    def run_step(self, *run):
        return pytools.run_step({"run": ["python"] + list(run), "area": "dev"}, 120)[1]

    def why(self):
        return " | ".join(sorted(self.cache.stats["why"]))

    def test_second_run_is_cached(self):
        self.assertEqual(self.run_step("main.py"), "PASS")
        self.assertEqual(self.cache.stats["stored"], 1, self.why())
        self.assertEqual(self.run_step("main.py"), "CACHED")
        self.assertEqual(self.cache.stats["cached"], 1)

    def test_changed_read_file_runs_again(self):
        self.assertEqual(self.run_step("main.py"), "PASS")
        self.file("data.txt", "ok ")   # same step, new input: must run (and now fails)
        self.assertEqual(self.run_step("main.py"), "FAIL(1)")
        self.file("data.txt", "ok")
        self.assertEqual(self.run_step("main.py"), "CACHED")   # the first input set is still kept

    def test_changed_imported_module_runs_again(self):
        self.assertEqual(self.run_step("main.py"), "PASS")
        self.assertEqual(self.run_step("main.py"), "CACHED")   # helper now comes from its .pyc: still an input
        self.file("helper.py", "VALUE = 22  # other size\n")
        self.assertEqual(self.run_step("main.py"), "PASS")

    def test_child_python_is_traced(self):
        self.file("child.py", "with open('data2.txt') as f:\n    raise SystemExit(0 if f.read() else 1)\n")
        self.file("data2.txt", "x")
        self.file("parent.py", "import subprocess, sys\n"
                               "raise SystemExit(subprocess.call([sys.executable, 'child.py']))\n")
        self.assertEqual(self.run_step("parent.py"), "PASS")
        self.assertEqual(self.run_step("parent.py"), "CACHED", self.why())
        self.file("data2.txt", "y")
        self.assertEqual(self.run_step("parent.py"), "PASS")

    def test_untraced_child_is_never_stored(self):
        self.file("blind.py", "import subprocess, sys\n"
                              "raise SystemExit(subprocess.call([sys.executable, '-I', '-c', 'pass']))\n")
        self.assertEqual(self.run_step("blind.py"), "PASS")
        self.assertEqual(self.run_step("blind.py"), "PASS")
        self.assertEqual(self.cache.stats["stored"], 0)
        self.assertIn("untraced", self.why())

    def test_other_program_child_is_never_stored(self):
        self.file("other.py", "import subprocess\n"
                              "raise SystemExit(subprocess.call(['git', '--version'], stdout=subprocess.DEVNULL))\n")
        if not shutil.which("git"):
            self.skipTest("no git")
        self.assertEqual(self.run_step("other.py"), "PASS")
        self.assertEqual(self.run_step("other.py"), "PASS")
        self.assertIn("untraced child git", self.why())

    def test_fail_is_never_stored(self):
        self.file("data.txt", "no")
        self.assertEqual(self.run_step("main.py"), "FAIL(1)")
        self.assertEqual(self.run_step("main.py"), "FAIL(1)")
        self.assertEqual(self.cache.stats["stored"], 0)

    def test_new_file_in_a_listed_folder_runs_again(self):
        self.file("d/a.txt", "1")
        self.file("lister.py", "import os\nprint(sorted(os.listdir('d')))\n")
        self.assertEqual(self.run_step("lister.py"), "PASS")
        self.assertEqual(self.run_step("lister.py"), "CACHED", self.why())
        self.file("d/b.txt", "2")
        self.assertEqual(self.run_step("lister.py"), "PASS")

    def test_deleted_input_runs_again(self):
        self.file("opt.txt", "1")
        self.file("opt.py", "import os\nprint(open('opt.txt').read() if os.path.exists('opt.txt') else '-')\n")
        self.assertEqual(self.run_step("opt.py"), "PASS")
        os.remove(os.path.join(self.root, "opt.txt"))
        self.assertEqual(self.run_step("opt.py"), "PASS")

    def test_other_command_or_env_is_another_key(self):
        self.assertEqual(self.run_step("main.py"), "PASS")
        self.assertEqual(self.run_step("main.py", "x"), "PASS")   # another command line
        step = {"run": ["python", "main.py"], "area": "dev", "env": {"OOT_SOMETHING": "1"}}
        self.assertEqual(pytools.run_step(step, 120)[1], "PASS")
        with mock.patch.dict(self.cache.env, {"COOP_TEST_ROMFS": "elsewhere"}):
            self.assertEqual(self.run_step("main.py"), "PASS")
        with mock.patch.dict(self.cache.env, {"COOP_XDIST_MAX": "3"}):   # job sizes are not part of the key
            self.assertEqual(self.run_step("main.py"), "CACHED")

    def test_never_cached_steps(self):
        c = self.cache
        self.assertIsNotNone(c.why_not({"run": ["powershell", "-File", "x.ps1"]}))
        self.assertIsNotNone(c.why_not({"run": ["python", "x.py"], "network": True}))
        self.assertIsNotNone(c.why_not({"run": ["python", "x.py"], "cache": False}))
        self.assertIsNone(c.why_not({"run": ["python", "x.py"]}))

    def test_a_shared_cache_serves_another_checkout(self):
        self.assertEqual(self.run_step("main.py"), "PASS")
        other = tempfile.mkdtemp(prefix="pytools-cache-test-b-")
        self.addCleanup(shutil.rmtree, other, True)
        for name in ("data.txt", "helper.py", "main.py"):
            shutil.copy(os.path.join(self.root, name), os.path.join(other, name))
        with mock.patch.object(pytools, "ROOT", other):
            pytools.CACHE = pytools.ResultCache(self.cache.folder, self.cache.env)
            self.assertEqual(self.run_step("main.py"), "CACHED")


class Switches(unittest.TestCase):
    def test_off_reasons(self):
        off = pytools.cache_off_reason
        self.assertIsNone(off(False, {}))
        self.assertIsNone(off(False, {"COOP_PYTOOLS_NO_CACHE": "0"}))
        self.assertEqual(off(True, {}), "--no-cache")
        self.assertEqual(off(False, {"COOP_PYTOOLS_NO_CACHE": "1"}), "COOP_PYTOOLS_NO_CACHE")
        self.assertIsNotNone(off(False, {"CI": "true"}))
        self.assertIsNotNone(off(False, {"GITHUB_ACTIONS": "true"}))

    def test_cache_dir_default_is_beside_the_checkout(self):
        self.assertEqual(pytools.default_cache_dir({"COOP_PYTOOLS_CACHE": "X"}), "X")
        self.assertEqual(pytools.default_cache_dir({}), os.path.join(os.path.dirname(pytools.ROOT), "pytools-cache"))

    def test_no_cache_runs_every_step(self):
        seen = []

        def fake(step, timeout):
            seen.append(pytools.CACHE)
            return step, "PASS", 0.0, ""
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(pytools, "run_step", fake), \
                contextlib.redirect_stdout(out):
            pytools.main(["--jobs", "1", "--no-cache", "--only", "pytools_selftest", "--times", os.path.join(tmp, "t")])
        self.assertEqual(seen, [None])
        self.assertIn("pytools: cache off (--no-cache)", out.getvalue())
        self.assertIsNone(pytools.CACHE)


class Tracer(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location("pytrace_under_test",
                                                      os.path.join(pytools.TRACER, "sitecustomize.py"))
        self.t = importlib.util.module_from_spec(spec)
        with mock.patch.dict(os.environ):
            os.environ.pop("COOP_PYTRACE_DIR", None)   # load the helpers only, no hook in this process
            spec.loader.exec_module(self.t)

    def test_python_names(self):
        for n in ("python", "python3", "python3.13", "pythonw.exe", r"C:\x\python.exe", "/usr/bin/python3.12"):
            self.assertTrue(self.t._python_name(n), n)
        for n in ("git", "powershell.exe", "pytest", "py.exe", "python-config", "cmd.exe"):
            self.assertFalse(self.t._python_name(n), n)

    def test_blind_flags(self):
        b = self.t._blind_flags
        self.assertTrue(b(["-I", "-c", "x"]))
        self.assertTrue(b(["-uE", "x.py"]))
        self.assertTrue(b(["-X", "utf8", "-S", "x.py"]))
        self.assertFalse(b(["-u", "-c", "import sys; sys.exit(-I)"]))
        self.assertFalse(b(["x.py", "-I"]))
        self.assertFalse(b(["-m", "pytest", "-E"]))
        self.assertFalse(b(["-W", "ignore", "x.py"]))

    def test_command_line_split(self):
        self.assertEqual(self.t._split_command('"C:\\a b\\python.exe" -I -c "x y"'),
                         ["C:\\a b\\python.exe", "-I", "-c", "x y"])

    def test_untraced_python_is_quiet(self):
        # without COOP_PYTRACE_DIR the tracer does nothing: a step that is not cached runs exactly as before
        env = dict(os.environ, PYTHONPATH=pytools.TRACER)
        env.pop("COOP_PYTRACE_DIR", None)
        r = subprocess.run([sys.executable, "-c", "import sys; print(len(sys.audit.__doc__ or '') >= 0)"], env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60)
        self.assertEqual((r.returncode, r.stdout.strip()), (0, "True"))


if __name__ == "__main__":
    unittest.main()
