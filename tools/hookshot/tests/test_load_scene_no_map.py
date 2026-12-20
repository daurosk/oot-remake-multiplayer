"""Tests for patches-v4 0051 (coop.scene.loadNoMap): the guard that sends the game's
SeqExecuteBancBasedResourceMgrRequestLoadCurrentScene (main+0x112b3b0) to its own exit main+0x112b830 when the Banc
module's map [Banc+0x38] is 0 (cleared by DeleteMap, no new map yet), instead of the read of [0+0x150] that closed the
game (rows 860 890).

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site's numbers (function, site, exit,
signature offset), its words decoded (the game's cbz to the exit, the unchecked map load, the guards), its wiring, and,
where a C compiler is found, the bridge's handler in a small harness: no map -> 1 (the exit), one count and one log
line (at most 8 lines, every skip counted), a map -> 0 (the game runs on).

    python tools/hookshot/tests/test_load_scene_no_map.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")
MAIN = 0x80020000
ENTRY = 0x112B3B0        # the function (f_8114b3b0), its words pinned from the game's main e0f3ccfa
SITE = 0x112B3E0         # ldr x8, [x19, #0x38]
EXIT = 0x112B830         # ldp x20, x19, [sp, #0x50]: the game's own exit


def patch_text(folder=PATCHES_V4, prefix="0051-"):
    name = next(n for n in sorted(os.listdir(folder)) if n.startswith(prefix))
    with open(os.path.join(folder, name), encoding="utf-8") as f:
        return name, f.read()


def added(text, path):
    """The lines the patch adds to path (all its hunks), as text."""
    out, on = [], False
    for line in text.split("\n"):
        if line.startswith("diff --git "):
            on = line.endswith(" b/" + path)
            continue
        if on and line.startswith("+") and not line.startswith("+++"):
            out.append(line[1:])
    return "\n".join(out) + "\n"


def imm19_target(pc, w):
    imm = (w >> 5) & 0x7FFFF
    imm -= (1 << 19) if imm & (1 << 18) else 0
    return pc + 4 * imm


class V4Test(unittest.TestCase):
    """The site: the function, the site, the exit and the game's words."""

    def setUp(self):
        _, self.text = patch_text()

    def num(self, key):
        m = re.search(r"^\+%s = (0x[0-9a-f]+)" % key, self.text, re.M)
        return int(m.group(1), 16)

    def test_site_numbers(self):
        self.assertIn('+builds.e0f3ccfa = { fn = "f_%08x" }' % (MAIN + ENTRY), self.text)
        self.assertEqual(ENTRY + self.num("offset"), SITE)
        self.assertEqual(ENTRY + self.num("to"), EXIT)
        self.assertEqual(ENTRY + self.num("signature_offset"), 0x112B3DC)
        self.assertIn('+at = "jump"', self.text)
        # (the row's engine name and args: the handler is only reached through them)
        self.assertIn('+engine = "hos_coop_site_load_scene_no_map"', self.text)
        self.assertIn('+args = ["x19:ptr:banc"]', self.text)

    def test_signature_and_guards_are_the_game_words(self):
        sig = re.search(r'^\+signature = "([0-9a-f ]+)"', self.text, re.M).group(1).split()
        at = ENTRY + self.num("signature_offset")
        # cbz x19 to the exit (the game's own check), then ldr x8, [x19, #0x38] (the load the site stands before)
        w = int(sig[0], 16)
        self.assertEqual(w & 0xFF00001F, 0xB4000013)
        self.assertEqual(imm19_target(at, w), EXIT)
        self.assertEqual(int(sig[1], 16), 0xF9400000 | ((0x38 // 8) << 10) | (19 << 5) | 8)
        self.assertEqual(at + 4, SITE)
        guards = dict((int(o, 16), int(g, 16)) for o, g in re.findall(r'offset = (0x[0-9a-f]+), signature = "([0-9a-f]+)"', self.text))
        self.assertEqual(guards, {0x0: 0xD503237F, 0x44: 0xF940A900, 0x480: 0xA9454FF4})   # pacibsp / ldr x0, [x8, #0x150] / ldp

    def test_bridge_handler_and_host_sym_row(self):
        self.assertIn("+int hos_coop_site_load_scene_no_map(Ctx *c) {", self.text)
        self.assertIn("COOP_U64(banc + 0x38)", self.text)
        self.assertIn('+    {"hos_coop_scene_guard_hits", (void *)hos_coop_scene_guard_hits},', self.text)
        self.assertIn('+        EngineCallback { site: "coop.scene.loadNoMap"', self.text)
        self.assertIn("+coop.scene.loadNoMap\tcore", self.text)


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x4000];
#define A64_PTR(a) ((void *)(mem + ((a) - 0x100000ull)))
#define COOP_U64(a) (*(uint64_t *)A64_PTR(a))
static int logged;
static unsigned long long seen;
static void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    seen = va_arg(ap, unsigned long long);
    va_end(ap); (void)fmt; logged++;
}
%s
static void put(uint32_t a, uint64_t v) { memcpy(mem + (a - 0x100000u), &v, 8); }
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[19] = 0x101000; put(0x101038, 0);
    int none = hos_coop_site_load_scene_no_map(&c);
    int s1 = logged, h1 = hos_coop_scene_guard_hits();
    c.x[19] = 0x102000; put(0x102038, 0x103000);
    int made = hos_coop_site_load_scene_no_map(&c);
    int s2 = logged;
    for (int i = 0; i < 10; i++) { c.x[19] = 0x101000; hos_coop_site_load_scene_no_map(&c); }
    c.x[19] = 0x10;                                    /* a base below 1 MB: the game's own read */
    int low = hos_coop_site_load_scene_no_map(&c);
    printf("%%d %%d %%d %%d %%d %%d %%d %%llx %%d\n", none, s1, h1, made, s2, logged, hos_coop_scene_guard_hits(), seen, low);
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
    def test_no_map_takes_the_exit_and_counts(self):
        _, patch = patch_text()
        bridge = added(patch, "host/coop_bridge.c")
        bridge = bridge[bridge.index("/* coop.scene.loadNoMap"):]   # (the handler; the host_sym row before it is not C to run)
        d = tempfile.mkdtemp(prefix="load_scene_no_map_")
        try:
            src = os.path.join(d, "t.c")
            exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS % bridge)
            subprocess.run([compiler(), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split()
        finally:
            shutil.rmtree(d, ignore_errors=True)
        # no map -> 1 (the exit), 1 line, 1 count; a map -> 0, no line; 10 more -> 8 lines in all, 11 counted; low base -> 0
        self.assertEqual(out, ["1", "1", "1", "0", "1", "8", "11", "101000", "0"])


if __name__ == "__main__":
    unittest.main()
