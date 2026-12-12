"""Decode the kit's own randomizer presets with the pinned OOTRR and check what they promise (row 53).

The strings are read from hookshot/src/coop_rando.h (OwnPresetString: the one source), the OOTRR release from
tools/release/kit/hookshot/OOTRR.txt (release, url, the file for this system and its SHA-256). The release file is
downloaded, its SHA-256 checked, and `ootrr settings-dump --decode <string>` run on each preset. Checked:
  - every preset decodes with no warnings;
  - every preset sets door_of_time_escape "moat" (the Ocarina of Time lies in the castle moat from the start, so
    HF Ocarina of Time Item and Song from Ocarina of Time need no Spiritual Stones);
  - open and open_fast differ only in gerudo_fortress (open / fast), as docs/randomizer.md says;
  - no preset turns on shuffle_silver_rupees (OOTRR 0.8.2 to 0.9.1 make such a seed but their build fails: "Silver Rupee not
    found in the scenes"; owner 11-29, full_open);
  - `ootrr serve --stdio` (the game's encoder, design-rando-settings-menu-0143 phase 1) answers the shared request fixture
    tests/data/ootrr-encode-request.txt, given as a FILE on stdin with its token in OOTRR_STDIO_TOKEN, with its string,
    and encodes each preset's decoded settings back to the same settings (values: the bytes may differ).
Any failure, a failed download or a wrong checksum included, exits 1 with one line saying what. Never skipped.

    python tools/rando/check_presets.py [--ootrr <path to an ootrr(.exe) of the pinned release>]
"""

import argparse
import hashlib
import io
import json
import os
import pathlib
import platform
import re
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
HEADER = ROOT / "hookshot" / "src" / "coop_rando.h"
PIN = ROOT / "tools" / "release" / "kit" / "hookshot" / "OOTRR.txt"
FIXTURE = ROOT / "tests" / "data" / "ootrr-encode-request.txt"  # tests/data/README-ootrr.txt
FIXTURE_TOKEN = "CoopFixtureToken0123456789abcdef"
FIXTURE_STRING = "OOTRR1-AMAQAJQBAETQCAJTAEAU4AICNEAQA3QC7IAYOAIBABQKQ"
HELLO = b"OOTRR stdio "


class Fail(Exception):
    pass


def own_presets(header_text):
    """{name: string} from OwnPresetString's `if (name == "x") return "OOTRR1-...";` lines."""
    found = dict(re.findall(r'if \(name == "([a-z_]+)"\) return "(OOTRR1-[A-Z0-9]+)";', header_text))
    if not found:
        raise Fail("no OwnPresetString presets found in %s" % HEADER.name)
    return found


def read_pin(text):
    pin = {}
    for line in text.splitlines():
        if line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        pin[k.strip()] = v.strip()
    for k in ("release", "url", "windows", "windows_sha256", "linux", "linux_sha256"):
        if not pin.get(k):
            raise Fail("OOTRR.txt has no %s=" % k)
    return pin


def check(decoded):
    """decoded: {name: {"settings": {...}, "warnings": [...]}} -> list of failure lines (empty: all good)."""
    bad = []
    for name, d in sorted(decoded.items()):
        if d.get("warnings"):
            bad.append("%s: OOTRR warns: %s" % (name, "; ".join(d["warnings"])))
        esc = d.get("settings", {}).get("door_of_time_escape")
        if esc != "moat":
            bad.append("%s: door_of_time_escape is %r, not 'moat' (row 53)" % (name, esc))
        if d.get("settings", {}).get("shuffle_silver_rupees"):
            bad.append("%s: shuffle_silver_rupees is on (OOTRR 0.8.2 to 0.9.1 cannot build it)" % name)
    if "open" in decoded and "open_fast" in decoded:
        a, b = decoded["open"]["settings"], decoded["open_fast"]["settings"]
        diff = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
        if diff != ["gerudo_fortress"] or a.get("gerudo_fortress") != "open" or b.get("gerudo_fortress") != "fast":
            bad.append("open and open_fast must differ only in gerudo_fortress (open / fast); they differ in: %s"
                       % ", ".join("%s (%r / %r)" % (k, a.get(k), b.get(k)) for k in diff))
    return bad


def fetch_ootrr(pin, into):
    windows = os.name == "nt"
    if not windows and (platform.system() != "Linux" or platform.machine().lower() not in ("x86_64", "amd64")):
        raise Fail("the pinned OOTRR has no file for %s %s" % (platform.system(), platform.machine()))
    name, want = (pin["windows"], pin["windows_sha256"]) if windows else (pin["linux"], pin["linux_sha256"])
    url = pin["url"].rstrip("/") + "/" + name
    try:
        with urllib.request.urlopen(url, timeout=120) as r:
            data = r.read()
    except Exception as e:  # any network error is a failure, never a skip
        raise Fail("download of %s failed: %s" % (url, e))
    got = hashlib.sha256(data).hexdigest()
    if got != want.lower():
        raise Fail("%s: SHA-256 %s, OOTRR.txt pins %s" % (name, got, want))
    exe = "ootrr.exe" if windows else "ootrr"
    if name.endswith(".zip"):
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            member = next((m for m in z.namelist() if m.replace("\\", "/").split("/")[-1] == exe), None)
            if member is None:
                raise Fail("%s has no %s" % (name, exe))
            z.extractall(into)
    else:
        with tarfile.open(fileobj=io.BytesIO(data)) as t:
            members = [m for m in t.getmembers() if m.isfile() and ".." not in m.name.split("/")]
            member = next((m.name for m in members if m.name.split("/")[-1] == exe), None)
            if member is None:
                raise Fail("%s has no %s" % (name, exe))
            t.extractall(into, members=members)
    path = pathlib.Path(into) / member
    if not windows:
        path.chmod(0o755)
    return path


def decode(ootrr, string):
    r = subprocess.run([str(ootrr), "settings-dump", "--decode", string], capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        raise Fail("ootrr settings-dump --decode %s... exited %d: %s" % (string[:16], r.returncode, r.stderr.strip()))
    try:
        return json.loads(r.stdout)
    except ValueError as e:
        raise Fail("ootrr settings-dump output is not JSON: %s" % e)


def request(path, body, token):
    """The bytes the game sends serve --stdio (coop_rando_tool.cpp Request): CRLF lines, then the body."""
    body = body.encode("utf-8") if isinstance(body, str) else body
    head = ("POST %s HTTP/1.1\r\nHost: 127.0.0.1:1\r\nOrigin: http://127.0.0.1:1\r\nX-OOTRR-Token: %s\r\n"
            "Content-Type: application/json\r\nContent-Length: %d\r\n\r\n" % (path, token, len(body)))
    return head.encode("ascii") + body


def read_answer(out, token):
    """(status, body as JSON) from serve --stdio's output: the hello line with our token, the status line, headers,
    Content-Length bytes of body. Fail when it is not one."""
    at = out.find(HELLO)
    if at < 0:
        raise Fail("serve --stdio gave no hello line: %r" % out[:200])
    eol = out.find(b"\r\n", at)
    if eol < 0 or out[at + len(HELLO):eol] != token.encode("ascii"):
        raise Fail("serve --stdio answered with another token")
    rest = out[eol + 2:]
    m = re.match(rb"HTTP/1\.1 (\d{3})", rest)
    if not m:
        raise Fail("serve --stdio's answer has no HTTP status line")
    head, _, body = rest.partition(b"\r\n\r\n")
    n = re.search(rb"\r\ncontent-length: *(\d+)", head, re.I)
    if n:
        body = body[:int(n.group(1))]
    try:
        return int(m.group(1)), json.loads(body.decode("utf-8"))
    except ValueError as e:
        raise Fail("serve --stdio's body is not JSON: %s" % e)


def serve(ootrr, request_file, token):
    """One serve --stdio run: the request FILE as stdin (as the game gives it), the token in the child's environment."""
    env = dict(os.environ, OOTRR_STDIO_TOKEN=token)
    with open(request_file, "rb") as f:
        r = subprocess.run([str(ootrr), "serve", "--stdio", "--no-update-check"], stdin=f, capture_output=True,
                           env=env, timeout=120)
    return read_answer(r.stdout, token)


def round_trip(ootrr, decoded, tmp):
    """The fixture's request answers the fixture's string; each preset's decoded settings encode back to them."""
    bad = []
    status, body = serve(ootrr, FIXTURE, FIXTURE_TOKEN)
    if status != 200 or body.get("settings_string") != FIXTURE_STRING:
        bad.append("the request fixture: HTTP %d %r, want %s" % (status, body.get("settings_string") or body, FIXTURE_STRING))
    token = "CheckPresetsToken0123456789abcde"
    for name, d in sorted(decoded.items()):
        req = pathlib.Path(tmp) / ("encode-%s.req" % name)
        req.write_bytes(request("/api/settings/encode", json.dumps({"settings": d["settings"]}, separators=(",", ":")), token))
        status, body = serve(ootrr, req, token)
        if status != 200:
            bad.append("%s: encode answered HTTP %d: %s" % (name, status, body.get("error", body)))
        elif body.get("settings") != d["settings"]:
            diff = sorted(k for k in set(d["settings"]) | set(body.get("settings", {}))
                          if d["settings"].get(k) != body.get("settings", {}).get(k))
            bad.append("%s: encode changed the settings: %s" % (name, ", ".join(diff)))
    return bad


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--ootrr", help="an ootrr of the pinned release (default: download it)")
    a = ap.parse_args(argv)
    try:
        presets = own_presets(HEADER.read_text(encoding="utf-8"))
        pin = read_pin(PIN.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:  # Windows: ootrr.exe may still be locked at exit
            ootrr = pathlib.Path(a.ootrr) if a.ootrr else fetch_ootrr(pin, tmp)
            decoded = {n: decode(ootrr, s) for n, s in presets.items()}
            bad = check(decoded) + round_trip(ootrr, decoded, tmp)
    except Fail as e:
        print("check_presets: FAIL: %s" % e)
        return 1
    for line in bad:
        print("check_presets: FAIL: %s" % line)
    if bad:
        return 1
    print("check_presets: OK: %s decoded with OOTRR %s: door_of_time_escape moat; open / open_fast differ only in "
          "gerudo_fortress; serve --stdio answers the request fixture and encodes each back to its settings"
          % (", ".join(sorted(presets)), pin["release"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
