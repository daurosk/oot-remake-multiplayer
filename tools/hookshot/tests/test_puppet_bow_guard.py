"""Tests for patches-v4 0011 (coop.bowGuard, host/coop_bridge.c hos_coop_site_bow_guard): the guard that sends a bow or
slingshot worn by a puppet (an actor with no Player component) to the bow's own exit instead of the aiming branch on a 0
read through null.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site (a `jump` at the bl of the Player
component getter, the signature's words decoded: mov x23, x0 / bl main+0x82acc0 / ldr w8, [x0, #0x7d8]), its wiring and,
where a C compiler is found, the handler's C in a small harness: a wearer with no table or no Player component -> the
exit (1, counted, the first lines logged), Link's -> as shipped (0).

    python tools/hookshot/tests/test_puppet_bow_guard.py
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


MAIN_OFFSET = 0x2DCEE60      # f_82deee60 as an offset in main (0x82deee60 - 0x80020000)


def bl_target(pc, w):
    imm = w & 0x3FFFFFF
    imm -= (1 << 26) if imm & (1 << 25) else 0
    return pc + imm * 4


class SiteTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0011")
        self.rows = site_rows(self.text)

    def test_the_site_is_the_player_component_call(self):
        (row,) = self.rows
        self.assertEqual(row["name"], '"coop.bowGuard"')
        self.assertEqual((row["at"], row["engine"]), ('"jump"', '"hos_coop_site_bow_guard"'))
        self.assertEqual(row["builds.e0f3ccfa"], '{ fn = "f_82deee60" }')
        self.assertEqual((int(row["signature_offset"], 16), int(row["offset"], 16), int(row["to"], 16)), (0x90, 0x94, 0xA4))
        self.assertEqual(row["args"], '["x0:ptr:actor"]')
        sig = words_of(row["signature"])
        self.assertEqual(sig[0], 0xAA0003F7)                                     # mov x23, x0
        self.assertEqual(sig[1] >> 26, 0x25)                                     # bl: the Player component getter
        self.assertEqual(bl_target(MAIN_OFFSET + 0x94, sig[1]), 0x82ACC0)
        self.assertEqual(sig[2] & 0xFFC003FF, 0xB9400008)                        # ldr w8, [x0, #imm]
        self.assertEqual(((sig[2] >> 10) & 0xFFF) * 4, 0x7D8)

    def test_wired(self):
        check_wired(self, self.text, self.rows)


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x4000];
#define A64_PTR(a) (mem + (uint32_t)(a))
static int logged;
void hos_log(const char *fmt, ...) { (void)fmt; logged++; }
%s
static void put(uint32_t a, uint64_t v) { memcpy(mem + a, &v, 8); }
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    c.x[0] = 0x100;                       /* the wearer */
    int no_table = hos_coop_site_bow_guard(&c);
    put(0x100 + 0x270, 0x800);            /* its component table */
    int no_player = hos_coop_site_bow_guard(&c);
    put(0x800 + 0x358, 0x1000);           /* its Player component */
    int player = hos_coop_site_bow_guard(&c);
    for (int i = 0; i < 6; i++) { put(0x800 + 0x358, 0); hos_coop_site_bow_guard(&c); }
    printf("%%d %%d %%d %%d\n", no_table, no_player, player, logged);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_no_player_component_takes_the_exit(self):
        _, text = read_patch("0011")
        out = build_run(HARNESS % added(text, "host/coop_bridge.c"), "bow_guard_")
        self.assertEqual(out[0].split(), ["1", "1", "0", "4"])   # the exit twice, Link's as shipped; 4 lines logged at most


if __name__ == "__main__":
    unittest.main()
