"""Tests for hookshot/patches-v4 0067 (fix-crash-evidence-0144, reports/rca-crash-create-80692278-0144-2.md): the crash
record holds 0x200 bytes at the guest-heap registers x19..x28 (row 1362: the corrupt delegate at Ridable+0x180 was past the
48 bytes), and on Windows abort() and std::terminate write the same crash record as an exception (table 6: abort() ended
the game by a fast fail, with no record).

Checked on the patch's text: the two new reasons (6 abort, 7 terminate) are the same in the game's header and the
builder's record, the heap registers' byte count reaches every read (Linux, Windows and the record's lines), and
hos_commit_init installs the three handlers on Windows only. The mechanism (the same prototype and calls as the patch's
report_abort) is built with llvm-mingw when one is found (LONGSHOT_MINGW, or the builder's own tools folder) and run:
abort(), std::terminate() and an uncaught throw each reach the handler, which ends the process with exit code 3.

    python tools/hookshot/tests/test_crash_evidence_v4.py
"""
import glob
import os
import re
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0067-coop-v4-crash-evidence.patch")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


def mingw_clang():
    roots = [os.environ.get("LONGSHOT_MINGW", "")]
    local = os.environ.get("LOCALAPPDATA")
    if local:
        roots += sorted(glob.glob(os.path.join(local, "Longshot", "cache", "longshot-builder", "tools", "llvm-mingw-*")))
    for root in roots:
        for name in ("x86_64-w64-mingw32-clang.exe", "x86_64-w64-mingw32-clang"):
            cc = os.path.join(root, "bin", name) if root else ""
            if cc and os.path.isfile(cc):
                return cc
    return None


FAKE_C = r"""
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef void (*hos_terminate_fn)(void);
hos_terminate_fn _ZSt13set_terminatePFvvE(hos_terminate_fn);
void call_terminate(void), call_throw(void);
static void report_abort(int reason, const char *what) {
    printf("CRASH: %s reason %d\n", what, reason);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 3);
}
static void on_abort_signal(int sig) { (void)sig; report_abort(6, "abort()"); }
static void on_terminate(void) { report_abort(7, "std::terminate"); }
int main(int argc, char **argv) {
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    signal(SIGABRT, on_abort_signal);
    _ZSt13set_terminatePFvvE(on_terminate);
    if (argc > 1 && !strcmp(argv[1], "abort")) abort();
    if (argc > 1 && !strcmp(argv[1], "terminate")) call_terminate();
    if (argc > 1 && !strcmp(argv[1], "throw")) call_throw();
    return 0;
}
"""
FAKE_CPP = r"""
#include <exception>
#include <stdexcept>
extern "C" void call_terminate(void) { std::terminate(); }
extern "C" void call_throw(void) { throw std::runtime_error("uncaught"); }
"""


class CrashEvidenceV4(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()

    def test_heap_registers_get_0x200_bytes_in_every_read(self):
        block = added(file_part(self.text, "builder/crates/build-core/src/crash_block.rs"))
        self.assertIn("pub const HEAP_POINTER_BYTES: usize = 0x200;", block)
        self.assertIn("h.guest[19..=28].contains(&g)", block)
        self.assertIn("within(&maps, at, pointer_bytes(h, g))", block)       # Linux
        self.assertIn("read(game, at, pointer_bytes(&h, g))", block)         # Windows
        record = added(file_part(self.text, "builder/crates/crash/src/record.rs"))
        self.assertIn("pointer_bytes(&h, g)", record)
        self.assertIn("fn heap_registers_get_0x200_bytes()", record)

    def test_reasons_match_between_game_and_builder(self):
        header = added(file_part(self.text, "host/hos_crash_record.h"))
        record = added(file_part(self.text, "builder/crates/crash/src/record.rs"))
        game = dict((name, int(n)) for name, n in re.findall(r"HOS_CRASH_REASON_(\w+) = (\d+)", header))
        self.assertEqual(game, {"ABORT": 6, "TERMINATE": 7})
        self.assertIn('6 => "abort"', record)
        self.assertIn('7 => "terminate"', record)

    def test_handlers_installed_on_windows_only(self):
        glue = file_part(self.text, "host/mkw_glue.c")
        init = glue[glue.index("void hos_commit_init(void) {"):]
        win = init[init.index("#ifdef _WIN32"):init.index("#endif")]
        for line in ("_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);",
                     "signal(SIGABRT, on_abort_signal);", "hos_set_terminate(on_terminate);"):
            self.assertIn(line, win)
        body = added(glue)
        self.assertIn("hos_terminate_fn _ZSt13set_terminatePFvvE(hos_terminate_fn);", body)
        # (the record before the CRASH lines, and the process ends after them: exit code 3 as hos_fatal)
        abort_fn = body[body.index("static void report_abort("):]
        self.assertLess(abort_fn.index("abort_reason = reason;"), abort_fn.index("report_crash(&info);"))
        self.assertLess(abort_fn.index("report_crash(&info);"), abort_fn.rindex("TerminateProcess(GetCurrentProcess(), 3);"))
        self.assertIn("context.reason = abort_reason ? abort_reason : HOS_CRASH_REASON_EXCEPTION;", body)

    @unittest.skipUnless(os.name == "nt" and mingw_clang(), "needs Windows and llvm-mingw (LONGSHOT_MINGW)")
    def test_fake_abort_and_terminate_reach_the_handler(self):
        cc = mingw_clang()
        cxx = cc.replace("-clang", "-clang++")
        with tempfile.TemporaryDirectory() as d:
            for name, src in (("a.c", FAKE_C), ("t.cpp", FAKE_CPP)):
                with open(os.path.join(d, name), "w", encoding="utf-8") as f:
                    f.write(src)
            exe = os.path.join(d, "fake.exe")
            subprocess.run([cc, "-c", "-Wall", "-Wextra", "-Werror", "a.c", "-o", "a.o"], cwd=d, check=True)
            subprocess.run([cxx, "-c", "t.cpp", "-o", "t.o"], cwd=d, check=True)
            subprocess.run([cxx, "a.o", "t.o", "-o", exe, "-static"], cwd=d, check=True)
            for arg, want in (("abort", "CRASH: abort() reason 6"), ("terminate", "CRASH: std::terminate reason 7"),
                              ("throw", "CRASH: std::terminate reason 7")):
                r = subprocess.run([exe, arg], capture_output=True, text=True, timeout=60)
                self.assertEqual((r.returncode, r.stdout.strip()), (3, want), arg)


if __name__ == "__main__":
    unittest.main()
