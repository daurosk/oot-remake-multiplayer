"""Tests for patches-v4 0006 (coop.playerPos, host/coop_bridge.c hos_coop_site_player_pos; row 509 "Cannot exit right
now." loop): only our Link writes PlayerStatus.CurrentPos. At the movk of its member hash (w3) in the Player's frame step
(f_806280c0, `replace`), another player's Player (named Coop..., or a listed copy or seat Link) gets hash 0, which the
struct setter after it does nothing for; our Link, and any other actor, gets the movk as shipped.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site (the movk decoded from its own
signature word), its wiring and, where a C compiler is found, the handler's C in a small harness.

    python tools/hookshot/tests/test_player_pos.py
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


HARNESS_HEAD = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
static uint8_t mem[0x400000];
#define A64_PTR(a) (mem + (uint32_t)(a))
static int logged;
void hos_log(const char *fmt, ...) { (void)fmt; logged++; }
static uint64_t listed, seat;
int hos_coop_native_copy(uint64_t table) { return table != 0 && table == listed; }
int hos_coop_seat_link(uint64_t table) { return table != 0 && table == seat; }
"""

HARNESS_CASES = r"""
static void put64(uint32_t a, uint64_t v) { memcpy(mem + a, &v, 8); }
/* the actor 0x210000: name [+0x260], component table [+0x270]; the saved place's list [0x300000 + 0x1f0] */
static void world(int k) {
    listed = seat = 0;
    strcpy((char *)mem + 0x230000, "Player_Child");
    strcpy((char *)mem + 0x231001, "CoopNative_Adult_Pvp");   /* (not 8-aligned) */
    strcpy((char *)mem + 0x232000, "Coo");
    put64(0x210000 + 0x260, 0x230000);
    put64(0x210000 + 0x270, 0x220000);
    put64(0x300000 + 0x1f0, 0x4242);
    if (k == 1) listed = 0x220000;                       /* a listed copy */
    if (k == 2) seat = 0x220000;                         /* a seat's Link */
    if (k == 3) put64(0x210000 + 0x260, 0x231001);       /* named Coop... , in no list yet */
    if (k == 4) put64(0x210000 + 0x260, 0x232000);       /* a shorter name */
    if (k == 5) put64(0x210000 + 0x260, 0);              /* no name, no list */
}
"""


class SiteTest(unittest.TestCase):
    def setUp(self):
        _, self.text = read_patch("0006")
        self.rows = {r["name"].strip('"'): r for r in site_rows(self.text)}

    def test_the_site_is_the_movk_of_currentpos_hash(self):
        row = self.rows["coop.playerPos"]
        self.assertEqual((row["at"], row["engine"]), ('"replace"', '"hos_coop_site_player_pos"'))
        self.assertEqual(row["builds.e0f3ccfa"], '{ fn = "f_806280c0" }')
        self.assertEqual(row["args"], '["x21:ptr:actor"]')
        sig = words_of(row["signature"])
        at = (int(row["offset"], 16) - int(row["signature_offset"], 16)) // 4
        self.assertEqual(sig[at], 0x72A00000 | (0xBF03 << 5) | 3)        # movk w3, #0xbf03, lsl #16
        self.assertEqual(sig[at - 1], 0xAA1403E0)                        # mov x0, x20: the struct setter's first argument
        self.assertEqual(int(row["offset"], 16), 0x160)

    def test_wired(self):
        check_wired(self, self.text, [self.rows["coop.playerPos"]])

    def test_the_handler_names_the_game_value_and_the_other_player_rules(self):
        c = added(self.text, "host/coop_bridge.c")
        self.assertIn('hash_high(c, 0xbf030000u, "PlayerStatus.CurrentPos", &said);', c)
        self.assertIn("s[0] == 'C' && s[1] == 'o' && s[2] == 'o' && s[3] == 'p'", c)
        self.assertIn("hos_coop_native_copy(t) || hos_coop_seat_link(t)", c)


HARNESS_MAIN = r"""
int main(void) {
    for (int k = 0; k < 7; k++) {
        Ctx c; memset(&c, 0, sizeof c);
        world(k);
        c.x[21] = k == 6 ? 0x10 : 0x210000;                 /* a null-ish actor: as shipped */
        c.x[3] = 0xdead0000u | 0x1234u;                     /* the movz before (junk above it) */
        int r = hos_coop_site_player_pos(&c);
        printf("%d %llx\n", r, (unsigned long long)c.x[3]);
    }
    printf("%d\n", logged);
    return 0;
}
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class HandlerCTest(unittest.TestCase):
    def test_only_our_link_keeps_the_hash(self):
        _, text = read_patch("0006")
        c = added(text, "host/coop_bridge.c")
        c = c[c.index("/* (patches 0078 + 0080)"):]
        out = build_run(HARNESS_HEAD + c + HARNESS_CASES + HARNESS_MAIN, "player_pos_")
        ship, skip = "0 bf031234", "0 0"
        # ours, listed copy, seat, Coop... name, "Coo", no name, null actor
        self.assertEqual(out[:7], [ship, skip, skip, skip, ship, ship, ship])
        self.assertEqual(out[7], "3")   # the three other players' skips logged


if __name__ == "__main__":
    unittest.main()
