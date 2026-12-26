"""Tests for hookshot/patches-v4 0106 (fix-create-oom-guard-v4-0152, rows 2571 and v0.14.3's four; v3's patch 0094): an
actor's effect-user memory its heap cannot give is asked of the heap's parents, then of the game's default heap, and an
array no heap gave is not bound.

Checked on the patch's text: every tryAlloc of the set-up is a replace site of the one handler (the list below is the
whole of f_808c5690, f_808915c0, f_808919c0, f_80891c40 and f_80892800's `blr x8` behind `ldr x8, [x8, #0x30]`), the jump
site's place and way out, and each site's rows (engine.rs, site_owners.txt, sites.rs, ffi.rs and its stub, game_host.h).
Then the C itself, cut out of the patch and run on a small guest memory with heaps that are full or not. The signatures'
uniqueness on the game's main is tools/hookshot/check_site_signatures.py (it needs a builder work dir).

    python tools/hookshot/tests/test_create_oom_guard_v4.py
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_copy_ctx_v4 import V4, MAIN, added, file_part, read  # noqa: E402

PATCH = "0106-coop-v4-create-oom-guard.patch"
ALLOCS = {0x8A5690: [0x8A56F0], 0x8715C0: [0x871814], 0x8719C0: [0x871A40, 0x871B34],
          0x871C40: [0x871CBC, 0x871DA8, 0x871EBC, 0x872130, 0x87219C, 0x872208, 0x8722A4, 0x872578, 0x872650, 0x872770],
          0x872800: [0x872850]}
BLR_X8 = "d63f0100"

HARNESS = r'''
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x10000];                       /* guest 0x200000.. ; the HeapMgr's pointer is answered below */
static uint64_t mgr = 0x20f000;
static uint64_t *at(uint64_t a) { return (uint64_t *)(mem + (a - 0x200000)); }
static uint64_t coop_ui_u64(uint64_t a) {
    if (a == 0x80020000ull + 0x4e7f498ull) return mgr;
    return a >= 0x200000 && a + 8 <= 0x210000 ? *at(a) : 0;
}
static char said[4096];
static void hos_log(const char *f, ...) { va_list v; va_start(v, f); vsnprintf(said, sizeof said, f, v); va_end(v); }
static uint64_t asked[16], want[16]; static int asks;
/* a heap: [0] its vtable, +0x38 its parent, +0x100 its free bytes; vtable +0x30 tryAlloc (fn 0x111), +0x80 free (0x222) */
static int game_run(Ctx *c, uint64_t fn) {
    const uint64_t h = c->x[0];
    if (fn == 0x222) { c->x[0] = *at(h + 0x100); return 1; }
    if (fn != 0x111) return 0;
    asked[asks] = h, want[asks++] = c->x[1] << 8 | c->x[2];
    c->x[0] = *at(h + 0x100) >= c->x[1] ? h + 0x800 : 0;
    c->x[1] = c->x[2] = c->x[8] = c->x[30] = 0xdead;   /* (a call keeps none of these) */
    return 1;
}
@CODE@
#define EXPECT(e) do { if (!(e)) { printf("FAIL line %d: %s\n", __LINE__, #e); bad = 1; } } while (0)
static int bad;
static void heap(uint64_t h, uint64_t up, uint64_t room) { *at(h) = 0x208000; *at(h + 0x38) = up; *at(h + 0x100) = room; }
static Ctx call(uint64_t h, uint64_t size) {
    Ctx c; memset(&c, 0, sizeof c); asks = 0; said[0] = 0;
    c.x[0] = h, c.x[1] = size, c.x[2] = 8, c.x[8] = 0x111, c.x[19] = 77, c.x[30] = 0x80891a44;
    EXPECT(hos_coop_site_create_alloc(&c) == 0);
    EXPECT(c.x[19] == 77);
    return c;
}
int main(void) {
    *at(0x208030) = 0x111, *at(0x208080) = 0x222;
    *at(0x20f008) = 0x203000;                       /* HeapMgr + 8: the default heap */
    heap(0x201000, 0x202000, 0x1000), heap(0x202000, 0x203000, 0x100000), heap(0x203000, 0, 0x100000);
    Ctx c = call(0x201000, 0x30);                   /* room: the game's own call alone, no line */
    EXPECT(c.x[0] == 0x201800 && asks == 1 && !said[0]);
    heap(0x201000, 0x202000, 0);                    /* full: its parent, same size and alignment */
    c = call(0x201000, 0x30);
    EXPECT(c.x[0] == 0x202800 && asks == 2 && asked[1] == 0x202000 && want[1] == 0x3008 && c.x[30] == 0x80891a44);
    EXPECT(strstr(said, "coop: create: ") && strstr(said, "(48 bytes)") && strstr(said, "made in heap 0x202000"));
    heap(0x202000, 0x203000, 0x2000);               /* the parent short of room to spare: passed, the next one up */
    c = call(0x201000, 0x30);
    EXPECT(c.x[0] == 0x203800 && asks == 2 && asked[1] == 0x203000);
    heap(0x201000, 0, 0);                           /* no parent: the default heap */
    c = call(0x201000, 0x78);
    EXPECT(c.x[0] == 0x203800 && asks == 2);
    heap(0x203000, 0, 0);                           /* nothing anywhere: 0, said so, never a heap's address */
    c = call(0x201000, 0x78);
    EXPECT(c.x[0] == 0 && strstr(said, "no heap had room"));
    c = call(0x203000, 0x78);                       /* the default heap itself: asked once */
    EXPECT(c.x[0] == 0 && asks == 1);
    mgr = 0; c = call(0x201000, 0x78); EXPECT(c.x[0] == 0);
    /* the bind: x27 the entry {count, array, count, array, bound} */
    memset(&c, 0, sizeof c); c.x[27] = 0x20a000; c.x[24] = 3; c.x[22] = 2; c.x[8] = 5;
    *at(0x20a008) = 0x201800, *at(0x20a018) = 0x201900;
    EXPECT(hos_coop_site_create_no_bind(&c) == 0 && c.x[8] == 5);
    *at(0x20a018) = 0; EXPECT(hos_coop_site_create_no_bind(&c) == 1 && c.x[8] == 0);
    c.x[22] = 0; EXPECT(hos_coop_site_create_no_bind(&c) == 0);
    *at(0x20a008) = 0; *at(0x20a020) = 0x7701; EXPECT(hos_coop_site_create_no_bind(&c) == 1 && c.x[8] == 1);
    c.x[24] = 0xffffffffull; EXPECT(hos_coop_site_create_no_bind(&c) == 0);   /* (a count below 1: no array asked) */
    if (!bad) puts("ok");
    return bad;
}
'''


def rows(text):
    """The [[site]] rows the patch adds: {name: {key: value}} (values as written, quotes off)."""
    out = {}
    for part in added(file_part(text, "game/sites/sites.toml")).split("[[site]]")[1:]:
        r = dict(re.findall(r'^(\w[\w.]*) = "?(.*?)"?(?:\s+#.*)?$', part, re.M))
        out[r["name"]] = r
    return out


def compiler():
    for cc in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if cc and shutil.which(cc):
            return shutil.which(cc)
    return None


class CreateOomGuardV4(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = read(os.path.join(V4, PATCH))
        cls.rows = rows(cls.text)

    def test_every_alloc_of_the_set_up_is_a_site(self):
        want = {"coop.create.at%x" % a: (f, a) for f, places in ALLOCS.items() for a in places}
        self.assertEqual(set(self.rows), set(want) | {"coop.create.noBind"})
        for name, (f, a) in want.items():
            r = self.rows[name]
            self.assertEqual((r["at"], r["engine"]), ("replace", "hos_coop_site_create_alloc"), name)
            self.assertIn('fn = "f_%x", offset = %#x }' % (MAIN + f, a - f), r["builds.e0f3ccfa"], name)
            words = r["signature"].split()
            self.assertEqual(words[(a - f - int(r["signature_offset"], 16)) // 4], BLR_X8, name)

    def test_the_bind_s_way_out(self):
        r = self.rows["coop.create.noBind"]
        self.assertEqual((r["at"], r["offset"], r["to"]), ("jump", "0x108", "0x124"))
        self.assertIn('fn = "f_808919c0"', r["builds.e0f3ccfa"])

    def test_the_file_ends_with_a_newline(self):
        # (without it git apply calls the patch corrupt, and the v4 tree is not made)
        self.assertTrue(self.text.endswith("\n"))

    def test_each_site_is_wired(self):
        engine = added(file_part(self.text, "game/crates/game-core/src/engine.rs"))
        owners = added(file_part(self.text, "builder/crates/sites/tests/site_owners.txt")).split("\n")
        fns = {"hos_coop_site_create_alloc": "create_alloc", "hos_coop_site_create_no_bind": "create_no_bind"}
        for name, r in self.rows.items():
            self.assertIn(name + "\tcore", owners)
            self.assertIn('site: "%s", handler: Handler::C(host_sys::sites::%s())' % (name, fns[r["engine"]]), engine)
        ffi = added(file_part(self.text, "game/crates/host-sys/src/ffi.rs"))
        for c, fn in fns.items():
            self.assertIn("%s => %s;" % (fn, c), added(file_part(self.text, "game/crates/host-sys/src/sites.rs")))
            self.assertIn("pub fn %s(c: *mut Ctx)" % c, ffi)
            self.assertIn('pub unsafe extern "C" fn %s(_: *mut Ctx)' % c, ffi)
            self.assertIn("\nint %s(Ctx *c);" % c, "\n" + added(file_part(self.text, "host/game_host.h")))

    @unittest.skipUnless(compiler(), "no C compiler")
    def test_the_handlers_on_full_heaps(self):
        code = added(file_part(self.text, "host/coop_bridge.c"))
        d = tempfile.mkdtemp(prefix="create_oom_v4_")
        try:
            src, exe = os.path.join(d, "t.c"), os.path.join(d, "t.exe" if os.name == "nt" else "t")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS.replace("@CODE@", code))
            subprocess.run([compiler(), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
            r = subprocess.run([exe], capture_output=True, text=True)
        finally:
            shutil.rmtree(d, ignore_errors=True)
        self.assertEqual((r.returncode, r.stdout.strip()), (0, "ok"))


if __name__ == "__main__":
    unittest.main()
