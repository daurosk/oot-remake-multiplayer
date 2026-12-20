"""Tests for hookshot/patches-v4 0085 and hookshot/patches 0100 (fix-devlost-late-value-free-0144, rows 1716, 1618 and 1542:
'device lost', the GPU's fault 'read invalid', right after a VRAM give-back). A recording replayed late carries a timeline value
the GPU may have completed already; the stamps "free after rec_value" let go of what it still reads. The patches move each such
stamp to free_fence(rec_value, vk_retirement_value()) (upstream's own rule) and leave the identity tests on rec_value.

Checked on the patches' text: renderer files only; free_fence's cases (the header compiled with a C++ compiler when there is one,
and the same rule in Python); no 'compact.value = rec_value' left, the pass's fence takes the moved textures' last_value before
the move; each listed "free after" stamp names rec_fence; the identity tests ('a.value == rec_value', gpu_draw_value, gpu_wrote,
epoch) untouched; the added code has no wait, lock, sleep or Vulkan call; the device-lost line is written from relaxed atomics
after patch 0060's memory line, and its format is printed for a sample.

    python tools/hookshot/tests/test_devlost_late_value_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH_V4 = os.path.join(REPO, "hookshot", "patches-v4", "0085-coop-v4-late-value-free.patch")
PATCH_V3 = os.path.join(REPO, "hookshot", "patches", "0100-coop-late-value-free.patch")

LATE_LINE = "vk: device lost: memory: late recordings 3 (last at recording 70120, value 70118 under signal 70119); frees held by the fence 41 (compaction passes 1, images 38, arenas 2), last at recording 70120; compaction: run 4, last pass ended at recording 70121, 5 blocks (160 MB) given back, GPU done 70119; video memory 4710 MB used, driver allowance 4710 MB (taken as 4239), 812 MB free in blocks"


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


def body(text):
    return text[text.index("diff --git"):]


def files(text):
    return re.findall(r"^diff --git a/(\S+) b/", text, re.M)


def file_part(text, name):
    parts = re.split(r"^(?=diff --git )", body(text), flags=re.M)
    return next(p for p in parts if p.startswith(f"diff --git a/{name} "))


def lines(text, sign):
    return [line[1:] for line in text.split("\n") if line.startswith(sign) and not line.startswith(sign * 3)]


def code(line):
    """a C++ line without its // comment"""
    return line.split("//", 1)[0]


def free_fence(value, retirement):
    """free_fence.h's rule, as the header writes it"""
    return retirement if retirement and value < retirement else value


HARNESS = r"""
#include "free_fence.h"
#include <cstdio>
int main() {
    if (free_fence(100, 104) != 104 || free_fence(105, 104) != 105 || free_fence(104, 104) != 104 || free_fence(7, 0) != 7 ||
        free_fence(0, 0) != 0)
        return 1;
    for (uint64_t v = 0; v < 64; v++)
        for (uint64_t r = 0; r < 64; r++)
            if (free_fence(v, r) < v) return 2;   // (a free is only ever delayed)
#ifdef LATE_LINE
    LateFree f;
    late_free_vram(4710ull << 20, 4710ull << 20, 4239ull << 20, 812ull << 20);
    LateFreeView v = late_free_read(f);
    v.late = 3, v.late_rec = 70120, v.late_value = 70118, v.late_signal = 70119;
    v.held = 41, v.passes = 1, v.images = 38, v.arenas = 2, v.held_rec = 70120;
    v.runs = 4, v.pass_rec = 70121, v.pass_blocks = 5, v.pass_bytes = 160ull << 20, v.pass_done = 70119;
    const LateFreeView g = late_free_read();
    v.used = g.used, v.raw = g.raw, v.taken = g.taken, v.block_free = g.block_free;
    char s[768];
    late_free_line(s, sizeof s, "vk: device lost: memory:", v);
    printf("%s\n", s);
#endif
    return 0;
}
"""


class LateValueFree(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v4 = read(PATCH_V4)
        cls.v3 = read(PATCH_V3)

    def both(self):
        return (("v4", self.v4), ("v3", self.v3))

    def test_renderer_only(self):
        self.assertEqual(files(self.v4), ["gpu/vk/free_fence.h", "gpu/vk/vk_memory.cpp", "gpu/vk/vk_replay.cpp",
                                          "gpu/vk/vk_texture.cpp", "gpu/vk/vk_vma.cpp"])
        self.assertEqual(files(self.v3), ["gpu/vk/free_fence.h", "gpu/vk/vk_texture.cpp"])
        self.assertIn("patches-v4 0001-0084", self.v4[:self.v4.index("diff --git")])
        self.assertIn("hookshot/patches 0001-0099", self.v3[:self.v3.index("diff --git")])

    def test_free_fence_rule(self):
        for name, text in self.both():
            header = "\n".join(lines(file_part(text, "gpu/vk/free_fence.h"), "+"))
            self.assertIn("inline uint64_t free_fence(uint64_t value, uint64_t retirement) { return retirement && value < retirement "
                          "? retirement : value; }", header, name)
        self.assertEqual(free_fence(100, 104), 104)   # (100 under signal 103: the next signal)
        self.assertEqual(free_fence(105, 104), 105)   # (on time: its own value)
        self.assertEqual(free_fence(7, 0), 7)         # (no timeline: its own value)
        self.assertTrue(all(free_fence(v, r) >= v for v in range(40) for r in range(40)))

    def test_fence_from_retirement(self):
        for name, text in self.both():
            added = lines(file_part(text, "gpu/vk/vk_texture.cpp"), "+")
            self.assertIn("    rec_fence = free_fence(value, vk_retirement_value());", added, name)
            self.assertIn("    rec_value = value;", [l[1:] for l in file_part(text, "gpu/vk/vk_texture.cpp").split("\n")
                                                     if l.startswith(" ")], name)

    def test_compaction_pass_fence(self):
        for name, text in self.both():
            part = file_part(text, "gpu/vk/vk_texture.cpp")
            added, removed = lines(part, "+"), lines(part, "-")
            # (Longshot 4.2.0's line also marks the recorder ring: compact.ring = rec::ring_mark())
            self.assertTrue(any(l.startswith("    compact.in_pass = true, compact.value = rec_value") for l in removed), name)
            self.assertFalse([l for l in added if "compact.value = rec_value" in l], name)
            joined = "\n".join(added)
            self.assertRegex(joined, r"pass_last = std::max\(pass_last, t->last_value\);[^\n]*\n {8}t->last_value = "
                                     r"std::max\(t->last_value, rec_fence\);", name)
            self.assertTrue(any(re.search(r"compact\.value = (pass_fence|std::max\(rec_fence, pass_last\))", l) for l in added), name)
            if name == "v4":
                self.assertIn("    const uint64_t pass_fence = std::max(rec_fence, pass_last);", added)

    def test_stamps_take_the_fence(self):
        want = ["bc_last_value = ", "from->last_value = std::max(from->last_value, ", "DrawnBatch batch{rec_fence",
                "f.t->last_value = std::max(f.t->last_value, ", "tex->last_value = rec_fence;",
                "f.t->last_value = std::max({f.t->last_value, rec_value + 1, rec_fence});",
                "Dead d{std::max(rec_value + 1, rec_fence)", "a.fence <= completed_value", "x.fence <= completed_value",
                "it->fence <= completed && it->value != rec_value"]
        v4_only = ["img->last_value = std::max({img->last_value, tex.last_value, fence_held(late_free.images)})",
                   "img.last_value = std::max(img.last_value, fence_held(late_free.images));",
                   "Dead d{std::max(t.last_value, fence_held(late_free.images))", "Retiring r{rec_fence",
                   "tex->last_value = std::max(tex->last_value, fence_held(late_free.images));"]
        for name, text in self.both():
            part = file_part(text, "gpu/vk/vk_texture.cpp")
            added = "\n".join(lines(part, "+"))
            for w in want + (v4_only if name == "v4" else []):
                self.assertIn(w, added, f"{name}: {w}")
            # every removed line that stamped plain rec_value as "free after" is gone; none added back
            for l in lines(part, "+"):
                c = code(l)
                self.assertNotRegex(c, r"last_value = rec_value;|last_value, rec_value\)|Dead d\{rec_value|batch\{rec_value|"
                                       r"Retiring r\{rec_value|bc_last_value = rec_value", f"{name}: {l}")

    def test_identity_tests_untouched(self):
        for name, text in self.both():
            part = file_part(text, "gpu/vk/vk_texture.cpp")
            removed = "\n".join(lines(part, "-"))
            for ident in ("a.value == rec_value", "gpu_draw_value", "gpu_wrote", "epoch++"):
                self.assertNotIn(ident, removed, f"{name}: {ident}")
            # (the arenas' own: still on value)
            self.assertIn("a.value = rec_value, a.fence = ", "\n".join(lines(part, "+")), name)

    def test_no_wait_lock_or_vulkan_call(self):
        for name, text in self.both():
            for l in lines(body(text), "+"):
                c = code(l)
                self.assertNotRegex(c, r"\bvk[A-Z]\w*\(", f"{name}: {l}")
                self.assertNotRegex(c, r"(?i)wait|mutex|lock_guard|unique_lock|sleep|condition_variable|\.lock\(", f"{name}: {l}")

    def test_report_line_relaxed(self):
        header = "\n".join(lines(file_part(self.v4, "gpu/vk/free_fence.h"), "+"))
        for call in re.findall(r"\.(?:load|store|fetch_add|exchange)\([^;]*", header):
            self.assertIn("memory_order_relaxed", call, call)
        mem = "\n".join(lines(file_part(self.v4, "gpu/vk/vk_memory.cpp"), "+"))
        self.assertIn('late_free_line(t, sizeof t, "vk: device lost: memory:", late_free_read());', mem)
        ctx = file_part(self.v4, "gpu/vk/vk_memory.cpp")
        self.assertLess(ctx.index("lost_memory_line(s, sizeof s, m);"), ctx.index("late_free_line(t"))
        rep = "\n".join(lines(file_part(self.v4, "gpu/vk/vk_replay.cpp"), "+"))
        self.assertIn('"vk: memory fences:"', rep)   # (in play: not a 'device lost' line the report tools would take for the loss)
        self.assertIn("late_told.exchange(lf.late, std::memory_order_relaxed) != lf.late", rep)

    def test_line_format(self):
        cxx = next((c for c in ("c++", "g++", "clang++") if shutil.which(c)), None)
        if not cxx:
            self.skipTest("no C++ compiler")
        for name, text in self.both():
            with tempfile.TemporaryDirectory() as d:
                with open(os.path.join(d, "free_fence.h"), "w", encoding="utf-8") as f:
                    f.write("\n".join(lines(file_part(text, "gpu/vk/free_fence.h"), "+")) + "\n")
                src, exe = os.path.join(d, "t.cpp"), os.path.join(d, "t.exe")
                with open(src, "w", encoding="utf-8") as f:
                    f.write(HARNESS)
                cmd = [cxx, "-std=c++17", "-Wall", "-Wextra", "-Wformat", "-Werror", "-I", d, "-o", exe, src]
                if name == "v4":
                    cmd.insert(1, "-DLATE_LINE")
                subprocess.run(cmd, check=True)
                r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, f"{name}: {r.stderr}")
            self.assertEqual(r.stdout.splitlines(), [LATE_LINE] if name == "v4" else [])


if __name__ == "__main__":
    unittest.main()
