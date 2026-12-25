"""Tests for hookshot/patches-v4 0100 (host/nvn_native.c, row 2367): a v4 pass draw job lets go of its slot only while
the slot names it, and its own context is read from its frame.

Row 2367: the game closed writing guest 0x148, the game's own line 0x80085390 in f_80084de0
("[[slot+0x38]+0x148] = [slot+0x30]") with [slot+0x38] 0: another job on the same slot had ended and cleared the slot it
took at its start, whoever the slot named by then. 0059 was to keep such jobs apart but read f_80084de0's context from
x24: a proc is called through a pointer, and the context holds X19 to X28 of no one in particular there.

The test reads the patch only (no Longshot source, no game): its header, its table of the end calls, and, where a C
compiler is found, the guard cut out of the patch's new text in a small harness whose guest window is host memory:
  - the own buffer of f_80084de0 comes from [sp+0x88] with x24 pointing at ANOTHER live command buffer (0059's read);
  - the counters line reads T from [sp+0xb0] and the slot from [context+0x170];
  - slot_unbind at the three Finalize calls: a slot that names the job is cleared and [context+0x170] zeroed (the
    game's own clear then finds no slot); a slot that names another job, or none, is left and a line says so; an End
    call unbinds nothing; f_8007b520's context is sp+0x70;
  - slot_rebind after f_80084de0's seven start calls: a slot naming no job is named the job's own again; one naming
    another job is left; a buffer that is not its context's own does nothing;
  - f_80bd2690's calls are off the table (0035's and 0059's answers stay).

    python tools/hookshot/tests/test_drawjob_slot_unbind_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches-v4")
NAME = "0100-coop-v4-drawjob-slot-unbind.patch"

# (lr of End, CommandMemoryUsed, ControlMemoryUsed, Finalize; (add, ctx_sp, t_sp); whether its Finalize unbinds)
JOBS = {
    "f_8006cd60": ((0x8006D82C, 0x8006D844, 0x8006D85C, 0x8006D8A8), (0x1B0, 0, 0), True),
    "f_8007b520": ((0x8007BC58, 0x8007BC70, 0x8007BC88, 0x8007BCCC), (0x1F8, 0, 0), True),
    "f_80084de0": ((0x8008678C, 0x800867A4, 0x800867BC, 0x800867FC), (0, 0x88, 0xB0), True),
    "f_80293890": ((0x80293BC8, 0x80293BE4, 0x80293BFC, 0x80293C3C), (0x1C8, 0, 0), False),
    "f_80457e68": ((0x80458084, 0x8045809C, 0x804580B4, 0x804580F4), (0x1B8, 0, 0), False),
}
START_CALLS = (0x800852C0, 0x800852E8, 0x80085314, 0x8008533C, 0x8008536C, 0x80085384, 0x80086E9C)


def patch_text():
    with open(os.path.join(PATCHES, NAME), encoding="utf-8") as f:
        return f.read()


def new_side(text):
    """The patch's new text, hunk by hunk (context and added lines)."""
    out = []
    for line in text[text.index("\ndiff --git"):].split("\n"):
        if line.startswith("@@"):
            out.append("/* hunk */")
        elif line.startswith("+") and not line.startswith("+++"):
            out.append(line[1:])
        elif line.startswith(" "):
            out.append(line[1:])
    return "\n".join(out) + "\n"


def cut(src, start, end_marker):
    i = src.index(start)
    j = src.index(end_marker, i) + len(end_marker)
    return src[i:j]


def find_cc():
    cc = os.environ.get("CC")
    if cc:
        return cc.split()
    for name in ("clang", "gcc", "cc"):
        p = shutil.which(name)
        if p:
            return [p]
    for p in (r"C:\Program Files\LLVM\bin\clang.exe", r"C:\msys64\ucrt64\bin\gcc.exe"):
        if os.path.exists(p):
            return [p]
    return None


class PatchText(unittest.TestCase):
    def setUp(self):
        self.text = patch_text()
        self.new = new_side(self.text)

    def test_base_and_only_the_host_file(self):
        self.assertIn("Base: Longshot v4.3.1 (d5018a967) + patches-v4 0001-0099.", self.text)
        self.assertEqual(re.findall(r"^diff --git a/(\S+)", self.text, re.M), ["host/nvn_native.c"])

    def test_table_rows(self):
        rows = re.findall(r"\{0x([0-9a-f]{8})u, (0x[0-9a-f]+|0), (0x[0-9a-f]+|0), (0x[0-9a-f]+|0), ([01])\}", self.new)
        got = [(int(lr, 16), (int(a, 16), int(c, 16), int(t, 16)), u == "1") for lr, a, c, t, u in rows]
        want = sorted((lr, place, unbind and lr == lrs[3]) for lrs, place, unbind in JOBS.values() for lr in lrs)
        self.assertEqual(got, want)

    def test_no_callee_saved_register_is_read(self):
        guard = cut(self.new, "static void draw_slots(", "slot_rebind(c, lr, x0);\n}\n")
        self.assertEqual(sorted(set(re.findall(r"c->x\[([^\]]+)\]", guard))), ["0", "30", "31"])
        self.assertNotIn("0x80bd26ecu", guard)

    def test_start_calls(self):
        body = cut(self.new, "static int slot_start_call(uint64_t lr) {", "\n}\n")
        self.assertEqual(tuple(int(x, 16) for x in re.findall(r"0x([0-9a-f]{8})ull", body)), START_CALLS)

    def test_no_game_site(self):
        self.assertNotIn("sites.toml", self.text)
        self.assertNotIn("nx2/", self.text)

    def test_lines_the_problem_report_reads(self):
        for words in ("at the job's end, not its context", "named no job at its start", "row 2367 guard"):
            self.assertIn(words, self.new)


HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
typedef long LONG; typedef long long LONG64;
static LONG64 InterlockedIncrement64(volatile LONG64 *p) { return ++*p; }
static LONG64 InterlockedExchange64(volatile LONG64 *p, LONG64 v) { LONG64 o = *p; *p = v; return o; }
static LONG64 InterlockedCompareExchange64(volatile LONG64 *p, LONG64 v, LONG64 c) { LONG64 o = *p; if (o == c) *p = v; return o; }
static char lines[64][500]; static int nlines;
static void hos_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(lines[nlines % 64], 500, f, a); va_end(a); nlines++; }
static int64_t now_ns = 1;
static int64_t hos_now_ns(void) { return now_ns; }
static void *hos_guest_range(uint64_t a, uint64_t n) { (void)n; return a >= 0x10000 ? (void *)(uintptr_t)a : NULL; }   /* (the first 64 KiB: unmapped) */
#define NVN_MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
typedef struct nvn_cmd_s { uint32_t magic, recording, slot, slot_pad; } nvn_cmd;
typedef struct { uint64_t x[32]; } Ctx;
#define CB(p) ((nvn_cmd *)(p))
#define P(i) ((void *)(uintptr_t)c->x[i])
#define RET(v) (c->x[0] = (uint64_t)(v))
static uint64_t h2g(const void *p) { return (uint64_t)(uintptr_t)p; }
typedef struct { const char *name; void (*fn)(Ctx *, void *); } nvn_impl;
static uint64_t empty_recording_handle(void) { return 0xe11e; }
/*CUT*/
static uint64_t got_x0; static int calls;
static void proc(Ctx *c, void *u) { (void)u; got_x0 = c->x[0]; calls++; RET(0x77); }
static const nvn_impl end_impl = {"nvnCommandBufferEndRecording", proc}, init_impl = {"nvnCommandBufferInitialize", proc},
                      fin_impl = {"nvnCommandBufferFinalize", proc}, beg_impl = {"nvnCommandBufferBeginRecording", proc};
static cmdbuf_proc endp = {&end_impl, 0}, initp = {&init_impl, 1}, finp = {&fin_impl, 0}, begp = {&beg_impl, 0};
static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); fails++; } } while (0)
static nvn_cmd *live(void *mem) { nvn_cmd *o = (nvn_cmd *)mem; memset(o, 0, sizeof *o); o->magic = NVN_MAGIC('C', 'M', 'D', 'B'); return o; }
static int saw(const char *words) { for (int i = 0; i < nlines && i < 64; i++) if (strstr(lines[i], words)) return 1; return 0; }
static void call(const cmdbuf_proc *p, Ctx *c, uint64_t x0, uint64_t lr) { c->x[0] = x0; c->x[30] = lr; calls = 0; got_x0 = ~0ull; now_ns += 20000000000ll; cmdbuf_null_guard(c, (void *)p); }
static uint64_t rd(const void *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static void wr(void *p, uint64_t v) { memcpy(p, &v, 8); }
/* a job's context: its buffer at +0x188 (named at +0xd8), the slot it took at +0x170 and +0x178 */
static nvn_cmd *bind(uint8_t *ctx, uint8_t *slot) {
    nvn_cmd *own = live(ctx + 0x188);
    wr(ctx + 0xd8, h2g(own)), wr(ctx + 0x170, h2g(slot)), wr(ctx + 0x178, h2g(slot)), wr(slot + 0x38, h2g(ctx));
    return own;
}
int main(void) {
    static _Alignas(16) uint8_t ctx[0x400], ctx2[0x400], frame[0x400], table[0x100], slots[4 * 0x98], other[0x100];
    Ctx c; memset(&c, 0, sizeof c);
    uint8_t *slot = slots + 0x98;   /* (slot index 1) */
    /* T: taken 202 of 200 a frame set, total 400, 2 frame sets, frame set 1 */
    { uint32_t taken = 202, total = 400; uint16_t per = 200, most = 168;
      memcpy(table + 0xb8, &taken, 4), memcpy(table + 0xd0, &total, 4), wr(table + 0xd8, h2g(slots));
      table[0xe0] = 2, table[0xe1] = 1, memcpy(table + 0xea, &per, 2), memcpy(table + 0xec, &most, 2); }
    /* f_80084de0's frame: the context at [sp+0x88], T at [sp+0xb0]; x24 and x25 hold what an earlier function left:
       ANOTHER live command buffer's context and 1 (row 2367's record) */
    nvn_cmd *own = bind(ctx, slot), *oth = live(other + 0x188);
    c.x[31] = h2g(frame), wr(frame + 0x88, h2g(ctx)), wr(frame + 0xb0, h2g(table));
    c.x[24] = h2g(other), c.x[25] = 1, c.x[20] = 1;
    /* 1. End on another job's buffer runs on the own one, found in the frame; the counters are T's */
    call(&endp, &c, h2g(oth), 0x8008678c);
    CHECK(calls == 1 && got_x0 == h2g(own) && saw("on another job's command buffer") && saw("row 1149 guard"));
    CHECK(saw("H1: the table ran out (taken 202 of 200 a frame set, total 400, most 168, frame set 1 of 2, slot index 1)"));
    CHECK(rd(slot + 0x38) == h2g(ctx) && rd(ctx + 0x170) == h2g(slot));   /* (an End call unbinds nothing) */
    /* a Finalized buffer answered as before, with real counters now */
    nlines = 0; oth->magic = 0; own->magic = 0; call(&endp, &c, h2g(oth), 0x8008678c);
    CHECK(calls == 0 && c.x[0] == 0xe11e && saw("with a finalized command buffer") && saw("taken 202 of 200"));
    own->magic = NVN_MAGIC('C', 'M', 'D', 'B');
    /* 2. Finalize: the slot names this job: cleared by the host, [context+0x170] 0 (the game's clear finds no slot) */
    nlines = 0; call(&finp, &c, h2g(own), 0x800867fc);
    CHECK(calls == 1 && got_x0 == h2g(own) && rd(slot + 0x38) == 0 && rd(ctx + 0x170) == 0 && rd(ctx + 0x178) == h2g(slot));
    CHECK(nlines == 0);
    /* the slot names another job by then: left to it, a line; this job's clear is still skipped */
    bind(ctx, slot); bind(ctx2, slot);
    call(&finp, &c, h2g(own), 0x800867fc);
    CHECK(calls == 1 && rd(slot + 0x38) == h2g(ctx2) && rd(ctx + 0x170) == 0 && rd(ctx2 + 0x170) == h2g(slot));
    CHECK(nlines == 1 && saw("at the job's end, not its context") && saw("row 2367 guard") && saw("slot index 1"));
    /* no slot taken (unbound already): nothing touched, nothing said */
    nlines = 0; call(&finp, &c, h2g(own), 0x800867fc);
    CHECK(rd(slot + 0x38) == h2g(ctx2) && nlines == 0);
    /* not a context (the pair differs): the game's lines as they are */
    wr(ctx + 0x170, h2g(slot)), wr(ctx + 0x178, 0), wr(slot + 0x38, h2g(ctx));
    call(&finp, &c, h2g(own), 0x800867fc);
    CHECK(rd(slot + 0x38) == h2g(ctx) && rd(ctx + 0x170) == h2g(slot));
    /* f_8007b520 (context sp+0x70) and f_8006cd60 (sp+0x28): their Finalize unbinds too; f_80457e68's does not */
    memset(frame, 0, sizeof frame); nvn_cmd *o2 = bind(frame + 0x70, slot);
    call(&finp, &c, h2g(o2), 0x8007bccc); CHECK(calls == 1 && rd(slot + 0x38) == 0 && rd(frame + 0x70 + 0x170) == 0);
    memset(frame, 0, sizeof frame); o2 = bind(frame + 0x28, slot);
    call(&finp, &c, h2g(o2), 0x8006d8a8); CHECK(calls == 1 && rd(slot + 0x38) == 0 && rd(frame + 0x28 + 0x170) == 0);
    memset(frame, 0, sizeof frame); o2 = bind(frame + 0x30, slot);
    call(&finp, &c, h2g(o2), 0x804580f4); CHECK(calls == 1 && rd(slot + 0x38) == h2g(frame + 0x30) && rd(frame + 0x30 + 0x170) == h2g(slot));
    /* f_8007b520's End with no buffer still runs on its own (sp + 0x1f8) */
    memset(frame, 0, sizeof frame); o2 = bind(frame + 0x70, slot);
    call(&endp, &c, 0, 0x8007bc58); CHECK(calls == 1 && got_x0 == h2g(o2));
    /* 3. the start calls of f_80084de0: a slot that names no job is named the job's own again, after the proc */
    memset(frame, 0, sizeof frame); wr(frame + 0xb0, h2g(table));
    own = bind(ctx, slot); wr(slot + 0x38, 0); nlines = 0;
    call(&begp, &c, h2g(own), 0x8008533c);
    CHECK(calls == 1 && got_x0 == h2g(own) && rd(slot + 0x38) == h2g(ctx) && saw("named no job at its start") && saw("taken 202 of 200"));
    static const uint64_t starts[] = {0x800852c0, 0x800852e8, 0x80085314, 0x8008533c, 0x8008536c, 0x80085384, 0x80086e9c};
    for (int i = 0; i < 7; i++) { wr(slot + 0x38, 0); call(i ? &begp : &initp, &c, h2g(own), starts[i]); CHECK(calls == 1 && rd(slot + 0x38) == h2g(ctx)); }
    /* a slot that names another job is left; a buffer that is not its context's own does nothing; another lr neither */
    bind(ctx2, slot); call(&begp, &c, h2g(own), 0x8008533c); CHECK(rd(slot + 0x38) == h2g(ctx2));
    wr(slot + 0x38, 0); wr(ctx + 0xd8, h2g(oth)); call(&begp, &c, h2g(own), 0x8008533c); CHECK(rd(slot + 0x38) == 0);
    wr(ctx + 0xd8, h2g(own)); call(&begp, &c, h2g(own), 0x80085340); CHECK(calls == 1 && rd(slot + 0x38) == 0);
    call(&begp, &c, 0, 0x8008533c); CHECK(calls == 0 && c.x[0] == 0 && rd(slot + 0x38) == 0);   /* (0035's answer, no fault) */
    /* 4. the table: sorted, f_80bd2690 off it (x19 is no one's): 0059's answer for a Finalized buffer, 0035's for none */
    for (size_t i = 1; i < sizeof own_ends / sizeof *own_ends; i++) CHECK(own_ends[i - 1].lr < own_ends[i].lr);
    CHECK(own_end_at(0x8008678c) && !own_end_at(0x80bd26ec) && !own_end_at(0x80bd275c) && !own_end_at(0x80086790));
    c.x[19] = h2g(ctx); oth->magic = NVN_MAGIC('C', 'M', 'D', 'B');
    call(&endp, &c, h2g(oth), 0x80bd26ec); CHECK(calls == 1 && got_x0 == h2g(oth));
    call(&endp, &c, 0, 0x80bd26ec); CHECK(calls == 0 && c.x[0] == 0xe11e);
    printf(fails ? "FAILED %d\n" : "ALL OK\n", fails);
    return fails != 0;
}
'''


class Harness(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = find_cc()

    def test_harness(self):
        if not self.cc:
            self.skipTest("no C compiler (CC, clang, gcc or cc)")
        src = new_side(patch_text())
        guard = cut(src, "typedef struct { volatile LONG64 last_ns, quiet; } cmdbuf_quiet;", "slot_rebind(c, lr, x0);\n}\n")
        self.assertNotIn("/* hunk */", guard)
        code = HARNESS.replace("/*CUT*/", guard)
        d = tempfile.mkdtemp()
        try:
            c_file, exe = os.path.join(d, "h.c"), os.path.join(d, "h.exe")
            with open(c_file, "w", encoding="utf-8") as f:
                f.write(code)
            r = subprocess.run(self.cc + ["-std=gnu11", "-w", "-o", exe, c_file], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("ALL OK", r.stdout)
        finally:
            shutil.rmtree(d, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
