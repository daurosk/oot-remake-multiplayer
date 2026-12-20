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
  - dungeons_hard (row 498, "Shuffled dungeons (hard)") has the values of DUNGEONS_HARD, and differs from OOTRR's own
    defaults (`ootrr settings-dump`, each setting's "default") only in those keys;
  - `ootrr serve --stdio` (the game's encoder, design-rando-settings-menu-0143 phase 1) answers the shared request fixture
    tests/data/ootrr-encode-request.txt, given as a FILE on stdin with its token in OOTRR_STDIO_TOKEN, with its string,
    and encodes each preset's decoded settings back to the same settings (values: the bytes may differ);
  - `ootrr settings-dump --compact` (the schema the game's Customize settings pages are built from, design phase 5) has
    the shape coop_rando_schema.cpp reads (schema_version 1, settings with id / kind / label / default, choices,
    number ranges, menu pages > sections > items or ids, presets), and is the dump committed as
    tests/data/ootrr-schema-<release>.json (the game's tests read that one: a pin move brings its new dump).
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
DATA = ROOT / "tests" / "data"
SCHEMA_VERSION = 1  # coop_rando_schema.h kSchemaVersion
HELLO = b"OOTRR stdio "
# Row 498 (design-rando-preset-498 phase 1): the settings the dungeons_hard string must decode to; every other setting
# is OOTRR's default (door_of_time_escape "moat" is the default in 0.9.x).
DUNGEONS_HARD = {
    "shuffle_entrances": "dungeons", "shuffle_pots": "all", "shuffle_crates": "all", "shuffle_rocks": "all",
    "shuffle_grass": "all", "open_forest": "open", "open_kakariko": "open", "zora_fountain": "open",
    "door_of_time_condition": "open", "door_of_time_escape": "moat", "enemy_health": 125, "enemy_damage": 125,
}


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


def check(decoded, defaults=None):
    """decoded: {name: {"settings": {...}, "warnings": [...]}}, defaults: {setting: OOTRR's default} (None: not checked)
    -> list of failure lines (empty: all good)."""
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
    if "dungeons_hard" in decoded:
        s = decoded["dungeons_hard"].get("settings", {})
        wrong = sorted(k for k, v in DUNGEONS_HARD.items() if s.get(k) != v)
        if wrong:
            bad.append("dungeons_hard: %s" % ", ".join("%s is %r, not %r" % (k, s.get(k), DUNGEONS_HARD[k]) for k in wrong))
        if defaults is not None:
            extra = sorted(k for k in set(s) | set(defaults) if k not in DUNGEONS_HARD and s.get(k) != defaults.get(k))
            if extra:
                bad.append("dungeons_hard: differs from OOTRR's defaults outside its own settings in: %s"
                           % ", ".join("%s (%r, default %r)" % (k, s.get(k), defaults.get(k)) for k in extra))
    return bad


def default_settings(ootrr):
    """{setting id: default} from `ootrr settings-dump --compact` (the settings page's own schema)."""
    r = subprocess.run([str(ootrr), "settings-dump", "--compact"], capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        raise Fail("ootrr settings-dump exited %d: %s" % (r.returncode, r.stderr.strip()))
    try:
        return {s["id"]: s.get("default") for s in json.loads(r.stdout)["settings"]}
    except (ValueError, KeyError, TypeError) as e:
        raise Fail("ootrr settings-dump output is not the settings schema: %s" % e)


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


def dump_shape(dump):
    """What in an `ootrr settings-dump --compact` (parsed) the game's parser (coop_rando_schema.cpp Parse) would not
    read: a list of lines, empty when it reads it all. Unknown fields are fine (the parser leaves them out)."""
    bad = []
    if not isinstance(dump, dict):
        return ["the dump is no JSON object"]
    if dump.get("schema_version") != SCHEMA_VERSION:
        bad.append("schema_version is %r, the game reads %d" % (dump.get("schema_version"), SCHEMA_VERSION))
    if not str(dump.get("string_prefix", "")).startswith("OOTRR"):
        bad.append("string_prefix is %r" % dump.get("string_prefix"))
    settings = dump.get("settings")
    if not isinstance(settings, list) or not settings:
        bad.append("no settings")
        settings = []
    ids = set()
    for s in settings:
        sid = s.get("id") if isinstance(s, dict) else None
        if not isinstance(s, dict) or not sid or not s.get("kind") or not s.get("label") or "default" not in s:
            bad.append("setting %s has no id, kind, label or default" % (sid or "?"))
            continue
        ids.add(sid)
        kind = s["kind"]
        if kind not in ("toggle", "choice", "number", "multi", "list"):
            bad.append("setting %s has a kind the game does not draw: %s" % (sid, kind))
        if kind in ("choice", "multi") and not [c for c in s.get("choices") or [] if isinstance(c, dict) and c.get("id")]:
            bad.append("setting %s has no choices" % sid)
        if kind == "number" and not (isinstance(s.get("min"), (int, float)) and isinstance(s.get("max"), (int, float))):
            bad.append("setting %s has no min or max" % sid)
        for d in s.get("deps") or []:
            if not isinstance(d, dict) or not d.get("on") or not ({"is", "not", "in"} & set(d)):
                bad.append("setting %s has a dep the game does not read: %r" % (sid, d))
    menu = dump.get("menu")
    if not isinstance(menu, list) or not menu:
        bad.append("no menu pages")
        menu = []
    for p in menu:
        if not isinstance(p, dict) or not p.get("id") or not p.get("label") or not isinstance(p.get("sections"), list):
            bad.append("a menu page has no id, label or sections: %r" % (p.get("id") if isinstance(p, dict) else p))
            continue
        for sec in p["sections"]:
            items = sec.get("items") or []
            for it in items:
                iid = it if isinstance(it, str) else it.get("id") if isinstance(it, dict) else None
                if iid and iid not in ids:
                    bad.append("page %s lists %s, which is no setting" % (p["id"], iid))
                if isinstance(it, dict) and not iid and not it.get("stub"):
                    bad.append("page %s has an item with neither id nor stub" % p["id"])
            for iid in sec.get("ids") or []:
                if iid not in ids:
                    bad.append("page %s lists %s, which is no setting" % (p["id"], iid))
    for pr in dump.get("presets") or []:
        if not isinstance(pr, dict) or not pr.get("id") or not isinstance(pr.get("settings", {}), dict):
            bad.append("a preset has no id or settings: %r" % pr)
    return bad


def committed_dump(release):
    """The dump the game's tests read for this release (tests/data/ootrr-schema-0.9.1.json for v0.9.1)."""
    return DATA / ("ootrr-schema-%s.json" % release.lstrip("v"))


def check_dump(ootrr, release):
    r = subprocess.run([str(ootrr), "settings-dump", "--compact"], capture_output=True, text=True, encoding="utf-8",
                       timeout=120)  # (UTF-8 as printed: Windows would read it as cp1252, "Dampé" garbled)
    if r.returncode != 0:
        return ["ootrr settings-dump --compact exited %d: %s" % (r.returncode, r.stderr.strip()[:200])]
    out = r.stdout
    try:
        dump = json.loads(out[out.find("{"):out.rfind("}") + 1])
    except ValueError as e:
        return ["ootrr settings-dump --compact is not JSON: %s" % e]
    bad = ["settings-dump: %s" % b for b in dump_shape(dump)]
    data = committed_dump(release)
    if not data.is_file():
        bad.append("no %s: commit the pinned OOTRR's dump (settings-dump --compact) there" % data.relative_to(ROOT))
    elif json.loads(data.read_text(encoding="utf-8")) != dump:
        bad.append("%s is not the pinned OOTRR's dump: write it again with settings-dump --compact" % data.relative_to(ROOT))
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
            bad = check(decoded, default_settings(ootrr)) + round_trip(ootrr, decoded, tmp) + check_dump(ootrr, pin["release"])
    except Fail as e:
        print("check_presets: FAIL: %s" % e)
        return 1
    for line in bad:
        print("check_presets: FAIL: %s" % line)
    if bad:
        return 1
    print("check_presets: OK: %s decoded with OOTRR %s: door_of_time_escape moat; open / open_fast differ only in "
          "gerudo_fortress; dungeons_hard = OOTRR's defaults + its %d settings; serve --stdio answers the request fixture "
          "and encodes each back to its settings; the settings dump has the shape the game reads and is the committed one"
          % (", ".join(sorted(presets)), pin["release"], len(DUNGEONS_HARD)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
