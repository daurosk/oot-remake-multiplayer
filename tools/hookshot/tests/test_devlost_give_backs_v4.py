"""Tests for hookshot/patches-v4 0094 (fix-devlost-w5700-over-share-r2-0152; reports/rca-devlost-w5700-over-share-0152.md, rows
2147, 1542, 1716: 'device lost', 'read invalid', the cause not found). The device-lost report gets three more lines, with no
switch: each heap as the driver gives it, the last give-backs of memory with their age, the sparse mirrors' blocks
(gpu/vk/give_back.h); and with RX_VK_FAULT_MAP=1 a faulting address in a sparse mirror says its block's state (fault_map.h).

On the patch's text: renderer files only, no lock and no device call at the loss, the binds' 'done' never read there, every
give-back site calls the ring, nothing the renderer does is changed (no line taken away but those listed), no new extension.
Compiled from the patch with a C++ compiler when there is one: the ring's wrap at 16, the newest 8 first, their ages, the kinds
past them, one entry a recording, three heaps, the sparse line, the four block states and a held table.

    python tools/hookshot/tests/test_devlost_give_backs_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0094-coop-v4-devlost-give-backs.patch")
FAULT_MAP = os.path.join(REPO, "hookshot", "patches-v4", "0086-coop-v4-fault-map.patch")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


def file_part(text, name):
    parts = re.split(r"^(?=diff --git )", text[text.index("diff --git"):], flags=re.M)
    return next(p for p in parts if p.startswith(f"diff --git a/{name} "))


def lines(text, sign):
    return [l[1:] for l in text.split("\n") if l.startswith(sign) and not l.startswith(sign * 3)]


def code(line):
    return line.split("//", 1)[0]


def hunks(text, name):
    """each hunk of the file: (the function its header names, its lines with their sign)"""
    out = []
    for h in re.split(r"^(?=@@ )", file_part(text, name), flags=re.M)[1:]:
        head, _, rest = h.partition("\n")
        out.append((head.split("@@", 2)[2].strip(), rest))
    return out


def new_file(text, name):
    return "\n".join(lines(file_part(text, name), "+")) + "\n"


def patched(old, part):
    """old with that file's hunks applied (their context checked)"""
    src, out, at = old.split("\n"), [], 0
    for m in re.finditer(r"^@@ -(\d+)(?:,(\d+))? \+\d+(?:,\d+)? @@.*\n((?:[ +\-\\].*\n?|\n)*)", part, re.M):
        start = int(m.group(1)) - 1
        out += src[at:start]
        at = start
        for l in m.group(3).split("\n"):
            if l.startswith("+"):
                out.append(l[1:])
            elif l.startswith("-") or l.startswith(" "):
                assert src[at] == l[1:], (src[at], l)
                if l[0] == " ":
                    out.append(src[at])
                at += 1
    return "\n".join(out + src[at:])


HARNESS = r"""
#include "give_back.h"
#include "fault_map.h"
#include <cstring>
#include <thread>
using namespace give_back;
int main() {
    char s[1000];
    const auto say = [&] { puts(s); };
    Heaps h;
    heaps_line(s, sizeof s, h), say();
    h.see(0, true, 3197ull << 20, 3197ull << 20, 8176ull << 20, true);
    h.see(1, false, 900ull << 20, 15000ull << 20, 16000ull << 20, true);
    h.see(2, true, 10ull << 20, 200ull << 20, 256ull << 20, true);
    heaps_line(s, sizeof s, h), say();
    h.see(2, true, 10ull << 20, 200ull << 20, 256ull << 20, false);
    heaps_line(s, sizeof s, h), say();
    Ring r;
    ring_line(s, sizeof s, 5000, r), say();
    r.note(compaction, 64ull << 20, 7, 1000);
    r.note(target_pool, 1, 8, 1100);
    r.note(target_pool, 3ull << 20, 8, 1200);       // (the same recording: one entry)
    ring_line(s, sizeof s, 5000, r), say();
    for (int i = 0; i < 20; i++) r.note(i % 2 ? eviction : sparse_unbind, (uint64_t)(i + 1) << 20, 100 + i, 2000 + i * 10);
    ring_line(s, sizeof s, 5000, r), say();
    int kept = 0;
    for (auto& w : r.word) kept += kind_of(w.load()) != none && kind_of(w.load()) != compaction && kind_of(w.load()) != target_pool;
    printf("ring holds %d of the 20, next %llu\n", kept, (unsigned long long)r.next.load());
    Ring wrap;   // (the time's low 32 bits turn over between the give-back and the loss)
    wrap.note(staging, 1ull << 20, 1, (1ll << 32) - 10);
    ring_line(s, sizeof s, (1ll << 32) + 15, wrap), say();
    Ring big;
    for (int i = 0; i < 16; i++) big.note((Kind)(1 + i % 12), ~0ull >> 12, ~0ull - i, 1);
    ring_line(s, sizeof s, 1ll << 31, big);
    printf("longest %s\n", strlen(s) < 900 ? "fits" : "too long");
    char tiny[40];
    ring_line(tiny, sizeof tiny, 1ll << 31, big);
    printf("cut %zu\n", strlen(tiny));
    Sparse p;
    Ring pr;
    sparse_line(s, sizeof s, 5000, p, pr), say();
    p.released = 6680, p.regrown = 5794, p.unbinds = 6000;
    p.submission(500, 498, 12);
    p.submission(501, UINT64_MAX, 99);   // (a lost device's counter)
    p.submission(501, 0, 99);            // (or none read)
    pr.note(sparse_release, 1, 1, 4000), pr.note(sparse_regrow, 1, 2, 4500);
    sparse_line(s, sizeof s, 5000, p, pr), say();
    released(2, 128 << 10), regrown(1, 64 << 10), unbound(2, 128 << 10);
    printf("counts %llu %llu %llu, ring %llu\n", (unsigned long long)sparse.released.load(), (unsigned long long)sparse.regrown.load(),
           (unsigned long long)sparse.unbinds.load(), (unsigned long long)ring.next.load());
    printf("images %s, %s, %s\n", name(image_kind("target pool")), name(image_kind("textures")), name(image_kind(nullptr)));
    fault_map::Mirrors m;
    const uint8_t has[5] = {1, 0, 1, 0, 1};
    m.made(77, 0x100000, 5 * 0x10000, 0x10000, has, 5);
    const auto block = [&](uint64_t a) { m.say(s, sizeof s, a, 5000); printf("[%s]\n", s); };
    block(0x100010), block(0x110000);
    m.set(77, 2, false, 4000), block(0x120000);
    m.unbound(77, 2, 4100), block(0x120000);
    m.set(77, 3, true, 4900), block(0x13ffff);
    block(0x150000), block(0xfffff);
    m.set(77, 9, true, 1), m.set(78, 0, true, 1), m.unbound(78, 0, 1);   // (no such block, no such mirror)
    m.emptied(77, 4950), block(0x140000), block(0x120000), block(0x110000);
    m.gone(77), block(0x100010);
    return 0;
}
"""

EXPECTED = [
    "vk: device lost: heaps: not read yet",
    "vk: device lost: heaps: heap 0 device-local used 3197 MB, driver allowance 3197 MB of 8176 MB; heap 1 system used 900 MB, "
    "driver allowance 15000 MB of 16000 MB; heap 2 device-local used 10 MB, driver allowance 200 MB of 256 MB",
    "vk: device lost: heaps: heap 0 device-local used 3197 MB, driver allowance 3197 MB of 8176 MB; heap 1 system used 900 MB, "
    "driver allowance 15000 MB of 16000 MB; heap 2 device-local used 10 MB, driver allowance 200 MB of 256 MB (no budget from the "
    "driver: estimates)",
    "vk: device lost: give-backs: none",
    "vk: device lost: give-backs: target pool 4 MB 3800 ms ago (recording 8); compaction 64 MB 4000 ms ago (recording 7)",
    "vk: device lost: give-backs: " + "; ".join(
        f"{'eviction' if i % 2 else 'sparse unbind'} {i + 1} MB {3000 - i * 10} ms ago (recording {100 + i})" for i in range(19, 11, -1))
    + "; before those: compaction 4000 ms ago, target pool 3800 ms ago",
    "ring holds 16 of the 20, next 22",
    "vk: device lost: give-backs: staging 1 MB 25 ms ago (recording 1)",
    "longest fits",
    "cut 39",
    "vk: device lost: sparse: released 0, regrown 0, unbinds 0; binds signalled 0, done 0 at the last submission; blocks waiting 0; "
    "last release never, last regrow never, last unbind never",
    "vk: device lost: sparse: released 6680, regrown 5794, unbinds 6000; binds signalled 500, done 498 at the last submission; "
    "blocks waiting 12; last release 1000 ms ago, last regrow 500 ms ago, last unbind never",
    "counts 2 1 2, ring 3",
    "images target pool, eviction, eviction",
    "[; in a sparse mirror, block 0 of 5: has memory]",
    "[; in a sparse mirror, block 1 of 5: no memory (guest pages)]",
    "[; in a sparse mirror, block 2 of 5: given back 1000 ms ago, still bound]",
    "[; in a sparse mirror, block 2 of 5: given back 1000 ms ago, unbound 900 ms ago]",
    "[; in a sparse mirror, block 3 of 5: given memory 100 ms ago]",
    "[]",
    "[]",
    "[; in a sparse mirror, block 4 of 5: given back 50 ms ago, unbound 50 ms ago]",
    "[; in a sparse mirror, block 2 of 5: given back 1000 ms ago, unbound 900 ms ago]",
    "[; in a sparse mirror, block 1 of 5: no memory (guest pages)]",
    "[]",
]

# (file, the function, what it calls)
SITES = [
    ("gpu/vk/vk_texture.cpp", "compact_step", "give_back::note(give_back::compaction, freed);"),
    ("gpu/vk/vk_texture.cpp", "compact_step", "give_back::note(give_back::compaction, freed_now);"),
    ("gpu/vk/vk_texture.cpp", "texture_frame", "give_back::note(give_back::staging, it->size);"),
    ("gpu/vk/vk_vma.cpp", "reap", "give_back::note(give_back::image_kind(r.site),"),   # (target pool, eviction)
    ("gpu/vk/vk_vma.cpp", "cap_arena_give_back", "give_back::note(give_back::capture_arena, freed);"),
    ("gpu/vk/vk_memory.cpp", "cap_free_trim", "give_back::note(give_back::capture_arena, trimmed);"),
    ("gpu/vk/vk_memory.cpp", "destroy_import", "give_back::note(give_back::imports, p.hi - p.lo);"),
    ("gpu/vk/vk_memory.cpp", "reap_mirrors", "give_back::note(give_back::mirror_idle, allocation_size("),
    ("gpu/vk/vk_memory.cpp", "mirrors_trim", "give_back::note(give_back::mirror_trim, size - kept);"),
    ("gpu/vk/vk_memory.cpp", "shadows_reap", "give_back::note(give_back::shadows, bytes);"),
    ("gpu/vk/vk_memory.cpp", "sparse_grow_all", "give_back::regrown(grown_n, grown_bytes);"),
    ("gpu/vk/vk_memory.cpp", "sparse_release", "give_back::released(released, released * b);"),
    ("gpu/vk/vk_memory.cpp", "sparse_reap", "give_back::unbound(unbind_n, unbind_bytes);"),
    ("gpu/vk/vk_memory.cpp", "sparse_reap", "give_back::unbound(kept_n,"),
    ("gpu/vk/vk_memory.cpp", "sparse_reap", "give_back::note(give_back::mirror_idle, d.blocks.size()"),
    ("gpu/vk/vk_memory.cpp", "sparse_reap", "give_back::sparse.submission("),
]


class GiveBacksV4(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = read(PATCH)
        cls.header = new_file(cls.text, "gpu/vk/give_back.h")

    def test_renderer_files_only(self):
        self.assertEqual(sorted(re.findall(r"^diff --git a/(\S+) b/", self.text, re.M)), [
            "gpu/vk/fault_map.h", "gpu/vk/give_back.h", "gpu/vk/vk_draw.cpp", "gpu/vk/vk_memory.cpp", "gpu/vk/vk_texture.cpp",
            "gpu/vk/vk_vma.cpp"])
        self.assertIn("Base: Longshot v4.3.0 (19d540587) + patches-v4 0001-0093.", self.text)

    def test_every_site_calls_the_ring(self):
        for name, func, call in SITES:
            with self.subTest(func=func, call=call):
                at = [h for h in hunks(self.text, name) if call in "\n".join(code(l) for l in lines(h[1], "+"))]
                self.assertTrue(at, "no such call")
                self.assertTrue(any(re.search(rf"\b{func}\(", head + "\n" + rest) for head, rest in at), [h[0] for h in at])

    def test_nothing_the_renderer_does_changes(self):
        # (every line taken away comes back with more on it: a declaration, a count, the report's own print)
        gone = [l.strip() for l in lines(self.text[self.text.index("diff --git"):], "-")]
        self.assertEqual(sorted(code(l).strip() for l in gone), sorted([
            "uint64_t grown_n = 0;", "grown_n += g.blocks.size();", 'logf("%s", s);']))
        added = "\n".join(code(l) for l in lines(self.text[self.text.index("diff --git"):], "+"))
        for word in ("EXTENSION_NAME", "VkDeviceCreateInfo", "getenv", "env_on", "vkQueue", "vkCmd", "vkAllocate", "vkFree", "vkDestroy",
                     "sparse_keep", "MIRROR_SPARSE"):
            self.assertNotIn(word, added)

    def test_no_lock_nor_device_at_the_loss(self):
        h = "\n".join(code(l) for l in self.header.split("\n"))
        self.assertNotRegex(re.sub(r'"[^"]*"', "", h), r"mutex|_lock\b|\block\(|lock_guard|memory_order_(?!relaxed)|\bvk|sparse_tl")
        self.assertNotRegex(h, r"\.(?:load|store|fetch_\w+)\((?![^;]*memory_order_relaxed)")
        report = next(rest for head, rest in hunks(self.text, "gpu/vk/vk_memory.cpp") if "heaps_line" in rest)
        report = "\n".join(code(l) for l in lines(report, "+"))
        for word in ("sparse_tl", "vkGet", "pools_mu", "submission("):
            self.assertNotIn(word, report)
        for line in ("heaps_line(", "ring_line(", "sparse_line("):
            self.assertEqual(report.count(line), 1)

    def test_heaps_raw(self):
        # (before the bounds of our own: the look comes ahead of the loop that has test_vram_bytes and past_allowance)
        rest = next(rest for _, rest in hunks(self.text, "gpu/vk/vk_vma.cpp") if "heaps.see(" in rest)
        see = "\n".join(lines(rest, "+"))
        self.assertIn("b[h].usage, b[h].budget,", see)
        self.assertNotIn("test_vram_bytes", see)
        self.assertLess(rest.index("heaps.see("), rest.index("u += b[h].usage"))

    def test_block_states_with_the_map_on_only(self):
        for name in ("gpu/vk/vk_memory.cpp", "gpu/vk/vk_vma.cpp"):
            for _, rest in hunks(self.text, name):
                new = [code(l) for l in lines(rest, "+")]
                if any("fault_map::mirrors()" in l for l in new):
                    self.assertRegex(rest, r"fault_map::on\.load|if \(mapped\)|unbound_blocks", rest)
        self.assertIn("std::try_to_lock", new_file(self.text, "gpu/vk/fault_map.h"))

    @unittest.skipUnless(shutil.which("g++") or shutil.which("clang++"), "no C++ compiler")
    def test_lines(self):
        fault_map = patched(new_file(read(FAULT_MAP), "gpu/vk/fault_map.h"), file_part(self.text, "gpu/vk/fault_map.h"))
        with tempfile.TemporaryDirectory() as td:
            for name, body in (("give_back.h", self.header), ("fault_map.h", fault_map), ("t.cpp", HARNESS)):
                with open(os.path.join(td, name), "w", encoding="utf-8") as f:
                    f.write(body)
            exe = os.path.join(td, "t.exe")
            subprocess.run([shutil.which("g++") or shutil.which("clang++"), "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pthread",
                            os.path.join(td, "t.cpp"), "-o", exe], check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.splitlines()
        self.maxDiff = None
        self.assertEqual(out, EXPECTED)


if __name__ == "__main__":
    unittest.main()
