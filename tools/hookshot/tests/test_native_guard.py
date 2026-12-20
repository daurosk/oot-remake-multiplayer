"""Tests for patches-v4 0005 (coop.native.* sites, host/coop_bridge.c hos_coop_site_native_x8/x9): the guard that keeps
another player's real Player (a native copy, row 11) from counting as the player in the game's five Player-component
contact and step-switch queries.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the five sites (each a `replace` of
`ldr x<rt>, [x8, #0x358]`, the load decoded from the site's own signature word, the engine named, the wiring) and, where
a C compiler is found, the handlers' C in a small harness: a listed copy's table -> 0, any other table -> the game's word,
a base below 1 MB -> the game's own load.

    python tools/hookshot/tests/test_native_guard.py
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


SITES = {   # name -> (engine, the load's register, the game's function, the site's offset in it)
    "coop.native.contactPlayer": ("hos_coop_site_native_x8", 8, "f_82acd3a0", 0x134),
    "coop.native.contactFallHeight": ("hos_coop_site_native_x8", 8, "f_82a2bcf0", 0x148),
    "coop.native.contactBoots": ("hos_coop_site_native_x8", 8, "f_82a4bf20", 0x134),
    "coop.native.potRollingPlayer": ("hos_coop_site_native_x8", 8, "f_82ae9460", 0x21C),
    "coop.native.stepSwitchPlayer": ("hos_coop_site_native_x9", 9, "f_82b09af0", 0x20C),
}


class SitesTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0005")
        self.rows = site_rows(self.text)

    def test_all_five_are_replace_sites_on_the_player_component_load(self):
        self.assertEqual(sorted(r["name"].strip('"') for r in self.rows), sorted(SITES))
        for row in self.rows:
            name = row["name"].strip('"')
            engine, rt, fn, offset = SITES[name]
            self.assertEqual(row["engine"], '"%s"' % engine, name)
            self.assertEqual(row["at"], '"replace"', name)
            self.assertEqual(row["builds.e0f3ccfa"], '{ fn = "%s" }' % fn, name)
            self.assertEqual(int(row["offset"], 16), offset, name)
            self.assertEqual(row["args"], '["x8:ptr:table"]', name)
            sig = words_of(row["signature"])
            word = sig[(offset - int(row["signature_offset"], 16)) // 4]
            self.assertEqual(word >> 22, 0x3E5, name)                      # ldr (64-bit, unsigned offset)
            self.assertEqual((word >> 5) & 31, 8, name)                    # base x8: the touching actor's table
            self.assertEqual(((word >> 10) & 0xFFF) * 8, 0x358, name)      # the Player component slot
            self.assertEqual(word & 31, rt, name)

    def test_wired(self):
        check_wired(self, self.text, self.rows)

    def test_the_host_names_the_copy_list(self):
        c = added(self.text, "host/coop_bridge.c")
        self.assertIn("if (t >= 0x100000 && hos_coop_native_copy(t)) return 0;", c)
        self.assertIn("int hos_coop_native_copy(uint64_t table);", c)


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x400000];
#define A64_PTR(a) (mem + (uint32_t)(a))
static uint64_t listed;
int hos_coop_native_copy(uint64_t table) { return table != 0 && table == listed; }
%s
static void put(uint32_t a, uint64_t v) { memcpy(mem + a, &v, 8); }
int main(void) {
    put(0x200000 + 0x358, 0x300000);      /* a table with a Player component */
    put(0x10 + 0x358, 0x777);             /* what the game's own load gives for a base below 1 MB */
    for (int reg = 8; reg <= 9; reg++) {
        int (*fn)(Ctx *) = reg == 8 ? hos_coop_site_native_x8 : hos_coop_site_native_x9;
        Ctx c; memset(&c, 0, sizeof c);
        listed = 0;
        c.x[8] = 0x200000; if (reg == 8) c.x[9] = 0x5a;
        int r1 = fn(&c); unsigned long long player = c.x[reg], other = c.x[reg == 8 ? 9 : 8];
        listed = 0x200000;                /* now it is a copy's */
        memset(&c, 0, sizeof c); c.x[8] = 0x200000;
        int r2 = fn(&c); unsigned long long copy = c.x[reg];
        memset(&c, 0, sizeof c); c.x[8] = 0x10;
        int r3 = fn(&c); unsigned long long low = c.x[reg];
        printf("%%d %%llx %%llx %%d %%llx %%d %%llx\n", r1, player, other, r2, copy, r3, low);
    }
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
class HandlerCTest(unittest.TestCase):
    def test_a_copy_reads_0_the_rest_the_game_word(self):
        _, text = read_patch("0005")
        c = added(text, "host/coop_bridge.c")
        c = c[c.index("/* (patch 0053) coop.native.*"):]
        d = tempfile.mkdtemp(prefix="native_guard_")
        try:
            src = os.path.join(d, "t.c")
            exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS % c)
            subprocess.run([find_cc(), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.strip().split("\n")
        finally:
            shutil.rmtree(d, ignore_errors=True)
        # our table -> the Player component word (the other register untouched: x8 -> x9 = 0x5a ... x9 -> x8 loaded over), a
        # listed copy's -> 0, a base below 1 MB -> the game's own load; every handler returns 0 (the game goes on)
        self.assertEqual(out[0].split(), ["0", "300000", "5a", "0", "0", "0", "777"])
        self.assertEqual(out[1].split(), ["0", "300000", "200000", "0", "0", "0", "777"])


if __name__ == "__main__":
    unittest.main()
