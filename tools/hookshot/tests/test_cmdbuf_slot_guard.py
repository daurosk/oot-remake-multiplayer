"""Tests for patches-v4 0035 (host/nvn_native.c cmdbuf_null_guard; row 502, a crash as a player puts on the Goron or Zora
Tunic in co-op): a command buffer call with no command buffer is answered as by a buffer with nothing in it, instead of
CB(P(0)) crashing on a null host pointer. Two pass-draw jobs (f_8007b520) on slot 0 at once: the first to finish clears
it and the second ends no command buffer. EndRecording answers one empty recording, every other nvnCommandBuffer* proc
answers 0; one log line at most every 10 s (the others counted); no game site is made (sites inside the job functions lost
the GPU device on v4).

The rule that each draw job ends its OWN command buffer is patches-v4 0059's: tools/hookshot/tests/test_drawjob_own_cmdbuf_v4.py.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the patch's files and the hook in
nvn_native_proc, and, where a C compiler is found, the guard's C (cmdbuf_null_log + cmdbuf_null_guard cut out of the
patch) in a small harness with stub locks and clock.

    python tools/hookshot/tests/test_cmdbuf_slot_guard.py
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


class PatchTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0035")
        self.c = added(self.text, "host/nvn_native.c")

    def test_host_only_no_game_site(self):
        files = re.findall(r"^diff --git a/(\S+) b/", self.text, re.M)
        self.assertEqual(files, ["host/nvn_native.c"])

    def test_every_command_buffer_proc_goes_through_the_guard(self):
        self.assertIn('strncmp(f->name, "nvnCommandBuffer", 16) ? hos_hostcall(f->name, f->fn, NULL)', self.c)
        self.assertIn("hos_hostcall(f->name, cmdbuf_null_guard, (void *)f)", self.c)

    def test_a_live_buffer_runs_as_before_a_null_one_is_answered(self):
        self.assertIn("if (c->x[0]) { f->fn(c, NULL); return; }", self.c)
        self.assertIn('strcmp(f->name, "nvnCommandBufferEndRecording") ? 0 : empty_recording_handle()', self.c)
        self.assertIn("RET(answer);", self.c)
        # the empty recording: BEGIN, END; a live handle never swept
        self.assertIn("put_hdr(two, NOP_BEGIN, 8);", self.c)
        self.assertIn("put_hdr(two + 8, NOP_END, 8);", self.c)
        self.assertIn("live_handle_add(h);", self.c)

    def test_the_log_line_is_capped_to_one_in_10_s_and_counts_the_rest(self):
        self.assertIn("now - last < 10000000000ll", self.c)
        self.assertIn("row 502 guard%s", self.c)


HARNESS = r"""
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
typedef long long LONG64;
typedef struct { const char *name; void (*fn)(Ctx *, void *); } nvn_impl;
static int64_t now_ns;
static int64_t hos_now_ns(void) { return now_ns; }
static const void *hos_guest_range(uint64_t a, size_t n) { (void)a; (void)n; return NULL; }
static LONG64 InterlockedIncrement64(volatile LONG64 *p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static LONG64 InterlockedExchange64(volatile LONG64 *p, LONG64 v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static LONG64 InterlockedCompareExchange64(volatile LONG64 *p, LONG64 n, LONG64 c) {
    __atomic_compare_exchange_n(p, &c, n, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return c;
}
static uint64_t empty_recording_handle(void) { return 0xE111; }
static uint64_t returned;
#define RET(v) do { returned = (v); return; } while (0)
static int logged;
static char last_line[512];
static void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(last_line, sizeof last_line, fmt, ap); va_end(ap); logged++;
}
%s
static int live_calls;
static void live_fn(Ctx *c, void *u) { (void)c; (void)u; live_calls++; }
int main(void) {
    nvn_impl end = {"nvnCommandBufferEndRecording", live_fn}, fin = {"nvnCommandBufferFinalize", live_fn};
    Ctx c; memset(&c, 0, sizeof c);
    now_ns = 1000000000ll;
    c.x[0] = 0x5000; cmdbuf_null_guard(&c, &end);                 /* a live buffer: the proc as before, no line */
    int a = live_calls, la = logged;
    c.x[0] = 0; returned = 7; cmdbuf_null_guard(&c, &end);        /* none: EndRecording answers the empty recording */
    unsigned long long r1 = returned; int l1 = logged;
    now_ns += 1000000000ll; returned = 7; cmdbuf_null_guard(&c, &fin);   /* 1 s later: answers 0, no new line */
    unsigned long long r2 = returned; int l2 = logged;
    now_ns += 10000000000ll; returned = 7; cmdbuf_null_guard(&c, &fin);   /* 11 s later: a line, counting the held one */
    unsigned long long r3 = returned; int l3 = logged;
    printf("%%d %%d %%llx %%d %%llx %%d %%llx %%d | %%s\n", a, la, r1, l1, r2, l2, r3, l3, strstr(last_line, "1 more since the last line") ? "more1" : last_line);
    printf("%%d\n", strstr(last_line, "nvnCommandBufferFinalize") != NULL);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class GuardCTest(unittest.TestCase):
    def test_a_null_command_buffer_is_answered_and_the_log_is_capped(self):
        _, text = read_patch("0035")
        c = added(text, "host/nvn_native.c")
        guard = c[c.index("static void cmdbuf_null_log"):c.index("    RET(answer);\n}\n") + len("    RET(answer);\n}\n")]
        out = build_run(HARNESS % guard, "cmdbuf_guard_")
        # live: the proc runs once, no line; none: EndRecording -> the empty recording, 1 line; 1 s later: 0, still 1 line;
        # 11 s later: 0 and a second line that counts the one held (and names the proc)
        self.assertEqual(out[0], "1 0 e111 1 0 1 0 2 | more1")
        self.assertEqual(out[1], "1")


if __name__ == "__main__":
    unittest.main()
