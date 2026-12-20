"""Tests for patches-v4 0015 (coop.gauge.intake / refresh / refill, host/coop_bridge.c hos_coop_site_gauge_intake/_refresh; row 496,
reports/design-fix-496.md G1): the HUD's heart gauge hands Link's Life and MaxLife, just read, to the module (world event 17
in the gauge's update, 18 in its refresh) at three `after` sites, so an enemy form's pair can go in instead.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the three sites (the game's words they stand
after, decoded), their wiring and, where a C compiler is found, both handlers' C in a small harness.

    python tools/hookshot/tests/test_gauge_intake.py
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


HEAD = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x400000];
#define A64_PTR(a) (mem + (uint32_t)(a))
#define HOS_WRITTEN(p, n) do { (void)(p); wrote += (n); } while (0)
static int logged, wrote, module_on = 1, events, last_event;
static unsigned mode;
static uint64_t listed;
static long last_long;
static void hos_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    if (strstr(fmt, "LoadingFade_00")) last_long = va_arg(ap, long);
    va_end(ap); logged++;
}
int hos_coop_native_copy(uint64_t table) { return table != 0 && table == listed; }
static int enter(void) { return module_on; }
static void leave(void) {}
unsigned hos_coop_lift_prompt(void) { return mode; }
static int form;
void hos_coop_world_event(uint32_t event, uint64_t a, uint64_t b) {
    events++;
    last_event = (int)event;
    if ((event != 17u && event != 18u) || !form) return;
    *(int32_t *)(uintptr_t)a = 9;
    *(int32_t *)(uintptr_t)b = 9;
}
%s
__attribute__((unused)) static void put64(uint32_t a, uint64_t v) { memcpy(mem + a, &v, 8); }
__attribute__((unused)) static void put32(uint32_t a, uint32_t v) { memcpy(mem + a, &v, 4); }
__attribute__((unused)) static uint32_t get32(uint32_t a) { uint32_t v; memcpy(&v, mem + a, 4); return v; }
"""


def bridge_block(text):
    """The part 2 block 0015 adds to host/coop_bridge.c (its handlers, whole)."""
    c = added(text, "host/coop_bridge.c")
    return c[c.index("/* Co-op world sync, part 2"):]



class SiteTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0015")
        self.rows = {r["name"].strip('"'): r for r in site_rows(self.text)}

    def after(self, name, fn, offset, engine):
        r = self.rows[name]
        self.assertEqual((r["at"], r["engine"]), ('"after"', '"%s"' % engine), name)
        self.assertEqual((r["builds.e0f3ccfa"], int(r["offset"], 16)), ('{ fn = "%s" }' % fn, offset), name)
        self.assertNotIn("to", r)
        return words_of(r["signature"])

    def test_the_intake_is_after_the_ldrh_of_maxlife(self):
        sig = self.after("coop.gauge.intake", "f_8019de20", 0x1BC, "hos_coop_site_gauge_intake")
        self.assertEqual(sig[0], 0x79400000 | ((0x780 // 2) << 10) | (19 << 5) | 10)   # ldrh w10, [x19, #0x780]

    def test_the_refresh_is_after_both_reads_and_the_refill_after_the_fill(self):
        sig = self.after("coop.gauge.refresh", "f_833dc100", 0x68, "hos_coop_site_gauge_refresh")
        self.assertEqual(len(sig), 2)
        sig = self.after("coop.gauge.refill", "f_833dc100", 0xA0, "hos_coop_site_gauge_refresh")
        self.assertEqual(sig[2], 0x52800009 | (0x3B49 << 5))                            # mov w9, #0x3b49: MaxLife again

    def test_wired(self):
        check_wired(self, self.text, [self.rows[n] for n in ("coop.gauge.intake", "coop.gauge.refresh", "coop.gauge.refill")])


HARNESS_MAIN = r"""
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[8] = 12; c.x[9] = 16; c.x[10] = 0x1234;
    hos_coop_site_gauge_intake(&c);
    if (c.x[8] != 12 || c.x[9] != 16 || c.x[10] != 0x1234) { printf("link changed\n"); return 1; }
    form = 1;
    hos_coop_site_gauge_intake(&c);
    if (c.x[8] != 9 || c.x[9] != 9 || c.x[10] != 0x1234 || last_event != 17) { printf("form not in regs\n"); return 1; }
    c.x[29] = 0x100; c.x[0] = 1;
    put32(0x100 + 28, 12); put32(0x100 + 24, 16); put32(0x100 + 20, 77); put32(0x100 + 32, 88);
    hos_coop_site_gauge_refresh(&c);
    if (get32(0x100 + 28) != 9 || get32(0x100 + 24) != 9 || last_event != 18) { printf("form not on stack\n"); return 1; }
    if (wrote != 8) { printf("stores not marked %d\n", wrote); return 1; }
    if (get32(0x100 + 20) != 77 || get32(0x100 + 32) != 88 || c.x[0] != 1) { printf("neighbours changed\n"); return 1; }
    module_on = 0; form = 1; c.x[8] = 12; c.x[9] = 16;
    hos_coop_site_gauge_intake(&c);                     /* the module off: as the game */
    if (c.x[8] != 12 || c.x[9] != 16) { printf("module off changed\n"); return 1; }
    printf("ok %d\n", events);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_the_handlers_hand_in_and_take_back_the_pair(self):
        _, text = read_patch("0015")
        out = build_run((HEAD % bridge_block(text)) + HARNESS_MAIN, "gauge_intake_")
        self.assertEqual(out, ["ok 3"])


if __name__ == "__main__":
    unittest.main()
