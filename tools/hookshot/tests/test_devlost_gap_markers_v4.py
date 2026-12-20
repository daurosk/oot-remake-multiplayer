"""Tests for hookshot/patches-v4 0060 (fix-devlost-writeback-gap-0144): the device-lost report names the work after a
recording's last "write-back of pool" marker (rows 957 and 1152, reports/rca-devlost-nvidia-writeback-0144.md).

Checked on the patch's text: the five new marker kinds have names in vk_draw.cpp checkpoint_kind and take no kind
Longshot already uses; each is set where the RCA's gap lies (the write-backs' closing barrier, the sparse fill, the late
pages' fix dispatch, mirror_make's first fill, the four recording ends in vk_replay.cpp); the report's memory line comes
before the stage lines; and the patch takes nothing away but the lines it re-states (no behaviour change). The line's
format (gpu/vk/lost_memory.h, added whole by the patch) is compiled with a C++ compiler (c++, g++ or clang++; skipped
where there is none) and printed for a record with no write-back and for one with a diff run over drawn parts.

    python tools/hookshot/tests/test_devlost_gap_markers_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0060-coop-v4-devlost-gap-markers.patch")

# (the kinds Longshot 4.1.0 and patches 0001-0059 already give checkpoint_mark / checkpoint: vk_draw.cpp checkpoint_kind)
UPSTREAM_KINDS = set("dcimbwugspenoLTOMXAR")
NEW_KINDS = {
    "B": "write-backs done, pools",
    "F": "sparse fill of pool",
    "f": "late pages' fix, count",
    "E": "recording end, part",
    "k": "mirror make fill of pool",
}


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def lines(part, sign):
    return [line[1:] for line in part.split("\n") if line.startswith(sign) and not line.startswith(sign * 3)]


HARNESS = r"""
#include "lost_memory.h"
#include <cstring>
int main() {
    char s[512];
    LostMemory m;
    m.binds_signalled = 548, m.binds_done = 547, m.rec = 70123, m.gpu_done = 70121, m.dead_blocks = 45, m.frees_waiting = 3;
    m.grown = 12, m.grown_rec = 70123;
    lost_memory_line(s, sizeof s, m);
    puts(s);
    m.wb_any = m.wb_diff = m.wb_drawn = true, m.wb_pool = 0x2c0000000ull, m.wb_bytes = 8100 * 1024 + 1;
    lost_memory_line(s, sizeof s, m);
    puts(s);
    m.wb_diff = m.wb_drawn = false, m.wb_bytes = 4096;
    lost_memory_line(s, sizeof s, m);
    puts(s);
    return 0;
}
"""


class DevLostGapMarkers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.draw = file_part(cls.text, "gpu/vk/vk_draw.cpp")
        cls.mem = file_part(cls.text, "gpu/vk/vk_memory.cpp")
        cls.replay = file_part(cls.text, "gpu/vk/vk_replay.cpp")
        cls.header = file_part(cls.text, "gpu/vk/lost_memory.h")

    def test_kinds_named_and_new(self):
        added = "\n".join(lines(self.draw, "+"))
        for kind, name in NEW_KINDS.items():
            self.assertNotIn(kind, UPSTREAM_KINDS)
            self.assertIn("c == '%s' ? \"%s\"" % (kind, name), added)
        self.assertEqual(len(set(NEW_KINDS)), len(NEW_KINDS))

    def test_sites(self):
        mem = "\n".join(lines(self.mem, "+"))
        self.assertIn("checkpoint_mark(cmd, wb_pools, 'B');", mem)
        self.assertIn("checkpoint_mark(up, p.lo, 'F');", mem)
        self.assertIn("checkpoint_mark(up, n, 'f');", mem)
        self.assertIn("checkpoint_mark(upload_command_buffer(), p->lo, 'k');", mem)
        # (B right after the write-backs' closing barrier; f right before the late pages' fix dispatch)
        self.assertRegex(self.mem, r"\n         transfer_barrier\(cmd\);\n\+        checkpoint_mark\(cmd, wb_pools, 'B'\);")
        self.assertRegex(self.mem, r"\+            checkpoint_mark\(up, n, 'f'\);[^\n]*\n             vkCmdDispatch\(up,")
        # (F inside the sparse fill's span, before its copy)
        self.assertRegex(self.mem, r"sparse fill \(guest memory[^\n]*\n[^\n]*\n\+[^\n]*checkpoint_mark\(up, p\.lo, 'F'\)")
        ends = re.findall(r"\n \s*full_barrier\((r\.)?cmd[^\n]*\n\+\s*checkpoint_mark\((r\.cmd, r\.part|cmd, rec_cur->part|cmd, old\.part), 'E'\);", self.replay)
        self.assertEqual(len(ends), 5, "a recording-end marker after each of memory_end_submission's five callers' barrier")

    def test_report_line_before_stages(self):
        self.assertRegex(self.draw, r"RX_VK_CHECKPOINTS=1 for markers\)\"\);\n\+    memory_lost_report\(\);")
        self.assertIn("lost_memory_line(s, sizeof s, m);", "\n".join(lines(self.mem, "+")))

    def test_no_behaviour_change(self):
        """What the patch takes out of the renderer is only what it says again"""
        removed = [l.strip() for l in lines(self.mem, "-") + lines(self.replay, "-") + lines(self.draw, "-")]
        self.assertEqual(sorted(removed), sorted([
            "if (diff && p->shadow && p->address && p->mirror) {",
            "if (!wb_leave_out(wlo, whi, keep)) writebacks.push_back({p, off, whi - p->lo});",
            "for (const auto& [klo, khi] : keep) writebacks.push_back({p, klo - p->lo, khi - p->lo});",
            "writebacks.push_back({p, glo - p->lo, ghi - p->lo});",
        ]))
        added = "\n".join(lines(self.mem, "+"))
        self.assertIn("const bool as_diff = diff && p->shadow && p->address && p->mirror;", added)
        self.assertIn("if (as_diff) {", added)
        self.assertIn("writebacks.push_back({p, glo - p->lo, ghi - p->lo, true});", added)
        # (WriteBack grew a member: every init names it, so -Wmissing-field-initializers has nothing to say)
        self.assertIn("writebacks.push_back({p, off, whi - p->lo, false});", added)
        self.assertIn("writebacks.push_back({p, klo - p->lo, khi - p->lo, false});", added)
        # (no wait, lock, switch or copy added)
        for word in ("vkWaitSemaphores", "vkQueueWaitIdle", "lock_guard", "getenv", "env_on", "vkCmdCopyBuffer", "vkCmdPipelineBarrier"):
            self.assertNotIn(word, added)

    def test_line_format(self):
        cxx = next((c for c in ("c++", "g++", "clang++") if shutil.which(c)), None)
        if not cxx:
            self.skipTest("no C++ compiler")
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "lost_memory.h"), "w", encoding="utf-8") as f:
                f.write("\n".join(lines(self.header, "+")) + "\n")
            src, exe = os.path.join(d, "t.cpp"), os.path.join(d, "t.exe")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS)
            subprocess.run([cxx, "-std=c++17", "-Wall", "-Wformat", "-I", d, "-o", exe, src], check=True)
            r = subprocess.run([exe], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        head = ("vk: device lost: memory: sparse binds signalled 548, done 547; recording 70123, GPU done 70121; dead blocks 45, "
                "frees waiting 3; blocks grown at the last submission 12 (recording 70123); last write-back: ")
        self.assertEqual(r.stdout.splitlines(), [
            head + "none",
            head + "pool 0x2c0000000, 8101 KB, diff, drawn parts yes",
            head + "pool 0x2c0000000, 4 KB, whole, drawn parts no",
        ])


if __name__ == "__main__":
    unittest.main()
