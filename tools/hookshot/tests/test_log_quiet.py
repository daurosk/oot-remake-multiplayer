"""Tests for patches-v4 0039 (host/hos_log_quiet.h): a release game's log stays small.

design-longshot-stats phase 1: a 2 h session wrote 40 MB of renderer and host statistics at info level. The patch's
hos_vlog asks host/hos_log_quiet.h about each host or renderer info line: a shape (the words holding a digit as '#',
the first 48 characters) written 5 times is then written once per 5 min, the written one saying how many were held;
held lines and debug lines go into a ring of the last 2048 that a crash writes before the queue. The test takes the
header out of the patch, checks the hooks are where the design puts them, and where a C compiler is found
runs a harness: shapes, the allowance, the 5 min, a quiet shape's new allowance, the ring's wrap and truncation, the
crash drain's stop, a full table (written, said once) and the 10 min count.

LOG_QUIET_REPLAY=<longshot_log.txt> also replays a player's log through the same rules (time from its 5 s
"vi: N frames presented" lines) and prints what a release game would have written; the design's target for the
bigupload-20261209 .2 log: host and renderer lines under 1 MB.

    python tools/hookshot/tests/test_log_quiet.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")
HEADER = "host/hos_log_quiet.h"


def patch_text(folder, prefix):
    name = next(n for n in sorted(os.listdir(folder)) if n.startswith(prefix))
    with open(os.path.join(folder, name), encoding="utf-8") as f:
        return f.read()


def v4_text():
    return patch_text(PATCHES_V4, "0039-")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def new_file(text, path):
    body = file_part(text, path)
    body = body[body.index("\n@@ ") + 1:]
    return "\n".join(line[1:] for line in body.split("\n")[1:] if line.startswith("+")) + "\n"


def added(text, path):
    return "\n".join(l[1:] for l in file_part(text, path).split("\n") if l.startswith("+"))


HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include "hos_log_quiet.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void reset(void) {
    memset(lq_shapes, 0, sizeof lq_shapes);
    lq_table_full_said = 0, lq_ring_head = lq_ring_count = 0, lq_held_count = 0, lq_report_at = 0;
}
static int decide(const char *t, uint64_t ms, uint32_t *held) { int full; return lq_decide(t, ms, held, &full); }
static char got[LQ_RING + 8][LQ_RING_CAP];
static int got_n, stop_at = -1;
static int take(const char *line, void *u) { (void)u; if (got_n == stop_at) return 0; strcpy(got[got_n++], line); return 1; }

/* the patches' hold rule (hos_thread.c log_quiet_hold, release mode) over a player's log */
static int keep(const char *t) {
    return !strncmp(t, "CRASH", 5) || strstr(t, "FATAL") || strstr(t, "fatal") || strstr(t, "device lost");
}
static uint32_t top_key[4096];   /* (the shapes written: the big ones, for LOG_QUIET_TOP=1) */
static uint64_t top_bytes[4096];
static char top_text[4096][100];
static int replay(const char *path, int top) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("no %s\n", path); return 1; }
    static char line[1 << 16];
    uint64_t now = 1, in_host = 0, in_mod = 0, out_host = 0, out_mod = 0, in_other = 0, held = 0, debug = 0, lines = 0;
    while (fgets(line, sizeof line, f)) {
        const size_t len = strlen(line);
        lines++;
        if (strncmp(line, "[hos ", 5)) { in_other += len; continue; }
        const char *t = strstr(line, "] ");
        if (!t) { in_other += len; continue; }
        t += 2;
        int level = 2;
        if (!strncmp(t, "[warn] ", 7) || !strncmp(t, "[error] ", 8)) level = 1;
        else if (!strncmp(t, "[debug] ", 8) || !strncmp(t, "[trace] ", 8)) level = 3;
        if (level != 2) t = strstr(t, "] ") + 2;
        if (!strncmp(t, "vi: ", 4) && strstr(t, "frames presented")) now += 5000;
        const char *m = t;
        if (!strncmp(m, "warning: ", 9)) m += 9;
        else if (!strncmp(m, "error: ", 7)) m += 7;
        else if (!strncmp(m, "critical: ", 10)) m += 10;
        const int module = !strncmp(m, "coop", 4);
        if (module) { in_mod += len; out_mod += len; continue; }
        in_host += len;
        if (level == 1 || keep(t)) { out_host += len; continue; }
        if (level == 3) { debug++; continue; }
        uint32_t before;
        if (decide(t, now, &before)) {
            out_host += len + (before ? 24 : 0);
            const uint32_t k = lq_shape_key(t);
            for (int i = 0; i < 4096; i++)
                if (!top_key[i] || top_key[i] == k) {
                    if (!top_key[i]) top_key[i] = k, snprintf(top_text[i], sizeof top_text[i], "%s", t);
                    top_bytes[i] += len;
                    break;
                }
        }
        else held++;
    }
    fclose(f);
    const double per_2h = out_host * 7200.0 / (now / 1000.0);
    printf("replay: %llu lines, %.1f s; host+renderer %.2f MB -> %.2f MB (%.2f MB per 2 h; %llu held, %llu debug), module "
           "%.2f MB (kept), other %.2f MB; total %.2f MB -> %.2f MB\n", (unsigned long long)lines, now / 1000.0, in_host / 1e6,
           out_host / 1e6, per_2h / 1e6, (unsigned long long)held, (unsigned long long)debug, in_mod / 1e6, in_other / 1e6,
           (in_host + in_mod + in_other) / 1e6, (out_host + out_mod + in_other) / 1e6);
    for (int i = 0; top && i < 4096 && top_key[i]; i++)
        if (top_bytes[i] > 20000) printf("  %7llu %.90s\n", (unsigned long long)top_bytes[i], top_text[i]);
    return per_2h > 1e6;   /* (the design's share for the host and the renderer: 1 MB of a 2 h session's 8) */
}

int main(int argc, char **argv) {
    if (argc > 1) return replay(argv[1], argc > 2);
    uint32_t held;
    /* shapes: numbers are one '#'; words count; the first 48 characters */
    CHECK(lq_shape_key("vk: 120 presents, 7.9 ms") == lq_shape_key("vk: 240 presents, 8.1 ms"));
    CHECK(lq_shape_key("vk: 120 presents") != lq_shape_key("vk: 120 frames"));
    CHECK(lq_shape_key("a0x1f b") == lq_shape_key("c2 b"));
    CHECK(lq_shape_key("0123456789 abcdefghij abcdefghij abcdefghij abcdefghij abcdefghij X")
          == lq_shape_key("9 abcdefghij abcdefghij abcdefghij abcdefghij abcdefghij Y"));
    CHECK(lq_shape_key("") != 0);
    /* 5 written, then held, then one per 5 min saying how many */
    reset();
    for (int i = 0; i < LQ_ALLOW; i++) CHECK(decide("vk: 1 presents", 1000 + i, &held) == 1 && held == 0);
    for (int i = 0; i < 7; i++) CHECK(decide("vk: 2 presents", 2000 + i, &held) == 0);
    CHECK(lq_held_count == 7);
    CHECK(decide("vk: 3 presents", 1000 + LQ_ALLOW - 1 + LQ_PERIOD_MS - 1, &held) == 0);
    CHECK(decide("vk: 3 presents", 1000 + LQ_ALLOW - 1 + LQ_PERIOD_MS, &held) == 1 && held == 8);
    CHECK(decide("vk: 4 presents", 1000 + LQ_ALLOW + LQ_PERIOD_MS, &held) == 0);
    CHECK(decide("other line", 5, &held) == 1);   /* (another shape has its own allowance) */
    /* a shape quiet for 5 min (nothing held since its last) has its allowance again */
    reset();
    for (int i = 0; i < LQ_ALLOW; i++) decide("scene: 1", 10, &held);
    CHECK(decide("scene: 2", 20, &held) == 0);
    CHECK(decide("scene: 3", 10 + LQ_PERIOD_MS, &held) == 1 && held == 1);
    CHECK(decide("scene: 4", 10 + 2 * LQ_PERIOD_MS, &held) == 1 && held == 0);
    for (int i = 1; i < LQ_ALLOW; i++) CHECK(decide("scene: 5", 11 + 2 * LQ_PERIOD_MS + i, &held) == 1);
    CHECK(decide("scene: 6", 20 + 2 * LQ_PERIOD_MS, &held) == 0);
    /* the ring: the last LQ_RING, oldest first; a '\n' each; long lines cut */
    reset();
    char line[3000];
    for (int i = 0; i < LQ_RING + 2; i++) { snprintf(line, sizeof line, "[hos t] [held] n %d", i); lq_ring_put(line); }
    CHECK(lq_ring_count == LQ_RING);
    got_n = 0, stop_at = 5;
    CHECK(lq_ring_drain(take, NULL) == 5 && lq_ring_count == LQ_RING - 5);   /* (a crash writer's deadline: stops) */
    CHECK(!strcmp(got[0], "[hos t] [held] n 2\n") && !strcmp(got[4], "[hos t] [held] n 6\n"));
    stop_at = -1;
    CHECK(lq_ring_drain(take, NULL) == LQ_RING - 5 && lq_ring_count == 0);
    snprintf(line, sizeof line, "[hos t] [held] n %d\n", LQ_RING + 1);
    CHECK(got_n == LQ_RING && !strcmp(got[LQ_RING - 1], line));
    memset(line, 'x', sizeof line - 1), line[sizeof line - 1] = 0;
    lq_ring_put(line);
    got_n = 0;
    lq_ring_drain(take, NULL);
    CHECK(strlen(got[0]) == LQ_RING_CAP - 1 && got[0][LQ_RING_CAP - 2] == '\n');
    /* a full table: written (fail open), said once */
    reset();
    for (int i = 0; i < LQ_SLOTS; i++) {
        char w[16];
        int n = i, k = 0;
        do { w[k++] = (char)('a' + n % 26); n /= 26; } while (n);
        w[k] = 0;
        int full;
        CHECK(lq_decide(w, 1, &held, &full) == 1 && !full);
    }
    int full;
    CHECK(lq_decide("zzzzzz new", 2, &held, &full) == 1 && full == 1);
    CHECK(lq_decide("zzzzzy new", 2, &held, &full) == 1 && full == 0);
    /* the 10 min count */
    reset();
    CHECK(lq_report_due(100) == 0);
    lq_held_count = 9;
    CHECK(lq_report_due(100 + LQ_REPORT_MS - 1) == 0);
    CHECK(lq_report_due(100 + LQ_REPORT_MS) == 9 && lq_held_count == 0);
    CHECK(lq_report_due(101 + LQ_REPORT_MS) == 0);
    /* the lock */
    CHECK(lq_try_lock() == 1 && lq_try_lock() == 0);
    lq_unlock();
    CHECK(lq_try_lock() == 1);
    lq_unlock();
    if (!fails) printf("log_quiet: ok\n");
    return fails != 0;
}
"""


def compiler():
    for cc in ("cc", "gcc", "clang"):
        found = shutil.which(cc)
        if found:
            return found
    llvm = r"C:\Program Files\LLVM\bin\clang.exe"
    return llvm if os.path.exists(llvm) else None


class LogQuiet(unittest.TestCase):
    def test_one_header(self):
        header = new_file(v4_text(), HEADER)
        for word in ("malloc", "fopen", "fprintf", "fputs"):   # (crash writers use the ring: no heap, no CRT stream)
            self.assertNotIn(word, header)

    def test_hooks(self):
        for text in (v4_text(),):
            t = added(text, "host/hos_thread.c")
            self.assertIn('env_on("HOS_LOG_ALL")', t)
            self.assertIn('hold ? "[held] " : log_level_tag(level)', t)
            self.assertIn("lq_ring_put(line)", t)
            self.assertIn("void hos_log_module(int level, const char *text)", t)
            self.assertIn("hos_log_held_out();   /* (coop-log-quiet: the held lines, then the queue) */", t)   # (hos_fatal)
            self.assertIn("level <= HOS_LOG_WARN", t)   # (warnings and errors never held)
            self.assertIn("log_quiet_crashing", t)
            b = added(text, "host/coop_bridge.c")
            self.assertIn('if (!strncmp(line, "debug: ", 7)) hos_log_module(HOS_LOG_DEBUG, line + 7);', b)
            self.assertIn("else hos_log_module(HOS_LOG_INFO, line);", b)
        t4 = added(v4_text(), "host/hos_thread.c")
        self.assertEqual(t4.count("log_held_raw();\n"), 2)   # (log_crash_filter's other-thread way, hos_log_held_out's)
        self.assertIn("lq_ring_drain(log_held_crash_line, &until);", t4)   # (log_drain_raw: the crash writer)

    def test_harness(self):
        out = self._run()
        self.assertIn("log_quiet: ok", out)

    def test_replay(self):
        path = os.environ.get("LOG_QUIET_REPLAY")
        if not path:
            self.skipTest("LOG_QUIET_REPLAY not set")
        out = self._run(path, *(["top"] if os.environ.get("LOG_QUIET_TOP") else []))
        print(out.strip())
        self.assertIn("replay:", out)

    def _run(self, *args):
        cc = compiler()
        if not cc:
            self.skipTest("no C compiler")
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "hos_log_quiet.h"), "w", encoding="utf-8") as f:
                f.write(new_file(v4_text(), HEADER))
            src = os.path.join(tmp, "t.c")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS)
            exe = os.path.join(tmp, "t.exe" if os.name == "nt" else "t")
            r = subprocess.run([cc, "-std=c11", "-O1", "-D_CRT_SECURE_NO_WARNINGS", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-o", exe,
                                src], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([exe] + list(args), capture_output=True, text=True, timeout=600)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            return r.stdout


if __name__ == "__main__":
    unittest.main()
