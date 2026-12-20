"""Tests for hookshot/patches-v4 0059 (host/nvn_native.c, row 1149): a v4 pass draw job ends its own command buffer, and
a command buffer's segment goes back to the pool once.

Row 1149: the game closed reading 0x800000002, a recording's first header {2 NOP_BEGIN, 8} followed as a free-list link
of the host's block pool: one segment put twice. cmd_release put it with no lock before it emptied the record, and two
draw jobs on one slot (0035's H1/H2) both ended the later job's buffer from two threads.

The test reads the patch only (no Longshot source, no game): its header and its table of the 24 end calls (six jobs,
four calls each, the own place each job keeps), and, where a C compiler is found, the patched functions cut out of the
patch's new text (pool_get with its link check, cmd_release, the guard) in a small harness with stub locks and a guest
window that is host memory:
  - two releases of one object (Finalize + Finalize, Finalize + Initialize) put its segment once and free its slot once;
    a stale slot number (another object's record) puts nothing; the race (a second release between the first's owner
    check and its clear, modelled by running it inside the first one's put) puts once (on the old order: twice);
  - pool_get: a good link is followed, a link of 0x800000002 (or below 64 KiB, or not 8-aligned) logs one line, drops the
    list and takes the block from the heap;
  - the guard: at a known end call a call on another buffer (0 too) runs on the job's own (x24+0x188, sp+0x1f8, ...)
    when that one is live, and logs; on its own it runs as before with no line; a Finalized object answers as none
    (EndRecording the empty recording), Initialize runs on it; an unknown return address keeps 0035's answer.

    python tools/hookshot/tests/test_drawjob_own_cmdbuf_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches-v4")
NAME = "0059-coop-v4-drawjob-own-cmdbuf.patch"

# (the job's end calls, read from the game's code: End, CommandMemoryUsed, ControlMemoryUsed, Finalize; the own place)
JOBS = {
    "f_8006cd60": ((0x8006D82C, 0x8006D844, 0x8006D85C, 0x8006D8A8), (31, 0x1B0)),
    "f_8007b520": ((0x8007BC58, 0x8007BC70, 0x8007BC88, 0x8007BCCC), (31, 0x1F8)),
    "f_80084de0": ((0x8008678C, 0x800867A4, 0x800867BC, 0x800867FC), (24, 0x188)),
    "f_80293890": ((0x80293BC8, 0x80293BE4, 0x80293BFC, 0x80293C3C), (31, 0x1C8)),
    "f_80457e68": ((0x80458084, 0x8045809C, 0x804580B4, 0x804580F4), (31, 0x1B8)),
    "f_80bd2690": ((0x80BD26EC, 0x80BD2704, 0x80BD271C, 0x80BD275C), (19, 0x188)),
}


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

    def test_base_and_only_the_host_file(self):
        self.assertIn("Base: Longshot v4.2.0 (2843429fd) + patches-v4 0001-0058.", self.text)
        self.assertEqual(re.findall(r"^diff --git a/(\S+)", self.text, re.M), ["host/nvn_native.c"])

    def test_table_holds_the_24_end_calls_sorted(self):
        rows = re.findall(r"\{0x([0-9a-f]{8})u, (\d+), (\d+), (\d+), 0x([0-9a-f]+)\}", new_side(self.text))
        got = [(int(lr, 16), int(base), int(add, 16)) for lr, base, _t, _s, add in rows]
        want = sorted((lr, base, add) for lrs, (base, add) in JOBS.values() for lr in lrs)
        self.assertEqual(got, want)

    def test_release_puts_after_the_lock(self):
        body = cut(new_side(self.text), "static void cmd_release(nvn_cmd *o) {", "\n}\n")
        self.assertLess(body.index("ReleaseSRWLockExclusive(&cmd_lock)"), body.index("pool_put("))
        self.assertLess(body.index("AcquireSRWLockExclusive(&cmd_lock)"), body.index("r->owner == h2g(o)"))

    def test_no_game_site(self):
        self.assertNotIn("sites.toml", self.text)
        self.assertNotIn("nx2/", self.text)

    def test_lines_the_problem_report_reads(self):
        for words in ("on another job's command buffer", "with a finalized command buffer", "is not a block"):
            self.assertIn(words, self.text)


HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
typedef long LONG; typedef long long LONG64; typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static LONG64 InterlockedIncrement64(volatile LONG64 *p) { return ++*p; }
static LONG64 InterlockedDecrement64(volatile LONG64 *p) { return --*p; }
static LONG64 InterlockedAdd64(volatile LONG64 *p, LONG64 v) { return *p += v; }
static LONG64 InterlockedExchange64(volatile LONG64 *p, LONG64 v) { LONG64 o = *p; *p = v; return o; }
static LONG64 InterlockedCompareExchange64(volatile LONG64 *p, LONG64 v, LONG64 c) { LONG64 o = *p; if (o == c) *p = v; return o; }
static char lines[64][400]; static int nlines;
static void hos_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(lines[nlines % 64], 400, f, a); va_end(a); nlines++; }
static int64_t now_ns = 1;
static int64_t hos_now_ns(void) { return now_ns; }
static void *hos_xmalloc(size_t n, const char *w) { (void)w; return malloc(n < 16 ? 16 : n); }
static void *hos_xrealloc(void *p, size_t n, const char *w) { (void)w; return realloc(p, n); }
static void *hos_guest_range(uint64_t a, uint64_t n) { (void)n; return a >= 0x10000 ? (void *)(uintptr_t)a : NULL; }   /* (the first 64 KiB: unmapped) */
#define NVN_MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
typedef struct nvn_cmd_s { uint32_t magic, recording, slot, slot_pad; } nvn_cmd;
typedef struct { uint64_t x[32]; } Ctx;
#define CB(p) ((nvn_cmd *)(p))
#define P(i) ((void *)(uintptr_t)c->x[i])
#define RET(v) (c->x[0] = (uint64_t)(v))
static uint64_t h2g(const void *p) { return (uint64_t)(uintptr_t)p; }
typedef struct { const char *name; void (*fn)(Ctx *, void *); } nvn_impl;
/* the pool */
#define POOL_MIN 6
#define POOL_MAX 26
static SRWLOCK pool_lock = SRWLOCK_INIT;
static void *pool_head[POOL_MAX + 1];
static uint64_t pool_bytes[POOL_MAX + 1];
static int pool_off(void) { return 0; }
static unsigned pool_class(size_t n) { unsigned c = POOL_MIN; while (c <= POOL_MAX && ((size_t)1 << c) < n) c++; return c; }
static void *puts_[16]; static int nputs;
static void cmd_release(struct nvn_cmd_s *o);
static void *reenter;   /* (another thread's release of the same object, run inside this one's put: the old race) */
static void pool_put(void *b, unsigned cls) {
    (void)cls;
    if (b) puts_[nputs++ % 16] = b;
    if (reenter) { void *o = reenter; reenter = NULL; cmd_release(o); }
}
/* the command buffer table */
typedef struct { uint64_t owner; uint8_t *seg, *cur, *end; uint64_t *progs; } cmd_rec;   /* (progs: Longshot 4.2.0's program list, none here) */
#define PSEEN 1
static void rec_progs_let_go(cmd_rec *r) { (void)r; }
static cmd_rec recs[8];
static SRWLOCK cmd_lock = SRWLOCK_INIT;
static uint32_t *cmd_free; static size_t ncmd_free, cap_cmd_free;
static cmd_rec *cmd_slot(uint32_t s) { return s && s < 8 ? &recs[s] : NULL; }
static volatile LONG64 seg_bytes, seg_count;
static uint64_t empty_recording_handle(void) { return 0xe11e; }
/*CUT*/
static uint64_t got_x0; static int calls;
static void proc(Ctx *c, void *u) { (void)u; got_x0 = c->x[0]; calls++; RET(0x77); }
static const nvn_impl end_impl = {"nvnCommandBufferEndRecording", proc}, init_impl = {"nvnCommandBufferInitialize", proc},
                      fin_impl = {"nvnCommandBufferFinalize", proc};
static cmdbuf_proc endp = {&end_impl, 0}, initp = {&init_impl, 1}, finp = {&fin_impl, 0};
static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); fails++; } } while (0)
static nvn_cmd *live(void *mem) { nvn_cmd *o = (nvn_cmd *)mem; memset(o, 0, sizeof *o); o->magic = NVN_MAGIC('C', 'M', 'D', 'B'); return o; }
static int saw(const char *words) { for (int i = 0; i < nlines && i < 64; i++) if (strstr(lines[i], words)) return 1; return 0; }
static void call(const cmdbuf_proc *p, Ctx *c, uint64_t x0, uint64_t lr) { c->x[0] = x0; c->x[30] = lr; calls = 0; got_x0 = ~0ull; now_ns += 20000000000ll; cmdbuf_null_guard(c, (void *)p); }
int main(void) {
    /* 1. two releases of one object: one put, one free slot */
    nvn_cmd a = {0}; uint8_t seg[64];
    recs[1].owner = h2g(&a), recs[1].seg = seg, recs[1].end = seg + 64, a.slot = 1;
    cmd_release(&a); cmd_release(&a);
    CHECK(nputs == 1 && puts_[0] == seg); CHECK(ncmd_free == 1 && cmd_free[0] == 1); CHECK(a.slot == 0 && recs[1].owner == 0);
    /* Finalize + Initialize (the slot taken again by another object meanwhile): the stale number puts nothing */
    nvn_cmd b = {0}; uint8_t seg2[64];
    recs[1].owner = h2g(&b), recs[1].seg = seg2, recs[1].end = seg2 + 64, b.slot = 1;
    a.slot = 1; cmd_release(&a);
    CHECK(nputs == 1 && a.slot == 0 && recs[1].owner == h2g(&b) && recs[1].seg == seg2);
    cmd_release(&b); CHECK(nputs == 2 && puts_[1] == seg2);
    /* the race: a second release of the same object while the first is between its owner check and its clear
       (modelled by running it inside the first one's put; on the old order both put the segment) */
    nvn_cmd r2 = {0}; uint8_t seg3[64];
    recs[2].owner = h2g(&r2), recs[2].seg = seg3, recs[2].end = seg3 + 64, r2.slot = 2;
    reenter = &r2; cmd_release(&r2);
    CHECK(nputs == 3 && puts_[2] == seg3 && ncmd_free == 3);
    /* 2. pool_get: a good link followed, a bad one dropped */
    unsigned cls; void **x = malloc(64), **y = malloc(64);
    x[0] = y, y[0] = NULL; pool_head[6] = x, pool_bytes[6] = 128;
    CHECK(pool_get(64, &cls, "t") == x && pool_head[6] == y && pool_bytes[6] == 64);
    y[0] = (void *)(uintptr_t)0x800000002ull;
    int before = nlines; void *got = pool_get(64, &cls, "t");
    CHECK(got != y && got != NULL && pool_head[6] == NULL && pool_bytes[6] == 0);
    CHECK(nlines == before + 1 && saw("nvn: pool class 6 link 0x800000002 is not a block"));
    CHECK(!pool_link_ok(0x8000) && !pool_link_ok(0x100004) && pool_link_ok(0) && pool_link_ok(0x100008));
    /* 3. own_end_at */
    CHECK(own_end_at(0x8008678c) && !own_end_at(0x80086790) && !own_end_at(0x80000000) && !own_end_at(0x8007bc5c));
    for (size_t i = 1; i < sizeof own_ends / sizeof *own_ends; i++) CHECK(own_ends[i - 1].lr < own_ends[i].lr);
    /* 4. the guard: f_80084de0's End with another job's buffer runs on its own (x24 + 0x188) */
    Ctx c; memset(&c, 0, sizeof c);
    static uint8_t ctx[0x400], other[0x100], stack[0x400];
    nvn_cmd *own = live(ctx + 0x188), *oth = live(other);
    c.x[24] = h2g(ctx);
    call(&endp, &c, h2g(oth), 0x8008678c);
    CHECK(calls == 1 && got_x0 == h2g(own) && saw("on another job's command buffer") && saw("row 1149 guard"));
    before = nlines; call(&endp, &c, h2g(own), 0x8008678c);
    CHECK(calls == 1 && got_x0 == h2g(own) && nlines == before);
    call(&finp, &c, 0, 0x800867fc);
    CHECK(calls == 1 && got_x0 == h2g(own));
    /* the own one not live: nothing redirected; the other live one passes, a dead one answers as none */
    own->magic = 0; call(&endp, &c, h2g(oth), 0x8008678c); CHECK(calls == 1 && got_x0 == h2g(oth));
    oth->magic = 0; call(&endp, &c, h2g(oth), 0x8008678c);
    CHECK(calls == 0 && c.x[0] == 0xe11e && saw("with a finalized command buffer"));
    call(&finp, &c, h2g(oth), 0x80001234); CHECK(calls == 0 && c.x[0] == 0);
    call(&initp, &c, h2g(oth), 0x80001234); CHECK(calls == 1 && got_x0 == h2g(oth));
    /* 0035's none, an unknown lr */
    call(&endp, &c, 0, 0x80001234); CHECK(calls == 0 && c.x[0] == 0xe11e && saw("with no command buffer"));
    /* f_8007b520 (row 502): the own buffer is sp + 0x1f8, x0 0 */
    nvn_cmd *own2 = live(stack + 0x1f8); c.x[31] = h2g(stack);
    call(&endp, &c, 0, 0x8007bc58); CHECK(calls == 1 && got_x0 == h2g(own2));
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
        pool = cut(src, "static int pool_link_ok(", "return b ? b : hos_xmalloc((size_t)1 << c, what);\n}\n")
        rel = cut(src, "static void cmd_release(nvn_cmd *o) {", "\n}\n")
        guard = cut(src, "typedef struct { volatile LONG64 last_ns, quiet; } cmdbuf_quiet;", "    RET(answer);\n}\n")
        for part in (pool, rel, guard):
            self.assertNotIn("/* hunk */", part)
        code = HARNESS.replace("/*CUT*/", pool + rel + guard)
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
