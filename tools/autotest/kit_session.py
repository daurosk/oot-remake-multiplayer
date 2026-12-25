"""Session tools for two games at once (mcp_playtest.py --session; docs/playtest.md, "Two games in one call").

They replace the wrapper scripts testers kept writing: one script in both games, a short look at both, wait for a log
line or a state instead of a sleep, log lines since a mark, arrive at a fight, shots of both with a crop, compare the
actors, and the requests of Longshot's own control bridge that no other tool sends. Standard library only (a crop
needs Pillow).
"""
import collections
import math
import os
import re
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hookshot  # noqa: E402
import kit_tools  # noqa: E402
import kit_setup  # noqa: E402
import live  # noqa: E402
import playtest_client as pc  # noqa: E402

SETTLED = "event == false and loading == false"
STATE_FIELDS = ("frame", "state", "map", "pos", "facing", "camera", "life", "max_life", "rupees", "age", "event",
                "loading", "prompt")   # live.snapshot's
LISTED = 60      # rows of each list `compare` returns
WIDTH = 240      # characters of a log line kept
EVENTS = 5000    # events `watch` keeps
KINDS = ("game", "log", "map", "present", "state")   # what the control bridge's subscribe sends
FLAG_EVERY = 6   # frames between two looks at the flags `watch` was given
POLL_S = 0.5
TAIL = 1024      # bytes before a mark kept as a checksum: a log started again is known even when it is longer already
FROZEN_S = 5.0   # s without a new frame: the game is held or frozen
SHOT_S = 3.0     # s a shot's file gets to be there after the game's answer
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
     "`match` keeps and `drop` leaves out (regular expressions), before anything is cut. Of what is left the newest `max` "
     "(default 40) come back, or with `first` the oldest, each cut to 240 characters; `count` is all of them, and "
     "`left_out` says how many did not come back and at which end. Moves nothing: ask again with another match.",
     "inputSchema": {"type": "object", "properties": {
         "player": _WHO, "match": {"type": "string"}, "drop": {"type": "string"}, "since": _SINCE,
         "max": {"type": "integer", "minimum": 1, "maximum": 400}, "first": {"type": "boolean"}, "raw": {"type": "boolean"}}}},
    {"name": "wait", "description": "Wait for something instead of sleeping: `log` (a regular expression, since the mark) "
     "-- without a mark, from this call on -- and/or `state` (conditions on %s, joined by ` and `, e.g. `%s`), in `player` A, B, both (default) or either. "
     "`hold_s`: the state must last that long; a held or frozen game never passes. `fail`: a log line that ends the wait at once as failed. The games run on. "
     "`then`: test-script lines (as act takes them) sent the moment the wait is met, in the game(s) that met it: a hit timed to "
     "a boss's animation (`player` the owning game, `log` \"anim Enemy_DungeonBoss_PhantomGanon .*'Run\", `then` "
     "\"hit Enemy_DungeonBoss_PhantomGanon 1 real\"). "
     "On a time-out (`timeout_s`, default 60) it says what each game last showed; `read_from`: where each log was read from." % (", ".join(STATE_FIELDS), SETTLED),
     "inputSchema": {"type": "object", "properties": {
         "player": {"type": "string", "enum": ["A", "B", "both", "either"]}, "log": {"type": "string"},
         "state": {"type": "string"}, "fail": {"type": "string"}, "since": _SINCE,
         "hold_s": {"type": "number", "minimum": 0, "maximum": 120}, "then": {"type": "string"},
         "timeout_s": {"type": "number", "minimum": 0, "maximum": 1800}}}},
    {"name": "arrive", "description": "Bring both players to a fight or a place in one call, waiting out loads and events "
     "between the steps: `preset` (a test start), `life` (Link's quarter hearts), `place_a` and "
     "`place_b` (`place` is for one player: one point for two is refused), then `script` in both, then wait until every game sees `boss` (part of its actor name) and hit it down to `boss_life` "
     "in all of them (it waits until the boss can lose life; test hits: a set-up, never the proof of a kill; `real` false when its own hit reaction is not wanted), then "
     "`shot`. Needs cheats on. A step that fails is named, and the rest is not run. A preset that starts its boss where it "
     "puts Link (before-ganondorf, before-ganon) fails when no boss comes, also without `boss`; the others stand "
     "before the boss door: walk through it in `script` and give `boss`, else `boss_check` says it was not looked at. "
     "`first` (A or B, needs `script` and `boss`) sets who enters: that game runs `script` alone, and the other only once "
     "the first sees the boss (so the first is asked for it first and owns it); `then_script` is the other's when its way in "
     "differs, `look_away` true turns the other's camera to the floor after it entered (Gohma: who looks first). "
     "`boss.owner` is each game's owner of the boss.",
     "inputSchema": {"type": "object", "properties": {
         "preset": {"type": "string"}, "life": {"type": "integer", "minimum": 1, "maximum": 80}, "place": _POINT,
         "place_a": _POINT, "place_b": _POINT, "script": {"type": "string"}, "boss": {"type": "string"},
         "boss_life": {"type": "integer", "minimum": 1}, "real": {"type": "boolean"}, "shot": {"type": "boolean"},
         "first": {"type": "string", "enum": ["A", "B"]}, "then_script": {"type": "string"},
         "look_away": {"type": "boolean"},
         "timeout_s": {"type": "number", "minimum": 5, "maximum": 1800}}}},
    {"name": "shots", "description": "Screenshot both games at the same moment, and with `crop` one enlarged picture of "
     "that piece of both, A left and B right. `crop`: %s, or [x, y, width, height] at 1280x720. `zoom` 1 to 6 "
     "(default 2). A missing picture is an error." % ", ".join(sorted(CROPS)),
     "inputSchema": {"type": "object", "properties": {"crop": {"type": ["string", "array"]},
                                                      "zoom": {"type": "integer", "minimum": 1, "maximum": 6}}}},
    {"name": "compare", "description": "The actors of both games read at the same moment and matched by name and nearest "
     "place: how far apart, life in each, and those only one game has. `names`: parts of actor names (default: all). "
     "Listed are pairs at least `min_m` apart (default 0.5) or whose life or alive differs; with `names`, every pair. "
     "`read_ms` is the time between the two readings; `left_out` how many rows were cut; different maps are an error.",
     "inputSchema": {"type": "object", "properties": {"names": {"type": ["array", "string"]},
                                                      "min_m": {"type": "number", "minimum": 0}}}},
    {"name": "longshot", "description": "Send one request of Longshot's own control bridge (its "
     "docs/dev/reference/control-bridge.md), for what no other tool does: `sequence` (frame-exact input steps), "
     "`option_get` and `option_set` (Longshot's settings; put the old value, `was`, back after the test), `age`, `saves`, "
     "`record` and `play` (input recordings; a bare file name, kept in the session's `recordings` folder), `mem_read_many`, `wait`. "
     "`cmd` is one of %s; `args` its arguments." % ", ".join(LONGSHOT),
     "inputSchema": {"type": "object", "required": ["player", "cmd"], "properties": {
         "player": _WHO, "cmd": {"type": "string"}, "args": {"type": "object"}}}},
    {"name": "watch", "description": "Listen to one game for `seconds` (default 10, at most 120) and return what it sent "
     "as it happened: `events` of state, map, log, game, present (default state, map). `log`: only log lines holding this text. "
     "`flags`: game flag names; their values first, then again each time one changed (looked at every %d frames). For the order and the frame of things that looks now and then miss." % FLAG_EVERY,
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


def _end(path):
    """A log's end now: its size and a checksum of the bytes before it."""
    at = _size(path)
    return {"at": at, "tail": _tail(path, at)}


def _tail(path, at):
    try:
        with open(path, "rb") as f:
            f.seek(max(0, at - TAIL))
            return zlib.crc32(f.read(min(at, TAIL)))
    except (OSError, TypeError):
        return None


def _log(s, x, there=True):
    """Game x's log file; an error that says what is missing (there: the file must exist now)."""
    path = s["games"][x].get("log")
    if not path:
        raise ValueError("this session has no log file for game %s (live.py attach --log-%s FILE)" % (x, x.lower()))
    if there and not os.path.isfile(path):
        raise ValueError("the log file of game %s is not there: %s" % (x, os.path.basename(path)))
    return path


def mark(d, name=""):
    """Both games' log ends kept in marks.json (the unnamed mark, or a named one)."""
    if name == "start":
        raise ValueError("`start` is the log's beginning: name the mark something else")
    s = live.open_session(d)
    now = {x: _end(s["games"][x].get("log")) for x in live.session_tags(s)}
    path = os.path.join(d, "marks.json")
    with hookshot.json_lock(d):
        marks = live.read_json(path, {}) or {}
        marks[name] = now
        live.write_json(path, marks)
    return {"mark": name or "(unnamed)", "at": {x: e["at"] for x, e in now.items()}}


def _starts(d, since):
    """The mark's log ends for each game; None without a mark, {} for the whole log."""
    if since == "start":
        return {}
    marks = live.read_json(os.path.join(d, "marks.json"), {}) or {}
    if since and since not in marks:
        raise ValueError("no mark %r (kept: %s)" % (since, ", ".join(sorted(k for k in marks if k)) or "none named"))
    return marks.get(since or "")


def _offset(path, end):
    """Where to read from for a log end kept earlier: 0 when the log is another one now (started again)."""
    if not end or _size(path) < end["at"] or _tail(path, end["at"]) != end["tail"]:
        return 0
    return end["at"]


def read_since(d, s, x, since=None, raw=False, end=None):
    """Game x's complete log lines since the mark, or since `end` (a log that was started again: all of it)."""
    path = _log(s, x, there=False)
    at = _offset(path, end or (_starts(d, since) or {}).get(x))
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


def lines(d, player=None, match=None, drop=None, since=None, max=40, raw=False, first=False):
    s = live.open_session(d)
    keep, leave = re.compile(match) if match else None, re.compile(drop) if drop else None
    out = {}
    for x in ([player] if player else live.session_tags(s)):
        _log(s, x)
        hits = [ln for ln in read_since(d, s, x, since, raw)
                if (not keep or keep.search(ln)) and not (leave and leave.search(ln))]
        out[x] = {"count": len(hits), "lines": [ln[:WIDTH] for ln in (hits[:max] if first else hits[-max:])]}
        if len(hits) > max:
            out[x]["left_out"] = "%d %s lines (narrow `match`, raise `max`, or %s)" % (
                len(hits) - max, "newer" if first else "older", "leave `first` out" if first else "`first`: true")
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
                new_lines={x: len(read_since(d, s, x)) if os.path.isfile(s["games"][x]["log"]) else "no log file"
                           for x in tags if s["games"][x].get("log")})


def both(d, script=None, a=None, b=None, refuse=None):
    s = live.open_session(d)
    tags = live.session_tags(s)
    scripts = {x: t for x, t in (("A", a or (script if "A" in tags else None)),
                                 ("B", b or (script if "B" in tags else None))) if t}
    if not scripts:
        raise ValueError("give `script` (both games), or `a` and `b`")
    for x, text in scripts.items():   # (both are checked before either runs)
        if refuse:
            refuse(text)
        if x not in tags:
            raise ValueError("game %s is not in this session (it has %s)" % (x, " and ".join(live.session_tags(s))))
        hookshot.parse("\n".join(p.strip() for p in text.split(";") if p.strip()) + "\n")
    mark(d)
    done = at_once({x: (lambda x=x, t=t: live.do(_Args(session=d, player=x, script=t))) for x, t in scripts.items()})
    out = brief(d)
    new = {x: read_since(d, s, x) for x in live.session_tags(s) if s["games"][x].get("log")}
    out["lines"] = {x: [ln[:WIDTH] for ln in v[-12:]] for x, v in new.items()}
    cut = {x: len(v) - 12 for x, v in new.items() if len(v) > 12}
    if cut:
        out["lines_left_out"] = dict(cut, note="older lines: `lines` with `match` finds them")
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
         clock=time.monotonic, sleep=time.sleep, connect=None, then=None, refuse=None):
    if not (log or state):
        raise ValueError("wait for what? give `log` (a regular expression) and/or `state` (e.g. %r)" % SETTLED)
    s = live.open_session(d)
    connect = connect or (lambda x: live.bridge(s, x))
    tags = live.session_tags(s) if player in ("both", "either") else [player]
    if tags[0] not in live.session_tags(s):
        raise ValueError("game %s is not in this session (it has %s)" % (tags[0], " and ".join(live.session_tags(s))))
    log_rx, fail_rx = re.compile(log) if log else None, re.compile(fail) if fail else None
    if then:   # (checked before the wait: a bad line must not cost the moment)
        if refuse:
            refuse(then)
        then = "\n".join(p.strip() for p in str(then).split(";") if p.strip()) + "\n"
        hookshot.parse(then)
    conds = conditions(state) if state else []
    pipes, began, held, last = {}, clock(), {}, {}
    looks = 0
    frames, frozen, ends, origin = {}, {}, {}, {}
    if log_rx or fail_rx:   # (where each log is read from is settled once, now)
        kept = _starts(d, since)
        for x in tags:
            path = _log(s, x)
            if kept is None:
                ends[x], origin[x] = _end(path), "no mark: the log's end at this call"
            else:
                ends[x] = kept.get(x) or {"at": 0, "tail": _tail(path, 0)}
                origin[x] = "the log's start" if since == "start" else "the mark%s" % (" " + since if since else "") \
                    if x in kept else "the log was started again since the mark: all of it"

    def result(ok, **more):
        where = {}
        for x in ends:
            again = ends[x]["at"] and not _offset(s["games"][x]["log"], ends[x])
            where[x] = "the log was started again: all of it" if again else origin[x]
        return dict({"ok": ok, "waited_s": round(clock() - began, 1), "last": last},
                    **dict({"read_from": where} if where else {}, **more))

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
                text = read_since(d, s, x, end=ends[x]) if x in ends else []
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
                    first, moved = x not in frames, st.get("frame") != frames.get(x)
                    frames[x] = st.get("frame")
                    if not all(kit_tools.evaluate(c, st)[0] for c in conds):
                        held.pop(x, None)
                        frozen.pop(x, None)
                        met[x] = False
                    elif first or moved:   # (a state counts only from the second look on: the game must run)
                        frozen.pop(x, None)
                        met[x] = clock() - held.setdefault(x, clock()) >= float(hold_s) and met[x] and not first
                    else:
                        held.pop(x, None)
                        met[x] = False
                        if clock() - frozen.setdefault(x, clock()) >= FROZEN_S and player != "either":
                            return result(False, why="game %s is held or frozen (no new frame for %g s): `resume` it, or "
                                          "close the client that holds it" % (x, FROZEN_S))
            if any(met.values()) if player == "either" else all(met.values()):
                out = result(True, **({"by": [x for x in tags if met[x]]} if player == "either" else {}))
                if then:
                    done = at_once({x: (lambda x=x: live.do(_Args(session=d, player=x, script=then)))
                                    for x in tags if met[x]})
                    out["then"] = {x: r.get("error", "sent") for x, r in done.items()}
                    out["ok"] = all(r == "sent" for r in out["then"].values())
                return out
            looks += 1
            if clock() - began >= float(timeout_s) and looks >= 2:   # (a state counts from the second look: 0 is that one)
                return result(False, why="not within %g s in game %s" % (
                    float(timeout_s), " and ".join(x for x in tags if not met[x]))
                    + ("; held or frozen: %s" % " and ".join(sorted(frozen)) if frozen else ""))
            live.touch(d)
            sleep(POLL_S / 5 if then else POLL_S)   # (a timed step looks more often)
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
    """The game's play-test port as the session keeps it: never a default one, that could be another run's game."""
    if x not in live.session_tags(s):
        raise ValueError("game %s is not in this session (it has %s)" % (x, " and ".join(live.session_tags(s))))
    port = s["games"][x].get("playtest_port")
    if not port:
        raise ValueError("game %s has no play-test bridge port in this session: start it with --playtest, or give the "
                         "port to `live.py attach` (--port-%s N)" % (x, x.lower()))
    return port


def find_boss(s, name, x="A", near=None, client=None):
    """The living actor whose name holds `name` in game x's world list, nearest to its Link or to the actor `near`;
    None when there is none."""
    c = client or pc.Client(_port(s, x), timeout=15.0, hold=False)
    try:
        rows = ((pc.game_of(c.request("state")).get("world") or {}).get("actors")) or []
    finally:
        c.close()
    rows = [r for r in rows if name.lower() in (r.get("name") or "").lower() and r.get("life")]
    if near and near.get("pos"):
        return min(rows, key=lambda r: _apart(r, near) if r.get("pos") else 1e9) if rows else None
    return min(rows, key=lambda r: r.get("dist") or 0) if rows else None


def lower(find, hit, target, sleep=time.sleep, tries=14, probes=10):
    """Hits the boss down to `target`. {ok, life, hits, why?}. A boss still in its intro or between weak moments loses
    nothing: first hits of 1 (at most `probes`, 3 s each) find the moment it can, so no big hit is left to land late."""
    def after(before, seconds):
        for _ in range(int(seconds * 2)):
            sleep(0.5)
            row = find()
            if not row or row["life"] < before:
                break
        return row

    hits, same, landed, row = 0, 0, False, find()
    while row and row["life"] > target:
        if same >= (2 if landed else probes) or hits >= tries + probes:
            return {"ok": False, "life": row["life"], "hits": hits,
                    "why": "the boss does not lose life now: open its weak moment first, or try `real` false"}
        before = row["life"]
        hit(row, min(80, before - target) if landed else 1)
        hits += 1
        row = after(before, 6 if landed else 3)
        if row and row["life"] >= before:
            same += 1
        else:
            same, landed = 0, True
    if row:
        sleep(2.0)   # (a hit still on its way)
        row = find()
    if not row:
        return {"ok": False, "life": None, "hits": hits, "why": "no living actor of that name any more"}
    if row["life"] < target:
        return {"ok": False, "life": row["life"], "hits": hits,
                "why": "a hit landed late or hit harder than asked: the boss has %s, not %s" % (row["life"], target)}
    return {"ok": True, "life": row["life"], "hits": hits}


LOOK_AWAY = "rstick 0 -1 20"   # the camera to the floor (BOSS-RECIPES, Gohma)


def arrive(d, player_call, preset=None, life=None, place=None, place_a=None, place_b=None, script=None, boss=None,
           boss_life=None, real=True, shot=False, first=None, then_script=None, look_away=False, timeout_s=180.0, refuse=None, waiter=wait, player=both, look=brief,
           finder=find_boss, sleep=time.sleep):
    """`player_call(player or None, tool, args)` runs a player tool (None: in both games)."""
    s = live.open_session(d)
    began, done, out = time.monotonic(), [], {}
    tags = live.session_tags(s)
    for x, p in (("A", place_a), ("B", place_b)):
        if p and x not in tags:
            raise ValueError("place_%s: game %s is not in this session" % (x.lower(), x))
    for x in tags if preset or boss else ():   # (said before anything is changed)
        _port(s, x)
    points = {x: _place(p).split()[1:] for x, p in (("A", place_a or place), ("B", place_b or place)) if p and x in tags}
    if len(points) == 2 and math.dist(*[[float(v) for v in p] for p in points.values()]) < 0.5:
        raise ValueError("both players at one point stand inside each other: give `place_a` and `place_b` at least 0.5 m "
                         "apart (e.g. place_a \"1 2 3\", place_b \"2.5 2 3\")")
    set_up = {x.lower(): "; ".join(t for t in ("setflag PlayerStatus.Life %d" % life if life else "", _place(p) if p else "")
                                   if t)
              for x, p in (("A", place_a or place), ("B", place_b or place)) if x in tags}
    if preset and not boss:
        boss, door = kit_setup.preset_boss(preset)
        if door:
            out["boss_check"] = ("NOT checked, no boss yet: the preset stands Link before the boss door. Walk through it "
                                 "(`script`) and give `boss` (part of its actor name) to have it waited for")
    if boss_life and not boss:
        raise ValueError("boss_life needs `boss` (part of its actor name)")
    if first is not None:
        if first not in tags or len(tags) != 2:
            raise ValueError("first: A or B, in a session of both games")
        if not script or not boss:
            raise ValueError("`first` needs `script` (the way in) and `boss` (part of its actor name)")
    elif then_script or look_away:
        raise ValueError("then_script and look_away go with `first`")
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

    def in_order():
        """The way in, one game after the other: the second starts once the first sees the boss."""
        second = next(x for x in tags if x != first)
        why = play(**{first.lower(): script})
        if why:
            return why
        end = time.monotonic() + min(120.0, float(timeout_s))
        while True:
            try:
                row = finder(s, boss, first)
            except (OSError, ValueError, pc.BridgeError):
                row = None
            if row:
                break
            if time.monotonic() >= end:
                return "game %s, sent in first, has no living actor whose name holds %r; game %s was not sent" % (
                    first, boss, second)
            live.touch(d)
            sleep(0.5)
        out["order"] = [first, second]
        return play(**{second.lower(): (then_script or script) + ("; " + LOOK_AWAY if look_away else "")})
    mark(d)
    steps = []
    if preset:
        steps.append(("preset", run_preset))
    if any(set_up.values()):
        steps.append(("life and place", lambda: settle() or play(**set_up)))
    if first is not None:
        steps.append(("script in order", lambda: settle() or in_order()))
    elif script:
        steps.append(("script", lambda: settle() or play(script=script)))
    if not boss:   # (a boss's own entrance is an event: with `boss` its life is what counts)
        steps.append(("settle", settle))
    for name, step in steps:
        why = step()
        if why:
            return fail(name, why)
        done.append(name)
    if boss:
        lead = tags[0]

        def see():
            """{game: its boss row} and why a game has none."""
            rows, why = {}, []
            for x in tags:
                try:
                    rows[x] = finder(s, boss, x, near=rows.get(lead))
                    if not rows[x]:
                        why.append("game %s has no living actor whose name holds %r" % (x, boss))
                except (OSError, ValueError, pc.BridgeError) as e:
                    rows[x] = None
                    why.append("game %s did not say: %s" % (x, e))
            return rows, "; ".join(why)

        def lives(rows):
            return {x: r["life"] if r else None for x, r in rows.items()}
        rows, why = see()
        end = time.monotonic() + min(60.0, float(timeout_s))
        while why and time.monotonic() < end:
            live.touch(d)
            sleep(1.0)
            rows, why = see()
        if why:
            return fail("boss", why)
        out["boss"] = dict({k: rows[lead].get(k) for k in ("name", "id", "max_life", "dist")}, life=lives(rows),
                           owner={x: r.get("owner") for x, r in rows.items()})
        done.append("boss")
        if boss_life:
            why = settle()   # (an intro still playing takes no damage)
            if why:
                return fail("boss_life", why)
            r = lower(lambda: finder(s, boss, lead), lambda row, n: player_call("p%d" % (live.TAGS.index(lead) + 1), "hit", {
                "actor": row["name"], "id": row["id"], "amount": n, "real": bool(real)}), int(boss_life), sleep)
            out["boss"].update(life={lead: r["life"]}, hits=r["hits"], note="test damage: not a real fight")
            if not r["ok"]:
                return fail("boss_life", r["why"])
            for _ in range(10):   # (the other game gets the hits over the network)
                rows, why = see()
                out["boss"]["life"] = lives(rows)
                if not why and len(set(lives(rows).values())) == 1:
                    break
                live.touch(d)
                sleep(1.0)
            else:
                return fail("boss_life", why or "the games do not agree on the boss's life: %s (%s took the hits)" % (
                    ", ".join("%s %s" % kv for kv in lives(rows).items()), lead))
            done.append("boss_life")
    if shot:
        out["shots"] = shots(d)
        if out["shots"].get("ok") is False:
            return fail("shot", out["shots"]["why"])
        done.append("shot")
    now = look(d)
    gone = ["game %s: %s" % (x, now[x]) for x in tags if str(now.get(x)).startswith("no answer")]
    if gone:
        return dict(now, ok=False, step="look", done=done, why="; ".join(gone), **out)
    return dict(now, ok=True, done=done, **out)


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


def _shot_there(path, sleep=time.sleep):
    """The file is there (a moment after the game's answer at the latest)."""
    for _ in range(0 if path.startswith("no shot") else int(SHOT_S / 0.1)):
        if os.path.isfile(path):
            return True
        sleep(0.1)
    return False


def shots(d, crop=None, zoom=2):
    """{game: its picture's path}; ok False when a game's picture, or the crop asked for, is not there."""
    if crop:
        crop_box(crop, (1280, 720))   # (a wrong crop is said before the games are asked)
    s = live.open_session(d)
    folder = os.path.join(d, "shots")
    os.makedirs(folder, exist_ok=True)
    stamp = int(time.time() * 1000)
    out = at_once({x: (lambda x=x: live.take_shot(s, x, os.path.join(folder, "%s-%d.png" % (x, stamp))))
                   for x in live.session_tags(s)})
    live.touch(d)
    missing = ["game %s: %s" % (x, p if p.startswith("no shot") else "no shot: the game answered, but wrote no file")
               for x, p in sorted(out.items()) if not _shot_there(p)]
    if missing:
        return dict(out, ok=False, why="; ".join(missing))
    return dict(out, **crop_sheet(out, crop, int(zoom), os.path.join(folder, "crop-%d.png" % stamp))) if crop else out


def crop_sheet(paths, crop, zoom, to):
    """The same piece of each picture, enlarged, side by side in one file."""
    try:
        from PIL import Image
    except ImportError:
        return {"ok": False, "why": "no crop: Pillow is not installed (python -m pip install pillow); the shots are there"}
    parts = []
    for x in sorted(paths):
        with Image.open(paths[x]) as im:
            piece = im.convert("RGB").crop(crop_box(crop, im.size))
        parts.append(piece.resize((piece.width * zoom, piece.height * zoom), Image.LANCZOS))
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
    lists = {"pairs": pairs, "only_a": [r["name"] for i, r in enumerate(rows_a) if i not in used_a],
             "only_b": [r["name"] for j, r in enumerate(rows_b) if j not in used_b]}
    out = dict({"matched": len(used_a)}, **{k: v[:LISTED] for k, v in lists.items()})
    left = {k: len(v) - LISTED for k, v in lists.items() if len(v) > LISTED}
    return dict(out, left_out=left) if left else out


def _map(s, x):
    """The game's map from its control pipe; None when it does not say."""
    try:
        b = live.bridge(s, x)
        try:
            return live.snapshot(b).get("map")
        finally:
            b.close()
    except (OSError, TimeoutError, RuntimeError, hookshot.BridgeError):
        return None


def compare(d, names=None, min_m=0.5, client=None, where=_map):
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
    out["maps"] = {x: where(s, x) for x in ("A", "B")}
    if None not in out["maps"].values() and len(set(out["maps"].values())) > 1 and not empty:
        out.update(ok=False, why="the games are on different maps (A %s, B %s): their actors are not the same ones"
                   % (out["maps"]["A"], out["maps"]["B"]))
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
    if cmd == "record" and args.get("action", "start") == "start" and not args.get("path"):
        args["path"] = "%s-%d.rec" % (player, int(time.time() * 1000))   # (else it goes to the player's own folder)
    if cmd in ("record", "play") and args.get("path"):
        if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_. -]*", str(args["path"])):
            raise ValueError("path is a file name only (letters, digits, - _ .): it is kept in the session's recordings folder")
        folder = os.path.join(d, "recordings")   # (its own: a recording never replaces session.json or a log)
        os.makedirs(folder, exist_ok=True)
        args["path"] = os.path.join(folder, args["path"])
    b = bridge or live.bridge(s, player)
    try:
        return b.request(cmd, reply_timeout=float(args.get("timeout") or 20) + 10, **args)
    finally:
        b.close()
        live.touch(d)


def _no_names(line):
    """A log line without the home folder and the user's name: the bridge's log events are raw (the log file's are not)."""
    home = os.path.expanduser("~")
    for h in {home, home.replace("\\", "/"), home.replace("\\", "\\\\")}:
        if len(h) > 1:
            line = re.sub(re.escape(h), "~", line, flags=re.I)
    user = os.path.basename(home)
    return re.sub(r"(?<!\w)%s(?!\w)" % re.escape(user), "<user>", line, flags=re.I) if len(user) > 2 else line


def _tidy(events, flags):
    """The events as `watch` gives them: log lines without names, and with `flags` only the looks where one changed."""
    out, last = [], None
    for e in events:
        if isinstance(e.get("line"), str):
            e = dict(e, line=_no_names(e["line"]))
        if flags and e.get("event") == "game":
            now = (e.get("game") or {}).get("flags")
            if now == last:
                continue
            last, e = now, {"event": "game", "frame": e.get("frame"), "flags": now}
        out.append(e)
    return out


def watch(d, player, events=None, log=None, flags=None, seconds=10.0, max=100, bridge=None, sleep=time.sleep,
          clock=time.monotonic):
    s = live.open_session(d)
    kinds = _words(events) or ["state", "map"]
    if set(kinds) - set(KINDS):
        raise ValueError("events are of %s" % ", ".join(KINDS))
    ask = {}
    if log:
        ask["log"] = log
        kinds.append("log")
    if flags:
        ask.update(flags=_words(flags), every=FLAG_EVERY)
        kinds.append("game")
    ask["events"] = sorted(set(kinds))
    b = bridge or live.bridge(s, player)
    try:
        b.events = collections.deque(maxlen=EVENTS)
        b.request("subscribe", **ask)
        end = clock() + float(seconds)
        while clock() < end and not b.closed:
            live.touch(d)
            sleep(min(1.0, float(seconds)))
        gone = b.closed
        kept = list(b.events)
    finally:
        b.close()   # (the subscription ends with its connection)
    got = _tidy(kept, flags)
    out = {"count": len(got), "events": got[-max:]}
    if len(got) > max:
        out["left_out"] = "the oldest %d%s" % (len(got) - max, " and more" if len(kept) == EVENTS else "")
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
    if name == "wait":
        return wait(d, refuse=refuse, **args)
    return {"brief": brief, "mark": mark, "lines": lines, "shots": shots, "compare": compare,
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
