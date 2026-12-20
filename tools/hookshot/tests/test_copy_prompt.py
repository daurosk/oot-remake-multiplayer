"""Tests for patches-v4 0015 (coop.prompt.copySkip, host/coop_bridge.c hos_coop_site_prompt_copy_skip; row 362): another
player's real Player (a native copy) never sets or clears the viewer's action-button prompt; its Player step jumps (a
`jump` at f_82e93160 +0xc24) past the set and the clear to +0xc3c (main+0x2e73d9c).

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site (its signature decoded: the load of
the step's flags word, then the test that leads into the prompt), the wiring and, where a C compiler is found, the
handler's C in a small harness: a listed copy -> 1 (the jump, logged once), our Link -> 0 (the game's own code).

    python tools/hookshot/tests/test_copy_prompt.py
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
        self.row = next(r for r in site_rows(self.text) if r["name"] == '"coop.prompt.copySkip"')

    def test_the_site_is_before_the_prompts_set_and_clear(self):
        r = self.row
        self.assertEqual((r["at"], r["engine"]), ('"jump"', '"hos_coop_site_prompt_copy_skip"'))
        self.assertEqual(r["builds.e0f3ccfa"], '{ fn = "f_82e93160" }')
        self.assertEqual((int(r["signature_offset"], 16), int(r["offset"], 16), int(r["to"], 16)), (0xC24, 0xC24, 0xC3C))
        sig = words_of(r["signature"])
        self.assertEqual(sig[0], 0xB9400000 | ((0x1C2C // 4) << 10) | (19 << 5) | 9)   # ldr w9, [x19, #0x1c2c]: the step's flags word
        self.assertEqual(sig[1] & 0x7F000000, 0x37000000)                              # tbnz: the game's own test after it
        # the skip's end is the lift prompt's site too (0062 replaces the same load)
        lift = next(r2 for r2 in site_rows(self.text) if r2["name"] == '"coop.prompt.lift"')
        self.assertEqual((lift["offset"], lift["signature"], lift["at"]), (r["offset"], r["signature"], '"replace"'))

    def test_wired(self):
        check_wired(self, self.text, [self.row])


HARNESS_MAIN = r"""
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    put64(0x200000 + 0x18, 0x210000);     /* the component's actor */
    put64(0x210000 + 0x270, 0x220000);    /* the actor's component table */
    c.x[19] = 0x200000;
    int ours = hos_coop_site_prompt_copy_skip(&c);
    listed = 0x220000;                    /* now it is a copy's */
    int copy = hos_coop_site_prompt_copy_skip(&c);
    put64(0x210000 + 0x270, 0);           /* an actor with no table: the game's own code */
    int no_table = hos_coop_site_prompt_copy_skip(&c);
    c.x[19] = 0x10;                       /* a null component: the game's own code */
    int null_base = hos_coop_site_prompt_copy_skip(&c);
    module_on = 0; c.x[19] = 0x200000; put64(0x210000 + 0x270, 0x220000);
    int off = hos_coop_site_prompt_copy_skip(&c);   /* the module off: as the game */
    printf("%d %d %d %d %d %d\n", ours, copy, no_table, null_base, off, logged);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_a_copy_skips_our_link_loads(self):
        _, text = read_patch("0015")
        out = build_run((HEAD % bridge_block(text)) + HARNESS_MAIN, "copy_prompt_")[0].split()
        # our Link: the game's code; the copy: the jump, logged once; no table, null base, module off: the game's code
        self.assertEqual(out, ["0", "1", "0", "0", "0", "1"])


if __name__ == "__main__":
    unittest.main()
