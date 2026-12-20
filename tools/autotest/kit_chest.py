"""A small chest the tools reach, and the items-off check lines (tooling-live-kit-reach-0145).

ingame-proofs-0144-17/-18 item 7 (items off) was "not run: needs a chest the tools reach; none in the kit's boots". The
chest: the Deku Tree's map chest Obj_TBox_A_02 (key64 0x771092ae2f3b7100) in the entrance room, at 6.51 108.40 7.25,
with a player's front spot 5.45 108.9 6.15 and a beside spot 7.57 108.9 8.35: read from the game for #195 (chest-sync-2,
scenarios/chest-other.A.txt, where B opened it by hand from that spot), not guessed. The boot
scenarios/live-deku-chest-items-off.A.txt / .B.txt puts A at its front facing it and B beside it, both with
LICHII_COOP_ITEMS=0 (items off, lichii/hook/coop_hook.cpp: 'coop: flags: items off (LICHII_COOP_ITEMS=0): N chest, ...').

    python -I tools/autotest/live.py start --session S --boot-a scenarios/live-deku-chest-items-off.A.txt \
        --boot-b scenarios/live-deku-chest-items-off.B.txt ...
    python -I tools/autotest/live.py do --session S A "<OPEN_SCRIPT>"     (python kit_chest.py open-script prints it)
    python -I tools/autotest/kit_chest.py check --session S             (PASS / FAIL / NOT RUN lines, exit 1 unless PASS)
"""
import argparse
import json
import os
import re
import sys

CHEST = {"scene": "InsideTheDekuTree", "entrance": "Entrance", "actor": "Obj_TBox_A_02",
         "key64": "771092ae2f3b7100", "pos": (6.51, 108.40, 7.25),
         "front": (5.45, 108.9, 6.15), "beside": (7.57, 108.9, 8.35)}
# A's presses at the chest's front: open, the get scene's text, out (scenarios/chest-other.B.txt's own presses)
OPEN_SCRIPT = "press A; wait 60; press A; wait 60; press A; wait 600; press A; wait 120; press A; wait 120; press B; wait 300"
ITEMS_OFF = re.compile(r"coop: flags: items off \(LICHII_COOP_ITEMS=0\): (\d+) chest")
SHARED_HERE = ("opened in another game", "taken or opened in another game")


def _chest_lines(lines):
    return [ln for ln in lines if CHEST["key64"] in ln.lower()]


def check(opener, other, who=("A", "B")):
    """Items off on a chest one game opened: [(level, text)], level PASS / FAIL / NOT RUN. `opener` and `other`: the
    two games' log lines of this run (game-out-X.txt)."""
    out = []
    for tag, lines in zip(who, (opener, other)):
        n = [int(m.group(1)) for m in map(ITEMS_OFF.search, lines) if m]
        if not n:
            out.append(("NOT RUN", "%s: no 'coop: flags: items off (LICHII_COOP_ITEMS=0)' line: items were shared in this "
                                   "game (the boot's switches, or no session yet)" % tag))
        elif max(n) < 1:
            out.append(("FAIL", "%s: items off kept 0 chest keys in each game" % tag))
        else:
            out.append(("PASS", "%s: items off: %d chest, pickup and Gold Skulltula keys kept in each game" % (tag, max(n))))
    opened = [ln for ln in _chest_lines(opener) if "0 -> 1" in ln or "opened here" in ln]
    if not opened:
        out.append(("NOT RUN", "%s: no line says %s 0x%s opened here (LICHII_COOP_DEBUG_FLAGS=1 / _OBJECTS=1: "
                               "the open script not run, or not at the chest's front)" % (who[0], CHEST["actor"], CHEST["key64"])))
    else:
        out.append(("PASS", "%s opened the chest: %s" % (who[0], opened[0].strip()[-160:])))
    shared = [ln for ln in _chest_lines(other) if any(s in ln for s in SHARED_HERE) or "0 -> 1" in ln]
    if shared:
        out.append(("FAIL", "%s: the chest %s came here with items off: %s" % (who[1], CHEST["actor"], shared[0].strip()[-160:])))
    elif opened:
        out.append(("PASS", "%s: the chest stays closed here (no 'opened in another game', no 0x%s 0 -> 1)" % (who[1], CHEST["key64"])))
    return out


def verdict(lines):
    levels = {lvl for lvl, _ in lines}
    return "FAIL" if "FAIL" in levels else "NOT RUN" if "NOT RUN" in levels else "PASS"


def _read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("open-script", help="the live.py do script that opens the chest from its front")
    c = sub.add_parser("check", help="the items-off lines of a live.py session (or two log files)")
    c.add_argument("--session", help="a live.py session folder (its session.json names the logs)")
    c.add_argument("--opener", default="A", choices=("A", "B"))
    c.add_argument("logs", nargs="*", help="(without --session) the opener's log, then the other game's")
    a = p.parse_args(argv)
    if a.cmd == "open-script":
        print(OPEN_SCRIPT)
        return 0
    if a.session:
        with open(os.path.join(a.session, "session.json"), encoding="utf-8") as f:
            games = json.load(f)["games"]
        other = "B" if a.opener == "A" else "A"
        paths = (games[a.opener]["log"], games[other]["log"])
        who = (a.opener, other)
    elif len(a.logs) == 2:
        paths, who = a.logs, ("A", "B")
    else:
        p.error("check: --session, or two log files")
    lines = check(_read(paths[0]), _read(paths[1]), who)
    for lvl, text in lines:
        print("%-7s %s" % (lvl, text))
    v = verdict(lines)
    print("ITEMS-OFF %s" % v)
    return 0 if v == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
