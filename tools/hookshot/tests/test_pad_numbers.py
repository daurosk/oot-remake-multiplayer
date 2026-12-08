"""Tests for hookshot/patches 0050 (host/pad_numbers.h): one pad numbering shared by the games on one PC.

Player report (0.12.0, local co-op): both controllers plugged in, only one detected. Each game numbered its pads
itself, in the order it opened them; a game started after the pads were plugged in opens them in SDL's list order, so
game 1's pad 1 and game 2's pad 2 could be the same controller. The test takes host/pad_numbers.h out of the patch and,
where a C compiler is found, runs it in a small harness: two games opening the same two pads in opposite orders get
the same numbers; a pad that goes and comes back keeps its number; a new pad takes the lowest free one; a crashed
game's pads are let go; a number this game gave alone is never given twice.

    python tools/hookshot/tests/test_pad_numbers.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches")
HEADER = "host/pad_numbers.h"


PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")


def patch_text(folder=PATCHES, prefix="0050-"):
    name = next(n for n in sorted(os.listdir(folder)) if n.startswith(prefix))
    with open(os.path.join(folder, name), encoding="utf-8") as f:
        return name, f.read()


def v4_patch_text():
    """patches-v4 0029 (design-longshot4-p4 G3): v3 0015 0016 0050 0047 re-based on Longshot v4"""
    return patch_text(PATCHES_V4, "0029-")


def new_file(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    part = part if end < 0 else part[:end]
    body = part[part.index("\n@@ ") + 1:]
    lines = body.split("\n")[1:]
    return "\n".join(line[1:] for line in lines if line.startswith("+")) + "\n"


HARNESS = r"""
#include <stdio.h>
#include "pad_numbers.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static uint32_t dead_pid;
static int alive(uint32_t pid) { return pid != dead_pid; }
static int used_n;   /* a number this game gave alone */
static int in_use(int n, void *u) { (void)u; return n == used_n; }
int main(void) {
    static HosPadNumbers t;
    CHECK(hos_pad_numbers_ready(&t) == 0);
    const uint64_t A = 11, B = 22, C = 33;
    /* game 1 (pid 100): A plugged in, then B */
    const int g1 = hos_pad_numbers_join(&t, 100, alive);
    CHECK(g1 == 0);
    CHECK(hos_pad_numbers_take(&t, g1, A, in_use, NULL) == 1);
    CHECK(hos_pad_numbers_take(&t, g1, B, in_use, NULL) == 2);
    /* game 2 (pid 200) starts after: SDL lists B first */
    const int g2 = hos_pad_numbers_join(&t, 200, alive);
    CHECK(g2 == 1);
    CHECK(hos_pad_numbers_join(&t, 200, alive) == g2);
    CHECK(hos_pad_numbers_take(&t, g2, B, in_use, NULL) == 2);
    CHECK(hos_pad_numbers_take(&t, g2, A, in_use, NULL) == 1);
    /* B goes away from both and comes back: still 2 */
    hos_pad_numbers_drop(&t, g1, B);
    hos_pad_numbers_drop(&t, g2, B);
    CHECK(hos_pad_numbers_take(&t, g2, B, in_use, NULL) == 2);
    CHECK(hos_pad_numbers_take(&t, g1, B, in_use, NULL) == 2);
    /* a third pad: 3 */
    CHECK(hos_pad_numbers_take(&t, g1, C, in_use, NULL) == 3);
    /* B gone everywhere, a new pad D takes 2 (the lowest none has open); B back gets the lowest free then */
    hos_pad_numbers_drop(&t, g1, B);
    hos_pad_numbers_drop(&t, g2, B);
    const uint64_t D = 44;
    CHECK(hos_pad_numbers_take(&t, g1, D, in_use, NULL) == 2);
    CHECK(hos_pad_numbers_take(&t, g1, B, in_use, NULL) == 4);
    /* game 1 crashes (no drops): game 3 joining clears its bits; A is still open in game 2 (1), C is free (3) */
    dead_pid = 100;
    const int g3 = hos_pad_numbers_join(&t, 300, alive);
    CHECK(g3 == 0);
    CHECK(hos_pad_numbers_take(&t, g3, A, in_use, NULL) == 1);
    CHECK(hos_pad_numbers_take(&t, g3, C, in_use, NULL) == 3);
    /* a number the game gave alone is skipped */
    used_n = 2;
    CHECK(hos_pad_numbers_take(&t, g3, 55, in_use, NULL) == 4);   /* (1 and 3 open, 2 in use alone) */
    used_n = 0;
    /* no key, a bad slot: 0 (the caller numbers alone) */
    CHECK(hos_pad_numbers_take(&t, g3, 0, in_use, NULL) == 0);
    CHECK(hos_pad_numbers_take(&t, -1, A, in_use, NULL) == 0);
    /* another layout's table is not used */
    HosPadNumbers other = {0};
    other.magic = 1;
    CHECK(hos_pad_numbers_ready(&other) < 0);
    /* every number open: 0 */
    static HosPadNumbers full;
    hos_pad_numbers_ready(&full);
    for (int k = 1; k <= HOS_PAD_NUMBERS_TOP; k++) CHECK(hos_pad_numbers_take(&full, 0, 1000 + k, NULL, NULL) == k);
    CHECK(hos_pad_numbers_take(&full, 0, 2000, NULL, NULL) == 0);
    /* keys: the same text gives the same key, never 0 */
    uint64_t k1 = hos_pad_key_end(hos_pad_key_add(hos_pad_key_start(), "x", 1));
    uint64_t k2 = hos_pad_key_end(hos_pad_key_add(hos_pad_key_start(), "x", 1));
    CHECK(k1 == k2 && k1 != 0);
    /* vectors the kit launcher's copy checks too (tools/release/kit/scripts/local-pads.ps1, local_coop_test.ps1 phase 3):
       FNV-1a 64 from this header's start value (1469598103934665603, not FNV's usual 14695981039346656037: the keys
       stay as every game already makes them), and a pad key = "path" + its SDL path + twins (an int, 0) */
    CHECK(hos_pad_key_add(hos_pad_key_start(), "a", 1) == 0x44bd8ad473cd9906ull);
    CHECK(hos_pad_key_add(hos_pad_key_start(), "foobar", 6) == 0x88fad7c0a8ff07f2ull);
    {
        int twins = 0;
        uint64_t h = hos_pad_key_add(hos_pad_key_add(hos_pad_key_start(), "path", 4), "abc", 3);
        CHECK(hos_pad_key_end(hos_pad_key_add(h, &twins, sizeof twins)) == 0xa37e62cac8a7390cull);
    }
    CHECK(sizeof(HosPadNumbers) == 648);   /* (the launcher's byte[] copy: local-pads.ps1 KitLocalPadTable.Size) */
    if (!fails) printf("pad_numbers: ok\n");
    return fails != 0;
}
"""


def compiler():
    for cc in ("cc", "gcc", "clang"):
        found = shutil.which(cc)
        if found:
            return found
    llvm = r"C:\Program Files\LLVM\bin\clang.exe"
    return llvm if os.path.exists(llvm) else None


class PadNumbers(unittest.TestCase):
    def test_header_in_patch(self):
        _, text = patch_text()
        header = new_file(text, HEADER)
        self.assertIn("hos_pad_numbers_take", header)
        self.assertIn("pad_number_take(slot)", text)   # (pad_sdl.c numbers each pad through it)
        self.assertIn("pad_number_drop(i)", text)      # (and lets it go when the pad goes)

    def test_v4_header_is_v3s(self):
        # (patch-v4 0029 carries pad_numbers.h as it is: one table layout for every game on the PC)
        _, v3 = patch_text()
        _, v4 = v4_patch_text()
        self.assertEqual(new_file(v4, HEADER), new_file(v3, HEADER))
        self.assertIn("pad_number_take(slot)", v4)
        self.assertIn("pad_number_drop(i)", v4)
        # (the module's functions are host_sym rows on v4, not exe exports: design-longshot4-p4 R1)
        for name in ("hos_coop_input_select", "hos_coop_input_pad_name", "hos_coop_pad_info", "hos_coop_pad_read",
                     "hos_coop_pad_take"):
            row = r'^\+\s*\{"%s", \(void \*\)%s\},' % (name, name)
            self.assertRegex(v4, re.compile(row, re.M), "host_sym row " + name)
        self.assertNotIn("dllexport", "\n".join(l for l in v4.split("\n") if l.startswith("+")))

    def test_harness(self):
        self._harness(patch_text()[1])

    def test_harness_v4(self):
        self._harness(v4_patch_text()[1])

    def _harness(self, text):
        cc = compiler()
        if not cc:
            self.skipTest("no C compiler")
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "pad_numbers.h"), "w", encoding="utf-8") as f:
                f.write(new_file(text, HEADER))
            src = os.path.join(tmp, "t.c")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS)
            exe = os.path.join(tmp, "t.exe" if os.name == "nt" else "t")
            r = subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-I", tmp, src, "-o", exe],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("pad_numbers: ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
