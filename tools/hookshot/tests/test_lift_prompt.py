"""Tests for patches-v4 0015 (coop.prompt.lift, host/coop_bridge.c hos_coop_site_prompt_lift, host/coop_lift_prompt.c; row 312,
the lifted player): the replaced load `ldr w9, [x19, #0x1c2c]` of the Player step (f_82e93160 +0xc24, the site
coop.prompt.copySkip jumps from) also reads the module's lift word (host/coop_lift_prompt.c, hos_coop_lift_prompt): a
carried Link gets no action prompt (w8 0, [x19+0x1854] 0, w9 0); otherwise the step runs as shipped.

Reads hookshot/patches-v4 only (no v3 folder, no Longshot source, no game): the site, the header against the module's copy
(hookshot/src/hos_coop_lift_prompt.h), the mode values against lichii/hook/coop_lift_prompt.h, and, where a C compiler is
found, the handler's C in a small harness frame by frame, and host/coop_lift_prompt.c built with -Werror.

    python tools/hookshot/tests/test_lift_prompt.py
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


def read(rel):
    with open(os.path.join(REPO, rel), encoding="utf-8") as f:
        return f.read()


class PatchTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        _, cls.text = read_patch("0015")
        cls.header = added(cls.text, "host/hos_coop_lift_prompt.h")
        cls.host = added(cls.text, "host/coop_lift_prompt.c")

    def test_the_site_replaces_the_load_of_the_flags_word(self):
        r = next(r for r in site_rows(self.text) if r["name"] == '"coop.prompt.lift"')
        self.assertEqual((r["at"], r["engine"], r["builds.e0f3ccfa"]), ('"replace"', '"hos_coop_site_prompt_lift"', '{ fn = "f_82e93160" }'))
        sig = words_of(r["signature"])
        self.assertEqual(int(r["offset"], 16), int(r["signature_offset"], 16))
        self.assertEqual(sig[0], 0xB9400000 | ((0x1C2C // 4) << 10) | (19 << 5) | 9)   # ldr w9, [x19, #0x1c2c]
        check_wired(self, self.text, [r])

    def test_the_copy_check_is_the_jump_before_the_lift_word(self):
        # a listed copy never reaches this site: coop.prompt.copySkip jumps past it (0015's other prompt site)
        rows = {r["name"].strip('"'): r for r in site_rows(self.text)}
        self.assertEqual(rows["coop.prompt.copySkip"]["offset"], rows["coop.prompt.lift"]["offset"])
        self.assertEqual(rows["coop.prompt.copySkip"]["at"], '"jump"')

    def test_header_is_the_modules_copy(self):
        self.assertEqual(self.header, read("hookshot/src/hos_coop_lift_prompt.h"))

    def test_mode_values_agree(self):
        defs = {k: int(v) for k, v in re.findall(r"#define HOS_COOP_LIFT_PROMPT_(\w+) (\d+)u", self.header)}
        self.assertEqual(defs, {"NONE": 0, "CARRIED": 1})
        self.assertIn("if (mode == 1u) {   /* HOS_COOP_LIFT_PROMPT_CARRIED */", added(self.text, "host/coop_bridge.c"))
        cpp = read("lichii/hook/coop_lift_prompt.h")
        enum = dict(re.findall(r"^\s+(none|carried) = (\d+),", cpp, re.M))
        self.assertEqual({k: int(v) for k, v in enum.items()}, {"none": 0, "carried": 1})

    def test_the_export_names_agree(self):
        self.assertIn('"hos_coop_lift_prompt_word"', self.host)
        self.assertIn("unsigned hos_coop_lift_prompt(void)", self.host)
        src = read("hookshot/src/coop_hookshot.cpp")
        self.assertIn("COOP_HOOKSHOT_EXPORT const uint32_t* hos_coop_lift_prompt_word(void)", src)


HARNESS_MAIN = r"""
/* one step: mode m, the picker's action w8 (also in +0x1854 as the game stored it): prints ret:w8:+0x1854:w9 */
static void frame(Ctx *c, unsigned m, uint32_t w8) {
    mode = m;
    c->x[8] = w8; c->x[9] = 0x77;
    put32(0x200000 + 0x1854, w8);
    int r = hos_coop_site_prompt_lift(c);
    printf("%d:%llx:%x:%llx ", r, (unsigned long long)c->x[8], get32(0x200000 + 0x1854), (unsigned long long)c->x[9]);
}
int main(void) {
    Ctx c; memset(&c, 0, sizeof c);
    put32(0x200000 + 0x1c2c, 0x30);       /* the step's flags word */
    c.x[19] = 0x200000;
    frame(&c, 0, 0x18);   /* none: as shipped */
    frame(&c, 0, 0);
    frame(&c, 2, 7);      /* an unknown word: as shipped */
    frame(&c, 1, 0x18);   /* carried: the clear, flags not loaded */
    frame(&c, 1, 0);
    frame(&c, 0, 0x18);   /* carried no more: as shipped */
    module_on = 0;
    frame(&c, 1, 0x18);   /* the module off: as shipped */
    printf("%d\n", logged);
    return 0;
}
"""

HOST_MAIN = r"""
#include <stdint.h>
#include <stdio.h>
unsigned hos_coop_lift_prompt(void);
int hos_coop_world_on(void) { return 0; }
int main(void) { printf("%u\n", hos_coop_lift_prompt()); return 0; }
"""


@unittest.skipUnless(find_cc(), "no C compiler")
class CTest(unittest.TestCase):
    def test_frames(self):
        _, text = read_patch("0015")
        out = build_run((HEAD % bridge_block(text)) + HARNESS_MAIN, "lift_prompt_")[0].split()
        self.assertEqual(out, [
            "0:18:18:30", "0:0:0:30", "0:7:7:30",      # none (and an unknown word): the game's action, flags loaded
            "0:0:0:0", "0:0:0:0",                      # carried: w8, +0x1854 and w9 are 0 (the clear)
            "0:18:18:30",                              # carried no more: the game's
            "0:18:18:30",                              # the module off: the game's, whatever the word says
            "2",                                       # logs: 2 carried
        ])

    def test_host_lookup_builds_and_gives_none_without_the_module(self):
        _, text = read_patch("0015")
        d = tempfile.mkdtemp(prefix="lift_prompt_host_")
        try:
            for name, body in (("coop_lift_prompt.c", added(text, "host/coop_lift_prompt.c")),
                               ("hos_coop_lift_prompt.h", added(text, "host/hos_coop_lift_prompt.h")), ("main.c", HOST_MAIN)):
                with open(os.path.join(d, name), "w", encoding="utf-8", newline="\n") as f:
                    f.write(body)
            exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
            extra = [] if os.name == "nt" else ["-ldl"]
            subprocess.run([find_cc(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", d, "-o", exe,
                            os.path.join(d, "coop_lift_prompt.c"), os.path.join(d, "main.c")] + extra, check=True)
            out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split()
        finally:
            shutil.rmtree(d, ignore_errors=True)
        self.assertEqual(out, ["0"])


if __name__ == "__main__":
    unittest.main()
