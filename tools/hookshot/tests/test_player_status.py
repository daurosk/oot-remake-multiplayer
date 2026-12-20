"""Tests for patches-v4 0040 (coop.status.* sites, the root of fix-owner6-nayru-4): another player's Player never writes
(or takes) our GameData PlayerStatus. At 11 movk words that make a PlayerStatus member hash right before its accessor call
(NayruTime 0xd59b0d24, 0x56390f26, 0xf1b4a5cc, the request 0x53ce72f8, 0x239a10a3), a Player whose actor ([part + 0x18]) is
another player's (named Coop..., or a listed copy or seat Link) gets hash 0, which every accessor does nothing for; our
Link gets the movk as shipped.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the checked words of the game (pinned here,
build e0f3ccfa) decoded (each site is the movk of its member's high half into its register, the bl after it reaches its
accessor, the hash-0 paths return), the v4 sites' places and words against them (each wired: site_owners, engine.rs,
ffi.rs, sites.rs, game_host.h), and, where a C compiler is found, the bridge's handlers in a small harness: our Link ->
the full hash in its register (the other one untouched), a Coop... actor / a listed copy / a listed seat -> 0, "Coo" / no
name / a null part / a null actor -> as shipped.

    python tools/hookshot/tests/test_player_status.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")
MAIN = 0x80020000


def patch_text(folder, prefix):
    name = next(n for n in sorted(os.listdir(folder)) if n.startswith(prefix))
    with open(os.path.join(folder, name), encoding="utf-8") as f:
        return name, f.read()


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def new_file(text, path):
    body = file_part(text, path)
    body = body[body.index("\n@@ ") + 1:]
    return "\n".join(line[1:] for line in body.split("\n")[1:] if line.startswith("+")) + "\n"


def added(text, path):
    return "\n".join(line[1:] for line in file_part(text, path).split("\n")[1:]
                     if line.startswith("+") and not line.startswith("+++"))


SITES = (   # (name, the movk's main offset, the member hash, the hash register, the part register, the member)
    ("S1", 0x2E767F8, 0xD59B0D24, 2, 19, "NayruTime(0xd59b0d24)"), ("S2", 0x2E78008, 0xD59B0D24, 2, 19, "NayruTime(0xd59b0d24)"),
    ("S3", 0x2E780B8, 0xD59B0D24, 2, 19, "NayruTime(0xd59b0d24)"), ("S4", 0x2E72038, 0xD59B0D24, 3, 20, "NayruTime(0xd59b0d24)"),
    ("S5", 0x6083B0, 0x56390F26, 3, 19, "0x56390f26"), ("S6", 0x60855C, 0xF1B4A5CC, 2, 19, "0xf1b4a5cc"),
    ("S7", 0x608754, 0xF1B4A5CC, 2, 19, "0xf1b4a5cc"), ("S8", 0x2E739E0, 0x53CE72F8, 3, 19, "0x53ce72f8"),
    ("S9", 0x2E76A04, 0x53CE72F8, 3, 19, "0x53ce72f8"), ("S10", 0x2E72298, 0xF1B4A5CC, 2, 20, "0xf1b4a5cc"),
    ("S11", 0x2E6FA40, 0x239A10A3, 3, 19, "0x239a10a3"))
WORDS = {   # the game's words (main offset -> word) the sites and their accessors stand on
    0x179f90: 0x340006e3, 0x17a080: 0x14d72610, 0x44c5f0: 0x34000942,
    0x44c72c: 0x14cbf809, 0x607f90: 0x340007c3, 0x60809c: 0x14c50591,
    0x6080f0: 0xaa0003f3, 0x6083ac: 0xaa1403e0, 0x6083b0: 0x72aac723,
    0x6083b4: 0x94000197, 0x608558: 0xaa1403e0, 0x60855c: 0x72be3682,
    0x608560: 0x97f9101c, 0x608750: 0xaa1403e0, 0x608754: 0x72be3682,
    0x60876c: 0x97f90f99, 0x608a30: 0x34000943, 0x608b70: 0x14c4f0e4,
    0x2e6f8b4: 0xaa0003f3, 0x2e6fa3c: 0xf940c108, 0x2e6fa40: 0x72a47343,
    0x2e6fa50: 0x975e63f0, 0x2e7098c: 0xaa0003f4, 0x2e71f90: 0xb81fc3bf,
    0x2e72034: 0x910103e2, 0x2e72038: 0x72bab363, 0x2e7203c: 0x975e57cd,
    0x2e72294: 0x910103e1, 0x2e72298: 0x72be3682, 0x2e7229c: 0x975768cd,
    0x2e73194: 0xaa0003f3, 0x2e739d8: 0x390053ff, 0x2e739dc: 0xaa1603e0,
    0x2e739e0: 0x72aa79c3, 0x2e739e4: 0x974c1963, 0x2e739e8: 0x36000060,
    0x2e767f4: 0x910063e1, 0x2e767f8: 0x72bab362, 0x2e767fc: 0x97575775,
    0x2e76a00: 0x2a1f03e1, 0x2e76a04: 0x72aa79c3, 0x2e76a08: 0x975e4802,
    0x2e77fac: 0xaa0003f3, 0x2e78004: 0x1e270101, 0x2e78008: 0x72bab362,
    0x2e78010: 0x97575170, 0x2e78070: 0xaa0003f3, 0x2e780b4: 0xaa1403e0,
    0x2e780b8: 0x72bab362, 0x2e780bc: 0x97575145, 0x37438c8: 0x2a1f03e8,
    0x37438cc: 0x340003a3, 0x3743940: 0x2a0803e0, 0x3743b38: 0x2a1f03e8,
    0x3743b3c: 0x340003a3, 0x3743bb0: 0x2a0803e0, 0x3744f08: 0x2a1f03e8,
    0x3744f0c: 0x340003e3, 0x3744f88: 0x2a0803e0, 0x3745198: 0x2a1f03e8,
    0x374519c: 0x340003e3, 0x3745218: 0x2a0803e0, 0x37496e8: 0x2a1f03e8,
    0x37496ec: 0x340003a3, 0x3749760: 0x2a0803e0, 0x37499b8: 0x2a1f03e8,
    0x37499bc: 0x340003a3, 0x3749a30: 0x2a0803e0, 0x374a758: 0x2a1f03e8,
    0x374a75c: 0x34000422, 0x374a7e0: 0x2a0803e0, 0x374a7e4: 0xd65f03c0,
    0x374a9c8: 0x2a1f03e8, 0x374a9cc: 0x34000422, 0x374aa50: 0x2a0803e0,
}


def branch_target(pc, w, bits=26):
    imm = w & ((1 << bits) - 1)
    if imm & (1 << (bits - 1)):
        imm -= 1 << bits
    return pc + imm * 4


def cbz_target(pc, w):
    return branch_target(pc, w >> 5, 19)


def movk_lsl16(reg, high):
    return 0x72a00000 | (high << 5) | reg


# accessor wrapper -> (the hash register its cbz tests, its cbz, its tail call, the core, the core's cbz, the core's return,
# the flag path's core, its cbz, its return)
ACCESSORS = {0x44c5d0: (2, 0x44c5f0, 0x44c72c, 0x374a750, 0x374a75c, 0x374a7e0, 0x374a9c0, 0x374a9cc, 0x374aa50),
             0x608a10: (3, 0x608a30, 0x608b70, 0x3744f00, 0x3744f0c, 0x3744f88, 0x3745190, 0x374519c, 0x3745218),
             0x179f70: (3, 0x179f90, 0x17a080, 0x37438c0, 0x37438cc, 0x3743940, 0x3743b30, 0x3743b3c, 0x3743bb0),
             0x607f70: (3, 0x607f90, 0x60809c, 0x37496e0, 0x37496ec, 0x3749760, 0x37499b0, 0x37499bc, 0x3749a30)}
# site -> (its bl, the accessor)
CALLS = {"S1": (0x2e767fc, 0x44c5d0), "S2": (0x2e78010, 0x44c5d0), "S3": (0x2e780bc, 0x44c5d0),
         "S4": (0x2e7203c, 0x607f70), "S5": (0x6083b4, 0x608a10), "S6": (0x608560, 0x44c5d0),
         "S7": (0x60876c, 0x44c5d0), "S8": (0x2e739e4, 0x179f70), "S9": (0x2e76a08, 0x608a10),
         "S10": (0x2e7229c, 0x44c5d0), "S11": (0x2e6fa50, 0x608a10)}
# v4: site name -> v3 site, function (main offset)
V4 = {"coop.status.tickNayru": ("S1", 0x2e73160), "coop.status.startNayru": ("S2", 0x2e77f90),
      "coop.status.stopNayru": ("S3", 0x2e78050), "coop.status.makeNayru": ("S4", 0x2e70950),
      "coop.status.stepFlag": ("S5", 0x6080c0), "coop.status.stepDecay": ("S6", 0x6080c0),
      "coop.status.stepWater": ("S7", 0x6080c0), "coop.status.tickReq": ("S8", 0x2e73160),
      "coop.status.tickReqClear": ("S9", 0x2e73160), "coop.status.makeZero": ("S10", 0x2e70950),
      "coop.status.partFlag": ("S11", 0x2e6f890)}


class WordsTest(unittest.TestCase):
    def setUp(self):
        self.w = WORDS

    def test_eleven_sites_with_their_words(self):
        self.assertEqual([s[0] for s in SITES], ["S%d" % i for i in range(1, 12)])
        for name, site, hash_, h, p, _ in SITES:
            self.assertIn(h, (2, 3), name)
            self.assertIn(p, (19, 20), name)
            self.assertEqual(self.w[site], movk_lsl16(h, hash_ >> 16), name)
            self.assertIn(site - 4, self.w, name)

    def test_each_bl_reaches_its_accessor_with_nothing_on_the_hash_between(self):
        for name, site, hash_, h, p, _ in SITES:
            bl, acc = CALLS[name]
            self.assertEqual(self.w[bl] >> 26, 0x25, name)
            self.assertEqual(branch_target(bl, self.w[bl]), acc, name)
            self.assertEqual(ACCESSORS[acc][0], h, name)   # the accessor's cbz tests this site's register
            for pc in range(site + 4, bl, 4):
                if pc in self.w:
                    self.assertNotEqual(self.w[pc] & 0x1f, h, "%s: main+%#x may write w%d" % (name, pc, h))

    def test_hash_0_reaches_only_returns(self):
        for acc, (h, cbz, tail, core, ccbz, ret, flag, fcbz, fret) in ACCESSORS.items():
            w = self.w
            self.assertEqual(w[cbz] & 0xff00001f, 0x34000000 | h, hex(acc))
            self.assertEqual(w[tail] >> 26, 0x05, hex(acc))                              # b (a tail call)
            self.assertEqual(branch_target(tail, w[tail]), core, hex(acc))
            self.assertEqual(w[ccbz] & 0xff00001f, 0x34000000 | h, hex(acc))
            self.assertEqual(cbz_target(ccbz, w[ccbz]), ret, hex(acc))
            self.assertEqual(w[ccbz - 4], 0x2a1f03e8, hex(acc))                         # mov w8, wzr
            self.assertEqual(w[ret], 0x2a0803e0, hex(acc))                              # mov w0, w8: returns 0
            self.assertEqual(w[fcbz] & 0xff00001f, 0x34000000 | h, hex(acc))
            self.assertEqual(cbz_target(fcbz, w[fcbz]), fret, hex(acc))
            self.assertEqual(w[fcbz - 4], 0x2a1f03e8, hex(acc))
            self.assertEqual(w[fret], 0x2a0803e0, hex(acc))
            self.assertEqual(fcbz - flag, ccbz - core)

    def test_the_part_registers(self):
        w = self.w
        for off, reg in ((0x2e73194, 19), (0x2e77fac, 19), (0x2e78070, 19), (0x2e7098c, 20), (0x6080f0, 19),
                         (0x2e6f8b4, 19)):
            self.assertEqual(w[off], 0xaa0003e0 | reg, hex(off))                        # mov x<reg>, x0

    def test_the_getters_out_values_are_0_first(self):
        w = self.w
        self.assertEqual(w[0x2e71f90], 0xb81fc3bf)                                      # stur wzr, [x29, #-4] (S4)
        self.assertEqual(w[0x2e72034], 0x910103e2)                                      # add x2, sp, #0x40
        self.assertEqual(w[0x2e739d8], 0x390053ff)                                      # strb wzr, [sp, #0x14] (S8)
        self.assertEqual(w[0x2e739e8] & 0x7f00001f, 0x36000000)                         # tbz w0: false skips
        self.assertEqual(branch_target(0x2e739e8, w[0x2e739e8] >> 5, 14), 0x2e739f4)


def v4_sites():
    _, text = patch_text(PATCHES_V4, "0040-")
    toml = added(text, "game/sites/sites.toml")
    out = {}
    for block in toml.split("[[site]]")[1:]:
        kv = dict(re.findall(r'^(\w+) = "?([^"\n#]*?)"?\s*(?:#.*)?$', block, re.M))
        fn = re.search(r'fn = "f_([0-9a-f]+)"', block).group(1)
        kv["args"] = re.search(r'^args = \[(.*)\]', block, re.M).group(1)
        out[kv["name"]] = dict(kv, fn=int(fn, 16))
    return text, out


class V4Test(unittest.TestCase):
    def setUp(self):
        self.text, self.sites = v4_sites()
        self.by = {s[0]: s for s in SITES}
        self.w = WORDS

    def test_the_places_and_words(self):
        self.assertEqual(sorted(self.sites), sorted(V4))
        for name, s in self.sites.items():
            v3, fn = V4[name]
            _, site, hash_, h, p, _ = self.by[v3]
            self.assertEqual(s["fn"], MAIN + fn, name)
            off, soff = int(s["offset"], 16), int(s["signature_offset"], 16)
            self.assertEqual(fn + off, site, name)
            self.assertEqual((s["shape"], s["at"], s["thread"]), ("data", "replace", "worker"), name)
            self.assertEqual(s["args"].strip("[]\""), "x%d:ptr:part" % p, name)
            sig = [int(x, 16) for x in s["signature"].split()]
            self.assertEqual(soff % 4, 0, name)
            at = (off - soff) // 4
            self.assertEqual(sig[at], movk_lsl16(h, hash_ >> 16), name)       # the site's own word
            self.assertEqual(sig[at - 1], self.w[site - 4], name)             # the word before
            for i, word in enumerate(sig):
                pc = fn + soff + 4 * i
                if pc in self.w:
                    self.assertEqual(word, self.w[pc], "%s main+%#x" % (name, pc))

    def test_no_clash_with_other_v4_sites_in_those_functions(self):
        mine = {(s["fn"], int(s["offset"], 16)) for s in self.sites.values()}
        self.assertEqual(len(mine), 11)
        for n in sorted(os.listdir(PATCHES_V4)):
            if n.startswith("0040-") or not n.endswith(".patch"):
                continue
            with open(os.path.join(PATCHES_V4, n), encoding="utf-8") as f:
                t = f.read()
            for fn, off in re.findall(r'offset = (0x[0-9a-f]+)\s*\nat = "[a-z]+"\s*\nbuilds\.e0f3ccfa = \{ fn = "f_([0-9a-f]+)"', t):
                self.assertNotIn((int(off, 16), int(fn, 16)), {(o, f) for f, o in mine}, n)

    def test_wired(self):
        t = self.text
        owners = added(t, "builder/crates/sites/tests/site_owners.txt")
        engine = added(t, "game/crates/game-core/src/engine.rs")
        ffi = added(t, "game/crates/host-sys/src/ffi.rs")
        rs = added(t, "game/crates/host-sys/src/sites.rs")
        header = added(t, "host/game_host.h")
        c = added(t, "host/coop_bridge.c")
        for name, s in self.sites.items():
            eng = s["engine"]
            short = eng[len("hos_coop_site_status_"):]
            self.assertIn("%s\tcore" % name, owners)
            self.assertIn('site: "%s"' % name, engine)
            self.assertIn("host_sys::sites::coop_status_%s()" % short, engine)
            self.assertIn("pub fn %s(c: *mut Ctx) -> c_int;" % eng, ffi)
            self.assertIn("coop_status_%s => %s;" % (short, eng), rs)
            self.assertIn("int %s(Ctx *c);" % eng, header)
            self.assertIn("int %s(Ctx *c) {" % eng, c)
        for f in (engine, ffi, rs, header, c):
            for line in f.split("\n"):
                self.assertLessEqual(len(line), 120, line)

    def test_0006s_handlers_unchanged(self):
        self.assertNotIn("\n-", "\n" + file_part(self.text, "host/coop_bridge.c").split("\n@@", 1)[1])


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
static void put64(uint32_t a, uint64_t v) { memcpy(A64_PTR(a), &v, 8); }
"""

OTHER_PLAYER = r"""
static int other_player(uint64_t a, int *named) {
    *named = 0;
    if (a < 0x100000) return 0;
    uint64_t n, t;
    memcpy(&n, A64_PTR(a + 0x260), sizeof n);
    memcpy(&t, A64_PTR(a + 0x270), sizeof t);
    const unsigned char *s = n >= 0x100000 ? (const unsigned char *)A64_PTR(n) : NULL;
    *named = s && s[0] == 'C' && s[1] == 'o' && s[2] == 'o' && s[3] == 'p';
    return *named || (t >= 0x100000 && (hos_coop_native_copy(t) || hos_coop_seat_link(t)));
}
"""

HARNESS_MAIN = r"""
int main(void) {
    strcpy((char *)A64_PTR(0x230000), "Player_Child");
    strcpy((char *)A64_PTR(0x231001), "CoopNative_Adult_Pvp");   /* (not 8-aligned) */
    strcpy((char *)A64_PTR(0x232000), "Coo");
    put64(0x200000 + 0x18, 0x210000);     /* the part's actor */
    put64(0x210000 + 0x260, 0x230000);    /* our Link's name */
    put64(0x210000 + 0x270, 0x220000);    /* its component table */
    for (int s = 0; s < NSITES; s++) {
        for (int k = 0; k < 8; k++) {
            Ctx c; memset(&c, 0, sizeof c);
            listed = seat = 0;
            put64(0x200000 + 0x18, 0x210000);
            put64(0x210000 + 0x260, 0x230000);
            c.x[PART[s]] = 0x200000;
            if (k == 1) listed = 0x220000;                          /* a listed copy */
            if (k == 2) seat = 0x220000;                            /* a seat's Link */
            if (k == 3) put64(0x210000 + 0x260, 0x231001);          /* a pack's real Player, in no list yet */
            if (k == 4) put64(0x210000 + 0x260, 0x232000);          /* a shorter name */
            if (k == 5) put64(0x210000 + 0x260, 0);                 /* no name, no list */
            if (k == 6) c.x[PART[s]] = 0x10;                        /* a null part */
            if (k == 7) put64(0x200000 + 0x18, 0x10);               /* a null actor */
            c.x[HREG[s]] = 0xdead0000u | LOW[s];                    /* the movz before (junk above it) */
            c.x[5 - HREG[s]] = 0x5a5a5a5a5a5aULL;                   /* the other hash register: untouched */
            RUN(s, &c);
            printf("%llx/%llx ", (unsigned long long)c.x[HREG[s]], (unsigned long long)c.x[5 - HREG[s]]);
        }
        printf("\n");
    }
    printf("%d\n", logged);
    return 0;
}
"""


def find_cc():
    for name in ("cc", "gcc", "clang"):
        p = shutil.which(name)
        if p:
            return p
    return None


def compile_run(src_text, prefix):
    cc = find_cc()
    d = tempfile.mkdtemp(prefix=prefix)
    try:
        src = os.path.join(d, "t.c")
        exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
        with open(src, "w", encoding="utf-8") as f:
            f.write(src_text)
        subprocess.run([cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)
        return subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split("\n")
    finally:
        shutil.rmtree(d, ignore_errors=True)


def tables():
    return ("#define NSITES %d\nstatic const int HREG[] = {%s};\nstatic const int PART[] = {%s};\n"
            "static const unsigned LOW[] = {%s};\n" % (
                len(SITES), ", ".join(str(s[3]) for s in SITES), ", ".join(str(s[4]) for s in SITES),
                ", ".join("0x%xu" % (s[2] & 0xffff) for s in SITES)))


@unittest.skipUnless(find_cc(), "no C compiler")
class GuardCTest(unittest.TestCase):
    def check(self, out):
        lines = [line.split() for line in out if line.strip()]
        self.assertEqual(len(lines), len(SITES) + 1)
        for (name, _, hash_, _, _, _), got in zip(SITES, lines):
            full, zero, other = "%x" % hash_, "0", "5a5a5a5a5a5a"
            ship = "%s/%s" % (full, other)
            skip = "%s/%s" % (zero, other)
            # ours, listed copy, seat, Coop... name, "Coo", no name, null part, null actor
            self.assertEqual(got, [ship, skip, skip, skip, ship, ship, ship, ship], name)
        self.assertEqual(lines[-1], [str(min(3, 4) * len(SITES))])   # each site logged 3 times here (at most 4)

    def test_v4_handlers(self):
        _, sites = v4_sites()
        by_v3 = {V4[n][0]: s["engine"] for n, s in sites.items()}
        _, t16 = patch_text(PATCHES_V4, "0016-")
        _, t06 = patch_text(PATCHES_V4, "0006-")
        c16 = added(t16, "host/coop_bridge.c") + "\n" + added(t06, "host/coop_bridge.c")
        for line in OTHER_PLAYER.strip().split("\n"):
            self.assertIn(line, c16)   # (the harness's copy is patches-v4 0006's other_player as 0016 left it)
        other = OTHER_PLAYER
        _, t40 = patch_text(PATCHES_V4, "0040-")
        ours = added(t40, "host/coop_bridge.c")
        run = "static void RUN(int s, Ctx *c) { switch (s) { %s } }\n" % " ".join(
            "case %d: %s(c); break;" % (i, by_v3[s[0]]) for i, s in enumerate(SITES))
        src = (HARNESS_HEAD + "int hos_coop_seat_link(uint64_t table);\n" + other + ours + "\n" + tables()
               + "".join("int %s(Ctx *c);\n" % e for e in by_v3.values()) + run + HARNESS_MAIN)
        self.check(compile_run(src, "player_status_v4_"))


if __name__ == "__main__":
    unittest.main()
