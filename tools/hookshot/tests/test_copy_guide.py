"""Tests for patches-v4 0015 (coop.guide.choice + coop.guide.remove, host/coop_bridge.c hos_coop_site_guide_choice/_remove;
row 312): another player's real Player (a native copy) never shows or clears the viewer's control guide (the bottom
'Throw / Set Down' text flashed while carrying a player). choice: `ldr x8, [x8, #0x68]` gives 1 for the copy; remove: w0 is
63 for it, then `ldr x8, [x8, #0x98]`.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the two `replace` sites (the loads decoded
from their signatures), their wiring and, where a C compiler is found, both handlers' C in a small harness that runs the
game's choice and removal as the words say.

    python tools/hookshot/tests/test_copy_guide.py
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
        rows = {r["name"].strip('"'): r for r in site_rows(self.text)}
        self.choice, self.remove = rows["coop.guide.choice"], rows["coop.guide.remove"]

    def load_word(self, row, fn):
        self.assertEqual((row["at"], row["builds.e0f3ccfa"]), ('"replace"', '{ fn = "%s" }' % fn))
        sig = words_of(row["signature"])
        return sig[(int(row["offset"], 16) - int(row["signature_offset"], 16)) // 4]

    def test_choice_replaces_the_load_of_the_choice(self):
        word = self.load_word(self.choice, "f_804caa80")
        self.assertEqual(word, 0xF9400000 | ((0x68 // 8) << 10) | (8 << 5) | 8)    # ldr x8, [x8, #0x68]
        self.assertEqual(self.choice["engine"], '"hos_coop_site_guide_choice"')

    def test_remove_replaces_the_load_of_the_remove_table(self):
        word = self.load_word(self.remove, "f_804d4d20")
        self.assertEqual(word, 0xF9400000 | ((0x98 // 8) << 10) | (8 << 5) | 8)    # ldr x8, [x8, #0x98]
        self.assertEqual(self.remove["engine"], '"hos_coop_site_guide_remove"')

    def test_wired(self):
        check_wired(self, self.text, [self.choice, self.remove])


HARNESS_MAIN = r"""
static uint64_t mask;
static int opened, closed;
static void removal(Ctx *c, unsigned type) {
    const uint64_t player = c->x[19];
    c->x[0] = type;
    c->x[8] = 0x300000;
    hos_coop_site_guide_remove(c);                     /* w0 63 for a copy, then the game's own load */
    if (c->x[8] != 0x1234) printf("bad ");              /* the game's own load, always */
    const uint64_t bit = 1ULL << (c->x[0] & 63);
    if (mask & bit) { mask &= ~bit; if (!mask) closed++; }
    c->x[19] = player;
}
static void choice(Ctx *c, unsigned type) {
    c->x[8] = 0x310000;
    hos_coop_site_guide_choice(c);
    if (c->x[8] || !type) { for (unsigned t = 1; t < 46; t++) removal(c, t); return; }
    if (!(mask & (1ULL << type))) { mask |= 1ULL << type; opened++; }
}
int main(void) {
    Ctx ours, copy, none;
    memset(&ours, 0, sizeof ours); memset(&copy, 0, sizeof copy); memset(&none, 0, sizeof none);
    put64(0x300000 + 0x98, 0x1234);
    put64(0x200000 + 0x18, 0x210000); put64(0x210000 + 0x270, 0x220000);   /* our Link: component, actor, table */
    put64(0x201000 + 0x18, 0x211000); put64(0x211000 + 0x270, 0x221000);   /* the copy */
    ours.x[19] = 0x200000; copy.x[19] = 0x201000; none.x[19] = 0x10;
    for (int i = 0; i < 10; i++) { choice(&ours, 43); choice(&copy, 0); }  /* as shipped: not listed */
    printf("%d %d ", opened, closed);
    listed = 0x221000; opened = closed = 0; mask = 0;
    for (int i = 0; i < 10; i++) { choice(&ours, 43); choice(&copy, 0); }
    printf("%d %d ", opened, closed);
    for (int i = 0; i < 10; i++) { choice(&copy, 24); choice(&ours, 43); } /* the copy's own guide: never asked for */
    printf("%d %d %llx ", opened, closed, (unsigned long long)mask);
    choice(&ours, 0);                                                      /* our Link's put-down: its own clear */
    printf("%d %d %llx ", opened, closed, (unsigned long long)mask);
    put64(0x310000 + 0x68, 5); choice(&none, 43);                          /* a null component: the game's load */
    printf("%llx %d\n", (unsigned long long)mask, logged > 0);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_our_guide_stays_up_beside_a_copy(self):
        _, text = read_patch("0015")
        out = build_run((HEAD % bridge_block(text)) + HARNESS_MAIN, "copy_guide_")[0].split()
        # as shipped: opened and closed on each of the 10 frames (the flash); listed: opened once, never closed, the
        # copy's own guide never asked for; our put-down clears it; a null component runs the game's own loads
        self.assertEqual(out, ["10", "10", "1", "0", "1", "0", "80000000000", "1", "1", "0", "0", "1"])


if __name__ == "__main__":
    unittest.main()
