"""Tests for patches-v4 0090 (coop.uiText.*, host/coop_bridge.c; fix-keyitems-ui-alloc-null-0144, owner crash 2026-12-20 on
the - menu's Key Items page): the ui2d text set-up f_81514300 never tests the layout allocate callback's answer
(f_81549520). On 0 the item is skipped (jump to the loop's next item, +0x174) or, for the item table, the set-up returns
(+0x410); one log line per text set names the size, the allocator and its heap's free bytes.

Reads hookshot/patches-v4 only (no Longshot source, no game): the sites (signature words decoded: the bl to f_81549520 and
the instructions the jumps skip), their wiring and, where a C compiler is found, the handlers' C in a small harness.

    python tools/hookshot/tests/test_ui_text_alloc_guard.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")
FN = 0x81514300          # f_81514300, the text set-up
ALLOC = 0x81549520       # f_81549520, the trampoline to the layout's allocate callback


def read_patch(prefix):
    name = next(n for n in sorted(os.listdir(PATCHES_V4)) if n.startswith(prefix + "-"))
    with open(os.path.join(PATCHES_V4, name), encoding="utf-8") as f:
        return name, f.read()


def added(text, path):
    out, on = [], False
    for line in text.split("\n"):
        if line.startswith("diff --git "):
            on = line.endswith(" b/" + path)
            continue
        if on and line.startswith("+") and not line.startswith("+++"):
            out.append(line[1:])
    return "\n".join(out) + "\n"


def site_rows(text):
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
    return {r["name"].strip('"'): r for r in rows}


def words_of(sig):
    return [int(w, 16) for w in sig.strip('"').split()]


def bl_target(pc, w):
    imm = w & 0x3FFFFFF
    imm -= (1 << 26) if imm & (1 << 25) else 0
    return pc + imm * 4


class SiteTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0090")
        self.rows = site_rows(self.text)

    def test_three_sites_in_the_text_set_up(self):
        self.assertEqual(sorted(self.rows), ["coop.uiText.itemAsk", "coop.uiText.itemNull", "coop.uiText.tableNull"])
        for r in self.rows.values():
            self.assertEqual(r["builds.e0f3ccfa"], '{ fn = "f_81514300" }')
            self.assertEqual(len(words_of(r["signature"])), 3)

    def test_item_null_jumps_to_the_next_item(self):
        r = self.rows["coop.uiText.itemNull"]
        self.assertEqual((r["at"], r["engine"]), ('"jump"', '"hos_coop_site_ui_text_item_null"'))
        self.assertEqual((int(r["signature_offset"], 16), int(r["offset"], 16), int(r["to"], 16)), (0x3F8, 0x3FC, 0x174))
        sig = words_of(r["signature"])
        self.assertEqual(bl_target(FN + 0x3F8, sig[0]), ALLOC)     # bl f_81549520: the item's work buffer
        self.assertEqual(sig[1:], [0xF9404288, 0xF8377900])        # ldr x8, [x20, #0x80]; str x0, [x8, x23, lsl #3]

    def test_table_null_takes_the_epilogue(self):
        r = self.rows["coop.uiText.tableNull"]
        self.assertEqual((r["at"], r["engine"]), ('"jump"', '"hos_coop_site_ui_text_table_null"'))
        self.assertEqual((int(r["signature_offset"], 16), int(r["offset"], 16), int(r["to"], 16)), (0x70, 0x74, 0x410))
        sig = words_of(r["signature"])
        self.assertEqual(bl_target(FN + 0x70, sig[0]), ALLOC)      # bl f_81549520: the item table
        self.assertEqual(sig[1:], [0xAA0003F8, 0x2A1F03E1])        # mov x24, x0; mov w1, wzr (the memset's args)

    def test_item_ask_is_before_the_call(self):
        r = self.rows["coop.uiText.itemAsk"]
        self.assertEqual((r["at"], int(r["signature_offset"], 16), int(r["offset"], 16)), ('"before"', 0x3F0, 0x3F4))
        sig = words_of(r["signature"])
        self.assertEqual(sig[:2], [0x528000E6, 0x2A1F03E5])        # mov w6, #7; mov w5, wzr
        self.assertEqual(bl_target(FN + 0x3F8, sig[2]), ALLOC)

    def test_wired(self):
        owners = added(self.text, "builder/crates/sites/tests/site_owners.txt").split("\n")
        engine = added(self.text, "game/crates/game-core/src/engine.rs")
        ffi = added(self.text, "game/crates/host-sys/src/ffi.rs")
        rs = added(self.text, "game/crates/host-sys/src/sites.rs")
        header = added(self.text, "host/game_host.h")
        for name, r in self.rows.items():
            eng = r["engine"].strip('"')
            self.assertIn("%s\tcore" % name, owners)
            self.assertIn('site: "%s"' % name, engine)
            self.assertIn("pub fn %s(c: *mut Ctx) -> c_int;" % eng, ffi)
            self.assertIn("pub unsafe extern \"C\" fn %s(_: *mut Ctx) -> c_int { 0 }" % eng, ffi)
            self.assertIn("=> %s;" % eng, rs)
            self.assertIn("int %s(Ctx *c);" % eng, header)


HARNESS = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
#define COOP_NULL_BELOW 0x100000ull
static uint8_t mem[0x10000];
#define A64_PTR(a) (mem + (uint32_t)((a) - COOP_NULL_BELOW))
static int64_t clock_ns;
int hos_mem_mapped(uint64_t a, uint64_t n) { return a >= COOP_NULL_BELOW && a + n <= COOP_NULL_BELOW + sizeof mem; }
int64_t hos_now_ns(void) { return clock_ns; }
static int lines;
static char last[1024];
void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(last, sizeof last, fmt, ap); va_end(ap); lines++;
}
static void put(uint64_t a, uint64_t v) { memcpy(A64_PTR(a), &v, 8); }
%s
int main(void) {
    const uint64_t ctx = 0x100100, obj = 0x100200, heap = 0x100400, name = 0x100800;
    put(ctx + 0x18, 0x81505930); put(ctx + 0x20, obj);
    put(obj, 0x81000000); put(obj + 8, heap);                       /* (a wrapper holding the heap at +8) */
    put(heap, 0x80020000ull + 0x4bf7400ull);                        /* Frame heap */
    put(heap + 0x20, name); memcpy(A64_PTR(name), "ImportantMenu_00", 17);
    put(heap + 0x30, 0x10000); put(heap + 0xb0, 0x5000); put(heap + 0xb8, 0x5100);
    Ctx c; memset(&c, 0, sizeof c);
    c.x[19] = ctx; c.x[20] = 0x101000; c.x[22] = 9; c.x[23] = 6; c.x[1] = 0x1a0;
    printf("ask %%d\n", hos_coop_site_ui_text_item_ask(&c));
    c.x[1] = 0; c.x[0] = 0x123450;
    { int r = hos_coop_site_ui_text_item_null(&c); printf("given %%d %%d\n", r, lines); }
    c.x[0] = 0;
    { int r = hos_coop_site_ui_text_item_null(&c); printf("null %%d %%d\n", r, lines); }
    printf("line %%s\n", last);
    clock_ns += 1000000000ll;
    { int r = hos_coop_site_ui_text_item_null(&c); printf("again %%d %%d\n", r, lines); }
    clock_ns += 2000000000ll;
    { int r = hos_coop_site_ui_text_item_null(&c); printf("later %%d %%d\n", r, lines); }
    c.x[20] = 0x102000; c.x[23] = 72; put(obj + 8, 0);
    { int r = hos_coop_site_ui_text_table_null(&c); printf("table %%d %%d\n", r, lines); }
    printf("line %%s\n", last);
    return 0;
}
"""


def find_cc():
    for name in ("cc", "gcc", "clang"):
        p = shutil.which(name)
        if p:
            return p
    return None


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerTest(unittest.TestCase):
    def test_the_handlers(self):
        _, text = read_patch("0090")
        c = added(text, "host/coop_bridge.c")
        d = tempfile.mkdtemp(prefix="uitext")
        try:
            src, exe = os.path.join(d, "t.c"), os.path.join(d, "t.exe" if os.name == "nt" else "t")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS % c)
            subprocess.run([find_cc(), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.strip().split("\n")
        finally:
            shutil.rmtree(d, ignore_errors=True)
        self.assertEqual(out[0], "ask 0")
        self.assertEqual(out[1], "given 0 0")              # an answer: the game's own path, no line
        self.assertEqual(out[2], "null 1 1")               # 0: the jump to the next item, one line
        self.assertIn("a text item's work buffer: the layout's allocation of 416 B came back empty", out[3])
        self.assertIn('heap 0x100400 "ImportantMenu_00" 65536 B, free 256 B', out[3])
        self.assertIn("allocate fn 0x81505930, its object 0x100200", out[3])
        self.assertIn("text set 0x101000, item 6 of 9", out[3])
        self.assertEqual(out[4], "again 1 1")              # the same set within 2 s: skipped, no second line
        self.assertEqual(out[5], "later 1 2")
        self.assertEqual(out[6], "table 1 3")
        self.assertIn("the text set's item table: the layout's allocation of 72 B", out[7])
        self.assertIn("no heap of the game's classes", out[7])


if __name__ == "__main__":
    unittest.main()
