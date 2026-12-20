"""Tests for hookshot/patches 0094 (nx2/coop_create_oom_guard.py): an actor's effect-user array the game could not make
(tryAlloc 0 at main+0x871a40 / main+0x871b34) is asked once of the game's own default heap, else the bind
(main+0x32b6d0, which writes into the array: a write at guest 0, crash lr 0x8034b858) is skipped by the function's own
epilogue (fix-create-oom-crash-0144).

The test takes the new file out of the patch and runs it alone (no Longshot source, no game): the install rules with a
made-up image and lifter, the checked words decoded (the branches to the two guarded labels, the stores of the arrays,
the frame the epilogue gives back), and, where a C compiler is found, the guards' C in a small harness.

    python tools/hookshot/tests/test_create_oom_guard.py
"""
import os
import shutil
import subprocess
import tempfile
import types
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches")
FILE = "nx2/coop_create_oom_guard.py"


def patch_text():
    name = next(n for n in sorted(os.listdir(PATCHES)) if n.startswith("0094-"))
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
    mod = types.ModuleType("coop_create_oom_guard")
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

    def test_goes_in_at_both_labels(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 1)
        self.assertEqual(sorted(lifter.unless), [self.g.MAIN + 0x871ab8, self.g.MAIN + 0x871ac8])
        self.assertIn("goto L_80891a34;", lifter.unless[self.g.MAIN + 0x871ab8][1])
        self.assertIn("goto L_80891b28;", lifter.unless[self.g.MAIN + 0x871ac8][1])

    def test_another_guard_there_is_kept(self):
        for site in (self.g.FIRST, self.g.BIND):
            lifter = Lifter()
            lifter.unless[self.g.MAIN + site] = ("0", "/* other */")
            self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 0)
            self.assertEqual(lifter.unless, {self.g.MAIN + site: ("0", "/* other */")})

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


def cb_target(pc, w):   # cbz / cbnz
    imm = (w >> 5) & 0x7FFFF
    if imm & 0x40000:
        imm -= 0x80000
    return pc + imm * 4


def branch26(pc, w):
    imm = w & 0x3FFFFFF
    if imm & 0x2000000:
        imm -= 0x4000000
    return pc + imm * 4


class WordsTest(unittest.TestCase):
    """The checked words say what the docstring says (decoded here, not trusted)."""

    def setUp(self):
        self.g = load()
        self.w = dict(self.g.WORDS)

    def test_the_two_not_made_branches_reach_the_guarded_labels(self):
        self.assertEqual(self.w[0x871a44] & 0xFF00001F, 0xB4000000)            # cbz x0
        self.assertEqual(cb_target(0x871a44, self.w[0x871a44]), self.g.FIRST)
        self.assertEqual(self.w[0x871b38] & 0xFF00001F, 0xB4000000)            # cbz x0
        self.assertEqual(cb_target(0x871b38, self.w[0x871b38]), self.g.BIND)
        self.assertEqual(cb_target(0x871a1c, self.w[0x871a1c]), self.g.FIRST)  # b.lt (count < 1): same imm19 field

    def test_the_retry_labels_are_the_games_own_tryalloc_calls(self):
        self.assertEqual(cb_target(0x871b8c, self.w[0x871b8c]), self.g.FIRST_ALLOC)   # cbnz x0 (no heap given)
        self.assertEqual(branch26(0x871bd4, self.w[0x871bd4]), self.g.SECOND_ALLOC)  # b
        for alloc in (0x871a3c, 0x871b30):
            self.assertEqual(self.w[alloc], 0xF9401908)                         # ldr x8, [x8, #0x30]: tryAlloc
        self.assertEqual(self.w[self.g.FIRST_ALLOC], 0xF9400008)                # ldr x8, [x0]
        self.assertEqual(self.w[self.g.SECOND_ALLOC], 0xF9400008)

    def test_the_arrays_live_where_the_conditions_look(self):
        self.assertEqual(self.w[0x871a98], 0xB9000338)   # str w24, [x25]
        self.assertEqual(self.w[0x871a9c], 0xF9000720)   # str x0, [x25, #8]
        self.assertEqual(self.w[0x871b50], 0xB9001376)   # str w22, [x27, #0x10]
        self.assertEqual(self.w[0x871b54], 0xF9000F60)   # str x0, [x27, #0x18]
        self.assertEqual(self.w[self.g.FIRST], 0xB9401336)   # ldr w22, [x25, #0x10]: replaced by the same load in C

    def test_the_epilogue_matches_the_prologue(self):
        pro = [self.w[a] for a in (0x8719c8, 0x8719cc, 0x8719d0, 0x8719d4, 0x8719d8, 0x8719dc)]
        epi = [self.w[a] for a in (0x871afc, 0x871af8, 0x871af4, 0x871af0, 0x871ae8, 0x871ae4)]
        for s, l in zip(pro, epi):
            self.assertEqual(s | (1 << 22), l)            # stp -> ldp, same registers and offsets
        self.assertEqual(self.w[0x8719c4], 0xD101C3FF)   # sub sp, sp, #0x70
        self.assertEqual(self.w[0x871b00], 0x9101C3FF)   # add sp, sp, #0x70
        self.assertEqual(self.w[0x871b04], 0xD65F0FFF)   # retab


class HooksTest(unittest.TestCase):
    def test_coop_hooks_installs_it_after_the_heap_guard(self):
        _, text = patch_text()
        self.assertIn("     coop_heap_null_guard.install(lifter, img, build_id)\n"
                      "+    import coop_create_oom_guard", text)
        self.assertIn("+    coop_create_oom_guard.install(lifter, img, build_id)\n", text)


HARNESS = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x10000];
#define A64_PTR(a) (mem + (uint32_t)(a))
static int logged, where;
static char last[512];
void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(last, sizeof last, fmt, ap); va_end(ap); logged++;
}
static void first(Ctx *c) {
    if (@FIRST_COND@) { @FIRST_TEXT@ } else { c->x[22] = *(uint32_t *)A64_PTR(c->x[25] + 0x10); }
    where = 1; return;
L_80891a34:;
    where = 2; return;
}
static void bind(Ctx *c) {
    if (@BIND_COND@) { @BIND_TEXT@ } else { c->x[8] = *(uint64_t *)A64_PTR(c->x[21]); }
    where = 3; return;
L_80891b28:;
    where = 4; return;
}
static void put(uint32_t a, uint64_t v) { memcpy(A64_PTR(a), &v, 8); }
static Ctx fresh(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[19] = 0x1000; put(0x1008, 0x2000);           /* the HeapMgr, its default heap */
    c.x[26] = 0x3000; put(0x3000, 0x80020000ull + 0x4bf78e0);   /* the heap given, its class */
    c.x[24] = 3; c.x[25] = 0x4000; c.x[27] = 0x4000; put(0x4010, 2);   /* the entry: second count 2 */
    c.x[21] = 0x5000; put(0x5000, 0x5555);
    c.x[29] = 0x7010; put(0x7010, 0x7100); put(0x7018, 0x80891684ull); put(0x7108, 0x83bedd7cull);
    c.x[31] = 0x7000;
    for (int i = 0; i < 12; i++) put(0x7010 + 8 * i, 0x9000 + i);   /* x29, x30, x28, x27 ... x20, x19 */
    put(0x7010, 0x7100); put(0x7018, 0x80891684ull);
    return c;
}
int main(void) {
    Ctx c = fresh();
    /* 1: the first array not made: asked of the default heap (x0 = 0x2000, 48 bytes), x19 marks it */
    c.x[0] = 0; where = 0; first(&c);
    printf("%d %llx %llx %llx %d\n", where, (unsigned long long)c.x[0], (unsigned long long)c.x[1],
           (unsigned long long)c.x[19], logged);
    printf("%s\n", last);
    /* 2: not made there either: the load runs, no retry */
    c.x[0] = 0; where = 0; first(&c);
    printf("%d %llx %d\n", where, (unsigned long long)c.x[22], logged);
    printf("%s\n", last);
    /* 3: made, and 4: count 0: as shipped, no line */
    c = fresh(); c.x[0] = 0x6000; where = 0; first(&c);
    int made = where;
    c = fresh(); c.x[24] = 0; c.x[0] = 0; where = 0; first(&c);
    printf("%d %d %d\n", made, where, logged);
    /* 5: the bind with the first array missing: the epilogue, no bind (where stays 0) */
    c = fresh(); c.x[22] = 2; where = 0; bind(&c);
    printf("%d %llx %llx %llx %llx %d\n", where, (unsigned long long)c.x[29], (unsigned long long)c.x[30],
           (unsigned long long)c.x[19], (unsigned long long)c.x[31], logged);
    /* 6: both arrays made: the bind runs */
    c = fresh(); c.x[22] = 2; put(0x4008, 0x6000); put(0x4018, 0x6100); where = 0; bind(&c);
    int bound = where;
    /* 7: the second missing: asked of the default heap (16 bytes), then 8: missing still: the epilogue */
    put(0x4018, 0); where = 0; bind(&c);
    printf("%d %d %llx %llx %llx\n", bound, where, (unsigned long long)c.x[0], (unsigned long long)c.x[1],
           (unsigned long long)c.x[19]);
    where = 0; bind(&c);
    printf("%d %llx\n", where, (unsigned long long)c.x[31]);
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
    def test_guards_in_a_harness(self):
        g = load()
        lifter = Lifter()
        g.install(lifter, image_of(g), g.BUILD_ID)
        fc, ft = lifter.unless[g.MAIN + g.FIRST]
        bc, bt = lifter.unless[g.MAIN + g.BIND]
        src_text = (HARNESS.replace("@FIRST_COND@", fc).replace("@FIRST_TEXT@", ft)
                    .replace("@BIND_COND@", bc).replace("@BIND_TEXT@", bt))
        d = tempfile.mkdtemp(prefix="create_oom_guard_")
        try:
            src = os.path.join(d, "t.c")
            exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
            with open(src, "w", encoding="utf-8") as f:
                f.write(src_text)
            subprocess.run([compiler(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.splitlines()
        finally:
            shutil.rmtree(d, ignore_errors=True)
        self.assertEqual(out[0], "2 2000 30 0 1")
        self.assertIn("(48 bytes) not made in heap 0x3000 (class main+0x4bf78e0, caller lr 0x80891684, 0x83bedd7c)",
                      out[1])
        self.assertIn("asked once of the game's own default heap", out[1])
        self.assertEqual(out[2], "1 2 2")                       # the replaced load: w22 = [entry + 0x10]
        self.assertIn("its bind is skipped", out[3])
        self.assertEqual(out[4], "1 1 2")                       # made / count 0: as shipped, no line
        # epilogue: x29, x30 from the frame (the fresh frame's 0x7100 / caller), x19 from sp + 0x68, sp + 0x70
        self.assertEqual(out[5], "0 7100 80891684 900b 7070 3")
        self.assertEqual(out[6], "3 4 2000 10 0")
        self.assertEqual(out[7], "0 7070")


class NotOnV4Test(unittest.TestCase):
    """0094's create memory guard (the effect-user array of an actor the game could not make) has no patches-v4 form yet (hookshot/README.md: "Not on Longshot v4 yet"), so there is no v4 text to read:
    this is the tripwire. The day a patches-v4 file carries it, this fails and the rule must be proven on that file
    (v4 site rows + handler) before this file goes. Until Longshot 3's series is removed (phase 3) the v3 tests below still run."""

    def test_no_patches_v4_file_carries_it_yet(self):
        v4 = os.path.join(REPO, "hookshot", "patches-v4")
        hits = []
        for n in sorted(os.listdir(v4)):
            if not n.endswith(".patch"):
                continue
            with open(os.path.join(v4, n), encoding="utf-8") as f:
                text = f.read()
            hits += [(n, needle) for needle in ["create_oom","createOom","f_80891a40","f_80891b34","f_8034b6d0"] if needle in text]
        self.assertEqual(hits, [], "a patches-v4 file now carries this rule: port this test to it")


def load_tests(loader, standard_tests, pattern):
    """With hookshot/patches gone only the tripwire runs; while it is there, the v3 tests as well."""
    if os.path.isdir(PATCHES):
        return standard_tests
    suite = unittest.TestSuite()
    suite.addTests(loader.loadTestsFromTestCase(NotOnV4Test))
    return suite


if __name__ == "__main__":
    unittest.main()
