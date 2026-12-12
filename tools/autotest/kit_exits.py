"""Scene exits for the play-test kit: where a scene can be left, where each way leads, and `go_to` across scenes.
Standard library only; nothing here reads the game's files.

Two sources:
- entrances: the scene's start points by a loading zone (lichii/hook/coop_start_points.inc, written from the game's
  scene files by tools/puppet_pack/start_points.py: the game puts an entrance placement at, or within 5 m of, each).
  A loading zone is near; where it leads is not in that table.
- recorded exits: the data file's `exits` (tools/playtest/data/<scene>.json), each written by a play-test the first
  time a walk crossed into another scene: where Link last stood in this scene, the way he walked, and the scene (and
  start point) he arrived at. The graph of recorded exits is what `go_to` chains through.

    exits_here(scene, pos)        -> the scene's exits, nearest first
    plan_scenes(from, to)         -> [exit, ...] or None
    go_through(client, exit)      -> walk the exit's way until the scene changes, then until the arrival settles
    go_to_scene(client, scene, place=None, x=None, z=None)
    Watch / Watching              -> record an exit when a walk crosses into another scene
"""
import json
import math
import os
import re

import kit_library
import kit_route
import playtest_client as pc

START_POINTS_INC = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                                "lichii", "hook", "coop_start_points.inc")
ARRIVE_START_M = 8.0     # an arrival within this of a start point of the new scene arrived at that start point
SAME_EXIT_M = 4.0        # a crossing this near a recorded exit to the same scene is that exit again
THROUGH_FRAMES = 180     # the walk through an exit: at most this many frames of stick along its way
SETTLE_FRAMES = 900      # after the scene changed: the load and the arrival event, at most this many frames
SETTLE_CHUNK = 15
MAX_HOPS = 12
# Watch writes exits only when this is on: the servers' main() turn it on; a test that imports a server leaves it off,
# so no test writes into the repo's data folder (test_kit_exits turns it on with its own folder)
RECORD = False
_starts = {}


def start_points(scene, path=START_POINTS_INC):
    """The scene's entrance start points [{name, x, y, z}], from the module's table; [] for a scene it lacks or when
    the source is not there (a kit without the repo's source)."""
    if path not in _starts:
        table = {}
        try:
            with open(path, encoding="utf-8") as f:
                text = f.read()
        except OSError:
            text = ""
        for m in re.finditer(r'^\s*\{"([A-Za-z0-9_]+)", "([A-Za-z0-9_]+)", (-?[\d.]+)f, (-?[\d.]+)f, (-?[\d.]+)f,',
                             text, re.M):
            table.setdefault(m.group(1), []).append(
                {"name": m.group(2), "x": float(m.group(3)), "y": float(m.group(4)), "z": float(m.group(5))})
        _starts[path] = table
    return list(_starts[path].get(scene, []))


def nearest_start(scene, pos, within=ARRIVE_START_M, path=START_POINTS_INC):
    """The name of the scene's start point within `within` metres of pos, or None."""
    best = None
    for s in start_points(scene, path):
        d = math.hypot(s["x"] - pos[0], s["z"] - pos[2])
        if d <= within and (best is None or d < best[0]):
            best = (d, s["name"])
    return best[1] if best else None


def recorded(data):
    """The data file's exits with their place filled in: [{name, at, x, y, z, yaw, to_scene, to_start, note}]."""
    out = []
    positions = (data or {}).get("positions") or {}
    for name, e in ((data or {}).get("exits") or {}).items():
        p = positions.get(e.get("at"))
        if not p:
            continue
        out.append(dict(e, name=name, x=p["x"], y=p.get("y"), z=p["z"], scene=data.get("scene")))
    return out


def exits_here(scene, pos, folder=kit_route.DATA_DIR, path=START_POINTS_INC):
    """The scene's exits, nearest first (to pos, when known): recorded ones (`kind` recorded, with `to_scene`) and the
    table's entrances (`kind` entrance, `to_scene` null unless a recorded exit leaves within SAME_EXIT_M of it)."""
    data = kit_route.load(scene, folder)
    rec = recorded(data)
    out = []
    for e in rec:
        out.append({"name": e["name"], "kind": "recorded", "x": e["x"], "y": e.get("y"), "z": e["z"],
                    "yaw": e.get("yaw"), "to_scene": e.get("to_scene"), "to_start": e.get("to_start"),
                    "note": e.get("note")})
    for s in start_points(scene, path):
        near = [e for e in rec if math.hypot(e["x"] - s["x"], e["z"] - s["z"]) <= SAME_EXIT_M + 5]
        out.append({"name": s["name"], "kind": "entrance", "x": s["x"], "y": s["y"], "z": s["z"],
                    "to_scene": near[0].get("to_scene") if near else None})
    for e in out:
        e["dist"] = round(math.hypot(e["x"] - pos[0], e["z"] - pos[2]), 2) if pos else None
    out.sort(key=lambda e: (e["dist"] is None, e["dist"] or 0, e["name"]))
    return out


EXITS_NOTE = ("`recorded`: a way out a play-test walked through (`to_scene` is where it leads; go_to with `scene` "
              "chains them). `entrance`: the game's start point by a loading zone (the zone is within about 5 m); "
              "where it leads is learnt the first time a walk crosses it, which records it. Doors are actors "
              "(kind door); a house door in a village stays in the scene (interiors are parts of it).")


def all_data(folder=kit_route.DATA_DIR):
    """Every scene's data file: {scene: data}."""
    out = {}
    try:
        names = sorted(os.listdir(folder))
    except OSError:
        return out
    for n in names:
        if not n.endswith(".json") or n.endswith(".tmp.json"):
            continue
        try:
            with open(os.path.join(folder, n), encoding="utf-8") as f:
                d = json.load(f)
        except (OSError, ValueError):
            continue
        if isinstance(d, dict) and isinstance(d.get("scene"), str):
            out[d["scene"]] = d
    return out


def plan_scenes(start, goal, folder=kit_route.DATA_DIR):
    """The recorded exits to take, in order, from scene `start` to scene `goal` (fewest hops); [] when already there,
    None when the recorded exits do not join them."""
    if start == goal:
        return []
    graph = {s: [e for e in recorded(d) if e.get("to_scene")] for s, d in all_data(folder).items()}
    prev, queue = {start: None}, [start]
    while queue:
        s = queue.pop(0)
        for e in graph.get(s, []):
            if e["to_scene"] not in prev:
                prev[e["to_scene"]] = e
                if e["to_scene"] == goal:
                    path = []
                    while prev[goal] is not None:
                        path.append(prev[goal])
                        goal = prev[goal]["scene"]
                    return list(reversed(path))
                queue.append(e["to_scene"])
    return None


def settle(client, scene_from, max_frames=SETTLE_FRAMES):
    """Runs the game until it is out of `scene_from`'s load: a new scene, no load, no event, a fresh position.
    Returns (settled, state, frames)."""
    used = 0
    st = pc.game_of(client.state())
    while used < max_frames:
        if st.get("scene") and st.get("scene") != scene_from and not st.get("loading") and not st.get("event") \
                and st.get("pos"):
            return True, st, used
        client.step(SETTLE_CHUNK)
        used += SETTLE_CHUNK
        st = pc.game_of(client.state())   # a step reply carries no scene: read the state
    return False, st, used


def go_through(client, exit, max_frames=THROUGH_FRAMES):
    """From near a recorded exit: full stick along its way until the scene changes, then until the arrival settles.
    Returns crossed, reason, scene, frames."""
    st = pc.game_of(client.state())
    scene = st.get("scene")
    used = 0
    while used < max_frames:
        if st.get("scene") != scene or st.get("loading"):
            break
        if st.get("event"):   # a door's opening plays an event, then loads: let it run
            r = client.step(SETTLE_CHUNK)
            used += SETTLE_CHUNK
        else:
            r = client.move(float(exit.get("yaw") or 0.0), 1.0, 8, check=False)
            if not r.get("ok", True):
                return {"crossed": False, "reason": "move refused: %s: %s" % (r.get("error"), r.get("message")),
                        "scene": scene, "frames": used}
            used += 8
        st = pc.game_of(client.state())   # a step or move reply may carry no scene
    else:
        return {"crossed": False, "reason": "still in %s after %d frames along yaw %s: the exit was not crossed"
                % (scene, used, exit.get("yaw")), "scene": scene, "frames": used}
    ok, st, more = settle(client, scene)
    used += more
    if not ok:
        return {"crossed": False, "reason": "the load or the arrival event did not end in %d frames" % more,
                "scene": st.get("scene"), "frames": used}
    return {"crossed": True, "reason": "crossed", "scene": st.get("scene"), "frames": used}


def go_to_scene(client, scene, place=None, x=None, z=None, folder=kit_route.DATA_DIR):
    """Walks to another scene through the recorded exits (each: go_to its place, then go_through), then to `place`
    (a position name of that scene's data) or x, z there, if given. Stops at the first leg that fails and says which.
    Returns arrived, reason, hops (the exits planned), legs (one entry per leg), scene."""
    st = pc.game_of(client.state())
    here = st.get("scene")
    if not here:
        return {"arrived": False, "reason": pc.no_position_reason(st), "hops": [], "legs": []}
    hops = plan_scenes(here, scene, folder)
    if hops is None:
        known = sorted(all_data(folder))
        return {"arrived": False, "reason": "no chain of recorded exits from %s to %s (scenes with data: %s). Walk "
                "there once: each loading zone crossed is recorded" % (here, scene, ", ".join(known) or "none"),
                "hops": [], "legs": []}
    if len(hops) > MAX_HOPS:
        return {"arrived": False, "reason": "%d hops: more than %d" % (len(hops), MAX_HOPS), "hops": [], "legs": []}
    out = {"arrived": False, "hops": ["%s -> %s (%s)" % (h["scene"], h["to_scene"], h["name"]) for h in hops],
           "legs": []}
    for h in hops:
        data = kit_route.load(h["scene"], folder)
        leg = kit_route.go_to(client, data, goal=h["at"])
        leg.pop("state", None)
        leg["exit"] = h["name"]
        out["legs"].append(leg)
        crossed_on_the_way = leg.get("reason") == "scene changed"
        if not leg.get("arrived") and not crossed_on_the_way:
            return dict(out, reason="the walk to exit %s of %s stopped: %s" % (h["name"], h["scene"], leg["reason"]),
                        blocked=leg.get("blocked"), scene=h["scene"])
        if crossed_on_the_way:
            ok, st, _ = settle(client, h["scene"])
            through = {"crossed": ok, "scene": st.get("scene"),
                       "reason": "crossed" if ok else "the load or the arrival event did not end"}
        else:
            through = go_through(client, h)
        out["legs"].append(dict(through, exit=h["name"]))
        if not through["crossed"]:
            return dict(out, reason="exit %s of %s: %s" % (h["name"], h["scene"], through["reason"]),
                        scene=through.get("scene"))
        if through["scene"] != h["to_scene"]:
            return dict(out, reason="exit %s led to %s, not %s as recorded" % (h["name"], through["scene"],
                                                                            h["to_scene"]), scene=through["scene"])
    out["scene"] = scene
    if place is None and x is None:
        return dict(out, arrived=True, reason="arrived in %s" % scene)
    last = kit_route.go_to(client, kit_route.load(scene, folder), goal=place, x=x, z=z)
    last.pop("state", None)
    out["legs"].append(last)
    return dict(out, arrived=bool(last.get("arrived")), reason=last.get("reason"), blocked=last.get("blocked"))


# --- recording ------------------------------------------------------------------------------------------------------

def save_exit(scene, last, prev, to_scene, arrival, folder=kit_route.DATA_DIR, path=START_POINTS_INC):
    """Writes a crossing into `scene`'s data file (made if it is not there): a position `exit-to-<to-scene>` (-2,
    -3 ... when taken) at `last`, Link's last place in `scene`, and an exit of that name with the way walked (from
    `prev` to `last`, else the facing in `last`), `to_scene` and the start point arrived at. A crossing within
    SAME_EXIT_M of an exit already recorded to the same scene writes nothing. Returns the exit's name, or None."""
    data = kit_route.load(scene, folder) or {"kit": 1, "title": "Routes in %s" % scene, "scene": scene,
                                             "positions": {}}
    data.setdefault("positions", {})
    exits = data.setdefault("exits", {})
    lp = last["pos"]
    for e in recorded(data):
        if e.get("to_scene") == to_scene and math.hypot(e["x"] - lp[0], e["z"] - lp[2]) <= SAME_EXIT_M:
            return None
    pp = (prev or {}).get("pos")
    if pp and math.hypot(lp[0] - pp[0], lp[2] - pp[2]) >= 0.2:
        yaw = pc.yaw_to(pp, lp[0], lp[2])
    else:
        yaw = last.get("facing") or 0.0
    yaw = round(yaw % 360.0, 1)
    base = "exit-to-" + kit_route.slug(to_scene)
    name, n = base, 1
    while name in data["positions"] or name in exits:
        n += 1
        name = "%s-%d" % (base, n)
    start = nearest_start(to_scene, arrival["pos"], path=path) if arrival.get("pos") else None
    data["positions"][name] = {"x": round(lp[0], 2), "y": round(lp[1], 2), "z": round(lp[2], 2),
                               "note": "Link's last place in the scene before the walk crossed into %s." % to_scene}
    e = {"at": name, "yaw": yaw, "to_scene": to_scene,
         "note": "Recorded by a play-test walk: walking yaw %g from here crossed into %s." % (yaw, to_scene)}
    if start:
        e["to_start"] = start
    exits[name] = e
    file = os.path.join(folder, kit_route.slug(scene) + ".json")
    tmp = os.path.join(folder, kit_route.slug(scene) + ".tmp.json")
    try:
        with open(tmp, "w", encoding="utf-8", newline="\n") as f:
            json.dump(data, f, indent=1)
            f.write("\n")
        problems = [p for p in kit_library.check_data(tmp) if "the name is lowercase words" not in p]
        if problems:
            raise ValueError("the exit would break the data file: " + "; ".join(problems[:3]))
        os.replace(tmp, file)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)
    return name


class Watch:
    """Follows Link's place through the replies of a movement tool, and records an exit when the scene changes under
    a walk: the last in-play sample of the old scene, the one before it (for the way walked) and the first in-play
    sample of the new one. Only a movement tool (`moving`) sets the old-scene sample. A wait or a read may only finish
    a crossing a movement started: the walk's last sample had an event or a load (a door opening, then its load).
    A warp, a song or a load the game makes itself is not a movement, so it never records. A death (life 0) or a
    sample with no position breaks nothing and records nothing."""

    def __init__(self, folder=kit_route.DATA_DIR, path=START_POINTS_INC):
        self.folder, self.path = folder, path
        self.active = self.moving = self.pending = False
        self.last = self.prev = None
        self.saved = []   # (scene, exit name) recorded by this server

    def begin(self, moving=True):
        """A movement tool starts afresh; a wait or a read keeps the last sample only while a crossing is pending."""
        self.active, self.moving = True, moving
        if moving or not self.pending:
            self.last = self.prev = None
            self.pending = False

    def end(self):
        self.active = False

    def reset(self):
        """Any other tool (a warp, a song, a setup...): forget the last place."""
        self.active = self.moving = self.pending = False
        self.last = self.prev = None

    def see(self, st):
        if not RECORD or not self.active or not isinstance(st, dict):
            return None
        pos, scene = st.get("pos"), st.get("scene")
        if self.last is not None and (st.get("loading") or st.get("event")) and (
                self.moving or self.pending):
            self.pending = True   # a crossing has started: a wait may finish it
        if not pos or not scene or st.get("loading"):
            return None
        if isinstance(st.get("life"), (int, float)) and st["life"] <= 0:
            self.last = self.prev = None
            self.pending = False
            return None
        sample = {"scene": scene, "pos": list(pos), "facing": st.get("facing")}
        if self.last is not None and scene != self.last["scene"]:
            name = None
            try:
                name = save_exit(self.last["scene"], self.last, self.prev, scene, sample, self.folder, self.path)
            except (OSError, ValueError):
                name = None
            if name:
                self.saved.append((self.last["scene"], name))
            self.last, self.prev, self.pending = (sample if self.moving else None), None, False
            return name
        if not self.moving:
            return None
        if not st.get("event"):
            self.pending = False   # the walk goes on in the same scene: no crossing under way
        if self.last is None or math.hypot(pos[0] - self.last["pos"][0], pos[2] - self.last["pos"][2]) >= 0.05:
            self.prev, self.last = self.last, sample
        return None


class Watching:
    """The game's client while a movement tool runs: every reply that carries Link's state goes past the Watch."""

    def __init__(self, client, watch):
        self.client, self.watch = client, watch

    def __getattr__(self, name):
        return getattr(self.client, name)

    def _see(self, r):
        if isinstance(r, dict):
            self.watch.see(pc.game_of(r))
        return r

    def state(self, *a, **k):
        return self._see(self.client.state(*a, **k))

    def move(self, *a, **k):
        return self._see(self.client.move(*a, **k))

    def step(self, *a, **k):
        return self._see(self.client.step(*a, **k))

    def input(self, *a, **k):
        return self._see(self.client.input(*a, **k))
