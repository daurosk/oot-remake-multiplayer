"""Tests for hookshot/patches-v4 0097 (fix-crash-line-never-deduped-0152): on Linux the crash report logs the stopped
thread's registers, before the backtrace, and the problem report keeps that line.

    python tools/hookshot/tests/test_crash_registers_v4.py
"""
import os
import re
import sys
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0097-coop-v4-crash-registers.patch")
sys.path.insert(0, os.path.join(REPO, "tools", "release", "kit", "linux-longshot", "scripts"))
import problem_report as pr  # noqa: E402

REGISTERS = "Rip Rax Rbx Rcx Rdx Rsi Rdi Rbp Rsp R8 R9 R10 R11 R12 R13 R14 R15".split()


class CrashRegistersV4(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.glue = f.read().split("diff --git a/host/mkw_glue.c", 1)[1].split("\ndiff --git", 1)[0]
        cls.call = cls.glue[cls.glue.index('hos_log("CRASH: host registers:'):]
        cls.call = cls.call[:cls.call.index(");\n") + 1]
        cls.format = "".join(re.findall(r'"([^"]*)"', cls.call))

    def test_names_and_values_in_one_order(self):
        names = re.findall(r"(\w+) %#llx", self.format)
        self.assertEqual(names, ["fault"] + [r.lower() for r in REGISTERS])
        self.assertEqual(re.findall(r"r->(R\w+)", self.call), REGISTERS)
        self.assertEqual(self.call.count("(unsigned long long)"), len(names))

    def test_not_windows_and_before_the_backtrace(self):
        self.assertLess(self.glue.index(" #else\n"), self.glue.index("CRASH: host registers:"))
        self.assertLess(self.glue.index("CRASH: host registers:"), self.glue.index(" {   /* (longshot) Linux: the host stack"))

    def test_problem_report_keeps_the_line(self):
        for value in ("0xffffffffffffffff", "0x7f12ab34cd58", "0"):
            line = "[hos Presentation Thread] " + self.format.replace("%#llx", value)
            self.assertLess(len(line), 1000)   # (hos_log's line)
            self.assertEqual(pr.line_kind(line), "problem")
            masked = pr.protect(line, pr.Mask(), "someone", "some-pc")
            self.assertFalse(pr.has_address(masked))
            self.assertEqual(masked, line)


if __name__ == "__main__":
    unittest.main()
