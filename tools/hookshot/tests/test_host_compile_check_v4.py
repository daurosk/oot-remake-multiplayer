"""Tests for tools/hookshot/host_compile_check_v4.py (fix-v420-game-build-nvn-native-0144): the syntax-only compile of a
patched Longshot tree's host C (and the renderer's own gpu/vk C++) that the Squadala builder workflow runs before a
player's first start would.

A tiny fake tree (host/good.c, host/bad.c, ...) and a fake compiler (this Python, failing a file that holds "#error"):
exit 1 naming the bad file, exit 0 without it; the platform lists of Longshot's host_sources(); the gpu/vk files taken
from the patches. Where a real C compiler is found, the same with it.

    python tools/hookshot/tests/test_host_compile_check_v4.py
"""
import io
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import host_compile_check_v4 as hc  # noqa: E402

FAKE_CC = r'''
import sys
src = sys.argv[-1]
with open(src, encoding="utf-8") as f:
    if "#error" in f.read():
        print(src + ":1:2: error: this file does not compile")
        sys.exit(1)
'''


class HostCompileCheckV4(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.tree = os.path.join(self.d, "tree")
        for sub in ("host/posix", "builder/rt", "gpu/vk/settings", "gpu/vk/tests", "patches"):
            os.makedirs(os.path.join(self.tree, sub))
        self.put("host/good.c", "int good(void) { return 1; }\n")
        self.put("host/bad.c", "#error broken\nint bad(void) { return 0; }\n")
        cc = os.path.join(self.d, "fakecc.py")
        with open(cc, "w", encoding="utf-8") as f:
            f.write(FAKE_CC)
        self.cc = '"%s" "%s"' % (sys.executable.replace("\\", "/"), cc.replace("\\", "/"))

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def put(self, rel, text):
        p = os.path.join(self.tree, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)

    def run_main(self, *args):
        out = io.StringIO()
        with redirect_stdout(out):
            rc = hc.main([self.tree, *args])
        return rc, out.getvalue()

    def test_bad_file_fails_and_is_named(self):
        rc, out = self.run_main("--target", "windows", "--cc", self.cc, "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL host/bad.c", out)
        self.assertIn("error: this file does not compile", out)
        self.assertNotIn("FAIL host/good.c", out)
        self.assertIn("2 files (2 host, 0 gpu/vk: skipped, no --headers), 1 failed", out)

    def test_all_good_passes(self):
        os.remove(os.path.join(self.tree, "host", "bad.c"))
        rc, out = self.run_main("--target", "linux", "--cc", self.cc, "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 0, out)
        self.assertIn("0 failed", out)

    def test_platform_lists_follow_host_sources(self):
        for f in ("pgo_rt.c", "dav1d_av1.c", "display.c", "mf_av1.c", "rx_nowgpu.c"):
            self.put("host/" + f, "\n")
        for f in ("win32_posix.c", "display_sdl.c", "linux_stubs.c", "prof.c", "darwin_mem.c"):
            self.put("host/posix/" + f, "\n")
        self.put("game/g.c", "\n")
        self.put("game/h.cpp", "\n")
        win = hc.host_sources(self.tree, "windows")
        lin = hc.host_sources(self.tree, "linux")
        self.assertEqual(win, ["host/bad.c", "host/display.c", "host/good.c", "host/mf_av1.c", "host/rx_nowgpu.c",
                               "game/g.c", "game/h.cpp"])
        self.assertEqual(lin, ["host/bad.c", "host/good.c", "game/g.c", "game/h.cpp", "host/posix/win32_posix.c",
                               "host/posix/display_sdl.c", "host/posix/linux_stubs.c", "host/posix/prof.c"])

    def test_vk_files_from_patches(self):
        for rel in ("gpu/vk/vk_draw.cpp", "gpu/vk/settings/caps.cpp", "gpu/vk/tests/t.cpp", "gpu/vk/vk_ngx_msvc_rt.cpp"):
            self.put(rel, "\n")
        body = "".join("diff --git a/gpu/vk/%s b/gpu/vk/%s\n--- a/gpu/vk/%s\n+++ b/gpu/vk/%s\n" % (r, r, r, r)
                       for r in ("vk_draw.cpp", "settings/caps.cpp", "tests/t.cpp", "vk_ngx_msvc_rt.cpp", "vk_gone.cpp",
                                 "vk_internal.h"))
        self.put("patches/0001-x.patch", body)
        self.assertEqual(hc.touched_vk(self.tree, os.path.join(self.tree, "patches")),
                         ["gpu/vk/settings/caps.cpp", "gpu/vk/vk_draw.cpp"])

    def test_vk_own_files_all(self):
        for rel in ("gpu/vk/vk_draw.cpp", "gpu/vk/vk_shader.cpp", "gpu/vk/settings/caps.cpp", "gpu/vk/texdecode/astc.cpp",
                    "gpu/vk/tests/t.cpp", "gpu/vk/vk_ngx_msvc_rt.cpp", "gpu/vk/eden/e.cpp", "gpu/vk/vk_internal.h"):
            self.put(rel, "\n")
        self.assertEqual(hc.vk_own(self.tree), ["gpu/vk/vk_draw.cpp", "gpu/vk/vk_shader.cpp", "gpu/vk/settings/caps.cpp",
                                                "gpu/vk/texdecode/astc.cpp"])

    def test_untouched_vk_file_compiled(self):
        # (a patch changes only a shared header: a file no patch names still breaks, and is still compiled)
        self.put("gpu/vk/vk_other.cpp", "#error broken by a patched header\n")
        self.put("gpu/vk/vk_shader.cpp", "\n")
        self.put("patches/0001-x.patch", "+++ b/gpu/vk/vk_internal.h\n")
        hd = os.path.join(self.d, "headers")
        for n in ("vulkanheaders/v1", "spirv-headers/v2", "vulkanmemoryallocator/v3"):
            os.makedirs(os.path.join(hd, n))
        os.remove(os.path.join(self.tree, "host", "bad.c"))
        a = type("A", (), {"tree": self.tree, "target": "windows", "sysroot": None, "include": [], "cc": self.cc,
                           "cxx": None, "headers": hd, "patches": os.path.join(self.tree, "patches")})
        cmds = dict(hc.jobs(a))
        self.assertIn("-DLONGSHOT_SHADER_STAMP=0x0ull", cmds["gpu/vk/vk_shader.cpp"])
        self.assertNotIn("-DLONGSHOT_SHADER_STAMP=0x0ull", cmds["gpu/vk/vk_other.cpp"])
        rc, out = self.run_main("--target", "windows", "--cc", self.cc, "--headers", hd,
                                "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL gpu/vk/vk_other.cpp", out)
        self.assertIn("3 files (1 host, 2 gpu/vk), 1 failed", out)

    def test_vk_compiled_with_headers(self):
        self.put("gpu/vk/vk_draw.cpp", "#error broken\n")
        self.put("patches/0001-x.patch", "+++ b/gpu/vk/vk_draw.cpp\n")
        hd = os.path.join(self.d, "headers")
        for n in ("vulkanheaders/v1", "spirv-headers/v2", "vulkanmemoryallocator/v3"):
            os.makedirs(os.path.join(hd, n))
        os.remove(os.path.join(self.tree, "host", "bad.c"))
        rc, out = self.run_main("--target", "windows", "--cc", self.cc, "--headers", hd,
                                "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL gpu/vk/vk_draw.cpp", out)
        self.assertIn("2 files (1 host, 1 gpu/vk), 1 failed", out)

    def test_missing_folder_is_a_bad_call(self):
        rc, _ = self.run_main("--target", "windows", "--cc", self.cc, "--include", os.path.join(self.d, "nope"))
        self.assertEqual(rc, 2)

    def headers(self):
        hd = os.path.join(self.d, "headers")
        for n in ("vulkanheaders/v1", "spirv-headers/v2", "vulkanmemoryallocator/v3"):
            os.makedirs(os.path.join(hd, n), exist_ok=True)
        return hd

    def llvm(self, names):
        """A fake llvm/bin holding the named programs (each this Python's fake compiler as a script)."""
        b = os.path.join(self.d, "llvm", "bin")
        os.makedirs(b, exist_ok=True)
        for n in names:
            with open(os.path.join(b, n), "w", encoding="utf-8") as f:
                f.write(FAKE_CC)
        return b

    def test_linux_llvm_without_clangxx_uses_clang_driver_mode(self):
        """tools.lock's llvm has bin/clang and no bin/clang++ (Squadala builder run 50482274647: 95 gpu/vk files
        "[Errno 2] No such file ... clang++"): C++ is clang --driver-mode=g++, as Longshot's Toolchain::find()."""
        b = self.llvm(["clang", "ld.lld"])
        clang = os.path.join(b, "clang")
        a = hc.argparse.Namespace(cc=clang, cxx=None, target="linux")
        self.assertEqual(hc.cxx_driver(a), [clang, "--driver-mode=g++"])
        self.put("gpu/vk/vk_a.cpp", "int a;\n")
        hd = self.headers()
        ns = hc.argparse.Namespace(tree=self.tree, target="linux", cc=clang, cxx=None, sysroot=None, include=[],
                                   headers=hd, patches=os.path.join(self.tree, "patches"))
        cmds = dict(hc.jobs(ns))
        self.assertEqual(cmds["gpu/vk/vk_a.cpp"][:2], [clang, "--driver-mode=g++"])
        self.assertEqual(cmds["host/good.c"][0], clang)
        self.assertNotIn("--driver-mode=g++", cmds["host/good.c"])

    def test_clangxx_beside_is_taken(self):
        b = self.llvm(["clang", "clang++"])
        for target in ("linux", "windows"):
            a = hc.argparse.Namespace(cc=os.path.join(b, "clang"), cxx=None, target=target)
            self.assertEqual(hc.cxx_driver(a), [os.path.join(b, "clang++")])

    def test_missing_compiler_is_one_line_and_exit_1(self):
        nope = os.path.join(self.d, "nowhere", "bin", "clang")
        err = io.StringIO()
        with redirect_stderr(err):
            rc, out = self.run_main("--target", "linux", "--cc", nope, "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 1)
        self.assertNotIn("FAIL", out)
        self.assertEqual(len(err.getvalue().strip().splitlines()), 1, err.getvalue())
        self.assertIn("no compiler", err.getvalue())

    def test_missing_explicit_cxx_is_one_line_and_exit_1(self):
        b = self.llvm(["clang"])
        err = io.StringIO()
        with redirect_stderr(err):
            rc, out = self.run_main("--target", "linux", "--cc", os.path.join(b, "clang"),
                                    "--cxx", os.path.join(b, "clang++"), "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 1)
        self.assertNotIn("FAIL", out)
        self.assertIn("C++ driver", err.getvalue())

    def test_windows_mingw_without_clangxx_is_missing(self):
        b = self.llvm(["clang"])
        err = io.StringIO()
        with redirect_stderr(err):
            rc, _ = self.run_main("--target", "windows", "--cc", os.path.join(b, "clang"),
                                  "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 1)
        self.assertIn("clang++", err.getvalue())

    def test_real_compiler(self):
        cc = shutil.which("clang") or shutil.which("gcc")
        if not cc:
            self.skipTest("no C compiler on PATH")
        rc, out = self.run_main("--target", "linux" if os.name != "nt" else "windows", "--cc", cc,
                                "--patches", os.path.join(self.tree, "patches"))
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL host/bad.c", out)
        self.assertNotIn("FAIL host/good.c", out)


if __name__ == "__main__":
    unittest.main()
