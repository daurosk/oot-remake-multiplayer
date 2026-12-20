#!/usr/bin/env python3
"""host_compile_check_v4.py: compile, syntax only, the C and C++ a player's PC compiles at the game's first start, on a
Longshot tree with hookshot/patches-v4 applied (PIN-v4's commit + the train), so a patch that no longer compiles stops CI
and not a player's first start (fix-v420-game-build-nvn-native-0144: 0035's flatten() call kept v4.1.0's two arguments,
v4.2.0's flatten takes four; nothing compiled the patched v4 host before a player did).

What it compiles, by the rules of Longshot's builder (builder/crates/build-compile/src/plan.rs at the pin):
  - host_sources(): every host/*.c but pgo_rt.c and dav1d_av1.c (dav1d is off in a release); on Linux not display.c,
    mf_av1.c, rx_nowgpu.c, and host/posix/{win32_posix,display_sdl,linux_stubs,prof}.c besides; game/*.c and game/*.cpp
    (C++ with -std=c++17 -fno-exceptions -fno-rtti). Flags of plan_host(): the target's (toolchain.rs), the release's CPU
    (-march=x86-64-v3 -ffp-contract=off), -I host/posix -D_GNU_SOURCE on Linux, -I host -I builder/rt (the lift's
    headers; the builder writes them to gen/rt from there), -Wno-everything -O2 -mcx16 -DA64_RUNTIME, opus and zstd's
    include folders, and --include (ffmpeg's headers).
  - with --headers (the tools' headers folder: vulkanheaders/, spirv-headers/, vulkanmemoryallocator/, one version
    folder each): the renderer's own files of vk_sources() (gpu/vk/*.cpp but vk_ngx_msvc_rt.cpp,
    gpu/vk/{settings,texdecode}/*.cpp), all of them since the patches change headers they share (vk_internal.h,
    switches.def, ...), and of eden/, sirit/src/ the ones a patch touches; never tests/; with plan_renderer()'s flags
    (vk_shader.cpp's LONGSHOT_SHADER_STAMP too). They include the compiled shaders (gpu/vk/shaders, gpu/vk/host_shaders
    *_spv.h): run it after they are in the tree.

  - the C++ driver as Toolchain::find() picks it (toolchain.rs): --cxx when given; else the clang++ beside --cc; else, on
    Linux, --cc itself with --driver-mode=g++ (tools.lock's llvm has no clang++: a player's first start runs bin/clang so).
    A compiler that is not there is one error line and exit 1, before anything is compiled.

    host_compile_check_v4.py <tree> --target windows|linux --cc <clang> [--cxx <clang++>] [--sysroot DIR]
        [--include DIR ...] [--headers DIR] [--patches hookshot/patches-v4] [--jobs N]

Prints each failing file with its error lines; exit 1 on any failure, 0 when all compile; 2 on a bad call.
"""
import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CPU = ["-march=x86-64-v3", "-ffp-contract=off"]
TARGET = {
    "windows": ["--target=x86_64-w64-mingw32", "-fms-extensions", "-D_CRT_SECURE_NO_WARNINGS"],
    "linux": [],
}
LINUX_SKIP = {"display.c", "mf_av1.c", "rx_nowgpu.c"}
LINUX_POSIX = ["win32_posix.c", "display_sdl.c", "linux_stubs.c", "prof.c"]
GAME_CXX = ["-std=c++17", "-fno-exceptions", "-fno-rtti"]
VK_PRE = ["algorithm", "cstdio", "cstdlib", "cstring", "functional", "string", "vector"]
VK_DIRS = ("settings/", "texdecode/", "eden/", "sirit/src/")


def tool(cmd):
    """A compiler: a path as is (spaces and all), else a command line (a test's fake compiler)."""
    return [cmd] if os.path.isfile(cmd) else shlex.split(cmd)


def cxx_driver(a):
    """The C++ compiler command, as Longshot's Toolchain::find() (toolchain.rs at the pin): an explicit --cxx; else the
    clang++ beside clang (llvm-mingw has one, and the Windows game always takes it); else, for Linux, clang itself with
    --driver-mode=g++ (tools.lock's llvm bundle has no aliases: no bin/clang++). A command-line --cc (a test's fake
    compiler) or a non-clang one is its own C++ driver, as before."""
    if a.cxx:
        return tool(a.cxx)
    cc = tool(a.cc)
    if not os.path.isfile(a.cc) or not os.path.basename(a.cc).lower().startswith("clang"):
        return cc
    exe = ".exe" if a.cc.lower().endswith(".exe") else ""
    beside = os.path.join(os.path.dirname(a.cc), "clang++" + exe)
    if os.path.isfile(beside):
        return [beside]
    if a.target == "windows":
        return [beside]   # (llvm-mingw's clang++ is required: missing() reports it)
    return cc + ["--driver-mode=g++"]


def missing(cmd):
    """The program a compiler command starts, when it is neither a file nor on PATH; else None."""
    prog = cmd[0] if cmd else ""
    return None if prog and (os.path.isfile(prog) or shutil.which(prog)) else (prog or "(empty)")


def files(d, ext):
    return sorted(f for f in os.listdir(d) if f.endswith(ext)) if os.path.isdir(d) else []


def host_sources(tree, target):
    linux = target == "linux"
    out = ["host/" + f for f in files(os.path.join(tree, "host"), ".c")
           if f not in ("pgo_rt.c", "dav1d_av1.c") and not (linux and f in LINUX_SKIP)]
    out += ["game/" + f for f in files(os.path.join(tree, "game"), ".c") + files(os.path.join(tree, "game"), ".cpp")]
    if linux:
        out += ["host/posix/" + f for f in LINUX_POSIX if os.path.isfile(os.path.join(tree, "host", "posix", f))]
    return out


def vk_own(tree):
    """vk_sources()' own files: gpu/vk/*.cpp but the NGX runtime shim, gpu/vk/settings/*.cpp, gpu/vk/texdecode/*.cpp."""
    vk = os.path.join(tree, "gpu", "vk")
    out = ["gpu/vk/" + f for f in files(vk, ".cpp") if f != "vk_ngx_msvc_rt.cpp"]
    for sub in ("settings", "texdecode"):
        out += ["gpu/vk/%s/%s" % (sub, f) for f in files(os.path.join(vk, sub), ".cpp")]
    return out


def touched_vk(tree, patches):
    """The gpu/vk C++ files of vk_sources() that a patch of the train names (new side), in the tree."""
    names = set()
    for p in files(patches, ".patch"):
        with open(os.path.join(patches, p), encoding="utf-8", errors="replace") as fh:
            for line in fh:
                m = re.match(r"^\+\+\+ b/gpu/vk/(\S+\.cpp)\s*$", line)
                if m:
                    names.add(m.group(1))
    keep = []
    for rel in sorted(names):
        top = "/" not in rel and rel != "vk_ngx_msvc_rt.cpp"
        if (top or rel.startswith(VK_DIRS)) and os.path.isfile(os.path.join(tree, "gpu", "vk", rel)):
            keep.append("gpu/vk/" + rel)
    return keep


def one_version(d):
    """headers/<name>/<version>: the one version folder (the tools install keeps one)."""
    subs = sorted(s for s in os.listdir(d) if os.path.isdir(os.path.join(d, s))) if os.path.isdir(d) else []
    if len(subs) != 1:
        raise SystemExit(f"host_compile_check_v4: {d}: expected one version folder, found {subs}")
    return os.path.join(d, subs[0])


def jobs(a):
    tree = a.tree
    tgt = TARGET[a.target] + (["--sysroot=" + a.sysroot] if a.sysroot and a.target == "linux" else [])
    posix = ["-I", "host/posix", "-D_GNU_SOURCE"] if a.target == "linux" else []
    inc = [x for d in a.include for x in ("-I", d)]
    host = tgt + CPU + posix + ["-I", "host", "-I", "builder/rt", "-Wno-everything", "-O2", "-mcx16", "-DA64_RUNTIME",
                                "-I", "third_party/opus/include", "-I", "third_party/zstd/lib"] + inc
    cc, cxx = tool(a.cc), cxx_driver(a)
    out = []
    for src in host_sources(tree, a.target):
        if src.endswith(".cpp"):
            out.append((src, cxx + host + GAME_CXX + ["-fsyntax-only", src]))
        else:
            out.append((src, cc + host + ["-fsyntax-only", src]))
    if a.headers:
        vkh = one_version(os.path.join(a.headers, "vulkanheaders"))
        spv = one_version(os.path.join(a.headers, "spirv-headers"))
        vma = one_version(os.path.join(a.headers, "vulkanmemoryallocator"))
        vf = tgt + CPU + (["-fPIC", "-I", "host/posix", "-D_GNU_SOURCE"] if a.target == "linux" else [])
        vf += [x for h in VK_PRE for x in ("-include", h)]
        vf += ["-std=c++20", "-O2", "-DNDEBUG", "-Wno-everything", "-DVK_NO_PROTOTYPES", "-DMKWVK_BUILDING",
               "-DLONGSHOT_RELEASE"]
        for d in ("gpu/vk/compat", "gpu/compat", "gpu/vk/eden", "gpu/vk/sirit/include", "gpu/vk/sirit/src",
                  os.path.join(spv, "include"), os.path.join(spv, "include", "spirv", "unified1"),
                  os.path.join(vkh, "include"), os.path.join(vma, "include"), "gpu/vk", "third_party/zbic"):
            vf += ["-I", d]
        for src in sorted(set(vk_own(tree)) | set(touched_vk(tree, a.patches))):
            own = ["-DLONGSHOT_SHADER_STAMP=0x0ull"] if src == "gpu/vk/vk_shader.cpp" else []
            out.append((src, cxx + vf + own + ["-fsyntax-only", src]))
    return out


def run(job, tree):
    src, cmd = job
    try:
        r = subprocess.run(cmd, cwd=tree, capture_output=True, text=True, errors="replace",
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))   # (standalone: no hs import)
    except OSError as e:
        return src, 1, str(e)
    return src, r.returncode, r.stdout + r.stderr


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("tree")
    ap.add_argument("--target", choices=sorted(TARGET), required=True)
    ap.add_argument("--cc", required=True)
    ap.add_argument("--cxx")
    ap.add_argument("--sysroot")
    ap.add_argument("--include", action="append", default=[])
    ap.add_argument("--headers")
    ap.add_argument("--patches", default=os.path.join(REPO, "hookshot", "patches-v4"))
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    a = ap.parse_args(argv)
    if not os.path.isdir(os.path.join(a.tree, "host")):
        print(f"host_compile_check_v4: {a.tree} has no host/ (not a Longshot tree)", file=sys.stderr)
        return 2
    gone = [d for d in a.include + ([a.headers] if a.headers else []) if not os.path.isdir(d)]
    if gone:
        print(f"host_compile_check_v4: no such folder: {', '.join(gone)}", file=sys.stderr)
        return 2
    for what, cmd in (("--cc", tool(a.cc)), ("C++ driver", cxx_driver(a))):
        prog = missing(cmd)
        if prog:
            print(f"host_compile_check_v4: no compiler: {what} {prog} does not exist (nothing compiled)", file=sys.stderr)
            return 1
    todo = jobs(a)
    with ThreadPoolExecutor(max(1, a.jobs)) as ex:
        done = list(ex.map(lambda j: run(j, a.tree), todo))
    bad = [(s, t) for s, rc, t in done if rc != 0]
    for s, t in bad:
        lines = [ln for ln in t.splitlines() if "error" in ln] or t.splitlines()[-5:]
        print(f"FAIL {s}")
        for ln in lines[:20]:
            print("  " + ln)
    nvk = sum(1 for s, _ in todo if s.startswith("gpu/"))
    print(f"host_compile_check_v4 ({a.target}): {len(todo)} files ({len(todo) - nvk} host, {nvk} gpu/vk"
          f"{'' if a.headers else ': skipped, no --headers'}), {len(bad)} failed")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
