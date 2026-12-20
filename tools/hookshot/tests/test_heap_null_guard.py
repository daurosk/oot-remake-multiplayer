"""Tests for patches-v4 0009 (coop.heapNull, host/coop_bridge.c hos_coop_site_heap_null; rows 448, 500): the guard that sends a
pool heap the game could not make (its create returns 0, then +0xc4 writes through it at guest 0xa8) to the function's own
null return for kind -1 (f_809e0a80, `jump` to +0x254), logging each time (at most 8 lines a run) the kind, the parent and
the two callers' return addresses. (The same patch's coop.null.* sites are the null-guards twin's, not this test's.)

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site (a `jump`, the signature's words
decoded: the heap create's bl, then add x8, x0, #0xa8), its wiring and, where a C compiler is found, the handler's C in a
small harness.

    python tools/hookshot/tests/test_heap_null_guard.py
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


MAIN_OFFSET = 0x9C0A80      # f_809e0a80 as an offset in main


def bl_target(pc, w):
    imm = w & 0x3FFFFFF
    imm -= (1 << 26) if imm & (1 << 25) else 0
    return pc + imm * 4


class SiteTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0009")
        self.row = next(r for r in site_rows(self.text) if r["name"] == '"coop.heapNull"')

    def test_the_site_is_the_write_through_the_new_heap(self):
        r = self.row
        self.assertEqual((r["at"], r["engine"]), ('"jump"', '"hos_coop_site_heap_null"'))
        self.assertEqual(r["builds.e0f3ccfa"], '{ fn = "f_809e0a80" }')
        self.assertEqual((int(r["signature_offset"], 16), int(r["offset"], 16), int(r["to"], 16)), (0xC0, 0xC4, 0x254))
        self.assertEqual(r["args"], '["x0:ptr:heap"]')
        sig = words_of(r["signature"])
        self.assertEqual(sig[0] >> 26, 0x25)                                      # bl: the heap create comes just before the site
        self.assertEqual(bl_target(MAIN_OFFSET + 0xC0, sig[0]), 0x9C00B0)
        self.assertEqual(sig[1], 0x9102A008)                                      # add x8, x0, #0xa8: the write goes through x0

    def test_wired(self):
        check_wired(self, self.text, [self.row])

    def test_the_handler_is_the_null_return_and_logs_the_registers(self):
        c = added(self.text, "host/coop_bridge.c")
        self.assertIn("if (c->x[0] != 0) return 0;", c)
        self.assertIn("if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 8)", c)
        self.assertIn("(unsigned)(uint32_t)c->x[20], (unsigned long long)c->x[22]", c)   # the kind (w20) and the parent (x22)


HARNESS = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x4000];
#define A64_PTR(a) (mem + (uint32_t)(a))
static int logged;
static unsigned long long seen[4];
void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    unsigned kind = va_arg(ap, unsigned);
    seen[0] = kind; seen[1] = va_arg(ap, unsigned long long);
    seen[2] = va_arg(ap, unsigned long long); seen[3] = va_arg(ap, unsigned long long);
    va_end(ap); (void)fmt; logged++;
}
%s
static void put(uint32_t a, uint64_t v) { memcpy(A64_PTR(a), &v, 8); }
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[20] = 0xffffffff0000003bull;       /* the kind (w20) */
    c.x[22] = 0x1234;                      /* the parent heap */
    c.x[29] = 0x100;                       /* this frame */
    put(0x100, 0x200); put(0x108, 0xa5000000809e1730ull);   /* saved x29, x30 (PAC bits on top) */
    put(0x200, 0); put(0x208, 0x82908afc);
    c.x[0] = 0;
    int null_heap = hos_coop_site_heap_null(&c);
    int s1 = logged;
    c.x[0] = 0x3000;
    int made = hos_coop_site_heap_null(&c);
    int s2 = logged;
    for (int i = 0; i < 10; i++) { c.x[0] = 0; hos_coop_site_heap_null(&c); }
    printf("%%d %%d %%d %%d %%d %%llx %%llx %%llx %%llx\n", null_heap, s1, made, s2, logged, seen[0], seen[1], seen[2], seen[3]);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_null_heap_takes_the_null_return(self):
        _, text = read_patch("0009")
        c = added(text, "host/coop_bridge.c")
        c = c[c.index("/* 0076 (rows 448, 500)"):]
        out = build_run(HARNESS % c, "heap_guard_")[0].split()
        # null -> the null return (1), 1 line; made -> game code (0), no line; 10 more nulls -> capped at 8 lines in all
        self.assertEqual(out[:5], ["1", "1", "0", "1", "8"])
        self.assertEqual(out[5:9], ["3b", "1234", "809e1730", "82908afc"])


if __name__ == "__main__":
    unittest.main()
