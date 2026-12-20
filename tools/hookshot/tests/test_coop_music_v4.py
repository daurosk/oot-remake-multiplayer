"""Tests for hookshot/patches-v4 0064 (design-local-coop-music-0144 phase 1): in a local co-op session only game 1 plays
music. The kit starts games 2..N with LICHII_COOP_MUSIC=off; two sites set the Default sound param Volume of the game's
music sound groups (Bgm, Fanfare, BgmInsideWorldFolder, DemoBgmDefault and their groups) to 0 as the group setting is
read: coop.music.groupName at the entry of the GroupParam lambda f_80dc5ae0 (x2 the group's name) and
coop.music.groupVolume before f_805c2b90 +0x78 (x19 the group, its param at +0x90, its changed byte through +0x38).

Checked on the patch's text (no Longshot source, no game): the two rows (names, forms, offsets, signatures, guards), their
owners and engine callbacks; and, where clang/gcc/cc is found, host/coop_bridge.c's added functions compiled in a small
harness with a fake group: switch off and a music group -> Volume 0 and the changed byte set; any other group, the switch
unset or on, or no name site before -> untouched. The words themselves are checked against a real game's main by
tools/hookshot/check_site_signatures.py (it reads the [[site]] blocks of every patch here).

    python tools/hookshot/tests/test_coop_music_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0064-coop-v4-local-music.patch")


def text():
    with open(PATCH, encoding="utf-8") as f:
        return f.read()


def file_part(t, path):
    part = t[t.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return [line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++")]


def site_rows(t):
    """The [[site]] rows the patch adds to game/sites/sites.toml: {name: {key: raw value}}"""
    rows, cur = {}, None
    for line in added(file_part(t, "game/sites/sites.toml")):
        if line.strip() == "[[site]]":
            cur = {}
            continue
        m = re.match(r'^(\w[\w.]*) = (.*?)\s*(#.*)?$', line)
        if cur is not None and m:
            cur[m.group(1)] = m.group(2)
            if m.group(1) == "name":
                rows[m.group(2).strip('"')] = cur
    return rows


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef struct { uint64_t x[31]; } Ctx;
#define A64_PTR(a) ((void *)(uintptr_t)(a))
#define COOP_U64(a) (*(uint64_t *)A64_PTR(a))
#define COOP_NULL_BELOW 0x100000ull
static const char *env_value;
static int env_on_or(const char *name, int def) {
    (void)name;
    if (!env_value) return def;
    if (!*env_value) return 0;
    const char *off[] = { "0", "false", "off", "no", "OFF", "False" };
    for (int i = 0; i < 6; i++) if (!strcmp(env_value, off[i])) return 0;
    return 1;
}
static int logs;
static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
@@CODE@@
static unsigned char group_mem[0x200];
static unsigned char changed;
static Ctx c;
static void make_group(float volume) {
    memset(group_mem, 0, sizeof group_mem);
    memcpy(group_mem + 0x90, &volume, 4);
    uint64_t p = (uint64_t)(uintptr_t)&changed;
    memcpy(group_mem + 0x90 + 0x38, &p, 8);
    changed = 0;
}
static float volume(void) { float v; memcpy(&v, group_mem + 0x90, 4); return v; }
static void apply(const char *name) {
    c.x[2] = (uint64_t)(uintptr_t)name;
    hos_coop_site_music_group_name(&c);
    c.x[19] = (uint64_t)(uintptr_t)group_mem;
    hos_coop_site_music_group_volume(&c);
}
int main(void) {
    static const char *music[] = { "Bgm", "BgmDefault", "BgmEndReverb", "BgmEnemyBattle", "Fanfare", "FanfareDefault",
        "BgmInsideWorldFolder", "BgmInsideWorld", "BgmActorPlaying", "DemoBgmDefault" };
    static const char *other[] = { "Root", "Default", "Player", "PlayerVoice", "Actor", "OcarinaPlaying", "System",
        "SystemDefault", "Demo", "DemoActor", "DemoVoice", "Env", "World", "BgmX", "Bg" };
    /* the switch off: every music group at 0 and marked changed, everything else untouched */
    env_value = "off"; coop_music_state = -1;
    for (unsigned i = 0; i < sizeof music / sizeof *music; i++) {
        make_group(1.0f); apply(music[i]);
        CHECK(volume() == 0.0f); CHECK(changed == 1);
    }
    for (unsigned i = 0; i < sizeof other / sizeof *other; i++) {
        make_group(0.8f); apply(other[i]);
        CHECK(volume() == 0.8f); CHECK(changed == 0);
    }
    CHECK(logs >= 2);   /* (the switch said once, then each group set) */
    /* already 0: left so, nothing marked */
    make_group(0.0f); apply("BgmDefault"); CHECK(volume() == 0.0f); CHECK(changed == 0);
    /* the volume site with no name site before it (another way in): untouched */
    make_group(1.0f); c.x[19] = (uint64_t)(uintptr_t)group_mem; hos_coop_site_music_group_volume(&c);
    CHECK(volume() == 1.0f);
    /* a name noted, then a lambda call that found no group: the next group's own name decides */
    c.x[2] = (uint64_t)(uintptr_t)"BgmDefault"; hos_coop_site_music_group_name(&c);
    c.x[2] = (uint64_t)(uintptr_t)"Player"; hos_coop_site_music_group_name(&c);
    make_group(1.0f); c.x[19] = (uint64_t)(uintptr_t)group_mem; hos_coop_site_music_group_volume(&c);
    CHECK(volume() == 1.0f);
    /* a null name or group: untouched, no crash */
    c.x[2] = 0; hos_coop_site_music_group_name(&c); c.x[19] = 0; hos_coop_site_music_group_volume(&c);
    /* the switch read once: a later change does nothing this run */
    env_value = NULL;
    make_group(1.0f); apply("Bgm"); CHECK(volume() == 0.0f);
    /* unset (solo, online, game 1) and on: as shipped */
    const char *ons[] = { NULL, "on", "1" };
    for (int k = 0; k < 3; k++) {
        env_value = ons[k]; coop_music_state = -1;
        for (unsigned i = 0; i < sizeof music / sizeof *music; i++) {
            make_group(1.0f); apply(music[i]);
            CHECK(volume() == 1.0f); CHECK(changed == 0);
        }
    }
    puts("ok");
    return 0;
}
"""


def compiler():
    for name in ("clang", "gcc", "cc"):
        p = shutil.which(name)
        if p:
            return p
    p = r"C:\Program Files\LLVM\bin\clang.exe"
    return p if os.path.isfile(p) else None


class Rows(unittest.TestCase):
    def test_sites(self):
        rows = site_rows(text())
        self.assertEqual(sorted(rows), ["coop.music.groupName", "coop.music.groupVolume"])
        n, v = rows["coop.music.groupName"], rows["coop.music.groupVolume"]
        self.assertEqual(n["engine"], '"hos_coop_site_music_group_name"')
        self.assertNotIn("at", n)   # (entry: x2 is the name only there)
        self.assertEqual(n["args"], '["x2:ptr:name"]')
        self.assertEqual(n["builds.e0f3ccfa"], '{ fn = "f_80dc5ae0" }')
        self.assertEqual(v["engine"], '"hos_coop_site_music_group_volume"')
        self.assertEqual((v["at"], v["offset"]), ('"before"', "0x78"))   # (both ways in: after the parse and its skip)
        self.assertEqual(v["args"], '["x19:ptr:group"]')
        self.assertEqual(v["builds.e0f3ccfa"], '{ fn = "f_805c2b90" }')
        # the signature ends on the bl f_80d2c9d0 just before +0x78; the guards hold the group in x19
        self.assertEqual(int(v["signature_offset"], 16) + 4 * len(v["signature"].strip('"').split()), 0x78)
        self.assertIn('"aa0203f3"', v["guards"])
        for r in (n, v):
            self.assertEqual((r["shape"], r["thread"]), ('"data"', '"worker"'))
            self.assertIn('"d503237f"', r["guards"])

    def test_owners_callbacks_header(self):
        t = text()
        owners = added(file_part(t, "builder/crates/sites/tests/site_owners.txt"))
        self.assertEqual(owners, ["coop.music.groupName\tcore", "coop.music.groupVolume\tcore"])
        eng = "\n".join(added(file_part(t, "game/crates/game-core/src/engine.rs")))
        self.assertIn('site: "coop.music.groupName", handler: Handler::C(host_sys::sites::coop_music_group_name())', eng)
        self.assertIn('site: "coop.music.groupVolume", handler: Handler::C(host_sys::sites::coop_music_group_volume())', eng)
        sites = "\n".join(added(file_part(t, "game/crates/host-sys/src/sites.rs")))
        self.assertIn("coop_music_group_name => hos_coop_site_music_group_name;", sites)
        self.assertIn("coop_music_group_volume => hos_coop_site_music_group_volume;", sites)
        ffi = "\n".join(added(file_part(t, "game/crates/host-sys/src/ffi.rs")))
        hdr = "\n".join(added(file_part(t, "host/game_host.h")))
        for fn in ("hos_coop_site_music_group_name", "hos_coop_site_music_group_volume"):
            self.assertIn("pub fn %s(c: *mut Ctx) -> c_int;" % fn, ffi)
            self.assertIn("int %s(Ctx *c);" % fn, hdr)
        c = "\n".join(added(file_part(t, "host/coop_bridge.c")))
        self.assertIn('env_on_or("LICHII_COOP_MUSIC", 1)', c)

    def test_c(self):
        cc = compiler()
        if not cc:
            self.skipTest("no C compiler")
        code = "\n".join(added(file_part(text(), "host/coop_bridge.c")))
        code = code[code.index("static volatile int coop_music_state"):]
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "music.c")
            exe = os.path.join(d, "music.exe")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS.replace("@@CODE@@", code))
            r = subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-Wno-unused-function", "-o", exe, src],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
