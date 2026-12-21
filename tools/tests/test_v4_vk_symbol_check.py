"""hookshot/patches-v4/0092: the Linux renderer module's symbol check (build-compile link::vk_unresolved) reads the module's
own dynamic table and .gnu.version, not an nm's text (fix-linux-vk-symbol-check-0151, row 1960: on openSUSE Tumbleweed an nm
that printed no @GLIBC versions made libc's and libm's 289 imports look unresolved and stopped the build). The guard stays:
a strong, unversioned import that nothing in the module defines is still named. The Rust tests are in the patch
(tests/link_guards.rs) and run in CI's Longshot crate tests (tools/ci/longshot_crate_tests.py)."""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", "0092-coop-v4-vk-symbol-check.patch")
CRATE = "builder/crates/build-compile/"


def file_hunks(text, path):
    """The +/- and context lines of one file's diff in the patch."""
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1).splitlines() if m else None


def added(lines):
    return "\n".join(l[1:] for l in lines if l.startswith("+") and not l.startswith("+++"))


def removed(lines):
    return "\n".join(l[1:] for l in lines if l.startswith("-") and not l.startswith("---"))


class VkSymbolCheck(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.link = file_hunks(cls.text, CRATE + "src/link.rs") or []
        cls.tests = file_hunks(cls.text, CRATE + "tests/link_guards.rs") or []

    def test_only_build_compile(self):
        files = re.findall(r"^diff --git a/(\S+)", self.text, re.M)
        self.assertTrue(files and all(f.startswith(CRATE) for f in files), files)
        self.assertIn(CRATE + "src/link.rs", files)
        self.assertIn("patches-v4 0001-0091", self.text.split("diff --git", 1)[0])

    def test_no_nm_text(self):
        self.assertIn('list.args(["-D", "--undefined-only"])', removed(self.link))
        self.assertIn('"@GLIBC", "@CXXABI", "@GLIBCXX", "@GCC"', removed(self.link))
        body = added(self.link)
        self.assertNotRegex(body, r"\bcommand\(|--undefined-only|@GLIBC", "no nm is run and no suffix is read")
        self.assertNotRegex(added(file_hunks(self.text, CRATE + "src/toolchain.rs") or []), r'which\("(llvm-)?nm"\)')

    def test_reads_the_version_table_and_keeps_the_guard(self):
        body = added(self.link)
        self.assertIn("pub fn vk_unresolved(module: &Path, tracy: bool)", body)
        self.assertIn("dynamic_symbols(&data)", body)
        self.assertIn(".filter(|s| !s.defined && !s.weak && !s.versioned)", body)
        after = "\n".join(l[1:] for l in self.link if not l.startswith(("-", "@@")))
        self.assertIn('!(tracy && n.starts_with("___tracy_"))', after, "Tracy's C API still passes only in a Tracy build")

    def test_the_caller_and_the_tests(self):
        lib = added(file_hunks(self.text, CRATE + "src/lib.rs") or [])
        self.assertIn("link::vk_unresolved(&vdll, s.tracy)?", lib)
        t = added(self.tests)
        self.assertIn('"hos_frame_ready"', t)
        self.assertIn('"_ZN12_GLOBAL__N_15g_cfgE"', t)
        self.assertIn("fn a_linked_renderer_module_s_libc_and_libm_imports_resolve", t)
        self.assertNotIn("#!/bin/sh", t, "no fake nm any more")


if __name__ == "__main__":
    unittest.main()
