"""Moves the plain walk cannot make: `shoot`, `climb`, `push` and `jump`. Standard library only; the caller adds the `look`.
Built on the bridge's own commands (`state`, `dump` for the world list, `input`, `move`, `act`) and the helpers in
playtest_helpers. Each one is bounded (`max_frames`), stops on a stuck rule and says why in `reason`.

    shoot(client, item, ident=None, name=None, at=None, ...)  ->  result fired/hit/changed/miss/not fired, ammo, aim
    climb(client, up=True, to_y=None, ...)                    ->  result arrived/stuck/not climbing, height trace
    push(client, ident, distance_m, yaw=None, ...)            ->  result pushed/stuck/slipped, block moved
    jump(client, x, z, land_y=None, ...)                      ->  result landed/fell/stuck/respawned, height trace

Buttons are Longshot's own map (host/nn_hid.c; reports/kit-fight.md): the item on ZR (`assign` puts it there), the
lock-on on ZL, jump-attack on X, A for actions. The stick angle is 0 = away from the camera, 90 = right.

No new address is read: the target's life, place and `alive` come from the world list (the objects walk's reads, docs/
addresses.md), the ammo from the state's inventory (`PouchData.<item>.StockNum`), the height from Link's `pos`.

Only inputs play: Link turns with light pushes of the left stick (playtest_helpers.turn_to), never by a written yaw,
and `shoot` aims by turning the view with a stick until the target sits under the reticle, read from the state's
`view` (the camera's clip matrix). `tilt_frames` (stick frames up or down after the aim) is a hand control for an arc.
`assist` uses the test `aim X Y Z` line (needs LICHII_COOP_TEST_COMMANDS): it only nudges the last bit, moving a shot
whose own flight already points within 4 degrees and 0.5 m of the target sideways onto its line; the flight's way
and speed stay the game's.
"""
import json
import math
import time

import playtest_client as pc
import playtest_helpers as ph

VERBS = ("shoot", "climb", "push", "jump", "return_balls")
MAX_FRAMES = 600
CHUNK = 8                 # frames per push of the stick between looks
STUCK_LOOKS = 4           # this many looks in a row without progress: stuck
CLIMB_STEP_M = 0.05       # a climb look that changes the height less than this made no progress
PUSH_STEP_M = 0.05        # a block that moves less than this in a look did not move
PUSH_STUCK_LOOKS = 6      # a block starts to slide only after Link has leaned on it a while (about 20 frames)
PUSH_STAND_M = 1.2        # Link starts this far from the block's centre, on the side away from the push
PUSH_DONE_M = 0.15        # the block counts as pushed when it is this close to the distance asked
GRAB_FRAMES = 30          # A held this long on a block grabs it (a short tap climbs onto it instead)
GRAB_LEAN_FRAMES = 32     # at most this much leaning on the block, 4 frames a look, for the Grab prompt to come
GRAB_LEAN_STRENGTH = 0.5  # the stick while leaning: a walk, so he stops against the block
GRAB_TRIES = 2            # walks to the face before giving up on the prompt
FACE_MAX_M = 3.0          # a big block: Link stopped against its face at most this far from its centre
LET_GO_FRAMES = 30        # after A is let go, before the block is measured
LINE_TOL_M = 0.05         # Link this near the middle line of the block's face (the game's grab area: about 0.1 m)
LINE_TOL_DEG = 5.0        # and facing within this of square to it
LINE_ROUNDS = 40          # light sideways pushes of the stick at most
PUSH_STEP_LEN_M = 0.75    # one step: half a 1.5 m block (the block's PushPerBlock is 2)
JUMP_STEP_M = 0.1         # a run look that brings Link less than this nearer made no progress
FALL_M = 1.0              # landing this far below `land_y`: fell
RESPAWN_M = 3.0           # Link moved this far between two looks without running there: put back (a pit, a void)
ON_GROUND_M = 0.02        # two looks with the height this steady: on the ground
AT_LAND_M = 0.15          # jump: this near `land_y` (or one steady look) and at the point: down, the stick lets go
DRAW_FRAMES = 60          # ZR held to take the item out and draw (docs/testing.md, the slingshot scenario: 60, then 30)
HOLD_FRAMES = 30
RELEASE_FRAMES = 2
AWAY = (["ZR", "Y"], 10)      # Y with ZR still down puts a drawn item away; B there fires it (seen 12-23, a seed each time)
THROW = (["ZR", "B"], 4)      # the boomerang leaves with B while ZR is down; letting ZR go only lowers it (seen 12-23)
CUE_FRAMES = 900          # how long a drawn shot waits for its cue
CUE_LOOK = 2
WATCH_FRAMES = 40         # after the release, the shot has this long to reach the target
WATCH_LOOK = 4
RETICLE = (0.0, 0.028)    # the slingshot's reticle on the screen (x right, y up, -1..1): about pixel 640,350 of 720p
AIM_TOL = 0.02            # the target within this of the reticle (about half a degree): aimed
AIM_STEPS = 40            # turns of the view, `AIM_FRAMES` each, before giving up
AIM_FRAMES = 2
AIM_PROBE = (0.5, 4)      # a probe of each stick axis: this strength for this many frames, to learn which way it turns
AIM_MOVED = 0.003         # a probe that moves the target less than this on the screen did not turn the view
AIM_MIN = 0.12            # the smallest stick that still turns the view (a dead zone)
AIM_SETTLE = 40           # frames at most, ZR held and no stick, waiting for the view to stop after a turn
AIM_COAST_MAX = 0.97      # the largest share kept a frame that the coast's rest is worked out with
AIM_STEADY = (2, 0.02)    # this many frames in a row whose move changed by at most this share: a steady drift
AIM_STILL = 0.001         # the target's move on the screen in a frame below this: the view stopped
SHOOT_BUDGET_S = 45.0     # shoot answers within about this: a tool client gives up on a call at 60 s
SHOOT_LATE_S = 3.0        # a call begun in time may still take this long past the budget
SHOOT_AWAY_S = 4.0        # and putting the item away this long
SHOOT_PART = 60           # a longer hold is sent in parts of this many frames, the time looked at before each

ITEMS = {                 # the name a tester types -> (the `assign` name, the ammo item or None)
    "slingshot": ("SlingShot", "Item_DekuSeed"),
    "bow": ("Bow", ("Item_Arrow_Normal", "Item_Arrow")),  # (the save's pouch names Item_Arrow_Normal)
    "boomerang": ("Boomerang", None),
    "hookshot": ("Hookshot", None),
    "longshot": ("Longshot", None),
    "bomb": ("Bomb", "Item_Bomb"),
    "nut": ("DekuNut", "Item_DekuNut"),
    # the elemental arrows are items of the button too (they also cost magic: none left, nothing fires)
    "fire_arrow": ("FireArrow", ("Item_Arrow_Normal", "Item_Arrow")),
    "ice_arrow": ("IceArrow", ("Item_Arrow_Normal", "Item_Arrow")),
    "light_arrow": ("LightArrow", ("Item_Arrow_Normal", "Item_Arrow")),
}


def _st(client):
    return pc.game_of(client.state())


def _pos(st):
    p = st.get("pos")
    return list(p) if isinstance(p, (list, tuple)) and len(p) >= 3 else None


def _life(st):
    v = st.get("life")
    return v if isinstance(v, (int, float)) else None


class _Watch:
    """What stops every move: the scene changed, a load, an event, Link hurt or down. `hurt_ok` lets a hurt pass."""

    def __init__(self, st, hurt_ok=False):
        self.scene, self.life, self.hurt_ok = st.get("scene"), _life(st), hurt_ok

    def stop(self, st):
        if st.get("scene") != self.scene:
            return "scene changed"
        if st.get("loading"):
            return "loading"
        life = _life(st)
        if life is not None and life <= 0:
            return "Link is down"
        if self.life is not None and life is not None and life < self.life and not self.hurt_ok:
            return "hurt (life %s -> %s)" % (self.life, life)
        if st.get("event"):
            return "event"
        return None


def _refused(reply):
    """Why a `move` reply says no frame ran (an error such as `no_camera`, or an event), None when it ran."""
    if not isinstance(reply, dict):
        return None
    if reply.get("ok") is False or reply.get("no_camera") is True:
        return str(reply.get("error") or ("no_camera" if reply.get("no_camera") is True else "refused"))
    return None


def _base(st):
    return {"frames": 0, "start": _pos(st), "trace": []}


def _out(out, result, reason, st):
    out.update(result=result, reason=reason, pos=_pos(st), life=_life(st))
    out["trace"] = out["trace"][-pc.TRACE_KEEP:]
    return out


# --- shoot ------------------------------------------------------------------------------------------------------------

def _names(ammo_item):
    return (ammo_item,) if isinstance(ammo_item, str) else tuple(ammo_item or ())


def ammo_of(st, ammo_item):
    """The count of `ammo_item` (`Item_DekuSeed`, or a tuple of names the game may use, first found wins) in the
    state's inventory, or None when the state has none."""
    inv = st.get("inventory")
    if not ammo_item or not isinstance(inv, dict):
        return None
    for name in _names(ammo_item):
        for key in ("PouchData.%s.StockNum" % name, name):
            v = inv.get(key)
            if isinstance(v, (int, float)):
                return v
    return 0 if inv else None


def aim_angles(link, target):
    """(world yaw, pitch) in degrees from Link's place to the target's: yaw 0 = +z, 90 = +x; pitch up is positive.
    Link's place is his feet: the shot leaves about a metre higher (child; adult higher still), which `pitch` leaves out."""
    yaw = pc.yaw_to(link, target[0], target[2]) % 360
    flat = math.hypot(target[0] - link[0], target[2] - link[2])
    pitch = math.degrees(math.atan2(target[1] - link[1], flat)) if flat > 1e-6 else (90.0 if target[1] > link[1] else -90.0)
    return round(yaw, 1), round(pitch, 1)


def on_screen(view, point):
    """Where `point` [x, y, z] is on the screen of the state's `view` (its `clip`, clip = m * p): (x right, y up),
    -1..1 at the edges; None when it is behind the camera or there is no view."""
    if not isinstance(view, dict) or not isinstance(view.get("clip"), list) or len(view["clip"]) != 16:
        return None
    m = view["clip"]
    p = (float(point[0]), float(point[1]), float(point[2]), 1.0)
    c = [sum(m[4 * i + j] * p[j] for j in range(4)) for i in range(4)]
    if c[3] <= 1e-6:
        return None
    y = c[1] / c[3]
    return (c[0] / c[3], -y if view.get("y_down") else y)


def _aim_error(client, point, reply=None):
    """`reply`: an `input` reply, whose own state (the end of its frames) saves a second look at the game."""
    st = pc.game_of(reply) if isinstance((pc.game_of(reply or {}) or {}).get("view"), dict) else _st(client)
    s = on_screen(st.get("view"), point)
    return st, (None if s is None else (s[0] - RETICLE[0], s[1] - RETICLE[1]))


def _stick_of(x, y):
    """[angle, strength] for the stick axes x (right) and y (up), each -1..1."""
    strength = min(1.0, math.hypot(x, y))
    return [math.degrees(math.atan2(x, y)) % 360, strength]


def move_stick(view, yaw, strength=1.0):
    """[angle, strength] of the stick that walks world yaw `yaw` with this camera view, the bridge's own rule
    (coop_playtest_core.cpp MoveAxes): forward is where clip w grows, right where clip x grows across it. For an
    `input` that must hold a button with the stick (`move` presses none). None without a usable view."""
    m = view.get("clip") if isinstance(view, dict) else None
    if not isinstance(m, list) or len(m) != 16 or not all(isinstance(v, (int, float)) and math.isfinite(v) for v in m):
        return None
    fx, fz = m[12], m[14]
    fl = math.hypot(fx, fz)
    if fl <= 1e-6:
        return None
    fx, fz = fx / fl, fz / fl
    rx, rz = m[0], m[2]
    along = rx * fx + rz * fz
    rx, rz = rx - along * fx, rz - along * fz
    rl = math.hypot(rx, rz)
    if rl <= 1e-6 * max(1.0, math.hypot(m[0], m[2])):
        return None
    rx, rz = rx / rl, rz / rl
    dx, dz = math.sin(math.radians(yaw)), math.cos(math.radians(yaw))
    stick = _stick_of(dx * rx + dz * rz, dx * fx + dz * fz)
    stick[1] = max(0.0, min(1.0, strength))
    return stick


def _turn(client, which, x, y, frames):
    stick = _stick_of(x, y)
    if which == "right":
        return client.input(None, ["ZR"], frames, rstick=stick)
    return client.input(stick, ["ZR"], frames)


def _settle(client, point, out, err):
    """Hold ZR with no stick until the view stops (the game's aim view eases in and coasts on for a few frames after
    the stick: a look before it stops reads part of the last turn as the next one's). A steady drift (AIM_STEADY) counts
    as stopped; a coast slows by more than 2 % a frame, even one that keeps 0.95 of its speed. It waits at most
    AIM_SETTLE frames. Returns (state, error), the error None when the target left the screen."""
    st, last, run, ratio, still = None, None, 0, None, 0
    frames, share = AIM_STEADY
    for _ in range(AIM_SETTLE):
        r = client.input(None, ["ZR"], 1)
        out["frames"] += 1
        st, now = _aim_error(client, point, r)
        if now is None:
            return st, None
        v = (now[0] - err[0], now[1] - err[1])
        err = now
        r = _coast_ratio(last, v)
        same = r is not None and (ratio is None or abs(r - ratio) < 0.05)   # the same slowing as the frame before
        ratio = r if same else None
        still = still + 1 if math.hypot(*v) < AIM_STILL else 0
        if still >= 2:   # (one still frame can be the last view read again: the renderer had not finished the new one)
            break
        run = run + 1 if last and math.hypot(v[0] - last[0], v[1] - last[1]) <= share * math.hypot(*last) else 0
        if run >= frames:
            return st, err   # a steady drift: nothing to add
        last = v
    if ratio is not None and last is not None:
        # A coast still slowing the same way each frame: add the turn still to come (v r + v r^2 + ...), so a slow
        # coast stopped by AIM_STILL or AIM_SETTLE is read as where it will rest.
        k = min(ratio, AIM_COAST_MAX)
        err = (err[0] + v[0] * k / (1 - k), err[1] + v[1] * k / (1 - k))
    return st, err


def _coast_ratio(last, v):
    """The share of last frame's move kept by this one when it goes the same way and is smaller (a coast), else None."""
    if not last:
        return None
    a, b = math.hypot(*last), math.hypot(*v)
    if a <= 0 or b <= 0 or b >= a or (last[0] * v[0] + last[1] * v[1]) < 0.9 * a * b:
        return None
    return b / a


def learn_sticks(client, point, out):
    """Which stick turns the view while drawing, and how far: (why not or None, the error on the screen now, gains,
    "right" or "left"). `gains`: the screen move per frame for a full stick right and for a full stick up."""
    aim = out["aim"]
    st, err = _aim_error(client, point)
    if err is None:
        return ("no camera view in the state" if not isinstance(st.get("view"), dict)
                else "the target is behind the camera while drawing"), None, None, None
    aim["error_start"] = [round(err[0], 3), round(err[1], 3)]
    gains, which = None, None
    strength, frames = AIM_PROBE
    st, err = _settle(client, point, out, err)
    if err is None:
        return ("the target left the screen while drawing"), None, None, None
    for name in ("right", "left"):
        g = []
        for x, y in ((strength, 0.0), (0.0, strength)):
            r = _turn(client, name, x, y, frames)
            out["frames"] += frames
            st, now = _aim_error(client, point, r)
            if now is not None:
                st, now = _settle(client, point, out, now)   # the whole turn, coast included, and none left over
            if now is None:
                return ("the target left the screen while learning the %s stick" % name), None, None, None
            g.append(((now[0] - err[0]) / (strength * frames), (now[1] - err[1]) / (strength * frames)))
            err = now
        if max(abs(v) for row in g for v in row) * strength * frames >= AIM_MOVED:
            gains, which = g, name
            break
    if gains is None:
        return ("neither stick turned the view while drawing (the target stayed at %.3f %.3f)" % err), None, None, None
    aim["stick"] = which
    aim["gains"] = [[round(v, 4) for v in row] for row in gains]
    (ax, ay), (bx, by) = gains
    det = ax * by - bx * ay
    if abs(det) < 1e-9:
        return ("the %s stick turns the view only one way (gains %s)" % (which, aim["gains"])), None, None, None
    return None, err, gains, which


def stick_for(gains, err, frames):
    """The stick (x, y), at most 1 long, whose turn over `frames` frames takes the error `err` away."""
    (ax, ay), (bx, by) = gains
    det = ax * by - bx * ay
    wx, wy = -err[0] / frames, -err[1] / frames
    x, y = (wx * by - bx * wy) / det, (ax * wy - wx * ay) / det
    n = math.hypot(x, y)
    if n > 1.0:
        return x / n, y / n
    if 0 < n < AIM_MIN:
        return x / n * AIM_MIN, y / n * AIM_MIN
    return x, y


def aim_view(client, point, out):
    """With ZR held (drawing), turn the view the way a player aims until `point` sits under the reticle. Which stick
    turns it and which way is learnt first: each axis of the right stick, then the left, is pushed a little and the
    target's move on the screen measured once the view stopped (it eases in and coasts on). Then each turn pushes the
    stick by how far the target is from the reticle, and again waits for the view to stop before it looks.
    Returns None when aimed, else why not. Fills out["aim"] with the sticks, the steps and the last error."""
    aim = out["aim"]
    why, err, gains, which = learn_sticks(client, point, out)
    if why:
        return why
    for step in range(AIM_STEPS):
        aim["error"] = [round(err[0], 3), round(err[1], 3)]
        aim["steps"] = step
        if math.hypot(*err) <= AIM_TOL:
            return None
        x, y = stick_for(gains, err, AIM_FRAMES)
        r = _turn(client, which, x, y, AIM_FRAMES)
        out["frames"] += AIM_FRAMES
        st, now = _aim_error(client, point, r)
        if now is not None:
            st, now = _settle(client, point, out, now)
        if now is None:
            return "the target left the screen while aiming"
        err = now
    aim["error"] = [round(err[0], 3), round(err[1], 3)]
    aim["steps"] = AIM_STEPS
    if math.hypot(*err) <= AIM_TOL:
        return None
    return "the view did not reach the target in %d turns (it is %.3f %.3f from the reticle)" % (
        AIM_STEPS, err[0], err[1])


def _judge(before, after):
    """hit: its life fell, it died or it left the list; changed: another field it shows changed (a switch, an eye);
    None: nothing seen."""
    if after is None:
        return "hit", "gone from the list"
    lb, la = before.get("life"), after.get("life")
    if isinstance(lb, (int, float)) and isinstance(la, (int, float)) and la < lb:
        return "hit", "life %s -> %s" % (lb, la)
    if before.get("alive") and after.get("alive") is False:
        return "hit", "no longer alive"
    keys = [k for k in ("alive", "kind", "name", "owner") if before.get(k) != after.get(k)]
    if keys:
        return "changed", ", ".join("%s %s -> %s" % (k, before.get(k), after.get(k)) for k in keys)
    return None, None


class _OutOfTime(Exception):
    pass


class _Timed:
    """A shot's client with a wall-clock limit: a call that would run frames past it raises instead, so shoot can put the
    item away and answer. (Aiming looks frame by frame, and in a two-game session each frame runs on both games.)"""

    def __init__(self, client, budget_s, clock):
        self.client, self.clock = client, clock
        self.end = clock() + budget_s

    def __getattr__(self, name):
        return getattr(self.client, name)

    def _check(self):
        if self.clock() >= self.end:
            raise _OutOfTime()

    def left(self):
        return self.end + SHOOT_LATE_S - self.clock()

    def state(self, *args, **kw):
        self._check()
        return self.client.state(*args, **kw)

    def world(self, *args, **kw):
        self._check()
        return self.client.world(*args, **kw)

    def act(self, *args, **kw):
        self._check()
        return self.client.act(*args, **kw)

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        while frames > SHOOT_PART:
            self._check()
            self.client.input(stick, buttons, SHOOT_PART, rstick)
            frames -= SHOOT_PART
        self._check()
        return self.client.input(stick, buttons, frames, rstick)

    def move(self, *args, **kw):
        self._check()
        return self.client.move(*args, **kw)

    def step(self, *args, **kw):
        self._check()
        return self.client.step(*args, **kw)


def _bridges(client):
    """The bridge clients under the wrappers (a recorded route, a watched exit, two games in step)."""
    if isinstance(client, pc.Client):
        return [client]
    inner = [v for k, v in getattr(client, "__dict__", {}).items() if k in ("client", "primary", "other")]
    return [b for c in inner for b in _bridges(c)]


def _cut_short(client, out, released, why, bridges, clock):
    """The answer of a shot that ended early: the item is put away, or the shot already fired is left unjudged. A game
    that does not answer that either is let go (its connection is closed), so it is never left held."""
    end = clock() + SHOOT_AWAY_S
    for b in bridges:
        b.max_wait = lambda: end - clock()
    try:
        if not released:
            client.input(None, *AWAY)   # put it away: no half-drawn item is left behind
            client.step(4)
            out["frames"] += AWAY[1] + 4
        st = _st(client)
    except (OSError, ValueError, pc.BridgeError) as e:
        for b in bridges:
            b.close()
        out["no_answer"] = True
        st = {}
        why += "; then the game did not answer (%s: %s): the connection was closed, so the game is not held" % (
            e.__class__.__name__, e)
    if released:
        return _out(out, "fired", why + ", after the shot (not judged)", st)
    return _out(out, "not fired", why, st)


def _in_time(client, run, budget_s, clock):
    """`run(timed client, progress)` of a shot, ended within about `budget_s`: past it, or when a call fails, the item
    is put away (`_cut_short`). `progress`: `out` as it grows, `released` once the shot left."""
    progress = {"out": None, "released": False}
    timed, bridges = _Timed(client, budget_s, clock), _bridges(client)
    for b in bridges:
        b.max_wait = timed.left
    try:
        out = run(timed, progress)
    except (_OutOfTime, OSError, json.JSONDecodeError, pc.BridgeError) as e:
        out = progress["out"]
        if out is None:   # (nothing was begun: the error itself says it)
            if isinstance(e, _OutOfTime):
                raise TimeoutError("%g s passed (budget_s) before the first look" % budget_s) from e
            raise
        if isinstance(e, _OutOfTime) or clock() >= timed.end:
            why = "%g s passed (budget_s) after %d frames" % (budget_s, out["frames"])
            if not progress["released"]:
                why += "; raise budget_s, or shoot again (the camera stays near the target)"
        else:
            why = "a call to the game failed after %d frames (%s: %s)" % (out["frames"], e.__class__.__name__, e)
        out = _cut_short(client, out, progress["released"], why, bridges, clock)
    finally:
        for b in bridges:
            b.max_wait = None
    if out["result"] == "fired" and not ITEMS[out["item"]][1]:
        out["result"] = "not shown"   # nothing counts this item, so nothing says that it left Link
        out["reason"] += "; %s has no ammo count: not shown that it left Link (take a picture)" % out["item"]
    out["why"] = out["reason"]
    return out


def shoot(client, item, ident=None, name=None, at=None, assist=False, tilt_frames=0, draw_frames=DRAW_FRAMES,
          hold_frames=HOLD_FRAMES, watch_frames=WATCH_FRAMES, cue=None, cue_frames=CUE_FRAMES, delay_frames=0,
          budget_s=SHOOT_BUDGET_S, clock=time.monotonic):
    """Take out `item` (slingshot, bow, fire_arrow, ice_arrow, light_arrow, boomerang, hookshot, longshot, bomb, nut: put on ZR with `assign`) and aim it
    the way a player does: turn Link to the target and tap ZL (the camera goes behind him), hold ZR to draw
    (`draw_frames`), then turn the view with a stick until the target sits under the reticle (`aim_view`, read from
    the state's `view`), hold `hold_frames`, check the aim once more, let go to fire (the boomerang: B), and watch the target for
    `watch_frames`. A target the view cannot reach is not fired at: Y puts the item away and the reason is said.
    `tilt_frames` (+ up the stick, - down) tilts by hand after the aim, for a target that needs an arc.

    The target: an actor `ident` (+ `name`) from the world list, or a point `at` [x, y, z] (then nothing can be judged
    beyond `fired`). Results: `hit` (its life fell, it died or left the list), `changed` (another field it shows changed),
    `miss` (the ammo went down or the item left, the target did not change), `fired` (a point target, or the
    watch was cut short: NOT a hit, nothing judged it), `not shown` (an item with no ammo count, and the target kept its
    life: nothing says that it even left Link), `not fired` (the ammo did not move: no ammo, a help box opened, the item
    is not Link's), `not aimed` (the view could not be turned onto it: no view, neither stick turned it, it left the
    screen, too far), or a stop reason (gone before the shot, no world list, scene changed, event, hurt). `aim` has
    the yaw and pitch from Link to the target, the stick that turned the view, the turns it took and the last `error`
    on the screen (x, y from the reticle; 1 is the screen's half). `assist` only nudges the last bit: the shot is
    moved sideways onto the target's line when its flight already points within 4 degrees of it.

    It answers within about `budget_s` seconds of wall time, however slow the games are: past it the item is put away
    (`not fired`), or after the let-go the shot is left unjudged (`fired`). The same when a call is refused or gets no
    reply; a game that does not answer at all is let go (`no_answer`). `why` is the `reason` again.

    `cue` (a call that says whether the moment has come) times the let-go: once aimed, ZR stays held and the view is
    kept on the target until `cue()` is true, then `delay_frames` more, then the shot. No cue in `cue_frames`: Y puts
    the item away, `not fired`."""
    return _in_time(client, lambda timed, progress: _shoot(
        timed, progress, item, ident, name, at, assist, tilt_frames, draw_frames, hold_frames, watch_frames, cue,
        cue_frames, delay_frames), budget_s, clock)


def _shoot(client, progress, item, ident, name, at, assist, tilt_frames, draw_frames, hold_frames, watch_frames, cue,
           cue_frames, delay_frames):
    key = str(item or "").strip().lower()
    if key not in ITEMS:
        raise ValueError("item: one of %s" % ", ".join(ITEMS))
    assign_name, ammo_item = ITEMS[key]
    if (ident is None) == (at is None):
        raise ValueError("shoot: give the target as `id` (+ `name`) or as `at` [x, y, z], one of them")
    st = _st(client)
    out = progress["out"] = _base(st)
    out.update(item=key, assist=bool(assist), target=None, aim=None)
    link = _pos(st)
    if link is None:
        return _out(out, "not fired", pc.no_position_reason(st), st)
    actor = None
    if ident is not None:
        actor, w = ph.look_near(client, ident)
        stop = ph._no_list(w)
        if stop:
            return _out(out, "not fired", stop, st)
        if ph._gone(actor, name):
            return _out(out, "not fired", "gone", st)
        name = name or actor.get("name")
        point = actor.get("pos")
        if not isinstance(point, (list, tuple)) or len(point) < 3:
            return _out(out, "not fired", "the target has no position", st)
        out["target"] = {"id": actor.get("id"), "name": name, "life": actor.get("life"), "alive": actor.get("alive")}
    else:
        point = [float(v) for v in at]
        if len(point) != 3:
            raise ValueError("at: [x, y, z]")
        out["target"] = {"at": point}
    yaw, pitch = aim_angles(link, point)
    out["aim"] = {"yaw": yaw, "pitch": pitch, "distance_m": round(math.dist(link, point), 2),
                  "pitch_read": False, "note": "the pitch is what the shot needs; the game's aim tilt is not readable"}
    watch = _Watch(st)
    ammo_before = ammo_of(st, ammo_item)
    out["ammo_before"] = ammo_before
    if ammo_item and ammo_before == 0:
        return _out(out, "not fired", "no ammo (%s is 0)" % "/".join(_names(ammo_item)), st)

    client.act("assign %s" % assign_name)
    client.step(2)
    out["frames"] += 2
    t = ph.turn_to(client, point[0], point[2])
    out["turn"] = t
    out["frames"] += t["frames"]
    if not t["turned"]:
        return _out(out, "stopped" if "refused" in t["reason"] else "not fired", "the turn: " + t["reason"],
                    _st(client))
    lock = ph.face_for_lock(client, point[0], point[2])   # ZL takes what is nearest his facing: the named one
    out["lock_turn"] = lock
    out["frames"] += lock["frames"]
    client.input(None, ["ZL"], 2)     # the camera goes behind Link, so the draw (which turns him to it) keeps the way
    client.step(8)
    out["frames"] += 10
    if assist:
        out["assist_reply"] = client.act("aim %.2f %.2f %.2f" % tuple(point))
    client.input(None, ["ZR"], draw_frames)
    out["frames"] += draw_frames
    st = _st(client)
    stop = watch.stop(st)
    if stop:
        return _out(out, "not fired", stop + (" (a help box?)" if stop == "event" else "") + " while drawing", st)
    why = aim_view(client, point, out)
    if not why:
        if tilt_frames:
            client.input([0 if tilt_frames > 0 else 180, 1.0], ["ZR"], abs(int(tilt_frames)))
            out["frames"] += abs(int(tilt_frames))
        client.input(None, ["ZR"], hold_frames)
        out["frames"] += hold_frames
        st, err = _aim_error(client, point)
        if not tilt_frames and (err is None or math.hypot(*err) > AIM_TOL):   # the line through the target, once more
            why = "the aim drifted off before the let-go (%s)" % (
                "off the screen" if err is None else "%.3f %.3f from the reticle" % err)
    if not why and cue is not None:
        waited, seen_cue = 0, cue()
        while not seen_cue and waited < cue_frames and not why and not watch.stop(_st(client)):
            client.input(None, ["ZR"], CUE_LOOK)
            out["frames"] += CUE_LOOK
            waited += CUE_LOOK
            seen_cue = cue()
            if not seen_cue:
                if actor is not None and waited % (CUE_LOOK * 4) == 0:   # a target that moves is followed
                    now, _ = ph.look_near(client, ident)
                    if now is not None and isinstance(now.get("pos"), (list, tuple)) and len(now["pos"]) >= 3:
                        point = now["pos"]
                _, err = _aim_error(client, point)
                if err is None or math.hypot(*err) > AIM_TOL:
                    why = aim_view(client, point, out)
        out["cue"] = {"seen": bool(seen_cue), "waited_frames": waited, "delay_frames": delay_frames}
        if seen_cue:
            why = None
            if delay_frames:
                client.input(None, ["ZR"], delay_frames)
                out["frames"] += delay_frames
        elif not why and not watch.stop(_st(client)):
            why = "the cue did not come in %d frames" % waited
            client.input(None, *AWAY)
            client.step(4)
            out["frames"] += AWAY[1] + 4
            return _out(out, "not fired", why, _st(client))
    st = _st(client)
    stop = watch.stop(st)
    if stop:
        return _out(out, "not fired", stop + (" (a help box?)" if stop == "event" else "") + " while aiming", st)
    if why:
        client.input(None, *AWAY)   # put it away: no shot at a target the view is not on
        client.step(4)
        out["frames"] += AWAY[1] + 4
        st = _st(client)
        return _out(out, "not aimed", why, st)
    if key == "boomerang":
        client.input(None, *THROW)
        progress["released"] = True
        out["frames"] += THROW[1]
    client.input(None, [], RELEASE_FRAMES)
    progress["released"] = True
    out["frames"] += RELEASE_FRAMES
    used = out["frames"]

    seen, judged, why, ended = 0, None, None, None
    while seen < watch_frames:
        n = min(WATCH_LOOK, watch_frames - seen)
        client.step(n)
        seen += n
        st = _st(client)
        if actor is not None:
            now, w = ph.look_near(client, ident)
            stop = ph._interrupted(st, watch.scene, w)
            if stop:
                out["frames"] = used + seen
                return _out(out, "fired", stop + " after the shot (not judged)", st)
            if now is not None and name is not None and now.get("name") != name:
                now = None
            judged, why = _judge(actor, now)
            out["trace"].append([used + seen, now.get("life") if now else None])
            if judged == "hit":
                break
        ended = watch.stop(st)
        if ended and ended != "event":
            break
        ended = None
    out["frames"] = used + seen
    ammo_after = ammo_of(st, ammo_item)
    out["ammo_after"] = ammo_after
    spent = (ammo_before is not None and ammo_after is not None and ammo_after < ammo_before)
    if judged:
        out["seen"] = why
        return _out(out, judged, "the target: " + why, st)
    if ended:
        return _out(out, "fired", ended + " after the shot (not judged)", st)
    if ammo_item and ammo_before is not None and ammo_after is not None and not spent:
        return _out(out, "not fired", "the ammo did not go down (%s %s): the item did not leave Link" %
                    ("/".join(_names(ammo_item)), ammo_after), st)
    if actor is None or not ammo_item:
        return _out(out, "fired", "a point: hit not judged" if actor is None else
                    "the target did not change", st)
    return _out(out, "miss", "the ammo went down (%s -> %s); the target did not change in %d frames: no hit seen" %
                (ammo_before, ammo_after, seen), st)


# --- return_balls -----------------------------------------------------------------------------------------------------

BALLS = ("_Bullet_LightBall", "_Bullet_ChargeLightBall")   # the boss balls a sword sends back (IsRallyBall)
BALL_AIM_M = 1.5          # a ball whose line passes this close to Link's chest is aimed at him
BALL_REACH_M = 2.5        # the sword meets a ball this far from his chest
BALL_LEAD = 6             # the sword button goes down this many frames before the ball is in reach
BALL_WATCH = 45           # frames after a swing for the ball to turn back, hit or go by
BALL_WATCH_LOOK = 4       # ... looking every this many frames
BALL_BY = 3               # looks in a row that see it flying on behind him before it counts as gone by
BALL_NEARER = 0.6         # a ball on its way: this share of the frames left before the swing runs at once
BALL_LOOK_S = 1.0         # the games run free at most this long between two whole-list looks ...
BALL_SEEN_LOOK_S = 0.25   # ... with a ball in the room that is not coming at him (held up, or another player's) ...
BALL_SOONEST_S = 0.1      # ... and at least this long
BALL_FRAMES = 3600        # one minute at 60 frames a second: budget_s ends most calls
BALL_GONE = 3             # looks without the swung ball (and none coming back) before it counts as gone
BALL_TURN_AGAIN = 30      # frames after a turn that did not take (Link knocked down, in a swing) before the next try
BALL_FACE_OFF = 30.0      # degrees off the boss, no ball about: he moved, Link turns to him again
BALL_BUDGET_S = 45.0      # as shoot: the answer comes before a tool client gives up
CHEST_M = 1.0             # Link's chest over his place (which is at his feet)


def ball_eta(pos, vel, link, reach_m=BALL_REACH_M, aim_m=BALL_AIM_M):
    """Frames until a ball at `pos`, moving `vel` (metres a frame), is within `reach_m` of the chest of Link at `link`;
    0 when it is already. None: it is not coming at him (standing, moving away, or its line passes more than `aim_m`
    from him: another player's ball)."""
    d = (link[0] - pos[0], link[1] + CHEST_M - pos[1], link[2] - pos[2])
    speed = math.sqrt(sum(v * v for v in vel))
    if speed < 1e-4:
        return None
    along = sum(a * v for a, v in zip(d, vel)) / speed        # metres to the point of its line nearest him
    if along <= 0:
        return None
    far2 = sum(a * a for a in d)
    off = math.sqrt(max(0.0, far2 - along * along))           # how far its line passes him
    if off > aim_m:
        return None
    if far2 <= reach_m * reach_m:
        return 0.0
    return max(0.0, (along - math.sqrt(max(0.0, reach_m * reach_m - off * off))) / speed)


def _toward(pos, vel, link):
    """Whether something at `pos` moving `vel` is getting nearer Link's chest."""
    return (link[0] - pos[0]) * vel[0] + (link[1] + CHEST_M - pos[1]) * vel[1] + (link[2] - pos[2]) * vel[2] > 0


class _Balls:
    """The rally balls of the world list, each with its speed from the last two walks that moved on."""

    def __init__(self, client, clock=time.monotonic):
        self.client, self.clock, self.seen, self.frame, self.stop = client, clock, {}, None, None
        self.rows, self.shots = [], {}   # the last list; every `_Bullet_` of it so far: {name: [how many, nearest m]}
        self.flying = set()
        self.state, self.others, self.held = {}, None, 0.0   # (held: the seconds the last look took, the games held)

    def look(self):
        """Reads the list. Returns the state of the same frame (the same read: a second one would hold the game again)."""
        begin = self.clock()
        r = self.client.world()
        w = r.get("world") or {}
        self.state = r.get("state") or _st(self.client)
        self.held = self.clock() - begin
        self.stop = ph._no_list(w)
        if self.stop:
            return self.state
        self.others = w.get("other_count")
        self.frame, walk = r.get("frame"), w.get("frame")
        seen, self.rows, flying, link = {}, w.get("actors") or [], set(), _pos(self.state)
        for a in self.rows:
            p = a.get("pos")
            if "_Bullet_" in str(a.get("name") or "") and isinstance(p, (list, tuple)) and len(p) >= 3 and link:
                got = self.shots.setdefault(a["name"], [0, None])
                got[0] += a.get("id") not in self.flying
                near = round(math.dist(p[:3], link), 1)
                got[1] = near if got[1] is None else min(got[1], near)
                flying.add(a.get("id"))
            if not str(a.get("name") or "").endswith(BALLS) or not isinstance(p, (list, tuple)) or len(p) < 3:
                continue
            old = self.seen.get(a.get("id"))
            if old is None:
                seen[a.get("id")] = {"name": a["name"], "pos": list(p), "walk": walk, "from": None, "vel": None}
            elif walk is not None and old["walk"] is not None and walk > old["walk"]:
                vel = [(p[i] - old["pos"][i]) / (walk - old["walk"]) for i in range(3)]
                seen[a.get("id")] = {"name": a["name"], "pos": list(p), "walk": walk, "from": old["walk"], "vel": vel}
            else:
                seen[a.get("id")] = old
        self.seen, self.flying = seen, flying
        return self.state

    def now(self, b):
        """Where the ball is at the game's frame now (the walk that read it can be a few frames old)."""
        late = self.frame - b["walk"] if self.frame is not None and b["walk"] is not None else 0
        return [b["pos"][i] + b["vel"][i] * max(0, late) for i in range(3)]

    def next(self, link, reach_m):
        """(frames until in reach, id, ball) of the ball coming at Link that is there first, or None."""
        best = None
        for i, b in self.seen.items():
            if b["vel"] is None:
                continue
            eta = ball_eta(self.now(b), b["vel"], link, reach_m)
            if eta is not None and (best is None or eta < best[0]):
                best = (eta, i, b)
        return best


def _pass(client, frames):
    """Lets `frames` frames pass inside the time limit: both games of a pair at the same time."""
    client._check()
    (getattr(client, "together", None) or client.step)(frames)


def _after_swing(client, out, balls, ident, vel_in, watch, life0):
    """What became of the swung ball: (returned | missed | hit, why). A stop reason: (None, why)."""
    swung_at, gone, by, used = balls.frame, 0, 0, 0
    while used < BALL_WATCH:
        _pass(client, BALL_WATCH_LOOK)
        used += BALL_WATCH_LOOK
        out["frames"] += BALL_WATCH_LOOK
        st = balls.look()
        life, link = _life(st), _pos(st)
        if life0 is not None and life is not None and life < life0:
            return "hit", "life %s -> %s" % (life0, life)
        stop = watch.stop(st)
        if stop:
            return None, stop
        if balls.stop or link is None:
            return None, balls.stop or pc.no_position_reason(st)
        passed = False
        for i, b in balls.seen.items():
            v = b["vel"]
            if v is None or b["from"] is None or b["from"] < swung_at or math.dist(b["pos"], link) > 12:
                continue   # (a speed read partly from before the swing says nothing about it)
            away = not _toward(b["pos"], v, link)
            back = sum(x * y for x, y in zip(v, vel_in)) < 0
            if away and back:
                return "returned", "it turned back"
            passed = passed or (away and i == ident)
        by = by + 1 if passed else 0
        if by >= BALL_BY:
            return "missed", "it went by"
        gone = 0 if ident in balls.seen else gone + 1
        if gone >= BALL_GONE:
            return "missed", "it left the list before a turn was seen"
    return "missed", "no turn seen in %d frames" % used


class _Wait:
    """The wait for a ball with the games running at full speed. The running game's `state` counts the actors the list
    does not name (`other_count`: the balls are among them) but does not list them, so a whole-list look, which holds
    the game, is taken only when that count rose, or after BALL_LOOK_S (a ball already seen that is not on its way to
    our Link: sooner). The games run at least as long as a look holds them."""

    def __init__(self, client, balls, clock, sleep):
        self.client, self.balls, self.clock, self.sleep = client, balls, clock, sleep
        self.frames, self.seconds, self.life_lost = 0, 0.0, 0

    def run(self, frames, stop):
        """Runs until a look is due, at most `frames` frames or until `stop(state)`. Returns the frames that ran."""
        begin, first = self.clock(), self.balls.frame
        held = self.balls.held   # the last look only: not the swing and the turn before it
        low = [self.balls.others]
        longest = max(BALL_SEEN_LOOK_S if self.balls.seen else BALL_LOOK_S, held)
        soonest = max(BALL_SOONEST_S, 1.5 * held)

        last = [first]

        def done(st):
            ran, now = self.clock() - begin, st.get("frame")
            last[0] = now if now is not None else last[0]
            self.client._check()   # (past budget_s: out of the wait, the games held again)
            if stop(st) or ran >= longest or (first is not None and now is not None and now - first >= frames):
                return True
            count = (st.get("world") or {}).get("other_count")
            if count is None:
                return False
            rose = low[0] is not None and count > low[0]
            low[0] = count if low[0] is None else min(low[0], count)
            return rose and ran >= soonest

        try:
            ph.free_run(self.client, done, sleep=self.sleep)
        finally:
            ran = max(0, (last[0] or 0) - (first or 0))
            self.frames += ran
            self.seconds += self.clock() - begin + held
        return ran

    def report(self):
        return {"frames": self.frames, "seconds": round(self.seconds, 1),
                "fps": round(self.frames / self.seconds, 1) if self.seconds > 0 else None,
                "life_lost": self.life_lost}


def return_balls(client, ident, name=None, count=1, max_frames=BALL_FRAMES, lead_frames=BALL_LEAD,
                 reach_m=BALL_REACH_M, budget_s=BALL_BUDGET_S, clock=time.monotonic, sleep=time.sleep):
    """Send a boss's balls back the way a player does: turn to the boss (`ident`, `name`) with the stick, wait for a
    ball coming at OUR Link, and press the sword (Y) `lead_frames` before it is `reach_m` from his chest; then watch
    what becomes of it. Until `count` balls, `max_frames` frames or `budget_s` seconds. Only the stick and the button:
    nothing is written and no hit is forced. The games run at full speed until a ball comes (`waited`: the frames, the
    seconds and the frames a second of that, looks included, and `life_lost`: life Link lost with no entry in
    `balls`), then in steps that get shorter, single frames only just before the swing. `balls`: one entry a ball,
    `result` returned (it turned back), hit (Link lost life) or missed (it went by, left the list or never turned),
    with the swing's distance, frames to reach and `faced` (Link had been turned to the boss). A turn that does not take
    (Link lies on the floor after a hit) never ends the call: it goes on watching for balls and turns again
    BALL_TURN_AGAIN frames later. `turns_failed` counts them, `turn_failed` says how the last one ended. With no ball
    about he turns again when the boss went more than BALL_FACE_OFF degrees off. `shots`: every boss shot the looks saw,
    {name: [how many, nearest metres]}: none counted in `balls` but some here were another player's, or no rally balls."""
    st = _st(client)
    out = _base(st)
    out.update(balls=[], returned=0, missed=0, hit=0, turns_failed=0)
    raw = client
    client = _Timed(client, budget_s, clock)
    balls = _Balls(client, clock)
    wait = _Wait(client, balls, clock, sleep)

    def done(result, why):
        end = _st(raw)
        lost_waiting(_life(end))
        out["waited"], out["shots"] = wait.report(), balls.shots
        return _out(out, result, why, end)

    def lost_waiting(now):
        if life is not None and now is not None and now < life:
            wait.life_lost += life - now

    def count_as(result, why, **more):
        out["balls"].append(dict(more, result=result, why=why, frame=out["frames"]))
        out[result] += 1

    if _pos(st) is None:
        return _out(out, "stopped", pc.no_position_reason(st), st)
    watch = _Watch(st, hurt_ok=True)
    faced, coming, turn_at = False, None, 0
    life = _life(st)
    try:
        while len(out["balls"]) < count:
            if out["frames"] >= max_frames:
                return done("time", "max_frames (%d) passed" % max_frames)
            client._check()
            st = balls.look()
            stop = balls.stop or watch.stop(st)
            if stop:
                return done("stopped", stop)
            link = _pos(st)
            if link is None:
                return done("stopped", pc.no_position_reason(st))
            now_life = _life(st)
            if coming is not None and life is not None and now_life is not None and now_life < life:
                count_as("hit", "life %s -> %s before the swing" % (life, now_life), ball=coming)
                faced, coming, life = False, None, now_life
                continue
            lost_waiting(now_life)
            life = now_life
            found = balls.next(link, reach_m)
            coming = found[2]["name"] if found else None
            fresh = any(b["vel"] is None for b in balls.seen.values())   # (a new ball: its next place gives its speed)
            boss = next((a for a in balls.rows if a.get("id") == ident and a.get("pos")), None)
            if faced and found is None and boss and st.get("facing") is not None and abs(
                    (pc.yaw_to(link, boss["pos"][0], boss["pos"][2]) - st["facing"] + 180.0) % 360.0 - 180.0) > BALL_FACE_OFF:
                faced = False
            # No turning with a ball at hand, or with one that may be.
            if not faced and not fresh and out["frames"] >= turn_at and (
                    found is None or found[0] > 4 * lead_frames):
                f = ph.face(client, ident, name)
                out["frames"] += (f.get("turn") or {}).get("frames", 0)
                if f["faced"]:
                    faced, turn_at = True, out["frames"] + BALL_TURN_AGAIN
                elif f["reason"].startswith("still "):   # (turn_to's pushes did not take)
                    out["turns_failed"] += 1
                    out["turn_failed"], turn_at = f["reason"], out["frames"] + BALL_TURN_AGAIN
                else:
                    return done("stopped", "facing the boss: " + f["reason"])
                continue
            if found is not None and found[0] <= lead_frames:
                eta, i, b = found
                swing = {"ball": b["name"], "eta_frames": round(eta, 1), "faced": faced,
                         "swing_distance_m": round(math.dist(balls.now(b), (link[0], link[1] + CHEST_M, link[2])), 2)}
                client.input(None, ["Y"], 2)
                out["frames"] += 2
                result, why = _after_swing(client, out, balls, i, b["vel"], watch, life)
                if result is None:
                    return done("stopped", why + " after a swing (that ball is not judged)")
                count_as(result, why, **swing)
                faced, coming, life = False, None, _life(balls.state)
                continue
            if found is not None:   # on its way: most of what is left at once, then less, then frame by frame
                n = max(1, int((found[0] - lead_frames) * BALL_NEARER))
            elif fresh:
                n = 2
            elif hasattr(raw, "resume"):
                left = max_frames - out["frames"]
                out["frames"] += wait.run(left if faced else min(left, max(1, turn_at - out["frames"])), watch.stop)
                continue
            else:
                n = 3               # (a client that cannot let the game run)
            _pass(client, n)
            out["frames"] += n
    except _OutOfTime:
        return done("time", "%g s passed (budget_s); call it again for the balls left" % budget_s)
    return done("done", "%d returned, %d missed, %d hit" % (out["returned"], out["missed"], out["hit"]))


# --- climb ------------------------------------------------------------------------------------------------------------

def climb(client, up=True, to_y=None, face=None, max_frames=MAX_FRAMES, chunk=CHUNK, stuck_looks=STUCK_LOOKS):
    """Climb a ladder or vines up (`up` true) or down with the stick held up or down (0 or 180), `chunk` frames a look,
    until Link's height reaches `to_y` (metres; none: until the height stops moving, which is the top or the bottom).
    `face` [x, z]: turn Link there first (the wall) and press toward it to grab on. Down from a ledge: when A offers
    something (`prompt`) it is pressed first (the game's "climb down").

    Results: `arrived` (at `to_y`), `stopped` (no `to_y`: the height stayed for `stuck_looks` looks after it moved:
    the top or the bottom), `stuck` (`to_y` given and the height stayed for `stuck_looks` looks: Link is not on it, or
    something is in the way), `not climbing` (Link moved across, not up or down: he is walking, not on the wall), or a
    stop (scene changed, a load, an event, hurt: a Skulltula on the vines, timed out)."""
    st = _st(client)
    out = _base(st)
    pos = _pos(st)
    if pos is None:
        return _out(out, "stuck", pc.no_position_reason(st), st)
    out["from_y"] = round(pos[1], 2)
    if to_y is not None and ((up and to_y <= pos[1]) or (not up and to_y >= pos[1])):
        return _out(out, "arrived", "already %s %.2f" % ("above" if up else "below", to_y), st)
    watch = _Watch(st)
    if face:
        t = ph.turn_to(client, face[0], face[1])
        out["turn"] = t
        out["frames"] += t["frames"]
        st = _st(client)
        if not t["turned"]:
            return _out(out, "stuck", "the turn to the wall: " + t["reason"], st)
    if not up and st.get("prompt"):
        client.input(None, ["A"], 2)
        out["frames"] += 2
        out["pressed_a"] = st.get("prompt")
    stick = [0, 1.0] if up else [180, 1.0]
    still, moved_once, last = 0, False, None
    while True:
        st = _st(client)
        pos = _pos(st)
        if pos is None:
            return _out(out, "stuck", pc.no_position_reason(st), st)
        out["trace"].append([out["frames"], round(pos[1], 2)])
        if to_y is not None and ((up and pos[1] >= to_y - 0.1) or (not up and pos[1] <= to_y + 0.1)):
            return _out(out, "arrived", "height %.2f" % pos[1], st)
        stop = watch.stop(st)
        if stop:
            return _out(out, stop.split(" (")[0], stop, st)
        if last is not None:
            dy = pos[1] - last[1]
            flat = math.hypot(pos[0] - last[0], pos[2] - last[2])
            if abs(dy) < CLIMB_STEP_M:
                if flat > 0.3 and moved_once and to_y is None:
                    return _out(out, "stopped", "Link stepped off the %s onto the ledge (%.2f m across at height %.2f)"
                                % ("top" if up else "bottom", flat, pos[1]), st)
                if flat > 0.3 and not moved_once:
                    return _out(out, "not climbing", "Link moved %.2f m across and %.2f m up or down: he is walking, "
                                "not on a ladder or vines (face the wall with `face`)" % (flat, dy), st)
                still += 1
            elif (dy > 0) != up:
                return _out(out, "not climbing", "the height went the wrong way (%.2f m): Link is not on the wall" % dy,
                            st)
            else:
                still, moved_once = 0, True
        if to_y is None and moved_once and still >= 2:   # not 4 looks of stick at the top: Link would walk off it
            return _out(out, "stopped", "the height stays at %.2f: the %s" % (pos[1], "top" if up else "bottom"), st)
        if still >= stuck_looks:
            if to_y is None and moved_once:
                return _out(out, "stopped", "the height stays at %.2f: the %s" % (pos[1], "top" if up else "bottom"),
                            st)
            return _out(out, "stuck", "the height stayed at %.2f for %d looks (%d frames)%s" % (
                pos[1], still, still * chunk, "" if moved_once else ": Link never climbed (not on a ladder or vines?)"),
                st)
        if out["frames"] >= max_frames:
            return _out(out, "timed out", "after %d frames at height %.2f" % (out["frames"], pos[1]), st)
        last = pos
        n = min(chunk, max_frames - out["frames"])
        client.input(stick, [], n)
        out["frames"] += n


# --- push -------------------------------------------------------------------------------------------------------------

def _across(pos, x, z, yaw):
    """How far `pos` is to the right-hand side (yaw + 90) of the line through (x, z) along `yaw`."""
    r = math.radians(yaw + 90.0)
    return (pos[0] - x) * math.sin(r) + (pos[2] - z) * math.cos(r)


def _line_up(client, x, z, yaw, out):
    """Step Link sideways onto the line through (x, z) along `yaw` (light pushes of the stick), then turn him along it.
    Returns (state, stop): `stop` is a (result, reason) or None."""
    st = _st(client)
    for _ in range(LINE_ROUNDS):
        pos = _pos(st)
        if pos is None:
            return st, ("stuck", pc.no_position_reason(st))
        side = _across(pos, x, z, yaw)
        if abs(side) <= LINE_TOL_M:
            break
        why = _refused(client.move((yaw + (-90.0 if side > 0 else 90.0)) % 360, ph.TURN_STRENGTH, ph.TURN_FRAMES,
                                   check=False))
        if why:
            return st, ("stopped", "move refused: " + why)
        out["frames"] += ph.TURN_FRAMES
        st = _st(client)
    pos, r = _pos(st), math.radians(yaw)
    t = ph.turn_to(client, pos[0] + 20.0 * math.sin(r), pos[2] + 20.0 * math.cos(r), tol=LINE_TOL_DEG)
    out["turn"] = t
    out["frames"] += t["frames"]
    st = _st(client)
    if not t["turned"]:
        return st, ("stopped" if "refused" in t["reason"] else "stuck", "the turn to the block: " + t["reason"])
    return st, None


def _is_grab(prompt):
    return isinstance(prompt, str) and prompt.strip().lower() == "grab"


def push(client, ident, distance_m=None, name=None, yaw=None, max_frames=MAX_FRAMES, chunk=CHUNK,
         stuck_looks=PUSH_STUCK_LOOKS, stand_m=PUSH_STAND_M, pull=False, steps=None):
    """Grab the block `ident` (+ `name`, from the world list) and push it, or `pull` it, `distance_m` metres (or `steps`
    of PUSH_STEP_LEN_M) along world yaw `yaw`, the way the BLOCK goes. No yaw: the compass way nearest to Link's own
    side of it (a push away from him, a pull toward him); the list has no turn of a block, so give `yaw` for a block
    that is not square to the compass.

    The game offers "Grab" only near the middle of one of the block's four faces: about 0.1 m to either side of the
    face's middle line, facing it, feet no lower than the block's base and at most about 0.25 m above it. So Link
    walks to the face, steps sideways onto its middle line, turns square to it and leans on it, a few frames a look,
    until A offers "Grab". Then A is held `GRAB_FRAMES` (a short tap climbs), the stick pushes or pulls with A still
    held (a frame without A lets go), and A is let go at the end. With no prompt he never goes on leaning: that makes
    him climb the block. He steps back and tries once more, then stops.

    Results: `pushed` / `pulled`, `no prompt` (the reason has where he stood against what the game asks), `not grabbed`
    (A was held on the prompt and nothing took), `stuck` (grabbed, but it did not move for `stuck_looks` looks), `slipped`
    (Link left the block), `stopped` (the bridge refused a move), `not reached` (the walk to the face stopped), or a stop
    (gone, no world list, scene changed, event, hurt, timed out). `moved_m` is how far the block went along the way
    asked, measured again after the let-go."""
    st = _st(client)
    out = _base(st)
    out.update(moved_m=0.0, block=None, grab={"prompt": None, "held": False})
    if distance_m is None:
        distance_m = (1 if steps is None else steps) * PUSH_STEP_LEN_M
    a, w = ph.look_near(client, ident)
    stop = ph._no_list(w)
    if stop:
        return _out(out, "stuck", stop, st)
    if ph._gone(a, name):
        return _out(out, "gone", "gone", st)
    name = name or a.get("name")
    start = a.get("pos")
    link = _pos(st)
    if link is None or not start:
        return _out(out, "stuck", pc.no_position_reason(st) if link is None else "the block has no position", st)
    if yaw is None:
        face = round(pc.yaw_to(link, start[0], start[2]) / 90.0) * 90.0
        yaw = face + (180.0 if pull else 0.0)
    yaw = float(yaw) % 360
    face = (yaw + 180.0) % 360 if pull else yaw          # the way Link looks at the block
    dx, dz = math.sin(math.radians(yaw)), math.cos(math.radians(yaw))
    fx, fz = math.sin(math.radians(face)), math.cos(math.radians(face))
    out.update(block={"id": a.get("id"), "name": name, "from": start}, yaw=round(yaw, 1), pull=bool(pull))
    watch = None
    for attempt in range(GRAB_TRIES):
        r = pc.walk_to(client, start[0] - fx * stand_m, start[2] - fz * stand_m, tolerance=0.3,
                       max_frames=min(240, max_frames))
        out["frames"] += r.get("frames", 0)
        if not r.get("arrived"):
            st = pc.game_of(r["state"]) if isinstance(r.get("state"), dict) else _st(client)
            at = _pos(st)
            # A block wider than `stand_m` stops him short of the point: against the right face is near enough.
            why = str(r.get("reason"))
            if not at or not r.get("frames") or why.startswith(("scene changed", "loading", "event", "move refused")) \
                    or abs(_across(at, start[0], start[2], face)) > 0.6 \
                    or not 0.5 < (start[0] - at[0]) * fx + (start[2] - at[2]) * fz < FACE_MAX_M:
                return _out(out, "not reached", "the walk to the block's side: " + why, st)
        st, stop = _line_up(client, start[0], start[2], face, out)
        if stop:
            return _out(out, stop[0], stop[1], st)
        watch = watch or _Watch(st)
        floor = _pos(st)[1]
        leaned, touching, last = 0, 0, _pos(st)
        while not _is_grab(st.get("prompt")) and leaned < GRAB_LEAN_FRAMES and touching < 2:
            why = _refused(client.move(face, GRAB_LEAN_STRENGTH, 4, check=False))
            if why:
                return _out(out, "stopped", "move refused: " + why, st)
            leaned += 4
            out["frames"] += 4
            st = _st(client)
            stop = watch.stop(st)
            if stop:
                return _out(out, stop.split(" (")[0], stop, st)
            pos = _pos(st) or last
            touching = touching + 1 if math.dist(pos, last) < 0.01 else 0      # he stands against it: no more leaning
            last = pos
        if _is_grab(st.get("prompt")):
            break
    pos = _pos(st) or link
    off = (face - float(st.get("facing") or 0.0) + 180.0) % 360.0 - 180.0
    out["grab"] = {"prompt": st.get("prompt"), "held": False, "tries": attempt + 1,
                   "side_m": round(_across(pos, start[0], start[2], face), 2),
                   "gap_m": round((start[0] - pos[0]) * fx + (start[2] - pos[2]) * fz, 2),
                   "above_base_m": round(pos[1] - start[1], 2), "facing_off": round(off, 1)}
    g = out["grab"]
    if not _is_grab(g["prompt"]):
        why = "A offers %s, not Grab, after %d tries: Link is %.2f m to the side of the face's middle, %.2f m from " \
              "the block's centre, feet %.2f m above its base, %.0f degrees off" \
              % (g["prompt"] or "nothing", g["tries"], g["side_m"], g["gap_m"], g["above_base_m"], g["facing_off"])
        if pos[1] > floor + 0.5:
            why += "; he climbed onto it"
        elif not -0.1 <= g["above_base_m"] <= 0.35:
            why += "; the game wants the feet 0 to 0.25 m above the base: try another face"
        elif abs(g["side_m"]) > 0.1:
            why += "; the game wants him within 0.1 m of the middle: something stands in the way"
        return _out(out, "no prompt", why, st)
    client.input(None, ["A"], GRAB_FRAMES)
    out["frames"] += GRAB_FRAMES
    st = _st(client)
    g.update(held=True, after=st.get("prompt"))
    now = _pos(st)
    if now and now[1] > floor + 0.5:
        return _out(out, "not grabbed", "Link went up %.2f m: he climbed onto the block instead of grabbing it"
                    % (now[1] - floor), st)
    stop = watch.stop(st)
    if stop:
        return _out(out, stop.split(" (")[0], stop + " while grabbing", st)
    if _is_grab(st.get("prompt")):
        return _out(out, "not grabbed", "A was held %d frames and still offers Grab" % GRAB_FRAMES, st)

    def moved_now(p):
        return (p[0] - start[0]) * dx + (p[2] - start[2]) * dz

    def let_go(result, reason):
        """A and the stick are up: wait for the block to come to rest, then measure it."""
        client.step(LET_GO_FRAMES)
        out["frames"] += LET_GO_FRAMES
        b, _ = ph.look_near(client, ident)
        if not ph._gone(b, name) and b.get("pos"):
            out["moved_m"] = round(moved_now(b["pos"]), 2)
            out["block"]["to"] = b["pos"]
        end = _st(client)
        g["let_go"] = True
        return _out(out, result, reason + "; %.2f m after the let-go" % out["moved_m"], end)

    still, last_moved = 0, 0.0
    while True:
        a, w = ph.look_near(client, ident)
        st = _st(client)
        stop = ph._interrupted(st, watch.scene, w) or watch.stop(st)
        if stop:
            return _out(out, stop.split(" (")[0], stop, st)
        if ph._gone(a, name):
            return _out(out, "gone", "the block left the list", st)
        p = a.get("pos") or start
        moved = moved_now(p)
        out["moved_m"] = round(moved, 2)
        link = _pos(st)
        out["trace"].append([out["frames"], round(moved, 2)])
        if moved >= distance_m - PUSH_DONE_M:
            return let_go("pulled" if pull else "pushed", "the block moved %.2f m" % moved)
        if link and math.hypot(link[0] - p[0], link[2] - p[2]) > max(stand_m, g["gap_m"]) + 1.0:
            return let_go("slipped", "Link is %.1f m from the block: he let go of it"
                          % math.hypot(link[0] - p[0], link[2] - p[2]))
        still = still + 1 if moved - last_moved < PUSH_STEP_M else 0
        if still >= stuck_looks:
            return let_go("stuck", "grabbed, but the block did not move for %d frames (moved %.2f m of %.2f): blocked, "
                          "or at its end" % (still * chunk, moved, distance_m))
        if out["frames"] >= max_frames:
            return let_go("timed out", "the block moved %.2f m of %.2f" % (moved, distance_m))
        last_moved = moved
        n = min(chunk, max_frames - out["frames"])
        # A stays held with the stick: a frame without A lets go of the block. `move` presses no button, so the stick
        # comes from the camera view, as the bridge turns it.
        stick = move_stick(st.get("view"), yaw)
        if stick is None:
            return let_go("stopped", "no camera view in the state for the stick (A must stay held)")
        client.input(stick, ["A"], n)
        out["frames"] += n


# --- jump -------------------------------------------------------------------------------------------------------------

def jump(client, x, z, land_y=None, tolerance=0.6, max_frames=240, chunk=4, stuck_looks=STUCK_LOOKS):
    """Run straight at (x, z) at full stick, so Link jumps off the edge by himself (the game jumps a run off a ledge;
    a walk off it only drops), until he lands near the point. No detours: a side step at a ledge is a fall.

    `land_y`: the height of the far side. Results: `landed` (within `tolerance` of the point and on the ground, and
    not more than FALL_M below `land_y`), `fell` (on the ground more than FALL_M below `land_y`), `respawned` (Link was put back: a pit or a void; the life may be lower), `stuck` (no nearer for
    `stuck_looks` looks on the ground: a wall, or the edge does not jump; a fall that carries him past the point is not stuck), `stopped` (the bridge refused the move: no camera, an
    event; no frame ran), or a stop (scene changed, event, timed out). On the ground means two looks in a row with the
    height steady (ON_GROUND_M), so the top of the arc is not taken for a landing; within `tolerance` of the point and
    down (one steady look, or within AT_LAND_M of `land_y`) the stick lets go, so Link stops there and the landing is called two looks (2 x `chunk` frames) after he comes down. The trace
    has [frames, x, y, z] at each look."""
    st = _st(client)
    out = _base(st)
    pos = _pos(st)
    if pos is None:
        return _out(out, "stuck", pc.no_position_reason(st), st)
    watch = _Watch(st, hurt_ok=True)
    out.update(target=[x, z], land_y=land_y, from_y=round(pos[1], 2))
    still, last, ground, prev_y, best = 0, pos, 0, pos[1], math.hypot(x - pos[0], z - pos[2])
    air = False
    while True:
        st = _st(client)
        pos = _pos(st)
        if pos is None:
            return _out(out, "stuck", pc.no_position_reason(st), st)
        out["trace"].append([out["frames"], round(pos[0], 2), round(pos[1], 2), round(pos[2], 2)])
        dist = math.hypot(x - pos[0], z - pos[2])
        stop = watch.stop(st)
        if stop and stop != "event":
            return _out(out, stop.split(" (")[0], stop, st)
        jumped = math.hypot(pos[0] - last[0], pos[2] - last[2])
        if out["frames"] > 0 and jumped > RESPAWN_M:
            return _out(out, "respawned", "Link was put back %.1f m away (a pit or a void)" % jumped, st)
        if stop == "event":
            return _out(out, "event", "event", st)
        if abs(pos[1] - prev_y) > ON_GROUND_M:
            air, ground = True, 0
        else:
            ground += 1
        out["airborne"] = out.get("airborne") or air
        below = land_y is not None and pos[1] < land_y - FALL_M
        if ground >= 2 and below:
            return _out(out, "fell", "on the ground at %.2f, %.2f below the landing" % (pos[1], land_y - pos[1]), st)
        if dist <= tolerance and ground >= 2:
            return _out(out, "landed", "at the point, height %.2f%s" % (pos[1], "" if air else " (no jump was seen)"),
                        st)
        if dist < best - JUMP_STEP_M or dist <= tolerance:   # at the point: waiting to land is not stuck
            best, still = min(best, dist), 0
        elif ground >= 1:   # in the air nothing is stuck: a long fall may carry him past the point before he is down
            still += 1
        if still >= stuck_looks:
            return _out(out, "stuck", "no nearer than %.2f m for %d frames (a wall, or the edge is not a jump)" %
                        (best, still * chunk), st)
        if out["frames"] >= max_frames:
            return _out(out, "timed out", "%.2f m from the point" % dist, st)
        last, prev_y = pos, pos[1]
        n = min(chunk, max_frames - out["frames"])
        # At the point and down (one steady look, or at the height of `land_y`): let go of the stick, or Link runs on
        # past it before the second steady look. In the air the stick stays full: a point just past a gap's far edge
        # is within tolerance while he is still over the gap, and the game may not keep his speed with the stick at 0.
        down = ground >= 1 or (land_y is not None and abs(pos[1] - land_y) <= AT_LAND_M)
        hold = 0.0 if dist <= tolerance and down else 1.0
        why = _refused(client.move(pc.yaw_to(pos, x, z) % 360, hold, n, check=False))
        if why:
            return _out(out, "stopped", "move refused: " + why, st)
        out["frames"] += n
