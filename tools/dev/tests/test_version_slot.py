"""tools/dev/version_slot.py and cmake/coop_version.cmake's version.cpp (row dev-speed-11)."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "dev"))
import version_slot as vs  # noqa: E402

SCRIPT = os.path.join(ROOT, "cmake", "coop_version.cmake")


def fake_binary(text, before=b"MZ\x90\x00" * 50, after=b"\x00tail" * 40):
    slot = (vs.MARKER + text.encode()).ljust(vs.SLOT_BYTES, b"\0")
    return before + slot + after


class Slot(unittest.TestCase):
    def test_header_and_tool_agree(self):
        with open(os.path.join(ROOT, "coop", "include", "coop", "version.hpp"), encoding="utf-8") as f:
            h = f.read()
        self.assertIn("kVersionSlotBytes = %d;" % vs.SLOT_BYTES, h)
        self.assertIn("kVersionMarkerBytes = %d;" % len(vs.MARKER), h)
        with open(SCRIPT, encoding="utf-8") as f:
            c = f.read()
        self.assertIn('set(_coop_marker "%s")' % vs.MARKER.decode(), c)
        self.assertIn("set(_coop_room %d)" % vs.ROOM, c)

    def test_read_and_stamp(self):
        data = fake_binary("v0.14.0-374-g5a5d6c70d")
        self.assertEqual(vs.read_bytes(data), "v0.14.0-374-g5a5d6c70d")
        out = vs.stamp_bytes(data, "v0.14.1")
        self.assertEqual(len(out), len(data))
        self.assertEqual(vs.read_bytes(out), "v0.14.1")
        start = vs.find(out)
        self.assertEqual(out[start + 7:start + vs.ROOM + 1], b"\0" * (vs.ROOM + 1 - 7))   # the old tail is gone
        self.assertEqual(out[:start], data[:start])
        self.assertEqual(out[start + vs.ROOM + 1:], data[start + vs.ROOM + 1:])

    def test_longest_text_keeps_a_nul(self):
        out = vs.stamp_bytes(fake_binary("x"), "9" * vs.ROOM)
        self.assertEqual(vs.read_bytes(out), "9" * vs.ROOM)
        with self.assertRaises(vs.SlotError):
            vs.stamp_bytes(fake_binary("x"), "9" * (vs.ROOM + 1))

    def test_refusals(self):
        with self.assertRaises(vs.SlotError):
            vs.read_bytes(b"no slot here" * 30)
        with self.assertRaises(vs.SlotError):
            vs.read_bytes(fake_binary("a") + fake_binary("b"))
        for bad in ("", "v1 2", 'v1"', "v1\\", "v\u00e9"):
            with self.assertRaises(vs.SlotError):
                vs.stamp_bytes(fake_binary("a"), bad)

    def test_cli_stamp_to_out(self):
        d = tempfile.mkdtemp()
        try:
            src, dst = os.path.join(d, "m.dll"), os.path.join(d, "o.dll")
            with open(src, "wb") as f:
                f.write(fake_binary("v1.0.0-3-gabc"))
            self.assertEqual(vs.main(["stamp", src, "v1.0.1", "--out", dst]), 0)
            self.assertEqual(vs.read(src), "v1.0.0-3-gabc")
            self.assertEqual(vs.read(dst), "v1.0.1")
            self.assertEqual(vs.main(["stamp", src, "bad text"]), 1)
        finally:
            shutil.rmtree(d, ignore_errors=True)


@unittest.skipUnless(shutil.which("cmake") and shutil.which("git"), "needs cmake and git")
class VersionCpp(unittest.TestCase):
    """version.cpp's content for a plain commit, a tag and a forced text, and no rewrite when unchanged."""

    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.repo = os.path.join(self.d, "repo")
        os.makedirs(self.repo)
        self.git("init", "-q")
        with open(os.path.join(self.repo, "a.txt"), "w") as f:
            f.write("a\n")
        self.git("add", "a.txt")
        self.git("-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-q", "-m", "a")
        self.out = os.path.join(self.d, "build", "version.cpp")

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def git(self, *args):
        return subprocess.run(["git", "-C", self.repo] + list(args), check=True, capture_output=True, text=True).stdout.strip()

    def run_script(self, *defs):
        cmd = ["cmake", "-DCOOP_GIT_DIR=" + self.repo, "-DCOOP_VERSION_OUT=" + self.out] + list(defs) + ["-P", SCRIPT]
        subprocess.run(cmd, check=True, capture_output=True)
        with open(self.out, encoding="utf-8") as f:
            return f.read()

    def slot_text(self, cpp):
        m = re.search(r'kVersionSlot\[kVersionSlotBytes\] = "@@COOP-VERSION-SLOT@@" "([^"]*)";', cpp)
        self.assertIsNotNone(m, cpp)
        return m.group(1)

    def test_plain_commit(self):
        cpp = self.run_script()
        self.assertEqual(self.slot_text(cpp), self.git("rev-parse", "--short", "HEAD"))
        self.assertIn('#include "coop/version.hpp"', cpp)
        self.assertIn("const char* version_text()", cpp)
        self.assertIn("const char* volatile slot = kVersionSlot;", cpp)

    def test_tag(self):
        self.git("tag", "v9.8.7")
        self.assertEqual(self.slot_text(self.run_script()), "v9.8.7")

    def test_forced_text_is_cleaned_and_cut(self):
        self.assertEqual(self.slot_text(self.run_script("-DCOOP_VERSION_TEXT=v1.2.3 rc\"1")), "v1.2.3_rc_1")
        self.assertEqual(len(self.slot_text(self.run_script("-DCOOP_VERSION_TEXT=" + "x" * 300))), vs.ROOM)

    def test_unchanged_text_is_not_rewritten(self):
        self.run_script()
        old = os.stat(self.out).st_mtime_ns
        os.utime(self.out, ns=(old - 10**9, old - 10**9))
        self.run_script()
        self.assertEqual(os.stat(self.out).st_mtime_ns, old - 10**9)

    def test_generated_slot_reads_back(self):
        self.git("tag", "v0.0.1")
        cpp = self.run_script()
        text = self.slot_text(cpp)
        self.assertEqual(vs.read_bytes(fake_binary(text)), "v0.0.1")


if __name__ == "__main__":
    unittest.main()
