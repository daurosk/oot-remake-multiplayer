#!/usr/bin/env python3
"""patches-v4 0009 (v3 0023 + 0076, design-v3-to-v4-test-move-0145 P1-A): the co-op guards on Longshot 4's source with
patches-v4 applied (tools/ci/longshot_v4_tree.sh). v4 has no nx2 lifter: each guard is a `replace` site of
game/sites/sites.toml whose handler is C in host/coop_bridge.c, so the handlers are cut out of coop_bridge.c as the patched
source has them and run with a stand-in Ctx:
    python -I -B null_guards_v4_test.py <patched source> [--cc gcc]
Checked:
  1. wiring: every coop.null.* / coop.heapNull site of game-core's engine.rs is in sites.toml and site_owners.txt, its
     host_sys::sites function maps (sites.rs) to a hos_coop_site_* that game_host.h declares and coop_bridge.c defines.
  2. each null_<size><dest>_x<base>_<offset> handler: a base of 0 or under 1 MB (the guest's unmapped first MB) puts 0 in
     the destination register; a real base loads 1, 4 or 8 bytes at base + offset into it (zero-extended); return 0.
  3. heap_null: x0 != 0 (the pool was made) returns 0 and leaves every register; x0 == 0 returns 1 (the jump to the
     game's own null return), also with a frame chain to read for the log.
  4. the ModelBind guards (patches-v4 0050, 0096: jellyfish_unstick, arm_cut, unbind_none): wired as in 1; with a ModelBind
     0 (as shipped), with none (no actor, no parts, no bind) 1 (the jump to the function's own return).
The Rust side (the sites crate's tests: builder/crates/sites/tests/repository.rs reads site_owners.txt; host-sys and
game-core) runs in longshot-crates' cargo tests on the same tree. Exit status 0 when all hold.
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HANDLER = re.compile(r"^int (hos_coop_site_(?:null_\w+|heap_null|jellyfish_unstick|arm_cut|unbind_none))\(Ctx \*c\) \{", re.M)
SHAPE = re.compile(r"null_([bwx])(\d+)_x(\d+)_([0-9a-f]+)$")
SIZE = {"b": 1, "w": 4, "x": 8}

PRELUDE = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; } Ctx;
#define A64_PTR(a) ((void *)(uintptr_t)(a))
static int logged;
#define COOP_U64(a) (*(uint64_t *)A64_PTR(a))
static void hos_log(const char *f, ...) { (void)f; logged++; }
'''


def fail(msg):
    print("FAIL: " + msg)
    sys.exit(1)


def block(text, start):
    """the function starting at start, through its closing brace"""
    at = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[at] == "{") - (text[at] == "}")
        at += 1
    return text[start:at]


def wiring(src):
    engine = (src / "game/crates/game-core/src/engine.rs").read_text(encoding="utf-8")
    sites_rs = (src / "game/crates/host-sys/src/sites.rs").read_text(encoding="utf-8")
    toml = (src / "game/sites/sites.toml").read_text(encoding="utf-8")
    owners = (src / "builder/crates/sites/tests/site_owners.txt").read_text(encoding="utf-8")
    header = (src / "host/game_host.h").read_text(encoding="utf-8")
    bridge = (src / "host/coop_bridge.c").read_text(encoding="utf-8")
    calls = re.findall(r'site: "(coop\.(?:null\.at[0-9a-f]+|heapNull|boss\.jellyfishUnstick|boss\.armCut|bind\.unbindNone))", handler: Handler::C\(host_sys::sites::(\w+)\(\)\)',
                       engine)
    if not calls:
        fail("game-core's engine.rs has no coop.null.* site (patches-v4 0009 not applied)")
    if not any(s == "coop.heapNull" for s, _ in calls):
        fail("engine.rs has no coop.heapNull site (v3 0076's part of patches-v4 0009)")
    for bind in ("coop.boss.jellyfishUnstick", "coop.boss.armCut", "coop.bind.unbindNone"):
        if not any(s == bind for s, _ in calls):
            fail("engine.rs has no %s site (patches-v4 0050, 0096)" % bind)
    defined = set(HANDLER.findall(bridge))
    for site, fn in calls:
        if not re.search(r'^name = "%s"' % re.escape(site), toml, re.M):
            fail("sites.toml has no site %s" % site)
        if not re.search(r"^%s\t" % re.escape(site), owners, re.M):
            fail("site_owners.txt has no %s" % site)
        m = re.search(r"^\s*%s => (\w+);" % re.escape(fn), sites_rs, re.M)
        if not m:
            fail("sites.rs maps no %s (site %s)" % (fn, site))
        c = m.group(1)
        if c not in defined:
            fail("coop_bridge.c defines no %s (site %s)" % (c, site))
        if "int %s(Ctx *c);" % c not in header:
            fail("game_host.h declares no %s" % c)
    return len(calls), sorted(defined)


def harness(handlers):
    lines = ["#include <stdlib.h>", "static int bad;",
             "#define EXPECT(c, what) do { if (!(c)) { printf(\"FAIL %s: %s\\n\", what, #c); bad = 1; } } while (0)",
             "int main(void) {",
             "    static uint8_t mem[0x2000];",
             "    for (unsigned i = 0; i < sizeof mem; i++) mem[i] = (uint8_t)(0x81 + i * 7);",
             "    Ctx c;"]
    shaped = 0
    for h in handlers:
        m = SHAPE.search(h)
        if not m:
            continue
        size, dest, base, off = SIZE[m.group(1)], int(m.group(2)), int(m.group(3)), int(m.group(4), 16)
        if off + size > 0x2000:
            fail("%s reads past the test's memory (+%#x)" % (h, off))
        shaped += 1
        t = {1: "uint8_t", 4: "uint32_t", 8: "uint64_t"}[size]
        for b in ("0", "0xfff00"):   # (null, and a base under 1 MB: the guest's unmapped first MB)
            lines += ["    memset(&c, 0xa5, sizeof c); c.x[%d] = %s;" % (base, b),
                      '    EXPECT(%s(&c) == 0 && c.x[%d] == 0, "%s with x%d = %s");' % (h, dest, h, base, b)]
        lines += ["    memset(&c, 0xa5, sizeof c); c.x[%d] = (uint64_t)(uintptr_t)mem;" % base,
                  "    { %s want; memcpy(&want, mem + %#x, sizeof want);" % (t, off),
                  '      EXPECT(%s(&c) == 0 && c.x[%d] == (uint64_t)want, "%s loads %d bytes at +%#x"); }'
                  % (h, dest, h, size, off)]
    if "hos_coop_site_heap_null" in handlers:
        lines += ["    memset(&c, 0, sizeof c); c.x[0] = 0x1234; c.x[21] = 77;",
                  '    EXPECT(hos_coop_site_heap_null(&c) == 0 && c.x[21] == 77, "heap_null leaves a made pool");',
                  "    memset(&c, 0, sizeof c); c.x[20] = 3; c.x[22] = 0x8000;",
                  '    EXPECT(hos_coop_site_heap_null(&c) == 1, "heap_null takes the null return (no frame)");',
                  "    { uint64_t f2[2] = {0, 0x2222}, f1[2] = {(uint64_t)(uintptr_t)f2, 0x1111};",
                  "      memset(&c, 0, sizeof c); c.x[29] = (uint64_t)(uintptr_t)f1;",
                  '      EXPECT(hos_coop_site_heap_null(&c) == 1, "heap_null takes the null return (a frame chain)"); }',
                  '    EXPECT(logged > 0, "the guards say what they did");']
    for h, reg in (("hos_coop_site_jellyfish_unstick", 19), ("hos_coop_site_arm_cut", 0)):
        lines += ["    { static uint64_t actor[0x60], parts[8]; actor[0x270 / 8] = (uint64_t)(uintptr_t)parts; parts[3] = 0x200000;",
                  "      memset(&c, 0, sizeof c); c.x[%d] = (uint64_t)(uintptr_t)actor;" % reg,
                  '      EXPECT(%s(&c) == 0, "%s: bound, as shipped");' % (h, h),
                  '      parts[3] = 0; EXPECT(%s(&c) == 1, "%s: no ModelBind");' % (h, h),
                  '      actor[0x270 / 8] = 0; EXPECT(%s(&c) == 1, "%s: no parts");' % (h, h),
                  '      c.x[%d] = 0; EXPECT(%s(&c) == 1, "%s: no actor"); }' % (reg, h, h)]
    lines += ["    memset(&c, 0, sizeof c); c.x[0] = 0x200000;",
              '    EXPECT(hos_coop_site_unbind_none(&c) == 0, "unbind_none: a ModelBind, as shipped");',
              '    c.x[0] = 0; EXPECT(hos_coop_site_unbind_none(&c) == 1, "unbind_none: none");']
    lines += ['    if (!bad) puts("ok: %d handlers run");' % len(handlers), "    return bad;", "}"]
    return "\n".join(lines) + "\n", shaped


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source", type=Path)
    ap.add_argument("--cc", default="gcc")
    a = ap.parse_args()
    src = a.source.resolve()
    sites, handlers = wiring(src)
    bridge = (src / "host/coop_bridge.c").read_text(encoding="utf-8")
    if "hos_coop_site_heap_null" not in handlers:
        fail("coop_bridge.c has no hos_coop_site_heap_null (v3 0076's part of patches-v4 0009)")
    start = bridge.index("#define COOP_NULL_BELOW")
    said = bridge.index("static void null_said(")
    code = [bridge[start:bridge.index("\n", start) + 1], block(bridge, said)]
    code += [block(bridge, m.start()) for m in HANDLER.finditer(bridge)]
    main_c, shaped = harness(handlers)
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        (t / "guards.c").write_text(PRELUDE + "\n".join(code) + "\n" + main_c, encoding="utf-8")
        exe = t / "guards"
        r = subprocess.run([a.cc, "-std=gnu11", "-O1", "-Wall", "-Wno-unused-function", "-o", str(exe), str(t / "guards.c")],
                           capture_output=True, text=True)
        if r.returncode:
            fail("the guards did not compile:\n" + (r.stdout + r.stderr)[-3000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout.strip())
        if r.returncode:
            fail("patches-v4 0009's guards")
    print("null_guards_v4_test: ok (%d sites wired; %d load guards and heap_null run)" % (sites, shaped))


if __name__ == "__main__":
    main()
