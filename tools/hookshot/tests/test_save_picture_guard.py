"""Tests for patches-v4 0047 (coop.screens.savePicture, host/coop_bridge.c hos_coop_site_save_picture; row 651): the guard that
sends a save slot's picture with no decode heap ([picture+0x240] 0: the save screen's heap had no room when main+0x33cb610
made it) to the game's own no-picture path main+0x33cd3bc, instead of the JPEG decode main+0x9ca090 that then reads guest 0
on a ModuleSystemWorker thread.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site (a `jump` before the load of the
heap, its signature and guards decoded: the game's tbz and cbz to the no-picture path, the decode call, the no-picture
path's own load), its wiring and, where a C compiler is found, the handler's C in a small harness: no heap -> 1 (the
no-picture path) and one log line (at most 8), a heap -> 0 (on to the decode).

    python tools/hookshot/tests/test_save_picture_guard.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")

def read_patch(prefix):
    name = next(n for n in sorted(os.listdir(PATCHES_V4)) if n.startswith(prefix + "-"))
    with open(os.path.join(PATCHES_V4, name), encoding="utf-8") as f:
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


def site_rows(text):
    """The [[site]] blocks the patch adds to game/sites/sites.toml, each as {key: value as written (a # comment cut)}."""
    rows = []
    for block in added(text, "game/sites/sites.toml").split("[[site]]")[1:]:
        row = {}
        for line in block.split("\n"):
            m = re.match(r'^([\w.]+) = ("(?:[^"\\]|\\.)*")', line) or re.match(r"^([\w.]+) = (.*)$", line)
            if not m:
                continue
            value = m.group(2)
            if not value.startswith('"'):
                value = re.split(r"\s+#", value)[0].strip()
            row[m.group(1)] = value
        rows.append(row)
    return rows


def words_of(sig):
    return [int(w, 16) for w in sig.strip('"').split()]

def check_wired(tc, text, rows, owner="core"):
    """Each site is wired the way every co-op site is: site_owners, engine.rs, ffi.rs, sites.rs, game_host.h."""
    owners = added(text, "builder/crates/sites/tests/site_owners.txt").split("\n")
    engine = added(text, "game/crates/game-core/src/engine.rs")
    ffi = added(text, "game/crates/host-sys/src/ffi.rs")
    rs = added(text, "game/crates/host-sys/src/sites.rs")
    header = added(text, "host/game_host.h")
    for row in rows:
        name, eng = row["name"].strip('"'), row["engine"].strip('"')
        tc.assertIn("%s\t%s" % (name, owner), owners)
        tc.assertIn('site: "%s"' % name, engine)
        tc.assertIn("pub fn %s(c: *mut Ctx) -> c_int;" % eng, ffi)
        tc.assertIn("=> %s;" % eng, rs)
        tc.assertIn("int %s(Ctx *c);" % eng, header)

def find_cc():
    for name in ("cc", "gcc", "clang"):
        p = shutil.which(name)
        if p:
            return p
    return None


def build_run(src_text, prefix, std="gnu11"):
    """Compile src_text with -Wall -Wextra -Werror, run it, return its stdout lines."""
    d = tempfile.mkdtemp(prefix=prefix)
    try:
        src = os.path.join(d, "t.c")
        exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
        with open(src, "w", encoding="utf-8") as f:
            f.write(src_text)
        subprocess.run([find_cc(), "-std=" + std, "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
        return subprocess.run([exe], check=True, capture_output=True, text=True).stdout.strip().split("\n")
    finally:
        shutil.rmtree(d, ignore_errors=True)


FN = 0x33CD200     # f_833ed200 as an offset in main
NO_PICTURE = 0x33CD3BC
HEAP = 0x240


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


class SiteTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0047")
        (self.row,) = site_rows(self.text)

    def test_the_site_is_the_load_of_the_decode_heap(self):
        r = self.row
        self.assertEqual((r["name"], r["at"], r["engine"]), ('"coop.screens.savePicture"', '"jump"', '"hos_coop_site_save_picture"'))
        self.assertEqual(r["builds.e0f3ccfa"], '{ fn = "f_833ed200" }')
        self.assertEqual((int(r["signature_offset"], 16), int(r["offset"], 16), int(r["to"], 16)), (0x54, 0x60, 0x1BC))
        self.assertEqual(FN + int(r["to"], 16), NO_PICTURE)
        self.assertEqual(r["args"], '["x19:ptr:picture"]')
        sig = words_of(r["signature"])
        at = FN + 0x54
        # the game's own two branches go to the no-picture path too: a tbz on the decoder's answer, a cbz on the picture data
        self.assertEqual(sig[0] & 0x7F000000, 0x36000000)
        self.assertEqual(imm14_target(at, sig[0]), NO_PICTURE)
        self.assertEqual(ldr_x(sig[1]), (2, 19, 0x250))
        self.assertEqual(sig[2] & 0x7F000000, 0x34000000)
        self.assertEqual(sig[2] & 0x1F, 2)
        self.assertEqual(imm19_target(at + 8, sig[2]), NO_PICTURE)
        self.assertEqual(ldr_x(sig[3]), (1, 19, HEAP))                          # the site's own word: the heap from x19
        guards = dict((int(o, 16), int(g, 16)) for o, g in re.findall(r'offset = (0x[0-9a-f]+), signature = "([0-9a-f]+)"', r["guards"]))
        self.assertEqual(sorted(guards), [0x0, 0x78, 0x1BC])
        self.assertEqual(guards[0x0], 0xD503237F)                              # pacibsp: the function's head
        self.assertEqual(guards[0x78] >> 26, 0x25)                             # bl: the JPEG decode
        self.assertEqual(branch26(FN + 0x78, guards[0x78]), 0x9CA090)
        self.assertEqual(ldr_x(guards[0x1BC]), (0, 19, 0x48))                  # the no-picture path reads x19

    def test_wired(self):
        check_wired(self, self.text, [self.row])


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x200000];
#define A64_PTR(a) (mem + (uint32_t)(a))
#define COOP_U64(a) (*(uint64_t *)A64_PTR(a))
static int logged;
static unsigned long long seen;
void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    seen = va_arg(ap, unsigned long long);
    va_end(ap); (void)fmt; logged++;
}
%s
static void put(uint32_t a, uint64_t v) { memcpy(mem + a, &v, 8); }
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[19] = 0x101000; put(0x101240, 0);
    int none = hos_coop_site_save_picture(&c);
    int s1 = logged;
    c.x[19] = 0x102000; put(0x102240, 0x3000);
    int made = hos_coop_site_save_picture(&c);
    int s2 = logged;
    for (int i = 0; i < 10; i++) { c.x[19] = 0x101000; hos_coop_site_save_picture(&c); }
    c.x[19] = 0x10;                                      /* a base below 1 MB: the game's own read */
    int low = hos_coop_site_save_picture(&c);
    printf("%%d %%d %%d %%d %%d %%llx %%d\n", none, s1, made, s2, logged, seen, low);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_no_heap_takes_the_no_picture_path(self):
        _, text = read_patch("0047")
        out = build_run(HARNESS % added(text, "host/coop_bridge.c"), "save_picture_guard_")[0].split()
        # no heap -> 1, 1 line; a heap -> 0, no line; 10 more -> capped at 8 lines in all; a low base -> 0
        self.assertEqual(out, ["1", "1", "0", "1", "8", "101000", "0"])


if __name__ == "__main__":
    unittest.main()
