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
Then a module one protocol behind (the server newer): refused wrong_protocol_version, no crash.
Player ids (protocol 27, design-perma-ban-0144): the module reads HOST_ID and sends no PLAYER_ID, so the host takes it
as an older game (docs/protocol.md "Player ids"). The first run's host has its id and no ban: welcomed (host id seen).
A dedicated server that keeps a ban: refused wrong_coop_version, no crash. A listen host that keeps a ban: the module is
held and the host asked ("their game cannot prove who they are"), no crash.
The protocol is always kProtocolVersion read from messages/session.hpp, so a bump that changes HELLO, WELCOME or the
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

# kProtocolVersion and RefuseReason live in messages/session.hpp since the header split (bs-11).
PROTOCOL = REPO / "coop" / "protocol"
PROTOCOL_HPP = PROTOCOL / "include" / "coop" / "protocol" / "messages" / "session.hpp"


def protocol_version() -> int:
    m = re.search(r"kProtocolVersion\s*=\s*(\d+)", PROTOCOL_HPP.read_text(encoding="utf-8"))
    if not m:
        sys.exit("net_host: kProtocolVersion not found in messages/session.hpp")
    return int(m.group(1))


def refuse_reason(name: str) -> int:
    """RefuseReason::<name>'s number in messages/session.hpp (the module names reasons by the same table)."""
    m = re.search(rf"\b{name}\s*=\s*(\d+)", PROTOCOL_HPP.read_text(encoding="utf-8"))
    if not m:
        sys.exit(f"net_host: RefuseReason::{name} not found in messages/session.hpp")
    return int(m.group(1))


# Host options a session may have set (server/options.cpp): the server sends the joiner what they put in force after
# WELCOME; the module reads none of them and must skip each one whole and stay in.
HOST_OPTIONS = ["--pvp", "on", "--party-wait", "on", "--dbno", "on", "--difficulty", "custom:150,200,125"]


def public_password(room: str) -> str:
    """public_join_password(room) (coop/protocol/src/join_password.cpp): kPublicPasswordTag, then the room in lower case."""
    hpp = PROTOCOL / "include" / "coop" / "protocol" / "join_password.hpp"
    m = re.search(r'kPublicPasswordTag\s*=\s*"([^"]*)"', hpp.read_text(encoding="utf-8"))
    if not m:
        sys.exit("net_host: kPublicPasswordTag not found in join_password.hpp")
    return m.group(1) + room.lower()


def bans_dir(out: Path, name: str, ban: bool) -> Path:
    """A fresh folder for coop_server --bans-file (server/host_service.cpp open_kept_bans): the host's id
    (coop-host-key.txt) is made there; with ban, the old bans file holds one raw key, read once into the kept list as
    an earlier ban ("ban list: 1 kept"). Returns the bans file's path."""
    d = out / name
    d.mkdir(parents=True, exist_ok=True)
    for f in d.iterdir():
        f.unlink()
    bans = d / "bans.txt"
    bans.write_text(("k:" + "5a" * 16 + "\n") if ban else "", encoding="utf-8")
    return bans


def server_lines(text: str, *words: str) -> None:
    for line in text.splitlines():
        if any(w in line.lower() for w in words):
            print(line)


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
    cmd = [clangxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(HERE / "net_host_harness.cpp"),
           "-I", str(PROTOCOL / "include"), str(PROTOCOL / "src" / "os_random.cpp"), *objs, "-o", str(exe)]
    if os.name == "nt":
        cmd += ["-lws2_32", "-lbcrypt", "-D_CRT_SECURE_NO_WARNINGS"]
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


def wait_listening(srv: subprocess.Popen, log_path: Path, port: int) -> None:
    """Back once the server says it listens on port (its log). Not a fixed sleep: on a loaded PC the server took longer
    than 1 s, and a join sent to a port not open yet ends in Windows' port-unreachable ("enet_host_service error"). A
    server that never says so ends by its own --run-for-ms, and that is the failure told."""
    while f"listening on port {port} " not in log_path.read_text(encoding="utf-8", errors="replace"):
        if srv.poll() is not None:
            sys.exit(f"net_host: the server ended (exit {srv.returncode}) and never listened on port {port}:\n"
                     + log_path.read_text(encoding="utf-8", errors="replace"))
        time.sleep(0.05)


def end_to_end(exe: Path, server: str, client: str, out: Path, module_first: bool = False,
               host_options: list[str] | None = None, bans_file: Path | None = None) -> int:
    """module_first: the module joins first, so it is the session's host, and coop_test joins it 3 s later. With
    the seed gate (protocol 19) the server checks coop_test against the module's empty MOD_LIST; without that list
    coop_test would wait 30 s and be refused world_not_ready, so the module would see nobody join in its 15 s.
    host_options: coop_server flags of a session with host options set (HOST_OPTIONS).
    bans_file: the host keeps its id and an (empty) ban list there: the module must see HOST_ID and still be let in."""
    port = free_udp_port()
    pw = "exefs-crossplay-test"
    proto = protocol_version()
    tag = ("-module-first" if module_first else "") + ("-host-options" if host_options else "")
    logs = {k: open(out / f"e2e{tag}-{k}.log", "w", encoding="utf-8")
            for k in ("server", "coop_test", "freestanding")}
    srv = subprocess.Popen([server, "--port", str(port), "--bind", "127.0.0.1", "--password", pw,
                            "--run-for-ms", "40000", *(host_options or []),
                            *(["--bans-file", str(bans_file)] if bans_file else [])],
                           stdout=logs["server"], stderr=subprocess.STDOUT)
    wait_listening(srv, out / f"e2e{tag}-server.log", port)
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
    if ok and "host id seen" not in text["freestanding"]:
        print(f"e2e{tag}: the module saw no HOST_ID (every coop_server sends one since protocol 27)")
        ok = False
    if bans_file and ok and "ban list: 0 kept" not in text["server"]:
        print(f"e2e{tag}: the server did not say 'ban list: 0 kept'")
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
        wait_listening(srv, log_path, port)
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


def dedicated_with_ban(exe: Path, server: str, out: Path) -> int:
    """A dedicated server (coop_server --public --dedicated) that keeps a ban: the module, an older game to it (no
    PLAYER_ID), is refused wrong_coop_version at the ban gate (server/session.cpp ban_gate), said by the module with the
    server's reason, no crash. The relay it names is never there: the module joins the server's own port."""
    port, relay_port = free_udp_port(), free_udp_port()
    room = "exefs-ban-test"
    proto = protocol_version()
    want = refuse_reason("wrong_coop_version")
    bans = bans_dir(out, "bans-dedicated", ban=True)
    log_path = out / "e2e-dedicated-ban-server.log"
    with open(log_path, "w", encoding="utf-8") as slog:
        srv = subprocess.Popen([server, "--port", str(port), "--bind", "127.0.0.1", "--relay-via", f"127.0.0.1:{relay_port}",
                                "--relay-room", room, "--public", "--dedicated", "--bans-file", str(bans),
                                "--run-for-ms", "20000"],
                               stdin=subprocess.DEVNULL, stdout=slog, stderr=subprocess.STDOUT)
        wait_listening(srv, log_path, port)
        fs = subprocess.run([str(exe), "join", "127.0.0.1", str(port), public_password(room), "emulator", str(proto),
                             "10", "0"], capture_output=True, text=True, timeout=60)
        srv.terminate()
        srv.wait(timeout=20)
    server_text = log_path.read_text(encoding="utf-8", errors="replace")
    print("--- freestanding client (dedicated server keeping a ban) ---\n" + fs.stdout)
    print("--- server (ban / refused lines) ---")
    server_lines(server_text, "ban list", "refus", "older game")
    ok = (fs.returncode == 1 and f"REFUSED reason {want} wrong_coop_version" in fs.stdout and "host id seen" in fs.stdout
          and "ban list: 1 kept" in server_text and "an older game cannot prove who it is" in server_text)
    print(f"e2e-dedicated-ban: {'PASS' if ok else 'FAIL'} (freestanding exit {fs.returncode}, want reason {want})")
    return 0 if ok else 1


def listen_host_with_ban(exe: Path, server: str, client: str, out: Path) -> int:
    """A listen host (a player hosts: coop_test --player-id, in first: with a ban kept, only a game proven on the
    server's own PC comes in first, "the host is not in yet") that keeps a ban and asks about new players (the default):
    the module, an older game (never known), is held and the host asked "their game cannot prove who they are (an
    older version)". The module waits in proof_sent (not refused, not failed) until its own time ends; no crash."""
    port = free_udp_port()
    pw = "exefs-crossplay-test"
    proto = protocol_version()
    bans = bans_dir(out, "bans-listen", ban=True)
    logs = {k: open(out / f"e2e-listen-ban-{k}.log", "w", encoding="utf-8") for k in ("server", "coop_test")}
    srv = subprocess.Popen([server, "--port", str(port), "--bind", "127.0.0.1", "--password", pw,
                            "--bans-file", str(bans), "--run-for-ms", "25000"],
                           stdout=logs["server"], stderr=subprocess.STDOUT)
    wait_listening(srv, out / "e2e-listen-ban-server.log", port)
    ct = subprocess.Popen([client, "--connect", f"127.0.0.1:{port}", "--password", pw, "--clients", "1",
                           "--seconds", "14", "--name", "longshot", "--player-id"],
                          stdout=logs["coop_test"], stderr=subprocess.STDOUT)
    time.sleep(3.0)
    fs = subprocess.run([str(exe), "join", "127.0.0.1", str(port), pw, "emulator", str(proto), "8", "0"],
                        capture_output=True, text=True, timeout=60)
    ct_rc = ct.wait(timeout=60)
    srv.terminate()
    srv.wait(timeout=20)
    for f in logs.values():
        f.close()
    server_text = (out / "e2e-listen-ban-server.log").read_text(encoding="utf-8", errors="replace")
    print("--- freestanding client (listen host keeping a ban) ---\n" + fs.stdout)
    print("--- server (ban / held lines) ---")
    server_lines(server_text, "ban list", "held", "refus", "asks")
    if "PC id: 0 parts" in server_text:
        # (a machine with no MachineGuid / machine-id: no game can be the host's own, so nobody comes in first)
        print("e2e-listen-ban: SKIP (this machine has no PC id: no host's own game to come in first)")
        return 0
    ok = (fs.returncode == 1 and "join: state proof_sent" in fs.stdout and "host id seen" in fs.stdout
          and "FAIL" not in fs.stdout and ct_rc == 0 and "ban list: 1 kept" in server_text
          and "emulator is held for the host: their game cannot prove who they are (an older version)" in server_text)
    print(f"e2e-listen-ban: {'PASS' if ok else 'FAIL'} (freestanding exit {fs.returncode}, coop_test exit {ct_rc})")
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
    t0 = time.monotonic()
    exe = build(find_tool("clang", a.llvm), out, d)
    print(f"net_host: built in {time.monotonic() - t0:.1f} s", flush=True)
    r = subprocess.run([str(exe), "selftest"])
    if r.returncode:
        return 1
    if a.server and a.client:
        # (each case timed: a ctest TIMEOUT under load then says which one was slow)
        cases = [("host-with-identity-no-ban", lambda: end_to_end(exe, a.server, a.client, out, host_options=HOST_OPTIONS,
                                                                    bans_file=bans_dir(out, "bans-none", ban=False))),
                 ("module-first", lambda: end_to_end(exe, a.server, a.client, out, module_first=True)),
                 ("old-module", lambda: old_module_refused(exe, a.server, out)),
                 ("dedicated-with-ban", lambda: dedicated_with_ban(exe, a.server, out)),
                 ("listen-host-with-ban", lambda: listen_host_with_ban(exe, a.server, a.client, out))]
        for name, case in cases:
            t0 = time.monotonic()
            rc = case()
            print(f"net_host: case {name}: {'PASS' if rc == 0 else 'FAIL'} in {time.monotonic() - t0:.1f} s", flush=True)
            if rc:
                return rc
        return 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
