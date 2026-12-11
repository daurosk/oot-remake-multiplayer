"""hookshot/patches-v4/0046: NVIDIA draw markers on by default again (3.2's rule), AMD buffer-marker line untouched."""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", "0046-coop-v4-nv-draw-markers.patch")
AMD = 'if (const char* c = getenv("RX_VK_CHECKPOINTS"); !dev.checkpoints && c && strcmp(c, "0") != 0 && strcmp(c, "ext") != 0)'


def file_hunks(text, path):
    """The +/- and context lines of one file's diff in the patch."""
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1).splitlines() if m else None


class NvDrawMarkers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.main = file_hunks(cls.text, "gpu/vk/vk_main.cpp")

    def test_condition_is_32_rule(self):
        self.assertIsNotNone(self.main)
        added = [l for l in self.main if l.startswith("+")]
        removed = [l for l in self.main if l.startswith("-")]
        self.assertTrue(any('!c || strcmp(c, "0") != 0' in l for l in added), "3.2 condition not added")
        self.assertTrue(any('c && strcmp(c, "0") != 0)' in l and "!dev.checkpoints" not in l for l in removed), "4.1 condition not replaced")

    def test_amd_line_untouched(self):
        changed = [l for l in self.main if l[:1] in "+-" and not l.startswith(("+++", "---"))]
        self.assertFalse(any("AMD_BUFFER_MARKER" in l or "!dev.checkpoints && c" in l for l in changed))
        self.assertTrue(any(l == " " + "    " + AMD for l in self.main), "AMD line not kept as context")

    def test_start_line_only_where_nv_listed(self):
        added = "\n".join(l for l in self.main if l.startswith("+"))
        self.assertIn("has_extension(exts, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME)", added)
        self.assertIn('"vk: NVIDIA draw markers: %s"', added)

    def test_device_lost_prefix_not_changed(self):
        diff = self.text[self.text.index("diff --git "):]
        self.assertNotIn("vk: device lost: reading", diff)

    def test_checkpoint_markers_declared(self):
        hdr = file_hunks(self.text, "gpu/vk/vk_internal.h")
        self.assertTrue(hdr and any(l == "+bool checkpoint_markers();" for l in hdr))


if __name__ == "__main__":
    unittest.main()
