"""Tests for hookshot/patches-v4 0081 (fix-devlost-nvidia-dispatch-0144): the device-lost report gives the stopped dispatch's
grid and whether it was the program's first dispatch this run, and the driver's video-memory budget at the loss (rows 1553
and 1556: an RTX 5060 Laptop GPU with 4 GB, both NV checkpoint stages on a direct dispatch of cc62764061c44f6a).

Checked on the patch's text: it changes only gpu/vk/vk_draw.cpp; the marker ring's entry gains the grid and the first-run
flag (default member initializers: every other marker keeps 0); checkpoint_grid is called right after the dispatch's own
markers (push_constants' 'c' and the indirect 'i') and checks the entry by its sequence number; the report's grid line follows
the stage line and the budget line follows patch 0060's memory line, before the stage lines; patch 0080's AMD marker report
is not touched; and the patch adds no wait, lock, barrier, command, switch or clamp (no behaviour change). The two lines'
formats are printed for a sample loss.

    python tools/hookshot/tests/test_devlost_dispatch_grid_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0081-coop-v4-devlost-dispatch-grid.patch")


def read_patch():
    with open(PATCH, encoding="utf-8") as f:
        return f.read()


def lines(text, sign):
    return [line[1:] for line in text.split("\n") if line.startswith(sign) and not line.startswith(sign * 3)]


def c_format(fmt, *args):
    """printf's %u / %llu / %s / %#x as Python formats them"""
    return re.sub(r"%(ll)?u", "%d", fmt) % args


class Patch0081(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = read_patch().replace("\r\n", "\n")
        cls.head = cls.text[:cls.text.index("diff --git")]
        cls.text = cls.text[len(cls.head):]
        cls.added = lines(cls.text, "+")
        cls.removed = lines(cls.text, "-")
        cls.joined = "\n".join(cls.added)

    def test_only_vk_draw(self):
        files = re.findall(r"^diff --git a/(\S+) b/", self.text, re.M)
        self.assertEqual(files, ["gpu/vk/vk_draw.cpp"])
        self.assertIn("patches-v4 0001-0079", self.head)

    def test_checkpoint_entry(self):
        self.assertIn("struct Checkpoint { uint64_t prog; uint64_t frame; uint32_t seq; char kind; bool first = false; "
                      "uint32_t grid[3] = {}; };", self.added)
        self.assertIn("thread_local uint32_t checkpoint_last_seq = 0;", self.joined)
        self.assertIn("    checkpoint_last_seq = seq;   // (Squadala: checkpoint_grid)", self.added)
        body = self.joined[self.joined.index("void checkpoint_grid("):]
        body = body[:body.index("\n}")]
        self.assertIn("if (k.seq != seq) return;", body)
        self.assertIn("checkpoints_on()", body)

    def test_set_after_each_dispatch_marker(self):
        hunks = self.text.split("\n@@")
        c = [h for h in hunks if "+    checkpoint_grid(s.grid, first_dispatch);" in h]
        i = [h for h in hunks if "+            checkpoint_grid(s.grid, first_dispatch);" in h]
        self.assertEqual(len(c), 1)
        self.assertEqual(len(i), 1)
        # (Longshot 4.2.0 has its perf line right after push_constants)
        self.assertRegex(c[0], r" {4}push_constants\(cmd, p, nullptr\);\n(?: [^\n]*\n)?\+    checkpoint_grid")
        self.assertRegex(i[0], r"checkpoint\(cmd, p, 'i'\);[^\n]*\n\+            checkpoint_grid")
        # (Longshot 4.2.0 notes a first dispatch only for an unsegmented variant, if (p.seg.hash == 0): a segmented one is
        # never first)
        self.assertIn("    bool first_dispatch = false;   // (Squadala: also checkpoint_grid's; a segmented variant is never counted, "
                      "so never first)", self.added)
        self.assertIn("        first_dispatch = !p.dispatched.exchange(true, std::memory_order_relaxed);", self.added)
        self.assertIn("        if (first_dispatch) compute_note(p.key), state_record_compute(p.key);", self.added)

    def test_report_lines_in_order(self):
        hunks = [h for h in self.text.split("\n@@") if "void checkpoints_report()" in h or "memory_lost_report();" in h]
        joined = "\n".join(hunks)
        self.assertLess(joined.index("memory_lost_report();"), joined.index("video memory used"))
        grid = [h for h in self.text.split("\n@@") if "its grid %ux%ux%u" in h]
        self.assertEqual(len(grid), 1)
        self.assertLess(grid[0].index('logf("vk:   stage %#x'), grid[0].index("its grid %ux%ux%u"))
        self.assertIn("maxComputeWorkGroupCount", grid[0])
        self.assertNotIn("buffer_markers_report", "\n".join(self.added + self.removed))

    def test_no_behaviour_change(self):
        self.assertEqual(sorted(self.removed), sorted([
            "struct Checkpoint { uint64_t prog; uint64_t frame; uint32_t seq; char kind; };",
            # (Longshot 4.2.0: inside its if (p.seg.hash == 0) block)
            "        if (!p.dispatched.exchange(true, std::memory_order_relaxed)) compute_note(p.key), state_record_compute(p.key);",
        ]))
        code = "\n".join(l.split("//")[0] for l in self.added)
        for bad in ("vkCmd", "wait", "sleep", "lock_guard", "mutex", "env_on", "getenv", "std::min", "std::max", "Barrier",
                    "SKIP_HERE", "return;\n    vkCmd"):
            self.assertNotIn(bad, code, bad)

    def test_line_formats(self):
        fmts = re.findall(r'logf\("((?:vk: device lost: video|vk:     its grid)[^"]*)"', self.joined)
        self.assertEqual(len(fmts), 2)
        budget = [f for f in fmts if "video" in f][0]
        grid = [f for f in fmts if "its grid" in f][0]
        print(c_format(budget, 3980, 3712, "", 9120, 16197, ""))
        print(c_format(grid, 120, 1, 1, "", "", "yes"))
        print(c_format(grid, 4096, 65535, 1, " (the game's words as recorded)", ", OVER the device's limit", "no"))
        self.assertEqual(c_format(grid, 64, 2, 1, "", "", "no"),
                         "vk:     its grid 64x2x1; the program's first dispatch this run: no")


if __name__ == "__main__":
    unittest.main()
