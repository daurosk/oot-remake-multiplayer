"""The hanging Skulltula's hit, taken in its owner's game, mirrored in the other game (tester-kit-reach T1.5; enemy-copy-awake (2)).

build-enemy-copy-awake-p2-0145 'For the tester' (2): A at a spot ~32 m from the hanging Skulltula, B (its owner) strikes
it once: A's 'coop: objects: life Enemy_Skulltula ... 2 -> 1' within 1 s, and no 'did not take the change yet'.
ingame-proofs-0144-33 (2) was NOT that: B's own game never stepped the Skulltula's Life ('CeilingWait', 21 m above B):
B's 'coop: test hit Enemy_Skulltula ...: its Life step has not run in N ms' (lichii/hook/coop_objects.cpp TestHitsWalk),
so nothing reached A to mirror. This check tells those apart:
  - B 'coop: test hit Enemy_Skulltula N 0x...: hit' (coop_objects.cpp, the test hit) then, in A, a 'coop: objects: life
    Enemy_Skulltula ...: L -> M' with M < L within 1 s                                                    -> AWAKE-2 PASS
  - B 'its Life step has not run' and no 'taken after' for it                          -> AWAKE-2 NOT RUN: hit not taken
  - hit taken (or no word), and A's drop late, missing, or A 'did not take the change yet'                 -> AWAKE-2 FAIL
The two logs have no shared clock, so 'check' watches both log files live and stamps each new line when it appears
(every 0.1 s); 'check --hit' sends B's hit itself first. A log file pair given afterwards ('check LOG_A LOG_B') has
no times: the drop then counts without its 1 s (said in the PASS line).

Boot: live.py start --boot-a scenarios/live-deku-awake2.A.txt --boot-b scenarios/live-deku-awake2.B.txt with the save
child-dekutree-ip31 in both (live.py relaunch X --save child-dekutree-ip31, or the job's own save copy); the spots in
the boots are MEASURE lines the first tester run fills (live.py actors --session S B Skulltula).

    python -I tools/autotest/kit_awake.py check --session S [--hit] [--wait 15]
    python -I tools/autotest/kit_awake.py check LOG_A LOG_B
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TARGET = "Enemy_Skulltula"
HIT_SCRIPT = "hit %s 1; wait 120" % TARGET   # B's own test hit (coop_testinput.cpp HIT: the nearest of that name)
WITHIN_S = 1.0
HIT = re.compile(r"coop: test hit (%s) \d+ (0x[0-9a-f]+) .*: hit$" % TARGET)
NOT_RUN = re.compile(r"coop: test hit %s (0x[0-9a-f]+): its Life step has not run in (\d+) ms" % TARGET)
TAKEN = re.compile(r"coop: test hit %s (0x[0-9a-f]+): taken after (\d+) ms" % TARGET)
DROP = re.compile(r"coop: objects: life %s (0x[0-9a-f]+) hash 0x[0-9a-f]+: (-?\d+) -> (-?\d+)" % TARGET)
ASLEEP = re.compile(r"%s.*did not take the change yet" % TARGET)


def check(events):
    """events: [(t or None, tag 'A'/'B', line)] in arrival order. Returns [(level, text)]."""
    hits = [(t, ln) for t, x, ln in events if x == "B" and HIT.search(ln)]
    if not hits:
        return [("NOT RUN", "B: no 'coop: test hit %s ...: hit' line (the hit not sent, or no %s near B)" % (TARGET, TARGET))]
    t_hit, hit_line = hits[0]
    out = []
    not_run = [ln for t, x, ln in events if x == "B" and NOT_RUN.search(ln)]
    taken = [ln for t, x, ln in events if x == "B" and TAKEN.search(ln)]
    if not_run and not taken:
        return [("NOT RUN", "hit not taken: B's own game did not step the Skulltula's Life: %s" % not_run[0].strip()[-180:])]
    drops = []
    for t, x, ln in events:
        m = DROP.search(ln) if x == "A" else None
        if m and int(m.group(3)) < int(m.group(2)) and (t is None or t_hit is None or t >= t_hit):
            drops.append((t, ln))
    asleep = [ln for t, x, ln in events if x == "A" and ASLEEP.search(ln)]
    if asleep:
        out.append(("FAIL", "A: the copy did not take the change: %s" % asleep[0].strip()[-180:]))
    if not drops:
        out.append(("FAIL", "A: no 'life %s ...: L -> M' drop after B's hit (%s)" % (TARGET, hit_line.strip()[-120:])))
    else:
        t, ln = drops[0]
        if t is None or t_hit is None:
            out.append(("PASS", "A mirrored the drop (no clock in a log pair: the 1 s is not measured): %s" % ln.strip()[-140:]))
        elif t - t_hit <= WITHIN_S:
            out.append(("PASS", "A mirrored the drop %.2f s after B's hit: %s" % (t - t_hit, ln.strip()[-140:])))
        else:
            out.append(("FAIL", "A's drop came %.2f s after B's hit (want <= %.0f s): %s" % (t - t_hit, WITHIN_S,
                                                                                           ln.strip()[-140:])))
    return out


def verdict(lines):
    levels = {lvl for lvl, _ in lines}
    return "FAIL" if "FAIL" in levels else "NOT RUN" if "NOT RUN" in levels or not levels else "PASS"


def verdict_line(lines):
    v = verdict(lines)
    if v == "NOT RUN" and any(t.startswith("hit not taken") for _, t in lines):
        return "AWAKE-2 NOT RUN: hit not taken"
    return "AWAKE-2 %s" % v


class Tail:
    """New complete lines of a log file since it was opened (the end then), each stamped when it is read."""

    def __init__(self, path):
        self.path = path
        self.pos = os.path.getsize(path) if os.path.exists(path) else 0
        self.part = b""

    def read(self, now):
        try:
            with open(self.path, "rb") as f:
                f.seek(self.pos)
                data = f.read()
                self.pos = f.tell()
        except OSError:
            return []
        lines = (self.part + data).split(b"\n")
        self.part = lines.pop()
        return [(now, ln.decode("utf-8", "replace").rstrip("\r")) for ln in lines]


def watch(logs, wait_s, send=None, clock=time.monotonic, sleep=time.sleep, every=0.1):
    """Both logs tailed from now; send() (the hit) after the tails start; [(t, tag, line)] until wait_s passed."""
    tails = {x: Tail(p) for x, p in logs.items()}
    events = []
    if send:
        send()
    end = clock() + wait_s
    while True:
        now = clock()
        for x, t in tails.items():
            events += [(ts, x, ln) for ts, ln in t.read(now)]
        if now >= end:
            return events
        sleep(every)


def _read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def main(argv=None, run=subprocess.run):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("hit-script", help="B's live.py do script of the test hit")
    c = sub.add_parser("check", help="watch both logs of a live session (or read a log pair) and print the verdict")
    c.add_argument("--session")
    c.add_argument("--hit", action="store_true", help="send B's test hit first (live.py do B)")
    c.add_argument("--wait", type=float, default=15.0, help="s to watch the logs (default 15)")
    c.add_argument("logs", nargs="*", help="(without --session) A's log, then B's")
    a = p.parse_args(argv)
    if a.cmd == "hit-script":
        print(HIT_SCRIPT)
        return 0
    if a.session:
        with open(os.path.join(a.session, "session.json"), encoding="utf-8") as f:
            games = json.load(f)["games"]
        send = None
        if a.hit:
            def send():
                r = run([sys.executable, "-I", os.path.join(HERE, "live.py"), "do", "--session", a.session, "B",
                         HIT_SCRIPT], capture_output=True, text=True)
                print("hit sent to B (live.py do exit %s)" % r.returncode)
        events = watch({"A": games["A"]["log"], "B": games["B"]["log"]}, a.wait, send)
    elif len(a.logs) == 2:
        events = [(None, "A", ln) for ln in _read(a.logs[0])] + [(None, "B", ln) for ln in _read(a.logs[1])]
    else:
        p.error("check: --session S, or A's log and B's log")
    lines = check(events)
    for lvl, text in lines:
        print("%-7s %s" % (lvl, text))
    v = verdict_line(lines)
    print(v)
    return 0 if v == "AWAKE-2 PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
