"""Water and horse verbs for the play-test kit (MCP plan item 6): swim, dive, mount, ride, dismount.

They read the state's `swimming` and `riding` (docs/playtest.md, "State"): `swimming` is our Link's main action verb
Swim (84) or WaterDive (18) (coop_playtest_core.h MotionMembers); `riding` is the ride module's read, the same one
that sends PLAYER_RIDE (lichii/hook/coop_ride.cpp WeRide). Either is null in a module without them: the verbs then
say so (`no read`) and never guess.

Buttons: getting on Epona is A, the way tools/autotest/ingame/test_epona.py does it (`press A 12`, then up to 150 frames
for the ride line). Getting off: #388 saw A on a standing horse give no dismount (the verb stayed Ride, twice), so
`dismount` tries B first and A second (DISMOUNT_BUTTONS; `buttons` says which ones it pressed). Not proven in the game
which one it is. The horse waits for her to stop first.

Starting her: #388 saw full stick for 32 frames move her about 0.3 m (`stuck`). `ride` now taps A (a spur) before a push
that follows a look with no progress, and gives the horse RIDE_STUCK_LOOKS looks, not STUCK_LOOKS, before `stuck`.

Where the rider is: `ride` and `dismount` follow the horse's own place in the world list (the objects walk reads it each
frame), not the state's `pos`. Our Link's `pos` is Longshot's Link sample (taken in Link's update): on the horse it was
seen not to change while she was ridden (#388 ride 'stuck' at the mount point), and a horse still galloping after the
stick ended took A as a spur, not a dismount.

Steering her: NEXT102 saw her stand at one place for 78 frames of 8-frame pushes with a spur (A alone, the stick
centred) between them. A horse turns on the spot before she walks, and a centred stick ends the turn. So the spur is
A with the stick the camera view gives for the yaw (kit_move.move_stick, the bridge's own rule), and the push right
after it is a `move` of RIDE_CHUNK frames: no frame with a centred stick between them. The push is never one stick
held for the whole chunk: the stick means a direction from the camera, and on the horse the camera swings round behind
her as she turns, so a held stick turns her on and on (a held side stick rides a circle: hs-epona-seen.B.txt). #401
saw that: 1.5 m, then she turned away from the point (149.7, then 137.7, the point at 176) and stood turning through
every later spur. `move` turns the yaw into the stick at each pad read with that frame's camera, so she turns to
the point and keeps it. `steer` is `move`. The dive button is not proven on the Longshot build: `dive` takes `button` (A by
default) and judges the dive by the height going down, not by the button."""
import math

import kit_move as km
import playtest_client as pc
import playtest_helpers as ph

VERBS = ("swim", "dive", "mount", "ride", "dismount")
MAX_FRAMES = 600
CHUNK = 8
STUCK_LOOKS = 4
RIDE_STUCK_LOOKS = 8       # a standing horse turns and speeds up slowly (#388: 0.3 m in 32 frames)
RIDE_STALL_FRAMES = 60     # on the horse: moved less than RIDE_STALL_M in this many frames is `stuck` (NEXT104: a
RIDE_STALL_M = 0.5         # rocky corner held her ~200 frames while each look still crept a little nearer)
RIDE_CHUNK = 30            # frames per push on the horse: she turns on the spot first (her place does not change)
STEP_M = 0.1              # a look that brings Link less than this nearer made no progress
EPONA = "Animal_Epona_Adult"   # the horse actor (test_epona.py EPONA)
MOUNT_NEAR_M = 1.5        # test_epona.py BESIDE: the old rows got on from 1.5 m
PRESS_FRAMES = 12         # test_epona.py: 'press A 12'
MOUNT_WAIT = 150          # test_epona.py: 'wait 150' after each press
MOUNT_TRIES = 2
WALK_FRAMES_PER_M = 25    # the walk's frame budget per metre to a far horse (NEXT110: 41-45 m, 120 frames gave 5 m)
WALK_SLACK = 120          # ... plus this many frames
HORSE_WAIT = 600          # frames `mount` waits for a called horse to enter the world list (NEXT111b: about 400)
HORSE_LOOK = 10
SIDESTEP_M = 3.0          # a stuck walk: step this far to one side (then the other), walk again
SIDESTEP_TRIES = 2
SIDESTEP_FRAMES = 90      # at most this many frames per sidestep
DISMOUNT_STOP = 30        # frames with no stick before the press when the horse's place is not in the world list
DISMOUNT_SETTLE = 240     # at most this many frames for the horse to stand (looked at every SETTLE_LOOK frames)
SETTLE_LOOK = 10
SETTLE_M = 0.05           # a look that moved the horse less than this: she stands
SETTLE_LOOKS = 2          # standing for this many looks in a row
DISMOUNT_BUTTONS = ("B", "A")   # one try each, in this order (#388: A on a standing horse stayed Ride)
DISMOUNT_WAIT = 120
DIVE_M = 0.5              # a dive: the height went this far below where the swim started
DIVE_FRAMES = 60
SURFACE_LOOK = 4


def _flag(st, key):
    v = st.get(key)
    return v if isinstance(v, bool) else None


def _no_read(st, key):
    return "the state has no `%s` (a module without the read, or no Link: %s)" % (
        key, pc.no_position_reason(st) if not st.get("pos") else "no verb read")


def _travel(client, x, z, key, tolerance, max_frames, chunk, spur=False, locate=None):
    """Stick toward (x, z) while the state's `key` (swimming or riding) stays true. Results: arrived, stuck (no nearer
    for STUCK_LOOKS looks), left (`key` went false: out of the water, off the horse), not swimming / not riding (false
    at the start), no read, or a stop (km._Watch). `locate(st)`: the place to judge by in place of the state's `pos`
    (the horse's), None for the state's."""
    st = km._st(client)
    out = km._base(st)
    word = "swimming" if key == "swimming" else "riding"
    if _flag(st, key) is None:
        return km._out(out, "no read", _no_read(st, key), st)
    if not st[key]:
        return km._out(out, "not " + word, "the state's `%s` is false: Link is not %s" % (key, word), st)
    watch = km._Watch(st)
    still, best = 0, None
    seen = []   # (riding: the horse's own places only, [frames, x, y, z]; never Link's sampled pos)
    stuck_looks = RIDE_STUCK_LOOKS if key == "riding" else STUCK_LOOKS
    while True:
        st = km._st(client)
        found = locate(st) if locate else None
        pos = found or km._pos(st)
        if pos is None:
            return km._out(out, "stuck", pc.no_position_reason(st), st)
        dist = math.hypot(x - pos[0], z - pos[2])
        out["trace"].append([out["frames"], round(pos[0], 2), round(pos[1], 2), round(pos[2], 2)])
        if dist <= tolerance:
            return km._out(out, "arrived", "%.2f m from the point" % dist, st)
        stop = watch.stop(st)
        if stop:
            return km._out(out, stop.split(" (")[0], stop, st)
        if _flag(st, key) is False:
            return km._out(out, "left", "the state's `%s` went false at %.2f m from the point (%s)" % (
                key, dist, "out of the water" if key == "swimming" else "off the horse"), st)
        if key == "riding" and found:
            seen.append([out["frames"], pos[0], pos[1], pos[2]])
            stall = _stalled(seen)
            if stall is not None:
                return km._out(out, "stuck", "the horse moved %.2f m in the last %d frames (%.2f m left): blocked (a "
                               "wall, a ledge) or not walking" % (stall[0], stall[1], dist), st)
        if best is not None and dist > best - STEP_M:
            still += 1
            if still >= stuck_looks:
                return km._out(out, "stuck", "no nearer for %d looks (%.2f m left)" % (still, dist), st)
        else:
            still, best = 0, dist if best is None else min(best, dist)
        if out["frames"] >= max_frames:
            return km._out(out, "timed out", "after %d frames, %.2f m left" % (out["frames"], dist), st)
        n = min(chunk, max_frames - out["frames"])
        if len(out["trace"]) >= 2:   # (a horse at a gallop covers a push's metres fast: no push past the point)
            f0, x0, _, z0 = out["trace"][-2]
            speed = math.hypot(pos[0] - x0, pos[2] - z0) / max(1, out["frames"] - f0)
            if speed > 0.01:
                n = max(2, min(n, int(dist / speed)))
        yaw = pc.yaw_to(pos, x, z) % 360
        if spur or (key == "riding" and still > 0):   # (riding: a look with no progress is followed by a spur)
            out["spurs"] = out.get("spurs", 0) + 1
            # (A with this frame's stick: a centred stick stops her turning; 2 frames, so its camera is still hers)
            client.input(km.move_stick(st.get("view"), yaw), ["A"], 2)
            out["frames"] += 2
        if key == "riding":   # (never one held stick: the camera turns with her, #401; `move` re-aims each read)
            out["steer"] = "move"
        r = client.move(yaw, 1.0, n, check=False)
        why = km._refused(r)
        if why:
            return km._out(out, "stopped", "move refused: " + why, st)
        if isinstance(r, dict):   # (what the pad hook did: the in-game check reads these when nothing moves)
            out["move"] = {k: r.get(k) for k in ("reads", "no_camera", "stick", "view")}
        out["frames"] += n


def _stalled(trace):
    """(metres, frames) when the newest trace point is under RIDE_STALL_M from the newest point at least
    RIDE_STALL_FRAMES frames older; None while she moves, the trace is shorter, or she has not yet got going (moved
    RIDE_STALL_M from the first point: a standing horse turns on the spot and speeds up slowly)."""
    f1, x1, _, z1 = trace[-1]
    if not any(math.hypot(x - trace[0][1], z - trace[0][3]) >= RIDE_STALL_M for _, x, _, z in trace):
        return None
    for f0, x0, _, z0 in reversed(trace[:-1]):
        if f1 - f0 >= RIDE_STALL_FRAMES:
            moved = math.hypot(x1 - x0, z1 - z0)
            return (moved, f1 - f0) if moved < RIDE_STALL_M else None
    return None


def swim(client, x, z, tolerance=0.8, max_frames=MAX_FRAMES, chunk=CHUNK):
    """Swim to (x, z) on the surface: the stick toward the point while `swimming` stays true."""
    return _travel(client, x, z, "swimming", tolerance, max_frames, chunk)


def ride(client, x, z, tolerance=2.0, spur=False, max_frames=MAX_FRAMES, chunk=RIDE_CHUNK, name=EPONA):
    """Ride Epona to (x, z): the stick toward the point while `riding` stays true, judged by the horse's place in the
    world list (the state's `pos` when she is not in it). `spur`: A before each push; without it, A after a
    look that made no progress (`spurs` counts them). `pos_from` says which place was used."""
    ident = _ridden_horse(client, name)
    locate = (lambda st: _horse_at(client, ident)) if ident is not None else None
    out = _travel(client, x, z, "riding", tolerance, max_frames, chunk, spur=spur, locate=locate)
    out["pos_from"] = "horse" if ident is not None else "link"
    if ident is not None:
        out["horse_pos"] = _horse_at(client, ident)
    return out


def dive(client, button="A", frames=DIVE_FRAMES):
    """Dive from the surface: `button` pressed, then `frames` frames looked at every SURFACE_LOOK frames. Results:
    dived (the height went DIVE_M or more below the start; `depth_m` is the deepest), no dive (it did not), not
    swimming, no read, or a stop. `verbs` lists the action verbs seen on the way."""
    st = km._st(client)
    out = km._base(st)
    if _flag(st, "swimming") is None:
        return km._out(out, "no read", _no_read(st, "swimming"), st)
    if not st["swimming"]:
        return km._out(out, "not swimming", "the state's `swimming` is false: dive from the water's surface", st)
    pos = km._pos(st)
    if pos is None:
        return km._out(out, "no dive", pc.no_position_reason(st), st)
    top, low, verbs = pos[1], pos[1], []
    watch = km._Watch(st)
    client.input(None, [button], 2)
    out["frames"] += 2
    out["button"] = button
    while out["frames"] < frames:
        n = min(SURFACE_LOOK, frames - out["frames"])
        client.step(n)
        out["frames"] += n
        st = km._st(client)
        name = st.get("verb_name") or st.get("verb")
        if name is not None and (not verbs or verbs[-1] != name):
            verbs.append(name)
        p = km._pos(st)
        if p is not None:
            low = min(low, p[1])
            out["trace"].append([out["frames"], round(p[1], 2)])
        stop = watch.stop(st)
        if stop:
            out.update(verbs=verbs, depth_m=round(top - low, 2))
            return km._out(out, stop.split(" (")[0], stop, st)
    out.update(verbs=verbs, depth_m=round(top - low, 2))
    if top - low >= DIVE_M:
        return km._out(out, "dived", "down %.2f m from the surface" % (top - low), st)
    return km._out(out, "no dive", "the height went down only %.2f m after %s (%d frames)" % (
        top - low, button, frames), st)


def _nearest_horse(client, name):
    w = client.world()["world"] or {}
    why = ph._no_list(w)
    if why:
        return None, why
    pos = km._pos(km._st(client))
    best = None
    for a in w.get("actors", []):
        if a.get("name") == name and a.get("pos"):
            d = math.dist(pos, a["pos"]) if pos else 0.0   # (no Link place: the first one listed)
            if best is None or d < best[0]:
                best = (d, a)
    return (best[1] if best else None), None


def _ridden_horse(client, name=EPONA):
    """The id of the horse Link rides (the nearest `name` in the world list), None when the list has none."""
    try:
        horse, why = _nearest_horse(client, name)
    except Exception:   # (an older bridge without get_world: judge by the state's pos)
        return None
    return None if why or horse is None else horse.get("id")


def _horse_at(client, ident):
    """The horse's place from the world list, None when it is not there."""
    w = client.world()["world"] or {}
    for a in w.get("actors", []):
        if a.get("id") == ident and a.get("pos"):
            return list(a["pos"])
    return None


def _settle(client, ident, out):
    """Steps until the horse stands (moved under SETTLE_M for SETTLE_LOOKS looks), up to DISMOUNT_SETTLE frames; with
    no place for her, DISMOUNT_STOP frames. True when she was seen to stand."""
    last = _horse_at(client, ident) if ident is not None else None
    if last is None:
        client.step(DISMOUNT_STOP)
        out["frames"] += DISMOUNT_STOP
        return False
    used = still = 0
    while used < DISMOUNT_SETTLE:
        client.step(SETTLE_LOOK)
        used += SETTLE_LOOK
        out["frames"] += SETTLE_LOOK
        p = _horse_at(client, ident)
        if p is None:
            return False
        moved = math.dist(p, last)
        out["horse_moved_m"] = round(out.get("horse_moved_m", 0.0) + moved, 2)
        still = still + 1 if moved < SETTLE_M else 0
        last = p
        if still >= SETTLE_LOOKS:
            return True
    return False


def _wait_riding(client, want, frames, out):
    """Steps up to `frames`, looking every 10; True once `riding` is `want`."""
    used = 0
    while used < frames:
        n = min(10, frames - used)
        client.step(n)
        used += n
        out["frames"] += n
        if _flag(km._st(client), "riding") is want:
            return True
    return False


def _walk_to_horse(client, ident, name, frames, out):
    """go_to_actor in calls of at most ph.MAX_FRAMES until it arrives, stops for a reason other than the call's frame
    limit, or `frames` are used. Adds the frames to out["frames"]; the last walk's result (`reason` 'timed out' when the
    budget ran out)."""
    left = max(1, frames)
    while True:
        walk = ph.go_to_actor(client, ident, name, near_m=MOUNT_NEAR_M, max_frames=min(ph.MAX_FRAMES, left))
        used = max(1, walk.get("frames", 0))
        out["frames"] += walk.get("frames", 0)
        out["walk"] = {k: walk.get(k) for k in ("arrived", "reason", "distance")}
        left -= used
        if walk.get("arrived") or walk.get("reason") != "timed out" or left <= 0:
            return walk


def _wait_horse(client, name, out):
    """Steps up to HORSE_WAIT frames, looking every HORSE_LOOK, until `name` is in the world list.
    Returns (horse, why) as _nearest_horse."""
    used = 0
    while True:
        horse, why = _nearest_horse(client, name)
        if why or horse is not None or used >= HORSE_WAIT:
            return horse, why
        client.step(HORSE_LOOK)
        used += HORSE_LOOK
        out["frames"] += HORSE_LOOK
        out["waited_for_horse"] = used


def _sidestep(client, ident, side, out):
    """Walks about SIDESTEP_M to the `side` (+1 left, -1 right) of the line to the horse. True when it moved."""
    here = km._pos(km._st(client))
    horse = _horse_at(client, ident)
    if not here or not horse:
        return False
    yaw = math.degrees(math.atan2(horse[0] - here[0], horse[2] - here[2])) + 90.0 * side
    start, used = here, 0
    while used < SIDESTEP_FRAMES:
        if km._refused(client.move(yaw, 1.0, CHUNK, check=False)):
            break
        used += CHUNK
        out["frames"] += CHUNK
        now = km._pos(km._st(client))
        if now and math.dist(now, start) >= SIDESTEP_M:
            break
    now = km._pos(km._st(client))
    return bool(now) and math.dist(now, start) >= STEP_M


def mount(client, ident=None, name=EPONA, max_frames=MAX_FRAMES):
    """Get on the horse: the nearest `name` (or the actor `ident` from get_world), walked to within MOUNT_NEAR_M,
    turned to, A pressed PRESS_FRAMES frames, then up to MOUNT_WAIT frames for `riding`; MOUNT_TRIES rounds. Results:
    mounted, already riding, no horse (none in the world list), not reached (the walk stopped; `walk` says why),
    not mounted (A gave no ride), no read."""
    st = km._st(client)
    out = km._base(st)
    if _flag(st, "riding") is None:
        return km._out(out, "no read", _no_read(st, "riding"), st)
    if st["riding"]:
        return km._out(out, "already riding", "the state's `riding` is true", st)
    if ident is None:
        horse, why = _wait_horse(client, name, out)
        if why:
            return km._out(out, "no horse", why, st)
        if horse is None:
            return km._out(out, "no horse", "no %s in the world list after %d frames (adult Link in Hyrule Field or "
                           "Lon Lon Ranch; Epona's Song calls her)" % (name, HORSE_WAIT), st)
        ident = horse.get("id")
    waited = out["frames"]
    horse_pos = _horse_at(client, ident)
    here = km._pos(km._st(client))
    far = math.dist(here, horse_pos) if horse_pos and here else 0.0
    budget = max(max_frames, int(far * WALK_FRAMES_PER_M) + WALK_SLACK) + waited   # (scales with the distance to her)
    for attempt in range(1, MOUNT_TRIES + 1):
        walk = _walk_to_horse(client, ident, name, budget - out["frames"], out)
        for i in range(SIDESTEP_TRIES):
            if walk.get("arrived") or not walk.get("stuck"):
                break
            out["sidesteps"] = i + 1
            _sidestep(client, ident, 1 if i == 0 else -1, out)
            walk = _walk_to_horse(client, ident, name, max(budget - out["frames"], ph.MAX_FRAMES), out)
        if not walk.get("arrived"):
            d = walk.get("distance")
            why = walk.get("reason")
            if walk.get("stuck"):
                p = km._pos(km._st(client))
                where = "%.0f, %.0f" % (p[0], p[2]) if p else "?"
                why = "stuck at %s%s" % (where, ", epona %.0f m away" % d if d is not None else "")
            elif why == "timed out" and d is not None:
                why = "%s %.0f m away, could not reach" % (name, d)
            return km._out(out, "not reached", "the walk to %s: %s" % (name, why), km._st(client))
        f = ph.face(client, ident, name)
        out["frames"] += (f.get("turn") or {}).get("frames", 0)
        client.input(None, ["A"], PRESS_FRAMES)
        out["frames"] += PRESS_FRAMES
        out["tries"] = attempt
        if _wait_riding(client, True, MOUNT_WAIT, out):
            return km._out(out, "mounted", "on %s after %d press(es)" % (name, attempt), km._st(client))
        if out["frames"] >= budget:
            break
    return km._out(out, "not mounted", "A beside %s gave no ride after %d tries" % (name, out.get("tries", 0)),
                   km._st(client))


def dismount(client, name=EPONA):
    """Get off: no stick until the horse stands (her place in the world list still for SETTLE_LOOKS looks, up to
    DISMOUNT_SETTLE frames; DISMOUNT_STOP frames when she is not listed), a button pressed PRESS_FRAMES frames, then up
    to DISMOUNT_WAIT frames for `riding` false; one round per DISMOUNT_BUTTONS button. Results: dismounted, still
    riding, not riding, no read. `settled` says whether she was seen to stand before each press, `buttons` what was
    pressed, `prompts` the state's A prompt before each press, `verbs` the action verbs after each."""
    st = km._st(client)
    out = km._base(st)
    if _flag(st, "riding") is None:
        return km._out(out, "no read", _no_read(st, "riding"), st)
    if not st["riding"]:
        return km._out(out, "not riding", "the state's `riding` is false", st)
    ident = _ridden_horse(client, name)
    out["settled"], out["verbs"], out["buttons"], out["prompts"] = [], [], [], []
    for attempt, button in enumerate(DISMOUNT_BUTTONS, 1):
        out["settled"].append(_settle(client, ident, out))
        out["prompts"].append(km._st(client).get("prompt"))
        out["buttons"].append(button)
        client.input(None, [button], PRESS_FRAMES)
        out["frames"] += PRESS_FRAMES
        out["tries"] = attempt
        if _wait_riding(client, False, DISMOUNT_WAIT, out):
            return km._out(out, "dismounted", "off the horse after %d press(es), the last %s" % (attempt, button),
                           km._st(client))
        last = km._st(client)
        out["verbs"].append(last.get("verb_name") or last.get("verb"))
    return km._out(out, "still riding", "%s gave no dismount in %d frames each (horse stood before each: %s)" % (
        "/".join(out["buttons"]), DISMOUNT_WAIT, out["settled"]), km._st(client))
