"""A live two-game play-test session: start the server and both games once, then act and look one step at a time.

The two-game runner (hookshot.py run) plays a whole script blind. This keeps the games open after their boot script
(`run --keep-open`) and lets a tester (a person, or Claude through tools/autotest/mcp_playtest.py) take one step at a
time and see the result before the next: the step's own script lines (hookshot.py's test script format, `;` between
lines), then what each game says now as JSON (the control bridge's `status` snapshot: map, Link's place, facing, life,
event, loading, prompt) and the new co-op log lines since the last look. A checkpoint writes each game's shared flags
(the module's `dump TAG` test command) and a screenshot of each game beside the session;
tools/autotest/desync_check.py compares them.

The games run in real time between steps (the bridge has no frame step): a step's lines are what the game does, and
a long think between steps is time the game goes on (Link stands still, enemies do not). Standard library only.

A session on a test lane (`--lane N`, tools/autotest/lanes.py) uses that lane's game pair, port and control pipes and
holds its lock (laneN.lock) for the whole session, not only the boot. Every session has a watchdog (a process of its
own, `live.py watchdog`, started by `start`): it holds the lane lock under its own pid, and at the session's end (`stop`,
the maximum duration, a tester idle too long, a game that ended, or the watchdog itself stopped by a signal) it quits
both games, kills what did not quit and the server, and lets the lock go. A watchdog killed outright cannot clean up,
but its lock goes stale with it (the lock names its pid), and on Windows its games and server die with it: it holds
them in kill-on-close job objects (hs.KillOnCloseJob, live.Jobs: the server in one, each game in its own; an orphan coop_server once held lane 1's port for 6 h). Each game's save is restored to its baseline before the
boot, as the lane runs do (`--no-restore` keeps whatever the copies hold).

    python -I tools/autotest/live.py start --session DIR [--server coop_server.exe] (--lane N [--only A|B] |
                                           --game-a A --game-b B | --game-a A | --game-b B)
                                           [--boot-a boot.A.txt --boot-b boot.B.txt] [--env K=V ...]
                                           [--max-minutes 30] [--idle-minutes 10] [--lock-wait S] [--no-restore]
    python -I tools/autotest/live.py do --session DIR A "goto 10.0 20.0 0.5 300; press A"
    python -I tools/autotest/live.py state --session DIR [A|B] [--since ID]
    python -I tools/autotest/live.py replay [FILE ...] [--session DIR] [--dry-run]   (run a call log again)
    python -I tools/autotest/live.py shot --session DIR [A|B]
    python -I tools/autotest/live.py checkpoint --session DIR TAG
    python -I tools/autotest/live.py stop --session DIR
"""
import argparse
import copy
import json
import os
import re
import signal
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hookshot  # noqa: E402  (the same folder)
import kit_tools  # noqa: E402
import kit_needs  # noqa: E402
import lanes  # noqa: E402  (the same folder; it brings tools/hookshot/hs.py)
import session_activity  # noqa: E402  (a client of a game's bridge keeps the idle watchdog off)

TAGS = ("A", "B")
PIPE = "coop-live"   # without a lane
PORT = 27593         # without a lane
# Log lines a tester never needs (renderer, GPU, controller and frame-time chatter).
NOISE = re.compile(r"\] (vk:|nvn:|hid:|vi:|vcores:|barrier:|\[debug\])")
MAX_LINES = 80
MAX_MINUTES = 30     # a session's whole length (the lane lock goes stale after 4 h anyway; a slot is shorter)
BACKUP = lanes.LIVE_BACKUP   # --dll: the lane's own module beside it while a session runs (lanes.py swap_in)
IDLE_MINUTES = 10    # no tester command for this long after the boot: the tester is gone (hand-off, crash, pause)
WATCH_EVERY = 5.0    # s between the watchdog's looks
SERVER_PASSWORD = "autotest-pass"   # the session's join password: given to the boot, kept in session.json (runner)
QUIT_WAIT = 15.0     # s a game gets to quit before it is killed
BUILDER_WAIT = 3.0   # s a Longshot 4 builder gets to end after its game before it is ended


def session_file(d):
    return os.path.join(d, "session.json")


def watchdog_file(d):
    return os.path.join(d, "watchdog.json")


def stop_file(d):
    return os.path.join(d, "stop-request")


def active_file(d):
    return os.path.join(d, "active")


def read_json(path, default=None):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


write_json = hookshot.write_json_atomic


class Session(dict):
    """session.json as loaded; `base` is what was read, so save() writes only what this command changed."""
    base = None


def load(d):
    for i in range(20):   # (Windows: another command's replace under way)
        try:
            with open(session_file(d), encoding="utf-8") as f:
                s = Session(json.load(f))
            break
        except PermissionError:
            if i == 19:
                raise
            time.sleep(0.05)
    s.base = copy.deepcopy(dict(s))
    return s


def merged(base, mine, theirs):
    """`theirs` (the file now) with the changes from `base` to `mine` put in; dicts key by key."""
    out = dict(theirs)
    for k in set(base) | set(mine):
        if k not in mine:
            out.pop(k, None)
        elif k not in base or mine[k] != base[k]:
            if isinstance(mine[k], dict) and isinstance(out.get(k), dict):
                out[k] = merged(base.get(k) or {}, mine[k], out[k])
            else:
                out[k] = mine[k]
    return out


def save(d, s):
    """Writes the session under its lock. A command holds its loaded copy for a long time, so what another command
    wrote since (a game planned down, the other game's offset) is kept."""
    with hookshot.json_lock(d):
        base = getattr(s, "base", None)
        now = read_json(session_file(d)) if base is not None else None
        write_json(session_file(d), merged(base, s, now) if now is not None else s)
    if base is not None:
        s.base = copy.deepcopy(dict(s))


def lock_owner(d):
    return "live.py session %s" % d


def touch(d):
    """A tester command was given now (the watchdog's idle clock)."""
    with open(active_file(d), "a", encoding="utf-8"):
        pass
    os.utime(active_file(d), None)


def activity(d, s):
    try:
        return os.path.getmtime(active_file(d))
    except OSError:
        return s.get("started", 0)


def game_pids(d):
    """({tag: pid}, server pid) from the runner's pids.json (hookshot.py run --keep-open)."""
    p = read_json(os.path.join(d, "pids.json"), {}) or {}
    return {x: int(v) for x, v in (p.get("games") or {}).items() if v}, (int(p["server"]) if p.get("server") else None)


def ended(d):
    """Why the session ended ('' while it runs)."""
    return (read_json(watchdog_file(d), {}) or {}).get("ended") or ""


def open_session(d):
    """The session for a tester command: refused once it ended (the games are closed and the lane is free)."""
    s = load(d)
    why = ended(d)
    if why:
        raise SystemExit("the session ended (%s): start a new one" % why)
    if os.path.exists(stop_file(d)):
        # (fix-v420-relaunch-boot-stuck-0144: watchdog.json says 'ended' only once its close is over; a relaunch let in
        # meanwhile started a game at the bridge name the close was still quitting, and that game quit at once)
        raise SystemExit("the session is closing (stop asked): start a new one")
    touch(d)
    return s


def resolve(a):
    """({tag: game folder}, port, pipe): the lane's (tools/autotest/lanes.py) unless given. One game alone: only
    --game-a or only --game-b, or --only A / B (a lane's one game); the other game is not started or touched."""
    only = getattr(a, "only", None)
    if a.lane:
        L = lanes.lane(a.lane)
        games, port, pipe = {"A": a.game_a or L["a"], "B": a.game_b or L["b"]}, a.port or L["port"], L["pipe"]
    else:
        if not (a.game_a or a.game_b):
            raise SystemExit("--game-a and/or --game-b (or --lane N)")
        games, port, pipe = {x: g for x, g in (("A", a.game_a), ("B", a.game_b)) if g}, a.port or PORT, PIPE
    if only:
        if only not in games:
            raise SystemExit("--only %s: no game %s given" % (only, only))
        games = {only: games[only]}
    return games, port, pipe


def session_tags(s):
    """The games the session started, A before B (one alone, or both)."""
    return [x for x in TAGS if x in (s.get("games") or {})]


# The boot of a `start` given none (no --boot-a, --boot-b or --load): each game past the title, a child at Kakariko's
# well (the scripts take the title themselves, so no load script).
DEFAULT_BOOT = {x: os.path.join(os.path.dirname(os.path.abspath(__file__)), "scenarios", "live-kakariko-child.%s.txt" % x)
                for x in ("A", "B")}


def boot_scripts(a):
    """(boot A, boot B, no_load) of a start: the given ones, or Kakariko as a child when none was given."""
    if not (a.boot_a or a.boot_b or a.load):
        return DEFAULT_BOOT["A"], DEFAULT_BOOT["B"], True
    return a.boot_a, a.boot_b, a.no_load


def kept_switches(a):
    """What the boot's A script gives the session beyond its own arguments, kept for the relaunch and `server start`
    (a later start of a game or the server is the same session, with the same switches): ([K=V of its `#! switches`
    header, both games], [coop_server arguments of its `#! server` header]). hookshot.py run reads the header only for
    the A script it is given, so a `relaunch` of a game without it, or a `server start` after a `server stop`, lost
    them (mcp-tools-plan 2.4: a relaunched game ran with its cheats off)."""
    boot_a = boot_scripts(a)[0]
    switches = ["%s=%s" % kv for kv in hookshot.header_switches(boot_a)] if boot_a else []
    return switches, (hookshot.header_server_args(boot_a) if a.server else [])


def bridge_keys(s):
    """The bridges of the session's games (the control pipe, the play-test port): a client of one counts as a tester
    command for the idle watchdog (session_activity.py)."""
    keys = []
    for g in (s.get("games") or {}).values():
        keys.append(session_activity.pipe_key(g["pipe"]))
        if g.get("playtest_port"):
            keys.append(session_activity.port_key(g["playtest_port"]))
    return keys


def runner_argv(a, games, port, pipe, d):
    """hookshot.py run's arguments for the boot. No --lane: the watchdog holds the lane lock for the whole session (the
    runner would let it go when the boot ends, with the games still open). No --server: the games use their coop.ini
    (a game alone needs none)."""
    argv = ["run"]
    for x in TAGS:
        if x in games:
            argv += ["--game-%s" % x.lower(), games[x]]
    if list(games) == ["B"]:
        argv += ["--only", "B"]   # (hookshot.py run takes game B alone only when told so)
    if a.server:
        argv += ["--server", a.server]
    if getattr(a, "host_in_game", False):
        argv.append("--host-in-game")   # (hookshot.py run refuses it with --server, and without --script-b)
        if getattr(a, "b_joins_in_game", False):
            argv.append("--b-joins-in-game")   # (B co-op off at its start: it joins from its own page, live.py join)
    if getattr(a, "allow_unlinked", False):
        argv.append("--allow-unlinked")
    argv += ["--port", str(port), "--out", d, "--name", "live", "--pipe", pipe, "--keep-open", "--every", "0",
             "--password", SERVER_PASSWORD, "--scenario-timeout", str(a.boot_timeout)]
    if a.no_restore:
        argv.append("--no-restore")
    boot_a, boot_b, no_load = boot_scripts(a)
    if boot_a and "A" in games:
        argv += ["--script-a", boot_a]
    if boot_b and "B" in games:
        argv += ["--script-b", boot_b]
    if no_load:
        argv.append("--no-load")
    elif a.load:
        argv += ["--load", a.load]
    if getattr(a, "playtest", False):
        argv += ["--playtest-ports", str(playtest_base(a.lane))]
    for kv in a.env:
        argv += ["--env", kv]
    if getattr(a, "display", None):
        argv += ["--display", a.display]
    return argv


def playtest_base(lane):
    """The play-test bridge's port base: game A (p1) listens on base + 1, B (p2) on base + 2
    (tools/autotest/playtest_client.py port_for: 5000 + N, or 5000 + 10*L + N on lane L)."""
    return 5000 + 10 * int(lane or 0)


def spawn_watchdog(d):
    # It must outlive the shell that started it, and it must not make a window flash. DETACHED_PROCESS has no console, so
    # every console program the watchdog (or lanes.running_in, tasklist, git ...) starts gets a NEW visible console
    # window: a chain of flashing windows through a run. CREATE_NO_WINDOW gives it a hidden console its children share;
    # CREATE_NEW_PROCESS_GROUP keeps the shell's Ctrl+C away from it, and with its own console the shell's closing does
    # not end it.
    kw = ({"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP | lanes.hs.CREATE_NO_WINDOW}
          if os.name == "nt" else {"start_new_session": True})
    with open(os.path.join(d, "watchdog.txt"), "ab") as log:
        return subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__), "watchdog", "--session", d],
                                stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, close_fds=True, **kw)


def wait_lock(d, proc, timeout, clock=time.monotonic, sleep=time.sleep):
    """The watchdog's word on the lock: 'held', 'none' (no lane), or why it could not start."""
    end = clock() + timeout
    while clock() < end:
        w = read_json(watchdog_file(d), {}) or {}
        if w.get("ended"):
            return w["ended"]
        if w.get("lock") in ("held", "none"):
            return w["lock"]
        if proc.poll() is not None:
            return "the watchdog ended (exit %s, see watchdog.txt)" % proc.returncode
        sleep(0.2)
    return "the watchdog did not answer in %d s" % timeout


def ends_text(max_minutes, idle_minutes):
    """What the answer to `start` says about when the session ends on its own (0 = no limit)."""
    parts = []
    if max_minutes:
        parts.append("after %d min" % max_minutes)
    if idle_minutes:
        parts.append("%d min without a command" % idle_minutes)
    return (", or ".join(parts) if parts else "never by itself") + " (live.py stop, or a game that ended)"


def check_runner(a, games, port, pipe, d):
    """The exact hookshot.py run arguments this start boots with, checked by the runner's own parser and checks plus a
    parse of its scripts (run --check-args): (argv, None) when they would work, else (argv, why). Starts nothing."""
    import contextlib
    import io
    argv = runner_argv(a, games, port, pipe, d)
    buf = io.StringIO()
    try:
        with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(buf):
            code = hookshot.main(argv + ["--check-args"])
    except SystemExit as e:
        code = e.code if isinstance(e.code, int) else 2
    if code == 0:
        return argv, None
    return argv, "hookshot.py run refuses the boot's arguments (exit %s): %s" % (code, " ".join(buf.getvalue().split())[-400:])


def dry_run(a):
    """start --dry-run: check_runner only (no game, server, watchdog, lock or session file). The in-game tests'
    --lane-check-only runs it, so a boot command that cannot work is a SETUP-FAIL before any run."""
    games, port, pipe = resolve(a)
    argv, why = check_runner(a, games, port, pipe, os.path.abspath(a.session))
    why = pack_setup_fail(a, games) or why
    out = {"ok": why is None, "dry_run": True, "lane": a.lane, "runner": argv}
    if why:
        out["error"] = why
    return out


def pack_setup_fail(a, games):
    """tooling-live-kit-reach-0145 (ingame-proofs-0144-18: B 'no Pa_FormSlot_04..06 (an older pack?)' in a pair that
    should be identical): the two homes' puppet packs differ -> 'SETUP-FAIL: ...' before any game starts (kit_pack.py);
    None when they match, with one game, or with --allow-pack-diff (a deliberate older guest)."""
    if len(games) != 2 or getattr(a, "allow_pack_diff", False):
        return None
    import kit_pack
    why = kit_pack.problem(games.get("A"), games.get("B"))
    return "SETUP-FAIL: " + why if why else None


def start(a):
    if getattr(a, "dry_run", False):
        return dry_run(a)
    if getattr(a, "dll", None) and not a.lane:
        raise SystemExit("--dll needs --lane (it swaps a lane's own module for the session)")
    d = os.path.abspath(a.session)
    os.makedirs(d, exist_ok=True)
    w = read_json(watchdog_file(d), {}) or {}
    if w.get("pid") and not w.get("ended") and lanes.hs.pid_alive(int(w["pid"])):
        raise SystemExit("a session is still open in %s: stop it first" % d)
    games, port, pipe = resolve(a)
    if getattr(a, "dll", None) and len(games) == 1:
        raise SystemExit("--dll swaps the module of both games of the lane: not with one game alone")
    why = pack_setup_fail(a, games)
    if not why:
        _, why = check_runner(a, games, port, pipe, d)     # (before the watchdog and the lane lock: a refusal leaves none)
    if why:
        return {"ok": False, "session": d, "lane": a.lane, "lock": "not taken", "error": why}
    for f in (watchdog_file(d), stop_file(d), os.path.join(d, "pids.json")):
        try:
            os.remove(f)
        except OSError:
            pass
    switches, server_args = kept_switches(a)   # (after check_runner: the scripts are there and parse)
    s = {"started": time.time(), "dir": d, "lane": a.lane, "port": port, "booted": False, "restore": not a.no_restore,
         "max_s": int(a.max_minutes * 60), "idle_s": int(a.idle_minutes * 60), "lock_wait": a.lock_wait,
         "games": {}, "offsets": {}, "planned": {},
         "runner": {"game_a": games.get("A") and os.path.abspath(games["A"]),
                    "game_b": games.get("B") and os.path.abspath(games["B"]), "port": port, "pipe": pipe,
                    "server": a.server and os.path.abspath(a.server), "env": switches + list(a.env),
                    "server_args": server_args,
                    "host_in_game": bool(getattr(a, "host_in_game", False)),
                    "b_joins_in_game": bool(getattr(a, "b_joins_in_game", False)),
                    "display": getattr(a, "display", None), "boot_timeout": a.boot_timeout, "password": SERVER_PASSWORD,
                    "playtest": playtest_base(a.lane) if getattr(a, "playtest", False) else 0}}
    if a.lane and len(games) == 1:
        s["game_lock"] = next(iter(games))   # one game of the lane: its own lock, the other game stays free
    for x, g in games.items():
        i = TAGS.index(x)   # (B alone keeps B's pipe and port: another worker may drive A)
        s["games"][x] = {"folder": os.path.abspath(g), "pipe": "%s-%s" % (pipe, x),
                         "commands": os.path.join(d, "commands-%s.txt" % x),
                         "log": os.path.join(d, "game-out-%s.txt" % x)}
        if getattr(a, "playtest", False):
            s["games"][x]["playtest_port"] = playtest_base(a.lane) + i + 1
    save(d, s)
    touch(d)
    lock = wait_lock(d, spawn_watchdog(d), a.lock_wait + 30)
    if lock not in ("held", "none"):
        return {"ok": False, "session": d, "lane": a.lane, "error": lock}
    if getattr(a, "dll", None):
        try:
            install_dll(s, a.dll)
            save(d, s)
        except (lanes.Fail, OSError) as e:
            save(d, s)
            out = {"ok": False, "session": d, "lane": a.lane, "error": "--dll: %s" % e}
            out["stop"] = stop(argparse.Namespace(session=d))
            return out
    try:
        import contextlib
        with contextlib.redirect_stdout(sys.stderr):      # (the runner's boot lines: stdout is the ONE JSON answer)
            code = hookshot.main(runner_argv(a, games, port, pipe, d))
    except SystemExit as e:      # (the runner's own argument check: the watchdog holds the lane lock by now)
        return {"ok": False, "session": d, "lane": a.lane, "lock": lock,
                "error": "hookshot.py run refused its arguments (exit %s): the session is closed" % e.code,
                "stop": stop(argparse.Namespace(session=d))}
    s = load(d)
    for x in session_tags(s):
        log = s["games"][x]["log"]
        s["offsets"][x] = os.path.getsize(log) if os.path.exists(log) else 0
    s["booted"] = True
    save(d, s)
    session_activity.register(bridge_keys(s), d)
    touch(d)
    out = {"ok": code == 0, "session": d, "lane": a.lane, "lock": lock, "port": port,
           "boot": "played" if code == 0 else "FAILED (see steps.txt): the session is closed",
           "ends": ends_text(a.max_minutes, a.idle_minutes)}
    if getattr(a, "playtest", False):
        out["playtest"] = {"p%d" % (TAGS.index(x) + 1): s["games"][x]["playtest_port"] for x in session_tags(s)}
    if code != 0:
        out["stop"] = stop(argparse.Namespace(session=d))
    return out


def bridge(s, x, timeout=15):
    return hookshot.Bridge.connect(s["games"][x]["pipe"], timeout=timeout)


def attached_lacks(x, what, option):
    """The error for a file an attached session was not given."""
    return SystemExit("this session was attached without game %s's %s: attach again, in a new folder, with --%s-%s FILE"
                      % (x, what, option, x.lower()))


def new_lines(d, s, x, match=None):
    """The game's co-op log lines since the last look (noise left out), at most MAX_LINES (the newest).
    With `match` (a text), only the lines holding it, the OLDEST MAX_LINES of them; the cursor given moves past the lines
    looked at only when all their matches were returned (more than MAX_LINES: it stops after the last one returned, so
    no match is lost). The caller keeps this cursor apart from the plain one: the lines a match left out are still there
    for a plain look."""
    path = s["games"][x]["log"]
    if not path:
        return []   # (live.py attach without a log)
    if match:
        return _new_matching(path, s, x, match)
    try:
        with open(path, "rb") as f:
            f.seek(s["offsets"].get(x, 0))
            data = f.read()
            s["offsets"][x] = f.tell()
    except OSError:
        return []
    lines = [ln for ln in data.decode("utf-8", "replace").splitlines() if "coop:" in ln and not NOISE.search(ln)]
    lines = [re.sub(r"^\[hos [^\]]*\] ", "", ln) for ln in lines]
    if len(lines) > MAX_LINES:
        lines = ["(%d older lines left out)" % (len(lines) - MAX_LINES)] + lines[-MAX_LINES:]
    return lines


def _new_matching(path, s, x, match):
    try:
        with open(path, "rb") as f:
            start = s["offsets"].get(x, 0)
            f.seek(start)
            data = f.read()
    except OSError:
        return []
    out, end, pos, capped = [], start, 0, False
    for raw in data.splitlines(keepends=True):
        if not raw.endswith(b"\n"):
            break   # a half-written last line: left for the next look
        pos += len(raw)
        ln = raw.decode("utf-8", "replace").rstrip("\r\n")
        if "coop:" in ln and not NOISE.search(ln) and match in ln:
            out.append(re.sub(r"^\[hos [^\]]*\] ", "", ln))
            if len(out) >= MAX_LINES:
                end, capped = start + pos, True
                break
    if not capped:
        end = start + pos   # every complete line was looked at, and every match is in `out`
    s["offsets"][x] = end
    return out


def snapshot(b):
    r = b.request("status", reply_timeout=10.0)
    g = r.get("game") or {}
    out = {"frame": r.get("frame"), "state": r.get("state"), "map": r.get("map")}
    for k in ("pos", "facing", "camera", "life", "max_life", "rupees", "age", "event", "loading", "prompt"):
        if k in g:
            out[k] = g[k]
    # what is up over the game: a shot never shows a mod's window (co-op's pages on Longshot v4), these say it is there
    over = r.get("overlays") or {}
    if over.get("ui_focus") or over.get("menu_open"):
        out["overlays"] = {k: over.get(k) for k in ("menu_open", "ui_focus", "focus")}
    return out


def menu_of(port, client=None):
    """What co-op's menus show in a game started with the play-test bridge (docs/playtest.md "menu"): {"menu": ...}, or
    {"menu_error": why}. A bridge shot leaves out Longshot's overlays (the co-op pages), so this is how they are read.
    The game is not held for it (one `state` on a connection of its own)."""
    import playtest_client
    c = client or playtest_client.Client(port, timeout=5.0, hold=False)
    try:
        g = playtest_client.game_of(c.request("state"))
        return {"menu": g["menu"]} if "menu" in g else {"menu_error": "the bridge's state has no menu (an older module?)"}
    except Exception as e:  # (a game without the bridge, or busy: said, the look still comes back)
        return {"menu_error": "%s: %s" % (e.__class__.__name__, e)}
    finally:
        c.close()


def look(d, s, x):
    b = bridge(s, x)
    try:
        st = snapshot(b)
    finally:
        b.close()
    port = s["games"][x].get("playtest_port")
    if port:
        st.update(menu_of(port))
    if (s.get("solo") or {}).get(x):
        st["coop"] = "off (relaunch --solo)"
    st["log"] = new_lines(d, s, x)
    return st


def state(a):
    d = os.path.abspath(a.session)
    s = open_session(d)
    if a.player and a.player not in session_tags(s):
        return {"error": "game %s is not in this session (it has %s)" % (a.player, " and ".join(session_tags(s)))}
    out = {x: look(d, s, x) for x in ([a.player] if a.player else session_tags(s))}
    save(d, s)
    # every look gets a `state_id`; with `since` (an earlier look's id) only what changed comes back (the new log lines
    # are new since the last look already, so they are always whole)
    return kit_tools.StateHistory(os.path.join(d, "state-history.json")).reply(out, getattr(a, "since", None))


def older_module(s, x, script):
    """Why game x cannot run this script: a line its module is too old to know (kit_needs); None when it can, or when
    no line needs a newer one."""
    needs, port = kit_needs.script_needs(script), s["games"][x].get("playtest_port")
    if not needs or not port:
        return None
    c = playtest_client.Client(port, timeout=5.0, hold=False)
    try:
        kit_needs.refuse_older(c, needs, "this script")
    except ValueError as e:
        return str(e)
    finally:
        c.close()


def do(a):
    d = os.path.abspath(a.session)
    s = open_session(d)
    x = a.player
    text = "\n".join(part.strip() for part in a.script.split(";") if part.strip()) + "\n"
    try:
        steps = hookshot.parse(text)
    except hookshot.ScriptError as e:   # (a warp to a scene the module would refuse: nothing is sent)
        return {"error": "ScriptError: %s" % e}
    if x not in session_tags(s):
        return {"error": "game %s is not in this session (it has %s)" % (x, " and ".join(session_tags(s)))}
    if not s["games"][x]["commands"] and any(st.kind in hookshot.MODULE_ONLY for st in steps):
        raise attached_lacks(x, "commands file", "commands")
    why = older_module(s, x, a.script)
    if why:
        return {"error": why}
    b = bridge(s, x)
    err = None
    try:
        p = hookshot.Player(b, hookshot.Log(os.path.join(d, "player-%s.txt" % x)),
                            connect=lambda: bridge(s, x), commands=s["games"][x]["commands"])
        p.play(steps)
    except Exception as e:  # (a step the game refused: said, and the look still comes back)
        err = "%s: %s" % (e.__class__.__name__, e)
    finally:
        b.close()
    touch(d)   # (a long step is not idle time)
    out = {x: look(d, s, x)}
    if err:
        out["error"] = err
    save(d, s)
    return out


def attach(a, connect=None):
    """session.json for games live.py did not start, so the session tools reach them. It starts, stops and watches
    nothing: no watchdog, no server, no relaunch."""
    d = os.path.abspath(a.session)
    if os.path.exists(session_file(d)):
        raise SystemExit("%s already holds a session: give a new folder" % d)
    games = {}
    for x in TAGS:
        k = x.lower()
        pipe = getattr(a, "pipe_" + k)
        files = {n: getattr(a, "%s_%s" % (n, k)) for n in ("commands", "log")}
        if not pipe:
            if any(files.values()) or getattr(a, "port_" + k):
                raise SystemExit("game %s: --port-%s, --log-%s and --commands-%s need its --pipe-%s" % (x, k, k, k, k))
            continue
        if files["log"] and not os.path.isfile(files["log"]):
            raise SystemExit("--log-%s: no such file" % k)
        if files["commands"] and not os.path.isdir(os.path.dirname(os.path.abspath(files["commands"]))):
            raise SystemExit("--commands-%s: its folder is not there" % k)
        try:
            (connect or hookshot.Bridge.connect)(pipe, timeout=5.0).close()
        except OSError as e:
            raise SystemExit("--pipe-%s: no game answers there (%s)" % (k, e))
        games[x] = dict({n: os.path.abspath(f) if f else None for n, f in files.items()}, pipe=pipe,
                        playtest_port=getattr(a, "port_" + k))
    if not games:
        raise SystemExit("give --pipe-a and/or --pipe-b (the game's HOS_CONTROL name)")
    os.makedirs(d, exist_ok=True)
    write_json(session_file(d), {"games": games, "offsets": {}, "started": time.time(), "attached": True})
    return {"attached": games}


def take_shot(s, x, path):
    """A screenshot of game x at path: the path, or why there is none."""
    b = bridge(s, x)
    try:
        b.request("shot", reply_timeout=30.0, path=path, timeout=20)
        return path
    except Exception as e:
        return "no shot: %s" % e
    finally:
        b.close()


def shot(a):
    d = os.path.abspath(a.session)
    s = open_session(d)
    os.makedirs(os.path.join(d, "shots"), exist_ok=True)
    return {x: take_shot(s, x, os.path.join(d, "shots", "%s-%d.png" % (x, int(time.time() * 1000))))
            for x in ([a.player] if a.player else session_tags(s))}


def checkpoint(a):
    d = os.path.abspath(a.session)
    if not re.fullmatch(r"[A-Za-z0-9_-]+", a.tag):
        raise SystemExit("a tag is letters, digits, - and _")
    s = open_session(d)
    for x in session_tags(s):
        if not s["games"][x]["commands"]:
            raise attached_lacks(x, "commands file", "commands")
    cps = os.path.join(d, "checkpoints")
    os.makedirs(cps, exist_ok=True)
    out = {"tag": a.tag}
    for x in session_tags(s):
        dump = s["games"][x]["commands"] + ".dump-%s.json" % a.tag
        try:
            os.remove(dump)
        except OSError:
            pass
    for x in session_tags(s):
        b = bridge(s, x)
        try:
            p = hookshot.Player(b, hookshot.Log(os.path.join(d, "player-%s.txt" % x)),
                                commands=s["games"][x]["commands"])
            p.play(hookshot.parse("dump %s\n" % a.tag))
            out[x] = {"status": snapshot(b)}
        finally:
            b.close()
    for x in session_tags(s):   # (the picture proves what the flags say: owner rule, no PASS from data alone)
        got = take_shot(s, x, os.path.join(cps, "%s-%s.png" % (a.tag, x)))
        out[x]["shot" if not got.startswith("no shot") else "shot_error"] = got
    for x in session_tags(s):
        dump = s["games"][x]["commands"] + ".dump-%s.json" % a.tag
        deadline = time.monotonic() + 10
        while not os.path.exists(dump) and time.monotonic() < deadline:
            time.sleep(0.1)
        try:
            with open(dump, encoding="utf-8") as f:
                out[x]["flags"] = json.load(f).get("flags", {})
        except (OSError, ValueError) as e:
            out[x]["flags"] = None
            out[x]["error"] = "no dump: %s" % e
    with open(os.path.join(cps, "%s.json" % a.tag), "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1)
    save(d, s)
    return {"tag": a.tag, **{x: {"map": out[x]["status"].get("map"), "flags": len(out[x]["flags"] or {}),
                                 "shot": out[x].get("shot") or out[x].get("shot_error")} for x in session_tags(s)}}


# --- the watchdog ------------------------------------------------------------------------------------------------

QUIT_CONNECT_S = 2.0   # a live game's pipe exists already (Longshot 4.1: control on; 4.2: from the builder's start)
ATTACHED = "this session was attached (live.py attach): "   # its games are another run's
STILL_BOOTING = "the session is still booting (live.py start has not answered): wait for it"


def quit_game(s, x):
    """Asks game x to quit. Callers check its pid is alive first: a quit asked by NAME retried the open, and on Longshot
    4.2.0 (the builder listens at the name from its first moment) it reached the NEXT game started there (relaunch)."""
    b = bridge(s, x, timeout=QUIT_CONNECT_S)
    try:
        b.request("quit", reply_timeout=10.0, check=False)
    finally:
        b.close()


def kill(pid):
    try:
        os.kill(pid, signal.SIGTERM)   # (Windows: TerminateProcess)
    except OSError:
        pass


def release_lock(n, owner, game=None):
    return lanes.hs.lock_release(lanes.hs.main_root(lanes.REPO), lanes.lock_name(n, game), owner, say=lambda *_: None)


# --- a game or the server closed and started again inside one session (quit, server, relaunch) ----------------------
# A planned exit is a step of the test, not the session's end: `planned` in session.json names what is down on purpose,
# and the watchdog's "game X ended" leaves those out. `relaunch` starts the game again through the runner (hookshot.py
# run --only X, into this session's folder: its pid is added to pids.json) with the session's own switches and ports.

def write_pids(d, games=None, server=False):
    """pids.json with these games' pids replaced (a pid of None: down) and, unless False, the server's."""
    with hookshot.json_lock(d):
        p = read_json(os.path.join(d, "pids.json"), {}) or {}
        g = dict(p.get("games") or {})
        for x, pid in (games or {}).items():
            g[x] = pid
        p["games"] = g
        if server is not False:
            p["server"] = server
        write_json(os.path.join(d, "pids.json"), p)


def end_builder(d, x, killer=None, started=None, wait=BUILDER_WAIT, clock=time.monotonic, sleep=time.sleep):
    """A Longshot 4 game's builder (Longshot.exe) stays after its game and blocks a relaunch: ends the one this session
    started for game x. It is known by its pid AND start time (pids.json "builders"), so no other Longshot is touched.
    Returns what was done, or None (no builder of ours runs)."""
    b = ((read_json(os.path.join(d, "pids.json"), {}) or {}).get("builders") or {}).get(x)
    started = started or lanes.hs.pid_started
    if not b or b[1] is None or started(b[0]) != b[1]:
        return None
    end = clock() + wait   # (it may end by itself right after its game)
    while clock() < end:
        sleep(0.5)
        if started(b[0]) != b[1]:
            return None
    (killer or kill)(b[0])
    return "builder %d ended" % b[0]


def plan(d, what, why):
    """Marks `what` (A, B or server) as down on purpose (why) or, with why None, as back."""
    s = load(d)
    planned = s.setdefault("planned", {})
    if why:
        planned[what] = why
    else:
        planned.pop(what, None)
    save(d, s)
    return s


def quit_attached(d, a, quit, wait, clock, sleep, gone=None):
    """An attached session has no process id: the game is asked to quit over its control pipe, and is closed once
    nothing answers there. It cannot be killed or started again from here."""
    if a.kill:
        return {"error": ATTACHED + "it has no process to kill (quit_game without `kill` asks the game to close)"}
    s = load(d)
    if a.player not in s["games"]:
        return {"error": "game %s is not in this session" % a.player}
    try:
        quit(s, a.player)
    except Exception as e:
        return {"error": "quit not reached (%s): close the game where it was started" % e}
    gone = gone or pipe_gone
    end = clock() + wait
    while not gone(s, a.player):
        if clock() >= end:
            return {"error": "quit asked, but the game still answers after %d s: close it where it was started" % wait}
        sleep(0.5)
    plan(d, a.player, "quit")
    return {"player": a.player, "how": "asked to quit, and it closed (attached session: start it again where it was started, not with `relaunch`)"}


def pipe_gone(s, x):
    try:
        bridge(s, x, timeout=1.0).close()
        return False
    except OSError:
        return True


def quit_one(a, alive=None, quit=None, killer=None, wait=QUIT_WAIT, clock=time.monotonic, sleep=time.sleep):
    """Closes one game in the middle of a session (asked to quit, or `--kill`ed as a crash would end it)."""
    alive = alive or lanes.hs.pid_alive
    quit, killer = quit or quit_game, killer or kill
    d = os.path.abspath(a.session)
    if open_session(d).get("attached"):
        return quit_attached(d, a, quit, wait, clock, sleep)
    if open_session(d).get("booted") is False:   # (a quit now fails start's boot script and closes the session)
        return {"error": STILL_BOOTING}
    if a.player not in session_tags(load(d)):
        return {"error": "game %s is not in this session" % a.player}
    s = plan(d, a.player, "killed" if a.kill else "quit")
    pid = game_pids(d)[0].get(a.player)
    if not pid or not alive(pid):
        ended_b = end_builder(d, a.player, killer)
        remember_dead(d, a.player, pid)
        write_pids(d, {a.player: None})
        return {"player": a.player, "pid": pid, "how": "was not running" + (", " + ended_b if ended_b else "")}
    how = "killed"
    if a.kill:
        killer(pid)
    else:
        try:
            quit(s, a.player)
            how = "quit asked"
        except Exception as e:
            how = "quit not reached (%s)" % e
    end = clock() + wait
    while alive(pid) and clock() < end:
        sleep(0.5)
    if alive(pid):
        killer(pid)
        how += ", killed after %d s" % wait
    ended_b = end_builder(d, a.player, killer)
    if ended_b:
        how += ", " + ended_b
    remember_dead(d, a.player, pid)
    write_pids(d, {a.player: None})
    touch(d)
    return {"player": a.player, "pid": pid, "how": how}


def remember_dead(d, x, pid):
    """The pid of game x that quit, was killed or crashed (session.json dead_pids): relaunch closes its crash
    watcher's dialog (kit_crash.py), which pids.json no longer names once the game is written down as gone."""
    if not pid:
        return
    s = load(d)
    s.setdefault("dead_pids", {})[x] = int(pid)
    save(d, s)


def server_cmd(a, alive=None, killer=None, popen=None, sleep=time.sleep, holder=None):
    """Stops the session's server, or starts it again (same exe, port and password as the boot's). `start` adds the
    session's own server arguments (runner `server_args`, when its start kept any) and then this call's --server-arg
    ones (this start only; e.g. row 251's --same-network-open --bind <LAN IP>): a later start without them puts the
    session's own server back."""
    alive = alive or lanes.hs.pid_alive
    killer = killer or kill
    d = os.path.abspath(a.session)
    s = open_session(d)
    r = s.get("runner")
    if not r:
        raise SystemExit("this session was started by an older live.py: no server settings kept" if not s.get("attached") else
                         ATTACHED + "it has no server of its own")
    pid = game_pids(d)[1]
    if a.action == "stop":
        plan(d, "server", "stopped")
        if pid and alive(pid):
            killer(pid)
        write_pids(d, server=None)
        return {"server": "stopped", "pid": pid}
    if not r.get("server"):
        return {"error": "this session started no server (the games use their coop.ini)"}
    if pid and alive(pid):
        return {"error": "the server still runs (pid %d): live.py server stop first" % pid}
    n = len([f for f in os.listdir(d) if f.startswith("server-out")])
    # (the boot's checks, hookshot.py server_port_free/server_alive: a held port or a server that exited at once is
    # an error here, never a "started" whose games join another session's server; real starts only, or a given holder)
    holder = holder or (None if popen else lanes.hs.udp_port_holder)
    with open(os.path.join(d, "server-out-%d.txt" % n), "w") as so:
        env = dict(os.environ, OOT_COOP_TEST_PASSWORD=r.get("password", SERVER_PASSWORD))   # (in the environment, never on the command line)
        extra = list(r.get("server_args") or []) + list(getattr(a, "server_arg", None) or [])
        sargs = lanes.hs.server_bind([r["server"], "--port", str(r["port"]), "--password-env",
                                      "OOT_COOP_TEST_PASSWORD"] + extra)
        if holder:
            try:
                hookshot.server_port_free(int(r["port"]), sargs, holder=holder)
            except RuntimeError as e:
                return {"error": str(e)}
        proc = (popen or lanes.hs.popen_quiet)(sargs, stdout=so, stderr=subprocess.STDOUT, env=env)
    write_pids(d, server=proc.pid)
    plan(d, "server", None)
    if holder and hasattr(proc, "poll"):
        hookshot.server_settle(proc, int(r["port"]), sargs, holder=holder, sleep=sleep)
        try:
            hookshot.server_alive(proc, so.name, int(r["port"]), sargs, holder=holder)
        except RuntimeError as e:
            write_pids(d, server=None)
            return {"error": str(e)}
    return {"server": "started", "pid": proc.pid, "port": r["port"], "args": extra,
            "out": os.path.basename(so.name)}


CLIENT_NAME = re.compile(r"^[A-Za-z0-9_-]{1,12}$")
CLIENT_MAX = 4   # third players in one session at most (16 players in a game, two of them the games)


def client_exe(r, given=None):
    """coop_test (the headless co-op client, tools/coop_test) for a third player: the one given, else the one built beside
    the session's server (build/server/coop_server -> build/tools/coop_test/coop_test): one build folder, so the
    firewall rule that lets its server through is the one that lets this one connect. None when there is none."""
    exe = "coop_test.exe" if lanes.hs.WINDOWS else "coop_test"
    cands = [given] if given else []
    if r.get("server"):
        cands.append(os.path.join(os.path.dirname(os.path.dirname(r["server"])), "tools", "coop_test", exe))
    return next((os.path.abspath(c) for c in cands if c and os.path.isfile(c)), None)


def write_clients(d, clients, images=None):
    """pids.json's third players: {name: pid} (a pid of None: gone) and {name: exe} for the watchdog's job."""
    with hookshot.json_lock(d):
        p = read_json(os.path.join(d, "pids.json"), {}) or {}
        c, im = dict(p.get("clients") or {}), dict(p.get("client_images") or {})
        for n, pid in clients.items():
            if pid:
                c[n] = pid
                im[n] = (images or {}).get(n) or im.get(n)
            else:
                c.pop(n, None)
                im.pop(n, None)
        p["clients"], p["client_images"] = c, im
        write_json(os.path.join(d, "pids.json"), p)


def client_pids(d):
    return {n: int(v) for n, v in ((read_json(os.path.join(d, "pids.json"), {}) or {}).get("clients") or {}).items() if v}


def client_cmd(a, alive=None, killer=None, popen=None, sleep=time.sleep):
    """A third player (or more): `start` runs a coop_test client that joins the session's server with the session's own
    join password, as a player named --name (default p3) who stands where a new player starts and sends its
    presence; `stop` ends it (the server sees the player leave). Stop and start again in the middle of a fight to leave
    and join. The two games stay the only ones with a bridge: a client has no game, only the traffic of a player. Not
    in a session with no server (--host-in-game: the games host themselves). A session's end ends the clients."""
    alive = alive or lanes.hs.pid_alive
    killer = killer or kill
    d = os.path.abspath(a.session)
    s = open_session(d)
    r = s.get("runner")
    if not r:
        raise SystemExit("this session was started by an older live.py: no server settings kept" if not s.get("attached") else
                         ATTACHED + "it has no server of its own")
    name = a.name
    if not CLIENT_NAME.match(name):
        return {"error": "client name %r: 1 to 12 letters, digits, - or _" % name}
    pid = client_pids(d).get(name)
    if a.action == "stop":
        if pid and alive(pid):
            killer(pid)
        write_clients(d, {name: None})
        touch(d)
        return {"client": name, "pid": pid, "how": "stopped" if pid else "was not running"}
    if pid and alive(pid):
        return {"error": "client %s still runs (pid %d): live.py client stop first" % (name, pid)}
    if not r.get("server"):
        return {"error": "this session started no server (the games host themselves): no client can join"}
    spid = game_pids(d)[1]
    if not spid or not alive(spid):
        return {"error": "the server is not running: live.py server start first"}
    live_n = len([n for n, p in client_pids(d).items() if alive(p)])
    if live_n >= CLIENT_MAX:
        return {"error": "%d clients run already (the most): stop one first" % live_n}
    exe = client_exe(r, getattr(a, "exe", None))
    if not exe:
        return {"error": "no coop_test beside the session's server: build it (tools/coop_test) or give --exe"}
    n = len([f for f in os.listdir(d) if f.startswith("client-out-%s-" % name)])
    argv = [exe, "--connect", "127.0.0.1:%d" % r["port"], "--clients", "1", "--seconds", str(a.seconds),
            "--name", name, "--password", r.get("password", SERVER_PASSWORD), "--report-every", "0"]
    with open(os.path.join(d, "client-out-%s-%d.txt" % (name, n)), "w") as so:
        proc = (popen or lanes.hs.popen_quiet)(argv, stdout=so, stderr=subprocess.STDOUT)
    write_clients(d, {name: proc.pid}, {name: exe})
    sleep(1)
    if hasattr(proc, "poll") and proc.poll() is not None:
        write_clients(d, {name: None})
        return {"error": "the client exited at once (code %s): see %s" % (proc.poll(), so.name)}
    touch(d)
    return {"client": name, "pid": proc.pid, "server": "127.0.0.1:%d" % r["port"], "out": os.path.basename(so.name)}


def relaunch_argv(r, d, x, boot=None, no_load=False, restore=False, env=(), solo=False):
    """hookshot.py run's arguments that start game x again into session folder d (r: the session's `runner`). `env`
    (K=V) comes after the session's own --env, so it wins for this start of game x only (hookshot.py run applies
    --env in order, the last of a name wins; row 251: LICHII_COOP_SERVER=<LAN IP>:<port>, LICHII_COOP_PASSWORD=)."""
    argv = ["run", "--only", x] + (["--solo"] if solo else [])   # (--solo: co-op off, hookshot.py join_env)
    for y in TAGS:
        if r.get("game_" + y.lower()):
            argv += ["--game-" + y.lower(), r["game_" + y.lower()]]
    argv += ["--port", str(r["port"]),
            "--out", d, "--name", "live-%s" % x.lower(), "--pipe", r["pipe"], "--keep-open", "--every", "0",
            "--password", r.get("password", SERVER_PASSWORD),
            "--scenario-timeout", str(r["boot_timeout"])]
    if not restore:
        argv.append("--no-restore")   # (the point of a rejoin is the save the game has now)
    if boot:
        argv += ["--script-%s" % x.lower(), boot]
    if no_load:
        argv.append("--no-load")
    if r.get("playtest"):
        argv += ["--playtest-ports", str(r["playtest"])]
    for kv in r.get("env") or []:
        argv += ["--env", kv]
    for kv in env:
        if "=" not in kv or kv[:2] in ("A:", "B:"):
            raise SystemExit("relaunch --env %r: give K=V (it is for game %s only already)" % (kv, x))
        argv += ["--env", kv]
    if r.get("display"):
        argv += ["--display", r["display"]]
    return argv


# --- tester-kit-reach T1.1/T1.2 (design-tester-kit-reach-0144 section 3): a relaunch with co-op off (--solo) and with a
# kit save put in by the tool (--save). The save swap was done by hand each time (ingame-proofs-0144-31/-33/-35/-36: quit,
# move slot_01..05 out of BOTH saves/save/<id> and save-work/<id>, copy slot_00; one miss = the wrong save booted: the
# game boots the newest slot). It only moves (never deletes) and never leaves the session's own game folder.
SERVER_LINE = re.compile(r"^\s*server\s*=\s*(\S.*?)\s*$", re.IGNORECASE)   # coop.ini's server line, set: co-op on at start
SLOTS_KEPT = tuple("slot_%02d" % n for n in range(1, 6))   # moved out: the game boots the newest slot
USER_ID = re.compile(r"^[0-9a-fA-F]{32}$")
SAVE_KINDS = ("save", "save-work")   # <home>/profile/saves/<kind>/<user id>/slot_NN


def coop_inis(game):
    """The coop.ini files game's start may read: the game folder's, a Longshot 4 home's (<version>/squadala) and any
    <home>/<dir>/squadala/coop.ini (the kit's longshot-4.x.y folder)."""
    found = [os.path.join(game, "coop.ini")]
    inst = hookshot.v4_install(game)
    if inst:
        found.append(os.path.join(inst["version"], "squadala", "coop.ini"))
    try:
        found += [os.path.join(game, n, "squadala", "coop.ini") for n in sorted(os.listdir(game))]
    except OSError:
        pass
    out, seen = [], set()
    for p in found:
        k = os.path.normcase(os.path.abspath(p))
        if k not in seen and os.path.isfile(p):
            seen.add(k)
            out.append(p)
    return out


def ini_server(game):
    """(coop.ini path, server) of the first coop.ini of game that sets a server, else None."""
    for p in coop_inis(game):
        try:
            with open(p, encoding="utf-8-sig", errors="replace") as f:
                for ln in f:
                    m = SERVER_LINE.match(ln)
                    if m and not ln.lstrip().startswith(("#", ";")):
                        return p, m.group(1)
        except OSError:
            continue
    return None


def _real(p):
    return os.path.normcase(os.path.realpath(p))


def _inside(p, root):
    rp, rr = _real(p), _real(root)
    return rp == rr or rp.startswith(rr.rstrip("\\/") + os.sep)


def _no_link(p):
    """No link or junction anywhere on p's way: p and each folder above it checked. (Not real path == plain path: on
    Windows realpath also spells out 8.3 short names, e.g. a TEMP of C:\\Users\\RUNNER~1, which is no link.)"""
    p = os.path.abspath(p)
    while True:
        try:
            tag = getattr(os.lstat(p), "st_reparse_tag", 0)   # (Windows: 0xA0000003 junction, 0xA000000C symlink)
        except OSError:
            tag = 0
        if os.path.islink(p) or tag in (0xA0000003, 0xA000000C):
            return False
        up = os.path.dirname(p)
        if up == p:
            return True
        p = up


def kit_saves(game):
    """The kit's saves/ folder beside the homes (<kit>/A/home -> <kit>/saves; offline t1 jobs)."""
    return os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(game))), "saves")


OWNER_PARTS = re.compile(r"^(rc-|scratch-owner|owner-)", re.IGNORECASE)   # coop-kit/rc-*, scratch-owner*, owner-*-save


def owner_home(game):
    """Why game is an owner's or a release kit's home (never a test home), else None: a folder on its real path named
    rc-*, scratch-owner* or owner-*, or Longshot's own profile (%APPDATA%/Longshot)."""
    real = _real(game)
    for part in re.split(r"[\\/]+", real):
        if OWNER_PARTS.match(part):
            return "%s is under %s (an rc kit or the owner's games)" % (game, part)
    for v in ("APPDATA", "LOCALAPPDATA"):
        if os.environ.get(v) and _inside(game, os.path.join(os.environ[v], "Longshot")):
            return "%s is Longshot's own profile" % game
    return None


def test_home(game):
    """A test home has a test save baseline: <game>/autotest-save (a lane game) or the kit's saves/ beside the homes;
    never an rc kit's or the owner's home (owner_home)."""
    return not owner_home(game) and (os.path.isdir(os.path.join(game, "autotest-save")) or os.path.isdir(kit_saves(game)))


def save_source(game, what):
    """--save NAME|DIR: NAME = a folder of the kit's saves/ beside the homes, DIR = any folder; it must hold slot_00."""
    if ":" in what and not os.path.isabs(what):
        raise ValueError("%s: a drive without a folder (give NAME or a full DIR)" % what)
    tries = [os.path.join(kit_saves(game), what)] if not (os.path.isabs(what) or "/" in what or "\\" in what) else []
    tries.append(what)
    for c in tries:
        if os.path.isdir(os.path.join(c, "slot_00")):
            return os.path.abspath(c)
    raise ValueError("%s: no slot_00 in %s" % (what, " or ".join(tries)))


def save_folders(game):
    """[(kind, user id, folder)] of game's saves: every user id of profile/saves/save, in save and save-work."""
    base = os.path.join(game, "profile", "saves")
    try:
        ids = [n for n in sorted(os.listdir(os.path.join(base, "save")))
               if USER_ID.match(n) and os.path.isdir(os.path.join(base, "save", n))]
    except OSError:
        ids = []
    if not ids:
        raise ValueError("no user save folder (32 hex) in %s" % os.path.join(base, "save"))
    return [(kind, uid, os.path.join(base, kind, uid)) for uid in ids for kind in SAVE_KINDS]


def swap_save(d, game, src, stamp=None, move=None, copy=None):
    """Puts src/slot_00 in as game's only save: slot_00..05 of BOTH saves/save/<id> and save-work/<id> moved (never
    deleted) into <session d>/keep-slots-<stamp>/<kind>/<id>/, then src/slot_00 copied into both. Every path checked
    before anything moves: the game a test home, each save folder and slot inside it, no link on the way; else
    ValueError and nothing changed. Returns {save, kept, moved, into}."""
    import shutil
    move, copy = move or shutil.move, copy or shutil.copytree
    game = os.path.abspath(game)
    if not test_home(game):
        raise ValueError("%s has no test save baseline (autotest-save, or the kit's saves/ beside the homes): not a "
                         "test home, nothing moved" % game)
    if not _no_link(game):
        raise ValueError("%s is reached through a link: nothing moved" % game)
    if not os.path.isdir(os.path.join(src, "slot_00")):
        raise ValueError("%s has no slot_00" % src)
    if _inside(src, os.path.join(game, "profile")):
        raise ValueError("%s is one of the game's own save folders (it would be moved away first): copy it out, "
                         "nothing moved" % src)
    folders = save_folders(game)
    for _kind, _uid, f in folders:
        for p in [f] + [os.path.join(f, n) for n in ("slot_00",) + SLOTS_KEPT]:
            if (os.path.lexists(p) or p == f) and (not _inside(p, game) or not _no_link(p)):
                raise ValueError("%s is outside %s or a link: nothing moved" % (p, game))
    keep = os.path.join(d, "keep-slots-" + (stamp or time.strftime("%Y%m%d-%H%M%S")))
    base, n = keep, 2
    while os.path.exists(keep):   # (two swaps in one second)
        keep, n = "%s-%d" % (base, n), n + 1
    moved, into, done = [], [], []   # done: (from, to) of each move, for the way back
    try:
        for kind, uid, f in folders:
            os.makedirs(f, exist_ok=True)
            for slot in ("slot_00",) + SLOTS_KEPT:
                p = os.path.join(f, slot)
                if os.path.isdir(p):
                    dst = os.path.join(keep, kind, uid, slot)
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    move(p, dst)
                    done.append((p, dst))
                    moved.append("%s/%s/%s" % (kind, uid, slot))
            into.append(f)   # (its slot_00 is now ours: the copy of src)
            copy(os.path.join(src, "slot_00"), os.path.join(f, "slot_00"))
    except OSError as e:
        # (review: both folders or neither) the way back: our copies of src out, every moved slot back in place
        left = []
        for f in into:
            ours = os.path.join(f, "slot_00")
            if os.path.isdir(ours):
                try:
                    shutil.rmtree(ours)   # (only the copy of src this swap made; the game's own slot_00 is in keep)
                except OSError:
                    pass
        for p, dst in reversed(done):
            try:
                if os.path.lexists(p):
                    raise OSError("%s is in the way" % p)
                move(dst, p)
            except OSError:
                left.append(p)
        if left:
            raise ValueError("%s; NOT put back (they are in %s, move them back by hand): %s"
                             % (e, keep, ", ".join(left)))
        raise ValueError("%s; every moved slot put back, nothing changed" % e)
    return {"save": src, "kept": keep if moved else None, "moved": moved, "into": into}


ROTATE_HELD_S = 15.0   # how long relaunch waits for the old game-out-X.txt to be let go before it answers an error


def rotate_log(log, held_s=ROTATE_HELD_S, replace=os.replace, sleep=time.sleep, clock=time.monotonic):
    """Moves game-out-X.txt to the first free game-out-X.txt.N. A file still held by another handle after the game's pid
    ended (Windows WinError 32: its stdout handle, inherited by a process the game started, closes a moment later) is
    tried again every 0.5 s for `held_s`. Returns None when moved, else the reason (still held) as text: relaunch answers
    it as its JSON error, never a traceback (downed-move-53d40ab3-2 23:39: one PermissionError at once made the lane's
    recovery 'no JSON answer' -> LaneLost)."""
    if not os.path.exists(log):
        return None
    end = clock() + held_s
    while True:
        n = 1
        while os.path.exists("%s.%d" % (log, n)):
            n += 1
        try:
            replace(log, "%s.%d" % (log, n))
            return None
        except PermissionError as e:
            if clock() >= end:
                return "%s still held by another process %.0f s after the game ended (%s): not relaunched" % (
                    os.path.basename(log), held_s, e)
            sleep(0.5)


def forget_marks(d, x):
    """Game x's log starts again: every mark kept (kit_session.py) is before it now."""
    path = os.path.join(d, "marks.json")
    with hookshot.json_lock(d):
        marks = read_json(path, {}) or {}
        for m in marks.values():
            m.pop(x, None)
        if marks:
            write_json(path, marks)


def relaunch(a, alive=None, runner=None, rotate=rotate_log, closer=None):
    """Starts a game that `quit` closed (or that crashed) again, joining the session's server."""
    alive = alive or lanes.hs.pid_alive
    d = os.path.abspath(a.session)
    s = open_session(d)
    if s.get("booted") is False:
        return {"error": STILL_BOOTING}
    r = s.get("runner")
    if not r:
        raise SystemExit(ATTACHED + "start the game again where it was started" if s.get("attached") else
                         "this session was started by an older live.py: no runner settings kept")
    x = a.player
    if x not in session_tags(s):
        return {"error": "game %s is not in this session (it has %s)" % (x, " and ".join(session_tags(s)))}
    if r.get("host_in_game"):
        # (relaunch_argv starts game x with --only, so hookshot.py run would give it LICHII_COOP_SERVER and not
        # the in-game host's LICHII_COOP_TEST_HOST: a different game than the boot's. Refused, never started wrong.)
        return {"error": "this session's boot hosts in game A (--host-in-game): relaunch is not supported in it"}
    pid = game_pids(d)[0].get(x)
    if pid and alive(pid):
        return {"error": "game %s still runs (pid %d): live.py quit first" % (x, pid)}
    solo, save_what, game = getattr(a, "solo", False), getattr(a, "save", None), r.get("game_" + x.lower())
    if solo:
        if any(re.sub(r"^[AB]:", "", kv.split("=", 1)[0]) in hookshot.SOLO_DROPPED for kv in (getattr(a, "env", None) or ())):
            return {"error": "relaunch --solo with an --env of %s: pick one; not started" % "/".join(hookshot.SOLO_DROPPED)}
        hit = ini_server(game) if game else None
        if hit:
            return {"error": "relaunch --solo: %s sets server = %s: the game would join it at its start; not started"
                             % hit}
    swapped = None
    if save_what:
        if not game:
            return {"error": "relaunch --save: this session keeps no game folder for %s: not started" % x}
        try:
            swapped = swap_save(d, game, save_source(game, save_what))
        except (ValueError, OSError) as e:
            return {"error": "relaunch --save: %s: not started" % e}
    # tooling-live-kit-reach-0145: the crashed (or killed) game's 'Longshot closed unexpectedly' dialog blocks this
    # start (ingame-proofs-0144-17): its crash watcher closed with the window's close, only this game's (kit_crash.py)
    import kit_crash
    crash = (closer or kit_crash.close_dialogs)([p for p in (pid, (s.get("dead_pids") or {}).get(x)) if p and not alive(p)])
    plan(d, x, "relaunch")
    end_builder(d, x, wait=0.0)   # (a game that crashed or was closed by hand left its builder running)
    log = s["games"][x]["log"]
    held = rotate(log)   # the runner writes game-out-X.txt from the start: the old one is kept beside it
    if held:   # (x stays planned down, as after a failed runner: the watchdog must not read its dead pid as 'game x ended'
        return {"error": held, "player": x, "boot": "FAILED: the game stays down"}   # and close the other game)
    forget_marks(d, x)
    import contextlib
    with contextlib.redirect_stdout(sys.stderr):      # (the runner's boot lines: stdout is the ONE JSON answer, as start)
        code = (runner or hookshot.main)(relaunch_argv(r, d, x, a.boot, a.no_load, a.restore,
                                                       getattr(a, "env", None) or (), solo))
    s = load(d)
    s["offsets"][x] = 0
    if solo:
        s.setdefault("solo", {})[x] = True   # (state says it: look)
    else:
        (s.get("solo") or {}).pop(x, None)
    (s.get("dead_pids") or {}).pop(x, None)   # (its watcher is handled: a later pid of that number is another game's)
    save(d, s)
    if code == 0:
        plan(d, x, None)
    touch(d)
    out = {"ok": code == 0, "player": x, "pid": game_pids(d)[0].get(x),
           "boot": "played" if code == 0 else "FAILED (see steps.txt): the game stays down"}
    if solo:
        out["coop"] = "off (--solo: no LICHII_COOP_SERVER, no server in its coop.ini): the game plays alone"
    if swapped:
        out["save"] = swapped
    if crash.get("closed") or crash.get("left"):
        out["crash_dialog"] = crash
    return out


def actors(a, client=None):
    """tooling-live-kit-reach-0145 (the testers' offline/ip0144-17/w.py, folded in): game x's actors whose name holds
    one of `names` (all with none), from the bridge's state world list: id, name, pos, dist; and our own pos and life.
    How a boot's or a route's spot is read from the game instead of guessed."""
    d = os.path.abspath(a.session)
    s = open_session(d)
    x = a.player
    if x not in session_tags(s):
        return {"error": "game %s is not in this session (it has %s)" % (x, " and ".join(session_tags(s)))}
    port = s["games"][x].get("playtest_port")
    if not port and client is None:
        return {"error": "game %s has no play-test bridge port in this session" % x}
    import playtest_client
    c = client or playtest_client.Client(port, timeout=15.0, hold=False)
    try:
        g = playtest_client.game_of(c.state())
        c.resume()
    finally:
        if client is None:
            c.close()
    names = list(a.names or [])
    found = [{k: v.get(k) for k in ("id", "name", "pos", "dist")}
             for v in ((g.get("world") or {}).get("actors") or [])
             if not names or any(n in (v.get("name") or "") for n in names)]
    touch(d)
    return {"player": x, "pos": g.get("pos"), "life": g.get("life"), "scene": g.get("scene"), "actors": found}


def join(a, client=None, sleep=time.sleep):
    """tooling-live-kit-reach-0145: game x joins `target` from Multiplayer > Join a game, typed on its own page as a
    player does (kit_join.py): the rc's menu Join proof, no LICHII_COOP_SERVER. The password is never in the reply."""
    d = os.path.abspath(a.session)
    s = open_session(d)
    x = a.player
    if x not in session_tags(s):
        return {"error": "game %s is not in this session (it has %s)" % (x, " and ".join(session_tags(s)))}
    port = s["games"][x].get("playtest_port")
    if not port and client is None:
        return {"error": "game %s has no play-test bridge port in this session" % x}
    target, password = a.target, a.password
    if not target:   # (the session's own host: its port, and its password unless one is given)
        r = s.get("runner") or {}
        target = "127.0.0.1:%d" % int(r.get("port") or s.get("port") or PORT)
        password = password or r.get("password")
    import kit_join
    import playtest_client
    c = client or playtest_client.Client(port, timeout=10.0, hold=False)
    try:
        out = kit_join.drive(c, target, password, a.join_port, sleep=sleep)
    except kit_join.JoinError as e:
        out = {"error": "join: %s" % e}
    finally:
        if client is None:
            c.close()
    touch(d)
    out["player"] = x
    return out


def wait_log(session, x, pattern, mn=1, mx=None, timeout=60.0, clock=time.monotonic, sleep=time.sleep):
    """Waits until game x's log (this run of it: game-out-X.txt) has at least `mn` lines matching `pattern`, at most
    `timeout` s; `mx` (0: none) fails as soon as more match. {ok, count, lines (the last 5 matches)}."""
    d = os.path.abspath(session)
    s = open_session(d)
    rx = re.compile(pattern)
    if not s["games"][x]["log"]:
        raise attached_lacks(x, "log file", "log")
    end = clock() + float(timeout)
    while True:
        hits = [ln for ln in hookshot.read_text(s["games"][x]["log"]).splitlines() if rx.search(ln)]
        if mx is not None and len(hits) > mx:
            return {"ok": False, "count": len(hits), "lines": hits[-5:], "why": "more than %d match" % mx}
        if len(hits) >= mn and (mx is None or clock() >= end or mn > 0):
            return {"ok": True, "count": len(hits), "lines": hits[-5:]}
        if clock() >= end:
            return {"ok": False, "count": len(hits), "lines": hits[-5:],
                    "why": "%d of %d after %g s" % (len(hits), mn, float(timeout))}
        touch(d)
        sleep(1.0)


def install_dll(s, dll, kit=None, swap=None):
    """--dll: `dll` in the lane for this session only (lanes.py swap_in: the lane's own kept beside it, also when the
    lane had none); close() puts the lane's own back (restore_dlls). lanes.py owns the lane's module state."""
    s["dll"] = {"installed": os.path.abspath(dll)}   # (written first: a half-done swap is still put back at close)
    return (swap or (lambda n, path: lanes.swap_in(n, path, kit=kit)))(s["lane"], dll)


def restore_dlls(s, kit=None, swap_back=None):
    """The lane's own module back after a --dll session (what close() does): one word per game, joined."""
    if not s.get("dll"):
        return None
    return ", ".join((swap_back or (lambda n: lanes.swap_back(n, kit=kit)))(s["lane"]))


def close(d, s, alive=None, quit=quit_game, killer=kill, release=release_lock, wait=QUIT_WAIT,
          clock=time.monotonic, sleep=time.sleep):
    """Ends a session: both games asked to quit, what is still running after `wait` s killed, the server killed, the
    lane lock let go. What happened to each, as a dict."""
    alive = alive or lanes.hs.pid_alive
    out = {}
    try:
        _close_games(d, s, out, alive, quit, killer, wait, clock, sleep)
    finally:
        # (puppet-split-423-2) the lane lock is let go on every way out: a quit, kill or DLL restore that raised left
        # it held, and the next lane job SETUP-FAILed 'lane N is not free'
        if s.get("lane"):
            g = s.get("game_lock")
            try:
                held = release(s["lane"], lock_owner(d), g)
            except Exception as e:
                held = None
                out["lock_error"] = "%s: %s" % (e.__class__.__name__, e)
            out["lock"] = "%s.lock %s" % (lanes.lock_name(s["lane"], g),
                                          "released" if held else "NOT released" if held is None else "held by another")
    return out


def _close_games(d, s, out, alive, quit, killer, wait, clock, sleep):
    games, server = game_pids(d)
    for x in session_tags(s):
        p = games.get(x)
        if not p or not alive(p):   # (never by name alone: a relaunch may have started another game at that name)
            out[x] = "was not running"
            continue
        try:
            quit(s, x)
            out[x] = "quit asked"
        except Exception as e:
            out[x] = "not reached: %s" % e
    end = clock() + wait
    while clock() < end and any(alive(p) for p in games.values()):
        sleep(0.5)
    for x, p in games.items():
        if alive(p):
            killer(p)
            out[x] = out.get(x, "") + ", killed"
    if server and alive(server):
        killer(server)
        out["server"] = "killed"
    for x in session_tags(s):
        ended_b = end_builder(d, x, killer, clock=clock, sleep=sleep)
        if ended_b:
            out[x] = out.get(x, "") + ", " + ended_b
    for n, p in sorted(client_pids(d).items()):
        if alive(p):
            killer(p)
            out["client " + n] = "killed"
    session_activity.unregister(bridge_keys(s), d)
    if s.get("lane") and s.get("restore", True):
        # (a tool or the tester changed an ini during the session: /difficulty writes coop-difficulty.ini, a menu pick
        # coop-options.ini, a host coop.ini: the lane's next run, by hand or by a tool that keeps files, starts clean)
        try:
            import lane_files
            out["lane_files"] = "; ".join(
                "%s: %s" % (x, lane_files.restore(s["games"][x]["folder"], os.path.join(d, "lane-kept-close-%s" % x)))
                for x in session_tags(s) if s["games"][x].get("folder"))
        except OSError as e:
            out["lane_files"] = "NOT put back: %s" % e
    if s.get("dll"):
        try:
            out["dll"] = restore_dlls(s)
        except OSError as e:
            out["dll"] = "NOT restored: %s" % e


class Jobs:
    """The watchdog's kill-on-close jobs (hs.KillOnCloseJob): one for the server and the third players' clients that never
    holds a game, and one for each game pid (rca-server-silent-exit-0144). Windows nests an empty job under the job of the
    first process put in it: a Longshot 4 game is in its launcher's own job, so ONE job that took game A first became a
    child of A's launcher job, and when that launcher ended after `live.py quit A` its job closed and killed the server in
    ours (no log line, no exit code). Game B and every later server were refused by that job. A one-game job nests under
    that game's launcher job and holds nothing else; the server's job never nests under a game's."""

    def __init__(self, new_job=None):
        self.new_job = new_job or lanes.hs.KillOnCloseJob
        self.server = None
        self.games = {}
        self.named = {}   # pid -> the pids.json write it was FIRST named in (adopt)

    def server_job(self):
        if self.server is None:
            self.server = self.new_job()
        return self.server

    def game_job(self, pid):
        if pid not in self.games:
            self.games[pid] = self.new_job()
        return self.games[pid]


def adopt(d, jobs):
    """The session's games and server (pids.json) put in the watchdog's kill-on-close jobs (Jobs: the server and clients
    in one, each game in its own), each once: a watchdog killed outright then takes them with it (gate-host170-182cd53b's
    coop_server outlived its tree-killed watchdog by 6 h, 11-28). A relaunched game or restarted server is a new pid, put
    in at the next look.
    Each pid goes in only while it is still the one named (KillOnCloseJob.add): its image is this session's game exe
    (the game's folder, hookshot.exe_dir) or its server exe, and it was made no later than the pids.json write.
    Returns {pid: why skipped} for the pids left out (watchdog.json 'not adopted')."""
    s = load(d)
    try:
        written = os.path.getmtime(os.path.join(d, "pids.json"))
    except OSError:
        return {}
    games, server = game_pids(d)
    images = (read_json(os.path.join(d, "pids.json"), {}) or {}).get("images") or {}
    want = {}   # pid -> (image, the job it goes in)
    for x, p in games.items():
        folder = ((s.get("games") or {}).get(x) or {}).get("folder")
        if p and folder and images.get(x):
            want[p] = images[x]   # (a Longshot 4 home: the game runs from its build folder, hookshot.py v4_start)
        elif p and folder:
            want[p] = os.path.join(hookshot.exe_dir(folder), "longshot.exe" if lanes.hs.WINDOWS else "longshot")
        elif p:
            want[p] = None   # (no folder known: never put in)
        if p:
            want[p] = (want[p], jobs.game_job(p))
    if server:
        want[server] = ((s.get("runner") or {}).get("server"), jobs.server_job())
    cimages = (read_json(os.path.join(d, "pids.json"), {}) or {}).get("client_images") or {}
    for n, p in client_pids(d).items():
        want[p] = (cimages.get(n), jobs.server_job())   # (a third player's coop_test: no image known, never put in)
    # (each pid keeps the pids.json write it was FIRST named in: a later rewrite, e.g. a game relaunch, must not let a
    # reused pid of a dead server pass the time check as the other lane's server, same exe: review-tests-153-7 nit)
    skipped = {}
    for p, (image, job) in want.items():
        if not job.add(p, image, jobs.named.setdefault(p, written)):
            skipped[p] = (getattr(job, "skipped", None) or {}).get(p, "not added")
    return skipped


def server_end_line(d, sw, noted):
    """The watchdog's look at the session's server (sw: hs.ExitWatch, opened while it ran): its end not asked by live.py
    (no `server stop`, no session end) said once in steps.txt and watchdog.txt with its exit code. A kill from outside
    (a closed job, TerminateProcess) leaves the server's own log without a 'stopping:' / 'ended:' last line: this is the
    only place it shows (rca-server-silent-exit-0144). Returns the line, or None."""
    code = sw.ended()
    if code is None or sw.pid in noted:
        return None
    noted.add(sw.pid)
    sw.close()
    if (load(d).get("planned") or {}).get("server"):   # (read again now: `server stop` plans before it kills)
        return None
    line = ("server pid %d ended (exit code %s) at %s UTC: not asked by live.py (its server-out last line 'stopping:' "
            "or 'ended:' says why; none = killed from outside)" % (sw.pid, code, time.strftime("%H:%M:%S", time.gmtime())))
    hookshot.Log(os.path.join(d, "steps.txt"), echo=lambda text: print(text, flush=True))(line)
    return line


def watch(d, clock=time.time, sleep=time.sleep, alive=None, every=WATCH_EVERY, job=None, exit_watch=None):
    """Waits for the session's end; returns why it ended. With `job` (the real watchdog's Jobs), each look also puts the
    session's processes in them (adopt) and watches the server's end (server_end_line)."""
    alive = alive or lanes.hs.pid_alive
    exit_watch = exit_watch or lanes.hs.ExitWatch
    s = load(d)
    noted = set()
    sw, ended = None, set()   # (the server's ExitWatch; the server pids whose end was looked at)
    while True:
        try:
            s = load(d)
        except (OSError, ValueError):
            pass   # (being replaced this moment: the last one read)
        if job is not None:
            try:
                for p, why in sorted(adopt(d, job).items()):
                    if p not in noted:   # (watchdog.txt: once per pid)
                        noted.add(p)
                        print("not adopted into the kill-on-close job: pid %s: %s" % (p, why), flush=True)
            except (OSError, ValueError):
                pass   # (pids.json being written this moment: the next look)
            try:
                server = game_pids(d)[1]
                if server and server not in ended and (sw is None or sw.pid != server):
                    if sw is not None:
                        sw.close()
                    sw = exit_watch(server)
                if sw is not None:
                    server_end_line(d, sw, ended)
            except (OSError, ValueError):
                pass
        now = clock()
        if os.path.exists(stop_file(d)):
            return "stop asked"
        if s["max_s"] and now - s["started"] >= s["max_s"]:   # (0: no limit)
            return "maximum duration (%d min) reached" % (s["max_s"] // 60)
        if s.get("booted"):
            if s.get("idle_s") and now - activity(d, s) >= s["idle_s"]:
                return "no tester command for %d min" % (s["idle_s"] // 60)
            planned = s.get("planned") or {}   # (a game closed on purpose: live.py quit / relaunch)
            gone = [x for x, p in sorted(game_pids(d)[0].items()) if p and not planned.get(x) and not alive(p)]
            if gone:
                return "game %s ended" % " and ".join(gone)
        sleep(every)


def run_watchdog(d, acquire=None, watcher=watch, closer=close, pid=None):
    """The watchdog's whole life: the lane lock taken under its pid, the wait, the clean-up (also on an error or a
    signal). Writes watchdog.json: pid, lock ('held', 'none', 'refused'), ended (why), closed (what close did)."""
    pid = os.getpid() if pid is None else pid
    s = load(d)
    w = {"pid": pid, "lock": None, "ended": None}
    if s.get("lane"):
        acquire = acquire or (lambda n, owner, wait, game=None: lanes.lock_acquire(n, owner, wait=wait, pid=pid,
                                                                                    game=game))
        if not acquire(s["lane"], lock_owner(d), s.get("lock_wait", 0), s.get("game_lock")):
            w.update(lock="refused", ended="lane %d is not free (lanes.py lock status)" % s["lane"])
            write_json(watchdog_file(d), w)
            return 1
        w["lock"] = "held"
    else:
        w["lock"] = "none"
    write_json(watchdog_file(d), w)
    why = "the watchdog failed"
    try:
        why = watcher(d)
    except SystemExit as e:   # (a signal: see watchdog())
        why = "watchdog stopped (%s)" % e
    except Exception as e:
        why = "watchdog error: %s: %s" % (e.__class__.__name__, e)
    finally:
        try:
            w["closed"] = closer(d, load(d))
        except Exception as e:   # (puppet-split-423-2: the lock still goes, never left behind by a close that raised)
            w["closed"] = {"error": "%s: %s" % (e.__class__.__name__, e)}
            if s.get("lane"):
                try:
                    w["closed"]["lock"] = "released" if release_lock(s["lane"], lock_owner(d), s.get("game_lock")) \
                        else "held by another"
                except Exception as e2:
                    w["closed"]["lock"] = "NOT released: %s" % e2
        w["ended"] = why
        write_json(watchdog_file(d), w)
    return 0


def watchdog(a):
    def bye(signum, _frame):
        raise SystemExit("signal %d" % signum)
    for name in ("SIGTERM", "SIGBREAK", "SIGINT"):
        if hasattr(signal, name):
            try:
                signal.signal(getattr(signal, name), bye)
            except (ValueError, OSError):
                pass
    jobs = Jobs()   # (held by this process only: its end, any end, kills what is in them)
    return {"watchdog": run_watchdog(os.path.abspath(a.session), watcher=lambda d: watch(d, job=jobs))}


def stop(a, wait=60.0, clock=time.monotonic, sleep=time.sleep, alive=None):
    """Asks the watchdog to end the session and waits for it; without a live watchdog, closes the session here."""
    alive = alive or lanes.hs.pid_alive
    d = os.path.abspath(a.session)
    with open(stop_file(d), "w", encoding="utf-8"):
        pass
    w = read_json(watchdog_file(d), {}) or {}
    end = clock() + wait
    while not w.get("ended") and w.get("pid") and alive(int(w["pid"])) and clock() < end:
        sleep(0.5)
        w = read_json(watchdog_file(d), {}) or {}
    if not w.get("ended"):
        w["closed"] = close(d, load(d), alive=alive)
        w["ended"] = "stop asked (closed without the watchdog)"
        write_json(watchdog_file(d), w)
    return {"ended": w["ended"], "closed": w.get("closed")}


CALLS_FILE = "calls.jsonl"
# the CLI commands that are kit calls, under the MCP tool each one is (docs/playtest.md, "Kit helpers")
LOGGED = {"do": ("act", ("player", "script")), "state": ("state", ("player", "since")), "shot": ("shot", ("player",)),
          "checkpoint": ("checkpoint", ("tag",))}


def log_call(a, ok, error, began):
    """Writes a CLI command to the session's call log (server `live`), so `live.py replay` can run it again."""
    if a.cmd not in LOGGED or not os.path.isdir(a.session):
        return
    tool, keys = LOGGED[a.cmd]
    args = {k: getattr(a, k) for k in keys if getattr(a, k, None) is not None}
    kit_tools.CallLog(os.path.join(a.session, CALLS_FILE), "live").write(tool, args, ok, error, t=began)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    st = sub.add_parser("start")
    st.add_argument("--session", required=True)
    st.add_argument("--lane", type=int, choices=list(lanes.LANES),
                    help="a test lane: its pair, port and pipes unless given; its lock held for the whole session")
    st.add_argument("--game-a", help="(without --lane: this one, --game-b, or both)")
    st.add_argument("--game-b", help="(without --lane: this one, --game-a, or both)")
    st.add_argument("--only", choices=TAGS, help="start only this game (of the lane, or of the two given)")
    st.add_argument("--server", help="coop_server to start (none: the games use their coop.ini)")
    st.add_argument("--host-in-game", action="store_true",
                    help="no --server: game A hosts through its own Multiplayer > Host (its boot's `menu host` step, "
                         "LICHII_COOP_TEST_HOST, on 127.0.0.1 only) and B joins it on 127.0.0.1 (hookshot.py run "
                         "--host-in-game; rows 260, 292); `server start` and `relaunch` refuse such a session")
    st.add_argument("--b-joins-in-game", action="store_true",
                    help="with --host-in-game: B starts with co-op off and joins from its own Multiplayer > Join a "
                         "game (live.py join B, typed as a player does; tooling-live-kit-reach-0145)")
    st.add_argument("--port", type=int, help="default %d (a lane: its own)" % PORT)
    st.add_argument("--boot-a", help="default (no --boot-a, --boot-b or --load): scenarios/live-kakariko-child.A.txt")
    st.add_argument("--boot-b", help="default: scenarios/live-kakariko-child.B.txt")
    st.add_argument("--load", help="a load script (A until play); default: the boot scripts load")
    st.add_argument("--no-load", action="store_true", help="the boot scripts take the title themselves")
    st.add_argument("--no-restore", action="store_true", help="keep the copies' saves (default: their baseline)")
    st.add_argument("--env", action="append", default=[], help="K=V, or A:K=V / B:K=V for one game")
    st.add_argument("--boot-timeout", type=int, default=900)
    st.add_argument("--allow-pack-diff", action="store_true",
                    help="start even when the two homes' puppet packs differ (default: SETUP-FAIL, kit_pack.py)")
    st.add_argument("--allow-unlinked", action="store_true",
                    help="start even when the two games are not in one session after the boot (a guest kept out on "
                         "purpose; default: SETUP-FAIL, hookshot.py wait_linked)")
    st.add_argument("--display", help="the monitor the game windows go to, by device name (default $%s, else %s): "
                                      "tools/autotest/placement.py" % (hookshot.placement.ENV,
                                                                       hookshot.placement.DEFAULT_DISPLAY))
    st.add_argument("--max-minutes", type=float, default=MAX_MINUTES, help="the session's whole length; 0: no limit")
    st.add_argument("--idle-minutes", type=float, default=IDLE_MINUTES, help="0: no idle end")
    st.add_argument("--lock-wait", type=float, default=0, help="s to wait for a busy lane (default: refuse at once)")
    st.add_argument("--dll", help="(with --lane) a hookshot_coop.dll for this session only: the lane's own is put aside "
                    "and put back when the session ends")
    st.add_argument("--dry-run", action="store_true", help="check the boot's runner arguments and scripts (hookshot.py "
                    "run --check-args), start nothing; prints the JSON answer")
    st.add_argument("--playtest", action="store_true",
                    help="turn each game's play-test bridge on (A = p1, B = p2: 5001/5002, lane L 5000+10*L+1/+2)")
    qt = sub.add_parser("quit", help="close one game in the middle of the session (a planned exit, not its end)")
    qt.add_argument("--session", required=True)
    qt.add_argument("player", choices=TAGS)
    qt.add_argument("--kill", action="store_true", help="end it at once, as a crash would (default: ask it to quit)")
    sv = sub.add_parser("server", help="stop the session's server, or start it again")
    sv.add_argument("--session", required=True)
    sv.add_argument("action", choices=["stop", "start"])
    sv.add_argument("--server-arg", action="append", default=[],
                    help="(start) one more coop_server argument for this start only, e.g. --server-arg=--same-network-open")
    cl = sub.add_parser("client", help="a third player: a coop_test client joins the session's server; stop it to leave")
    cl.add_argument("--session", required=True)
    cl.add_argument("action", choices=["start", "stop"])
    cl.add_argument("--name", default="p3", help="the player's name and this client's name (default p3)")
    cl.add_argument("--seconds", type=int, default=0, help="(start) how long it stays, 0 until stopped or the session ends")
    cl.add_argument("--exe", help="(start) coop_test (default: the one built beside the session's server)")
    ac = sub.add_parser("actors", help="game X's actors whose name holds one of NAMES (all: none given), with pos and dist")
    ac.add_argument("--session", required=True)
    ac.add_argument("player", choices=TAGS)
    ac.add_argument("names", nargs="*")
    jn = sub.add_parser("join", help="game X joins a game from Multiplayer > Join a game, typed as a player does")
    jn.add_argument("--session", required=True)
    jn.add_argument("player", choices=TAGS)
    jn.add_argument("target", nargs="?",
                    help="a room name, an address (host or host:port) or an invite code (default: this session's own "
                         "host, 127.0.0.1:<port>, with its password)")
    jn.add_argument("--password", help="the host's join password (typed on the page; never printed)")
    jn.add_argument("--join-port", type=int, help="the host's port typed on the Port row (default: the target's own)")
    rl = sub.add_parser("relaunch", help="start a game that quit (or crashed) again; it joins the session's server")
    rl.add_argument("--session", required=True)
    rl.add_argument("player", choices=TAGS)
    rl.add_argument("--boot", help="a boot script for it (default: none, the load presses A until play)")
    rl.add_argument("--no-load", action="store_true", help="the boot script takes the title itself")
    rl.add_argument("--restore", action="store_true", help="put its save baseline back first (default: keep its save)")
    rl.add_argument("--env", action="append", default=[],
                    help="K=V for this start of the game only, after the session's own --env (it wins)")
    rl.add_argument("--solo", action="store_true",
                    help="co-op off for this start: no server (refused when the home's coop.ini sets one); state says solo")
    rl.add_argument("--save", metavar="NAME|DIR",
                    help="the game quit: slot_00..05 of both saves/save/<id> and save-work/<id> moved to "
                         "<session>/keep-slots-<time>/, then NAME's (the kit's saves/ beside the homes) or DIR's slot_00 "
                         "copied into both; refused outside the session's own test home")
    for name in ("do", "state", "shot", "checkpoint", "stop", "watchdog"):
        q = sub.add_parser(name)
        q.add_argument("--session", required=True)
        if name == "do":
            q.add_argument("player", choices=TAGS)
            q.add_argument("script", help="test script lines, ';' between them")
        elif name in ("state", "shot"):
            q.add_argument("player", nargs="?", choices=TAGS)
            if name == "state":
                q.add_argument("--since", type=int, metavar="ID",
                               help="the state_id of an earlier look: only what changed since it (default: all)")
        elif name == "checkpoint":
            q.add_argument("tag")
    at = sub.add_parser("attach", help="a session folder for games started another way, so the session tools reach them")
    at.add_argument("--session", required=True)
    for x in ("a", "b"):
        at.add_argument("--pipe-" + x, help="game %s's HOS_CONTROL name" % x.upper())
        at.add_argument("--port-" + x, type=int, help="its LICHII_COOP_PLAYTEST_PORT")
        at.add_argument("--log-" + x, help="its log file (lines, wait log)")
        at.add_argument("--commands-" + x, help="its LICHII_COOP_TEST_COMMANDS file (act, both)")
    rp = sub.add_parser("replay", help="run the calls of a call log again (docs/playtest.md, \"Kit helpers\")")
    rp.add_argument("files", nargs="*", metavar="FILE", help="call logs (default: calls.jsonl of --session)")
    rp.add_argument("--session", help="the session the games are in (needed for oot-playtest and live calls)")
    rp.add_argument("--lane", type=int, help="a test lane: the bridge ports of the player servers")
    rp.add_argument("--log-dir", default="playtest-logs", help="where checkpoint logs and shots go (as the servers' --log-dir)")
    rp.add_argument("--include-reads", action="store_true", help="also repeat the calls that only look (get_state ...)")
    rp.add_argument("--include-failed", action="store_true", help="also repeat the calls that failed the first time")
    rp.add_argument("--keep-going", action="store_true", help="go on after a call that fails (default: stop there)")
    rp.add_argument("--dry-run", action="store_true", help="list the calls, run nothing")
    rp.add_argument("--delay", type=float, default=0.0, help="s to wait between calls")
    a = p.parse_args(argv)
    if a.cmd == "replay":
        files = a.files or ([os.path.join(a.session, CALLS_FILE)] if a.session else [])
        if not files:
            p.error("replay: give a call log FILE, or --session")
        out = kit_tools.replay(files, a.session, a.lane, a.log_dir, a.include_reads, a.include_failed, a.keep_going,
                               a.dry_run, a.delay, say=lambda s: print(s, file=sys.stderr))
        print(json.dumps(out, indent=1))
        return 1 if out["failed"] else 0
    began = time.time()
    try:
        out = {"start": start, "do": do, "state": state, "shot": shot, "checkpoint": checkpoint, "stop": stop,
               "watchdog": watchdog, "quit": quit_one, "server": server_cmd, "client": client_cmd,
               "relaunch": relaunch, "join": join, "actors": actors, "attach": attach}[a.cmd](a)
    except (Exception, SystemExit) as e:
        log_call(a, False, "%s: %s" % (e.__class__.__name__, e), began)
        raise
    log_call(a, "error" not in out, out.get("error") if isinstance(out, dict) else None, began)
    print(json.dumps(out, indent=1))
    return 1 if a.cmd in ("do", "join") and "error" in out else 0


if __name__ == "__main__":
    sys.exit(main())
