"""tools/ci/compile_slices.py and build.yml's windows-objects job (ci-windows-header-heavy-build-time-0152)."""
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "ci"))
import compile_slices as cs  # noqa: E402


class Recompiled(unittest.TestCase):
    SOURCES = {
        "coop/protocol/include/coop/protocol/messages/objects.hpp": "#pragma once\n",
        "coop/protocol/include/coop/protocol/messages.hpp": '#include "coop/protocol/messages/objects.hpp"\n',
        "lichii/hook/coop_a.h": "#include <coop/protocol/messages.hpp>\n",
        "lichii/hook/coop_a.cpp": '  #  include "coop_a.h"\n',
        "tests/lichii/a_test.cpp": '#include "coop_a.h"\n',
        "server/main.cpp": "#include <cstdio>\n",
    }

    def test_through_other_headers(self):
        got = cs.recompiled(["coop/protocol/include/coop/protocol/messages/objects.hpp"], self.SOURCES)
        self.assertEqual(got, {"lichii/hook/coop_a.cpp", "tests/lichii/a_test.cpp"})

    def test_a_cpp_is_itself_and_other_files_are_nothing(self):
        self.assertEqual(cs.recompiled(["server/main.cpp", "docs/x.h", "tools/x.py"], self.SOURCES), {"server/main.cpp"})
        self.assertEqual(cs.recompiled(["server/gone.cpp"], self.SOURCES), set())

    def test_flags(self):
        self.assertEqual(cs.cmake_files(["CMakeLists.txt", "cmake/trim_paths.cmake", "tests/CMakeLists.txt", "docs/a.md",
                                         "server/main.cpp", "tools/hookshot/CMakeLists.txt"]),
                         ["CMakeLists.txt", "cmake/trim_paths.cmake", "tests/CMakeLists.txt"])
        head = "--- a/tests/CMakeLists.txt\n+++ b/tests/CMakeLists.txt\n@@ -1 +1 @@\n"
        for l in ("+  target_compile_options(coop_tests PRIVATE /bigobj)", "-  set(CMAKE_CXX_STANDARD 20)",
                  "+  GIT_TAG 407c905e", "+target_include_directories(coop_tests PRIVATE x)", "+option(COOP_X \"x\" ON)"):
            self.assertTrue(cs.flags_changed(head + l), l)
        for l in ("+  lichii/new_test.cpp", "+# CMAKE_CXX_FLAGS stay", "+"):
            self.assertFalse(cs.flags_changed(head + l), l)


class Split(unittest.TestCase):
    def test_every_object_once_and_balanced(self):
        objects = {"tests/o%d.obj" % i: cs.weight("tests/x", 1000 * (i % 90)) for i in range(800)}
        parts = cs.split(objects)
        self.assertEqual(len(parts), cs.SLICES)
        self.assertEqual(sorted(o for p in parts for o in p), sorted(objects))
        sums = [sum(objects[o] for o in p) for p in parts]
        self.assertLess(max(sums) - min(sums), 0.05 * max(sums))
        self.assertEqual(parts, cs.split(dict(reversed(list(objects.items())))))   # (the same on every runner)

    def test_command_length(self):
        names = ["x" * 100 + str(i) for i in range(1000)]
        parts = cs.batches(names)
        self.assertEqual([n for p in parts for n in p], names)
        self.assertLess(max(sum(len(n) + 3 for n in p) for p in parts), 32767 - 2000)


class Workflow(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(os.path.join(ROOT, ".github", "workflows", "build.yml"), encoding="utf-8") as fh:
            body = fh.read().split("\njobs:\n", 1)[1]
        cls.jobs = dict(re.findall(r"^  ([A-Za-z0-9_-]+):\n(.*?)(?=^  [A-Za-z0-9_-]+:\n|\Z)", body, re.M | re.S))

    def setup_steps(self, job):
        """Checkout to Configure without comments: what decides compiler, folder, flags and so the cache keys."""
        text = "\n".join(l for l in self.jobs[job].split("\n") if not re.match(r"^\s+#", l))
        steps = text[text.index("      - uses: actions/checkout@"):]
        return steps[:steps.index("      - name: ", steps.index("      - name: Configure") + 10)]

    def test_same_setup_as_the_windows_job(self):
        self.assertEqual(self.setup_steps("windows-objects"), self.setup_steps("windows"))
        self.assertIn("cmake -S . -B build -G Ninja", self.setup_steps("windows"))
        for job in ("windows-objects", "windows"):
            self.assertIn("windows-latest", re.search(r"^    runs-on: (.*)$", self.jobs[job], re.M).group(1))

    def test_every_slice_runs(self):
        part = re.search(r"^        part: \[(.*)\]$", self.jobs["windows-objects"], re.M).group(1)
        self.assertEqual([int(p) for p in part.split(",")], list(range(1, cs.SLICES + 1)))

    def test_windows_builds_everything_whatever_the_slices_did(self):
        win = self.jobs["windows"]
        self.assertIn("    needs: [scope, windows-objects]\n", win)
        self.assertRegex(win, r"(?m)^    if: \$\{\{ !cancelled\(\) && needs\.scope\.result == 'success' && ")
        self.assertIn("        run: cmake --build build --parallel\n", win)
        self.assertIn("ctest --test-dir build", win)
        self.assertIn("    continue-on-error: true\n", self.jobs["windows-objects"])


if __name__ == "__main__":
    unittest.main()
