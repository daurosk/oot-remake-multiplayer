"""Tests for hookshot/patches 0088 (nx2/coop_save_picture_guard.py): the guard that sends a save slot's picture with no
decode heap ([picture+0x240] 0: the save screen's heap had no room when main+0x33cb610 made it) to the game's own
no-picture path main+0x33cd3bc, instead of the JPEG decode main+0x9ca090 that then reads guest 0 on a ModuleSystemWorker
thread (row 651).

The test takes the new file out of the patch and runs it alone (no Longshot source, no game): the install rules with a
made-up image and lifter, the checked words decoded (the two game branches to the no-picture path, the decode call, the
unchecked store of the heap), and, where a C compiler is found, the guard's C in a small harness: no heap -> the
no-picture label and one log line (at most 8), a heap -> on to the decode.

    python tools/hookshot/tests/test_save_picture_guard.py
"""
import os
import shutil
import subprocess
import tempfile
import types
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches")
FILE = "nx2/coop_save_picture_guard.py"


def patch_text():
    name = next(n for n in sorted(os.listdir(PATCHES)) if n.startswith("0088-"))
    with open(os.path.join(PATCHES, name), encoding="utf-8") as f:
        return name, f.read()


def new_file(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    part = part if end < 0 else part[:end]
    body = part[part.index("\n@@ ") + 1:]
    lines = body.split("\n")[1:]
    return "\n".join(line[1:] for line in lines if line.startswith("+")) + "\n"


def load():
    name, text = patch_text()
    mod = types.ModuleType("coop_save_picture_guard")
    exec(compile(new_file(text, FILE), name, "exec"), mod.__dict__)
    return mod


class Img:
    def __init__(self, words):
        self.words = dict(words)

    def word(self, pc):
        return self.words[pc]


class Lifter:
    def __init__(self):
        self.unless = {}


def image_of(g):
    return Img({g.MAIN + off: w for off, w in g.WORDS})


class InstallTest(unittest.TestCase):
    def setUp(self):
        self.g = load()

    def test_goes_in_before_the_heap_load(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 1)
        self.assertEqual(list(lifter.unless), [self.g.MAIN + 0x33cd260])
        cond, text = lifter.unless[self.g.MAIN + 0x33cd260]
        self.assertEqual(cond, "recomp_load64(c, c->x[19] + 0x240ULL) == 0")
        self.assertIn("goto L_833ed3bc;", text)

    def test_another_guard_there_is_kept(self):
        lifter = Lifter()
        lifter.unless[self.g.MAIN + self.g.SITE] = ("0", "/* other */")
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 0)
        self.assertEqual(lifter.unless[self.g.MAIN + self.g.SITE], ("0", "/* other */"))

    def test_other_build_left_out(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), "0" * 40), 0)
        self.assertEqual(lifter.unless, {})

    def test_any_word_differing_leaves_it_out(self):
        for off, w in self.g.WORDS:
            img = image_of(self.g)
            img.words[self.g.MAIN + off] = w ^ 1
            lifter = Lifter()
            self.assertEqual(self.g.install(lifter, img, self.g.BUILD_ID), 0, hex(off))
            self.assertEqual(lifter.unless, {})

    def test_unreadable_word_leaves_it_out(self):
        img = image_of(self.g)
        del img.words[self.g.MAIN + self.g.SITE]
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, img, self.g.BUILD_ID), 0)


def branch26(pc, w):
    imm = w & 0x3FFFFFF
    if imm & 0x2000000:
        imm -= 0x4000000
    return pc + imm * 4


def imm19_target(pc, w):
    imm = (w >> 5) & 0x7FFFF
    if imm & 0x40000:
        imm -= 0x80000
    return pc + imm * 4


def imm14_target(pc, w):
    imm = (w >> 5) & 0x3FFF
    if imm & 0x2000:
        imm -= 0x4000
    return pc + imm * 4


def ldr_x(w):
    """(rt, rn, byte offset) of an ldr x, [xn, #imm]; None for another word."""
    if w & 0xFFC00000 != 0xF9400000:
        return None
    return w & 0x1F, (w >> 5) & 0x1F, ((w >> 10) & 0xFFF) * 8


class WordsTest(unittest.TestCase):
    """The checked words say what the docstring says (decoded here, not trusted)."""

    def setUp(self):
        self.g = load()
        self.w = dict(self.g.WORDS)

    def test_site_loads_the_decode_heap_from_x19(self):
        self.assertEqual(ldr_x(self.w[self.g.SITE]), (1, 19, self.g.HEAP))

    def test_both_game_branches_go_to_the_no_picture_path(self):
        tbz = self.w[0x33cd254]
        self.assertEqual(tbz & 0x7F000000, 0x36000000)            # tbz
        self.assertEqual(imm14_target(0x33cd254, tbz), self.g.NO_PICTURE)
        cbz = self.w[0x33cd25c]
        self.assertEqual(cbz & 0x7F000000, 0x34000000)            # cbz
        self.assertEqual(cbz & 0x1F, 2)                           # x2: the picture data
        self.assertEqual(imm19_target(0x33cd25c, cbz), self.g.NO_PICTURE)
        self.assertEqual(ldr_x(self.w[0x33cd258]), (2, 19, 0x250))

    def test_decode_call_is_the_jpeg_decoder(self):
        bl = self.w[0x33cd278]
        self.assertEqual(bl >> 26, 0x25)                          # bl
        self.assertEqual(branch26(0x33cd278, bl), 0x9ca090)       # row 651's lr 0x809ea5a0 is inside it

    def test_no_picture_path_reads_x19(self):
        self.assertEqual(ldr_x(self.w[self.g.NO_PICTURE]), (0, 19, 0x48))

    def test_heap_store_is_unchecked_x0(self):
        w = self.w[0x33cb808]
        self.assertEqual(w & 0xFFC00000, 0xF9000000)              # str x
        self.assertEqual((w & 0x1F, (w >> 5) & 0x1F, ((w >> 10) & 0xFFF) * 8), (0, 19, self.g.HEAP))


class HooksTest(unittest.TestCase):
    def test_coop_hooks_installs_it_after_the_charsel_screens(self):
        _, text = patch_text()
        self.assertIn("     coop_charsel_screens_free.install(lifter, img, build_id)\n"
                      "+    import coop_save_picture_guard", text)
        self.assertIn("+    coop_save_picture_guard.install(lifter, img, build_id)\n", text)


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x4000];
static uint64_t recomp_load64(Ctx *c, uint64_t a) { uint64_t v; (void)c; memcpy(&v, mem + (uint32_t)a, 8); return v; }
static int logged;
static unsigned long long seen;
void hos_log(const char *fmt, ...);
static int run(Ctx *c) {
    if (%s) { %s } else { c->x[1] = recomp_load64(c, c->x[19] + 0x240); }
    return 0;
L_833ed3bc:;
    return 1;
}
static void put(uint32_t a, uint64_t v) { memcpy(mem + a, &v, 8); }
void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    seen = va_arg(ap, unsigned long long);
    va_end(ap); (void)fmt; logged++;
}
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[19] = 0x1000; put(0x1240, 0);
    int none = run(&c);
    int s1 = logged;
    c.x[19] = 0x2000; put(0x2240, 0x3000);
    int made = run(&c);
    int s2 = logged;
    for (int i = 0; i < 10; i++) { c.x[19] = 0x1000; run(&c); }
    printf("%%d %%d %%d %%d %%d %%llx %%llx\n", none, s1, made, s2, logged, seen, (unsigned long long)c.x[1]);
    return 0;
}
"""


def compiler():
    for cc in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if cc and shutil.which(cc):
            return shutil.which(cc)
    return None


@unittest.skipUnless(compiler(), "no C compiler")
class GuardCTest(unittest.TestCase):
    def test_no_heap_takes_the_no_picture_path(self):
        g = load()
        lifter = Lifter()
        g.install(lifter, image_of(g), g.BUILD_ID)
        cond, text = lifter.unless[g.MAIN + g.SITE]
        d = tempfile.mkdtemp(prefix="save_picture_guard_")
        try:
            src = os.path.join(d, "t.c")
            exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS % (cond, text))
            subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split()
        finally:
            shutil.rmtree(d, ignore_errors=True)
        # no heap -> label, 1 line; a heap -> the decode's load, no line; 10 more -> capped at 8 lines in all
        self.assertEqual(out[:5], ["1", "1", "0", "1", "8"])
        self.assertEqual(out[5:], ["1000", "3000"])


if __name__ == "__main__":
    unittest.main()
