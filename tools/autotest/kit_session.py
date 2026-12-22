"""Session tools for two games at once (mcp_playtest.py --session; docs/playtest.md, "Two games in one call").

They replace the wrapper scripts testers kept writing: one script in both games, a short look at both, wait for a log
line or a state instead of a sleep, log lines since a mark, arrive at a fight, shots of both with a crop, compare the
actors, and the requests of Longshot's own control bridge that no other tool sends. Standard library only (a crop
needs Pillow).
"""
import collections
import json
import os
import re
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hookshot  # noqa: E402
import kit_tools  # noqa: E402
import live  # noqa: E402
import playtest_client as pc  # noqa: E402

SETTLED = "event == false and loading == false"
STATE_FIELDS = ("frame", "state", "map", "pos", "facing", "camera", "life", "max_life", "rupees", "age", "event",
                "loading", "prompt")   # live.snapshot's
WIDTH = 240      # characters of a log line kept
POLL_S = 0.5
CROPS = {   # x, y, width, height at 1280x720 (scaled to the shot's size)
    "hearts": (20, 20, 320, 410), "top_left": (0, 0, 640, 360), "top_right": (640, 0, 640, 360),
    "bottom_left": (0, 360, 640, 360), "bottom_right": (640, 360, 640, 360), "center": (320, 180, 640, 360),
    "bottom": (0, 480, 1280, 240)}
# The control bridge's requests a test may send as they are; the others have a tool of ours or are refused below.
LONGSHOT = ("status", "press", "stick", "sequence", "release", "wait", "option_get", "option_set", "teleport", "age",
            "saves", "record", "play", "mem_read", "mem_read_many")
LONGSHOT_REFUSED = {
    "quit": "use quit_game: the session's watchdog must know the exit was planned",
    "relaunch": "use the relaunch tool: it keeps the session's server, ports and switches",
    "shot": "use shot or shots", "subscribe": "use watch", "unsubscribe": "use watch",
    "mem_write": "a test does not write the game's memory: use setup, place, give or an act line"}

_WHO = {"type": "string", "enum": ["A", "B"]}
_POINT = {"type": ["array", "string"], "description": "x y z in metres"}
_SINCE = {"type": "string", "description": "a mark's name, or `start` for the whole log (default: the unnamed mark)"}
TOOLS = [
    {"name": "brief", "description": "One line for each game: map, position, life, age, event or loading, prompt, and "
     "how many co-op log lines are new since the mark. The cheapest look at both games.",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "both", "description": "Play test script lines in both games at the same time, then a brief look at each and "
     "their new co-op log lines. `script` for both, or `a` and `b` for different ones. The lines are act's (hold a button "
     "or the stick for a time: `hold ZL+B 30`, `stick 0 1 60`). Moves the mark first.",
     "inputSchema": {"type": "object", "properties": {"script": {"type": "string"}, "a": {"type": "string"},
                                                      "b": {"type": "string"}}}},
    {"name": "mark", "description": "Remember where both games' logs are now, so `lines` and `wait` look only at what "
     "comes after. With `name`, a mark of its own (pass it as `since`). `both` and `arrive` move the unnamed one.",
     "inputSchema": {"type": "object", "properties": {"name": {"type": "string"}}}},
    {"name": "lines", "description": "The log lines since the mark, of both games or one: co-op lines only unless `raw`. "
     "`match` keeps and `drop` leaves out (regular expressions). The newest `max` (default 40) come back, cut to 240 "
     "characters; `count` is all of them. Moves nothing: ask again with another match.",
     "inputSchema": {"type": "object", "properties": {
         "player": _WHO, "match": {"type": "string"}, "drop": {"type": "string"}, "since": _SINCE,
         "max": {"type": "integer", "minimum": 1, "maximum": 400}, "raw": {"type": "boolean"}}}},
    {"name": "wait", "description": "Wait for something instead of sleeping: `log` (a regular expression, since the mark) "
     "and/or `state` (conditions on %s, joined by ` and `, e.g. `%s`), in `player` A, B, both (default) or either. "
     "`hold_s`: the state must last that long. `fail`: a log line that ends the wait at once as failed. The games run on. "
     "On a time-out (`timeout_s`, default 60) it says what each game last showed." % (", ".join(STATE_FIELDS), SETTLED),
     "inputSchema": {"type": "object", "properties": {
         "player": {"type": "string", "enum": ["A", "B", "both", "either"]}, "log": {"type": "string"},
         "state": {"type": "string"}, "fail": {"type": "string"}, "since": _SINCE,
         "hold_s": {"type": "number", "minimum": 0, "maximum": 120},
         "timeout_s": {"type": "number", "minimum": 0, "maximum": 1800}}}},
    {"name": "arrive", "description": "Bring both players to a fight or a place in one call, waiting out loads and events "
     "between the steps: `preset` (a test start), `life` (Link's quarter hearts), `place` for both or `place_a` and "
     "`place_b`, then `script` in both, then wait for `boss` (part of its actor name) and hit it down to `boss_life` "
     "(test hits: a set-up, never the proof of a kill; `real` false when its own hit reaction is not wanted), then "
     "`shot`. Needs cheats on. A step that fails is named, and the rest is not run.",
     "inputSchema": {"type": "object", "properties": {
         "preset": {"type": "string"}, "life": {"type": "integer", "minimum": 1, "maximum": 80}, "place": _POINT,
         "place_a": _POINT, "place_b": _POINT, "script": {"type": "string"}, "boss": {"type": "string"},
         "boss_life": {"type": "integer", "minimum": 1}, "real": {"type": "boolean"}, "shot": {"type": "boolean"},
         "timeout_s": {"type": "number", "minimum": 5, "maximum": 1800}}}},
    {"name": "shots", "description": "Screenshot both games at the same moment, and with `crop` one enlarged picture of "
     "that piece of both, A left and B right. `crop`: %s, or [x, y, width, height] at 1280x720. `zoom` 1 to 6 "
     "(default 2)." % ", ".join(sorted(CROPS)),
     "inputSchema": {"type": "object", "properties": {"crop": {"type": ["string", "array"]},
                                                      "zoom": {"type": "integer", "minimum": 1, "maximum": 6}}}},
    {"name": "compare", "description": "The actors of both games read at the same moment and matched by name and nearest "
     "place: how far apart, life in each, and those only one game has. `names`: parts of actor names (default: all). "
     "Listed are pairs at least `min_m` apart (default 0.5) or whose life or alive differs; with `names`, every pair. "
     "`read_ms` is the time between the two readings.",
     "inputSchema": {"type": "object", "properties": {"names": {"type": ["array", "string"]},
                                                      "min_m": {"type": "number", "minimum": 0}}}},
    {"name": "longshot", "description": "Send one request of Longshot's own control bridge (its "
     "docs/dev/reference/control-bridge.md), for what no other tool does: `sequence` (frame-exact input steps), "
     "`option_get` and `option_set` (Longshot's settings; put the old value, `was`, back after the test), `age`, `saves`, "
     "`record` and `play` (input recordings; a bare file name goes to the session folder), `mem_read_many`, `wait`. "
     "`cmd` is one of %s; `args` its arguments." % ", ".join(LONGSHOT),
     "inputSchema": {"type": "object", "required": ["player", "cmd"], "properties": {
         "player": _WHO, "cmd": {"type": "string"}, "args": {"type": "object"}}}},
    {"name": "watch", "description": "Listen to one game for `seconds` (default 10, at most 120) and return what it sent "
     "as it happened: `events` of state, map, log, oot (default state, map). `log`: only log lines holding this text. "
     "`flags`: game flag names, sent when one changes. For the order and the frame of things that looks now and then miss.",
     "inputSchema": {"type": "object", "required": ["player"], "properties": {
         "player": _WHO, "events": {"type": ["array", "string"]}, "log": {"type": "string"},
         "flags": {"type": ["array", "string"]}, "seconds": {"type": "number", "minimum": 0.5, "maximum": 120},
         "max": {"type": "integer", "minimum": 1, "maximum": 400}}}},
]
NAMES = frozenset(t["name"] for t in TOOLS)


class _Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


def at_once(jobs):
    """{key: function} run in threads: {key: result}. The first error is raised once all have ended."""
    out, errors = {}, []

    def run(k, f):
        try:
            out[k] = f()
        except (Exception, SystemExit) as e:
            errors.append(e)
    threads = [threading.Thread(target=run, args=kv) for kv in jobs.items()]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    if errors:
        raise errors[0]
    return out


def _words(v):
    return [str(w) for w in (v.replace(",", " ").split() if isinstance(v, str) else (v or [])) if str(w)]


# --- the log since a mark --------------------------------------------------------------------------------------------

def _size(path):
    try:
        return os.path.getsize(path) if path else 0
    except OSError:
        return 0


def mark(d, name=""):
    """Both games' log ends kept in marks.json (the unnamed mark, or a named one)."""
    if name == "start":
        raise ValueError("`start` is the log's beginning: name the mark something else")
    s = live.open_session(d)
    now = {x: _size(s["games"][x].get("log")) for x in live.session_tags(s)}
    path = os.path.join(d, "marks.json")
    with hookshot.json_lock(d):
        marks = live.read_json(path, {}) or {}
        marks[name] = now
        live.write_json(path, marks)
    return {"mark": name or "(unnamed)", "at": now}


def _starts(d, since):
    if since == "start":
        return {}
    marks = live.read_json(os.path.join(d, "marks.json"), {}) or {}
    if since and since not in marks:
        raise ValueError("no mark %r (kept: %s)" % (since, ", ".join(sorted(k for k in marks if k)) or "none named"))
    return marks.get(since or "") or {}


def read_since(d, s, x, since=None, raw=False):
    """Game x's complete log lines since the mark (a log that is shorter now was started again: all of it)."""
    path, at = s["games"][x].get("log"), _starts(d, since).get(x, 0)
    if not path:
        raise ValueError("this session has no log file for game %s (live.py attach --log-%s FILE)" % (x, x.lower()))
    if _size(path) < at:
        at = 0
    try:
        with open(path, "rb") as f:
            f.seek(at)
            data = f.read()
    except OSError:
        return []
    out = data[:data.rfind(b"\n") + 1].decode("utf-8", "replace").splitlines()
    if not raw:
        out = [ln for ln in out if "coop:" in ln and not live.NOISE.search(ln)]
    return [re.sub(r"^\[hos [^\]]*\] ", "", ln) for ln in out]


def lines(d, player=None, match=None, drop=None, since=None, max=40, raw=False):
    s = live.open_session(d)
    keep, leave = re.compile(match) if match else None, re.compile(drop) if drop else None
    out = {}
    for x in ([player] if player else live.session_tags(s)):
        hits = [ln for ln in read_since(d, s, x, since, raw)
                if (not keep or keep.search(ln)) and not (leave and leave.search(ln))]
        out[x] = {"count": len(hits), "lines": [ln[:WIDTH] for ln in hits[-max:]]}
    return out


# --- looks, scripts and waits ----------------------------------------------------------------------------------------

def _line(st):
    pos = " ".join("%.1f" % v for v in st["pos"]) if st.get("pos") else "no position"
    busy = [w for w in ("event", "loading") if st.get(w)]
    return "%s [%s] life %s/%s %s %s%s frame %s" % (
        st.get("map"), pos, st.get("life"), st.get("max_life"), st.get("age", ""),
        "+".join(busy) or ("free" if "event" in st else "not in play (%s)" % st.get("state")),
        " prompt %s" % st["prompt"] if st.get("prompt") else "", st.get("frame"))


def _look(s, x):
    """One line; a game that is gone is said, and the other game's answer still comes back."""
    try:
        b = live.bridge(s, x)
        try:
            return _line(live.snapshot(b))
        finally:
            b.close()
    except Exception as e:
        return "no answer: %s: %s" % (e.__class__.__name__, e)


def brief(d):
    s = live.open_session(d)
    tags = live.session_tags(s)
    looks = at_once({x: (lambda x=x: _look(s, x)) for x in tags})
    live.touch(d)
    return dict({x: looks[x] for x in tags},
                new_lines={x: len(read_since(d, s, x)) for x in tags if s["games"][x].get("log")})


def both(d, script=None, a=None, b=None, refuse=None):
    s = live.open_session(d)
    scripts = {x: t for x, t in (("A", a or script), ("B", b or script)) if t}
    if not scripts:
        raise ValueError("give `script` (both games), or `a` and `b`")
    for x, text in scripts.items():   # (both are checked before either runs)
        if refuse:
            refuse(text)
        if x not in live.session_tags(s):
            raise ValueError("game %s is not in this session" % x)
        hookshot.parse("\n".join(p.strip() for p in text.split(";") if p.strip()) + "\n")
    mark(d)
    done = at_once({x: (lambda x=x, t=t: live.do(_Args(session=d, player=x, script=t))) for x, t in scripts.items()})
    out = brief(d)
    out["lines"] = {x: [ln[:WIDTH] for ln in read_since(d, s, x)[-12:]] for x in live.session_tags(s)
                    if s["games"][x].get("log")}
    errors = ["%s: %s" % (x, r["error"]) for x, r in sorted(done.items()) if "error" in r]
    if errors:
        out.update(ok=False, error="; ".join(errors))
    return out


def conditions(text):
    """`a == 1 and b == 2` as kit_tools conditions; a field no look has is an error, not a time-out."""
    out = [kit_tools.parse_condition(p) for p in re.split(r"\s+and\s+", str(text).strip())]
    for parts, _op, _val, _neg in out:
        if parts[0] not in STATE_FIELDS:
            raise kit_tools.ConditionError("no field %s (fields: %s)" % (parts[0], ", ".join(STATE_FIELDS)))
    return out


def wait(d, player="both", log=None, state=None, fail=None, since=None, hold_s=0.0, timeout_s=60.0,
         clock=time.monotonic, sleep=time.sleep, connect=None):
    if not (log or state):
        raise ValueError("wait for what? give `log` (a regular expression) and/or `state` (e.g. %r)" % SETTLED)
    s = live.open_session(d)
    connect = connect or (lambda x: live.bridge(s, x))
    tags = live.session_tags(s) if player in ("both", "either") else [player]
    if tags[0] not in live.session_tags(s):
        raise ValueError("game %s is not in this session" % tags[0])
    log_rx, fail_rx = re.compile(log) if log else None, re.compile(fail) if fail else None
    conds = conditions(state) if state else []
    pipes, began, held, last = {}, clock(), {}, {}

    def result(ok, **more):
        return dict({"ok": ok, "waited_s": round(clock() - began, 1), "last": last}, **more)

    def look(x):
        for again in (False, True):   # (one new connection, then the game counts as gone)
            try:
                if x not in pipes:
                    pipes[x] = connect(x)
                return live.snapshot(pipes[x])
            except (OSError, TimeoutError):
                b = pipes.pop(x, None)
                if b:
                    b.close()
                if again:
                    raise
    try:
        while True:
            met = {}
            for x in tags:
                last[x] = {}
                text = read_since(d, s, x, since) if (log_rx or fail_rx) else []
                bad = [ln for ln in text if fail_rx and fail_rx.search(ln)]
                if bad:
                    return result(False, why="game %s logged the `fail` line" % x, line=bad[-1][:WIDTH])
                met[x] = True
                if log_rx:
                    hit = [ln for ln in text if log_rx.search(ln)]
                    last[x]["log"] = hit[-1][:WIDTH] if hit else "no line yet"
                    met[x] = bool(hit)
                if conds:
                    try:
                        st = look(x)
                    except (OSError, TimeoutError) as e:
                        return result(False, why="game %s does not answer (it quit or crashed): %s" % (x, e))
                    last[x]["state"] = _line(st)
                    if all(kit_tools.evaluate(c, st)[0] for c in conds):
                        met[x] = met[x] and clock() - held.setdefault(x, clock()) >= float(hold_s)
                    else:
                        held.pop(x, None)
                        met[x] = False
            if any(met.values()) if player == "either" else all(met.values()):
                return result(True, **({"by": [x for x in tags if met[x]]} if player == "either" else {}))
            if clock() - began >= float(timeout_s):
                return result(False, why="not within %g s in game %s" % (
                    float(timeout_s), " and ".join(x for x in tags if not met[x])))
            live.touch(d)
            sleep(POLL_S)
    finally:
        for b in pipes.values():
            b.close()


# --- arrive ------------------------------------------------------------------------------------------------------------

def _place(v):
    try:
        p = [float(w) for w in _words(v)]
    except ValueError:
        p = []
    if len(p) != 3:
        raise ValueError("a place is three numbers: x y z")
    return "place %g %g %g" % tuple(p)


def _port(s, x):
    port = s["games"].get(x, {}).get("playtest_port")
    if not port:
        raise ValueError("game %s has no play-test bridge port in this session (start it with --playtest)" % x)
    return port


def find_boss(s, name, client=None):
    """The nearest living actor whose name holds `name`, from game A's world list; None when there is none."""
    c = client or pc.Client(_port(s, "A"), timeout=15.0, hold=False)
    try:
        rows = ((pc.game_of(c.request("state")).get("world") or {}).get("actors")) or []
    finally:
        c.close()
    rows = [r for r in rows if name.lower() in (r.get("name") or "").lower() and r.get("life")]
    return min(rows, key=lambda r: r.get("dist") or 0) if rows else None


def lower(find, hit, target, sleep=time.sleep, tries=14):
    """Hits the boss down to `target`; stops when two hits in a row changed nothing. {ok, life, hits, why?}"""
    hits, same, row = 0, 0, find()
    while row and row["life"] > target:
        if hits >= tries or same >= 2:
            return {"ok": False, "life": row["life"], "hits": hits,
                    "why": "the boss does not lose life now: open its weak moment first, or try `real` false"}
        before = row["life"]
        hit(row, min(80, before - target))
        hits += 1
        sleep(1.5)
        row = find()
        same = same + 1 if row and row["life"] >= before else 0
    if not row:
        return {"ok": False, "life": None, "hits": hits, "why": "no living actor of that name near player A any more"}
    return {"ok": True, "life": row["life"], "hits": hits}


def arrive(d, player_call, preset=None, life=None, place=None, place_a=None, place_b=None, script=None, boss=None,
           boss_life=None, real=True, shot=False, timeout_s=180.0, refuse=None, waiter=wait, player=both, look=brief,
           finder=find_boss, sleep=time.sleep):
    """`player_call(player or None, tool, args)` runs a player tool (None: in both games)."""
    s = live.open_session(d)
    began, done, out = time.monotonic(), [], {}
    set_up = {k: "; ".join(t for t in ("setflag PlayerStatus.Life %d" % life if life else "", _place(p) if p else "") if t)
              for k, p in (("a", place_a or place), ("b", place_b or place))}
    if boss_life and not boss:
        raise ValueError("boss_life needs `boss` (part of its actor name)")
    if not (preset or any(set_up.values()) or script or boss):
        raise ValueError("arrive where? give preset, place, life, script or boss")

    def fail(step, why):
        return dict(look(d), ok=False, step=step, done=done, why=why, **out)

    def settle():
        r = waiter(d, state=SETTLED, hold_s=3.0, timeout_s=max(5.0, timeout_s - (time.monotonic() - began)))
        return None if r["ok"] else "still in a load or an event: " + r["why"]

    def play(**scripts):
        return player(d, refuse=refuse, **scripts).get("error")

    def run_preset():
        try:
            player_call(None, "preset", {"name": preset})
        except Exception as e:
            return "%s: %s" % (e.__class__.__name__, e)
    mark(d)
    steps = []
    if preset:
        steps.append(("preset", run_preset))
    if any(set_up.values()):
        steps.append(("life and place", lambda: settle() or play(**set_up)))
    if script:
        steps.append(("script", lambda: settle() or play(script=script)))
    if not boss:   # (a boss's own entrance is an event: with `boss` its life is what counts)
        steps.append(("settle", settle))
    for name, step in steps:
        why = step()
        if why:
            return fail(name, why)
        done.append(name)
    if boss:
        row, end = finder(s, boss), time.monotonic() + min(60.0, float(timeout_s))
        while not row and time.monotonic() < end:
            live.touch(d)
            sleep(1.0)
            row = finder(s, boss)
        if not row:
            return fail("boss", "no living actor whose name holds %r near player A" % boss)
        out["boss"] = {k: row.get(k) for k in ("name", "id", "life", "max_life", "dist")}
        done.append("boss")
        if boss_life:
            r = lower(lambda: finder(s, boss), lambda row, n: player_call("p1", "hit", {
                "actor": row["name"], "id": row["id"], "amount": n, "real": bool(real)}), int(boss_life), sleep)
            out["boss"].update(life=r["life"], hits=r["hits"], note="test damage: not a real fight")
            if not r["ok"]:
                return fail("boss_life", r["why"])
            done.append("boss_life")
    if shot:
        out["shots"] = shots(d)
    return dict(look(d), ok=True, done=done, **out)


# --- shots and the comparison ------------------------------------------------------------------------------------------

def crop_box(crop, size):
    """(left, top, right, bottom) in a shot of `size`, from a name of CROPS or x y width height at 1280x720."""
    try:
        box = CROPS[crop] if isinstance(crop, str) and crop in CROPS else [float(v) for v in _words(crop)]
    except ValueError:
        box = []
    if len(box) != 4 or box[2] <= 0 or box[3] <= 0:
        raise ValueError("crop is %s, or x y width height at 1280x720" % ", ".join(sorted(CROPS)))
    fx, fy = size[0] / 1280.0, size[1] / 720.0
    x, y, w, h = box
    out = (max(0, int(x * fx)), max(0, int(y * fy)), min(size[0], int((x + w) * fx)), min(size[1], int((y + h) * fy)))
    if out[0] >= out[2] or out[1] >= out[3]:
        raise ValueError("the crop is outside the picture (x 0 to 1280, y 0 to 720)")
    return out


def shots(d, crop=None, zoom=2):
    if crop:
        crop_box(crop, (1280, 720))   # (a wrong crop is said before the games are asked)
    s = live.open_session(d)
    folder = os.path.join(d, "shots")
    os.makedirs(folder, exist_ok=True)
    stamp = int(time.time() * 1000)
    out = at_once({x: (lambda x=x: live.take_shot(s, x, os.path.join(folder, "%s-%d.png" % (x, stamp))))
                   for x in live.session_tags(s)})
    live.touch(d)
    return dict(out, **crop_sheet(out, crop, int(zoom), os.path.join(folder, "crop-%d.png" % stamp))) if crop else out


def crop_sheet(paths, crop, zoom, to):
    """The same piece of each picture, enlarged, side by side in one file."""
    try:
        from PIL import Image
    except ImportError:
        return {"crop": "no crop: Pillow is not installed (python -m pip install pillow)"}
    parts = []
    for x in sorted(k for k, v in paths.items() if os.path.isfile(v)):
        with Image.open(paths[x]) as im:
            piece = im.convert("RGB").crop(crop_box(crop, im.size))
        parts.append(piece.resize((piece.width * zoom, piece.height * zoom), Image.LANCZOS))
    if not parts:
        return {"crop": "no crop: no shot was taken"}
    sheet = Image.new("RGB", (sum(p.width for p in parts) + 8 * (len(parts) - 1), max(p.height for p in parts)), "white")
    at = 0
    for p in parts:
        sheet.paste(p, (at, 0))
        at += p.width + 8
    sheet.save(to)
    return {"crop": to}


def _apart(a, b):
    pa, pb = a.get("pos"), b.get("pos")
    return sum((p - q) ** 2 for p, q in zip(pa, pb)) ** 0.5 if pa and pb else None


def match_actors(rows_a, rows_b, names=(), min_m=0.5):
    """Pairs of the same name, nearest first; then the ones only one list has."""
    def keep(rows):
        return [r for r in rows if r.get("name") and (not names or any(n.lower() in r["name"].lower() for n in names))]
    rows_a, rows_b = keep(rows_a), keep(rows_b)
    near = sorted(((_apart(a, b), i, j) for i, a in enumerate(rows_a) for j, b in enumerate(rows_b)
                   if a["name"] == b["name"]), key=lambda t: (t[0] is None, t[0] or 0))
    used_a, used_b, pairs = set(), set(), []
    for m, i, j in near:
        if i in used_a or j in used_b:
            continue
        used_a.add(i)
        used_b.add(j)
        a, b = rows_a[i], rows_b[j]
        differs = [k for k in ("life", "alive") if a.get(k) != b.get(k)]
        if names or differs or (m is not None and m >= min_m):
            pairs.append({"name": a["name"], "apart_m": None if m is None else round(m, 2),
                          "life": [a.get("life"), b.get("life")], "pos_a": a.get("pos"), "pos_b": b.get("pos"),
                          "differs": differs})
    pairs.sort(key=lambda p: (not p["differs"], -(p["apart_m"] or 0)))
    return {"matched": len(used_a), "pairs": pairs[:60],
            "only_a": [r["name"] for i, r in enumerate(rows_a) if i not in used_a][:60],
            "only_b": [r["name"] for j, r in enumerate(rows_b) if j not in used_b][:60]}


def compare(d, names=None, min_m=0.5, client=None):
    s = live.open_session(d)
    client = client or (lambda x: pc.Client(_port(s, x), timeout=15.0, hold=False))

    def read(x):
        c = client(x)
        try:
            w = c.world()
            return time.monotonic(), (w.get("world") or {}).get("actors") or []
        finally:
            c.close()
    r = at_once({x: (lambda x=x: read(x)) for x in ("A", "B")})
    live.touch(d)
    out = match_actors(r["A"][1], r["B"][1], _words(names), float(min_m))
    out["read_ms"] = round(abs(r["A"][0] - r["B"][0]) * 1000)
    empty = [x for x in ("A", "B") if not r[x][1]]
    if empty:
        out.update(ok=False, why="no world list in game %s (a load, solo, or not in play)" % " and ".join(empty))
    return out


# --- Longshot's own requests ------------------------------------------------------------------------------------------

def longshot(d, player, cmd, args=None, bridge=None):
    if cmd in LONGSHOT_REFUSED:
        raise ValueError("%s is not sent: %s" % (cmd, LONGSHOT_REFUSED[cmd]))
    if cmd not in LONGSHOT:
        raise ValueError("no request %s (one of: %s)" % (cmd, ", ".join(LONGSHOT)))
    s, args = live.open_session(d), dict(args or {})
    if set(args) & {"cmd", "id", "check", "reply_timeout"}:
        raise ValueError("args holds the request's own arguments only")
    if cmd in ("record", "play") and args.get("path"):
        args["path"] = os.path.join(d, args["path"])   # (an absolute path stays as it is)
    b = bridge or live.bridge(s, player)
    try:
        return b.request(cmd, reply_timeout=float(args.get("timeout") or 20) + 10, **args)
    finally:
        b.close()
        live.touch(d)


def watch(d, player, events=None, log=None, flags=None, seconds=10.0, max=100, bridge=None, sleep=time.sleep,
          clock=time.monotonic):
    s = live.open_session(d)
    kinds = _words(events) or ["state", "map"]
    ask = {}
    if log:
        ask["log"] = log
        kinds.append("log")
    if flags:
        ask.update(flags=_words(flags), changes=True)
        kinds.append("oot")
    ask["events"] = sorted(set(kinds))
    b = bridge or live.bridge(s, player)
    try:
        b.events = collections.deque(maxlen=5000)
        b.request("subscribe", **ask)
        end = clock() + float(seconds)
        while clock() < end and not b.closed:
            live.touch(d)
            sleep(min(1.0, float(seconds)))
        gone = b.closed
        got = list(b.events)
    finally:
        b.close()   # (the subscription ends with its connection)
    out = {"count": len(got), "events": [json.loads(json.dumps(e)) for e in got[-max:]]}
    if gone:
        out.update(ok=False, why="the game closed the connection (it quit or crashed)")
    return out


# --- the server's side ------------------------------------------------------------------------------------------------

def call(session, name, args, refuse=None, player_call=None):
    d = os.path.abspath(session)
    if name == "both":
        return both(d, refuse=refuse, **args)
    if name == "arrive":
        return arrive(d, player_call, refuse=refuse, **args)
    return {"brief": brief, "mark": mark, "lines": lines, "wait": wait, "shots": shots, "compare": compare,
            "longshot": longshot, "watch": watch}[name](d, **args)


HINTS = (   # what an error's text holds -> what to do next
    (r"ConnectionRefused|WinError 10061|Errno 111\b", "nothing listens on the game's tool port: the game was started "
     "without the play-test bridge (live.py start --playtest), or it quit or crashed. Look with `brief`; `relaunch` "
     "starts it again"),
    (r"FileNotFoundError.*pipe", "the game's control pipe is not there: it quit, crashed or is still booting; "
     "`relaunch` starts it again"),
    (r"session\.json", "no session in that folder: give the folder of `live.py start --session` (games started another "
     "way: `live.py attach`)"),
    (r"the session (ended|is closing)", "its games are closed: start a new session with `live.py start`"),
    (r"not_in_play|no_control|no_position", "Link is not in play now: `wait` with state `%s`, then try again" % SETTLED),
    (r"LICHII_COOP_CHEATS|cheats", "this needs games started with cheats on: live.py start --env LICHII_COOP_CHEATS=1"),
    (r"ScriptError", "the script lines are in act's help; the D-pad is DUP DDOWN DLEFT DRIGHT there"),
)


def with_hint(text):
    """An error's text with what to do next, when it is one we know."""
    for rx, hint in HINTS:
        if re.search(rx, text):
            return "%s\nNext: %s." % (text, hint)
    return text
