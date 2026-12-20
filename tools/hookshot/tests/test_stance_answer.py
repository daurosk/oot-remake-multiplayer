"""Tests for hookshot/patches 0097 (nx2/coop_stance.py, host/coop_stance.c, host/hos_coop_stance.h): our Link's battle
stance answers only its own fights (design-battle-stance-per-player-0142 phase 1). The stance test's one read of the
game's "in battle" word (main+0xbbca0, ldr w8, [x8, #0x3c90]) gives 0 for the actor the module names; every other
read is the game's own.

The test takes the new files out of the patch and runs them alone (no Longshot source, no game): the install rules with
a made-up image and lifter, the checked words decoded, the header equal to the module's copy, and, where a C compiler is
found, the guard's C in a small harness.

    python tools/hookshot/tests/test_stance_answer.py
"""
import os
import shutil
import subprocess
import tempfile
import types
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches")
FILE = "nx2/coop_stance.py"


def patch_text():
    name = next(n for n in sorted(os.listdir(PATCHES)) if n.startswith("0097-"))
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
    mod = types.ModuleType("coop_stance")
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

    def test_goes_in_at_the_read(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 1)
        self.assertEqual(list(lifter.unless), [self.g.MAIN + 0xbbca0])
        cond, c = lifter.unless[self.g.MAIN + 0xbbca0]
        self.assertEqual(cond, "c->x[21] != 0")
        self.assertIn("hos_coop_stance_quiet(c->x[21])", c)
        self.assertIn("c->x[8] = 0;", c)
        self.assertIn("c->x[8] = (uint64_t)*(uint32_t *)A64_PTR(c->x[8] + 0x3c90);", c)

    def test_another_guard_there_is_kept(self):
        lifter = Lifter()
        lifter.unless[self.g.MAIN + self.g.SITE] = ("0", "/* other */")
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 0)
        self.assertEqual(lifter.unless, {self.g.MAIN + self.g.SITE: ("0", "/* other */")})

    def test_another_build_or_word_is_left_out(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), "0" * 40), 0)
        self.assertEqual(self.g.install(lifter, image_of(self.g), None), 0)
        for off, _ in self.g.WORDS:
            img = image_of(self.g)
            img.words[self.g.MAIN + off] ^= 1
            self.assertEqual(self.g.install(lifter, img, self.g.BUILD_ID), 0, hex(off))
            del img.words[self.g.MAIN + off]
            self.assertEqual(self.g.install(lifter, img, self.g.BUILD_ID), 0, hex(off))
        self.assertEqual(lifter.unless, {})


class WordsTest(unittest.TestCase):
    """The checked words say what the docs say (decoded by hand, A64)."""

    def setUp(self):
        self.w = dict(load().WORDS)

    def test_the_read_and_its_test(self):
        # ldr w8, [x8, #0x3c90]: LDR (immediate, 32-bit, unsigned offset), imm12 = 0x3c90 / 4
        self.assertEqual(self.w[0xbbca0], 0xb9400000 | ((0x3c90 // 4) << 10) | (8 << 5) | 8)
        # cmp w8, #1 = subs wzr, w8, #1
        self.assertEqual(self.w[0xbbca4], 0x71000000 | (1 << 10) | (8 << 5) | 31)
        # b.eq main+0xbbe58 (return 1)
        b = self.w[0xbbca8]
        self.assertEqual(b & 0xff00001f, 0x54000000)
        self.assertEqual(0xbbca8 + ((b >> 5) & 0x7ffff) * 4, 0xbbe58)

    def test_x21_is_the_players_actor(self):
        # ldr x21, [x0, #0x18]
        self.assertEqual(self.w[0xbbc78], 0xf9400000 | ((0x18 // 8) << 10) | (0 << 5) | 21)

    def test_the_holder(self):
        # adrp x8, main+0x4e37000 (from page main+0xbb000); add x8, x8, #0x1e8; ldr x8, [x8]
        adrp = self.w[0xbbc94]
        imm = (((adrp >> 5) & 0x7ffff) << 2) | ((adrp >> 29) & 3)
        self.assertEqual((0xbbc94 & ~0xfff) + (imm << 12), 0x4e37000)
        self.assertEqual(self.w[0xbbc98], 0x91000000 | (0x1e8 << 10) | (8 << 5) | 8)
        self.assertEqual(self.w[0xbbc9c], 0xf9400108)


class FilesTest(unittest.TestCase):
    def test_header_is_the_modules(self):
        _, text = patch_text()
        with open(os.path.join(REPO, "hookshot", "src", "hos_coop_stance.h"), encoding="utf-8") as f:
            self.assertEqual(new_file(text, "host/hos_coop_stance.h"), f.read())

    def test_host_looks_up_the_export_once_the_module_is_on(self):
        _, text = patch_text()
        c = new_file(text, "host/coop_stance.c")
        self.assertIn("if (!hos_coop_world_on()) return NULL;", c)
        self.assertIn('"hos_coop_stance_words"', c)
        self.assertIn("int hos_coop_stance_quiet(uint64_t actor) {", c)
        with open(os.path.join(REPO, "hookshot", "src", "coop_hookshot.cpp"), encoding="utf-8") as f:
            self.assertIn("COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_stance_words(void) {", f.read())

    def test_called_from_coop_hooks(self):
        _, text = patch_text()
        self.assertIn("     coop_create_oom_guard.install(lifter, img, build_id)\n"
                      "+    import coop_stance", text)
        self.assertIn("+    coop_stance.install(lifter, img, build_id)\n", text)


HARNESS = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x10000];
#define A64_PTR(a) (mem + (uint32_t)(a))
static int logged;
static char last[512];
static uint64_t named;
void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(last, sizeof last, fmt, ap); va_end(ap); logged++;
}
int hos_coop_stance_quiet(uint64_t actor) { return actor && actor == named; }
static void site(Ctx *c) {
    if (@COND@) { @TEXT@ } else { c->x[8] = (uint64_t)*(uint32_t *)A64_PTR(c->x[8] + 0x3c90); }
}
int main(void) {
    Ctx c; uint32_t one = 1;
    memcpy(mem + 0x1000 + 0x3c90, &one, 4);
    /* 1: our Link named: 0 */
    named = 0x5000; memset(&c, 0, sizeof c); c.x[8] = 0x1000; c.x[21] = 0x5000; site(&c);
    printf("%llx %d\n", (unsigned long long)c.x[8], logged);
    printf("%s\n", last);
    /* 2: another Player (a copy): the game's word */
    memset(&c, 0, sizeof c); c.x[8] = 0x1000; c.x[21] = 0x6000; site(&c);
    printf("%llx %d\n", (unsigned long long)c.x[8], logged);
    /* 3: nothing named: the game's word */
    named = 0; memset(&c, 0, sizeof c); c.x[8] = 0x1000; c.x[21] = 0x5000; site(&c);
    printf("%llx %d\n", (unsigned long long)c.x[8], logged);
    /* 4: x21 0: the condition is false, the shipped load */
    memset(&c, 0, sizeof c); c.x[8] = 0x1000; site(&c);
    printf("%llx %d\n", (unsigned long long)c.x[8], logged);
    /* 5: logged at most 4 times */
    named = 0x5000;
    for (int i = 0; i < 10; i++) { memset(&c, 0, sizeof c); c.x[8] = 0x1000; c.x[21] = 0x5000; site(&c); }
    printf("%d\n", logged);
    return 0;
}
"""


def compiler():
    for cc in ("cc", "gcc", "clang"):
        if shutil.which(cc):
            return cc
    return None


@unittest.skipIf(compiler() is None, "no C compiler")
class GuardCTest(unittest.TestCase):
    def test_guard(self):
        g = load()
        cond, c = g.text()
        src = HARNESS.replace("@COND@", cond).replace("@TEXT@", c)
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "h.c")
            exe = os.path.join(d, "h.exe")
            with open(path, "w", encoding="utf-8") as f:
                f.write(src)
            subprocess.run([compiler(), "-std=c11", "-Wall", "-Werror", "-o", exe, path], check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split("\n")
        self.assertEqual(out[0], "0 1")
        self.assertEqual(out[1], "coop: stance: our Link 0x5000 is told 'not in battle': only other players' enemy "
                                 "copies hold it (nx2/coop_stance.py)")
        self.assertEqual(out[2], "1 1")
        self.assertEqual(out[3], "1 1")
        self.assertEqual(out[4], "1 1")
        self.assertEqual(out[5], "4")


class NotOnV4Test(unittest.TestCase):
    """0097's battle-stance guard (hos_coop_stance_words, host/coop_stance.c) has no patches-v4 form yet (hookshot/README.md: "Not on Longshot v4 yet"), so there is no v4 text to read:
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
            hits += [(n, needle) for needle in ["hos_coop_stance","coop_stance"] if needle in text]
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
