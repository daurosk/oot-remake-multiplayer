"""Where a guest's quit-and-rejoin lands, against where a solo player of the same save lands (tester-kit-reach T1.3).

ingame-proofs-0144-33 item (c) 'save place diff' had no tester steps, so no expected value; a boss room cannot be booted
from a save (the game puts you back outside), so 'where' needs a reference: the game's own solo answer is the expected
value (design-tester-kit-reach-0144 section 3). Steps, one game X of a running live.py session:

  1. state X (scene + place) -> quit X (the game's autosave) -> the newest slot it wrote kept as
     <session>/saveplace-<time>/slot_00
  2. relaunch X --save <that folder> (co-op on, the session's server) -> state X
  3. with --solo-ref: quit X -> relaunch X --solo --save <the same folder> -> state X (co-op off: the solo answer)

    python -I tools/autotest/kit_saveplace.py run --session S X [--solo-ref]
    python -I tools/autotest/kit_saveplace.py compare BEFORE AFTER [SOLO]   (three 'MAP x y z' texts; the verdict only)

Prints 'SAVE-PLACE X co-op: <before> -> <after>' (and '... solo: <before> -> <solo>'), then one verdict line:
'SAVE-PLACE PASS: guest lands where a solo player does', 'SAVE-PLACE FAIL: ...' (both places), or 'SAVE-PLACE NOT RUN:
...' (no solo reference, a step failed). Exit 1 unless PASS. After --solo-ref game X plays solo: relaunch it without
--solo to put it back in the session. Standard library only.
"""
import argparse
import json
import math
import os
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "hookshot"))
import hs  # noqa: E402  (run_quiet: no console window flashes, test_no_window)
SAME_M = 3.0   # a place within this many metres (same map) is the same place (a load spot, not a walk)
SAVE_KINDS = ("save", "save-work")


def live_cli(argv):
    """live.py's JSON answer to argv (its own process: as a tester types it)."""
    p = hs.run_quiet([sys.executable, "-I", os.path.join(HERE, "live.py")] + argv, capture_output=True, text=True)
    try:
        return json.loads(p.stdout)
    except ValueError:
        return {"error": "live.py %s: no JSON answer (exit %s): %s" % (argv[0], p.returncode,
                                                                       (p.stderr or p.stdout).strip()[-300:])}


def pos_of(st):
    """(map, (x, y, z)) of a live.py state look of one game, or None."""
    p = st.get("pos")
    if isinstance(p, dict):
        p = [p.get(k) for k in ("x", "y", "z")]
    if not isinstance(p, (list, tuple)) or len(p) < 3 or any(not isinstance(v, (int, float)) for v in p[:3]):
        return None
    return st.get("map"), tuple(float(v) for v in p[:3])


def text_of(place):
    if not place:
        return "(no place)"
    return "%s %.2f %.2f %.2f" % (((place[0] or "?"),) + tuple(place[1]))


def parse_place(t):
    w = t.split()
    return (w[0], tuple(float(v) for v in w[1:4])) if len(w) >= 4 else None


def verdict(before, coop, solo=None):
    """[(level, text)] and the verdict word: PASS when co-op lands on solo's map within SAME_M."""
    if not coop:
        return "NOT RUN", "no place after the co-op relaunch (state failed)"
    if solo is None:
        return "NOT RUN", "no solo reference (--solo-ref): co-op lands at %s, nothing to compare" % text_of(coop)
    if not solo:
        return "NOT RUN", "no place after the solo relaunch (state failed)"
    same_map = coop[0] == solo[0]
    apart = math.dist(coop[1], solo[1])
    if same_map and apart <= SAME_M:
        return "PASS", "guest lands where a solo player does (%s; %.1f m apart)" % (text_of(coop), apart)
    return "FAIL", "guest at %s, a solo player at %s (%s)" % (
        text_of(coop), text_of(solo), "%.1f m apart" % apart if same_map else "another map")


def newest_slot(game):
    """The slot folder (any user id, save or save-work) whose newest file is the newest: what the game wrote last."""
    best, when = None, -1.0
    base = os.path.join(game, "profile", "saves")
    for kind in SAVE_KINDS:
        root = os.path.join(base, kind)
        for uid in (os.listdir(root) if os.path.isdir(root) else []):
            for slot in (os.listdir(os.path.join(root, uid)) if os.path.isdir(os.path.join(root, uid)) else []):
                p = os.path.join(root, uid, slot)
                if not slot.startswith("slot_") or not os.path.isdir(p):
                    continue
                for dp, _dn, fn in os.walk(p):
                    for n in fn:
                        t = os.path.getmtime(os.path.join(dp, n))
                        if t > when:
                            best, when = p, t
    return best


def keep_save(session, game, stamp=None, copy=shutil.copytree):
    """The newest slot copied to <session>/saveplace-<stamp>/slot_00 (the folder relaunch --save takes), or None."""
    src = newest_slot(game)
    if not src:
        return None
    dst = os.path.join(os.path.abspath(session), "saveplace-" + (stamp or time.strftime("%Y%m%d-%H%M%S")))
    copy(src, os.path.join(dst, "slot_00"))
    return dst


def state_place(call, s, x, tries=6, sleep=time.sleep):
    for _ in range(tries):
        out = call(["state", "--session", s, x])
        place = pos_of((out.get(x) or {})) if isinstance(out, dict) else None
        if place and not (out[x].get("loading")):
            return place
        sleep(5.0)
    return None


def run(s, x, solo_ref=False, call=live_cli, keep=keep_save, sleep=time.sleep, say=print):
    """The steps (module doc); returns (level, text)."""
    with open(os.path.join(s, "session.json"), encoding="utf-8") as f:
        game = (json.load(f).get("runner") or {}).get("game_" + x.lower())
    if not game:
        return "NOT RUN", "this session keeps no game folder for %s" % x
    before = state_place(call, s, x, sleep=sleep)
    if not before:
        return "NOT RUN", "no place of %s before the quit (state failed)" % x
    q = call(["quit", "--session", s, x])
    if q.get("error"):
        return "NOT RUN", "quit %s: %s" % (x, q["error"])
    kept = keep(s, game)
    if not kept:
        return "NOT RUN", "no save slot found in %s after the quit" % game
    say("SAVE-PLACE %s: the quit's save kept in %s" % (x, kept))
    r = call(["relaunch", "--session", s, x, "--save", kept])
    if not r.get("ok"):
        return "NOT RUN", "relaunch %s: %s" % (x, r.get("error") or r.get("boot"))
    coop = state_place(call, s, x, sleep=sleep)
    say("SAVE-PLACE %s co-op: %s -> %s" % (x, text_of(before), text_of(coop)))
    solo = None
    if solo_ref and coop:
        q = call(["quit", "--session", s, x])
        r = call(["relaunch", "--session", s, x, "--solo", "--save", kept]) if not q.get("error") else q
        if not r.get("ok"):
            return "NOT RUN", "solo relaunch %s: %s" % (x, r.get("error") or r.get("boot"))
        solo = state_place(call, s, x, sleep=sleep) or ()
        say("SAVE-PLACE %s solo: %s -> %s (game %s plays solo now: relaunch it without --solo)" % (
            x, text_of(before), text_of(solo), x))
    return verdict(before, coop, solo)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run", help="state -> quit -> relaunch -> state (and the solo reference)")
    r.add_argument("--session", required=True)
    r.add_argument("player", choices=("A", "B"))
    r.add_argument("--solo-ref", action="store_true", help="the same save relaunched solo: the expected place")
    c = sub.add_parser("compare", help="the verdict of places given as 'MAP x y z'")
    c.add_argument("before")
    c.add_argument("coop")
    c.add_argument("solo", nargs="?")
    a = p.parse_args(argv)
    if a.cmd == "run":
        lvl, text = run(a.session, a.player, a.solo_ref)
    else:
        lvl, text = verdict(parse_place(a.before), parse_place(a.coop), parse_place(a.solo) if a.solo else None)
    print("SAVE-PLACE %s: %s" % (lvl, text))
    return 0 if lvl == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
