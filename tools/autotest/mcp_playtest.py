"""An MCP server (stdio) that gives Claude Code the controls of a live play-test session (tools/autotest/live.py).

Register it once from the repository folder, pointing at a session started with `live.py start`:

    claude mcp add oot-playtest -- python -I tools/autotest/mcp_playtest.py --session <DIR>

The tools act on the session's two games (A and B): look (`state`), act (`act`: test script lines), see (`shot`),
checkpoint both games' shared flags (`checkpoint`) and compare them (`desync_check`). The MCP protocol is spoken by
hand (newline-delimited JSON-RPC 2.0 on stdin/stdout: initialize, tools/list, tools/call), standard library only.
"""
import argparse
import io
import math
import json
import os
import re
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import desync_check  # noqa: E402
import hookshot  # noqa: E402
import live  # noqa: E402
import kit_exits  # noqa: E402
import kit_fight  # noqa: E402
import kit_look  # noqa: E402
import kit_menu  # noqa: E402
import kit_move  # noqa: E402
import kit_needs  # noqa: E402
import kit_route  # noqa: E402
import kit_screens  # noqa: E402
import kit_session  # noqa: E402
import kit_boss  # noqa: E402
import kit_swim  # noqa: E402
import kit_setup  # noqa: E402
import kit_songs  # noqa: E402
import ocarina_notes  # noqa: E402
import scene_names  # noqa: E402
import kit_tools  # noqa: E402
import kit_wait  # noqa: E402
import kit_window  # noqa: E402
import playtest_client as pc  # noqa: E402
import playtest_helpers as ph  # noqa: E402

SCRIPT_HELP = (
    "Test script lines (tools/autotest/hookshot.py's format), ';' between them. Times are game frames (60 a second). "
    "Movement: `goto X Z TOLERANCE FRAMES` (walk to a point, metres), `toward X Z FRAMES [BUTTONS]` (walk that way, "
    "holding buttons), `stick LX LY FRAMES`, `wait FRAMES`. Buttons: `press A 8`, `hold ZL+B 30` (A B X Y L R ZL ZR "
    "PLUS MINUS UP DOWN LEFT RIGHT). Co-op test commands (need LICHII_COOP_CHEATS=1): `warp SCENE` (e.g. "
    "ForestTemple, SacredForestMeadow_Adult), `place X Y Z`, `give ITEM`, `setflag NAME VALUE`, "
    "`settime TIME` (20:00, or night, dawn, day, dusk), `kill ACTOR`, `hit ACTOR N`, `hurt N`, `chat TEXT`, `mark NAME`. No `face` or `guard` line: a written yaw is not play "
    "(turn Link with the `face` tool, which uses the stick, or set him up with `place` and a facing).")

FACE_REFUSED = ("`face` (and `guard`, which turns him the same way) is refused in act: no player can set Link's yaw. To shield, use the `guard` tool; to turn, the `face` tool (the stick) "
                "or put him there with `place` and a facing (set-up).")


def refuse_face(script):
    """Raises ValueError when a line of the act script is the test `face X Z` or `guard NAME` line (a written yaw)."""
    for line in str(script).replace(";", "\n").split("\n"):
        w = line.split("#", 1)[0].split()
        if w and w[0].lower() in ("face", "guard"):
            raise ValueError(FACE_REFUSED)

TOOLS = [
    {"name": "state", "description": "What a game shows now: map, Link's position [x,y,z] in metres, facing and "
     "camera yaw (0 = +z, 90 = +x), life and max life (quarter hearts), rupees, age, whether an event or a load is "
     "running, the A-button prompt, what co-op's menus show (`menu`: a shot leaves the co-op pages out) and the new "
     "co-op log lines since the last look. Both games without `player`. "
     "Every look has a `state_id`; pass it as `since` on the next call to get only what changed (`changed`, `removed`).",
     "inputSchema": {"type": "object", "properties": {"player": {"type": "string", "enum": ["A", "B"]},
                                                      "since": {"type": "integer", "minimum": 1}}}},
    {"name": "act", "description": "Play test script lines in one game, then return its state. " + SCRIPT_HELP,
     "inputSchema": {"type": "object", "required": ["player", "script"],
                     "properties": {"player": {"type": "string", "enum": ["A", "B"]},
                                    "script": {"type": "string"}}}},
    {"name": "shot", "description": "Screenshot one game or both: the PNG paths (open them to see the screen). "
     "Use sparingly; state is cheaper.",
     "inputSchema": {"type": "object", "properties": {"player": {"type": "string", "enum": ["A", "B"]}}}},
    {"name": "checkpoint", "description": "Write both games' shared dungeon and story flags and a screenshot of "
     "each game under a tag (letters, digits, - and _). Take one after every action that should sync, then run "
     "desync_check; open the shots for anything visible (flags alone are no proof of what a player sees).",
     "inputSchema": {"type": "object", "required": ["tag"], "properties": {"tag": {"type": "string"}}}},
    {"name": "desync_check", "description": "Compare every checkpoint of the session, `both checkpoint` and the p1/p2 "
     "`checkpoint` (the same tag in both games): the first tag where the two games' shared flags differ, and which "
     "flags.",
     "inputSchema": {"type": "object", "properties": {"all": {"type": "boolean"}, "flags_only": {"type": "boolean"}}}},
    {"name": "check_logs", "description": "Each game's new flagged co-op log lines (the p1/p2 check_logs): `games` by "
     "player, or one with `player`. Every other p1/p2 tool also answers here with a `player` (get_state, log, "
     "session_status, setup, preset and step also without one: both games).",
     "inputSchema": {"type": "object", "properties": {"player": {"type": "string", "enum": ["p1", "p2", "A", "B"]},
                                                      "since": {"type": "string", "enum": ["last_check", "boot"]},
                                                      "names": {"type": "array", "items": {"type": "string"}}}}},
    {"name": "quit_game", "description": "Close one game in the middle of the session (asked to quit, or `kill`: at "
     "once, as a crash ends it). A planned exit: the session goes on (live.py quit). An attached session's game (started "
     "elsewhere, as on PC 2) closes too, asked over its control pipe; only `kill` and `relaunch` cannot reach it.",
     "inputSchema": {"type": "object", "required": ["player"],
                     "properties": {"player": {"type": "string", "enum": ["A", "B"]}, "kill": {"type": "boolean"}}}},
    {"name": "server", "description": "Stop the session's server, or start it again (the boot's exe, port and "
     "password). The games stay open (live.py server).",
     "inputSchema": {"type": "object", "required": ["action"],
                     "properties": {"action": {"type": "string", "enum": ["stop", "start"]}}}},
    {"name": "relaunch", "description": "Start a game that quit or crashed again; it joins the session's server and "
     "keeps its save unless `restore` (live.py relaunch). `boot`: a boot script; `no_load`: the script takes the title.",
     "inputSchema": {"type": "object", "required": ["player"],
                     "properties": {"player": {"type": "string", "enum": ["A", "B"]}, "boot": {"type": "string"},
                                    "no_load": {"type": "boolean"}, "restore": {"type": "boolean"}}}},
    {"name": "client", "description": "A third player: `start` joins the session's server with a coop_test client "
     "(a player named `name`, default p3, that sends presence; no game, no bridge); `stop` makes it leave. Stop and "
     "start in the middle of a fight to leave and join. At most 4; the session's end ends them (live.py client).",
     "inputSchema": {"type": "object", "required": ["action"],
                     "properties": {"action": {"type": "string", "enum": ["start", "stop"]},
                                    "name": {"type": "string"}}}},
    {"name": "wait_log", "description": "Wait until a game's log (this run of the game) has at least `min` lines "
     "matching `pattern` (a regular expression; default 1), at most `timeout_s` seconds (default 60). With `max`, "
     "also fails when more lines than that match (`max` 0: none may). A failed check stops a script (a proof's line).",
     "inputSchema": {"type": "object", "required": ["player", "pattern"],
                     "properties": {"player": {"type": "string", "enum": ["A", "B"]}, "pattern": {"type": "string"},
                                    "min": {"type": "integer", "minimum": 0}, "max": {"type": "integer", "minimum": 0},
                                    "timeout_s": {"type": "number", "minimum": 0, "maximum": 1800}}}},
    {"name": "sleep", "description": "Wait this many seconds of real time (the games run as they are: a held game "
     "stays held), e.g. while the server is down.",
     "inputSchema": {"type": "object", "required": ["seconds"],
                     "properties": {"seconds": {"type": "number", "minimum": 0, "maximum": 600}}}},
] + kit_session.TOOLS


PLAYER = {"type": "string", "enum": list(pc.PLAYERS)}
FRAMES = {"type": "integer", "minimum": 1, "maximum": 3600}
PAUSED = ("Every reply has the game's frame count; the game is paused between calls and only runs the frames a "
          "call asks for.")

# The verbs that run one test line through the bridge's `act` (docs/playtest.md, "act"). Each is checked here before
# it is sent; the bridge checks the kind again.
WORD = re.compile(r"^[A-Za-z0-9_.:+-]{1,96}$")
PARTS = ("weapon", "shield", "head", "armor", "boots", "hand")


def _word(args, key):
    v = str(args.get(key, ""))
    if not WORD.match(v):
        raise ValueError("%s: letters, digits and _ . : + - only (no spaces)" % key)
    return v


def _ident(args):
    """The optional actor `id` of kill and hit (the number get_world gives, or its 0x address) as an integer, or None.
    It needs the actor's name beside it (the walk checks both); 0 and numbers past 64 bits are refused."""
    v = args.get("id")
    if v is None or v == "":
        return None
    if isinstance(v, bool) or not isinstance(v, (int, str)):
        raise ValueError("id: the number get_world gives (or its 0x address)")
    try:
        n = v if isinstance(v, int) else int(v.strip(), 0)
    except ValueError:
        raise ValueError("id: the number get_world gives (or its 0x address)")
    if not 0 < n < 2 ** 64:
        raise ValueError("id: the number get_world gives (more than 0, less than 2^64)")
    return n


def _need_id(args):
    n = _ident(args)
    if n is None:
        raise ValueError("id: the number get_world gives (with `name`, the name it gives for that id)")
    return n


def _button(args, default="Y"):
    b = str(args.get("button", default)).upper()
    if b not in pc.BUTTONS:
        raise ValueError("button: one of " + " ".join(pc.BUTTONS))
    return b


def _since(args):
    """The `since` of get_state and state: the state_id of an earlier look (a whole number from 1), or None."""
    v = args.get("since")
    if v is None:
        return None
    if isinstance(v, bool) or not isinstance(v, int) or v < 1:
        raise ValueError("since: the state_id of an earlier look (a whole number, 1 or more)")
    return v


def _bounded(args, key, default, lo, hi):
    if key not in args:
        return default
    v = _num(args, key, lo, hi)
    return float(v) if "." in v else int(v)


def _num(args, key, lo=None, hi=None):
    try:
        v = float(args[key])
    except (KeyError, TypeError, ValueError):
        raise ValueError("%s: a number" % key)
    if v != v or v in (float("inf"), float("-inf")) or (lo is not None and v < lo) or (hi is not None and v > hi):
        raise ValueError("%s: a number from %s to %s" % (key, lo, hi))
    return ("%g" % v) if v != int(v) else str(int(v))


def face_point(args):
    """The (x, z) a `place` turns Link to: `face_x` and `face_z`, or a point 1 m from the place along `facing` degrees
    (0 = +z, 90 = +x). The two ways together, or half of the first, are refused."""
    has_pt = "face_x" in args or "face_z" in args
    if has_pt and "facing" in args:
        raise ValueError("facing, or face_x and face_z: not both")
    if has_pt:
        if "face_x" not in args or "face_z" not in args:
            raise ValueError("face_x and face_z come together")
        return float(_num(args, "face_x")), float(_num(args, "face_z"))
    deg = math.radians(float(_num(args, "facing", -360, 360)))
    return float(_num(args, "x")) + math.sin(deg), float(_num(args, "z")) + math.cos(deg)


TO_TITLE_FRAMES = 3600   # the drive itself gives up after 25 s of game time; this is the outer limit
TO_TITLE_LOOK = 30


def _name_text_box(c, e):
    """A give refused or lost while a text box is open: say that the box is the thing to close."""
    try:
        screen = pc.game_of(c.state()).get("screen")
    except (pc.BridgeError, OSError):
        return
    if isinstance(screen, dict) and screen.get("name") == "talk":
        e.args = ("%s\nA text box is open: close it (press A or B until `screen.name` is not talk, or `talk` with a "
                  "reply at its choices), then give again." % e,)


def _to_title(c):
    r = c.to_title()
    used = 0
    while not r.get("on_title") and r.get("going") and used < TO_TITLE_FRAMES:
        c.step(TO_TITLE_LOOK)
        used += TO_TITLE_LOOK
        r = c.to_title(report=True)
    if r.get("on_title"):
        return {"ok": True, "on_title": True, "frames": used}
    return {"ok": False, "on_title": False, "frames": used, "going": bool(r.get("going")), "end": r.get("end")}


def act_line(name, args):
    """The one test line a verb tool sends (None: not a verb tool)."""
    if name == "kill":
        who = _ident(args)
        return "kill %s%s" % ("%d " % who if who else "", _word(args, "actor"))
    if name == "hit":
        who = _ident(args)
        return "hit %s%s %s%s" % ("%d " % who if who else "", _word(args, "actor"), _num(args, "amount", 1, 80),
                                  " real" if args.get("real") else "")
    if name == "hurt":
        return "hurt " + _num(args, "quarter_hearts", 1, 80)
    if name == "place":
        return "place %s %s %s" % (_num(args, "x"), _num(args, "y"), _num(args, "z"))
    if name == "wear":
        part = str(args.get("part", ""))
        if part not in PARTS:
            raise ValueError("part: one of " + ", ".join(PARTS))
        return "wear %s %s" % (part, _word(args, "name"))
    if name == "dress":
        part = str(args.get("part", "all"))
        if part not in PARTS + ("all",):
            raise ValueError("part: one of all, " + ", ".join(PARTS))
        return "dress " + part
    if name == "assign":
        return "assign " + ph.button_item(_word(args, "item"))
    if name == "chat":
        text = str(args.get("text", ""))
        if not text.strip() or len(text) > 200 or any(ord(c) < 32 or c in ";#" for c in text):
            raise ValueError("text: 1 to 200 characters, no new line, ';' or '#'")
        return "chat " + text
    if name == "menu":
        page = str(args.get("page", ""))
        if page in hookshot.MENU_WORDS:
            return "menu " + page
        if page.startswith("open ") and page[5:] in hookshot.MENU_PAGES:
            return "menu " + page
        raise ValueError("page: one of %s, or `open PAGE` (nothing pressed) with PAGE one of %s"
                         % (", ".join(hookshot.MENU_WORDS), ", ".join(hookshot.MENU_PAGES)))
    if name == "set_time":
        return "settime %d" % kit_setup.time_of_day(args.get("time"))
    return None


ACT_NOTE = ("Needs a test-runner start with cheats on (the bridge refuses otherwise). It reaches the other players' games, so "
            "use it on the test server only. The game does it on its next frames: step a few, then get_state.")
ACT_TOOLS = [
    {"name": "kill", "description": "Kill an enemy actor: `actor` is its NAME from get_world. With no `id` the game "
     "takes the nearest actor of that name with a life. With `id` (the id get_world gave, or its 0x address) it takes "
     "exactly that actor, and refuses when no actor with that id and that name is there any more (it never falls back "
     "to another of the name); an id is refused in solo. Up to 12 frames pass while it waits for the game's answer: "
     "ok, `refused: actor 7 (NAME) is gone`, or `unknown: no result after 12 frames`. With an `id`, `ok` also needs "
     "the actor seen dead within `wait_frames` more frames (default 36, a guess: S8 saw one die only after Link came "
     "near it); else `struck: ...` with `died` false. " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["actor"],
                     "properties": {"actor": {"type": "string"}, "id": {"type": ["integer", "string"]},
                                    "wait_frames": {"type": "integer", "minimum": 0, "maximum": 600}}}},
    {"name": "hit", "description": "Hit an actor for N quarter hearts: `actor` is its NAME from get_world. `id` and the "
     "answer are as for kill (no `id`: the nearest of that name with a life; up to 12 frames pass). `real`: as a hit "
     "record through the game's damage step, so a boss's own hit reaction runs (Phantom Ganon's phase change); "
     "refused while no sword or arrow could hit that boss, with what to wait for (Phantom Ganon inside a painting, "
     "'Run'). `ok` only when a life fell (`life_before`, `life`, and `move_before` / `move` from the log); "
     "`no effect: life 42 -> 42` when the game did not take it. " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["actor", "amount"],
                     "properties": {"actor": {"type": "string"}, "id": {"type": ["integer", "string"]},
                                    "amount": {"type": "integer", "minimum": 1, "maximum": 80},
                                    "real": {"type": "boolean"}}}},
    {"name": "hurt", "description": "Hurt Link for N quarter hearts (a hit from a metre east). " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["quarter_hearts"],
                     "properties": {"quarter_hearts": {"type": "integer", "minimum": 1, "maximum": 80}}}},
    {"name": "place", "description": "Put Link at a point (x, y, z in metres). With `facing` (degrees: 0 = +z, "
     "90 = +x) or `face_x` and `face_z` (a point to look at) he is also turned that way, so a chest or a talk needs "
     "no walk or guess; then 4 frames pass and the reply has `placed` and `faced`. " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["x", "y", "z"],
                     "properties": {"x": {"type": "number"}, "y": {"type": "number"}, "z": {"type": "number"},
                                    "facing": {"type": "number", "minimum": -360, "maximum": 360},
                                    "face_x": {"type": "number"}, "face_z": {"type": "number"}}}},
    {"name": "wear", "description": "Set what Link wears in a slot (`part`: weapon, shield, head, armor for the tunics, boots, hand; the flags only, `dress` "
     "puts it on). To put on the Goron tunic: wear {part: armor, name: Armor_Adult_Goron}, then dress {part: armor}. " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["part", "name"],
                     "properties": {"part": {"type": "string", "enum": list(PARTS)}, "name": {"type": "string"}}}},
    {"name": "dress", "description": "Put on what `wear` set, through the game's own equip call. " + ACT_NOTE,
     "inputSchema": {"type": "object", "properties": {"part": {"type": "string", "enum": ["all"] + list(PARTS)}}}},
    {"name": "assign", "description": "Put an item on a button (Bow, Hookshot, Hammer, SlingShot, Bomb, ...). " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["item"], "properties": {"item": {"type": "string"}}}},
    {"name": "chat", "description": "Send a chat message as this player (1 to 200 characters; no ';', '#' or new "
     "line). " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["text"], "properties": {"text": {"type": "string"}}}},
    {"name": "menu", "description": "Co-op's menu, without pressing through it: `page` customize (the Customize "
     "page), close, host (press Host on the port and password the session started with), leave, main, paste, window (the "
     "Squadala window, Longshot's own, with no key and no focus; close shuts it; a game built before this word refuses it), or "
     "`open PAGE` (show any page of the Multiplayer tab, nothing pressed, e.g. `open join`, `open set-hosting`). "
     "get_state's `coop_menu` "
     "member says which co-op page is open and `menu` its rows (a screenshot leaves the co-op pages out); neither "
     "sees the game's own pause screen (use screenshot). " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["page"],
                     "properties": {"page": {"type": "string"}}}},
    {"name": "set_time", "description": "Set this game's time of day, through the game's own time set (what the Sun's "
     "Song calls), solo or in a session. `time`: a 24 hour clock time (\"20:00\", \"23:30:15\"), seconds since "
     "midnight, or night (00:00), midnight, dawn (06:00), day or noon (12:00), dusk (18:00). Stalchildren rise in "
     "Hyrule Field at night: warp to HyruleField_Child with the entrance HyruleField_FrontOfKakarikoVillage (open grass "
     "outside Kakariko; a warp with no entrance lands in the Kokiri-side tunnel), set the time, step about 600 frames. "
     "On a guest the host's clock takes over again: set it in the host's game. The set remakes the area as any time "
     "change does. " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["time"],
                     "properties": {"time": {"type": ["string", "integer"]}}}},
]

# The helpers of playtest_helpers.py as tools: a few calls in one, each bounded to 120 frames, each saying why it stopped.
# They take the `name` (and the `id`, else the nearest of that name) get_world gave for the actor and look it up again on every leg and every press.
ACTOR_ARGS = {"id": {"type": ["integer", "string"]}, "name": {"type": "string"}}
HELPER_NOTE = ("At most 120 frames pass (`max_frames` lowers it). The actor is looked up in the world list on every leg: it "
               "stops with `gone` when the id is not there any more or has another name, and never goes for another "
               "actor of that name. It needs the world list (none on the title or in a load): without one it says why. "
               "It acts on this game only: step the other game by the same frames yourself.")
HELPER_TOOLS = [
    {"name": "go_to_actor", "description": "Walk Link to an actor, in legs of a few metres. `id` and `name` are the ones "
     "get_world gave. Stops near it (arrived), or says why: gone, stuck (no 0.3 m closer over 60 frames; `moved_m` is how "
     "far Link went), timed out, scene changed, loading, event. " + HELPER_NOTE,
     "inputSchema": {"type": "object", "required": ["name"],
                     "properties": dict(ACTOR_ARGS, near_m={"type": "number", "minimum": 0.5, "maximum": 10},
                                        max_frames={"type": "integer", "minimum": 1, "maximum": 120})}},
    {"name": "face", "description": "Turn Link toward an actor (`id` and `name` from get_world), or toward a point "
     "(`x` and `z`, no name), with light pushes of the left stick, until his facing is within 10 degrees (12 pushes of "
     "2 frames at most). `turn` says the pushes, the degrees left and how far he stepped.",
     "inputSchema": {"type": "object", "properties": dict(ACTOR_ARGS, x={"type": "number"}, z={"type": "number"})}},
    {"name": "attack", "description": "go_to_actor, face it, then press a button (the sword; `button` Y by default: "
     "Longshot's attack button) in rounds until its life is 0 or the frames run out. Returns `result` "
     "(dead, gone, alive, or stopped with `stopped` saying why) and its life before and after. " + HELPER_NOTE,
     "inputSchema": {"type": "object", "required": ["name"],
                     "properties": dict(ACTOR_ARGS, button={"type": "string", "enum": list(pc.BUTTONS)},
                                        max_frames={"type": "integer", "minimum": 1, "maximum": 120})}},
    {"name": "guard", "description": "Shield up at an actor (`name`, or `id` + `name`): turns to it with the stick, then "
     "holds ZL (lock-on and shield) for `frames` (60; 120 at most). The way to guard: `act` refuses the `guard` line. "
     "It acts on this game only.",
     "inputSchema": {"type": "object", "required": ["name"],
                     "properties": dict(ACTOR_ARGS, frames={"type": "integer", "minimum": 1, "maximum": 120})}},
    {"name": "use_item", "description": "Put an item on a button (`assign`), press that button, and say what changed in "
     "the state (life, rupees, event, prompt, equips, inventory). `button` is the one pressed: ZR by default, the "
     "button `assign` puts the item on (Y is the sword). About 14 frames pass. " + ACT_NOTE,
     "inputSchema": {"type": "object", "required": ["item"],
                     "properties": {"item": {"type": "string"}, "button": {"type": "string", "enum": list(pc.BUTTONS)}}}},
    {"name": "talk", "description": "Talk to whoever the A prompt names (or, with `id` and `name` from get_world, when no "
     "prompt shows yet, walk to that actor and face it first): press A, read the speakers and the reply buttons the "
     "game shows, press A to go on, and when buttons show pick the next of `reply` (a text, or a list: one per set of "
     "buttons, in order; Down to it, then A). With no reply left it stops and lists the buttons, the talk left open: "
     "call again with `reply` and `since` (from that answer) to go on, no new A. With no prompt nothing is pressed. "
     "Returns `speakers`, `boxes` [{speaker, text, markup, raw}], `choices`, `picked`, `since`, `done` (the talk "
     "ended) or `result` saying why it stopped. A box's `text` is its words with the game's markup cut out (a variable stays as `{Name}`; `raw` "
     "keeps the whole when something was cut); `speaker` is null only when the game shows no name. `boxes` is empty "
     "without patch 0042 (take a screenshot to read it). A shop's item list is not buttons: move to the item "
     "yourself (press), then talk with since. At most `max_boxes` boxes (20); it keeps going while boxes come and "
     "gives up after 1200 frames with nothing new (7200 in all). It acts on this game only.",
     "inputSchema": {"type": "object",
                     "properties": dict(ACTOR_ARGS,
                                        reply={"anyOf": [{"type": "string", "maxLength": 200},
                                                         {"type": "array", "maxItems": 8,
                                                          "items": {"type": "string", "maxLength": 200}}]},
                                        since={"type": "integer", "minimum": 0},
                                        max_boxes={"type": "integer", "minimum": 1, "maximum": 60})}},
    {"name": "get_text", "description": "The texts the game set in its text panes since `since` (the `last` of an "
     "earlier get_text; 0: the last 256 kept), oldest first: {hooked, last, lost, texts: [{seq, frame, layout, pane, "
     "text, length, cut, markup}]}. `layout` keeps one layout (a talk is MessageDialog_00: T_Name_00 the "
     "speaker; its reply buttons PaMessageBtn_00, one T_Btn_00 set per button). Bytes that are not plain text (the game's markup) show as "
     "JSON \\u escapes and set `markup`. Read only; no frame runs.",
     "inputSchema": {"type": "object",
                     "properties": {"since": {"type": "integer", "minimum": 0},
                                    "layout": {"type": "string", "maxLength": 64}}}},
    {"name": "open", "description": "As talk, for a chest or a door: press A when the `prompt` says there is something to "
     "open; with no prompt nothing is pressed.", "inputSchema": {"type": "object", "properties": {}}},
    {"name": "interact", "description": "go_to_actor to within 1 m (`near_m`), face it, then as talk: press A only when "
     "the `prompt` says an action is there. `walk` is go_to_actor's answer; a walk or turn that did not get there says "
     "why and presses nothing. " + HELPER_NOTE,
     "inputSchema": {"type": "object", "required": ["name"],
                     "properties": dict(ACTOR_ARGS, near_m={"type": "number", "minimum": 0.5, "maximum": 10},
                                        max_frames={"type": "integer", "minimum": 1, "maximum": 120})}},
]

MOVE_NOTE = (" Each ends with a `look`. It acts on this game only (in a pair, the other game runs the same frames).")
MOVE_TOOLS = [
    {"name": "shoot", "description": "Take out an aimed item and fire it at a target the way a player aims: `assign` "
     "puts the item on ZR, Link turns to the target with the stick and ZL puts the camera behind him, ZR is held 60 frames to "
     "draw, then a stick turns the view until the target is under the reticle (from the state's `view`; which stick and "
     "which way is learnt by a small push of each), ZR is held 30 more, the aim is checked again, ZR is let go (the boomerang: B with ZR held), and the "
     "target is watched for `watch_frames`. `tilt_frames` (+ up, - down) tilts by hand after the aim. "
     "The target is `id` + `name` (from get_world) or a point `at` [x, y, z]. `result`: hit (its life fell, it died or "
     "left the list), changed (another field it shows changed), miss (the ammo went down, the target did not change), "
     "fired (a point, or the watch was cut short: NOT a hit, nothing judged it), not shown (boomerang, hookshot, longshot "
     "or another item with no ammo count, and no change seen: no proof that it even left Link, take a screenshot), not fired (`why` always says it: no ammo, a help box, not Link's item, "
     "no answer from the game), "
     "not aimed (the view could not be turned onto it; Y puts the item away, no shot) or a stop. `aim` has the world "
     "yaw and pitch from Link to the target, the stick used, the turns and the last `error` on the screen. `assist` "
     "true adds the test `aim X Y Z` line: a shot whose flight is within 4 degrees and 0.5 m of the target is moved sideways onto "
     "its line (a nudge; farther off it is left alone). To fire AT A CHOSEN MOMENT give `on_log` (a text the co-op log "
     "writes then, such as an anim name): the shot is drawn and aimed, held on the target until a new log line has "
     "that text, then `delay_frames` more, then let go (`cue`: seen, waited_frames). `log_player` A or B reads the other "
     "game's log. No such line in `cue_frames`: not fired. It answers within `budget_s` seconds (default 45), however "
     "slow the games: past it the item is put away (`not fired`), and a game that does not answer is let go, not held. "
     "`item` fire_arrow, ice_arrow and light_arrow are the bow's magic arrows. " + ACT_NOTE
     + MOVE_NOTE,
     "inputSchema": {"type": "object", "required": ["item"], "properties": dict(
         ACTOR_ARGS, item={"type": "string", "enum": list(kit_move.ITEMS)},
         at={"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
         assist={"type": "boolean"}, tilt_frames={"type": "integer", "minimum": -60, "maximum": 60},
         watch_frames={"type": "integer", "minimum": 4, "maximum": 240},
         on_log={"type": "string"}, log_player={"type": "string", "enum": ["A", "B"]},
         delay_frames={"type": "integer", "minimum": 0, "maximum": 600},
         cue_frames={"type": "integer", "minimum": 2, "maximum": 1800},
         budget_s={"type": "number", "minimum": 10, "maximum": 600})}},
    {"name": "return_balls", "description": "Send a boss's sword-returnable balls back (Ganondorf's light and charge "
     "balls, Phantom Ganon's: any `..._Bullet_LightBall` / `..._Bullet_ChargeLightBall`): turns to the boss (`name`, or "
     "`id` + `name`) with the stick, waits for a ball coming at OUR Link (one aimed at another player is left), presses "
     "the sword (Y) `lead_frames` before it is `reach_m` from his chest, and watches it, until `count` balls. Real "
     "presses only: nothing is written, no hit is forced. `balls` has each one's `result`: returned (it turned back), hit "
     "(Link lost life) or missed (it went by or never turned), with the swing's `swing_distance_m` and `eta_frames`; "
     "`returned` / `missed` / `hit` count them. Misses with the ball past: raise `lead_frames`; swings that are over "
     "before it arrives: lower it. `result`: done, time (`max_frames` 3600, or `budget_s` 45: call again) or stopped "
     "(with why). The games run at full speed until a ball comes; `waited` has the frames a second of that. "
     "`shots`: every boss shot seen, {name: [how many, nearest metres]} (another player's too). NOT for Ganondorf: "
     "two tries failed in a game (12-23: the swing came and the ball still hit Link): use the test `hit`. " + MOVE_NOTE,
     "inputSchema": {"type": "object", "required": ["name"], "properties": dict(
         ACTOR_ARGS, count={"type": "integer", "minimum": 1, "maximum": 20},
         max_frames={"type": "integer", "minimum": 1, "maximum": 36000},
         lead_frames={"type": "integer", "minimum": 0, "maximum": 30},
         reach_m={"type": "number", "minimum": 1, "maximum": 6},
         budget_s={"type": "number", "minimum": 10, "maximum": 600})}},
    {"name": "shoot_moving", "description": "Shoot at a MOVING actor or boss part (`id` + `name`): draws as `shoot` does, "
     "then follows it with the stick, a look every 2 held frames (12 while `on_log` has not come), aims where it will be when "
     "the shot arrives, and lets go when that point crosses the reticle within `radius_m` (0.4). The list has only an actor's own place (often its base): "
     "`up_m` and `toward_m` (metres over the place, and from it toward Link) shift the aim to a part. "
     "`on_log` / `log_player` as in `shoot`: no shot before that line; it waits `cue_frames` (1200) for it, `track_frames` "
     "(900) count after it, and a longer wait needs a longer `budget_s` too. `speed_m` (metres a frame) and `lead_frames` correct "
     "a shot that passes behind (`speed_note` says when the speed is a guess); `assist` nudges it 4 degrees at most. "
     "`result`: hit (life fell), stunned (a stun or down move began), `no effect` (it took nothing: `reason` has its life "
     "and move before and after), not aimed, not fired, fired (not judged), not shown (hookshot, boomerang: no count). "
     "`aim`: the nearest it came, `guess_off_m` how far its last guess of the target's path was off. Morpha's core is "
     "Enemy_DungeonBoss_Morpha (life 48), not _Morpha_Tentacle. NOT for Bongo's hand, Morpha's core or Gohma's eye: two "
     "tries each failed in a game (12-23: arrows stopped short, the hook went past, her move never came): use the test `hit`. " + ACT_NOTE
     + MOVE_NOTE,
     "inputSchema": {"type": "object", "required": ["item", "name"], "properties": dict(
         ACTOR_ARGS, item={"type": "string", "enum": list(kit_boss.SPEED) + list(kit_boss.SPEED_GUESS)},
         up_m={"type": "number", "minimum": -20, "maximum": 20}, toward_m={"type": "number", "minimum": -20, "maximum": 20},
         radius_m={"type": "number", "minimum": 0.05, "maximum": 5}, speed_m={"type": "number", "minimum": 0.05, "maximum": 10},
         lead_frames={"type": "integer", "minimum": -30, "maximum": 60}, assist={"type": "boolean"},
         on_log={"type": "string"}, log_player={"type": "string", "enum": ["A", "B"]},
         track_frames={"type": "integer", "minimum": 10, "maximum": 3600},
         cue_frames={"type": "integer", "minimum": 10, "maximum": 14400},
         watch_frames={"type": "integer", "minimum": 4, "maximum": 240},
         budget_s={"type": "number", "minimum": 10, "maximum": 600})}},
    {"name": "reflect", "description": "Take a Twinrova beam on the Mirror Shield: turns to the boss (`id` + `name`), "
     "holds ZL before the beam comes, and turns to whichever watched sister starts one. `to` (part of the other sister's name): "
     "while the beam is on the shield, turn toward her to send it into her (without it both are watched, no turn; seen 12-23: "
     "ZL locks Link on the shooter and `to` turned him not at all). `beams`: how many to take before the answer "
     "(3 of one kind charge the shield on the joined Twinrova: she shoots bullets, counted when they come near Link; "
     "`blocked`: ended with no life lost, `bullets`: each one and how near it came; she shoots at one player, so hold it "
     "with the one she aims at). Three took more than 180 s in a game (12-23): when the answer comes before the last one, call "
     "it again; the third brought her down over two calls. `result`: hit, stunned, `no effect` (says whether the beam "
     "bounced off at all, and lives and moves before and after), hurt, no beam, not shielded (no Mirror Shield worn). "
     "`beam_off`: how many degrees off the shooter Link was at each beam's start (he turns to her again between beams). "
     "`steer`: degrees each stick turned Link with the shield up." + MOVE_NOTE,
     "inputSchema": {"type": "object", "required": ["name"], "properties": dict(
         ACTOR_ARGS, to={"type": "string"}, beams={"type": "integer", "minimum": 1, "maximum": 10},
         max_frames={"type": "integer", "minimum": 60, "maximum": 7200},
         budget_s={"type": "number", "minimum": 10, "maximum": 600})}},
    {"name": "bomb_mouth", "description": "King Dodongo: the game runs until the boss (`id` + `name`) BEGINS a move whose "
     "name starts with `on_move` (Inhale), then Link turns to it, takes a bomb out and throws it. Stand him 4 to 6 m in "
     "front first. `out_frames` (30): from the press to the throw; `strength`: the stick at the throw. `result`: hit, "
     "stunned (Down), `no effect` (`move_at_throw`, and life and move before and after; it says when the throw was late), "
     "not thrown (no such move, no bombs). Needs --session (the moves come from its log). " + ACT_NOTE + MOVE_NOTE,
     "inputSchema": {"type": "object", "required": ["name"], "properties": dict(
         ACTOR_ARGS, on_move={"type": "string"}, out_frames={"type": "integer", "minimum": 4, "maximum": 200},
         strength={"type": "number", "minimum": 0, "maximum": 1},
         max_frames={"type": "integer", "minimum": 60, "maximum": 36000},
         budget_s={"type": "number", "minimum": 10, "maximum": 600})}},
    {"name": "climb", "description": "Climb a ladder or vines: the stick held up (`up` true, the default) or down, a "
     "look every 8 frames, until Link's height reaches `to_y` (metres), or with no `to_y` until it stops moving (the "
     "top or the bottom). `face_x`/`face_z`: turn to the wall first and lean into it to grab on; going down with an A "
     "prompt presses A first. `result`: arrived, stopped (the top or bottom), stuck (the height did not move for 4 "
     "looks: not on it, or something in the way), not climbing (Link moved across, not up: walking, not on the wall), "
     "or a stop (hurt: a Skulltula on the vines, an event, a scene change, timed out). `trace` is [frames, height]."
     + MOVE_NOTE,
     "inputSchema": {"type": "object", "properties": {
         "up": {"type": "boolean"}, "to_y": {"type": "number"}, "face_x": {"type": "number"},
         "face_z": {"type": "number"}, "max_frames": {"type": "integer", "minimum": 8, "maximum": kit_move.MAX_FRAMES}}}},
    {"name": "push", "description": "Grab a block (`id` + `name` from get_world) and push it, or `pull` it, "
     "`distance_m` metres or `steps` (each asks 0.75 m; the game moves a block by its own step, e.g. 1.5 m for the Deku "
     "Tree basement block, so read `moved_m`) along world yaw `yaw`, the way the block goes (0 = +z, 90 = +x; "
     "none: the compass way nearest to Link's side of it, away from him, or toward him with `pull`; give it for a block "
     "not square to the compass). Link walks to the face, "
     "steps onto its middle line (the game offers Grab only within about 0.1 m of it, feet 0 to 0.25 m above the "
     "block's base), turns square, leans until A offers \"Grab\", holds A 30 frames, pushes with A held, lets go. "
     "`result`: pushed, pulled, no prompt (`grab` and `reason` say where he stood), not grabbed, stuck (grabbed, but it "
     "did not move for 48 frames: blocked or at its end), slipped, stopped (a move was refused; no frame ran), not "
     "reached (the walk to the face stopped), gone, or a stop. `moved_m` is how far the block really went, measured "
     "after the let-go. Needs the world list." + MOVE_NOTE,
     "inputSchema": {"type": "object", "required": ["id", "name"], "properties": dict(
         ACTOR_ARGS, distance_m={"type": "number", "minimum": 0.1, "maximum": 20}, yaw={"type": "number"},
         steps={"type": "integer", "minimum": 1, "maximum": 20}, pull={"type": "boolean"},
         max_frames={"type": "integer", "minimum": 8, "maximum": kit_move.MAX_FRAMES})}},
    {"name": "jump", "description": "Run straight at (`x`, `z`) at full stick so Link jumps off the edge by himself (a "
     "run off a ledge jumps; a walk only drops), with no side steps, until he is on the ground near the point. "
     "`land_y` is the far side's height. `result`: landed, fell (on the ground over 1 m below `land_y`), respawned "
     "(put back: a pit or a void), stuck (no nearer for 4 looks on the ground: a wall, or no jump there; a fall past the point is not stuck), stopped (a move was "
     "refused: no camera; no frame ran), or a stop (an event, a "
     "scene change, timed out). `airborne` says whether the height moved on the way; `trace` is [frames, x, y, z]."
     + MOVE_NOTE,
     "inputSchema": {"type": "object", "required": ["x", "z"], "properties": {
         "x": {"type": "number"}, "z": {"type": "number"}, "land_y": {"type": "number"},
         "tolerance": {"type": "number", "minimum": 0.2, "maximum": 5}, "max_frames": {"type": "integer", "minimum": 4,
                                                                                    "maximum": kit_move.MAX_FRAMES}}}},
]

SWIM_NOTE = (" The state's `swimming` (Link's action verb Swim or WaterDive) and `riding` (the ride module's read) "
             "decide it; null there gives `no read`." + MOVE_NOTE)
SWIM_TOOLS = [
    {"name": "swim", "description": "Swim on the surface to (`x`, `z`): the stick toward the point while the state's "
     "`swimming` stays true. `result`: arrived, stuck (no nearer for 4 looks), left (out of the water), not swimming "
     "(start in the water), no read, or a stop (hurt, an event, a scene change, timed out). `trace` is [frames, x, y, z]."
     + SWIM_NOTE,
     "inputSchema": {"type": "object", "required": ["x", "z"], "properties": {
         "x": {"type": "number"}, "z": {"type": "number"}, "tolerance": {"type": "number", "minimum": 0.2, "maximum": 5},
         "max_frames": {"type": "integer", "minimum": 8, "maximum": kit_swim.MAX_FRAMES}}}},
    {"name": "dive", "description": "Dive from the water's surface: `button` (A by default; not proven on this build) "
     "pressed, then `frames` frames watched. `result`: dived (Link went 0.5 m or more below the surface; `depth_m`), "
     "no dive, not swimming, no read, or a stop. `verbs` lists the action verbs seen." + SWIM_NOTE,
     "inputSchema": {"type": "object", "properties": {
         "button": {"type": "string"}, "frames": {"type": "integer", "minimum": 8, "maximum": 240}}}},
    {"name": "mount", "description": "Get on Epona: walk to the nearest Animal_Epona_Adult (or `id` + `name` from "
     "get_world) within 1.5 m, turn to her, A, then wait for `riding`; two tries. `result`: mounted, already riding, "
     "no horse (none in the world list: adult Link in Hyrule Field or Lon Lon Ranch, or call her with Epona's Song), "
     "not reached, not mounted, no read. Needs the world list." + SWIM_NOTE,
     "inputSchema": {"type": "object", "properties": dict(ACTOR_ARGS, max_frames={
         "type": "integer", "minimum": 30, "maximum": kit_swim.MAX_FRAMES})}},
    {"name": "ride", "description": "Ride Epona to (`x`, `z`): the stick toward the point while `riding` stays true; "
     "`spur` presses A before each push (a carrot); without it A follows a look with no progress (`spurs`). Progress is judged by the horse's place in the world list "
     "(`pos_from`: horse, or link when she is not listed); `horse_pos` and `move` (reads, stick) show what moved. On her the spur is A with the stick and each push a `move`, its stick re-aimed at every pad read (the camera turns with her: #401; `steer`: move). `stuck` also when she moved under 0.5 m in 60 frames (a wall, a ledge). "
     "`result`: arrived, stuck, left (off the horse), not riding, no read, or a stop. `trace` is [frames, x, y, z]."
     + SWIM_NOTE,
     "inputSchema": {"type": "object", "required": ["x", "z"], "properties": {
         "x": {"type": "number"}, "z": {"type": "number"}, "spur": {"type": "boolean"},
         "tolerance": {"type": "number", "minimum": 0.5, "maximum": 10},
         "max_frames": {"type": "integer", "minimum": 8, "maximum": kit_swim.MAX_FRAMES}}}},
    {"name": "dismount", "description": "Get off Epona: no stick until the horse stands (up to 240 frames; "
     "`settled`), B for 12 frames, then up to 120 frames for `riding` false; then the same with A (`buttons`, `prompts`, `verbs`). `result`: dismounted, still riding, not riding, no read." + SWIM_NOTE,
     "inputSchema": {"type": "object", "properties": {}}},
]

# One game's tools (--player): that game's play-test bridge (docs/playtest.md, "Bridge protocol").
PLAYER_TOOLS = [
    {"name": "get_state", "description": "This game's state: scene and room, Link's position [x,y,z] in metres, "
     "facing and camera yaw (degrees: 0 = +z, 90 = +x), life and max life (quarter hearts), rupees, age, equips, `assigned` (the item on the button, ZR, per age: child/adult), "
     "co-op status, event/loading and the A prompt, plus words: `life_word` (full, ok, low, critical), "
     "`enemy_near` (living enemies within 10 m) and `danger` (one within 4 m); the last two are null when there is "
     "no world list (solo). The inventory is NOT in the reply unless you ask: `inventory_count` says how many items "
     "are set; `inventory` true adds those entries (about 290 on a full save: 10k tokens, ask once). The nearest "
     "actors are in get_world. `menu` is what co-op's menus show as text (its Insert-menu tab: page, row names, "
     "focused row; Character Select's Customize screen: options, focused, page_no of pages): a screenshot leaves out "
     "Longshot's overlays (the co-op pages), so read `menu` instead. Every reply has a `state_id`; pass it as `since` on a later call and only what "
     "changed comes back: `changed` (dotted path: new value, e.g. `pos`, `equips.weapon`), `removed`, the `frame` "
     "and a new `state_id` (an id that is no longer kept, the last 16 are, gives the whole state and says why). "
     "`frame`, `snapshot_present` and the like are left out of a delta: they move on every look. The `inventory` "
     "is left out too (`inventory_count` changing says it did: ask for the whole state with `inventory` true). "
     + PAUSED,
     "inputSchema": {"type": "object", "properties": {"inventory": {"type": "boolean"},
                                                      "since": {"type": "integer", "minimum": 1}}}},
    {"name": "get_world", "description": "The actors near Link in this game, nearest first ({kind: enemy} lists the enemies): id, name, kind, position "
     "[x,y,z] in metres, distance, life, owner (\"server\", a player number or null = unknown), alive. `kind` and "
     "`within_m` filter; at most `limit` (50 by default, 200 at most) come back, with `matched` and `truncated`. The "
     "list exists only while the games are connected and sharing: an EMPTY list with a `why` is not 'nothing here'. "
     "Read `why`. `kill` and `hit` take the `name`, and with the `id` the exact actor (not in solo). `exits` are the "
     "ways out of the scene, nearest first (`recorded`: walked before, with `to_scene`; `entrance`: the game's start "
     "point by a loading zone, where it leads not known yet); `exits_note` says more. No frame passes.",
     "inputSchema": {"type": "object", "properties": {"kind": {"type": "string", "enum": list(pc.KINDS)},
                                                       "within_m": {"type": "number", "minimum": 0},
                                                       "limit": {"type": "integer", "minimum": 1, "maximum": 200}}}},
    {"name": "look", "description": "ONE call for the whole situation, as short text (about 20 to 40 lines, no picture): "
     "scene, Link (age, life, place, facing, sword and shield, ammo), doors, enemies (life, metres, world yaw and "
     "ahead/left/right/behind), chests, switches, items, NPCs near, a running event, what A and B would do, and what "
     "CHANGED since your last look. Yaw is the one `move` and `walk_to` use (0 = +z, 90 = +x). The text of a text box "
     "and the C buttons are not readable through the kit yet and it says so. " + PAUSED,
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "wait_until", "description": "Let the game run (at full speed, a look about every 8 frames) until `what` happens, then reply with "
     "`met`, why it stopped and a `look` text. `what`: event_over, scene_changed, enemy_dead (with `id` from look), "
     "enemies_clear (none alive within 10 m), on_ground (height steady for two looks), prompt (A has something to do) or "
     "condition (with `condition`, as step_until). It stops early, and says so in `stopped`, when Link is hurt, dies, "
     "a scene loads, or an event starts (unless that is what you wait for). One call instead of a step loop. " + PAUSED,
     "inputSchema": {"type": "object", "required": ["what"], "properties": {
         "what": {"type": "string", "enum": list(kit_wait.WHATS)}, "id": {"type": ["integer", "string"]},
         "condition": {"type": "string"}, "max_frames": {"type": "integer", "minimum": 1, "maximum": kit_wait.MAX_FRAMES}}}},
    {"name": "go_to", "description": "Walk to a place and end with a `look`. Give ONE of: `place` (a position name from the "
     "scene's recorded data, tools/playtest/data; it walks the recorded routes, nearest start within 6 m, else a "
     "straight line and says so), `id` + `name` (an actor, as go_to_actor), or `x` + `z`. With `scene` (another "
     "scene's name, as get_state gives it) it first walks there through the recorded exits (get_world `exits`), one "
     "loading zone after another, then to `place` or `x` + `z` of that scene if given; `hops` and `legs` say each "
     "step. Stops early and says why: a scene change (through a door: that is the way out), a load, an event, hurt, "
     "a walk that got nowhere (`blocked`: water, ledge, door, fence, object or wall, with what said so), the "
     "recorded stuck-spot note if there is one. It does not climb, jump or read the game's collision. " + HELPER_NOTE,
     "inputSchema": {"type": "object", "properties": dict(ACTOR_ARGS, place={"type": "string"}, x={"type": "number"},
                                                          z={"type": "number"}, near_m={"type": "number"},
                                                          scene={"type": "string"})}},
    {"name": "record_route", "description": "Save a played walk as a route for the next tester. `action` start (begin "
     "sampling Link's place from every reply of this game), save (needs `name`, lowercase words with hyphens, and an "
     "optional `note`; writes tools/playtest/data/<scene>.json with points named NAME-1, NAME-2 ...; a point is kept "
     "every 2 m) or cancel. Walk with walk_to, press or go_to between start and save. Only the places Link walked "
     "through are saved, never anything from the game's files.",
     "inputSchema": {"type": "object", "required": ["action"], "properties": {
         "action": {"type": "string", "enum": ["start", "save", "cancel"]}, "name": {"type": "string"},
         "note": {"type": "string", "maxLength": 290}}}},
    {"name": "fight", "description": "Fight ONE enemy (`id` and `name` from look or get_world): walk up to sword "
     "reach, then slash with the lock-on held (ZL + Y, then Y let go), guard (ZL alone: the shield) for one round after Link "
     "is hit, in short rounds until it is dead, "
     "gone, Link is low (life 4 quarter hearts or less: he backs off and the fight ends as `low`), a scene change or "
     "load, an event (a cutscene: it waits for no event, so wait it out first), a walk-up the game refuses, or four "
     "walk-ups that get no nearer (`stuck`) stop it, or `max_frames` run out. Ends with a `look`. The buttons are Longshot's map (`lock` ZL, `sword` "
     "Y, `shield` ZL: lock-on and shield are one button). Longshot's Toggle ZL/ZR setting must be off. When the "
     "enemy's life never moves, `hint` says why it may be. `max_frames` is 600 by default, 1200 at most; "
     "no round starts that would pass it (a back-off when low adds 14). The enemy is looked up in the world list every round and never swapped for another "
     "of its name; it needs the world list. It acts on this game only.",
     "inputSchema": {"type": "object", "required": ["name"], "properties": dict(
         ACTOR_ARGS, max_frames={"type": "integer", "minimum": 1, "maximum": kit_fight.MAX_FRAMES},
         lock={"type": "string", "enum": list(pc.BUTTONS)}, sword={"type": "string", "enum": list(pc.BUTTONS)},
         shield={"type": "string", "enum": list(pc.BUTTONS)}, min_life={"type": "integer", "minimum": 0})}},
    {"name": "get_actor", "description": "One actor from the world list by `id` (the number get_world gives, or its "
     "`0x...` address). Not found says why (gone, outside the 200 nearest, or no list at all). No frame passes.",
     "inputSchema": {"type": "object", "required": ["id"], "properties": {"id": {"type": ["integer", "string"]}}}},
    {"name": "walk_to", "description": "Walk Link to a point (x, z in metres) by world direction (the module "
     "makes the stick from each frame's camera), a few frames at a time. Stops on arrival (within tolerance metres), a scene change, a load or an event, "
     "a walk that got no nearer for 15 pushes (reason `blocked: ...`), or after max_frames; says why, the frames used and water when he did not start in it (`dry` is where he last stood out of it, to `place` him back: it "
     "walks straight and does not see a bank), "
     "and the distance left. A walk that stopped short with no gain has `blocked`: `by` water, ledge, door, fence, "
     "object or wall, a `detail` (what to do) and `from` (the A prompt, the heights, the world list, or no progress). "
     "A walk that crosses into another scene records that exit for go_to (`exit_recorded`).",
     "inputSchema": {"type": "object", "required": ["x", "z"],
                     "properties": {"x": {"type": "number"}, "z": {"type": "number"},
                                    "tolerance": {"type": "number", "minimum": 0.05}, "max_frames": FRAMES}}},
    {"name": "press", "description": "Hold buttons (" + " ".join(pc.BUTTONS) + ") and optionally the stick "
     "(angle in degrees: 0 = away from the camera, 90 = right; strength 0..1) for N frames (default 2), then "
     "pause. Returns the state after. Or `key`, alone: a keyboard key (F1 to F12, A to Z, 0 to 9, Esc, Enter, Backspace, "
     "Space, . - : _) given to co-op as the game's window gives it, with no window focus; `taken` says co-op used it. "
     "Longshot's own keys (F2, F5, Esc for its window) do not come this way: `menu` window opens the Squadala window, "
     "`menu` close shuts it.",
     "inputSchema": {"type": "object", "properties": {
         "key": {"type": "string"},
         "buttons": {"type": "array", "items": {"type": "string", "enum": list(pc.BUTTONS)}},
         "stick_angle": {"type": "number"}, "stick_strength": {"type": "number", "minimum": 0, "maximum": 1},
         "frames": FRAMES}}},
    {"name": "menu_row", "description": "In co-op's open menu (`menu open main`, then this): move the focus to the "
     "row named `row` (get_state `coop.rows`; the whole name or a part only one row has) with the pad and press A on "
     "it (`press` false: only move there). Returns the page and focused row after. A greyed, missing or doubled name "
     "is refused with the rows that are there. Example: menu_row {\"row\": \"Join\"}.",
     "inputSchema": {"type": "object", "required": ["row"],
                     "properties": {"row": {"type": "string"}, "press": {"type": "boolean"}}}},
    {"name": "boot", "description": "From the title to play, by the state's `screen` (title, load_list, load_question, "
     "system_window: A on the focused button once it is ready; other screens and loads: a few frames run). `slot`: the "
     "save list's place to load, counted from the newest (0 the newest, 1 the one before; default the one focused, the newest). Ends `ok` in play, or says why "
     "(stuck, timeout). `timeout_s` default 100, to answer before a shell call's usual 2 minutes; after a time-out `boot` "
     "again goes on. Replies with the steps taken and the state.",
     "inputSchema": {"type": "object", "properties": {"slot": {"type": "integer", "minimum": 0, "maximum": 99},
                                                      "timeout_s": {"type": "number", "minimum": 5, "maximum": 600}}}},
    {"name": "type_text", "description": "Type text (1 to 64 printable ASCII characters) into the co-op field that "
     "has the keys (Settings > Your name, a room name, a password: open it with its row and A first), as the PC "
     "keyboard would; `enter` true presses Enter after it. Refused when no field took it. Replies with how many "
     "characters were taken, the field's typed length and the screen.",
     "inputSchema": {"type": "object", "required": ["text"],
                     "properties": {"text": {"type": "string", "minLength": 1, "maxLength": 64},
                                    "enter": {"type": "boolean"}}}},
    {"name": "play_song", "description": "Play an Ocarina song with the pad: D-pad Left to take the ocarina out (`take_out` "
     "false when it is already out), then each note's key held `hold` frames (24) with `gap` frames (90) between two "
     "notes, from the one key table (ocarina_notes.py). Needs the ocarina held, the song learned (`give` "
     "Item_Melody_<song>) and Link free to play. With co-op connected it waits until the log says that Link "
     "plays, and closes the game's first-use Ocarina Audio Input box (`box`: closed, none, not checked); "
     "`heard` lists the notes the game played. After a warp song (ForestMinuet, FireBolero, WaterSerenade, "
     "ShadowNocturne, SpiritRequiem, LightPrelude) answer the game's question yourself. Songs: " +
     ", ".join(sorted(ocarina_notes.SONGS)) + ". Replies with the notes, keys and frames, and the state after the song "
     "(`get_state`'s `event` and the log say whether the game took it).",
     "inputSchema": {"type": "object", "required": ["song"],
                     "properties": {"song": {"type": "string", "enum": sorted(ocarina_notes.SONGS)},
                                    "take_out": {"type": "boolean"},
                                    "hold": {"type": "integer", "minimum": 1, "maximum": kit_songs.MAX_TICKS},
                                    "gap": {"type": "integer", "minimum": 1, "maximum": kit_songs.MAX_TICKS}}}},
    {"name": "step", "description": "Let the game run N frames with no input, then pause. " + PAUSED,
     "inputSchema": {"type": "object", "required": ["frames"], "properties": {"frames": FRAMES}}},
    {"name": "step_until", "description": "Let the game run with no input until a state field matches, looking every "
     "`chunk` frames (8 by default, up to 60), then pause. Under 8 it is stepped to the exact frame; from 8 up it runs "
     "at full speed and can end a few frames later. `condition` is `field`, `!field` or `field OP value` (OP: == != < "
     "<= > >=; the value is JSON or a bare word; a dotted path such as `equips.weapon` or `pos.1`): `event == false` "
     "(a talk is over), `loading == false`, `scene == KokiriForest_Child`, `prompt` (something to talk to or open), "
     "`life == 0`, `rupees >= 50`. It looks first, so a condition that holds already costs no frame. At most `max_frames` "
     "(300 by default, up to 3600) pass. Reply: `met`, the field's `value`, `frames_run`, the last `state` and, "
     "when not met, `why`. A field the state does not have is an error (a typo is not a time-out); a null field is 'do "
     "not know' (a stale snapshot), never a match for an ordering. " + PAUSED,
     "inputSchema": {"type": "object", "required": ["condition"],
                     "properties": {"condition": {"type": "string"}, "max_frames": FRAMES,
                                    "chunk": {"type": "integer", "minimum": 1, "maximum": kit_tools.MAX_CHUNK}}}},
    {"name": "warp", "description": "Warp to a scene (a map name, e.g. KokiriForest_Child, ForestTemple) and "
     "optionally an entrance (a start position name in it), through the game's own scene change. In free play without an entrance it goes by Longshot's teleport (the maps of its "
     "own list; it lands at the map's own start). With an entrance, or for a map not in that list (a boss stage such as "
     "GohmaStage), the module opens the game's own map change event (needs LICHII_COOP_TELEPORT_EVENT; else `not_in_event` "
     "with the reason). Longshot allows one teleport every 8 s per game and refuses one while an event plays (`failed`); a "
     "name ending in the other age than Link's sets that age first (30 frames) and goes by the map change event. It runs until Link is there with no event "
     "or load (up to `timeout` seconds, default 60), then is held. A warp asked while a talk is open waits until the "
     "talk ends and answers `timeout` meanwhile: end the talk first (A or B until `event` is false). A boss stage and "
     "other maps that open with an event answer ok with `event` true once Link is there. A failed warp names the map's "
     "entrances, or the close map names. Maps: " + scene_names.short_list(),
     "inputSchema": {"type": "object", "required": ["scene"],
                     "properties": {"scene": {"type": "string"}, "entrance": {"type": "string"},
                                    "timeout": {"type": "number", "minimum": 1, "maximum": 600}}}},
    {"name": "to_title", "description": "Take a game back to its title screen the way a player does (the pause menu's "
     "Title Screen and its question), pressed by the module. It runs until the title is up, then is held; nothing is "
     "pressed on the title (`boot` or `press` goes on from there). `ok` false with `end`: gave_up (the menu did not get "
     "there, e.g. during an event or a talk: end it and call again), left_no_title (the game left but never showed the "
     "title: `relaunch`). Needs a test run with cheats, as `warp` does.",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "flag", "description": "Set a game flag (a GameData flag name or a 0x hash) to a value: a number, "
     "true/false, or an enum value's name. Done inside the held frame; replies with the old value (was). "
     "It always writes: `value` must be given; to read a flag use `flag_read`. PlayerStatus.Life and MaxLife count "
     "quarter hearts (12 = 3 hearts).",
     "inputSchema": {"type": "object", "required": ["name", "value"],
                     "properties": {"name": {"type": "string"},
                                    "value": {"type": ["integer", "boolean", "string"]}}}},
    {"name": "flag_read", "description": "Read one game flag (a GameData flag name, a 0x hash or key64:0xKEY); "
     "writes nothing. Replies with kind (int, bool, enum, uint, key64, text, unknown) and value (an enum as its value's "
     "hash, which `flag` takes back for that flag in this game run; an int has pending: true while a write waits).",
     "inputSchema": {"type": "object", "required": ["name"], "properties": {"name": {"type": "string"}}}},
    {"name": "setup", "description": "Set a test up in ONE call (instead of many flag/give/warp calls): hearts "
     "(current life, 1-20), max_hearts (3-20), magic (0 none, 1 meter, 2 double), rupees, small_keys {Dungeon: n}, "
     "boss_keys / maps / compasses [Dungeon], items [give names], flags {name: value}, then a warp {scene, entrance} "
     "and a place {x, y, z} after it (Link put at a point of the new scene; written once: after a death "
     "or a void-out Link is back at the scene's entrance, so `place` again). Dungeons: DekuTree, DodongoCavern, JabuJabu, ForestTemple, "
     "FireTemple, WaterTemple, ShadowTemple, SpiritTemple, BottomOfTheWell, IceCavern, GerudoTrainingGround, "
     "GerudoFortress, GanonsCastle, FinalBattleField. Runs in that order, stops at the first refused call and says which. "
     "Needs the verb gate (LICHII_COOP_PLAYTEST_VERBS, LICHII_COOP_CHEATS). MaxLife may be written back by the game "
     "(docs/items.md): read it with get_state after. In a pair, with no `player` it runs on BOTH games, one after the "
     "other. What reaches the other game by itself (co-op sharing, docs/items.md, flags.md): items (max), small keys "
     "(count deltas), maps, compasses, boss keys, story and dungeon flags, MaxLife and MPMax (max). Per player and NOT "
     "shared: Life, MP, rupees, ammo. So set per-player parts on each game.",
     "inputSchema": {"type": "object",
                     "properties": {"hearts": {"type": "integer"}, "max_hearts": {"type": "integer"},
                                    "magic": {"type": "integer"}, "rupees": {"type": "integer"},
                                    "small_keys": {"type": "object"}, "boss_keys": {"type": "array"},
                                    "maps": {"type": "array"}, "compasses": {"type": "array"},
                                    "items": {"type": "array"}, "flags": {"type": "object"},
                                    "warp": {"type": "object"}, "place": {"type": "object"},
                                    "age": {"type": "string", "enum": ["child", "adult"]}}}},
    {"name": "preset", "description": "Apply a named test start (tools/playtest/data/presets/*.json) with one call: the same "
     "steps as `setup`, from a versioned data file. deku-start (child, Deku Tree entrance), deku-before-gohma (child, the corridor before Gohma's door: walk "
     "through it), before-dodongo and before-barinade (child), "
     "before-phantom-ganon, before-volvagia, before-morpha, before-bongo-bongo, before-twinrova, before-ganondorf, "
     "before-ganon (adult): the dungeon's entrance, then Link before the boss door (walk through it: the game's own "
     "door event or room asker makes the boss; Ganondorf and Ganon: where the boss starts), the boss put back. "
     "An error says why when Link is in another scene or does not stay at the place (no floor there). "
     "A preset sets its age first. A wrong name lists the right ones. Needs the verb gate.",
     "inputSchema": {"type": "object", "required": ["name"], "properties": {"name": {"type": "string"}}}},
    {"name": "save_point", "description": "Save a test point under a tag (letters, digits, - and _): the module's shared flags "
     "and Link's state (scene, place, life), in the run's checkpoint log. Retry a boss with load_point. Only what `dump` "
     "lists is saved (shared dungeon, story and item flags).",
     "inputSchema": {"type": "object", "required": ["tag"], "properties": {"tag": {"type": "string"}}}},
    {"name": "load_point", "description": "Restore the last test point saved under a tag by THIS game: writes every "
     "flag that differs FIRST, then loads the scene again (also when Link is already in it: a room reads its boss state "
     "when it loads), places Link and sets his life, then dumps again and replies `reloaded` (false when no load could be "
     "told), `exact` (true only when reloaded and the dump equals the saved one) and `left` (the flags still different). A scene outside Longshot's teleport list "
     "needs the map change event on (see warp). Needs the verb gate.",
     "inputSchema": {"type": "object", "required": ["tag"], "properties": {"tag": {"type": "string"}}}},
    {"name": "give", "description": "Give Link an item (bombs, bow, hookshot, a bare item name such as Item_Boomerang or "
     "Weapon_Sword_Kokiri, or a full flag name such as IsGet.Item_Boomerang). Written at "
     "once, with its IsGet flag and the ammo the game gives with it: the reply's `result` says each flag's old and "
     "new value (`no change: ... already N` when Link had it; `failed` with the reason when it was not given; `partial` "
     "true when the item is in but its IsGet or a grant was not; `not_ready` while a load runs). "
     "A text box open refuses it: close the box first. get_state with inventory=true shows it without a step. Bombs and arrows are counts per player: `bombs` gives the small "
     "bag and 20 bombs; a bomb that can be lifted also needs PlayerStatus.LiftGrade (docs/items.md).",
     "inputSchema": {"type": "object", "required": ["item"], "properties": {"item": {"type": "string"}}}},
] + ACT_TOOLS + HELPER_TOOLS + MOVE_TOOLS + SWIM_TOOLS + [
    {"name": "checkpoint", "description": "Write this game's shared flags and state under a tag (letters, digits, "
     "- and _) with its frame count, to the run's checkpoint log. Take the same tag on EVERY game after each "
     "action that should sync, then run desync_check.",
     "inputSchema": {"type": "object", "required": ["tag"], "properties": {"tag": {"type": "string"}}}},
    {"name": "desync_check", "description": "Compare every game's checkpoints in the run's log folder, matched by "
     "tag: the first tag where the games' shared flags differ, which flags, and each game's frame. It also compares "
     "the games' actors (needs the Links in one scene within 40 m), by what docs/sync-coverage.md says about each "
     "name: only a `live` row can be a desync, and only when the same difference is in two checkpoints in a row with "
     "both games 60 or more frames further on (the first time it says recheck, result `incomplete`); a `?` row is "
     "'live not proven', a `reload` row 'shown on reload', a name with no row 'not compared'. `flags_only` leaves "
     "the actors out.",
     "inputSchema": {"type": "object", "properties": {"all": {"type": "boolean"}, "flags_only": {"type": "boolean"}}}},
    {"name": "pause", "description": "Hold the game (it is held from the first call anyway). " + PAUSED,
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "resume", "description": "Let the game run in real time again (a person takes over). The next call "
     "holds it again.", "inputSchema": {"type": "object", "properties": {}}},
    {"name": "log", "description": "This game's new co-op log lines (`coop:`) since the last call, the newest "
     "%d at most; `match` keeps only lines containing that text (the oldest %d of them; a `match` has its "
     "own cursor, so the lines it left out are still there for the next call without it). Needs --session (games from live.py start: p1 = A, "
     "p2 = B). No frame passes." % (live.MAX_LINES, live.MAX_LINES),
     "inputSchema": {"type": "object", "properties": {"match": {"type": "string"}}}},
    {"name": "check_logs", "description": "The oracle for 'did anything go wrong': this game's new `coop:` log lines "
     "that are a warning, an error or a critical line (the game's level prefix) or say failed, error, refused or "
     "resync, masked (IP addresses, host names, user names in paths, memory addresses, keys, player names, quoted "
     "text are replaced; the players' names the games print are hidden by default). Each line has its `why`. `since` "
     "is `last_check` (the default: since the last check_logs, or the boot) or `boot`. `names` are extra words to "
     "hide. verdict: clean, flagged, or no log. A clean log is not proof that nothing is wrong: it only says the game "
     "printed none of these. Works after the session ended. Needs --session. No frame passes.",
     "inputSchema": {"type": "object", "properties": {"since": {"type": "string", "enum": ["last_check", "boot"]},
                                                       "names": {"type": "array", "items": {"type": "string"},
                                                                 "maxItems": 20}}}},
    {"name": "session_status", "description": "Is the run still sound: this game's bridge (connected, held, last "
     "frame) and, with --session, the session (running or why it ended, each game's process alive, minutes left of "
     "the maximum and of the idle limit). Answers also after the session ended. It does not touch the game and "
     "does not count as a tester command for the idle watchdog. No frame passes.",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "screenshot", "description": "A PNG of this game's screen (the path: open it to see). Use sparingly; "
     "get_state is cheaper. Anything visible is proven only by a picture. A held game runs 1 frame for it. The game's "
     "own shot leaves out what is drawn over the game (co-op's menu pages, name tags, Longshot's menu): `window` true "
     "copies the game's window from the screen instead, overlays included (Windows; refused while another window "
     "covers the game).",
     "inputSchema": {"type": "object", "properties": {"name": {"type": "string"}, "window": {"type": "boolean"}}}},
]


# The tools under which Link walks through an exit (kit_exits.Watch). Only the moves set the place before the exit;
# the waits and reads may only finish a crossing a move started (a door's event, then its load).
EXIT_MOVE_TOOLS = {"walk_to", "go_to", "go_to_actor", "interact", "open", "press", "climb", "jump", "push"}
EXIT_WAIT_TOOLS = {"step", "step_until", "wait_until", "get_state", "look", "get_world"}


class Game:
    """One game's tools: its bridge client, which player it is, and the run's log folder (shared by every game's
    server, so desync_check sees them all)."""

    def __init__(self, player, client, log_dir, session=None, fresh=True):
        self.player, self.client, self.log_dir, self.session = player.lower(), client, log_dir, session
        if fresh:
            kit_setup.forget_setup(log_dir, self.player)   # a new server starts with no setup to put back
        self.match_offsets = {}   # one cursor per `log` match (the plain cursor is not moved by a match)
        self.recorder = None   # a route being recorded (record_route)
        self.route_dir = kit_route.DATA_DIR
        self.exit_watch = kit_exits.Watch()   # records an exit when a movement tool crosses into another scene
        self.last_look = None   # what the last `look` saw (the next one says what changed)
        self.offsets = None   # this server's own place in the game's log (two servers never write one session file)
        self.check_offset = None   # where check_logs read to (None: from the boot)
        self.alive = live.lanes.hs.pid_alive   # (a test gives its own)
        # the last looks (get_state `since`); ids start at 100000 x the player's number, so p1's id means nothing to p2
        self.fresh = fresh or not log_dir
        self.history = kit_tools.StateHistory(None if self.fresh else self._memory_file("state-ids"),
                                              start=pc.player_index(self.player) * 100000 + 1)
        if not self.fresh:
            self._recall()

    def log_lines(self, match=None):
        """The game's new co-op log lines since the last call (live.py's session log: p1 = A, p2 = B)."""
        if not self.session:
            raise ValueError("log needs --session (games from live.py start); read the game's own log otherwise")
        i = pc.player_index(self.player) - 1
        if i >= len(live.TAGS):
            raise ValueError("live.py starts games A and B only (p1, p2): %s has no session log" % self.player)
        x = live.TAGS[i]
        s = live.load(self.session)
        if self.offsets is None:
            self.offsets = {x: (s.get("offsets") or {}).get(x, 0)}   # from the end of the boot
        if match:
            # a match has a cursor of its own (it starts where the plain one is): the plain cursor stays, so the lines
            # the match left out are still there for the next plain `log`
            cur = self.match_offsets.setdefault(match, dict(self.offsets))
            lines = live.new_lines(self.session, {"games": s["games"], "offsets": cur}, x, match)
            return {"frame": self.client.last_frame, "lines": lines}
        lines = live.new_lines(self.session, {"games": s["games"], "offsets": self.offsets}, x)
        return {"frame": self.client.last_frame, "lines": lines}

    def _game_log(self, x=None):
        """(the game's tag, its log file) of game `x`, or of this player's; the file is None when the session has none."""
        if x is None:
            i = pc.player_index(self.player) - 1
            x = live.TAGS[i] if i < len(live.TAGS) else None
        if x not in live.TAGS:
            return x, None
        return x, (live.load(self.session)["games"].get(x) or {}).get("log")

    def _song_lines(self):
        """play_song's reader of the co-op lines since its last call (the first: all so far); None without a session's log."""
        path = self._game_log()[1] if self.session else None
        if not path or not os.path.isfile(path):
            return None
        at = [0]

        def new():
            lines, at[0] = pc.read_log_since(path, at[0])
            return lines

        return new

    def _move_of(self, name):
        """`hit`'s reader of the newest animation the log names for an actor; None without a session's log."""
        path = self._game_log()[1] if self.session else None
        if not path:
            return None

        def move():
            try:
                with open(path, "rb") as f:
                    f.seek(0, os.SEEK_END)
                    f.seek(max(0, f.tell() - (4 << 20)))
                    data = f.read()
            except OSError:
                return None
            return ph.last_move(data.decode("utf-8", "replace").splitlines(), name)

        return move

    def _log_cue(self, args):
        """shoot's `on_log`: a call that says whether a line with that text reached the log since this call began."""
        text = args.get("on_log")
        if text is None:
            return None
        if not isinstance(text, str) or not text.strip():
            raise ValueError("on_log: a text to look for in the co-op log")
        if not self.session:
            raise ValueError("on_log needs --session (games from live.py start)")
        x, path = self._game_log(args.get("log_player"))
        if x not in live.TAGS:
            raise ValueError("log_player: A or B")
        if not path:
            raise ValueError("game %s has no log file in this session" % x)
        start = os.path.getsize(path) if os.path.exists(path) else 0

        def cue():
            try:
                with open(path, "rb") as f:
                    f.seek(start)
                    data = f.read()
            except OSError:
                return False
            return any(text in ln and "coop:" in ln for ln in data.decode("utf-8", "replace").splitlines())

        return cue

    def check_logs(self, since="last_check", names=()):
        """The new flagged `coop:` lines of this game's log, masked (its own offsets: `log` and check_logs never take
        lines from each other)."""
        if not self.session:
            raise ValueError("check_logs needs --session (games from live.py start); read the game's own log otherwise")
        if since not in ("last_check", "boot"):
            raise ValueError("since: last_check or boot")
        if not isinstance(names, (list, tuple)) or len(names) > 20 or not all(isinstance(n, str) for n in names):
            raise ValueError("names: up to 20 words")
        i = pc.player_index(self.player) - 1
        if i >= len(live.TAGS):
            raise ValueError("live.py starts games A and B only (p1, p2): %s has no session log" % self.player)
        x = live.TAGS[i]
        s = live.load(self.session)
        path = (s.get("games") or {}).get(x, {}).get("log")
        boot = (s.get("offsets") or {}).get(x, 0)
        start = boot if since == "boot" or self.check_offset is None else self.check_offset
        if not path or not os.path.isfile(path):
            return {"frame": self.client.last_frame, "verdict": "no log", "flagged": 0, "lines": [], "left_out": 0,
                    "why": "this game's log file is not there (the session has no log path for %s)" % x}
        lines, self.check_offset = pc.read_log_since(path, start)
        hide = list(names) + [n for n in pc.session_names([g.get("log") for g in (s.get("games") or {}).values()])
                              if n not in names]
        out = pc.flagged_lines(lines, hide)
        out.update(frame=self.client.last_frame, read=len(lines), names_hidden=len(hide),
                   verdict="flagged" if out["flagged"] else "clean")
        return out

    def session_status(self):
        """This game's bridge, and the session's state from its files (no request to the game: it stays as it is)."""
        c = self.client
        out = {"player": self.player, "bridge": {"connected": c.sock is not None, "held": c.held,
                                                 "last_frame": c.last_frame, "connects": c.connects}}
        if not self.session:
            out["session"] = None
            out["why"] = "no --session: only this game's bridge is known"
            return out
        d = self.session
        s = live.load(d)
        why = live.ended(d)
        pids = live.game_pids(d)[0]
        now = time.time()
        sess = {"running": not why, "ended": why or None,
                "games": {x: {"pid": p, "alive": bool(self.alive(p))} for x, p in sorted(pids.items())}}
        if s.get("max_s"):
            sess["max_minutes_left"] = max(0, round((s.get("started", now) + s["max_s"] - now) / 60, 1))
        if s.get("booted") and s.get("idle_s"):
            sess["idle_minutes_left"] = max(0, round((live.activity(d, s) + s["idle_s"] - now) / 60, 1))
        sess["booted"] = bool(s.get("booted"))
        out["session"] = sess
        return out

    def call(self, name, args):
        """One tool. A server started for each call (--keep-setup) keeps where this game's logs were read to, its looks
        and a route being recorded in the log folder."""
        if name not in PLAYER_NAMES and name in SESSION_TOOLS:   # (a `both` tool asked of one game)
            if not self.session:
                raise ValueError("%s needs --session (games from live.py start)" % name)
            args = dict(args)
            if "player" in SESSION_TOOLS[name]["inputSchema"].get("properties", {}) and "player" not in args:
                args["player"] = "p%d" % pc.player_index(self.player)
            return call(self.session, name, args)
        try:
            return self._one(name, args)
        finally:
            self._keep()

    def _memory_file(self, what):
        return os.path.join(self.log_dir, "%s-%s.json" % (what, self.player))

    def _recall(self):
        try:
            with open(self._memory_file("server"), encoding="utf-8") as f:
                got = json.load(f)
        except (OSError, ValueError):
            return
        self.offsets, self.check_offset = got.get("offsets"), got.get("check_offset")
        self.match_offsets, self.last_look = got.get("match_offsets") or {}, got.get("last_look")
        if got.get("route"):
            self.recorder = kit_route.Recorder(got["route"]["scene"])
            self.recorder.points = [tuple(p) for p in got["route"]["points"]]

    def _keep(self):
        if self.fresh:
            return
        r = self.recorder
        data = {"offsets": self.offsets, "check_offset": self.check_offset, "match_offsets": self.match_offsets,
                "last_look": self.last_look, "route": {"scene": r.scene, "points": r.points} if r else None}
        try:
            os.makedirs(self.log_dir, exist_ok=True)
            text = json.dumps(data)
            with open(self._memory_file("server"), "w", encoding="utf-8") as f:
                f.write(text)
        except (OSError, TypeError, ValueError):
            pass   # (the next call starts from the boot, as a new server does)

    def _actor(self, args):
        """The actor a helper is for: its `id`, or the nearest of its `name`."""
        ident = _ident(args)
        name = args.get("name")
        return ph.resolve(self.client, ident, name if isinstance(name, str) else None)

    def _one(self, name, args):
        _refuse_unknown_args(name, args)
        if name == "session_status":
            return self.session_status()   # (also for an ended session; never counts as a tester command)
        if name == "check_logs":
            # it only reads the log file, so it answers after the session ended too (that is when it is needed)
            return self.check_logs(args.get("since", "last_check"), args.get("names") or ())
        if self.session:
            live.open_session(self.session)   # (an ended session's games are gone: say so, do not drive them)
            live.touch(self.session)          # the session's watchdog counts this as a tester command
        since = _since(args) if name == "get_state" else None   # (refused before anything is asked of the game)
        try:
            # a scene change is an exit only under a walk or a wait: any other tool (warp, setup, a song...) may move
            # Link itself, so it forgets the last place and records nothing
            watch = getattr(self, "exit_watch", None) or kit_exits.Watch()
            saved = len(watch.saved)
            if name in EXIT_MOVE_TOOLS or name in EXIT_WAIT_TOOLS:
                watch.begin(moving=name in EXIT_MOVE_TOOLS)
            else:
                watch.reset()
            # no reply carries the whole inventory or the world list unless asked for (get_state inventory=true)
            raw = self._call(name, args)
            if len(watch.saved) > saved and isinstance(raw, dict):
                raw["exit_recorded"] = ["%s: %s" % x for x in watch.saved[saved:]]
            out = pc.slim_state(raw, inventory=name == "get_state" and bool(args.get("inventory")))
            if name == "get_state":
                out = self.history.reply({self.player: out}, since)[self.player]
            return out
        finally:
            if self.session:
                live.touch(self.session)      # (a long walk_to or warp is not idle time)

    def _exits(self, c):
        """get_world's `exits`: the scene's ways out (kit_exits.exits_here) and the note that says what they are."""
        st = pc.game_of(c.state())
        if not st.get("scene"):
            return {"exits": [], "exits_note": "no scene in the state yet"}
        return {"exits": kit_exits.exits_here(st["scene"], st.get("pos"), self.route_dir),
                "exits_note": kit_exits.EXITS_NOTE}

    def _go_to(self, args):
        c = self._driver()
        here = pc.game_of(c.state()).get("scene")
        if args.get("scene") is not None and _word(args, "scene") != here:
            if args.get("id") is not None:
                raise ValueError("go_to: `scene` goes with `place` or `x` + `z`, not an actor (its id is this scene's)")
            xz = ("x" in args and "z" in args)
            out = kit_exits.go_to_scene(c, _word(args, "scene"), place=_word(args, "place") if args.get("place") is not None else None,
                                        x=_num(args, "x") if xz else None, z=_num(args, "z") if xz else None,
                                        folder=self.route_dir)
        elif args.get("place") is not None:
            st = pc.game_of(c.state())
            data = kit_route.load(st.get("scene") or "", self.route_dir)
            out = kit_route.go_to(c, data, goal=_word(args, "place"))
        elif args.get("id") is not None:
            out = ph.go_to_actor(c, self._actor(args), _word(args, "name"), _bounded(args, "near_m", ph.NEAR_M, 0.5, 10),
                                 int(_bounded(args, "max_frames", ph.MAX_FRAMES, 1, ph.MAX_FRAMES)))
        elif "x" in args and "z" in args:
            out = kit_route.go_to(c, None, x=_num(args, "x"), z=_num(args, "z"))
        else:
            raise ValueError("go_to: give `place`, or `id` and `name`, or `x` and `z`")
        st = c.state()
        out.pop("state", None)
        out["look"], self.last_look = kit_look.look(st, self.last_look)
        return out

    def _record_route(self, args):
        action = args.get("action")
        if action == "start":
            st = pc.game_of(self.client.state())
            if not st.get("scene"):
                raise ValueError("no scene in the state yet")
            self.recorder = kit_route.Recorder(st["scene"])
            self.recorder.add(st.get("pos"), st["scene"])
            return {"recording": True, "scene": st["scene"], "points": len(self.recorder.points)}
        if self.recorder is None:
            raise ValueError("no route is being recorded: call record_route start first")
        if action == "cancel":
            self.recorder = None
            return {"recording": False}
        if action == "save":
            st = pc.game_of(self.client.state())
            self.recorder.add(st.get("pos"), st.get("scene"))
            out = kit_route.save_route(self.recorder, args.get("name"), args.get("note"), self.route_dir)
            self.recorder = None
            return out
        raise ValueError("action: start, save or cancel")

    def _move(self, name, args):
        c = self._driver()

        def num(key, lo=None, hi=None, default=None):
            return default if args.get(key) is None else float(_num(args, key, lo, hi))

        limit = 36000 if name == "return_balls" else kit_move.MAX_FRAMES   # (a rally takes longer than a move)
        usual = 240 if name == "jump" else kit_move.BALL_FRAMES if name == "return_balls" else kit_move.MAX_FRAMES
        frames = int(_bounded(args, "max_frames", usual, 1, limit))
        who = _word(args, "name") if args.get("name") is not None else None
        if name == "return_balls":
            out = kit_move.return_balls(
                c, self._actor(args), who, count=int(num("count", 1, 20, 1)), max_frames=frames,
                lead_frames=int(num("lead_frames", 0, 30, kit_move.BALL_LEAD)),
                reach_m=num("reach_m", 1, 6, kit_move.BALL_REACH_M),
                budget_s=num("budget_s", 10, 600, kit_move.BALL_BUDGET_S))
        elif name == "shoot":
            at = args.get("at")
            if at is not None:
                if not isinstance(at, list) or len(at) != 3:
                    raise ValueError("at: [x, y, z] in metres")
                at = [float(_num({"at": v}, "at")) for v in at]
            out = kit_move.shoot(c, _word(args, "item"), ident=_ident(args), name=who, at=at,
                                 assist=bool(args.get("assist")), tilt_frames=int(num("tilt_frames", -60, 60, 0)),
                                 watch_frames=int(num("watch_frames", 4, 240, kit_move.WATCH_FRAMES)),
                                 cue=self._log_cue(args), delay_frames=int(num("delay_frames", 0, 600, 0)),
                                 cue_frames=int(num("cue_frames", 2, 1800, kit_move.CUE_FRAMES)),
                                 budget_s=num("budget_s", 10, 600, kit_move.SHOOT_BUDGET_S))
        elif name == "climb":
            face = None
            if args.get("face_x") is not None or args.get("face_z") is not None:
                face = (num("face_x"), num("face_z"))
            out = kit_move.climb(c, up=args.get("up", True) is not False, to_y=num("to_y"), face=face, max_frames=frames)
        elif name == "push":
            out = kit_move.push(c, _need_id(args), num("distance_m", 0.1, 20), who, yaw=num("yaw"), max_frames=frames,
                                pull=args.get("pull") is True, steps=num("steps", 1, 20))
        else:
            out = kit_move.jump(c, num("x"), num("z"), land_y=num("land_y"), tolerance=num("tolerance", 0.2, 5, 0.6),
                                max_frames=frames)
        if not out.get("no_answer"):   # (a game that just did not answer is not asked again: that would wait and hold it)
            out["look"], self.last_look = kit_look.look(c.state(), self.last_look)
        return out

    def _boss(self, name, args):
        c, who = self._driver(), _word(args, "name")
        ident = self._actor(args)

        def num(key, lo, hi, default):
            return default if args.get(key) is None else float(_num(args, key, lo, hi))
        budget = num("budget_s", 10, 600, kit_boss.BUDGET_S)
        row = pc.find_actor(c.world()["world"] or {}, ident)
        full = who if args.get("id") is not None or row is None else row["name"]   # (a part of a name found it)
        if name == "shoot_moving":
            out = kit_boss.shoot_moving(
                c, _word(args, "item"), ident, full, up_m=num("up_m", -20, 20, 0.0), toward_m=num("toward_m", -20, 20, 0.0),
                radius_m=num("radius_m", 0.05, 5, kit_boss.RADIUS_M), lead_frames=int(num("lead_frames", -30, 60, 0)),
                speed_m=num("speed_m", 0.05, 10, None), assist=bool(args.get("assist")), move=self._move_of(full),
                cue=self._log_cue(args), track_frames=int(num("track_frames", 10, 3600, kit_boss.TRACK_MAX)),
                watch_frames=int(num("watch_frames", 4, 240, kit_boss.WATCH_FRAMES)), budget_s=budget,
                cue_frames=int(num("cue_frames", 10, 14400, kit_boss.CUE_MAX)))
        elif name == "reflect":
            to = _word(args, "to") if args.get("to") is not None else None
            rows = [r["name"] for r in (c.world()["world"] or {}).get("actors") or [] if r.get("name")]
            names = {full} | {n for n in rows if any(p in n.lower() for p in ([to.lower()] if to else kit_boss.SISTERS))}
            out = kit_boss.reflect(c, ident, full, to=to, moves={n: self._move_of(n) for n in names},
                                   beams=int(num("beams", 1, 10, 1)),
                                   max_frames=int(num("max_frames", 60, 7200, kit_boss.REFLECT_MAX)), budget_s=budget)
        else:
            on_move = _word(args, "on_move") if args.get("on_move") is not None else "Inhale"
            out = kit_boss.bomb_mouth(c, ident, full, self._move_of(full), on_move=on_move,
                                      out_frames=int(num("out_frames", 4, 200, kit_boss.BOMB_OUT)),
                                      strength=num("strength", 0, 1, 1.0),
                                      max_frames=int(num("max_frames", 60, 36000, kit_boss.BOMB_MAX)), budget_s=budget)
        if not out.get("no_answer"):
            out["look"], self.last_look = kit_look.look(c.state(), self.last_look)
        return out

    def _swim(self, name, args):
        c = self._driver()
        frames = int(_bounded(args, "max_frames", kit_swim.MAX_FRAMES, 1, kit_swim.MAX_FRAMES))
        if name == "swim":
            out = kit_swim.swim(c, float(_num(args, "x")), float(_num(args, "z")),
                                tolerance=float(_bounded(args, "tolerance", 0.8, 0.2, 5)), max_frames=frames)
        elif name == "ride":
            out = kit_swim.ride(c, float(_num(args, "x")), float(_num(args, "z")),
                                tolerance=float(_bounded(args, "tolerance", 2.0, 0.5, 10)),
                                spur=bool(args.get("spur")), max_frames=frames)
        elif name == "dive":
            out = kit_swim.dive(c, _button(args, "A"), int(_bounded(args, "frames", kit_swim.DIVE_FRAMES, 8, 240)))
        elif name == "mount":
            ident = _ident(args)
            out = kit_swim.mount(c, ident, _word(args, "name") if ident is not None else kit_swim.EPONA,
                                 max_frames=frames)
        else:
            out = kit_swim.dismount(c)
        out["look"], self.last_look = kit_look.look(c.state(), self.last_look)
        return out

    def _driver(self):
        """The client, wrapped to sample Link's place into the route being recorded (if any), and while a movement tool
        runs, to record an exit when the walk crosses into another scene (kit_exits.Watch)."""
        c = kit_route.Sampling(self.client, self.recorder) if self.recorder is not None else self.client
        watch = getattr(self, "exit_watch", None)
        if watch is not None and watch.active:
            watch.folder = self.route_dir
            c = kit_exits.Watching(c, watch)
        return c

    def _call(self, name, args):
        """One tool on this game, unless its module is too old for it (kit_needs)."""
        kit_needs.refuse_older(self.client, kit_needs.call_needs(name, args), name)
        care = kit_needs.note_older(self.client, name)
        out = self._run_tool(name, args)
        return dict(out, older_build=care) if care and isinstance(out, dict) else out

    def _run_tool(self, name, args):
        c = self._driver()
        if name == "get_state":
            s = c.state()
            s.update(pc.world_words(s))   # life_word, enemy_near, danger beside the numbers
            return s
        if name == "get_world":
            exits = self._exits(c)   # (before the world dump: the dump is the last thing the game is asked)
            r = c.world()
            if r["world"] is None:
                return dict({"frame": r["frame"], "actors": [], "why": "this module has no world list (an older build)"},
                            **exits)
            out = dict(pc.select_actors(r["world"], args.get("kind"), args.get("within_m"),
                                        args.get("limit", 50)), frame=r["frame"], world_frame=r["world"].get("frame"))
            return dict(out, **exits)
        if name == "look":
            text, self.last_look = kit_look.look(c.state(), self.last_look)
            return text
        if name == "wait_until":
            out, st = kit_wait.wait_until(c, args.get("what"), _bounded(args, "max_frames", 300, 1, kit_wait.MAX_FRAMES),
                                          ident=args.get("id"), condition=args.get("condition"))
            out["look"], self.last_look = kit_look.look(st, self.last_look)
            return out
        if name == "go_to":
            return self._go_to(args)
        if name == "record_route":
            return self._record_route(args)
        if name == "fight":
            def button(key, default):
                b = str(args.get(key, default)).upper()
                if b not in pc.BUTTONS:
                    raise ValueError("%s: one of %s" % (key, " ".join(pc.BUTTONS)))
                return b
            out = kit_fight.fight(c, self._actor(args), _word(args, "name"),
                                  int(_bounded(args, "max_frames", kit_fight.MCP_FRAMES, 1, kit_fight.MAX_FRAMES)),
                                  button("lock", kit_fight.LOCK), button("sword", kit_fight.SWORD),
                                  button("shield", kit_fight.SHIELD),
                                  int(_bounded(args, "min_life", kit_fight.MIN_LIFE, 0, 80)))
            out["look"], self.last_look = kit_look.look(c.state(), self.last_look)
            return out
        if name == "get_actor":
            r = c.world()
            w = r["world"] or {}
            a = pc.find_actor(w, args["id"])
            out = {"frame": r["frame"], "world_frame": w.get("frame"), "found": a is not None, "actor": a}
            if a is None:
                out["why"] = w.get("why") or ("not in the list: it is gone, or not among the 200 nearest"
                                              if r["world"] is not None else "this module has no world list")
            return out
        if name == "walk_to":
            return pc.walk_to(c, float(args["x"]), float(args["z"]), float(args.get("tolerance", 0.5)),
                              int(args.get("max_frames", 600)))
        if name == "press" and args.get("key") is not None:
            if args.get("buttons") or args.get("stick_strength"):
                raise ValueError("press: `key` alone, or `buttons` and the stick")
            r = c.key(_word(args, "key"))
            out = dict(c.step(int(args.get("frames", 2))), key=r.get("key"), taken=r.get("taken"))
            if not r.get("taken") and r.get("longshot") == "close":
                out["note"] = "Longshot closed its menu with it"
            elif not r.get("taken"):
                out["note"] = ("co-op does not use this key now, and Longshot's own keys do not come through the bridge: "
                               "`menu` window opens the Squadala window, `menu` close shuts it")
            return out
        if name == "press":
            buttons = [str(b).upper() for b in args.get("buttons") or []]
            bad = [b for b in buttons if b not in pc.BUTTONS]
            if bad:
                raise ValueError("no button %s" % ", ".join(bad))
            strength = float(args.get("stick_strength", 0))
            stick = [float(args.get("stick_angle", 0)), strength] if strength > 0 else None
            return c.input(stick, buttons, int(args.get("frames", 2)))
        if name == "boot":
            return kit_screens.boot(c, args.get("slot"), float(_bounded(args, "timeout_s", kit_screens.BOOT_TIMEOUT_S, 5, 600)))
        if name == "type_text":
            return kit_screens.type_text(c, args.get("text"), bool(args.get("enter")))
        if name == "play_song":
            return kit_songs.play_song(c, args.get("song"), args.get("take_out", True), args.get("hold"), args.get("gap"),
                                       self._song_lines())
        if name == "step":
            return c.step(int(args["frames"]))
        if name == "step_until":
            return kit_tools.step_until(c, args.get("condition"), int(_bounded(args, "max_frames", 300, 1, 3600)),
                                        int(_bounded(args, "chunk", kit_tools.CHUNK, 1, kit_tools.MAX_CHUNK)))
        if name == "warp":
            kit_setup.refuse_event(c, "the warp")
            try:
                return c.warp(args["scene"], args.get("entrance"), _bounded(args, "timeout", 60, 1, 600))
            except pc.BridgeError as e:
                if e.code in ("failed", "not_in_event", "timeout", "refused", "bad_request"):
                    e.args = ("%s\n%s" % (e, scene_names.warp_hint(args["scene"])),)
                raise
        if name == "flag":
            if args.get("value") is None:
                raise ValueError("flag writes: give a value (to read a flag, use flag_read); nothing was written")
            value = args["value"]
            r = c.flag(args["name"], value)
            if args["name"] == "PlayerStatus.Life" and isinstance(value, (int, float)):
                r = dict(r, unit="quarter hearts: %g is %g hearts (`setup` `hearts` counts hearts)" % (value, value / 4))
            if args["name"] == "PlayerStatus.Life" and isinstance(value, (int, float)) and value > 1 \
                    and c.state().get("life") == 1:
                r = dict(r, note=DOWNED_NOTE)
            return r
        if name == "menu_row":
            return kit_menu.pick(c, args.get("row"), args.get("press", True))
        if name == "flag_read":
            return c.flag_read(args["name"])
        if name == "give":
            try:
                return c.give(args["item"])
            except pc.BridgeError as e:
                _name_text_box(c, e)
                raise
        if name == "to_title":
            return _to_title(c)
        if name == "preset":
            return {"preset": args["name"], "steps": kit_setup.apply(c, kit_setup.load_preset(args["name"]),
                                                                      strict=True, shared=args.get("_shared", True),
                                                                      log_dir=self.log_dir, player=self.player)}
        if name == "save_point":
            return kit_setup.save_point(c, self.log_dir, self.player, args["tag"])
        if name == "load_point":
            return kit_setup.load_point(c, self.log_dir, self.player, args["tag"], shared=args.get("_shared", True))
        if name == "setup":
            return {"steps": kit_setup.apply(c, {k: v for k, v in args.items() if k not in ("player", "_shared")},
                                             shared=args.get("_shared", True),
                                             log_dir=self.log_dir, player=self.player)}
        if name == "place" and any(k in args for k in ("facing", "face_x", "face_z")):
            return ph.place_facing(c, act_line(name, args), face_point(args))
        line = act_line(name, args)
        if line is not None:
            if name in ("kill", "hit"):
                wait = int(_bounded(args, "wait_frames", ph.DEATH_FRAMES, 0, 600)) if name == "kill" else None
                return ph.strike(c, line, _word(args, "actor"), _ident(args), death_frames=wait,
                                 move=self._move_of(_word(args, "actor")) if name == "hit" else None)
            return c.act(line)
        if name == "go_to_actor":
            return ph.go_to_actor(c, self._actor(args), _word(args, "name"), _bounded(args, "near_m", ph.NEAR_M, 0.5, 10),
                                  int(_bounded(args, "max_frames", ph.MAX_FRAMES, 1, ph.MAX_FRAMES)))
        if name in kit_move.VERBS:
            return self._move(name, args)
        if name in kit_swim.VERBS:
            return self._swim(name, args)
        if name in kit_boss.VERBS:
            return self._boss(name, args)
        if name == "guard":
            return ph.guard(c, self._actor(args), _word(args, "name"),
                            int(_bounded(args, "frames", 60, 1, ph.MAX_FRAMES)))
        if name == "face":
            if args.get("x") is None and args.get("z") is None:
                return ph.face(c, self._actor(args), _word(args, "name"))
            if args.get("x") is None or args.get("z") is None or args.get("name") or args.get("id"):
                raise ValueError("face: an actor (`name`), or a point (both `x` and `z`)")
            t = ph.turn_to(c, float(args["x"]), float(args["z"]))
            return {"faced": t["turned"], "reason": t["reason"], "turn": t}
        if name == "attack":
            return ph.attack(c, self._actor(args), _button(args), _word(args, "name"),
                             int(_bounded(args, "max_frames", ph.MAX_FRAMES, 1, ph.MAX_FRAMES)))
        if name == "use_item":
            return ph.use_item(c, _word(args, "item"), _button(args, ph.ITEM_BUTTON))
        if name == "talk":
            reply = args.get("reply")
            many = reply if isinstance(reply, list) else [reply]
            if reply is not None and (not 1 <= len(many) <= 8 or any(
                    not isinstance(r, str) or not r.strip() or len(r) > 200 for r in many)):
                raise ValueError("reply: the text of the choice to pick (1 to 200 characters), or a list of 1 to 8")
            since = args.get("since")
            if since is not None and (isinstance(since, bool) or not isinstance(since, int) or since < 0):
                raise ValueError("since: the `since` of an earlier talk (a whole number, 0 or more)")
            ident = _ident(args)
            return ph.talk(c, ident, _word(args, "name") if ident is not None else None, reply,
                           int(_bounded(args, "max_boxes", ph.TALK_BOXES, 1, 60)), since=since)
        if name == "get_text":
            since = args.get("since", 0)
            if isinstance(since, bool) or not isinstance(since, int) or since < 0:
                raise ValueError("since: the `last` of an earlier get_text (a whole number, 0 or more)")
            layout = args.get("layout")
            if layout is not None and (not isinstance(layout, str) or not re.match(r"^[A-Za-z0-9_]{1,64}$", layout)):
                raise ValueError("layout: part of a layout's name (letters, digits and _)")
            return c.text(since, layout)
        if name == "open":
            return ph.interact(c, name)
        if name == "interact":
            return ph.interact_with(c, self._actor(args), _word(args, "name"),
                                    _bounded(args, "near_m", ph.INTERACT_M, 0.5, 10),
                                    int(_bounded(args, "max_frames", ph.MAX_FRAMES, 1, ph.MAX_FRAMES)))
        if name == "pause":
            return c.pause()
        if name == "resume":
            return c.resume()
        if name == "checkpoint":
            return pc.checkpoint(c, self.log_dir, self.player, args["tag"])
        if name == "desync_check":
            buf = io.StringIO()
            code = desync_check.check_any(self.log_dir, bool(args.get("all")),
                                          out=lambda s: buf.write(s + "\n"), flags_only=bool(args.get("flags_only")))
            return {"result": desync_check.RESULTS[code], "report": buf.getvalue()}
        if name == "log":
            return self.log_lines(args.get("match"))
        if name == "screenshot":
            label = args.get("name") or "shot"
            if not pc.TAG.match(label):
                raise ValueError("a name is letters, digits, - and _")
            stem = "%s-%s-%d" % (self.player, label, int(time.time() * 1000))
            if args.get("window"):
                return {"path": kit_window.take(self.session, "A" if self.player == "p1" else "B",
                                                os.path.join(self.log_dir, "shots", stem + "-window.png")),
                        "window": True}
            r = c.shot(stem)
            got = r.get("path")
            if got and os.path.isfile(got):   # a copy beside the run's logs: every game's shots in one place
                folder = os.path.join(self.log_dir, "shots")
                os.makedirs(folder, exist_ok=True)
                r["copy"] = shutil.copy(got, os.path.join(folder, os.path.basename(got)))
            return r
        raise ValueError("no tool %s" % name)


CALLS_FILE = "calls.jsonl"
DOWNED_NOTE = ("life is still 1: this Link is downed, and co-op holds a downed player's life at 1. A teammate "
               "standing beside him holds B to revive him, or he holds B himself to give up (with a teammate up).")


# Two games from one server (--pair): every PLAYER_TOOLS tool with a `player`; the frames one game runs, the other runs too.
NO_FRAME_TOOLS = frozenset(("get_state", "look", "get_world", "get_actor", "get_text", "checkpoint", "desync_check",
                            "pause", "resume", "log", "check_logs", "session_status"))

ARGUMENT_HINTS = {   # wrong arguments seen most in the lane's call logs -> the right form
    ("get_actor", "name"): 'get_actor takes the `id` from look or get_world: {"id": 123}',
    ("get_actor", "actor"): 'get_actor takes the `id` from look or get_world: {"id": 123}',
    ("press", "button"): 'write {"buttons": ["A"], "frames": 4}',
    ("fight", "budget_s"): "fight is limited by `max_frames` (1200 at most), not by seconds",
}


def _refuse_unknown_args(name, args, tools=None):
    """An argument the tool's schema does not list is an error, never ignored: `button` for `buttons` pressed nothing
    and said ok. `player` (a pair's) and `_shared` (the pair's own) are not the tester's."""
    for t in (PLAYER_TOOLS if tools is None else tools):
        if t["name"] == name:
            known = set((t.get("inputSchema") or {}).get("properties") or {}) | {"player", "_shared"}
            bad = sorted(k for k in args if k not in known)
            if bad:
                raise ValueError("no argument %s for %s (it takes: %s)%s" % (
                    ", ".join(bad), name, ", ".join(sorted(known - {"player", "_shared"})) or "none",
                    "".join("; " + ARGUMENT_HINTS[(name, k)] for k in bad if (name, k) in ARGUMENT_HINTS)))
            return


BOTH_TOOLS = frozenset(("get_state", "step", "setup", "preset", "save_point", "load_point",   # with no `player`: both games
                        "check_logs", "log", "session_status", "screenshot"))
PLAYER_NAMES = frozenset(t["name"] for t in PLAYER_TOOLS)
SESSION_TOOLS = {t["name"]: t for t in TOOLS}
LETTERS = {"p1": "A", "p2": "B", "a": "A", "b": "B"}   # (the session tools say A and B, the player tools p1 and p2)


def player_tool(session, name, args):
    """A p1/p2 tool asked of `both`: of `player`'s game, or of both for a tool that has no one game."""
    d = os.path.abspath(session)
    p = args.get("player")
    rest = {k: v for k, v in args.items() if k != "player"}
    if p is not None:
        x = LETTERS.get(str(p).lower())
        if not x:
            raise ValueError("player: p1 or p2 (A or B)")
        p = "p%d" % (live.TAGS.index(x) + 1)
    if name not in ("check_logs", "session_status"):
        return session_player_call(d)(p, name, rest)
    # these two read files only: they answer after the games are gone too
    games = live.load(d).get("games") or {}
    out = {}
    for x in [live.TAGS[pc.player_index(p) - 1]] if p else [x for x in live.TAGS if x in games]:
        q = "p%d" % (live.TAGS.index(x) + 1)
        g = Game(q, pc.Client((games.get(x) or {}).get("playtest_port") or pc.port_for(q)), d, d, fresh=False)
        try:
            out[q] = g.call(name, dict(rest))
        finally:
            g.client.close()
    return out[p] if p else {"games": out}
ALWAYS_BOTH = frozenset(("pause", "resume"))    # both games always: one running free would leave the other behind
IN_STEP = (" Both games run the same frames: every frame this player's game runs, the other game runs too (walks, "
           "presses and steps as they happen; a warp's or a test line's frames right after it). `player` is the game. ")


def _pair_tool(tool, players):
    t = json.loads(json.dumps(tool))
    schema = t["inputSchema"]
    schema.setdefault("properties", {})["player"] = {"type": "string", "enum": list(players)}
    if t["name"] in ALWAYS_BOTH:
        t["description"] += " Both games, always (`games`, by player): a pair is held or runs together."
        del schema["properties"]["player"]
    elif t["name"] in BOTH_TOOLS:
        t["description"] += " With no `player`: both games (`games`, by player)."
    else:
        schema["required"] = ["player"] + list(schema.get("required", []))
    if t["name"] not in NO_FRAME_TOOLS:
        t["description"] += IN_STEP
    return t


class Pair:
    """Two games' tools in one server. A call that can run frames goes to its player's game through an InStep, so the
    other game runs the same frames as they happen; what ran outside input, move and step (a warp, a test line, a
    shot) is caught up after the call from the game's frame counts. Each reply says what the other game ran
    (`other`)."""

    def __init__(self, games):
        self.games = dict(games)   # player -> Game, two of them
        if len(self.games) != 2:
            raise ValueError("a pair is two games")
        self.tools = [_pair_tool(t, self.games) for t in PLAYER_TOOLS]

    def _other(self, player):
        return next(g for p, g in self.games.items() if p != player)

    def call(self, name, args):
        rest = {k: v for k, v in args.items() if k != "player"}
        player = args.get("player")
        if name in ALWAYS_BOTH or (player is None and name in BOTH_TOOLS):
            if name in ("setup", "preset", "load_point"):
                # One game at a time, the other catching up after each, as a call with `player` does: a held game
                # receives nothing, and a second start run before it had the first one's frames failed (a talk box
                # open, a warp time-out). Small keys are shared by count deltas: written in both games they would be
                # added twice. The first game writes them; the second leaves them out and gets them by the share.
                out = {p: self.call(name, dict(rest, player=p, _shared=(i == 0))) for i, p in enumerate(self.games)}
                self.last_other = None
                return {"games": out}
            return {"games": {p: g.call(name, dict(rest)) for p, g in self.games.items()}}
        if player not in self.games:
            raise ValueError("player is one of %s: %s is for one game at a time: ask p1 or p2, or give "
                             "\"player\": \"p1\"" % (", ".join(self.games), name))
        game, other = self.games[player], self._other(player)
        if name in NO_FRAME_TOOLS:
            return game.call(name, rest)
        own = game.client
        start = own.hello()["frame"]
        pair = ph.InStep(own, other.client, start)
        game.client = pair
        note = {"player": other.player}
        try:
            return game.call(name, rest)
        finally:
            game.client = own
            try:
                note["caught_up"] = pair.catch_up()
            except (OSError, ValueError, pc.BridgeError) as e:
                note["error"] = "%s: %s" % (e.__class__.__name__, e)
            note["frames"] = pair.stepped
            if pair.short:
                note["short"] = pair.short   # frames asked that this game did not run: the other did not run them
            note["in_step"] = "error" not in note
            self.last_other = note

    def answer(self, name, args):
        self.last_other = None
        out = self.call(name, args)
        if self.last_other is not None and isinstance(out, dict):
            out["other"] = self.last_other
        return out


class Args:
    def __init__(self, **kw):
        self.__dict__.update(kw)


def bridge_port(session, player, lane=None):
    """A player's bridge port: the lane's when given, else the one the session's game was started with."""
    if session and not lane:
        games = (live.read_json(live.session_file(session), {}) or {}).get("games") or {}
        port = (games.get(live.TAGS[pc.player_index(player) - 1]) or {}).get("playtest_port") \
            if pc.player_index(player) <= len(live.TAGS) else None
        if port:
            return port
    return pc.port_for(player, lane)


def session_player_call(session):
    """player_call(player or None, tool, args) for the session tools that need a player tool (None: in every game of
    the session). The ports are the session's own: without one it is an error, never the default port."""
    def run(player, tool, args):
        s = live.open_session(session)
        tags = live.session_tags(s) if player is None else [live.TAGS[pc.player_index(player) - 1]]
        ports = {"p%d" % (live.TAGS.index(x) + 1): kit_session._port(s, x) for x in tags}
        games = {}
        try:
            for q, port in ports.items():
                games[q] = Game(q, pc.Client(port), session, session, fresh=False)
            if len(games) == 2:
                return Pair(games).answer(tool, args)
            return next(iter(games.values())).call(tool, args)
        finally:
            for g in games.values():
                g.client.close()   # (a held game runs on)
    return run


def _one_game(session, name, args):
    """A two-game tool in a session with one game (`live.py attach` of one, `start --only`): `player` defaults to that
    game, and a tool that needs two says so instead of failing somewhere inside. A folder with no session.json (desync_check
    reads a plain log folder) is left to the tool, which says itself what it misses."""
    try:
        games = live.load(os.path.abspath(session)).get("games") or {}
    except FileNotFoundError:
        return args
    tags = [x for x in live.TAGS if x in games]
    if len(tags) == 1:
        if name == "compare":
            raise ValueError("compare needs two games: this session has only game %s (use p1 or p2 `look` / "
                             "`get_world`, or `live.py attach` both)" % tags[0])
        need = next((t["inputSchema"].get("required", []) for t in TOOLS if t["name"] == name), [])
        if "player" in need and args.get("player") is None:
            return dict(args, player=tags[0])
    return args


def call(session, name, args):
    if name in PLAYER_NAMES and name not in ("checkpoint", "desync_check"):
        return player_tool(session, name, args)
    if str(args.get("player")).lower() in LETTERS:
        args = dict(args, player=LETTERS[str(args["player"]).lower()])
    _refuse_unknown_args(name, args, TOOLS)
    args = _one_game(session, name, args)
    if name in kit_session.NAMES:
        return _done(kit_session.call(session, name, args, refuse=refuse_face,
                                      player_call=session_player_call(os.path.abspath(session))))
    if name == "state":
        return live.state(Args(session=session, player=args.get("player"), since=_since(args)))
    if name == "act":
        refuse_face(args["script"])
        return live.do(Args(session=session, player=args["player"], script=args["script"]))
    if name == "shot":
        return live.shot(Args(session=session, player=args.get("player")))
    if name == "checkpoint":
        return live.checkpoint(Args(session=session, tag=args["tag"]))
    if name == "desync_check":
        buf = io.StringIO()
        code = desync_check.check_any(session, bool(args.get("all")), out=lambda s: buf.write(s + "\n"))
        return {"result": desync_check.RESULTS[code], "report": buf.getvalue()}
    if name == "quit_game":
        return _done(live.quit_one(Args(session=session, player=args["player"], kill=bool(args.get("kill")))))
    if name == "server":
        return _done(live.server_cmd(Args(session=session, action=args["action"])))
    if name == "relaunch":
        return _done(live.relaunch(Args(session=session, player=args["player"], boot=args.get("boot"),
                                        no_load=bool(args.get("no_load")), restore=bool(args.get("restore")))))
    if name == "client":
        return _done(live.client_cmd(Args(session=session, action=args["action"], name=args.get("name", "p3"),
                                          seconds=0, exe=None)))
    if name == "wait_log":
        return _done(live.wait_log(session, args["player"], args["pattern"], args.get("min", 1), args.get("max"),
                                   args.get("timeout_s", 60)))
    if name == "sleep":
        live.touch(os.path.abspath(session))
        time.sleep(float(args["seconds"]))
        live.touch(os.path.abspath(session))
        return {"slept": args["seconds"]}
    raise ValueError("no tool %s" % name)


def _done(out):
    """A session tool's answer; one that did not do its job raises, so a script stops there (replay)."""
    if out.get("error") or out.get("ok") is False:
        raise RuntimeError(json.dumps(out))
    return out


def reply(id_, result=None, error=None):
    msg = {"jsonrpc": "2.0", "id": id_}
    if error is not None:
        msg["error"] = error
    else:
        msg["result"] = result
    sys.stdout.write(json.dumps(msg) + "\n")
    sys.stdout.flush()


def call_log_path(session, log_dir):
    """Where a server writes its calls: `calls.jsonl` in the session folder, else in the run's log folder."""
    return os.path.join(session or log_dir or "playtest-logs", CALLS_FILE)


def serve(session, game=None, calllog=None):
    """Answers MCP requests on stdin: the two-game session's tools (session), one game's (game), or a pair's (a Pair).
    `calllog`: the file every call is also written to (a CallLog; docs/playtest.md, "Kit helpers")."""
    if isinstance(game, Pair):
        tools, name = game.tools, "oot-pair"
    else:
        tools = PLAYER_TOOLS if game else TOOLS
        name = ("oot-%s" % game.player) if game else "oot-playtest"
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except ValueError:
            reply(None, error={"code": -32700, "message": "parse error"})
            continue
        method, id_ = req.get("method"), req.get("id")
        if id_ is None:
            continue  # a notification (initialized, cancelled): nothing to answer
        if method == "initialize":
            reply(id_, {"protocolVersion": (req.get("params") or {}).get("protocolVersion", "2024-11-05"),
                        "capabilities": {"tools": {}},
                        "serverInfo": {"name": name, "version": "2"}})
        elif method == "tools/list":
            reply(id_, {"tools": tools})
        elif method == "tools/call":
            params = req.get("params") or {}
            began = time.time()
            try:
                args = params.get("arguments") or {}
                if isinstance(game, Pair):
                    out = game.answer(params.get("name"), args)
                else:
                    out = game.call(params.get("name"), args) if game else call(session, params.get("name"), args)
                if calllog:
                    calllog.write(params.get("name"), args, True, t=began)
                reply(id_, {"content": [{"type": "text", "text": out if isinstance(out, str) else json.dumps(out, indent=1)}]})
            except (Exception, SystemExit) as e:  # (SystemExit from a bad tag too: an error the tester reads)
                if calllog and isinstance(params.get("name"), str):
                    calllog.write(params["name"], params.get("arguments"), False, "%s: %s" % (e.__class__.__name__, e),
                                  t=began)
                text = kit_session.with_hint("%s: %s" % (e.__class__.__name__, e))
                reply(id_, {"content": [{"type": "text", "text": text}],
                            "isError": True})
        elif method == "ping":
            reply(id_, {})
        else:
            reply(id_, error={"code": -32601, "message": "no method %s" % method})


def main(argv=None):
    kit_exits.RECORD = True
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--session", help="a two-game session (live.py start): the tools state, act, shot, checkpoint, "
                   "desync_check; with --player: the session whose watchdog each call keeps awake")
    p.add_argument("--player", choices=pc.PLAYERS, help="one game's tools, through its play-test bridge")
    p.add_argument("--pair", action="store_true", help="both games' tools (p1 and p2) from one server, each call "
                   "with a `player`; every frame one game runs, the other runs too")
    p.add_argument("--port", type=int, help="that game's bridge port (default: the player's, on --lane when given)")
    p.add_argument("--lane", type=int, help="a test lane (tools/autotest/lanes.py): its bridge ports")
    p.add_argument("--log-dir", default="playtest-logs",
                   help="the run's checkpoint logs and shots; give every game's server the same one")
    p.add_argument("--call-log", metavar="FILE", help="write every call here, for `live.py replay` (default: %s in "
                   "the session folder, else in --log-dir)" % CALLS_FILE)
    p.add_argument("--no-call-log", action="store_true", help="write no call log")
    p.add_argument("--keep-setup", action="store_true", help="remember the last `setup` of this --log-dir (for a caller "
                   "that starts a server for each call; default: a new server starts with none)")
    a = p.parse_args(argv)
    if a.pair:
        if a.player or a.port:
            p.error("--pair takes both games' ports from --lane (or the default ports): no --player or --port")
        session = os.path.abspath(a.session) if a.session else None
        serve(None, Pair({q: Game(q, pc.Client(bridge_port(session, q, a.lane)), os.path.abspath(a.log_dir), session,
                                  fresh=not a.keep_setup)
                          for q in ("p1", "p2")}),
              calllog=None if a.no_call_log else kit_tools.CallLog(
                  a.call_log or call_log_path(session, os.path.abspath(a.log_dir)), "oot-pair"))
        return 0
    if not a.player:
        if not a.session:
            p.error("give --session, or --player (and --session when the games came from live.py start)")
        session = os.path.abspath(a.session)
        serve(session, calllog=None if a.no_call_log else kit_tools.CallLog(
            a.call_log or call_log_path(session, None), "oot-playtest"))
        return 0
    session = os.path.abspath(a.session) if a.session else None
    serve(None, Game(a.player, pc.Client(a.port or bridge_port(session, a.player, a.lane)), os.path.abspath(a.log_dir),
                     session, fresh=not a.keep_setup),
          calllog=None if a.no_call_log else kit_tools.CallLog(
              a.call_log or call_log_path(session, os.path.abspath(a.log_dir)), "oot-" + a.player))
    return 0


if __name__ == "__main__":
    sys.exit(main())
