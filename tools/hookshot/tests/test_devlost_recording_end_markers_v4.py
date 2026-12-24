"""Tests for hookshot/patches-v4 0101 (fix-devlost-turing-dispatch-0152, row 2398): the device-lost report tells a recording's
last dispatch from the uniform updates' copies and the write-backs' first barrier after it.

Checked on the patch's text: the two new marker kinds have names and take no kind already used (Longshot's, or patches 0060
and 0080's); each marker stands before the GPU work it names; and the patch only adds lines, none of them GPU work, a wait,
a lock or a switch.

    python tools/hookshot/tests/test_devlost_recording_end_markers_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches-v4")
NAME = "0101-coop-v4-devlost-recording-end-markers.patch"

# (Longshot's kinds, 0060's BFfEk and 0080's P: vk_draw.cpp checkpoint_kind)
USED_KINDS = set("dcimbwugspenoLTOMXARBFfEkP")
NEW_KINDS = {"U": "uniform updates into guest memory, count", "W": "write-backs' barrier, ranges"}


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end + 1]


def lines(part, sign):
    return [line[1:] for line in part.split("\n") if line.startswith(sign) and not line.startswith(sign * 3)]


class RecordingEndMarkers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(os.path.join(PATCHES, NAME), encoding="utf-8") as f:
            text = f.read()
        cls.diff = text[text.index("diff --git"):]
        cls.added = "\n".join(lines(cls.diff, "+"))

    def test_kinds_named_and_new(self):
        named = lines(file_part(self.diff, "gpu/vk/vk_draw.cpp"), "+")
        for kind, name in NEW_KINDS.items():
            self.assertNotIn(kind, USED_KINDS)
            self.assertIn("c == '%s' ? \"%s\"" % (kind, name), "\n".join(named))
            self.assertEqual(len(re.findall(r"checkpoint_mark\([^;]*, '%s'\);" % kind, self.added)), 1)

    def test_before_the_work_they_name(self):
        self.assertRegex(file_part(self.diff, "gpu/vk/vk_replay.cpp"),
                         r"\+    checkpoint_mark\(cmd, end - ub_first_of_recording, 'U'\);[^\n]*\n     UbBatch batch;")
        self.assertRegex(file_part(self.diff, "gpu/vk/vk_memory.cpp"),
                         r"\+        checkpoint_mark\(cmd, writebacks\.size\(\), 'W'\);[^\n]*\n         transfer_barrier\(cmd\);")

    def test_no_behaviour_change(self):
        self.assertEqual(lines(self.diff, "-"), [])
        for word in ("vkCmd", "vkWait", "vkQueue", "barrier(cmd", "lock_guard", "getenv", "env_on"):
            self.assertNotIn(word, self.added)


if __name__ == "__main__":
    unittest.main()
