#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read player logs for the proof lines of shared features nobody had seen work (probe-unseen-sync).

The game that DREW another player's action writes one line per event (lichii/hook/coop_seen.h):

  coop: seen: floor <name> fell <m> m in <ms> ms, from p<n>      #177
  coop: seen: web <name> burned                                   #177
  coop: seen: boulder <name> moved <m> m, from p<n>               #84
  coop: seen: pot <name> carried|broken by p<n>                   #84
  coop: seen: shot boomerang|hook|longshot of p<n> drawn <ms> ms, reach <m> m   #85
  coop: seen: p<n> hidden (other area|our cutscene|crawlspace)   #86
  coop: seen: p<n> held (their cutscene) / coop: seen: p<n> shown #86
  coop: seen: ocarina in hand of p<n> / ocarina note <k> of p<n>  #152
  coop: seen: gear of p<n> (adult|child): tunic <x>, boots <y>    adult gear on a puppet
  coop: seen: local p<n> moved by pad <k>                         local co-op pads
  coop: seen: p<n> activity <name>                                puppet activity names

Lines the game already wrote before (probe-unseen-known-issues, docs/known-issues.md "not yet seen"): another
player riding Epona (#199), the row 434 heart-ring watch (WRONG on "OURS drawn at the canvas centre"; BLIND in a log
whose watch spent its 8 lines on held-out parts), the party labels (row 291), the seed gate (row 274), the lobby's
difficulty, a guest joining a relay room by its name (#261), another player's shot's landing sound, a respawn during
our boss fight (row 289), a form on a floor switch, the row 272 and row 288 guards, the Gold
Skulltula race put back.

Usage: seen_check.py <log> [<log> ...]     (give both players' logs)
       seen_check.py --self-test

Prints one row per check: SEEN (count), NOT REACHED (no line: not played, or not drawn), BLIND (the game
stopped writing the check before the end of every log that ran it), or
WRONG (line N: the line) when a line shows it drawn wrong (a floor that jumped instead of falling,
a shot never drawn, a pad driving another player). Exit 1 when any row is WRONG.
"""
from __future__ import annotations

import re
import sys
from dataclasses import dataclass, field
from typing import Callable, Optional

SEEN = re.compile(r"coop: seen: (.*?)\s*$")
FLOOR = re.compile(r"floor (\S+) fell ([\d.]+) m in (\d+) ms, from p(\d+)$")
WEB = re.compile(r"web (\S+) burned$")
BOULDER = re.compile(r"boulder (\S+) moved ([\d.]+) m, from p(\d+)$")
POT = re.compile(r"pot (\S+) (carried|broken) by p(\d+)$")
SHOT = re.compile(r"shot (boomerang|hook|longshot) of p(\d+) drawn (\d+) ms, reach ([\d.]+) m$")
HIDDEN = re.compile(r"p(\d+) hidden \((.+)\)$")
HELD = re.compile(r"p(\d+) held \(their cutscene\)$")
SHOWN = re.compile(r"p(\d+) shown$")
HAND = re.compile(r"ocarina in hand of p(\d+)$")
NOTE = re.compile(r"ocarina note (\d+) of p(\d+)$")
GEAR = re.compile(r"gear of p(\d+) \((adult|child)\): tunic (\S+), boots (\S+)$")
PAD = re.compile(r"local p(\d+) moved by pad (\d+)$")
ACTIVITY = re.compile(r"p(\d+) activity (\S+)$")

# Seen before this work (scene.hpp): a new name proves something the old logs could not.
KNOWN_ACTIVITIES = {"Wait", "Walk", "Run", "EvtWait"}
MIN_FALL_M = 0.5    # less: the floor was put at its rest place (a jump), not seen falling
MIN_REACH_M = 1.0   # a hook copy whose tip never left its start drew no chain


def floor_wrong(m: re.Match) -> bool:
    return float(m.group(2)) < MIN_FALL_M or int(m.group(3)) == 0


def boulder_wrong(m: re.Match) -> bool:
    return float(m.group(2)) < MIN_FALL_M


def shot_wrong(m: re.Match) -> bool:
    return int(m.group(3)) == 0 or (m.group(1) != "boomerang" and float(m.group(4)) < MIN_REACH_M)


def pad_wrong(m: re.Match) -> bool:
    # Local player k (p<k+1>) is driven by the game's pad k (coop_local_input.h ControllerFor(k) = k).
    return int(m.group(2)) != int(m.group(1)) - 1


@dataclass
class Row:
    name: str
    issue: str
    pattern: re.Pattern
    match: Callable[[re.Match], bool] = lambda m: True
    wrong: Optional[Callable[[re.Match], bool]] = None
    seen: int = 0
    first_wrong: Optional[str] = None
    names: set = field(default_factory=set)
    # Rows on lines the game wrote before this checker (probe-unseen-known-issues): matched on the whole line,
    # not only after "coop: seen: ". bad: a line that shows the thing went wrong. group: the group listed after SEEN.
    full: bool = False
    bad: Optional[re.Pattern] = None
    group: Optional[int] = None
    # blind: a line that spends the check's log budget; a log with blind_cap of them may stop writing the bad line
    # part way, so its SEEN lines prove nothing for that log (counted in blind_logs instead).
    blind: Optional[re.Pattern] = None
    blind_cap: int = 0
    blind_logs: int = 0


def rows() -> list[Row]:
    return [
        Row("falling floor", "#177", FLOOR, wrong=floor_wrong),
        Row("web burn", "#177", WEB),
        Row("boulder", "#84", BOULDER, wrong=boulder_wrong),
        Row("pot carried", "#84", POT, match=lambda m: m.group(2) == "carried"),
        Row("pot broken", "#84", POT, match=lambda m: m.group(2) == "broken"),
        Row("boomerang", "#85", SHOT, match=lambda m: m.group(1) == "boomerang", wrong=shot_wrong),
        Row("hookshot", "#85", SHOT, match=lambda m: m.group(1) != "boomerang", wrong=shot_wrong),
        Row("hidden in another area", "#86", HIDDEN, match=lambda m: m.group(2) == "other area"),
        Row("hidden in our cutscene", "#86", HIDDEN, match=lambda m: m.group(2) == "our cutscene"),
        Row("hidden in a crawlspace", "#86", HIDDEN, match=lambda m: m.group(2) == "crawlspace"),
        Row("held in their cutscene", "#86", HELD),
        Row("shown again", "#86", SHOWN),
        Row("ocarina in hand", "#152", HAND),
        Row("ocarina notes", "#152", NOTE),
        Row("adult gear", "gear", GEAR, match=lambda m: m.group(2) == "adult"),
        Row("local pads", "pads", PAD, wrong=pad_wrong),
        Row("new activity names", "activity", ACTIVITY, match=lambda m: m.group(2) not in KNOWN_ACTIVITIES),
    ] + known_rows()


# docs/known-issues.md lines "not yet seen in a game" whose proof is a line the game already writes
# (probe-unseen-known-issues; reports/probe-unseen-known-issues.md has the code path of each).
RIDE = re.compile(r"coop: ride: P\d+ rides (\S+) \(horse copy")
HORSE_HERE = re.compile(r"coop: ride: P\d+'s (\S+) is here, nobody on her")
RING_WATCH = re.compile(r"coop: party hud: watch \(row 434\): \d+ of the game's own heart parts")
RING_BAD = re.compile(r"coop: party hud: watch \(row 434\): OURS drawn at the canvas centre")
# Held-out and centre lines share one budget (coop_party_hud.h kWatchLines = 8, coop_party_hud.cpp Hud::Watch).
RING_SPENT = re.compile(r"coop: party hud: watch \(row 434\): OURS drawn ")
RING_CAP = 8
LABEL = re.compile(r"coop: party hud: text (Pa_Coop(?:Name|Self|More)\w*): set on [1-9]")
SEED_GATE = re.compile(r"coop: seed gate: the host's game refused this one for the randomizer seed")
LOBBY_DIFF = re.compile(r"coop: multiplayer tab: difficulty (asked|kept for the next lobby)")
# The guest's lookup by room name (server/relay_link.cpp lookup_text, kOk with a room and no join code).
ROOM_JOIN = re.compile(r'coop: join: room "[^"]+" found on the relay: connecting through it')
LANDING = re.compile(r"coop: spawn: CoopShotTrail_(\w+): copy \d+ played its landing sound")
# A boss room runs inside its dungeon's scene: the line says when our boss fight ran (coop_teleport_game.cpp Frame).
RESPAWN = re.compile(r"coop: teleport: respawn (?:at the entrance \S+ of|inside our fight \([^)]*\) in) "
                     r"([^\s:]+) in our boss fight")
FORM_SWITCH = re.compile(r"coop: .*anchor: form body \S+ on entity layer Player .*: floor switches see the form")
FORM_SWITCH_BAD = re.compile(r"coop: .*anchor: form body \S+ still on entity layer .*the layer change did not take")
REWARD_GUARD = re.compile(r"had come: put back, not sent \(row 272\)")
CHARS_HELD = re.compile(r"coop: pause tab: the Characters page is held")
GOLD_RACE = re.compile(r"coop: flags: Gold Skulltulas not shared: our race with this host put back")
FORM_SWITCH_ROW = "form floor switch"


def known_rows() -> list[Row]:
    return [
        Row("Epona ridden by another player", "#199", RIDE, full=True, group=1),
        Row("another player's Epona standing", "#199", HORSE_HERE, full=True, group=1),
        Row("no white ring of hearts (watch ran)", "row 434", RING_WATCH, full=True, bad=RING_BAD,
            blind=RING_SPENT, blind_cap=RING_CAP),
        Row("party heart labels set", "row 291", LABEL, full=True, group=1),
        Row("seed mismatch explained", "row 274", SEED_GATE, full=True),
        Row("difficulty in the lobby", "lobby", LOBBY_DIFF, full=True, group=1),
        Row("relay room joined by its name", "#261", ROOM_JOIN, full=True),
        Row("landing sound of another player's shot", "shots", LANDING, full=True, group=1),
        Row("respawn in our boss fight", "row 289", RESPAWN, full=True, group=1),
        Row(FORM_SWITCH_ROW, "forms", FORM_SWITCH, full=True, bad=FORM_SWITCH_BAD),
        Row("duplicate reward put back", "row 272", REWARD_GUARD, full=True),
        Row("Characters page held, no crash", "row 288", CHARS_HELD, full=True),
        Row("Gold Skulltula race put back", "race", GOLD_RACE, full=True),
    ]


def check(logs: list[tuple[str, list[str]]]) -> list[Row]:
    table = rows()
    for label, lines in logs:
        before = {id(row): row.seen for row in table if row.blind}
        spent = dict.fromkeys(before, 0)
        for i, line in enumerate(lines, 1):
            line = line.rstrip("\r")
            for row in table:
                if row.blind and row.blind.search(line):
                    spent[id(row)] += 1
            for row in table:
                if row.full and row.bad and row.bad.search(line):
                    row.first_wrong = row.first_wrong or f"{label} line {i}: {line.strip()[:200]}"
            s = SEEN.search(line)
            for row in table:
                if row.full:
                    m = row.pattern.search(line)
                    if m and row.match(m):
                        row.seen += 1
                        if row.group is not None:
                            row.names.add(m.group(row.group))
                    continue
                if not s:
                    continue
                text = s.group(1)
                m = row.pattern.search(text)
                if not m or not row.match(m):
                    continue
                if row.wrong and row.wrong(m):
                    row.first_wrong = row.first_wrong or f"{label} line {i}: {text}"
                else:
                    row.seen += 1
                    if row.pattern is ACTIVITY:
                        row.names.add(m.group(2))
        for row in table:
            if row.blind and spent[id(row)] >= row.blind_cap:
                row.seen = before[id(row)]
                row.blind_logs += 1
    return table


def report(table: list[Row]) -> list[str]:
    out = []
    for row in table:
        row.names.discard("")
        if row.first_wrong:
            verdict = f"WRONG ({row.first_wrong})"
        elif row.seen:
            verdict = f"SEEN ({row.seen})"
            if row.names:
                verdict += " " + ", ".join(sorted(row.names))
            if row.blind_logs:
                verdict += f"; BLIND in {row.blind_logs} log(s)"
        elif row.blind_logs:
            verdict = (f"BLIND ({row.blind_logs} log(s) spent the check's {row.blind_cap} lines early: "
                       "a bad draw after that is not written)")
        else:
            verdict = "NOT REACHED"
        out.append(f"{row.issue} {row.name}: {verdict}")
    return out


def self_test() -> int:
    a = [
        "[  10.000000] Core <Info> coop: seen: floor Obj_InsideTheDekuTree_FallingFloor_A_03 fell 6.0 m in 1200 ms, from p2",
        "[  11.000000] Core <Info> coop: seen: shot hook of p2 drawn 0 ms, reach 0.0 m",
        "coop: seen: local p2 moved by pad 1",
        "coop: seen: p2 activity Wait",
        "coop: seen: p2 activity HorseRide",
    ]
    a.append("[hos Presentation Thread] coop: ride: P2 rides Animal_Epona_Adult (horse copy CoopRide_Epona)")
    got = report(check([("A", a)]))
    by = {line.split(": ", 1)[0]: line for line in got}
    if got[0] != "#177 falling floor: SEEN (1)" or not got[6].startswith("#85 hookshot: WRONG (A line 2:") \
            or got[1] != "#177 web burn: NOT REACHED" or by.get("pads local pads") != "pads local pads: SEEN (1)" \
            or by.get("activity new activity names") != "activity new activity names: SEEN (1) HorseRide" \
            or by.get("#199 Epona ridden by another player") != \
            "#199 Epona ridden by another player: SEEN (1) Animal_Epona_Adult" \
            or by.get("row 434 no white ring of hearts (watch ran)") != \
            "row 434 no white ring of hearts (watch ran): NOT REACHED":
        print("SELF-TEST FAIL", *got, sep="\n")
        return 1
    print("SELF-TEST OK")
    return 0


def main(argv: list[str]) -> int:
    if argv[1:] == ["--self-test"]:
        return self_test()
    paths = argv[1:]
    if not paths:
        print(__doc__)
        return 2
    logs = []
    for path in paths:
        with open(path, encoding="utf-8", errors="replace") as f:
            logs.append((path, f.read().splitlines()))
    table = check(logs)
    for line in report(table):
        print(line)
    return 1 if any(r.first_wrong for r in table) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
