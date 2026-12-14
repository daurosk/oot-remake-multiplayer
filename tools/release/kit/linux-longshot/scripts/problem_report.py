#!/usr/bin/env python3
"""Problem reports for the Linux kit (docs/problem-reports.md): the twin of the Windows kit's problem-report.ps1 and
problem-send.ps1, in one file. Standard library only.

The co-op module's problems from the finished game sessions (its warnings and errors, lines saying something failed,
was refused, gave up, timed out or was lost, faults the guard caught, crashes), masked as collect-logs masks its zip
(addresses, MAC addresses, the user and PC names, invite codes, passwords) and players' names, each problem in one
report only. With sending on (asked at the first start, Yes by default), the report of a game that had a problem or a crash
(and Longshot's new crash records, masked the same way) goes to the Squadala! report bot after the game closes, never
to Longshot. A quiet session sends nothing.

  problem_report.py at-start      start.sh: asks once (Yes in 20 s), then the local report or the queue (sent in the
                                  background)
  problem_report.py after-game-bg start.sh, once the game closed (a crash too): after-game in the background
  problem_report.py after-game    the report of those sessions, queued and sent
  problem_report.py send-pending  send what is queued
  problem_report.py now           a report at once, whatever the answer
  problem_report.py on|off|send|nosend   the answers (start-squadala.sh --problem-reports ...): off turns sending off too
  problem_report.py note-on|note-off     the "What happened?" box after a sent crash report (on unless turned off)

Files (data/logs): problem-reports.json (local reports' answer, sessions read, problems reported), problem-send.json
(sending's answer, a random install id, crash records sent, the note box's answer), coop-report-<date>.zip (the newest 10), problem-send/
(the queue; sent/ and held/ keep copies; result.txt the last result).
"""

import calendar
import threading
import collections
import hashlib
import io
import ipaddress
import json
import os
import re
import secrets
import select
import ssl
import subprocess
import sys
import shutil
import tempfile
import textwrap
import time
import unicodedata
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

try:
    import fcntl
except ImportError:  # (not Linux: the unit tests on Windows; nothing runs at the same time there)
    fcntl = None

# The module's problems, as problem-report.ps1's (case-sensitive; the (?i:...) parts are not)
PROBLEM_LINE = re.compile(
    r"(?i:warning|error): coop|coop: .*\b(?:fail\w*|could not|couldn't|refus\w*|not taken|gave up|"
    r"giving up|stuck|lost|timed out|not written|not sent|damaged|mismatch\w*|wrong)\b|coop: guard: a fault|\brow 502 guard\b|"
    r"\brow 1149 guard\b|\bnvn: (?:BeginRecording while recording|command buffer 0x[0-9a-f]+ names slot \d+|pool class \d+ link \S+ is not a block)|"
    r"\bCRASH\b|\bcrash record\b|\b(?i:fatal error|unhandled exception)\b"
    r"|\bboss end: .*: missing |\bboss watch: .* end .*: drifts (?!anim=0 verb=0 life=0 parts=0)")
PROBLEM_ROUTINE = re.compile(
    r"coop: enemy form: form gauge: the containers are stuck \([^)]*\): the game's refresh asked|"
    r"coop: host: boss fight: .* owner changes \d+ \(|coop: pose: |coop: actors: in \d+ s|invite code is made|camera lost, markers off|"
    r"coop: flags: (by the game's events|native)|so far; |coop: objects: list head|/s.*/s|"
    r"local co-op: launcher: \d+ started, \d+ ran already, [1-9]\d* did not start; [^:]*\blost \[\], [^:]*: Local co-op: \d+ games need about 4 GB of video memory each; this PC's .* has [\d.,]+ GB\. Play with fewer players on this PC, or online with a second PC\.\s*$|"
    r"coop: flags: traffic:|coop: host: (stopping; relayed|flags relayed)|coop: event run: .*non-member pauses? refused|the first non-member pause refused|coop: bosses: (boss )?shots?:|coop: objects: copies: \d+ own plays refused|coop: pvp native: (?!the client refused)|coop: pvp stun: (?:ended|our Link plays )|coop: drops: .*unloaded here, not taken|server refused: server full|server the host ended the session|coop: actors: '.*' not made: a copy enemy's own shot|coop: save: our game's gate took the autosave ask( \(an earlier ask was still marked\))? after \d+ refusals|coop: ocarina heard: .*: a replay \(its cell is in a puppet block\): not sent|coop: world: .*: the mover put it down whole: ours not sent|coop: pvp: our Link's life -?\d+ -> -?\d+ \(the game's hit was not taken\)|coop: stuck load: it ended after all|coop: title: a load never ended last time|coop: puppet: P\d+ real Player's poses, last \d+ frames: .*\b0 refused\b|coop: host: refused a connection, reason 11\b|coop: host: refused a connection, reason \d+: the host left before answering|a load window open for \d+ s(?=.*title menu up: (?!no))|CRASH:\s+(?:x\d+\b|\[x\d+)|coop: host: UPnP: could not remove the forward of UDP port \d+: the router drops it by itself|local co-op: launcher: \d+ started, \d+ ran already, 0 did not start; [^:]*\blost \[\], [^:]*$|coop: lift: P\d+'s copy is left to our Link's lift \(.*\), not asked: asked already in this lift|coop: drops: .* lost, actor deleted|coop: puppet: P\d+: create refused \d+ times; trying again every 5 s|coop: hearts: save check: .*-> refused: a (?:randomizer seed|mod's saved values list) is served|coop: multiplayer tab: host: a pasted answer code was not taken: (?!.*could not be used)|coop: puppet: P\d+ lift: our Link's lift would take it, but its game is known to refuse \(.*\): not left to the game, placed again|coop: puppet: P\d+.s real Player is taken out from under our thrown Link|coop: drops: .*, actor kept|coop: puppet: P\d+: Ocarina module 0x|worn again \(gear-refused-0130\)|coop: world: .*sign word .* not written: holds .*\(a pointer or two floats\)|coop: frame: \d+ of \d+ calls of our frame work took over| frame: [\d.]+ ms ours=[\d.]+ ms top=|coop: world: .*: the mover's break came: ours not sent|coop: teleport: .* asked to come here: refused(?: \(off\)|, reason [123]\b)|coop: host: UPnP: the router refused to forward UDP port \d+|coop: flags: count 0x[0-9a-f]+ \+\d+ here was a pickup another player had taken|coop: scrubs: .* hit by another game's hit given here: not sent back|coop: boss: Dm_\w+_BossOut: our game asked it again, not taken .*\(one per game\)|coop: boss: our boss left its pre-battle phase or lost life here|coop: native player: P\d+'s copy's own PreAbyss .*its player's game judges its fall|coop: host: player \d+: \d+ flag change\(s\) refused just after the host's save load|coop: seed gate: the host's game refused this one for the randomizer seed|coop: flags: reward .* got here while another player's copy of the same reward had come: put back, not sent|coop: drops: .* listed again but taken or lost meanwhile: deleted|coop: save: player \d+ asked for our save again within 10 s: ignored|coop: lift probe: the manager refused our Link's request|coop: bosses: .*: copy key .* \(0x[0-9a-f]+\): \d+ put back, 0 refused|coop: world: .*: another game's life 0 not written: our Link moves it|coop: save: our game's gate refused the autosave ask \((?:step 3, )?its cooldown after a save, \+0x15c = [\d.]+\): asked again every|server refused: the host restarted its server \(it has a new join password now\)|coop: server refused: the host took you out of the game|coop: save: the host's save not written: this game uses its own saves \(|coop: refused\s*$|coop: cutscene: our game started the story cutscene .*: not sent|coop: save: resync from host: refused \(not a guest in a session|coop: host: refused a connection, reason 4\s*$|coop: hearts: save check: MaxLife (?P<ml>\d+) expected (?P=ml)\b.*refused: no one-time list|coop: sound count |the owner's move was not taken by the game \(3: its slot had taken a request this frame\)|Multiplayer page says: Turned away: wrong protocol version|the join was turned away \(wrong protocol version\)|server refused: wrong protocol version|(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()the host plays another randomizer seed than this game|"
    r"coop: host: messages the server could not send: reliable 0, unreliable \d+(?: \([^)]*\))?; players dropped to rejoin 0\s*$", re.I)
# CONTEXT lines (filter-13): a notice the player already reads in the game. Never a report by itself and not counted, but
# kept in the text of a report sent for other lines (it explains stale-pack lines). PAIR lines: a problem only when the
# same report also has PAIR_NEEDS (the create's abandon line); alone they are routine.
PROBLEM_CONTEXT = re.compile(
    r"warning: coop: the game was not started with Start Squadala|warning: coop: memory: low: |warning: coop: this game's network thread ran \d+ ms late|"
    r"warning: coop: no packets from the server for \d+ ms|warning: coop: connection lost; reconnecting|coop: host: player \d+ left: .*\(timed out|"
    r"(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()(?:wrong join password|this host asks for its join password on its own network too)|"
    r"coop: host: refused a connection, reason 6\b|too many wrong join passwords from one address: it is turned away for \d+ s\s*$|"
    r"coop: host: refused a connection, reason 9: .*'s knock was replaced by a new one from the same address\s*$|"
    r"coop: host: UPnP: could not remove the forward of UDP port \d+: remove it in the router's page|"
    r"coop: host: UPnP: could not forward UDP port \d+: the router already forwards it to another device|"
    r"coop: host: UPnP: could not renew the forward; trying again in 60 seconds|"
    r"coop: pause world: the map change event \S+ is refused while the world runs under a menu|"
    r"coop: scene flow: the map change event \S+ is refused: the way back to the title has pressed Title Screen|"
    r"coop: cutscene: our game started \S+: not sent \((?:a part of a gift scene|the game has no event setting of that name|it changes the player's own things|it turns a room of each game's own)|"
    r"coop: host: relay: a guest asked for the direct way: not taken, they come through the relay\s*$")
PROBLEM_PAIR = re.compile(r"coop: puppet: P\d+: request 0x\w+ in handle slot 0x\w+ timed out before it gave an actor")
PROBLEM_PAIR_NEEDS = "its create timed out"
# CENSUS lines (flag census, design-flag-census-0142): the flags the game wrote that no list of ours has. Never a problem
# and not counted; in a report sent for other lines they are its last section, "Flags no list has", uncut to 1000.
PROBLEM_CENSUS = "coop: flags: census: "
PROBLEM_CENSUS_CUT = 1000
# A start merge that failed or timed out: the report keeps the last PROBLEM_MERGE_KEPT lines of the tool's own output
# before it (context: in the text, not counted).
PROBLEM_MERGE_END = re.compile(r"coop: merge: (?:ended with \d+ after|did not end in \d+ ms|could not be started)")
PROBLEM_MERGE_FAILED = re.compile(r"coop: merge: (?:ended with [1-9]\d* after|did not end in \d+ ms \(timed out\))")
PROBLEM_MERGE_KEPT = 5
# The multiplayer tab's lock line: not a line of its own, one line with the largest N from 500 ms
# The module's own start line ("coop: build v0.14.1, protocol 25"): which module made a session (player text: untrusted).
PROBLEM_MODULE = re.compile(r"coop: build ([A-Za-z0-9._+-]{1,40}), protocol (\d{1,4})\b")
SESSIONS_LISTED = 20
# (crash-context: a run that ended in a CRASH record brings its last coop: lines before the CRASH line, not counted: the
# newest CRASH_TAIL_RUNS crashed runs of one report)
CRASH_TAIL_LINES = 30
CRASH_TAIL_RUNS = 3
CRASH_TAIL_HEADING = f"Before the crash (the last {CRASH_TAIL_LINES} coop: lines of each crashed run, not counted):"
PROBLEM_LOCK = re.compile(r"multiplayer tab: the menu's lock (?:held|waited) (\d+) ms")
PROBLEM_LOCK_MIN = 500
NAME_AT = re.compile(r"player \d+ (?:joined|left): (?P<a>[^(]+?)(?= \(|$)|player \d+ '(?P<b>[^']+)'|"
                     r"Mods: player \d+ \((?P<c>[^)]+)\)|name '(?P<d>[^']+)'|"
                     r"join_lan: joining (?P<e>.+?)'s game on this network")
FILE_EXT = re.compile(r"^(?i:exe|dll|txt|log|ini|json|zip|cpp|hpp|h|ps1|cmd|bat|pak|sav|bin|png|dds|cfg|toml|md|nup|pdb|so|sh|py|buil|bfres|bflyt|blarc|bfarc|bfsha|bntx|bflim|bars|ainb|asb|pack|sarc|byml|bgyml|zs)$")
ZIPS_KEPT = 10
SEND_ASK_SECONDS = 20
# The question's version kept with the answer ("ask" in problem-send.json): 2 = the default-yes question (owner
# 2026-12-08). A kit whose answer is older (none, or the default-no question's) is asked once again.
SEND_ASK_VERSION = 2
RELEASE_TAG = re.compile(r"(?<![\w.])v\d+\.\d+\.\d+(?!\.\d)")


def is_release_version(version):
    """A kit sends by itself only when its VERSION.txt line holds a release tag (v0.14.1, v0.14.1-rc2); a dev/test
    build ('lane-0141', none) writes its local report and sends nothing (the 'now' command by hand still can)."""
    return bool(RELEASE_TAG.search(version or ""))
SEND_TIMEOUT = 15
# The address can change without a release: docs/problem-send-address.txt on main (first line not a # comment).
ADDRESS_LOOKUP = "https://raw.githubusercontent.com/daurosk/oot-remake-multiplayer/main/docs/problem-send-address.txt"
ADDRESS_LOOKUP_TIMEOUT = 4


def address_from_text(text):
    """The first line that is not a # comment, when it is an allowed https address ('' otherwise)."""
    lines = (text or "").splitlines()[:20]
    u = next((l.strip() for l in lines if l.strip() and not l.strip().startswith("#")), "")
    return u if re.fullmatch(r"https://[A-Za-z0-9.-]+(:\d+)?/[\w./-]*", u) else ""
SEND_MAX_TRIES = 30
SEND_MAX_DAYS = 30
SEND_KEPT = 10
SEND_NAMES = re.compile(r"^(?:problem-report\.txt|crash-record-[1-3]\.txt)$")
MAX_CRASH_BYTES = 64 * 1024
COMMON_USERS = {"admin", "administrator", "user", "users", "owner", "player", "guest", "link", "zelda", "navi",
                "default", "public", "deck"}


# --- masking (log-mask.ps1's Protect-LogText) ------------------------------------------------------------------------

def mask_kind4(address):
    m = re.fullmatch(r"(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})", address)
    if not m:
        return ""
    o = [int(x) for x in m.groups()]
    if any(x > 255 for x in o) or address in ("0.0.0.0", "255.255.255.255"):
        return ""
    if o[0] == 127:
        return "loopback"
    if o[0] == 10 or (o[0] == 172 and 16 <= o[1] <= 31) or (o[0] == 192 and o[1] == 168) or (o[0] == 169 and o[1] == 254):
        return "lan"
    if o[0] == 100 and 64 <= o[1] <= 127:
        return "tailscale"
    if o[0] == 25:
        return "hamachi"
    if o[0] == 26:
        return "radmin"
    return "public"


def _ip6(address):
    a = re.sub(r"%.*$", "", address)
    if ":" not in a:
        return None
    try:
        ip = ipaddress.IPv6Address(a)
    except ValueError:
        return None
    return ip


def mask_kind6(address):
    ip = _ip6(address)
    if ip is None or int(ip) == 0:
        return ""
    b = ip.packed
    if ip.is_loopback:
        return "loopback"
    if b[0] == 0xFE and (b[1] & 0xC0) == 0x80:
        return "lan"
    if b[:6] == bytes([0xFD, 0x7A, 0x11, 0x5C, 0xA1, 0xE0]):
        return "tailscale"
    if (b[0] & 0xFE) == 0xFC:
        return "lan"
    if b[:4] == bytes([0x26, 0x20, 0x00, 0x9B]) and not any(b[4:12]):
        return "hamachi"
    return "public"


class Mask:
    """One per zip: the same address gets the same tag in every file."""

    def __init__(self):
        self.tags = {}
        self.counts = {}

    def tag(self, kind, key):
        key = key.lower()
        if key not in self.tags:
            self.counts[kind] = self.counts.get(kind, 0) + 1
            self.tags[key] = f"<{kind}-{self.counts[kind]}>"
        return self.tags[key]


RX_V6 = re.compile(r"(?<![\w:.])(?:[0-9A-Fa-f]{0,4}:){2,7}(?:\d{1,3}(?:\.\d{1,3}){3}|[0-9A-Fa-f]{0,4})(?:%[\w.-]+)?(?![\w:]|\.\d)")
RX_V4 = re.compile(r"(?<![\d.vV])\d{1,3}(?:\.\d{1,3}){3}(?![\d]|\.\d)")


def protect(text, mask, user, pc):
    if not text:
        return text
    t = re.sub(r"(?im)^([ \t]*[\w.]*(?:password|secret|token)\w*[ \t]*[=:])[ \t]*[^\s][^\r\n]*", r"\1 (removed)", text)
    t = re.sub(r"(?i)(?<![\w-])(--?[\w-]*(?:password|secret|token)[\w-]*)(?:[ \t]+|=)(?!-)\S+", r"\1 (removed)", t)
    t = re.sub(r"(?i)(invite code:?)[ \t]*[A-Z2-9][A-Z2-9-]{9,}", r"\1 (removed)", t)
    t = re.sub(r"(?<![0-9A-Fa-f:-])(?:[0-9A-Fa-f]{2}([:-]))(?:[0-9A-Fa-f]{2}\1){4}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:-])", "<mac>", t)
    t = re.sub(r"(?<![\w.])[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}(?![\w.])", "<mac>", t)

    def v6(m):
        kind = mask_kind6(m.group(0))
        if not kind:
            return m.group(0)
        ip = _ip6(m.group(0))
        if ip.ipv4_mapped is not None:
            k4 = mask_kind4(str(ip.ipv4_mapped))
            if k4:
                return mask.tag(k4, str(ip.ipv4_mapped))
        return mask.tag(kind, ip.compressed)

    t = RX_V6.sub(v6, t)
    t = RX_V4.sub(lambda m: mask.tag(mask_kind4(m.group(0)), m.group(0)) if mask_kind4(m.group(0)) else m.group(0), t)
    t = re.sub(r"(?im)^([ \t]*server[ \t]*=[ \t]*)(?!localhost\b)([A-Za-z][\w.-]*)", r"\1<host>", t)
    t = re.sub(r"(?i)([A-Z]:[\\/]+Users[\\/]+)[^\\/\r\n\"'<>|:*?]+", r"\1<user>", t)
    if user:
        t = re.sub(r"(/home/)" + re.escape(user) + r"(?=/|$|[^\w])", r"\1<user>", t)
    for name, rep, least in ((user, "<user>", 5), (pc, "<pc>", 3)):
        if name and len(name) >= least and name.lower() not in COMMON_USERS:
            t = re.sub(r"(?i)(?<![\w])" + re.escape(name) + r"(?![\w])", rep, t)
    return t


def line_cut(line):
    """How much of a line a report keeps: the merge's and the look's lines end in a file's path (row 1098 lost it at 300);
    the randomizer's, the heart check's and the 'has no Liftable' lines end in their why (rows 1224, 1229)."""
    return 700 if re.search(r"coop: (merge|look|mods: randomizer|hearts: save check):|has no Liftable", line, re.I) else 300


def has_address(masked):
    """problem-report.ps1's last gate: anything still an address, a host name or a host with a port."""
    for m in re.finditer(r"(?<![\d.])\d{1,3}(?:\.\d{1,3}){3}(?![\d])", masked):
        if mask_kind4(m.group(0)):
            return True
    for m in re.finditer(r"(?<![\w:.])(?:[0-9A-Fa-f]{0,4}:){2,7}(?:\d{1,3}(?:\.\d{1,3}){3}|[0-9A-Fa-f]{0,4})(?:%[\w.-]+)?", masked):
        if mask_kind6(m.group(0)):
            return True
    # A PCI or USB vendor:device id (10de:25a2) reads like a host with a port. It passes only where a log writes it as
    # one: 'id vvvv:dddd' (the device lines; Mesa's software device has the vendor 10005), 'vk: policy: facts vvvv:dddd' before ' (arch' or ', driver id' (older
    # builds), 'vid:pid=vvvv:dddd' and '(vvvv:dddd) is the Steam Input pad' (controller lines). Anywhere else
    # 'abcd:2751' stays a host.
    ports = re.sub(r"(?i)(\bid |\bvid:pid=|\bvk: policy: facts (?=\S+ \(arch |\S+, driver id )|\((?=\S+\) is the Steam Input pad))(?:10005|[0-9a-f]{4}):[0-9a-f]{4}(?![\w:]|\.\w)", r"\1<pci>", masked)
    if re.search(r"(?<![\w.<>-])[A-Za-z0-9][\w-]*(?:\.[\w-]+)*:\d{2,5}(?!\d)", ports):
        return True
    for m in re.finditer(r"(?<![\w.\\/-])(?:[A-Za-z0-9-]+\.)+(?P<tld>[A-Za-z]{2,63})(?![\w-]|\.\w)", masked):
        if not FILE_EXT.match(m.group("tld")):
            return True
    return False


def protect_names(text, names):
    for m in NAME_AT.finditer(text):
        n = next(g for g in m.groups() if g is not None).strip()
        if len(n) >= 2 and not re.fullmatch(r"<[a-z]+(-\d+)?>", n):
            names.add(n)
    for n in sorted(names, key=len, reverse=True):
        text = re.sub(r"(?<!\w)" + re.escape(n) + r"(?!\w)", "<name>", text)
    return text


def fingerprint(masked, exact=False):
    # exact (a census line): its hashes and counts are its content, so only the prefix goes; masked as a problem's,
    # two census lines naming other flags would share one print and the report would keep only the first.
    s = re.sub(r"^\[[^\]]*\]\s*", "", masked)
    if not exact:
        s = re.sub(r"<([a-z]+)-\d+>", r"<\1>", s)
        s = re.sub(r"0x[0-9a-fA-F]+|\b[0-9a-f]{8,}\b", "#", s)
        s = re.sub(r"\d+(\.\d+)?", "#", s)
    return hashlib.sha1(s.encode("utf-8")).hexdigest()[:16]


def line_kind(line):
    """"" (not a problem), "problem", "context", "pair" (see PROBLEM_CONTEXT) or "census" (PROBLEM_CENSUS)."""
    if PROBLEM_CENSUS in line:
        return "census"
    if not PROBLEM_LINE.search(line) or PROBLEM_ROUTINE.search(line):
        return ""
    if PROBLEM_CONTEXT.search(line):
        return "context"
    if PROBLEM_PAIR.search(line):
        return "pair"
    return "problem"


def is_problem(line):
    return line_kind(line) == "problem"


# --- state ------------------------------------------------------------------------------------------------------------

def _read_json(path):
    try:
        j = json.loads(Path(path).read_text(encoding="utf-8-sig"))
        return j if isinstance(j, dict) else {}
    except (OSError, ValueError):
        return {}


def _write_json(path, obj):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".new")
    tmp.write_text(json.dumps(obj, indent=2), encoding="utf-8")
    os.replace(tmp, path)


def read_report_state(path):
    j = _read_json(path)
    sent = j.get("sent") if isinstance(j.get("sent"), dict) else {}
    return {"choice": j.get("choice") if j.get("choice") in ("on", "off") else "",
            "runs": [str(r) for r in j.get("runs") or []], "sent": {str(k): str(v) for k, v in sent.items()}}


def write_report_state(path, state):
    sent = dict(list(state["sent"].items())[-5000:])
    _write_json(path, {"choice": state["choice"], "runs": state["runs"][-200:], "sent": sent})


def read_send_state(path):
    j = _read_json(path)
    install = str(j.get("install") or "")
    return {"send": j.get("send") if j.get("send") in ("on", "off") else "",
            "install": install if re.fullmatch(r"[0-9a-f]{32}", install) else "",
            "asked": str(j.get("asked") or ""), "crashes": [str(c) for c in j.get("crashes") or []],
            "ask": j.get("ask") if isinstance(j.get("ask"), int) and not isinstance(j.get("ask"), bool) else 0,
            "note": "off" if j.get("note") == "off" else "on", "note_day": str(j.get("note_day") or "")}


def write_send_state(path, state):
    _write_json(path, {"send": state["send"], "install": state["install"], "asked": state["asked"],
                       "ask": int(state.get("ask") or 0), "crashes": state["crashes"][-200:],
                       "note": "off" if state.get("note") == "off" else "on", "note_day": str(state.get("note_day") or "")})


class Lock:
    """problem-send.ps1's two locks: 'reports' while a report is made, 'queue' while the queue is sent."""

    def __init__(self, logs, which, wait):
        self.path = Path(logs) / f".problem-{which}.lock"
        self.wait = wait
        self.f = None

    def __enter__(self):
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.f = open(self.path, "w")
        end = time.monotonic() + self.wait
        while True:
            try:
                if fcntl is not None:
                    fcntl.flock(self.f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                return self
            except OSError:
                if time.monotonic() >= end:
                    self.f.close()
                    self.f = None
                    return None
                time.sleep(0.2)

    def __exit__(self, *a):
        if self.f:
            self.f.close()


# --- reading sessions -------------------------------------------------------------------------------------------------

def run_key(path):
    with open(path, "rb") as f:
        head = f.read(65536)
        size = os.fstat(f.fileno()).st_size
    m = re.search(rb"run_id: ([0-9a-f]{16,})", head)
    if m:
        return m.group(1).decode()
    return f"file-{size}-{hashlib.sha1(head).hexdigest()[:20]}"


def add_names(line, names):
    """The players' names a line gives where the module writes a name, added to names."""
    if "player " in line or "name '" in line or "join_lan: joining " in line:
        protect_names(line, names)


def log_names(logs, names):
    """The players' names in whole logs (the name lines only): for a crash record after a session read before."""
    for log in logs:
        try:
            with open(log, encoding="utf-8", errors="replace") as f:
                for line in f:
                    add_names(line.rstrip("\r\n"), names)
        except OSError:
            pass


def read_run(path, mask, user, pc, known, names=None, crash_tail=None):
    """One session: (key, events, module), events None for a known session; module is 'v0.14.1 (protocol 25)' from the
    module's start line, '' when the log has none (an older module). Players' names are masked once the whole session
    is read, with every name it gave (a problem line before the player's join line too) and those already in names
    (other sessions read now); the session's names are added to names. crash_tail (a list) gets the masked coop: lines
    before the session's first CRASH line."""
    names = set() if names is None else names
    key = run_key(path)
    if key in known:
        return key, None, ""
    module = ""
    lines = {}
    kinds = {}   # line -> "context" / "pair" / "census" (a plain problem is not in it)
    seen_kinds = {}
    lock_max, lock_line = 0, ""
    merge_tail = []
    coop_tail = collections.deque(maxlen=CRASH_TAIL_LINES)
    before_crash = None   # set at the first CRASH line
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\r\n")
            add_names(line, names)
            if before_crash is None:
                if "CRASH:" in line:
                    before_crash = list(coop_tail)
                elif "coop:" in line:
                    coop_tail.append(line)
            if not module and "coop: build " in line:
                mm = PROBLEM_MODULE.search(line)
                if mm:
                    module = f"{mm.group(1)} (protocol {mm.group(2)})"
            lm = PROBLEM_LOCK.search(line) if "menu's lock" in line else None
            if lm:
                ms = int(lm.group(1))
                if ms >= PROBLEM_LOCK_MIN and ms > lock_max:
                    lock_max, lock_line = ms, line.strip()
                continue
            if "coop: seen: " in line:   # (report-seen-tally: the first line of each kind with its count, 40 kinds; context)
                t = line.strip()
                kind = re.sub(r"\d+(?:\.\d+)?", "#", t.split("coop: seen: ", 1)[1])
                if kind in seen_kinds:
                    lines[seen_kinds[kind]] += 1
                elif len(seen_kinds) < 40 and t not in lines:
                    seen_kinds[kind] = t
                    lines[t] = 1
                    kinds[t] = "context"
                continue
            if "coop: merge: " in line:
                if PROBLEM_MERGE_END.search(line):
                    if PROBLEM_MERGE_FAILED.search(line):
                        for m in merge_tail:
                            if m not in lines and len(lines) < 20000:
                                lines[m] = 1
                                kinds[m] = "context"
                    merge_tail = []
                else:
                    merge_tail = (merge_tail + [line.strip()])[-PROBLEM_MERGE_KEPT:]
            kind = line_kind(line)
            if not kind:
                continue
            t = line.strip()
            if kind != "problem":
                kinds[t] = kind
            if t in lines:
                lines[t] += 1
            elif len(lines) < 20000:
                lines[t] = 1
    if lock_line and lock_line not in lines:
        lines[lock_line] = 1
    events = {}
    for t, count in lines.items():
        masked = protect_names(protect(t, mask, user, pc), names)
        if has_address(masked):
            continue
        fp = fingerprint(masked, kinds.get(t) == "census")
        if fp in events:
            events[fp]["count"] += count
        else:
            cut = 2000 if "CRASH:" in masked else PROBLEM_CENSUS_CUT if kinds.get(t) == "census" else line_cut(masked)
            events[fp] = {"line": masked[:cut], "count": count, "kind": kinds.get(t, "problem")}
    if crash_tail is not None:
        for t in before_crash or []:
            masked = protect_names(protect(t.strip(), mask, user, pc), names)
            crash_tail.append("(a line with an address was left out)" if has_address(masked) else masked[:line_cut(masked)])
    return key, events, module


def write_zip(files, out):
    """files: {name: text}; a standard zip, '/' names, no folders. A half-written zip is removed."""
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_name(out.name + ".part")
    try:
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
            for name in sorted(files):
                z.writestr(name, files[name].encode("utf-8"))
        os.replace(tmp, out)
    finally:
        if tmp.exists():
            tmp.unlink()
    return out


def installed_time(kit_dir):
    """When the kit was installed (epoch seconds), or None when unknown: the later of VERSION.txt's mtime and the newest
    previous/<version>/ folder's. update.sh keeps the release's pack time on VERSION.txt (cp -p) and touches the kept
    old version's folder at the update."""
    try:
        at = (Path(kit_dir) / "VERSION.txt").stat().st_mtime
    except OSError:
        return None
    try:
        for d in (Path(kit_dir) / "previous").iterdir():
            if d.is_dir() and not d.name.endswith(".part"):
                at = max(at, d.stat().st_mtime)
    except OSError:
        pass
    return at


def new_report(logs, state, out_dir, version="", user="", pc="", names=None, installed=None, crash_tails=None, has_crash=False):
    """The new problems of the logs not read before: (zip path, count, text) or None. state is brought up to date;
    names gets the players' names met (the crash records are masked with them). crash_tails (a list) gets the crashed
    runs' lines under their heading, also when no report is made (they are then sent with the record)."""
    names = set() if names is None else names
    mask = Mask()
    new = {}
    read = []
    mods = []   # the module of each session read, in step with read
    crashed = []   # (session number, lines) of the crashed runs, oldest first
    older = []   # filter-10: sessions last written before the kit was installed: an earlier kit's games, not read
    for log in logs:
        if not os.path.isfile(log):
            continue
        if installed is not None:
            try:
                if os.path.getmtime(log) < installed:
                    okey = run_key(log)
                    if okey not in state["runs"] and okey not in read and okey not in older:
                        older.append(okey)
                    continue
            except OSError:
                pass
        tail = []
        try:
            key, events, module = read_run(log, mask, user, pc, set(state["runs"]) | set(read), names, tail)
        except OSError:
            continue
        if events is None:
            continue
        read.append(key)
        mods.append(module)
        if tail:
            crashed.append((len(read), tail))
        for fp, e in events.items():
            # (filter-21: context is never marked sent, so a print left in sent from when its line was a problem does not
            # hide it)
            if fp in state["sent"] and e.get("kind") != "context":
                continue
            if fp in new:
                new[fp]["count"] += e["count"]
            else:
                new[fp] = e
    state["runs"] = state["runs"] + older + read
    tails = [CRASH_TAIL_HEADING] if crashed else []
    for session, tail in crashed[-CRASH_TAIL_RUNS:]:
        tails += [f"Session {session}:"] + ["  " + t for t in tail]
    if crash_tails is not None:
        crash_tails += tails
    # (filter-13: a pair line counts only beside its abandon line; context never counts and is never marked sent)
    pairs_ok = any(PROBLEM_PAIR_NEEDS in e["line"] for e in new.values() if e.get("kind", "problem") == "problem")
    shown = {fp: e for fp, e in new.items() if e.get("kind", "problem") != "pair" or pairs_ok}
    counted = [fp for fp, e in shown.items() if e.get("kind", "problem") not in ("context", "census")]
    # (filter-21: a new crash record is a real problem too, so the context lines go with it)
    if not counted and not (has_crash and shown):
        return None
    new = shown
    seen = sum(1 for e in new.values() if "coop: seen: " in e["line"])
    lines = [f"Squadala! problem report: {len(counted)} new problem(s) from {len(read)} session(s)" + (f", {seen} seen kind(s)" if seen else ""),
             f"Kit at send: {protect(version, mask, user, pc)}",
             "Addresses, names, codes and passwords are masked (as collect-logs masks them). Send with /bugreport.", ""]
    if older:
        lines += [f"{len(older)} older session(s) of an earlier kit not sent.", ""]
    # (the module that made each session: the kit's own version above is only the one at send time)
    for i, m in enumerate(mods[:SESSIONS_LISTED]):
        lines.append(f"Session {i + 1}: module {m}" if m else f"Session {i + 1}: module version not in the log")
    if len(mods) > SESSIONS_LISTED:
        lines.append(f"... and {len(mods) - SESSIONS_LISTED} more session(s)")
    if mods:
        lines.append("")
    # (filter-21: the seen tally after the problems and not as 'Nx' lines, which the bot counts as problem lines)
    rows = sorted((e for e in new.values() if e.get("kind") != "census"), key=lambda e: -e["count"])
    lines += [f"{e['count']}x {e['line']}" for e in rows if "coop: seen: " not in e["line"]]
    lines += [f"seen {e['count']}x {e['line']}" for e in rows if "coop: seen: " in e["line"]]
    census = [e["line"] for e in new.values() if e.get("kind") == "census"]
    if census:
        lines += ["", "Flags no list has (the flag census; not problems):"] + census
    if tails:
        lines += [""] + tails
    text = "\r\n".join(lines) + "\r\n"
    zip_path = Path(out_dir) / f"coop-report-{time.strftime('%Y%m%d-%H%M%S')}.zip"
    write_zip({"problem-report.txt": text}, zip_path)
    for old in sorted(Path(out_dir).glob("coop-report-*.zip"), reverse=True)[ZIPS_KEPT:]:
        try:
            old.unlink()
        except OSError:
            pass
    today = time.strftime("%Y-%m-%d")
    for fp in counted:
        state["sent"][fp] = today
    return zip_path, len(counted), text


# --- sending ----------------------------------------------------------------------------------------------------------

GAME_PROGRAMS = ("longshot", "longshot-game")  # (Longshot 4 runs the game as longshot-game)


class Kit:
    def __init__(self, kit):
        self.kit = Path(kit)
        self.data = self.kit / "data"
        self.logs = self.data / "logs"
        self.game = self.data / "game"
        self.send_dir = self.logs / "problem-send"
        self.report_state = self.logs / "problem-reports.json"
        self.send_state = self.logs / "problem-send.json"

    def version(self):
        try:
            return (self.kit / "VERSION.txt").read_text(encoding="utf-8").splitlines()[0]
        except (OSError, IndexError):
            return ""

    def address_file(self):
        return self.logs / "problem-send-address.txt"

    def update_address(self, fetch=None, send=""):
        """Looks the address up (only reads, sending still needs the player's yes) and caches a valid answer in
        logs/problem-send-address.txt. Any failure keeps what was cached. fetch (tests) returns the text. With send
        "off" nothing is requested. The whole lookup is bounded by wall time (urllib's timeout does not cover the
        DNS lookup): it runs in a daemon thread that is waited for ADDRESS_LOOKUP_TIMEOUT seconds."""
        if send == "off" or os.environ.get("OOT_COOP_PROBLEM_ADDRESS_LOOKUP", "").strip().lower() == "off":
            return ""   # (the env: tests whose kit must not see main's live address; problem-send.ps1 the same)
        box = {}

        def work():
            try:
                if fetch is None:
                    ctx = ssl.create_default_context()
                    ctx.minimum_version = ssl.TLSVersion.TLSv1_2

                    class NoRedirect(urllib.request.HTTPRedirectHandler):
                        def redirect_request(self, *a, **k):
                            return None

                    req = urllib.request.Request(ADDRESS_LOOKUP, headers={"User-Agent": "Squadala-kit"})
                    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ctx), NoRedirect)
                    with opener.open(req, timeout=ADDRESS_LOOKUP_TIMEOUT) as resp:
                        if resp.status != 200:
                            return
                        box["text"] = resp.read(4096).decode("utf-8", "replace")
                else:
                    box["text"] = fetch()
            except Exception:
                pass

        t = threading.Thread(target=work, daemon=True)
        t.start()
        t.join(ADDRESS_LOOKUP_TIMEOUT)
        if t.is_alive() or "text" not in box:
            return ""
        try:
            u = address_from_text(box["text"])
            if u:
                self.logs.mkdir(parents=True, exist_ok=True)
                self.address_file().write_text(u + "\n", encoding="utf-8")
            return u
        except Exception:
            return ""

    def url(self):
        u = os.environ.get("OOT_COOP_PROBLEM_SEND_URL", "").strip()
        if not u:
            try:
                u = address_from_text(self.address_file().read_text(encoding="utf-8"))
            except OSError:
                u = ""
        if not u:
            try:
                lines = (self.kit / "scripts" / "problem-send-url.txt").read_text(encoding="utf-8").splitlines()[:20]
                u = next((l.strip() for l in lines if l.strip() and not l.strip().startswith("#")), "")
            except OSError:
                u = ""
        if re.fullmatch(r"https://[A-Za-z0-9.-]+(:\d+)?/[\w./-]*", u):
            return u
        if re.fullmatch(r"http://(127\.0\.0\.1|localhost)(:\d+)?/[\w./-]*", u):
            return u
        return ""

    def squadala_game(self):
        """On Longshot 4 (the kit has squadala-builders.json) the game folder of Squadala's last good build, else None."""
        if not (self.kit / "scripts" / "squadala-builders.json").is_file():
            return None
        try:
            # (the one rule for the place is lib.sh's squadala_home)
            home = subprocess.run(["bash", "-c", '. "$1/lib.sh" && squadala_home', "_", str(self.kit / "scripts")],
                                  capture_output=True, text=True, timeout=10, check=True).stdout.rstrip("\n")
        except (OSError, subprocess.SubprocessError):
            return None
        try:
            d = json.loads((Path(home) / "install.json").read_text(encoding="utf-8")).get("game_dir", "")
        except (OSError, ValueError, AttributeError):
            return None
        return Path(d) if d and os.path.isdir(d) else None

    def game_dirs(self):
        sq = self.squadala_game()
        dirs = ([sq] if sq else []) + [self.game]
        for p in Path("/proc").glob("[0-9]*"):
            try:
                exe = os.readlink(p / "exe")
            except OSError:
                continue
            if os.path.basename(exe) in GAME_PROGRAMS:
                dirs.append(Path(exe).parent)
        out = []
        for d in dirs:
            if d not in out:
                out.append(d)
        return out

    def logs_to_read(self, running=None):
        """The finished sessions' logs (the running game's own longshot_log.txt is left for later), oldest first."""
        files = []
        for d in self.game_dirs():
            for sub in (d, d / "logs", d / "diagnostics" / "logs"):
                files += list(sub.glob("longshot_log*.txt"))
        files += list(self.logs.glob("longshot_log*.txt"))
        if running is None:
            running = game_running()
        files = [f for f in files if not (running and f.name == "longshot_log.txt")]
        seen = []
        for f in sorted(files, key=lambda f: f.stat().st_mtime):
            if str(f) not in seen:
                seen.append(str(f))
        return seen


def game_running():
    for p in Path("/proc").glob("[0-9]*"):
        try:
            if os.path.basename(os.readlink(p / "exe")) in GAME_PROGRAMS:
                return True
        except OSError:
            pass
    return False


def set_choice(kit, on):
    s = read_send_state(kit.send_state)
    s["send"] = "on" if on else "off"
    s["asked"] = time.strftime("%Y-%m-%d")
    s["ask"] = SEND_ASK_VERSION   # (an answer by hand, --problem-reports send/nosend/off, counts as one too)
    if on and not s["install"]:
        s["install"] = secrets.token_hex(16)
    write_send_state(kit.send_state, s)
    r = read_report_state(kit.report_state)
    choice = "on" if on else (r["choice"] or "off")
    if r["choice"] != choice:
        r["choice"] = choice
        write_report_state(kit.report_state, r)
    return s


def crash_current(path, version, installed):
    """Whether a crash record was made by this kit's game: its 'version:' line is in the kit's version, or it was made
    (its 'when:' line, else the UTC stamp in its name) at or after installed (the kit's install time, epoch seconds or
    None). A record that says nothing of either, in a kit with no known install time, is kept."""
    ver, when = "", None
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(60), f):
                m = re.match(r"\s*version:\s*(.+?)\s*$", line)
                if m and not ver:
                    ver = m.group(1)
                m = re.match(r"\s*when:\s*(.+?)\s*$", line)
                if m and when is None:
                    for fmt in ("%Y-%m-%dT%H:%M:%SZ", "%Y-%m-%d %H:%M:%S", "%Y%m%dT%H%M%SZ"):
                        try:
                            when = calendar.timegm(time.strptime(m.group(1).strip(), fmt))
                            break
                        except ValueError:
                            pass
    except OSError:
        pass
    if ver and version and ver.lower() in version.lower():
        return True
    if when is None:
        m = re.match(r"^(?:crash|stuck|unclean)-(\d{8}T\d{6}Z)", Path(path).name)
        if m:
            when = calendar.timegm(time.strptime(m.group(1), "%Y%m%dT%H%M%SZ"))
    if installed is not None and when is not None:
        return when >= installed
    return not (ver and version)


def unclean_devlost(path):
    """True for an unclean-<UTC>.txt record whose 'log_tail_device_lost:' line says yes (the log ended in a lost GPU device:
    a crash in all but name); any other unclean record (a closed window, a power cut) is no problem and is not sent."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(200), f):
                m = re.match(r"\s*log_tail_device_lost:\s*(\S+)", line, re.I)
                if m:
                    return m.group(1).lower() == "yes"
    except OSError:
        pass
    return False


def crash_records(game_dirs, known, version="", installed=None, old=None):
    """Longshot's crash records (crash-<UTC>.txt in pending; an unclean-<UTC>.txt only with 'log_tail_device_lost: yes',
    tooling-devlost-send-0141) and the module's stuck-load records (stuck-<UTC>.txt in
    coop-stuck beside pending: a load that never ended, fix-stuck-load-0141) no report had yet, oldest first, at most 3."""
    found = []
    for d in game_dirs:
        for p in (Path(d) / "bug-reports" / "pending", Path(d) / "diagnostics" / "bug-reports" / "pending"):
            found += [f for f in p.glob("crash-*.txt") if re.match(r"^crash-\d{8}T\d{6}Z", f.name) and f.name not in known]
            found += [f for f in (p.parent / "coop-stuck").glob("stuck-*.txt")
                      if re.match(r"^stuck-\d{8}T\d{6}Z", f.name) and f.name not in known]
            found += [f for f in p.glob("unclean-*.txt") if re.match(r"^unclean-\d{8}T\d{6}Z", f.name) and f.name not in known
                      and unclean_devlost(f)]
    cur = []
    for f in found:   # (an older record, of an earlier game version, is counted in old and not sent)
        if crash_current(f, version, installed):
            cur.append(f)
        elif old is not None:
            old.append(f)
    return sorted(cur, key=lambda f: re.sub(r"^(crash|stuck|unclean)-", "", f.name))[-3:]


STUCK_FS_MAX = 40
STUCK_COOP_MAX = 30


def stuck_lines(logs):
    """A stuck load's missing files (fix-stuck-load-0141): Longshot's 'fs: OpenFile(...): not found' lines of that load,
    up to the module's 'coop: stuck load: a scene load' line, in the newest log that has one. Raw (the caller masks
    them); at most STUCK_FS_MAX. tooling-stuck-load-record-0143 (row 952): the load starts at the LATER of the last
    'scene load began' and the last "title's menu is gone" before the stuck line (the boot's load runs on through the
    boot title into the first save load with no new 'began' line, so 'began' alone took the boot's own probes). No
    "menu is gone" before it: no load start after the title is known, and note says so (no boot lines).
    Returns (fs lines, the last STUCK_COOP_MAX 'coop:' lines before the stuck line, note)."""
    def mtime(p):
        try:
            return Path(p).stat().st_mtime
        except OSError:
            return 0
    for log in sorted(logs, key=mtime, reverse=True):
        try:
            with open(log, encoding="utf-8", errors="replace") as f:
                lines = [l.rstrip("\r\n") for l in f]
        except OSError:
            continue
        stuck = next((i for i in range(len(lines) - 1, -1, -1) if "coop: stuck load: a scene load" in lines[i]), -1)
        if stuck < 0:
            continue
        began = next((i for i in range(stuck, -1, -1) if "scene load began" in lines[i]), -1)
        gone = next((i for i in range(stuck, -1, -1) if "title's menu is gone" in lines[i]), -1)
        coop = [l for l in lines[:stuck] if "coop:" in l][-STUCK_COOP_MAX:]
        if gone < 0:
            return [], coop, "no load start found after the title"
        start = max(began, gone)
        fs = [l for l in lines[start:stuck + 1] if re.search(r"fs: OpenFile\(.*\): not found", l)][:STUCK_FS_MAX]
        return fs, coop, ""
    return [], [], ""


DEVLOST_TAIL = 60
DEVLOST_GPU_MAX = 16
# (as problem-send.ps1's DevLostGpuFirst / DevLostGpuLast: the first line of each start line that names the GPU's path, and
# the run's last line of each memory kind before the loss; fix-devlost-writeback-gap-0144, rows 957 and 1152, added the
# sparse mirrors', imports', write-backs left out and drawn parts lines and the device-lost report's memory line)
DEVLOST_GPU_FIRST = ("vk: native matrix multiplies", "vk: GPU hang watch", "vk: RX_VK_CHECKPOINTS", "vk: integrated GPU or AMD RDNA 3:")
DEVLOST_GPU_LAST = ("vk: over the driver's video-memory allowance", "mem: commit_free=", "vk: sparse mirrors:", "vk: imports:",
                    "vk: write-backs left out", "vk: drawn parts", "vk: device lost: memory:")
_DEVLOST_RE = re.compile(r"device[ _]lost|vulkan fatal", re.I)


def devlost_record(path):
    """(run_id, log file name) of a crash record whose reason is 'device lost' or 'Vulkan fatal' (tooling-devlost-context-0141),
    else None. The record is data: only its 'reason:', 'run_id:' and 'log:' lines are looked at."""
    reason, run_id, logname = "", "", ""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(200), f):
                m = re.match(r"\s*reason:\s*(.*?)\s*$", line, re.I)
                if m and not reason:
                    reason = m.group(1)
                m = re.search(r"run_id:\s*([0-9a-f]{16,})", line)
                if m and not run_id:
                    run_id = m.group(1)
                m = re.match(r"\s*log:\s*(.+?)\s*$", line, re.I)
                if m and not logname:
                    logname = re.split(r"[\\/]", m.group(1))[-1]
    except OSError:
        return None
    if _DEVLOST_RE.search(reason) or (Path(path).name.startswith("unclean-") and unclean_devlost(path)):
        return (run_id, logname)
    return None


def devlost_lines(path, logs):
    """For a 'device lost' crash record: (the 60 lines of that run's log before its last 'device lost' line, that line
    included; at most 16 GPU lines: the first of each DEVLOST_GPU_FIRST line and the last before the loss of each
    DEVLOST_GPU_LAST line, then the log's other GPU / driver / VRAM lines, in the log's order), raw (the caller masks
    them). The run is the one with the record's run_id, else the log the record names. ([], []) for another reason or no
    such log."""
    rec = devlost_record(path)
    if rec is None:
        return [], []
    run_id, logname = rec
    pick = None
    for log in logs:
        try:
            if run_id and run_key(log) == run_id:
                pick = log
                break
        except OSError:
            continue
        if logname and Path(log).name == logname and pick is None:
            pick = log
    if pick is None:
        return [], []
    try:
        with open(pick, encoding="utf-8", errors="replace") as f:
            lines = [l.rstrip("\r\n") for l in f]
            lines = [l for l in lines if l.strip()]
    except OSError:
        return [], []
    end = next((i for i in range(len(lines) - 1, -1, -1) if _DEVLOST_RE.search(lines[i])), len(lines) - 1)
    at = []
    for p in DEVLOST_GPU_FIRST:
        i = next((i for i in range(end + 1) if p in lines[i]), None)
        if i is not None and i not in at:
            at.append(i)
    for p in DEVLOST_GPU_LAST:
        i = next((i for i in range(end, -1, -1) if p in lines[i]), None)
        if i is not None and i not in at:
            at.append(i)
    for i, l in enumerate(lines):
        if len(at) >= DEVLOST_GPU_MAX:
            break
        if (re.search(r"\bGPU\b|\bVRAM\b|\bdriver\b", l, re.I) and i not in at
                and not any(p in l for p in DEVLOST_GPU_LAST)):   # (only the last of those)
            at.append(i)
    gpu = [lines[i] for i in sorted(at)[:DEVLOST_GPU_MAX]]
    return lines[max(0, end - DEVLOST_TAIL):end + 1], gpu


# The next start's word on the last crash (kit-crash-next-start-hint-0143), as problem-send.ps1 Show-ProblemCrashHint:
# the newest crash record of this kit's game (crash_records; a stuck load is no crash) gets one line, once per record
# (its name kept in logs/crash-hint.txt), whatever the sending choice. The id comes only from text in the record:
# "overlay" when a line names one of the DLLs of docs/known-issues.md, "device-lost" by devlost_record's test, else
# "other". tools/release/tests/fixtures/crash-hints.txt holds the wording for both kits' tests.
CRASH_HINTS = {
    "overlay": "Last time the game closed by itself in the graphics driver or an overlay (OBS game capture, Overwolf); not caused by co-op. Close OBS game capture (use Window or Display capture instead) and other overlays, update the GPU driver, then play.",
    "device-lost": "Last time the game closed by itself: the graphics driver reset (\"device lost\"); not caused by co-op. Update the GPU driver and close overlays such as OBS game capture or Overwolf; on a small graphics card do not run two games at once.",
    "other": "The game closed by itself last time; a report was made.",
}
_OVERLAY_DLL_RE = re.compile(r"(?<![\w.-])(?:nvoglv64|(?:ow-)?graphics-hook64)\.dll\b", re.I)


def crash_hint_id(path):
    """The hint id of one crash record: "overlay", "device-lost" or "other" (the record is data: only matched)."""
    overlay = False
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(400), f):
                if _OVERLAY_DLL_RE.search(line):
                    overlay = True
                    break
    except OSError:
        return "other"
    if overlay:
        return "overlay"
    return "device-lost" if devlost_record(path) is not None else "other"


def crash_hint(game_dirs, version, installed, state_file):
    """(id, record name, text) for the newest crash record not said yet, else None."""
    recs = [f for f in crash_records(game_dirs, [], version, installed) if not f.name.startswith("stuck-")]
    if not recs:
        return None
    rec = recs[-1]
    try:
        said = Path(state_file).read_text(encoding="utf-8").strip()
    except OSError:
        said = ""
    if said == rec.name:
        return None
    hid = crash_hint_id(rec)
    return hid, rec.name, CRASH_HINTS[hid]


def show_crash_hint(kit, version, game_dirs=None):
    """Says the last crash (at-start, before the question: never waits, never asks) and remembers the record."""
    state = kit.logs / "crash-hint.txt"
    h = crash_hint(kit.game_dirs() if game_dirs is None else game_dirs, version, installed_time(kit.kit), state)
    if h is None:
        return
    print(h[2])
    try:
        state.write_text(h[1] + "\n", encoding="utf-8")
    except OSError:
        pass


def crash_text(path, mask, user, pc, names=None):
    """A crash record masked as a problem line is: addresses and the rest, players' names (names, and any the record
    itself gives) as <name>, a line the address gate stops left out; 64 KB at most (the first 4000 lines)."""
    names = set() if names is None else names
    raw = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if len(raw) >= 4000:
                break
            raw.append(line.rstrip("\r\n"))
            add_names(raw[-1], names)
    out = []
    size = 0
    for line in raw:
        m = protect_names(protect(line, mask, user, pc), names)
        if has_address(m):
            m = "(a line with an address was left out)"
        if size + len(m) + 2 > MAX_CRASH_BYTES:
            out.append("(cut)")
            break
        out.append(m)
        size += len(m) + 2
    return "\r\n".join(out) + "\r\n"


def add_report(kit, version="", logs=None, game_dirs=None, user="", pc="", wait=60):
    """The report of the sessions since the last one (and the new crash records), queued as
    problem-send/<date>-<id>.zip; the local coop-report zip is written as before. The queued path or None."""
    with Lock(kit.logs, "reports", wait) as lock:
        if lock is None:
            return None
        logs = kit.logs_to_read() if logs is None else logs
        game_dirs = kit.game_dirs() if game_dirs is None else game_dirs
        rs = read_report_state(kit.report_state)
        ss = read_send_state(kit.send_state)
        names = set()
        installed = installed_time(kit.kit)
        tails = []
        old = []
        crashes = crash_records(game_dirs, ss["crashes"], version, installed, old)
        rep = new_report(logs, rs, kit.logs, version, user, pc, names, installed, tails, bool(crashes))
        if old:   # (known from now on: counted in one zip's header at most, never read again)
            ss["crashes"] = ss["crashes"] + [c.name for c in old]
            write_send_state(kit.send_state, ss)
        if crashes:   # (masked with every player's name in the logs, also those of sessions read before)
            log_names(logs, names)
        write_report_state(kit.report_state, rs)
        if rep is None and not crashes:
            return None
        mask = Mask()
        if rep:
            files = {"problem-report.txt": rep[2]}
        else:
            files = {"problem-report.txt": "\r\n".join([
                f"Squadala! problem report: 0 new problem(s) from 0 session(s), {len(crashes)} crash record(s)",
                f"Kit: {protect(version, mask, user, pc)}",
                "Addresses, names, codes and passwords are masked (as collect-logs masks them). Sent by the kit.", ""]
                + ([f"{len(old)} older crash record(s) of earlier game versions were not sent."] if old else [])
                # (a crash seen before makes no report: the run's lines still go with the record)
                + ([""] + tails if tails else [])) + "\r\n"}
        stuck_fs, stuck_coop, stuck_note = (stuck_lines(logs) if any(c.name.startswith("stuck-") for c in crashes)
                                            else ([], [], ""))
        for n, c in enumerate(crashes, 1):
            name = re.sub(r"-\d+-\d+(?=\.txt$)", "", c.name)
            text = name + "\r\n" + crash_text(c, mask, user, pc, names)
            if c.name.startswith("stuck-"):   # (fix-stuck-load-0141: which files that load waited for, masked as the rest)
                text += f"Longshot's 'fs: ... not found' lines of that load: {stuck_note or len(stuck_fs)}\r\n"
                for l in stuck_fs:
                    m = protect_names(protect(l, mask, user, pc), names)
                    text += ("(a line with an address was left out)" if has_address(m) else m) + "\r\n"
                # (tooling-stuck-load-record-0143: what the module did before it, as a crash's lines go)
                text += f"The log's last {len(stuck_coop)} 'coop:' line(s) before the stuck line:\r\n"
                for l in stuck_coop:
                    m = protect_names(protect(l, mask, user, pc), names)
                    text += ("(a line with an address was left out)" if has_address(m) else m[:line_cut(m)]) + "\r\n"
            tail, gpu = devlost_lines(c, logs)
            if tail:   # (tooling-devlost-context-0141: what the game was doing, and which GPU and driver)
                for title, group in ((f"The log's last {len(tail)} line(s) up to the 'device lost' line:", tail), (f"The log's GPU / driver lines: {len(gpu)}", gpu)):
                    text += title + "\r\n"
                    for l in group:
                        m = protect_names(protect(l, mask, user, pc), names)
                        text += ("(a line with an address was left out)" if has_address(m) else m) + "\r\n"
            files[f"crash-record-{n}.txt"] = text
        out = kit.send_dir / f"{time.strftime('%Y%m%d-%H%M%S')}-{secrets.token_hex(16)}.zip"
        write_zip(files, out)
        if crashes:
            ss["crashes"] = ss["crashes"] + [c.name for c in crashes]
            write_send_state(kit.send_state, ss)
            # (which crash records this zip holds: once the bot took it, sent_crashes tells the game)
            out.with_name(out.name + ".crashes").write_text("".join(f"{c}\n" for c in crashes), encoding="utf-8")
        return out


def sent_crashes(zip_path):
    """The crash records a sent zip held, added to their game's bug-reports/coop-sent.txt: the game's title then does
    not ask the player to send that crash with /bugreport (hookshot/src/coop_problem_ask.h: we have it already)."""
    try:
        paths = [Path(l) for l in Path(str(zip_path) + ".crashes").read_text(encoding="utf-8").splitlines() if l]
    except OSError:
        return
    for p in paths:
        f = p.parent.parent / "coop-sent.txt"
        try:
            have = [l for l in f.read_text(encoding="utf-8").splitlines() if l] if f.exists() else []
            if p.name not in have:
                f.write_text("\n".join((have + [p.name])[-200:]) + "\n", encoding="utf-8")
        except OSError:
            pass


def check_zip(path, user="", pc=""):
    """The gate before an upload: '' when it may go, else why not (problem-send.ps1's Test-ProblemSendZip)."""
    try:
        size = os.path.getsize(path)
    except OSError:
        return "size"
    if size <= 0 or size > 200 * 1024:
        return "size"
    try:
        z = zipfile.ZipFile(path)
    except (zipfile.BadZipFile, OSError):
        return "not a zip"
    with z:
        infos = z.infolist()
        if not 1 <= len(infos) <= 4:
            return "files"
        if "problem-report.txt" not in [i.filename for i in infos]:
            return "no problem-report.txt"
        for i in infos:
            if not SEND_NAMES.match(i.filename):
                return f"file name {i.filename}"
            if i.file_size > 120 * 1024:
                return f"size of {i.filename}"
            try:
                text = z.read(i).decode("utf-8")
            except (UnicodeDecodeError, zipfile.BadZipFile, OSError):
                return f"not UTF-8: {i.filename}"
            for line in re.split(r"\r?\n", text):
                if not line:
                    continue
                if protect(line, Mask(), user, pc) != line:
                    return f"unmasked text in {i.filename}"
                if has_address(line):
                    return f"an address in {i.filename}"
    return ""


def upload(path, url, install, report_id, timeout=SEND_TIMEOUT):
    """One upload: ('sent'|'duplicate'|'retry'|'refused', why)."""
    data = Path(path).read_bytes()
    req = urllib.request.Request(url, data=data, method="POST", headers={
        "Content-Type": "application/zip", "X-Squadala-Install": install, "X-Squadala-Report": report_id,
        "User-Agent": "Squadala-kit"})
    ctx = ssl.create_default_context()
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2

    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *a, **k):
            return None

    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ctx), NoRedirect)
    try:
        with opener.open(req, timeout=timeout) as resp:
            code = resp.status
            body = resp.read(4096).decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        code, body = e.code, ""
    except (urllib.error.URLError, OSError, ValueError):
        return "retry", "no answer"
    if code == 200:
        try:
            j = json.loads(body)
        except ValueError:
            j = {}
        if j.get("duplicate"):
            return "duplicate", ""
        n = j.get("report")
        return "sent", f"report #{n}" if isinstance(n, int) else ""
    if code in (400, 404, 405, 411, 413, 415, 422):
        return "refused", f"answer {code}"
    return "retry", f"answer {code}"


def write_result(kit, text):
    kit.send_dir.mkdir(parents=True, exist_ok=True)
    (kit.send_dir / "result.txt").write_text(f"{time.strftime('%Y-%m-%d %H:%M')} {text}\n", encoding="utf-8")


def send_queue(kit, url=None, send=None, user="", pc="", wait=5):
    url = kit.url() if url is None else url
    send = upload if send is None else send
    results = []
    with Lock(kit.logs, "queue", wait) as lock:
        if lock is None:
            return results
        state = read_send_state(kit.send_state)
        if state["send"] != "on" or not state["install"]:
            return results
        for z in sorted(kit.send_dir.glob("*.zip")) if kit.send_dir.is_dir() else []:
            rid = z.stem.rsplit("-", 1)[-1]
            if not re.fullmatch(r"[0-9a-f]{32}", rid):
                continue
            move = ""
            why = check_zip(z, user, pc)
            if why:
                result, why, move = "held", f"stopped before sending ({why})", "held"
            elif not url:
                result, why = "retry", "no address to send to in this kit yet"
            else:
                result, why = send(z, url, state["install"], rid)
                move = "sent" if result in ("sent", "duplicate") else "held" if result == "refused" else ""
            tries_file = z.with_name(z.name + ".tries")
            if not move:
                try:
                    t = 1 + int(tries_file.read_text().strip())
                except (OSError, ValueError):
                    t = 1
                tries_file.write_text(str(t))
                if t >= SEND_MAX_TRIES or z.stat().st_mtime < time.time() - SEND_MAX_DAYS * 86400:
                    result, why, move = "gave up", f"not sent after {t} tries", "held"
            if move == "sent":
                sent_crashes(z)
            if move:
                try:
                    z.with_name(z.name + ".crashes").unlink()
                except OSError:
                    pass
                to = kit.send_dir / move
                to.mkdir(parents=True, exist_ok=True)
                os.replace(z, to / z.name)
                try:
                    tries_file.unlink()
                except OSError:
                    pass
                for old in sorted(to.glob("*.zip"), reverse=True)[SEND_KEPT:]:
                    old.unlink()
            text = {
                "sent": f"Problem report sent to the Squadala! team{f' ({why})' if why else ''}: {z.name}",
                "duplicate": f"Problem report sent to the Squadala! team (it had it already): {z.name}",
                "retry": f"Problem report not sent yet ({why}); tried again after your next game or start: {z.name}",
                "refused": f"Problem report not taken by the bot ({why}); kept in data/logs/problem-send/held: {z.name}",
            }.get(result, f"Problem report not sent, {why}; kept in data/logs/problem-send/held: {z.name}")
            write_result(kit, text)
            results.append((z.name, result))
            if result == "retry":
                break
    return results


def ask(url, seconds=SEND_ASK_SECONDS, read=None, out=print, isatty=None):
    """The question (owner 2026-12-08: Yes is the default): n is no; y, Enter or nothing in time is yes; no terminal (the
    menu entry is Terminal=false) is yes. read: tests (returns a line or None); isatty: tests."""
    q = "Send automatic problem reports to the Squadala team? (Y/n)"
    out("")
    out(q)
    out("  Masked, only after a game with a problem. Turn off any time: bash start-squadala.sh --problem-reports off")
    if read is None:
        if not (isatty() if isatty else (sys.stdin.isatty() and sys.stdout.isatty())):
            out("  y (no terminal: yes)")
            return True
        sys.stdout.write(f"  (press n and Enter not to send; Enter or nothing in {seconds} s: yes) ")
        sys.stdout.flush()
        ready, _, _ = select.select([sys.stdin], [], [], seconds)
        line = sys.stdin.readline() if ready else None
    else:
        line = read(seconds)
    yes = not (line and line.strip().lower() in ("n", "no"))
    out("y" if yes else "n")
    return yes


# --- the player's note (reports/design-auto-report-description-0141.md 4.4; problem-send.ps1's twin) --------------------
# After a report with a crash or a stuck load (warnings only: once a day) a desktop box asks "What happened?". The note
# is a second queued zip (problem-report.txt only, so the old bot takes it too) named after the report, sorted after it.

NOTE_MAX = 500
NOTE_LINE = 200
NOTE_ASK_SECONDS = 120      # (an untouched box closes itself: skip)
NOTE_CAP_SECONDS = 15 * 60  # (kdialog has no timeout of its own)
NOTE_GAME_POLL = 10
NOTE_GAME_CAP = 6 * 3600
NOTE_TITLE = "Squadala! problem report"
NOTE_TEXT = ("A problem report from your last game was sent to the Squadala team. What happened? (optional)\n"
             "Please leave out names. Names, addresses and codes from the logs are masked. 500 characters at most.\n"
             "Never ask again: bash start-squadala.sh --problem-reports note-off")
NOTE_HEADER = "Squadala! problem report: player note for report {}"
NOTE_MASKED = "Addresses, names, codes and passwords are masked (as collect-logs masks them). Sent by the kit."


def note_due(kit, zip_path, today=None):
    """Whether the report just queued asks for a note (decided before its upload starts: the upload removes the zip).
    A crash record (a crash or a stuck load) always; problem lines only once a day (note_day); note or sending off never."""
    with Lock(kit.logs, "reports", 60) as lock:
        if lock is None or not zip_path:
            return False
        s = read_send_state(kit.send_state)
        if s["send"] != "on" or s["note"] != "on":
            return False
        try:
            with zipfile.ZipFile(zip_path) as z:
                names = z.namelist()
        except (OSError, zipfile.BadZipFile):
            return False
        if any(re.fullmatch(r"crash-record-[1-3]\.txt", n) for n in names):
            return True
        today = today or time.strftime("%Y-%m-%d")
        if s["note_day"] == today:
            return False
        s["note_day"] = today
        write_send_state(kit.send_state, s)
        return True


def mask_note(text, user="", pc="", names=None):
    """The typed text as it may leave the PC: control characters out, one line, 500 characters at most, each sentence
    masked as the logs are (one mask over the note), players' names of the logs too; a sentence still holding an address
    is left out."""
    names = set() if names is None else names
    t = re.sub(r"\s+", " ", text or "")
    t = "".join(c for c in t if unicodedata.category(c) not in ("Cc", "Cf", "Cs", "Co")).strip()[:NOTE_MAX]
    mask = Mask()
    out = []
    for s in re.split(r"(?<=[.!?])\s+", t):
        if not s:
            continue
        m = protect_names(protect(s, mask, user, pc), names)
        out.append("(a part with an address was left out)" if has_address(m) else m)
    return " ".join(out).strip()


def new_note_zip(kit, report_zip, text, version="", user="", pc="", names=None):
    """The note for report_zip queued as its own zip, its name's time at least a second after the report's (the queue
    is sent sorted by name, so the report always goes first). The path, or None for an empty note."""
    note = mask_note(text, user, pc, names)
    if not note:
        return None
    stem = Path(report_zip).stem
    rid = stem.rsplit("-", 1)[-1]
    try:
        after = time.mktime(time.strptime("-".join(stem.split("-")[:2]), "%Y%m%d-%H%M%S")) + 1
    except ValueError:
        after = 0
    when = max(after, time.time())
    mask = Mask()
    lines = [NOTE_HEADER.format(rid), f"Kit: {protect(version, mask, user, pc)}", NOTE_MASKED, ""]
    lines += ["Note: " + l for l in textwrap.wrap(note, NOTE_LINE - len("Note: "), break_on_hyphens=False)]
    out = kit.send_dir / f"{time.strftime('%Y%m%d-%H%M%S', time.localtime(when))}-{secrets.token_hex(16)}.zip"
    return write_zip({"problem-report.txt": "\r\n".join(lines) + "\r\n"}, out)


def note_display(env=None):
    """A desktop to show the box on: a display, and not Steam's Game Mode (gamescope)."""
    env = os.environ if env is None else env
    if not (env.get("DISPLAY") or env.get("WAYLAND_DISPLAY")):
        return False
    if "gamescope" in env.get("XDG_CURRENT_DESKTOP", "").lower():
        return False
    return not (env.get("GAMESCOPE_WAYLAND_DISPLAY") or "SteamGamepadUI" in env)


def ask_note(env=None, which=shutil.which, run=subprocess.run):
    """The box (zenity, else kdialog): the typed text, or None (no desktop, no tool, Cancel, timeout, any error)."""
    env = os.environ if env is None else env
    if not note_display(env):
        return None
    if which("zenity"):
        cmd = [which("zenity"), "--entry", "--title", NOTE_TITLE, "--text", NOTE_TEXT, f"--timeout={NOTE_ASK_SECONDS}"]
    elif which("kdialog"):
        cmd = [which("kdialog"), "--title", NOTE_TITLE, "--inputbox", NOTE_TEXT, ""]
    else:
        return None
    try:
        r = run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=NOTE_CAP_SECONDS, env=dict(env))
    except (OSError, subprocess.SubprocessError, ValueError):
        return None
    if r.returncode != 0:
        return None
    return (r.stdout or "").strip() or None


def after_game(kit, version="", user="", pc="", logs=None, game_dirs=None, ask_note=ask_note, spawn=None,
               running=game_running, sleep=time.sleep, display=note_display):
    """The report of the finished sessions queued; when a note is due, the queue's upload starts first in its own
    process, then (no game running) the box; a typed note is queued and sent. The note's zip path or None."""
    spawn = globals()["spawn"] if spawn is None else spawn
    try:
        rep = add_report(kit, version, logs, game_dirs, user, pc)
    except OSError:
        rep = None
    try:
        due = bool(rep) and display() and note_due(kit, rep)   # (no desktop, Game Mode: as before, no box)
    except Exception:
        due = False
    if not due:
        send_queue(kit, user=user, pc=pc)
        return None
    spawn(str(kit.kit), "send-pending")   # (the report never waits for the box)
    try:
        waited = 0
        while running():   # (never a box over a game started again)
            if waited >= NOTE_GAME_CAP:
                return None
            sleep(NOTE_GAME_POLL)
            waited += NOTE_GAME_POLL
        text = ask_note()
        if not text or not text.strip():
            return None
        names = set()
        log_names(kit.logs_to_read(running=False) if logs is None else logs, names)
        note = new_note_zip(kit, rep, text, version, user, pc, names)
        if note:
            send_queue(kit, user=user, pc=pc, wait=60)   # (the report's own upload may still hold the queue)
        return note
    except Exception:
        return None


def spawn(kit_path, command):
    """This script in the background, on its own (never waited for; it outlives start.sh)."""
    try:
        subprocess.Popen([sys.executable, "-I", "-B", os.path.abspath(__file__), "--kit", str(kit_path), command],
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         start_new_session=True, close_fds=True)
    except OSError:
        pass


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    kit_path = os.environ.get("KIT") or str(Path(__file__).resolve().parent.parent)
    if len(argv) >= 2 and argv[0] == "--kit":
        kit_path = argv[1]
        argv = argv[2:]
    cmd = argv[0] if argv else "now"
    kit = Kit(kit_path)
    user = os.environ.get("USER") or ""
    try:
        import pwd
        user = pwd.getpwuid(os.getuid()).pw_name or user
    except (ImportError, KeyError):
        pass
    pc = os.uname().nodename if hasattr(os, "uname") else ""
    version = kit.version()
    ss = read_send_state(kit.send_state)

    if cmd in ("send", "nosend"):
        set_choice(kit, cmd == "send")
        print("Sending is on: after a game with a co-op problem or a crash, its masked report goes to the Squadala! team."
              if cmd == "send" else "Sending is off: reports stay on this PC.")
        return 0
    if cmd in ("on", "off"):
        r = read_report_state(kit.report_state)
        r["choice"] = cmd
        write_report_state(kit.report_state, r)
        print("Problem reports are on: each start makes one when your games had a new problem." if cmd == "on"
              else "Problem reports are off.")
        if cmd == "off" and ss["send"] == "on":
            set_choice(kit, False)
            print("Sending problem reports is off too.")
        return 0
    if cmd in ("note-on", "note-off"):
        s = read_send_state(kit.send_state)
        s["note"] = cmd[5:]
        write_send_state(kit.send_state, s)
        print("After a sent crash report (warnings: once a day) a small window asks what happened; you may leave it empty."
              if cmd == "note-on" else "The 'What happened?' window is off; reports are still sent as before.")
        return 0
    if cmd == "after-game-bg":
        if ss["send"] == "on" and is_release_version(version):
            spawn(kit_path, "after-game")
        return 0
    if cmd == "after-game":
        time.sleep(float(os.environ.get("OOT_COOP_AFTER_GAME_WAIT", "20")))   # Longshot's crash watcher writes its record
        if ss["send"] == "on" and is_release_version(version):
            after_game(kit, version, user, pc)
        return 0
    if cmd == "send-pending":
        if not is_release_version(version):
            return 0
        send_queue(kit, user=user, pc=pc)
        return 0
    if cmd == "at-start":
        try:
            show_crash_hint(kit, version)   # (the last crash in one line, kit-crash-next-start-hint-0143)
        except Exception:  # noqa: BLE001 (never stops the start)
            pass
        # asked once per question version: never answered, or answered the default-no question, is asked again
        to_ask = ss["ask"] < SEND_ASK_VERSION
        kit.update_address(send="" if to_ask else ss["send"])
        url = kit.url()
        if to_ask and url:
            yes = ask(url)
            ss = set_choice(kit, yes)
            print("Sending is on. bash start-squadala.sh --problem-reports off turns it off." if yes
                  else "Not sent. bash start-squadala.sh --problem-reports send turns sending on later.")
        if ss["send"] == "on" and is_release_version(version):
            last = kit.send_dir / "result.txt"
            try:
                line = last.read_text(encoding="utf-8").splitlines()[0]
                print(f"Last: {line}")
            except (OSError, IndexError):
                pass
            add_report(kit, version, user=user, pc=pc, wait=5)
            if kit.send_dir.is_dir() and any(kit.send_dir.glob("*.zip")):
                spawn(kit_path, "send-pending")
            return 0
        if read_report_state(kit.report_state)["choice"] != "on":
            return 0
    # at-start with local reports on, or now: the local report
    with Lock(kit.logs, "reports", 30):
        rs = read_report_state(kit.report_state)
        rep = new_report(kit.logs_to_read(), rs, kit.logs, version, user, pc, None, installed_time(kit.kit))
        write_report_state(kit.report_state, rs)
    if rep:
        print(f"Problem report: {rep[1]} new problem(s) in {rep[0]}")
        print("Send it with /bugreport in the Squadala! Discord (addresses, names and codes are masked in it).")
    elif cmd == "now":
        print("Problem report: no new problem in your game logs since the last report.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(1)
