"""hookshot/patches-v4/0095: a lost NVIDIA device's report says what the stopped draw was (size, target, the ray tracing terms in
its shader, first draw this run), how long the GPU had finished no submission (Windows' timeout or a fault) and which ray tracing
rows were on (fix-devlost-nv-early-0152: rows 2136, 2169 and 2172, 'device lost' 1.5 to 5 minutes into play on Longshot 4.2.0).
Checked on the patch's text: log lines only, in the right places.

    python tools/tests/test_v4_devlost_nv_draw_facts.py
"""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
NAME = "0095-coop-v4-devlost-nv-draw-facts.patch"
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", NAME)
README = os.path.join(ROOT, "hookshot", "README.md")


def lines(text, sign):
    return [l[1:] for l in text.split("\n") if l.startswith(sign) and not l.startswith(sign * 3)]


def code(added):
    """Added lines with string literals and // comments taken out."""
    return "\n".join(re.sub(r'"(?:[^"\\]|\\.)*"', '""', l).split("//", 1)[0] for l in added)


class DevlostNvDrawFacts(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            text = f.read().replace("\r\n", "\n")
        cls.head, cls.text = text[:text.index("diff --git")], text[text.index("diff --git"):]
        cls.added, cls.removed = lines(cls.text, "+"), lines(cls.text, "-")
        cls.code = code(cls.added)
        cls.hunks = cls.text.split("\n@@")

    def test_files_and_base(self):
        self.assertEqual(re.findall(r"^diff --git a/(\S+)", self.text, re.M),
                         ["gpu/vk/vk_draw.cpp", "gpu/vk/vk_internal.h", "gpu/vk/vk_main.cpp"])
        self.assertIn("patches-v4 0001-0093", self.head)
        self.assertIn("Renderer only: rebuilds the exe, no game site.", self.head)

    def test_draw_noted_after_its_own_marker(self):
        site = [h for h in self.hunks if "+        checkpoint_draw(p, d, at.width, at.height);" in h]
        self.assertEqual(len(site), 1)
        self.assertRegex(site[0], r" {9}push_constants\(cmd, p, &at\);\n\+ {8}checkpoint_draw\(")
        body = self.code[self.code.index("void checkpoint_draw(const Program& p"):]
        body = body[:body.index("\n}")]
        self.assertIn("if (k.seq != seq || k.kind != 'd') return;", body, "never another marker's entry")
        self.assertIn("if (!seq || !checkpoints_on()) return;", body)

    def test_clock_with_nv_checkpoints(self):
        self.assertIn("if (!checkpoints_on() || started.exchange(true)) return;", self.code)
        # (without the AMD words the thread must not read marker_words)
        self.assertIn("const uint32_t low = !marker_words ? n :", self.code)
        # (a lost device's timeline may read UINT64_MAX with VK_SUCCESS: the loss, not finished work: a timeout would read as a fault)
        self.assertIn("if (got == VK_ERROR_DEVICE_LOST || (got == VK_SUCCESS && v == UINT64_MAX)) {", self.code)
        self.assertRegex(self.text, r"     if \(dev\.buffer_marker\) buffer_markers_init\(\);\n\+    else if \(dev\.checkpoints\) checkpoint_clock_start\(\);")
        self.assertIn("if (checkpoints_on()) marker_clock_line();", self.code)

    def test_report_lines(self):
        joined = "\n".join(self.added)
        self.assertIn("vk: device lost: the GPU had finished no submission for %lld ms with submissions waiting", joined)
        self.assertIn("vk: device lost: ray tracing rows on: %#x", joined)
        self.assertIn("vk:     its draw: %u %s, x %u, target %ux%u; ray tracing in its shader: %s; the program's first draw this run: %s", joined)
        site = [h for h in self.hunks if "+        checkpoint_draw_line(k);" in h]
        self.assertEqual(len(site), 1)

    def test_log_lines_only(self):
        for bad in ("vkCmd", "vkQueue", "vkWait", "Barrier", "mutex", "lock_guard", "Sleep", "getenv", "env_on", "SKIP_HERE", "device_lost("):
            self.assertNotIn(bad, self.code, bad)
        self.assertEqual(len(self.removed), 5, self.removed)

    def test_readme_row(self):
        with open(README, encoding="utf-8") as f:
            self.assertIn("patches-v4/" + NAME, f.read())


if __name__ == "__main__":
    unittest.main()
