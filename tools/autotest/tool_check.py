"""The tool check: each play-test tool once, for real, in a running two-game session, judged by what the GAME shows
after it (life changed, Link moved, the picture is not black), not by the tool's own "ok".

    python tool_check.py SESSION [--max-minutes 20] [--keep-games]

SESSION is a live.py session folder with games A and B, connected, cheats on. The short list (the tools the waiting
test jobs use) is done in one scene with one load. Every other tool of the kit is in the table as NOT RUN, so a tool
without a check is seen. The table goes to the screen and to SESSION/tool-check.md.
Exit: 0 the short list passed, 1 a tool failed, 2 none failed but one of the short list was not run."""
import argparse
import json
import math
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "hookshot"))
import hs  # noqa: E402  (run_quiet starts a console child with no window)
import kit_move  # noqa: E402
import proof  # noqa: E402

PASS, FAIL, NOT_RUN = "PASS", "FAIL", "NOT RUN"
MIN_FPS = 20
CALL_S = 180                                     # one call that takes longer gave no answer
SCENE, ENTRANCE = "InsideTheDekuTree", "Entrance"
AHEAD_M = 3                                      # the test point: open floor so far in front of the arrival
STEP_FRAMES = 300


class Failed(Exception):
    pass


class NotRun(Exception):
    pass


def caller(session):
    """call(player, tool, args) -> (ok, answer): a tool server for each call, as coord's mcp.sh does it."""
    def call(player, tool, args):
        who = ["--player", player] if player != "both" else []
        msgs = [{"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
                    "protocolVersion": "2024-11-05", "capabilities": {},
                    "clientInfo": {"name": "tool-check", "version": "1"}}},
                {"jsonrpc": "2.0", "method": "notifications/initialized"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": tool, "arguments": args}}]
        try:
            p = hs.run_quiet([sys.executable, os.path.join(HERE, "mcp_playtest.py"), *who, "--session", session,
                              "--log-dir", session], input="".join(json.dumps(m) + "\n" for m in msgs),
                             capture_output=True, text=True, encoding="utf-8", timeout=CALL_S)
        except subprocess.TimeoutExpired:
            return False, "no answer in %d s" % CALL_S
        for line in p.stdout.splitlines():
            try:
                m = json.loads(line)
            except ValueError:
                continue
            if m.get("id") != 2:
                continue
            if "error" in m:
                return False, str(m["error"].get("message"))
            r = m["result"]
            text = "\n".join(c["text"] for c in r.get("content", []) if c.get("type") == "text")
            return not r.get("isError"), parsed(text)
        return False, "no answer from the tool server: " + p.stderr[-300:]
    return call


def parsed(text):
    try:
        return json.loads(text)
    except ValueError:
        return text


def picture_shows(path):
    """The share of the picture's middle (no hearts or buttons there) that is not black, 0 to 1."""
    w, h, ch, rows = proof.read_png(path)
    lit = seen = 0
    for row in rows[h // 4: h * 3 // 4: 8]:
        for x in range(w // 4, w * 3 // 4, 8):
            seen += 1
            lit += max(row[x * ch: x * ch + min(ch, 3)]) > 16
    return lit / seen if seen else 0.0


def flat(a, b):
    return math.hypot(a[0] - b[0], a[2] - b[2])


class Check:
    def __init__(self, session, call, max_minutes=20, clock=time.monotonic, sleep=time.sleep, shows=picture_shows,
                 out=print):
        self.session, self.raw, self.clock, self.sleep, self.shows, self.out = session, call, clock, sleep, shows, out
        self.end = clock() + max_minutes * 60
        self.rows = {}          # tool -> (result, reason, seconds, fps)
        self.took = self.fps = None
        self.ready = False      # both games are in the test scene
        self.floor = None       # the test point, set by warp: AHEAD_M in front of where p2 arrived
        self.ways = ()          # the directions to try from it: on, right, left (behind is the way out)
        self.way = None         # a free direction from floor, found by walk_to

    # --- the calls ---------------------------------------------------------------------------------------------------
    def ask(self, player, tool, args=None):
        """A tool used to look or to set up: its failure is not the tested tool's."""
        ok, r = self.raw(player, tool, args or {})
        if not ok:
            raise NotRun("%s %s did not answer: %s" % (player, tool, short(r)))
        return r

    def do(self, player, tool, args=None):
        """The tool under test, timed."""
        t = self.clock()
        ok, r = self.raw(player, tool, args or {})
        self.took = (self.took or 0) + self.clock() - t
        if not ok or (isinstance(r, dict) and (r.get("ok") is False or r.get("error"))):
            raise Failed("the tool said: %s" % short(r))
        return r

    def state(self, player, **kw):
        r = self.ask(player, "get_state", kw)
        return r.get("state", r) if isinstance(r, dict) else {}

    def pos(self, player):
        p = self.state(player).get("pos")
        if not p:
            raise NotRun("%s has no position now" % player)
        return p

    def need_scene(self):
        if not self.ready:
            raise NotRun("the games did not both reach %s" % SCENE)

    def settled(self, player, scene, seconds=60):
        end = self.clock() + seconds
        while True:
            s = self.state(player)
            if s.get("scene") == scene and not s.get("loading") and s.get("pos"):
                return s
            if self.clock() >= end:
                raise Failed("%s is in %s (loading %s) after %d s, not in %s"
                             % (player, s.get("scene"), s.get("loading"), seconds, scene))
            self.sleep(1)

    def row(self, tool, fn):
        self.took = self.fps = None
        if self.clock() >= self.end:
            got = (NOT_RUN, "the lane time was up")
        else:
            try:
                got = (PASS, fn() or "")
            except Failed as e:
                got = (FAIL, str(e))
            except NotRun as e:
                got = (NOT_RUN, str(e))
            except Exception as e:   # an answer of a form this check does not know is not a pass
                got = (FAIL, "%s: %s" % (e.__class__.__name__, e))
        if got[0] == PASS and self.fps is not None and self.fps < MIN_FPS:
            got = (FAIL, "%.0f fps while waiting, under %d" % (self.fps, MIN_FPS))
        self.rows[tool] = (*got, self.took, self.fps)
        self.out("%-14s %-8s %s" % (tool, got[0], got[1]))

    # --- the short list ----------------------------------------------------------------------------------------------
    def get_state(self):
        for p in ("p1", "p2"):
            r = self.do(p, "get_state")
            s = r.get("state", r)
            if not s.get("scene") or not s.get("pos"):
                raise Failed("%s: no scene or no position" % p)
            here = [x for x in (s.get("coop") or {}).get("players") or [] if x.get("state") == "connected"]
            if len(here) < 2:
                raise Failed("%s: co-op has %d connected players" % (p, len(here)))
        return "scene, position and 2 players in both"

    def look(self):
        s = self.state("p1")
        text = self.do("p1", "look")
        if not isinstance(text, str) or "scene %s" % s.get("scene") not in text or "life" not in text:
            raise Failed("the text does not name the scene %s and Link's life" % s.get("scene"))
        return "names %s and Link's life" % s.get("scene")

    def setup(self):
        s = self.state("p1")
        hearts = 2 if s.get("life") == 12 else 3   # (never the life he has already)
        spec = {"items": ["Weapon_Sword_Kokiri", "Weapon_Shield_Deku", "PouchData.Weapon_Range_SlingShot.StockNum"],
                "age": "child"}
        self.do("p1", "setup", dict(spec, hearts=hearts, warp={"scene": SCENE, "entrance": ENTRANCE}))
        s = self.settled("p1", SCENE)
        self.do("p2", "setup", dict(spec, hearts=hearts))
        if s.get("life") != hearts * 4:
            raise Failed("life is %s quarter hearts, not %d" % (s.get("life"), hearts * 4))
        if s.get("age") != "child":
            raise Failed("Link is %s, not a child" % s.get("age"))
        return "p1: %d hearts, child, in %s" % (hearts, SCENE)

    def warp(self):
        was = self.state("p2")
        self.do("p2", "warp", {"scene": SCENE, "entrance": ENTRANCE})
        s = self.settled("p2", SCENE)
        self.settled("p1", SCENE)
        r = math.radians(s.get("facing") or 0)
        fx, fz = math.sin(r), math.cos(r)
        self.floor = (s["pos"][0] + AHEAD_M * fx, s["pos"][1] + 0.3, s["pos"][2] + AHEAD_M * fz)
        self.ways = ((fx, fz), (fz, -fx), (-fz, fx))
        self.sleep(4)            # (the picture is black for 2 to 4 s after an arrival)
        shot = self.ask("p2", "screenshot", {"name": "tool-check-warp"})
        lit = self.shows(shot.get("copy") or shot.get("path"))
        if lit < 0.1:
            raise Failed("arrived, but the picture is black")
        self.ready = True
        if was.get("scene") == SCENE and flat(was["pos"], s["pos"]) < 0.5:
            raise NotRun("p2 was at that entrance already: nothing to see")
        return "%s -> %s, the picture shows it" % (was.get("scene"), SCENE)

    def place(self):
        self.need_scene()
        for p in ("p1", "p2"):
            self.do(p, "place", dict(zip("xyz", self.floor)))
            self.ask(p, "step", {"frames": 30})
            at = self.pos(p)
            if flat(at, self.floor) > 1.5 or abs(at[1] - self.floor[1]) > 2:
                raise Failed("%s stands at %s, not at %s" % (p, at, list(self.floor)))
        return "both stand there"

    def walk_to(self):
        self.need_scene()
        why = ""
        for dx, dz in self.ways:
            was = self.pos("p1")
            to = (self.floor[0] + 2 * dx, self.floor[1], self.floor[2] + 2 * dz)
            r = self.do("p1", "walk_to", {"x": to[0], "z": to[2], "max_frames": 200})
            now = self.pos("p1")
            if r.get("arrived"):
                if flat(now, to) > 1 or flat(now, was) < 1:
                    raise Failed("it says arrived, but Link went from %s to %s" % (was, now))
                self.way = (dx, dz)
                return "Link moved %.1f m to the point" % flat(now, was)
            why = r.get("reason")
        raise Failed("no way of three was walked: %s" % why)

    def ahead(self, metres):
        if not self.way:
            raise NotRun("walk_to found no free way")
        return self.floor[0] + metres * self.way[0], self.floor[2] + metres * self.way[1]

    def act(self):
        self.need_scene()
        x, z = self.ahead(0)
        was = self.pos("p1")
        self.do("both", "act", {"player": "A", "script": "toward %.2f %.2f 40" % (x, z)})
        went = flat(self.pos("p1"), was)
        if went < 0.5:
            raise Failed("Link moved %.1f m" % went)
        return "Link moved %.1f m" % went

    def both(self):
        self.need_scene()
        x, z = self.ahead(3)
        was = {p: self.pos(p) for p in ("p1", "p2")}
        self.do("both", "both", {"script": "toward %.2f %.2f 40" % (x, z)})
        went = {p: flat(self.pos(p), was[p]) for p in was}
        if min(went.values()) < 0.5:
            raise Failed("moved: p1 %.1f m, p2 %.1f m" % (went["p1"], went["p2"]))
        return "p1 moved %.1f m, p2 %.1f m" % (went["p1"], went["p2"])

    def step(self):
        self.need_scene()
        slow = None
        for p in ("p1", "p2"):
            t = self.clock()
            r = self.do(p, "step", {"frames": STEP_FRAMES})
            ran, spent = r["frame"] - r["from"], self.clock() - t
            if ran < STEP_FRAMES:
                raise Failed("%s ran %d of %d frames" % (p, ran, STEP_FRAMES))
            fps = ran / max(spent, 0.001)
            slow = fps if slow is None else min(slow, fps)
        self.fps = slow
        return "%d frames in each game" % STEP_FRAMES

    def get_world(self):
        self.need_scene()
        r = self.do("p1", "get_world")
        if not r.get("actors") or r.get("why") or r.get("stale"):
            raise Failed("no fresh list: %s" % (r.get("why") or "%d actors" % len(r.get("actors") or [])))
        return "%d actors" % r.get("of", len(r["actors"]))

    def enemy(self):
        """An enemy with a life, p1 put on firm ground 4 m from it."""
        self.need_scene()
        r = self.ask("p1", "get_world", {"kind": "enemy", "limit": 50})
        found = [a for a in r.get("actors") or [] if a.get("life") and a.get("alive") is not False and a.get("pos")]
        if not found:
            raise NotRun("no enemy with a life in the list here")
        for a in found[:3]:
            for dx, dz in ((4, 0), (0, 4), (-4, 0), (0, -4)):
                x, y, z = a["pos"][0] + dx, a["pos"][1] + 0.5, a["pos"][2] + dz
                self.ask("p1", "place", {"x": x, "y": y, "z": z})
                self.ask("p1", "step", {"frames": 30})
                at = self.pos("p1")
                if flat(at, (x, y, z)) < 1.5 and abs(at[1] - y) < 1.5:
                    return self.actor(a["id"]) or a
        raise NotRun("no firm ground beside the nearest enemies")

    def actor(self, ident):
        r = self.ask("p1", "get_world", {"kind": "enemy", "limit": 200})
        return next((a for a in r.get("actors") or [] if a.get("id") == ident), None)

    def seeds(self):
        n = kit_move.ammo_of(self.state("p1", inventory=True), kit_move.ITEMS["slingshot"][1])
        if n is None:
            raise NotRun("the state has no count of seeds")
        return n

    def shoot(self):
        a = self.enemy()
        was = self.seeds()
        r = self.do("p1", "shoot", {"item": "slingshot", "id": a["id"], "name": a["name"]})
        now = self.seeds()
        if now >= was:
            raise Failed("seeds %s -> %s: nothing was fired (%s)" % (was, now, r.get("why") or r.get("result")))
        why = ": ".join(str(x) for x in (r.get("result"), r.get("why")) if x)
        if r.get("result") in ("not aimed", "not fired"):
            raise Failed("it says no shot (%s), but seeds %s -> %s" % (why, was, now))
        if r.get("result") not in ("hit", "changed", "miss", "fired"):
            raise Failed("seeds %s -> %s, but it does not say that it aimed and fired (%s)" % (was, now, why))
        return "aimed, seeds %s -> %s; hit not judged (it says %s)" % (was, now, why)

    def hit(self):
        a = self.enemy()
        r = self.do("p1", "hit", {"actor": a["name"], "id": a["id"], "amount": 1})
        after = self.actor(a["id"])
        if after is not None and after.get("alive") is not False and (after.get("life") or 0) >= a["life"]:
            raise Failed("%s: life %s -> %s (%s)" % (a["name"], a["life"], after.get("life"), r.get("result")))
        return "%s: life %s -> %s" % (a["name"], a["life"], after.get("life") if after else "gone")

    def shots(self):
        r = self.do("both", "shots")
        for x in "AB":
            if self.shows(r[x]) < 0.1:
                raise Failed("game %s's picture is black" % x)
        return "two pictures, neither black (open them): %s" % ", ".join(os.path.basename(r[x]) for x in "AB")

    def checkpoint(self):
        tag = "tool-check"
        for p in ("p1", "p2"):
            self.do(p, "checkpoint", {"tag": tag})
            path = os.path.join(self.session, "%s.checkpoints.jsonl" % p)
            with open(path, encoding="utf-8") as f:
                last = json.loads(f.read().splitlines()[-1])
            if last.get("tag") != tag or not last.get("flags"):
                raise Failed("%s wrote no flags under the tag" % p)
        return "flags of both games written"

    def desync_check(self):
        if self.rows["checkpoint"][0] != PASS:
            raise NotRun("needs the checkpoint")
        r = self.do("both", "desync_check")
        if r.get("result") not in ("agree", "desync"):
            raise Failed("compared nothing: %s" % r.get("result"))
        return "compared both games: %s%s" % (r["result"], " (LOOK AT IT)" if r["result"] == "desync" else "")

    def check_logs(self):
        said = []
        for p in ("p1", "p2"):
            r = self.do(p, "check_logs", {"since": "boot"})
            if not r.get("read"):
                raise Failed("%s: no log line was read (%s)" % (p, r.get("verdict")))
            said.append("%s %d lines, %d flagged" % (p, r["read"], r.get("flagged", 0)))
        return "; ".join(said)

    def quit_game(self):
        self.do("both", "quit_game", {"player": "B"})
        ok, _ = self.raw("p2", "get_state", {})
        if ok:
            raise Failed("game B still answers")
        self.ask("p1", "get_state")
        return "game B is gone, game A still answers"

    SHORT = ("get_state", "look", "setup", "warp", "place", "walk_to", "act", "both", "step", "shots", "get_world",
             "shoot", "hit", "checkpoint", "desync_check", "check_logs", "quit_game")

    def run(self, keep_games=False):
        for tool in self.SHORT:
            if tool == "quit_game" and keep_games:
                self.rows[tool] = (NOT_RUN, "--keep-games", None, None)
            else:
                self.row(tool, getattr(self, tool))
        return self.rows

    def verdict(self):
        got = [r[0] for r in self.rows.values()]
        return 1 if FAIL in got else 2 if NOT_RUN in got else 0


def short(r):
    text = r if isinstance(r, str) else json.dumps(r)
    return " ".join(text.split())[:200]


def all_tools():
    import mcp_playtest
    return list(dict.fromkeys(t["name"] for t in mcp_playtest.PLAYER_TOOLS + mcp_playtest.TOOLS))


def table(rows, tools):
    out = ["| tool | result | what the game showed / why | s | fps |", "|---|---|---|---|---|"]
    for t in list(rows) + [t for t in tools if t not in rows]:
        result, why, took, fps = rows.get(t, (NOT_RUN, "no check written yet", None, None))
        out.append("| %s | %s | %s | %s | %s |" % (t, result, why.replace("|", "/"),
                                                   "" if took is None else "%.1f" % took,
                                                   "" if fps is None else "%.0f" % fps))
    n = {k: sum(1 for t in rows.values() if t[0] == k) for k in (PASS, FAIL, NOT_RUN)}
    out.append("")
    out.append("Short list: %d PASS, %d FAIL, %d NOT RUN. Other tools of the kit, NOT RUN: %d."
               % (n[PASS], n[FAIL], n[NOT_RUN], sum(1 for t in tools if t not in rows)))
    return "\n".join(out)


def main(argv=None):
    p = argparse.ArgumentParser(description="each play-test tool once in a running two-game session")
    p.add_argument("session")
    p.add_argument("--max-minutes", type=float, default=20)
    p.add_argument("--keep-games", action="store_true", help="leave quit_game out")
    a = p.parse_args(argv)
    d = os.path.abspath(a.session)
    if not os.path.isfile(os.path.join(d, "session.json")):
        p.error("no session.json in that folder: start it with live.py start (or live.py attach)")
    c = Check(d, caller(d), a.max_minutes)
    c.run(a.keep_games)
    text = table(c.rows, all_tools())
    with open(os.path.join(d, "tool-check.md"), "w", encoding="utf-8") as f:
        f.write(text + "\n")
    print("\n" + text)
    return c.verdict()


if __name__ == "__main__":
    sys.exit(main())
