# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and run the PC test of the ExeFS module's net code (switch/net).

    net_host.py [--llvm <LLVM bin>] [--out <folder>]                 build + selftest
    net_host.py ... --server <coop_server> --client <coop_test>       + end-to-end join

The net sources are compiled exactly as for the module (freestanding, the shim
headers in switch/net/shim, no C library headers), only for the PC; the test's
nn::socket runs on the PC's sockets (net_host_harness.cpp).

End to end: starts coop_server (password, free port), a real coop_net client
(coop_test --connect, the client Longshot games use) and the freestanding client;
passes when the freestanding client opens WELCOME and sees the coop_test player,
and coop_test (exit 0) heard from the server the whole time.
The first run has host options set (HOST_OPTIONS): the module skips what it does not read and stays in.
Then again with the module first (the session's host): coop_test must be let in, which the seed gate
(protocol 19) does only once the module sent its MOD_LIST.
Last, a module one protocol behind (the server newer): refused wrong_protocol_version, no crash.
The protocol is always kProtocolVersion read from messages.hpp, so a bump that changes HELLO, WELCOME or the
MOD_LIST without switch/net following fails here (ctest exefs_join_current_protocol, tests/CMakeLists.txt).
"""
from __future__ import annotations

import argparse
import os
import re
import socket
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
NET = REPO / "switch" / "net"
sys.path.insert(0, str(HERE))
import deps  # noqa: E402
from build import find_tool  # noqa: E402

PROTOCOL_HPP = REPO / "coop" / "protocol" / "include" / "coop" / "protocol" / "messages.hpp"


def protocol_version() -> int:
    m = re.search(r"kProtocolVersion\s*=\s*(\d+)", PROTOCOL_HPP.read_text(encoding="utf-8"))
    if not m:
        sys.exit("net_host: kProtocolVersion not found in messages.hpp")
    return int(m.group(1))


def refuse_reason(name: str) -> int:
    """RefuseReason::<name>'s number in messages.hpp (the module names reasons by the same table)."""
    m = re.search(rf"\b{name}\s*=\s*(\d+)", PROTOCOL_HPP.read_text(encoding="utf-8"))
    if not m:
        sys.exit(f"net_host: RefuseReason::{name} not found in messages.hpp")
    return int(m.group(1))


# Host options a session may have set (server/options.cpp): the server sends the joiner what they put in force after
# WELCOME; the module reads none of them and must skip each one whole and stay in.
HOST_OPTIONS = ["--pvp", "on", "--party-wait", "on", "--dbno", "on", "--difficulty", "custom:150,200,125"]


def freestanding_flags(d: dict[str, Path]) -> list[str]:
    flags = ["-O2", "-ffreestanding", "-nostdlibinc", "-fno-exceptions", "-fno-rtti", "-fno-stack-protector",
             "-I", str(NET / "shim"), "-I", str(d["enet"] / "include"), "-I", str(d["monocypher"] / "src")]
    if os.name == "nt":
        # ENet's enet.h picks win32.h on _WIN32; the module's platform is ours (shim/enet/unix.h).
        flags += ["-U_WIN32", "-U_WIN64"]
    return flags


def host_cxx_candidates(clang: str) -> list[str]:
    """clang++ beside the given clang, then (Windows) the clang Visual Studio ships with its STL."""
    given = clang.replace("clang.exe", "clang++.exe") if clang.endswith("clang.exe") else clang + "++"
    found = [given]
    if os.name == "nt":
        for base in (os.environ.get("llvmX64"),
                     os.environ.get("VCINSTALLDIR") and str(Path(os.environ["VCINSTALLDIR"]) / "Tools" / "Llvm" / "x64" / "bin")):
            if base and (Path(base) / "clang++.exe").is_file() and str(Path(base) / "clang++.exe") not in found:
                found.append(str(Path(base) / "clang++.exe"))
    return found


def host_cxx(clang: str, out: Path) -> str:
    """The clang++ that links the harness. Only the harness uses the host C++ library, and MSVC's STL refuses a clang
    older than the one it was released with (STL1000, e.g. VS 18 / STL 14.52 wants clang 22 while a CI image's stock
    LLVM is 20). So each candidate first compiles a probe with the harness's STL headers; the first that does links."""
    probe = out / "host_cxx_probe.cpp"
    probe.write_text("#include <chrono>\n#include <cstdio>\n#include <thread>\nint main() { return 0; }\n", encoding="utf-8")
    errors = []
    for cxx in host_cxx_candidates(clang):
        try:
            r = subprocess.run([cxx, "-std=c++20", "-fsyntax-only", str(probe)], capture_output=True, text=True)
        except OSError as e:
            errors.append(f"{cxx}: {e}")
            continue
        if r.returncode == 0:
            if errors:
                print(f"net_host: host C++ via {cxx} ({len(errors)} before it missing or refused by this host's C++ library)")
            return cxx
        errors.append(f"{cxx}:\n" + "\n".join((r.stdout + r.stderr).splitlines()[-4:]))
    sys.exit("net_host: no clang++ compiles against this host's C++ library:\n" + "\n".join(errors))


def build(clang: str, out: Path, d: dict[str, Path]) -> Path:
    out.mkdir(parents=True, exist_ok=True)
    objs = []
    ff = freestanding_flags(d)
    units = [(d["enet"] / s, ["-w"]) for s in deps.ENET_SOURCES]
    units.append((d["monocypher"] / "src" / "monocypher.c", ["-w"]))
    units.append((NET / "coop_join.cpp", ["-std=c++20", "-Wall", "-Wextra", "-Werror"]))
    units.append((NET / "enet_nx.cpp", ["-std=c++20", "-Wall", "-Wextra", "-Werror",
                                        "-Dsockaddr=sockaddr_bsd", "-Dpollfd=pollfd_nx"]))
    for src, extra in units:
        obj = out / (src.parent.name + "-" + src.name + ".o")
        lang = ["-x", "c"] if src.suffix == ".c" else []
        r = subprocess.run([clang, *lang, *ff, *extra, "-c", str(src), "-o", str(obj)])
        if r.returncode:
            sys.exit(f"net_host: compile failed: {src}")
        objs.append(str(obj))
    exe = out / ("net_host_harness" + (".exe" if os.name == "nt" else ""))
    clangxx = host_cxx(clang, out)
    cmd = [clangxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(HERE / "net_host_harness.cpp"), *objs,
           "-o", str(exe)]
    if os.name == "nt":
        cmd += ["-lws2_32", "-D_CRT_SECURE_NO_WARNINGS"]
    r = subprocess.run(cmd)
    if r.returncode:
        sys.exit("net_host: link failed")
    return exe


def free_udp_port() -> int:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def end_to_end(exe: Path, server: str, client: str, out: Path, module_first: bool = False,
               host_options: list[str] | None = None) -> int:
    """module_first: the module joins first, so it is the session's host, and coop_test joins it 3 s later. With
    the seed gate (protocol 19) the server checks coop_test against the module's empty MOD_LIST; without that list
    coop_test would wait 30 s and be refused world_not_ready, so the module would see nobody join in its 15 s.
    host_options: coop_server flags of a session with host options set (HOST_OPTIONS)."""
    port = free_udp_port()
    pw = "exefs-crossplay-test"
    proto = protocol_version()
    tag = ("-module-first" if module_first else "") + ("-host-options" if host_options else "")
    logs = {k: open(out / f"e2e{tag}-{k}.log", "w", encoding="utf-8")
            for k in ("server", "coop_test", "freestanding")}
    srv = subprocess.Popen([server, "--port", str(port), "--bind", "127.0.0.1", "--password", pw,
                            "--run-for-ms", "40000", *(host_options or [])], stdout=logs["server"], stderr=subprocess.STDOUT)
    time.sleep(1.0)
    ct_args = [client, "--connect", f"127.0.0.1:{port}", "--password", pw, "--clients", "1",
               "--seconds", "25", "--name", "longshot"]
    fs_args = [str(exe), "join", "127.0.0.1", str(port), pw, "emulator", str(proto), "15", "1"]
    if module_first:
        fs = subprocess.Popen(fs_args, stdout=logs["freestanding"], stderr=subprocess.STDOUT)
        time.sleep(3.0)
        ct = subprocess.Popen(ct_args, stdout=logs["coop_test"], stderr=subprocess.STDOUT)
        fs.wait(timeout=60)
    else:
        ct = subprocess.Popen(ct_args, stdout=logs["coop_test"], stderr=subprocess.STDOUT)
        time.sleep(3.0)
        fs = subprocess.run(fs_args, stdout=logs["freestanding"], stderr=subprocess.STDOUT, timeout=60)
    ct_rc = ct.wait(timeout=60)
    srv.terminate()
    srv.wait(timeout=20)
    for f in logs.values():
        f.close()
    text = {k: (out / f"e2e{tag}-{k}.log").read_text(encoding="utf-8", errors="replace") for k in logs}
    print("--- freestanding client ---\n" + text["freestanding"])
    print("--- server (join lines) ---")
    for line in text["server"].splitlines():
        if any(w in line.lower() for w in ("join", "welcome", "refus", "player", "left")):
            print(line)
    print(f"--- coop_test exit {ct_rc} (tail) ---\n" + "\n".join(text["coop_test"].splitlines()[-6:]))
    ok = fs.returncode == 0 and ct_rc == 0
    if host_options and ok and not re.search(r"skipped [1-9]", text["freestanding"]):
        print(f"e2e{tag}: the module skipped no message although the host set {' '.join(host_options)}")
        ok = False
    print(f"e2e{tag}: {'PASS' if ok else 'FAIL'} (freestanding exit {fs.returncode}, coop_test exit {ct_rc}, protocol {proto})")
    return 0 if ok else 1


def old_module_refused(exe: Path, server: str, out: Path) -> int:
    """A module one protocol behind the server (the server is newer): refused wrong_protocol_version at HELLO, said by
    the module with the server's reason, no crash (the harness exits 1 by itself, in time)."""
    port = free_udp_port()
    pw = "exefs-crossplay-test"
    proto = protocol_version() - 1
    want = refuse_reason("wrong_protocol_version")
    log_path = out / "e2e-old-module-server.log"
    with open(log_path, "w", encoding="utf-8") as slog:
        srv = subprocess.Popen([server, "--port", str(port), "--bind", "127.0.0.1", "--password", pw,
                                "--run-for-ms", "20000"], stdout=slog, stderr=subprocess.STDOUT)
        time.sleep(1.0)
        fs = subprocess.run([str(exe), "join", "127.0.0.1", str(port), pw, "emulator", str(proto), "10", "0"],
                            capture_output=True, text=True, timeout=60)
        srv.terminate()
        srv.wait(timeout=20)
    server_text = log_path.read_text(encoding="utf-8", errors="replace")
    print("--- freestanding client (one protocol behind) ---\n" + fs.stdout)
    print("--- server (refused lines) ---")
    for line in server_text.splitlines():
        if "refus" in line.lower():
            print(line)
    ok = (fs.returncode == 1 and f"REFUSED reason {want} wrong_protocol_version" in fs.stdout
          and f"refused {want}" in fs.stdout)
    print(f"e2e-old-module: {'PASS' if ok else 'FAIL'} (freestanding exit {fs.returncode}, protocol {proto} "
          f"against {proto + 1}, want reason {want})")
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--llvm")
    ap.add_argument("--out", default=str(REPO / "build" / "switch-net-host"))
    ap.add_argument("--server")
    ap.add_argument("--client")
    a = ap.parse_args()
    d = deps.fetch_all()
    out = Path(a.out)
    exe = build(find_tool("clang", a.llvm), out, d)
    r = subprocess.run([str(exe), "selftest"])
    if r.returncode:
        return 1
    if a.server and a.client:
        return (end_to_end(exe, a.server, a.client, out, host_options=HOST_OPTIONS)
                or end_to_end(exe, a.server, a.client, out, module_first=True)
                or old_module_refused(exe, a.server, out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
