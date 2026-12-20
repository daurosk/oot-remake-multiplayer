"""Tests for hookshot/patches 0101 (nx2/coop_far_skip.py, host/coop_far_skip.c, host/hos_coop_far_skip.h) and
patches-v4 0087 (the same C on two jump sites): the far-skip ask of design-enemy-copy-awake-0145 phase 2. The actor
pre-calc's two loads of its level-of-detail flags (main+0x2c1bc10, main+0x12bac8) ask the module, only while it holds a
copy, and a held actor takes the test's own "not far" exit.

The test takes the new files out of the patches and runs them alone (no Longshot source, no game): the install rules with
a made-up image and lifter, the guard's C text, the header equal to the module's copy, v4's sites against v3's words, and,
where a C compiler is found, host/coop_far_skip.c in a small harness (no ask while the held count is 0).

    python tools/hookshot/tests/test_far_skip.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import types
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
V3 = os.path.join(REPO, "hookshot", "patches", "0101-coop-far-skip.patch")
V4 = os.path.join(REPO, "hookshot", "patches-v4", "0087-coop-v4-far-skip.patch")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def new_file(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    part = part if end < 0 else part[:end]
    body = part[part.index("\n@@ ") + 1:]
    lines = body.split("\n")[1:]
    return "\n".join(line[1:] for line in lines if line.startswith("+")) + "\n"


def load():
    mod = types.ModuleType("coop_far_skip")
    exec(compile(new_file(read(V3), "nx2/coop_far_skip.py"), "coop_far_skip.py", "exec"), mod.__dict__)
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
    return Img({g.MAIN + off: w for site in g.SITES for off, w in site[7]})


class InstallTest(unittest.TestCase):
    def setUp(self):
        self.g = load()

    def test_both_guards_go_in_with_their_exits(self):
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 2)
        self.assertEqual(sorted(lifter.unless), [self.g.MAIN + 0x12bac8, self.g.MAIN + 0x2c1bc10])
        cond, c = lifter.unless[self.g.MAIN + 0x2c1bc10]
        self.assertEqual(cond, "c->x[20] != 0")
        self.assertIn("c->x[9] = (uint64_t)*(uint16_t *)A64_PTR(c->x[20] + 0xc4);", c)   # the game's load, w9
        self.assertIn("if (hos_coop_far_skip(c->x[19], 1u)) goto L_82c3bd14;", c)
        cond, c = lifter.unless[self.g.MAIN + 0x12bac8]
        self.assertEqual(cond, "c->x[21] != 0")
        self.assertIn("c->x[8] = (uint64_t)*(uint16_t *)A64_PTR(c->x[21] + 0xc4);", c)   # w8 = the flags as read
        self.assertIn("if (hos_coop_far_skip(c->x[20], 2u)) goto L_8014c3e0;", c)
        # The load comes before the ask, so the exit sees the flags as the game's own branch leaves them.
        self.assertLess(c.index("A64_PTR(c->x[21] + 0xc4)"), c.index("hos_coop_far_skip(c->x[20]"))

    def test_exits_are_the_tests_own_branch_targets(self):
        words = dict((off, w) for site in self.g.SITES for off, w in site[7])
        # b.ne at main+0x2c1bc18: imm19 * 4 from there = main+0x2c1bd14
        bne = words[0x2c1bc18]
        self.assertEqual(bne & 0xff00001f, 0x54000001)
        self.assertEqual(0x2c1bc18 + ((bne >> 5) & 0x7ffff) * 4, 0x2c1bd14)
        # tbz w8, #4 at main+0x12bacc: imm14 * 4 = main+0x12c3e0
        tbz = words[0x12bacc]
        self.assertEqual(tbz & 0xfff8001f, 0x36200008)
        self.assertEqual(0x12bacc + ((tbz >> 5) & 0x3fff) * 4, 0x12c3e0)

    def test_another_build_or_word_leaves_it_out(self):
        self.assertEqual(self.g.install(Lifter(), image_of(self.g), "0" * 40), 0)
        img = image_of(self.g)
        img.words[self.g.MAIN + 0x2c1bc14] = 0
        lifter = Lifter()
        self.assertEqual(self.g.install(lifter, img, self.g.BUILD_ID), 1)
        self.assertEqual(list(lifter.unless), [self.g.MAIN + 0x12bac8])

    def test_another_guard_there_is_kept(self):
        lifter = Lifter()
        lifter.unless[self.g.MAIN + 0x2c1bc10] = ("0", "/* other */")
        self.assertEqual(self.g.install(lifter, image_of(self.g), self.g.BUILD_ID), 1)
        self.assertEqual(lifter.unless[self.g.MAIN + 0x2c1bc10], ("0", "/* other */"))

    def test_registered_in_coop_hooks(self):
        self.assertIn("+    coop_far_skip.install(lifter, img, build_id)", read(V3))


class FilesTest(unittest.TestCase):
    def test_header_is_the_modules_on_both_lanes(self):
        module = read(os.path.join(REPO, "hookshot", "src", "hos_coop_far_skip.h"))
        self.assertEqual(new_file(read(V3), "host/hos_coop_far_skip.h"), module)
        self.assertEqual(new_file(read(V4), "host/hos_coop_far_skip.h"), module)
        self.assertEqual(new_file(read(V3), "host/coop_far_skip.c"), new_file(read(V4), "host/coop_far_skip.c"))

    def test_event_numbers_are_the_modules(self):
        actors = read(os.path.join(REPO, "hookshot", "src", "hos_coop_actors.h"))
        calc = int(re.search(r"#define HOS_COOP_WORLD_CALC_SKIP_ASK (\d+)u", actors).group(1))
        level = int(re.search(r"#define HOS_COOP_WORLD_LEVEL_SKIP_ASK (\d+)u", actors).group(1))
        c = new_file(read(V3), "host/coop_far_skip.c")
        self.assertIn("site == HOS_COOP_FAR_SKIP_LEVEL ? %du : %du" % (level, calc), c)

    def test_v4_sites_are_v3s_words(self):
        g = load()
        words = dict((off, w) for site in g.SITES for off, w in site[7])
        v4 = read(V4)
        for name, fn, sig_off, to in (("coop.actor.calcSkip", 0x2c1bbb0, 0x60, 0x164),
                                      ("coop.actor.levelSkip", 0x12ba80, 0x48, 0x960)):
            block = v4[v4.index('+name = "%s"' % name):]
            block = block[:block.index("+builds.e0f3ccfa")]
            sig = re.search(r'\+signature = "([0-9a-f ]+)"', block).group(1).split()
            self.assertIn("+signature_offset = %#x" % sig_off, block)
            self.assertIn("+offset = %#x" % sig_off, block)
            self.assertIn("+to = %#x" % to, block)
            self.assertIn('+at = "jump"', block)
            for i, w in enumerate(sig[:2]):   # (the load and its test: v3's checked words)
                self.assertEqual(int(w, 16), words[fn + sig_off + 4 * i])
        self.assertIn('{ fn = "f_82c3bbb0" }', v4)
        self.assertIn('{ fn = "f_8014ba80" }', v4)
        for handler in ("hos_coop_site_calc_skip", "hos_coop_site_level_skip"):
            self.assertIn("+int %s(Ctx *c) {" % handler, v4)
            self.assertIn("+    pub fn %s(c: *mut Ctx) -> c_int;" % handler, v4)
        self.assertIn("+coop.actor.calcSkip\tcore", v4)


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
int hos_coop_far_skip_any(void);
int hos_coop_far_skip(uint64_t actor, uint32_t site);
static uint32_t held_count;
static const uint32_t *hos_coop_far_skip_words(void) { return &held_count; }
int hos_coop_world_on(void) { return 1; }
static int asks; static uint32_t last_event; static uint64_t held_actor = 0x1000;
void hos_coop_world_event(uint32_t event, uint64_t a, uint64_t b) {
    ++asks; last_event = event;
    if (a == held_actor) *(uint32_t *)(uintptr_t)b = 1;
}
void *dlopen(const char *n, int f) { (void)n; (void)f; return (void *)1; }
void *dlsym(void *m, const char *s) { (void)m; (void)s; return (void *)hos_coop_far_skip_words; }
int main(void) {
    int bad = 0;
    if (hos_coop_far_skip(0x1000, 1) != 0 || asks != 0) bad |= 1;          /* count 0: no ask */
    held_count = 1;
    if (hos_coop_far_skip(0x1000, 1) != 1 || last_event != 10) bad |= 2;   /* held: refused, calc = 10 */
    if (hos_coop_far_skip(0x1000, 2) != 1 || last_event != 11) bad |= 4;   /* level = 11 */
    if (hos_coop_far_skip(0x2000, 2) != 0) bad |= 8;                       /* not held */
    if (hos_coop_far_skip(0, 1) != 0 || asks != 3) bad |= 16;              /* no actor: no ask */
    printf("%d\n", bad);
    return bad;
}
"""


@unittest.skipUnless(os.name != "nt" and shutil.which("cc"), "no C compiler (POSIX) here")
class HostCTest(unittest.TestCase):
    def test_no_ask_while_nothing_is_held(self):
        with tempfile.TemporaryDirectory() as d:
            c = new_file(read(V3), "host/coop_far_skip.c").replace("#include <dlfcn.h>", "#define RTLD_NOW 2\n"
                                                                    "#define RTLD_NOLOAD 4\n#define RTLD_DEFAULT 0\n"
                                                                    "void *dlopen(const char *, int);\n"
                                                                    "void *dlsym(void *, const char *);")
            with open(os.path.join(d, "hos_coop_far_skip.h"), "w") as f:
                f.write(new_file(read(V3), "host/hos_coop_far_skip.h"))
            with open(os.path.join(d, "coop_far_skip.c"), "w") as f:
                f.write(c)
            with open(os.path.join(d, "main.c"), "w") as f:
                f.write(HARNESS)
            exe = os.path.join(d, "t")
            subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-I", d, "-o", exe,
                            os.path.join(d, "coop_far_skip.c"), os.path.join(d, "main.c")], check=True)
            self.assertEqual(subprocess.run([exe]).returncode, 0)


if __name__ == "__main__":
    unittest.main()
