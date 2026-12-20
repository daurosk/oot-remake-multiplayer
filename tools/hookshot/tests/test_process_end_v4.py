"""Tests for hookshot/patches-v4 0083 (fix-exit-thirdparty-dll-crash-0144): on Windows every way out of the game ends with no
DLL's detach (rows 1530, 1562, 1563: NVIDIA's NvTelemetryBridge64.dll faulting in its detach under ExitProcess).

The patch's text: the host's header is hookshot/src/hos_coop_end.h byte for byte, and each host file with an ExitProcess
call takes it right after windows.h. The module: no ExitProcess, exit or _Exit of its own outside coop_ui_restart_os.cpp
(Linux's). On Windows with a C compiler (CC, else clang or gcc on the PATH, else our llvm-mingw): a program that loads a DLL
whose detach faults ends with 0xC0000005 through ExitProcess, and with its own code through the header, its open file
written; a stream locked by another thread holds the end for about a second, not for ever.

    python tools/hookshot/tests/test_process_end_v4.py
"""
import glob
import os
import re
import shutil
import subprocess
import tempfile
import time
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0083-coop-v4-process-end.patch")
SRC = os.path.join(REPO, "hookshot", "src")
HEADER = os.path.join(SRC, "hos_coop_end.h")
HOST_FILES = ["host/control.c", "host/display.c", "host/hos_close.c", "host/hos_svc.c", "host/hos_thread.c"]

DLL = """#include <windows.h>
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID r) {
    (void)h; (void)r;
    if (why == DLL_PROCESS_DETACH) *(volatile int *)16 = 1;
    return TRUE;
}
"""
EXE = """#include <stdio.h>
#include <string.h>
#include <windows.h>
static void plain_end(UINT code) { ExitProcess(code); }
#define HOS_COOP_END_FOR_EXITPROCESS
#include "hos_coop_end.h"
static FILE *held;
static DWORD WINAPI hold(LPVOID up) { _lock_file(held); SetEvent((HANDLE)up); Sleep(INFINITE); return 0; }
int main(int argc, char **argv) {
    if (argc < 4) return 99;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (!LoadLibraryA(argv[2])) return 98;
    FILE *f = fopen(argv[3], "w");
    if (!f) return 97;
    fputs("written", f);   /* (left in the stream's buffer) */
    if (!strcmp(argv[1], "plain")) plain_end(7);
    if (!strcmp(argv[1], "locked")) {
        HANDLE up = CreateEventA(NULL, TRUE, FALSE, NULL);
        held = f;
        CreateThread(NULL, 0, hold, up, 0, NULL);
        WaitForSingleObject(up, INFINITE);
    }
    ExitProcess(7);
}
"""


def read(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read().replace("\r\n", "\n")


def compiler():
    for name in (os.environ.get("CC"), "clang", "gcc"):
        found = name and shutil.which(name)
        if found:
            return found
    ours = glob.glob(os.path.join(os.path.dirname(REPO), "hookshot-tools", "llvm-mingw-*", "bin", "clang.exe"))
    return ours[0] if ours else None


class PatchText(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        text = read(PATCH)
        cls.parts = {}
        for part in re.split(r"^diff --git ", text, flags=re.M)[1:]:
            cls.parts[re.match(r"a/(\S+) b/", part).group(1)] = part

    def test_hunks_are_whole(self):
        for name, part in self.parts.items():
            for hunk in re.split(r"^@@ ", part, flags=re.M)[1:]:
                first, *body = hunk.split("\n")
                old, new = (int(n or 1) for n in re.match(r"-\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@", first).groups())
                self.assertEqual(body.pop(), "", name)   # (the last line ends with a newline)
                self.assertEqual((sum(line[:1] in " -" and line != "" for line in body),
                                  sum(line[:1] in " +" and line != "" for line in body)), (old, new), name)

    def test_files(self):
        self.assertEqual(sorted(self.parts), sorted(HOST_FILES + ["host/hos_coop_end.h"]))

    def test_header_is_the_module_s(self):
        part = self.parts["host/hos_coop_end.h"]
        body = part[part.index("\n@@"):].split("\n")[2:]
        self.assertEqual("\n".join(line[1:] for line in body if line.startswith("+")) + "\n", read(HEADER))

    def test_taken_after_windows_h(self):
        for name in HOST_FILES:
            part = self.parts[name]
            self.assertRegex(part, r"\n #include <windows\.h>\n\+#define HOS_COOP_END_FOR_EXITPROCESS\n\+#include \"hos_coop_end\.h\"", name)
            self.assertEqual(re.findall(r"^-(?!--)", part, re.M), [], name)


class Module(unittest.TestCase):
    def test_one_way_out(self):
        found = []
        for path in sorted(glob.glob(os.path.join(SRC, "*.cpp")) + glob.glob(os.path.join(SRC, "*.h"))):
            code = re.sub(r"/\*.*?\*/|//[^\n]*", "", read(path), flags=re.S)
            # (the forked children of coop_local_start_os.cpp and coop_start_merge_os.cpp end with Linux's _exit(127))
            for call in re.findall(r"\b(?:ExitProcess|quick_exit|_Exit|std::exit)\s*\([^)]*\)\s*;", code):
                found.append((os.path.basename(path), call))
        self.assertEqual(found, [("coop_ui_restart_os.cpp", "_Exit(0);"), ("hos_coop_end.h", "ExitProcess(code);")])


@unittest.skipUnless(os.name == "nt", "Windows' ExitProcess")
class Ends(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = compiler()
        if not cc:
            raise unittest.SkipTest("no C compiler")
        cls.dir = tempfile.TemporaryDirectory(prefix="process-end-", ignore_cleanup_errors=True)
        cls.addClassCleanup(cls.dir.cleanup)
        for name, text, flags in (("bad.dll", DLL, ["-shared"]), ("end.exe", EXE, ["-I", SRC])):
            c = os.path.join(cls.dir.name, name + ".c")
            with open(c, "w", encoding="utf-8") as f:
                f.write(text)
            made = subprocess.run([cc, "-O1", c, "-o", os.path.join(cls.dir.name, name)] + flags, capture_output=True, text=True)
            if made.returncode:
                raise AssertionError(made.stderr)

    def end(self, how):
        out = os.path.join(self.dir.name, how + ".txt")
        t0 = time.monotonic()
        code = subprocess.run([os.path.join(self.dir.name, "end.exe"), how, os.path.join(self.dir.name, "bad.dll"), out],
                              timeout=60).returncode & 0xFFFFFFFF
        with open(out, encoding="utf-8") as f:
            return code, f.read(), time.monotonic() - t0

    def test_exit_process_runs_the_bad_detach(self):
        self.assertEqual(self.end("plain")[0], 0xC0000005)

    def test_ours_does_not(self):
        self.assertEqual(self.end("ours")[:2], (7, "written"))

    def test_a_locked_stream_does_not_hold_it(self):
        code, _, took = self.end("locked")
        self.assertEqual(code, 7)
        self.assertGreaterEqual(took, 0.9)
        self.assertLess(took, 30)


if __name__ == "__main__":
    unittest.main()
