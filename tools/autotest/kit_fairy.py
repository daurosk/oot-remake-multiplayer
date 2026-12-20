"""The fairy grant with every bottle full: the Bottled Fairy card is never offered and nothing given (tester-kit-reach T1.4).

ingame-proofs-0144-34/-35: 'fairy all-full' was never run for time; the recipe is known (-34.md:28): each bottle owned
(setflag ...BottleInfo.Bottle<X>.IsValid 1) and holding the Letter, a real non-fairy value (setenum <its BottleItem hash>
Letter; the hashes: lichii/hook/coop_testinput.cpp NOFAIRY = coop/host game_items.hpp letters::kBottles), then a forced
offer of the card (the dev '/rogue offer 239', LICHII_COOP_ROGUE_DEV=1, a run on) and a REAL level-up. NOT '/rogue pick': that
goes to Dev::DevPick (coop_rogue_pick_ui.cpp), whose lv::Me is empty and never reads the bottles (TOOL FIND kit-fairy-devpick,
ingame-proofs-0144-41). The level-up comes from the play-test bridge's 'trialkill' (the nearest bound Trial run enemy of ours
killed as the run counts: xp), sent one by one on the game's play-test port (live.py start --playtest; a commands file's
trialkill is refused), until the 'rogue (dev): offer 239 ...' line of that level's first roll shows.
The grant's own lines (build-trial-fairy-pick-0145, fix-fairy-grant-not-readable-0144; coop_rogue_levels.cpp RollPick,
coop_rogue_grants.cpp GiveFairy/Frame):
  - the forced card refused: 'rogue (dev): offer 239 Bottled Fairy not put in: <why>; the usual roll'    -> PASS
  - the card offered anyway: 'rogue (dev): offer 239 Bottled Fairy in slot 1', an 'rogue: offers N ...239...' line,
    or a grant 'BottleX.BottleItem = Fairy set'                                                      -> FAIL
  - 'rogue: grant Bottled Fairy lv N: NOT given ... every bottle holds something: no room for a fairy' -> PASS (safe)
Only the lines after the full script's 'next offer forced: 239' line count (the fill came before it).

    python -I tools/autotest/kit_fairy.py full --session S X     (live.py do X: fill the five bottles, force the offer; then trial kills until the level-up rolls)
    python -I tools/autotest/kit_fairy.py script                 (the do script it sends)
    python -I tools/autotest/kit_fairy.py check --session S X    (or: check LOG)   FAIRY-FULL PASS / FAIL / NOT RUN, exit 1 unless PASS
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
FAIRY_ID = 239   # lv::kGrantFairy 0xEF
# (bottle letter, BottleItem hash): coop_testinput.cpp NOFAIRY kBottleItems, in letters::kBottles order (A..E)
BOTTLES = (("A", "0x7d48df76"), ("B", "0x1edd164a"), ("C", "0xb80c70a8"), ("D", "0xe4c1b1fc"), ("E", "0x365e1953"))
VALID = "PlayerStatus.AssignableItem.BottleInfo.Bottle%s.IsValid"
FULL_WITH = "Letter"   # game_items.hpp kLetter: a real value that is not a fairy
MAX_KILLS = 40        # trial kills tried for one level-up (the first level needs few xp; the later ones more)
KILL_PAUSE_S = 1.5    # real seconds the game runs between two kills (the kill is queued, done on its next frames)


def full_script():
    lines = []
    for letter, item in BOTTLES:
        lines += ["setflag %s 1" % (VALID % letter), "setenum %s %s" % (item, FULL_WITH)]
    lines += ["wait 60", "chat /rogue offer %d" % FAIRY_ID, "wait 60"]
    return "; ".join(lines)   # (the level-up that rolls the offer: kill_until_roll, by trialkill on the bridge)


FORCED = re.compile(r"rogue \(dev\): next offer forced: %d\b" % FAIRY_ID)
NOT_PUT = re.compile(r"rogue \(dev\): offer %d .*not put in: (.*)" % FAIRY_ID)
IN_SLOT = re.compile(r"rogue \(dev\): offer %d .* in slot \d" % FAIRY_ID)
OFFERS = re.compile(r"rogue: offers \d+ ([\d,]+)")
GIVEN = re.compile(r"rogue: grant Bottled Fairy lv \d+: .*Bottle[A-E]\.BottleItem = Fairy set")
NO_ROOM = re.compile(r"rogue: grant Bottled Fairy lv \d+: .*no room for a fairy")


def check(lines):
    """[(level, text)] from one game's log lines."""
    start = max((i for i, ln in enumerate(lines) if FORCED.search(ln)), default=None)
    if start is None:
        return [("NOT RUN", "no 'rogue (dev): next offer forced: %d' line: the full script not sent, no run on, or "
                            "LICHII_COOP_ROGUE_DEV=1 not set" % FAIRY_ID)]
    after = lines[start + 1:]
    out = []
    for ln in after:
        m = OFFERS.search(ln)
        if IN_SLOT.search(ln):
            out.append(("FAIL", "the card was offered with every bottle full: %s" % ln.strip()[-160:]))
        elif m and str(FAIRY_ID) in m.group(1).split(","):
            out.append(("FAIL", "an offer holds the Bottled Fairy card: %s" % ln.strip()[-160:]))
        elif GIVEN.search(ln):
            out.append(("FAIL", "a fairy was given into a full bottle set: %s" % ln.strip()[-160:]))
        elif NOT_PUT.search(ln):
            out.append(("PASS", "the forced card was refused: %s" % NOT_PUT.search(ln).group(1).strip()[:140]))
        elif NO_ROOM.search(ln):
            out.append(("PASS", "the grant was not given: %s" % ln.strip()[-160:]))
    if not out:
        out.append(("NOT RUN", "no roll after the forced offer (no 'rogue (dev): offer %d ...' line): /rogue pick not "
                               "taken, or no level-up yet" % FAIRY_ID))
    return out


def verdict(lines):
    levels = {lvl for lvl, _ in lines}
    return "FAIL" if "FAIL" in levels else "NOT RUN" if "NOT RUN" in levels or not levels else "PASS"


def rolled(lines):
    """True once a roll after the forced offer has spoken (its 'offer 239 ...' line, an 'offers N ...' line or a grant)."""
    start = max((i for i, ln in enumerate(lines) if FORCED.search(ln)), default=None)
    if start is None:
        return False
    return any(NOT_PUT.search(ln) or IN_SLOT.search(ln) or OFFERS.search(ln) or GIVEN.search(ln) or NO_ROOM.search(ln)
               for ln in lines[start + 1:])


def kill_until_roll(act, read_lines, kills=MAX_KILLS, pause=KILL_PAUSE_S, sleep=time.sleep):
    """Level up for real: one 'trialkill' per try through act(line) (the bridge's act), the log read after each; stops at
    the first roll. Returns the number of kills sent (kills when none rolled: check then says NOT RUN)."""
    for n in range(1, kills + 1):
        act("trialkill")
        sleep(pause)
        if rolled(read_lines()):
            return n
    return kills


def _read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def _log_of(session, x):
    with open(os.path.join(session, "session.json"), encoding="utf-8") as f:
        return json.load(f)["games"][x]["log"]


def _bridge_act(session, x):
    """act(line) on game x's play-test port (the session's playtest_port), no hold: the game keeps running between kills."""
    import playtest_client as pc
    with open(os.path.join(session, "session.json"), encoding="utf-8") as f:
        port = json.load(f)["games"][x].get("playtest_port")
    if not port:
        raise RuntimeError("game %s has no play-test port: start the session with live.py start --playtest" % x)
    return pc.Client(port, hold=False).act


def main(argv=None, run=subprocess.run, bridge_act=_bridge_act, sleep=time.sleep):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("script", help="the live.py do script of 'full'")
    f = sub.add_parser("full", help="every bottle full, the card forced, a pick asked (live.py do X)")
    c = sub.add_parser("check", help="the verdict from game X's log (or a log file)")
    f.add_argument("--kills", type=int, default=MAX_KILLS, help="most trial kills tried for the level-up")
    for q in (f, c):
        q.add_argument("--session")
        q.add_argument("target", help="A or B (with --session), or a log file (check)")
    a = p.parse_args(argv)
    if a.cmd == "script":
        print(full_script())
        return 0
    if a.cmd == "full":
        if not a.session or a.target not in ("A", "B"):
            p.error("full: --session S A|B")
        try:   # (loud and early: no play-test port = nothing sent)
            act = bridge_act(a.session, a.target)
        except Exception as e:
            print("FAIRY-FULL: %s: %s" % (e.__class__.__name__, e))
            return 1
        r = run([sys.executable, "-I", os.path.join(HERE, "live.py"), "do", "--session", a.session, a.target,
                 full_script()], capture_output=True, text=True)
        print(r.stdout.strip()[-2000:])
        if r.returncode != 0:
            print("FAIRY-FULL: the fill script failed (exit %s): no kills sent" % r.returncode)
            return r.returncode
        try:
            n = kill_until_roll(act, lambda: _read(_log_of(a.session, a.target)), a.kills, sleep=sleep)
        except Exception as e:   # (no port, a refused trialkill, a closed bridge: said, the check still reads the log)
            print("FAIRY-FULL: trialkill failed: %s: %s" % (e.__class__.__name__, e))
            return 1
        print("FAIRY-FULL: sent to %s, %d trialkill(s); next: kit_fairy.py check --session %s %s" % (
            a.target, n, a.session, a.target))
        return 0
    path = _log_of(a.session, a.target) if a.session else a.target
    lines = check(_read(path))
    for lvl, text in lines:
        print("%-7s %s" % (lvl, text))
    v = verdict(lines)
    print("FAIRY-FULL %s" % v)
    return 0 if v == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
