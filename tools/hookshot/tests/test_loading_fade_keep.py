"""Tests for patches-v4 0015 (coop.screens.fadeKeep, host/coop_bridge.c hos_coop_site_fade_keep; rows 516 to 518, the endless
black screen at loading zones): the guard that keeps the loading screen LoadingFade_00 made, so a loading zone never needs a
fresh 1.5 MB block of StaticScreenHeap again. In the screens' unload f_80e64720 (main+0xe44720), an unload of
LoadingFade_00's name hash jumps (`jump` at main+0xe44764, to +0xac) to the function's own unlock-and-return for a name
not in the table.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site (its signature decoded: the
not-found test and the game's own b.eq to the way out, which is the site's `to`), the name hash against the game's
documented ones, the wiring and, where a C compiler is found, the handler's C in a small harness: LoadingFade_00's hash ->
1 (the way out) and a log line at the first and each 64th time, another screen's -> 0 (on to the game's own unload).

    python tools/hookshot/tests/test_loading_fade_keep.py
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

FN = 0xE44720     # f_80e64720 as an offset in main


def murmur3_32(data, seed=0):
    """MurmurHash3 x86_32, the game's name hash for its layout screens."""
    h = seed
    n = len(data) // 4 * 4
    for i in range(0, n, 4):
        k = int.from_bytes(data[i:i + 4], "little")
        k = (k * 0xCC9E2D51) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        h ^= (k * 0x1B873593) & 0xFFFFFFFF
        h = ((h << 13) | (h >> 19)) & 0xFFFFFFFF
        h = (h * 5 + 0xE6546B64) & 0xFFFFFFFF
    k = 0
    for i, b in enumerate(data[n:]):
        k |= b << (8 * i)
    if data[n:]:
        k = (k * 0xCC9E2D51) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        h ^= (k * 0x1B873593) & 0xFFFFFFFF
    h ^= len(data)
    h ^= h >> 16
    h = (h * 0x85EBCA6B) & 0xFFFFFFFF
    h ^= h >> 13
    h = (h * 0xC2B2AE35) & 0xFFFFFFFF
    h ^= h >> 16
    return h


def bcond_target(pc, w):
    imm = (w >> 5) & 0x7FFFF
    if imm & 0x40000:
        imm -= 0x80000
    return pc + imm * 4


class SiteTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0015")
        self.row = next(r for r in site_rows(self.text) if r["name"] == '"coop.screens.fadeKeep"')

    def test_the_site_is_the_not_found_test_and_keep_its_way_out(self):
        r = self.row
        self.assertEqual((r["at"], r["engine"]), ('"jump"', '"hos_coop_site_fade_keep"'))
        self.assertEqual(r["builds.e0f3ccfa"], '{ fn = "f_80e64720" }')
        self.assertEqual((int(r["signature_offset"], 16), int(r["offset"], 16), int(r["to"], 16)), (0x44, 0x44, 0xAC))
        sig = words_of(r["signature"])
        self.assertEqual(sig[0], 0x3100041F)                                      # cmn w0, #1: the name is not in the table
        self.assertEqual(sig[1] & 0xFF00001F, 0x54000000)                         # b.eq: the game's own way out
        self.assertEqual(bcond_target(FN + 0x48, sig[1]), FN + 0xAC)              # the same label the site jumps to
        self.assertEqual(sig[2] >> 22, 0x2E5)                                      # ldr w, [x, #imm]: the game goes on past the site

    def test_the_hash_is_loadingfade_00s(self):
        self.assertEqual(murmur3_32(b"LoadingFade_00"), 0x012EA343)
        self.assertEqual(murmur3_32(b"SystemWindow_00"), 0x6D47DEAB)
        self.assertIn("(uint32_t)c->x[21] != 0x012ea343u", added(self.text, "host/coop_bridge.c"))

    def test_wired(self):
        check_wired(self, self.text, [self.row])


HARNESS_MAIN = r"""
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[21] = 0xabcd0000012ea343ull;   /* LoadingFade_00's hash, top bits not the name's */
    int kept = hos_coop_site_fade_keep(&c);
    int s1 = logged;
    for (int i = 0; i < 63; i++) hos_coop_site_fade_keep(&c);
    int s64 = logged;
    hos_coop_site_fade_keep(&c);
    int s65 = logged;
    c.x[21] = 0x6d47deabull;           /* SystemWindow_00 */
    int other = hos_coop_site_fade_keep(&c);
    printf("%d %d %d %d %d %ld\n", kept, s1, s64, s65, other, last_long);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_loading_fade_takes_the_way_out(self):
        _, text = read_patch("0015")
        out = build_run((HEAD % bridge_block(text)) + HARNESS_MAIN, "fade_keep_")[0].split()
        # kept -> the way out, a line at the 1st; none through the 64th; the 65th logs again (65 so far);
        # another screen -> the game's own unload
        self.assertEqual(out, ["1", "1", "1", "2", "0", "65"])


if __name__ == "__main__":
    unittest.main()
