"""No compile definition may hold an absolute path (tooling-sccache-srcdir-0141).

tools/dev/dev-build.ps1 shares one sccache between worktrees and makes paths relative to the worktree and build dir
(SCCACHE_BASEDIRS). A file compiled with -DX="<worktree>/tests" then hashes the same in every worktree, and the
second worktree is served an object with the FIRST worktree's path compiled in (80 false test fails, 12-10). Paths a
program needs go into a file beside it instead (tests/coop_test_paths.cpp)."""
import os
import re
import unittest

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
SKIP = {".git", "build", "node_modules"}
CALL = re.compile(r"\b(target_compile_definitions|add_compile_definitions|add_definitions)\s*\(([^)]*)\)", re.I | re.S)
PATHY = re.compile(r"\$\{(CMAKE_|PROJECT_)[A-Z_]*(DIR|PATH)\}|\$\{[A-Za-z_]*_(DIR|ROOT|PATH)\}|\$<TARGET_(FILE|LINKER_FILE|PDB_FILE|BUNDLE)")


def baked(text):
    return [m.group(0) for m in CALL.finditer(re.sub(r"#[^\n]*", "", text)) if PATHY.search(m.group(2))]


def cmake_files():
    for top, dirs, files in os.walk(ROOT):
        dirs[:] = [d for d in dirs if d not in SKIP and not d.startswith("build")]
        for f in files:
            if f == "CMakeLists.txt" or f.endswith(".cmake"):
                yield os.path.join(top, f)


class NoBakedPaths(unittest.TestCase):
    def test_finder(self):
        self.assertTrue(baked('target_compile_definitions(t PRIVATE X="${CMAKE_CURRENT_SOURCE_DIR}")'))
        self.assertTrue(baked('target_compile_definitions(t PRIVATE\n  M="$<TARGET_FILE:m>")'))
        self.assertTrue(baked('add_compile_definitions(R="${LICHII_COOP_DIR}/x")'))
        self.assertFalse(baked("target_compile_definitions(t PRIVATE COOP_DEBUG_PANELS)"))
        self.assertFalse(baked('# target_compile_definitions(t PRIVATE X="${CMAKE_SOURCE_DIR}")'))

    def test_repo_has_none(self):
        bad = []
        for path in cmake_files():
            with open(path, encoding="utf-8", errors="replace") as fh:
                bad += ["%s: %s" % (os.path.relpath(path, ROOT), " ".join(b.split())) for b in baked(fh.read())]
        self.assertEqual(bad, [], "absolute path in a compile definition (see this file's docstring)")


if __name__ == "__main__":
    unittest.main()
