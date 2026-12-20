"""Tests for hookshot/patches-v4 0066 (fix-longshot-start-mode-memory-0144): Longshot's start mode memory.

Checked on the patch's text: load_default.h tells a waits marker written before the program files were read ahead
(Marker::kWaitsUnread, the old first words) from a new one and marker_counts does not follow the old one on any RAM;
marker_write's new text begins with the words marker_kind looks for; vk_programs.cpp reads longshot_programs.bin and
longshot_pipelines.bin ahead once, when the load workers start (programs_index), on a thread of its own, and keeps nothing.
Longshot's own tests in the patch (tests/load_default_test.cpp, tests/test_load_marker_small_ram.py) run the rule.

    python tools/hookshot/tests/test_start_mode_memory_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0066-coop-v4-start-mode-memory.patch")


def file_part(text, path):
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1) if m else ""


def added(part):
    return "\n".join(l[1:] for l in part.splitlines() if l.startswith("+") and not l.startswith("+++"))


class StartModeMemory(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.ld = added(file_part(cls.text, "gpu/vk/load_default.h"))
        cls.vp = added(file_part(cls.text, "gpu/vk/vk_programs.cpp"))

    def test_files_and_base(self):
        self.assertEqual(sorted(re.findall(r"^diff --git a/(\S+)", self.text, re.M)),
                         # (Longshot 4.2.0: tests/ is gone; the warm cache's check is beside the code)
                         ["gpu/vk/load_default.h", "gpu/vk/tests/pipeline/saveload_warm_cache.cpp", "gpu/vk/vk_programs.cpp"])
        self.assertIn("patches-v4 0001-0065", self.text.split("diff --git", 1)[0])

    def test_old_waits_marker_not_followed(self):
        self.assertIn("enum class Marker { kNone, kWaits, kLacked, kWaitsUnread };", self.ld)
        self.assertIn('unread[] = "First uses of shader programs"', self.ld)
        self.assertIn("if (m == Marker::kNone || m == Marker::kWaitsUnread) return false;", self.ld)
        # (the lacked marker's RAM rule is left as it was: only the old waits text is re-judged)
        self.assertNotIn("kStartRamMb =", self.ld)

    def test_new_marker_text_is_told_apart(self):
        m = re.search(r'std::fprintf\(f, "([^"]+)', self.ld)
        self.assertIsNotNone(m, "marker_write's text not changed")
        self.assertTrue(m.group(1).startswith("With the program files read ahead, first uses"))
        self.assertFalse(m.group(1).startswith("First uses of shader programs"))

    def test_read_ahead_once_with_the_workers(self):
        raw = file_part(self.text, "gpu/vk/vk_programs.cpp")
        self.assertRegex(raw, r"(?:std::thread|thread_stack::thread)\(load_worker, i\)\.detach\(\);\n\+\s*programs_read_ahead\(\);")
        self.assertIn("program_cache_path(), notes = pipe_notes_file()", self.vp)
        self.assertIn(".detach();", self.vp)
        self.assertIn("THREAD_PRIORITY_BELOW_NORMAL", self.vp)
        # (thrown away: no buffer outlives the read, nothing mapped or held)
        self.assertNotRegex(self.vp, r"MapViewOfFile|mmap\(|static std::vector<char>")
        self.assertIn("read ahead in %.0f ms", self.vp)

    def test_old_marker_logged(self):
        self.assertIn("kind == load_default::Marker::kWaitsUnread && !asked", self.vp)


if __name__ == "__main__":
    unittest.main()
