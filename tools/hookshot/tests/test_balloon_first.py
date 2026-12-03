"""Tests for hookshot/patches 0069 (nx2/coop_balloon_first.py): a speech bubble's part is moved to its speaker and
scaled on the frame the balloon step opens it, not drawn one frame at its last place (the middle of the canvas for a
part never used: the owner's "text just appears in the middle of the screen really enlarged", npc-text-0130).

The test takes the new file out of the patch and runs it alone (no Longshot source, no game): the install rules with a
made-up image and lifter, the checked words decoded (the cbz, the calls, the two identical ldp), and, where a C compiler
is found, the step's few instructions around the sites in a small harness built the way the lifter emits them (the
site's C right after its instruction, the cbz reading c->x[9], labels at branch targets): a closed part is now moved and
scaled and still takes the closed path; an open part runs as before. Without the sites a closed part is not moved
(the harness's "shipped" run) - the failing case the patch fixes.

    python tools/hookshot/tests/test_balloon_first.py
"""
import os
import shutil
import subprocess
import tempfile
import types
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches")
FILE = "nx2/coop_balloon_first.py"


def patch_text():
    name = next(n for n in sorted(os.listdir(PATCHES)) if n.startswith("0069-"))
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
    mod = types.ModuleType("coop_balloon_first")
    exec(compile(new_file(text, FILE), name, "exec"), mod.__dict__)
    return mod


class Img:
    def __init__(self, words):
        self.words = dict(words)

    def word(self, pc):
        return self.words[pc]


class Lifter:
    def __init__(self):
        self.after = {}


def image_of(g):
    return Img({g.MAIN + off: w for off, w in g.WORDS})


class InstallTest(unittest.TestCase):
    def setUp(self):
        self.g = load()

    def test_goes_in_after_the_state_read_and_after_the_scale(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 1)
        self.assertEqual(sorted(lifter.after), [self.g.MAIN + 0x20d054, self.g.MAIN + 0x20d0ac])
        self.assertIn("c->x[9] = 1", lifter.after[self.g.MAIN + 0x20d054])
        self.assertIn("goto L_8022d3a4;", lifter.after[self.g.MAIN + 0x20d0ac])

    def test_keeps_text_already_there(self):
        lifter = Lifter()
        lifter.after[self.g.MAIN + self.g.RESUME] = "/* other */"
        self.g.install(lifter, image_of(self.g), self.g.BUILD_ID)
        self.assertTrue(lifter.after[self.g.MAIN + self.g.RESUME].startswith("/* other */\n{ const uint64_t coop_part"))

    def test_other_build_left_out(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), "0" * 40), 0)
        self.assertEqual(lifter.after, {})

    def test_any_word_differing_leaves_both_out(self):
        for off, w in self.g.WORDS:
            img = image_of(self.g)
            img.words[self.g.MAIN + off] = w ^ 1
            lifter = Lifter()
            self.assertEqual(self.g.install(lifter, img, self.g.BUILD_ID), 0, hex(off))
            self.assertEqual(lifter.after, {})

    def test_unreadable_word_leaves_both_out(self):
        img = image_of(self.g)
        del img.words[self.g.MAIN + self.g.STATE]
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, img, self.g.BUILD_ID), 0)
        self.assertEqual(lifter.after, {})


def cbz_target(pc, w):
    imm = (w >> 5) & 0x7FFFF
    if imm & 0x40000:
        imm -= 0x80000
    return pc + imm * 4


def bl_target(pc, w):
    imm = w & 0x3FFFFFF
    if imm & 0x2000000:
        imm -= 0x4000000
    return pc + imm * 4


class WordsTest(unittest.TestCase):
    """The checked words say what the docstring says (decoded here, not trusted)."""

    def setUp(self):
        self.g = load()
        self.w = dict(self.g.WORDS)

    def test_state_read_is_ldrb_w9_x8_0x3a(self):
        w = self.w[self.g.STATE]
        self.assertEqual(w & 0xFFC00000, 0x39400000)   # ldrb (immediate, unsigned offset)
        self.assertEqual(w & 31, 9)
        self.assertEqual((w >> 5) & 31, 8)
        self.assertEqual((w >> 10) & 0xFFF, 0x3a)
        self.assertEqual(self.w[0x20d050], 0xF9400308)   # ldr x8, [x24]

    def test_cbz_w9_goes_to_the_closed_path(self):
        w = self.w[0x20d058]
        self.assertEqual(w & 0xFF00001F, 0x34000009)   # cbz w9 (32-bit)
        self.assertEqual(cbz_target(0x20d058, w), self.g.CLOSED)

    def test_move_and_scale_calls(self):
        self.assertEqual(bl_target(0x20d074, self.w[0x20d074]), 0x8022a3e0 - self.g.MAIN)   # the pane mover
        self.assertEqual(bl_target(0x20d0a8, self.w[0x20d0a8]), 0x80b49b20 - self.g.MAIN)   # the pane's scale
        self.assertEqual(self.g.RESUME, 0x20d0a8 + 4)

    def test_resume_and_closed_start_with_the_same_ldp(self):
        self.assertEqual(self.w[self.g.RESUME], self.w[self.g.CLOSED])
        self.assertEqual(self.w[self.g.CLOSED], 0x2D4A0680)   # ldp s0, s1, [x20, #0x50]


class HooksTest(unittest.TestCase):
    def test_coop_hooks_installs_it_last(self):
        _, text = patch_text()
        self.assertIn("     coop_copy_guide.install(lifter, img, build_id)\n"
                      "+    import coop_balloon_first", text)
        self.assertIn("+    coop_balloon_first.install(lifter, img, build_id)\n", text)


# The step's instructions around the sites, as the lifter emits them (nx2/fastfp.py: an op's text, then its after-patch;
# a cbz as `if ((uint32_t)c->x[n] == 0) { goto ... }`; labels at branch targets). move() and scale() stand for the two
# calls; the closed path ends at L_8022d3a4, the open path after the resume instruction.
HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x4000];
#define A64_PTR(a) (mem + (uint32_t)(a))
static int moved, scaled;
static int step(Ctx *c) {
    moved = scaled = 0;
    c->x[8] = *(uint64_t *)A64_PTR(c->x[24]);                  /* 8022d050 ldr x8, [x24] */
    c->x[9] = *(uint8_t *)A64_PTR(c->x[8] + 0x3a);             /* 8022d054 ldrb w9, [x8, #0x3a] */
%s
    if ((uint32_t)c->x[9] == 0) { goto L_8022d3a4; }           /* 8022d058 cbz w9 */
    moved = 1;                                                 /* 8022d05c..: bl f_8022a3e0 */
    scaled = 1;                                                /* ..8022d0a8: bl f_80b49b20 */
    /* 8022d0ac ldp s0, s1, [x20, #0x50] */
%s
    return 1;                                                  /* the open part's path */
L_8022d3a4:;
    return 2;                                                  /* the closed part's path (text, open) */
}
static void part(uint8_t state) {
    *(uint64_t *)A64_PTR(0x100) = 0x800;                       /* x24's record -> the part object */
    *(uint8_t *)A64_PTR(0x800 + 0x3a) = state;
}
int main(void) {
    Ctx c = {{0}};
    c.x[24] = 0x100;
    int r;
    part(0); r = step(&c); printf("%%d%%d%%d ", r, moved, scaled);   /* closed: placed, then its own path */
    part(2); r = step(&c); printf("%%d%%d%%d ", r, moved, scaled);   /* open: as shipped */
    part(1); r = step(&c); printf("%%d%%d%%d\n", r, moved, scaled);  /* opening: as shipped */
    return 0;
}
"""


def run_harness(state_text, resume_text):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    d = tempfile.mkdtemp(prefix="balloon_first_")
    try:
        src = os.path.join(d, "t.c")
        exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
        with open(src, "w", encoding="utf-8") as f:
            f.write(HARNESS % (state_text, resume_text))
        subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
        return subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split()
    finally:
        shutil.rmtree(d, ignore_errors=True)


@unittest.skipUnless(shutil.which("cc") or shutil.which("gcc") or shutil.which("clang"), "no C compiler")
class SitesCTest(unittest.TestCase):
    def test_closed_part_is_placed_and_still_takes_its_own_path(self):
        g = load()
        lifter = Lifter()
        g.install(lifter, image_of(g), g.BUILD_ID)
        out = run_harness(lifter.after[g.MAIN + g.STATE], lifter.after[g.MAIN + g.RESUME])
        self.assertEqual(out, ["211", "111", "111"])

    def test_shipped_step_leaves_a_closed_part_where_it_was(self):
        # (the bug: without the sites the closed part opens unmoved and unscaled)
        out = run_harness("", "")
        self.assertEqual(out, ["200", "111", "111"])


if __name__ == "__main__":
    unittest.main()
