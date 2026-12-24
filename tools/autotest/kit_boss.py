"""Ways to open a boss's weak moment: `shoot_moving`, `reflect` and `bomb_mouth`. Standard library only; the caller adds
the `look`. Only inputs play (the item, the shield, the throw): no hit is made by a test line and no flag is written, so
what the boss does is the game's own answer. A boss that took nothing is `no effect`, with what it showed before and after.

    shoot_moving(client, item, ident, name, ...)   ->  result hit/stunned/no effect/not aimed/not fired
    reflect(client, ident, name, to=None, ...)     ->  result hit/stunned/no effect/hurt/no beam
    bomb_mouth(client, ident, name, move, ...)     ->  result hit/stunned/no effect/not thrown

`move` and `moves` are readers of the newest animation the co-op log names for an actor (mcp_playtest `_move_of`). The log
stops naming animations after a few hundred lines, so a reader that never changes proves nothing: the answers say so.
A stun or a lost life can also come from the other player: keep them still while one of these runs.
"""
import math
import time

import kit_move as km
import playtest_client as pc
import playtest_helpers as ph

VERBS = ("shoot_moving", "reflect", "bomb_mouth")
SPEED = {"bow": 1.9, "slingshot": 1.9, "fire_arrow": 1.9, "ice_arrow": 1.9, "light_arrow": 1.9}   # metres a frame, read
SPEED_GUESS = {"boomerang": 0.5, "hookshot": 1.0, "longshot": 1.0}                               # not measured
TRACK_FRAMES = 2          # frames between two looks while following the target
SOON = 4                  # let go up to this many frames after the look, at the moment the target crosses the reticle
STEADY_FRAMES = 150.0     # frames of following (from the cue on) after which a guess may be off by twice radius_m
PENDING_KEEP = 0.7        # a look: the share kept of the turn that was sent and not yet seen
CUE_CHUNK = 12            # frames between two looks while the cue has not come: the wait is the game's, not the looks'
TRACK_MAX = 900           # frames of following (from the cue on) before giving up
CUE_MAX = 1200            # frames of waiting for the cue: about 25 s, within BUDGET_S (Gohma on the ceiling never gave hers: lane, 12-23)
VEL_FRAMES = 8            # the target's speed is taken over about this many frames
RADIUS_M = 0.4            # how far from the point the shot may pass
AIM_SHARE = 0.5           # let go only when the aim is within this share of radius_m: the target still moves after it
TOL_MAX = 0.08            # and never more than this on the screen
COAST_MAX = 20.0          # frames the view's coast may last in the prediction
WATCH_FRAMES = 60         # after the shot should have arrived
LOOK = 4
BEAM = ("icebeam", "firebeam")
BULLET = ("twinrova_bullet_icebullet", "twinrova_bullet_firebullet")   # the joined Twinrova shoots these, no beam
BULLET_NEAR = 6.0         # a bullet last seen this near Link (metres) came at him
SISTERS = ("dungeonboss_kotake", "dungeonboss_koume")
REFLECT = "mirrorshieldreflect"
CHARGE = ("Move_Attack_Charge", "BeamAttack")   # Kotake's and Koume's moves before and in the beam
JOINED = ("PreAttack", "Attack_L", "Attack_R")  # the joined Twinrova's before and in a shot (Ice left, Fire right)
SHIELD_CHUNK = 12         # frames of ZL between two looks at the whole list
REFLECT_MAX = 1800
REFLECT_AFTER = 60        # frames watched after the last beam ended
REFLECT_OFF = 15.0        # degrees off the shooter between beams: ZL goes, he turns, ZL again
BOMB_LATE_S = 8.0         # a throw made in time is watched at most this long past budget_s (a client gives up at 60 s)
BOMB_OUT = 30             # frames from the press to the bomb over his head
BOMB_WATCH = 240          # (the kd-stun-169 scenario's wait after a throw)
BOMB_MAX = 3600
BUDGET_S = 45.0


def is_stun(name, who=None):
    """coop_objects_sync.cpp IsStunAnimation: does this animation name mean a stun or a knockdown of a boss? Not so for
    the joined Twinrova (`who`): her 'Fall' is her own flight between two attacks (seen 12-23), her knockdown is 'Down_*'."""
    base = str(name or "")
    first = base.split("_", 1)[0]
    if first == "Fall" and str(who or "").endswith("_Twinrova"):
        return False
    return (first.startswith(("Stun", "ChanceTime", "DownTimeReaction", "DarkChance", "Freeze"))
            or first in ("ShortStun", "Down", "Fall", "Faint", "Chance", "LightBallDamage", "LightArrowDown",
                         "LightArrowDamage", "Lightarrow", "Paralysis")
            or base.startswith(("Dark_Chance", "Tail_Chance")))


class _Effect:
    """What a boss showed before, and whether it took something since. `rows`: the actors watched; `moves`: {name: reader}."""

    def __init__(self, rows, moves=None):
        self.moves = {k: v for k, v in (moves or {}).items() if v}
        self.before = {r["id"]: r for r in rows}
        self.last = dict(self.before)
        self.move_before = {k: v() for k, v in self.moves.items()}
        self.move_last = dict(self.move_before)
        self.found = None

    def see(self, w):
        """Looks at a world list; returns ("hit" or "stunned", why) once something was taken, else None."""
        if self.found:
            return self.found
        for ident, was in self.before.items():
            now = pc.find_actor(w, ident)
            if now is None or now.get("name") != was.get("name"):
                continue                          # (not in this list: no proof of anything)
            self.last[ident] = now
            a, b = was.get("life"), now.get("life")
            if isinstance(a, (int, float)) and isinstance(b, (int, float)) and b < a:
                self.found = ("hit", "%s: life %s -> %s" % (was["name"], a, b))
            elif was.get("alive") and now.get("alive") is False:
                self.found = ("hit", "%s: no longer alive" % was["name"])
        for name, read in self.moves.items():
            now = read()
            was, self.move_last[name] = self.move_last[name], now
            if not self.found and now != was and is_stun(now, name) and not is_stun(self.move_before[name], name):
                self.found = ("stunned", "%s: move '%s' -> '%s'" % (name, was, now))
        return self.found

    def none(self, frames):
        parts = ["%s life %s -> %s" % (r["name"], r.get("life"), self.last[i].get("life"))
                 for i, r in self.before.items()]
        parts += ["%s move '%s' -> '%s'" % (n, self.move_before[n], self.move_last[n]) for n in self.moves]
        if not self.moves:
            parts.append("moves not read (no session log), so a stun would not be seen")
        return "%s in %d frames" % (", ".join(parts), frames)

    def report(self):
        return {"life": {r["name"]: [r.get("life"), self.last[i].get("life")] for i, r in self.before.items()},
                "moves": {n: [self.move_before[n], self.move_last[n]] for n in self.moves}}


# --- a shot at something that moves -----------------------------------------------------------------------------------

class _Target:
    """The point aimed at on an actor, and where it will be. The list has only the actor's own place, so a part is
    given as metres over the place (`up_m`) and toward Link (`toward_m`)."""

    def __init__(self, up_m, toward_m):
        self.up_m, self.toward_m, self.seen, self.curved = up_m, toward_m, [], False

    def look(self, row, frame, link):
        p = [float(v) for v in row["pos"]]
        d = [link[0] - p[0], link[2] - p[2]]
        flat = math.hypot(*d)
        if self.toward_m and flat > 1e-6:
            p[0] += d[0] / flat * self.toward_m
            p[2] += d[1] / flat * self.toward_m
        p[1] += self.up_m
        if not self.seen or frame > self.seen[-1][0]:
            self.seen.append((frame, p))
            del self.seen[:-60]

    @staticmethod
    def _back(seen, frames):
        """The newest sample at least `frames` older than the last one, else the oldest."""
        return next((s for s in reversed(seen) if seen[-1][0] - s[0] >= frames), seen[0])

    def _guess(self, seen, frame, curved):
        """Where it will be: on along its line, or (`curved`) along the bend of the last two spans of VEL_FRAMES."""
        f2, c = seen[-1]
        f1, b = self._back(seen, VEL_FRAMES)
        if f1 == f2:
            return list(c)
        v = [(c[i] - b[i]) / (f2 - f1) for i in range(3)]
        t = frame - f2
        f0, a = self._back(seen, 2 * VEL_FRAMES)
        if not curved or f0 >= f1:
            return [c[i] + v[i] * t for i in range(3)]
        u = [(b[i] - a[i]) / (f1 - f0) for i in range(3)]
        g = [2.0 * (v[i] - u[i]) / (f2 - f0) for i in range(3)]          # metres a frame, a frame
        return [c[i] + (v[i] + g[i] * (f2 - f1) / 2.0) * t + g[i] * t * t / 2.0 for i in range(3)]

    def judge(self, ahead):
        """How far off a guess `ahead` frames on was, for the places seen last: the better way is used from here on.
        None: it was not followed for long enough to say."""
        errors = {False: [], True: []}
        for k in range(len(self.seen) - 1, max(-1, len(self.seen) - 4), -1):
            f, p = self.seen[k]
            past = [s for s in self.seen[:k] if f - s[0] >= ahead]
            if len(past) < 2:
                break
            for way in errors:
                errors[way].append(math.dist(p, self._guess(past, f, way)))
        if not errors[False]:
            return None
        self.curved = max(errors[True]) < max(errors[False])
        return max(errors[self.curved])

    def velocity(self):
        a, b = self._guess(self.seen, self.seen[-1][0], False), self._guess(self.seen, self.seen[-1][0] + 1, False)
        return [b[i] - a[i] for i in range(3)]

    def at(self, frame):
        return self._guess(self.seen, frame, self.curved)


def shoot_moving(client, item, ident, name=None, up_m=0.0, toward_m=0.0, radius_m=RADIUS_M, lead_frames=0, speed_m=None,
                 assist=False, move=None, cue=None, track_frames=TRACK_MAX, watch_frames=WATCH_FRAMES,
                 draw_frames=km.DRAW_FRAMES, budget_s=BUDGET_S, clock=time.monotonic, cue_frames=CUE_MAX):
    """Draw `item` as `shoot` does, then follow the actor with the stick, a look every TRACK_FRAMES held frames, aiming
    where it will be when the shot arrives (`speed_m` metres a frame, plus `lead_frames`). The view turns slower than a
    hand moves, so ZR is let go at the frame, up to SOON after the look, at which that point crosses the reticle within
    `radius_m` (and `cue()` has been true, when there is one). The same guess made for the places seen last must have been
    right within `radius_m` too; that bound grows with the frames since the cue, so a jumpy target still gets its shot.
    The wait for the cue has its own limit (`cue_frames`); `track_frames` count from the cue on. A shot not let go says
    what kept it."""
    return km._in_time(client, lambda timed, progress: _shoot_moving(
        timed, progress, item, ident, name, up_m, toward_m, radius_m, lead_frames, speed_m, assist, move, cue,
        track_frames, watch_frames, draw_frames, cue_frames), budget_s, clock)


def _put_away(client, out, result, why):
    client.input(None, *km.AWAY)
    client.step(4)
    out["frames"] += km.AWAY[1] + 4
    return km._out(out, result, why, km._st(client))


def _ahead(st, link):
    """A point 30 m out on the way the camera looks: the sticks are learnt on it. (The target itself may be off the
    screen, where a small turn moves it far and askew: gains learnt there steer the view wrong.)"""
    m = (st.get("view") or {}).get("clip")
    if not isinstance(m, list) or len(m) != 16:
        return None
    n = math.hypot(*m[12:15])
    return [link[i] + (1.0 if i == 1 else 0.0) + 30.0 * m[12 + i] / n for i in range(3)] if n > 1e-9 else None


def _side(view, point):
    """The way to turn for a point behind the camera: 1 right, -1 left."""
    m = view["clip"]
    return 1.0 if sum(m[i] * point[i] for i in range(3)) + m[3] >= 0 else -1.0


def _soonest(err, own, cam, coast):
    """(frames, distance) of the best moment to let go within SOON frames, ZR held and no stick: the point goes on by
    `own` a frame, the view coasts on by `cam` a frame, less each time (`coast` frames of it are left in all)."""
    r, best = coast / (1.0 + coast), None
    for t in range(SOON + 1):
        left = sum(r ** k for k in range(1, t + 2))       # (one frame more: when the let-go is seen)
        off = math.hypot(*(err[i] + own[i] * t + cam[i] * left for i in (0, 1)))
        if best is None or off < best[1]:
            best = (t, off)
    return best


def _shoot_moving(client, progress, item, ident, name, up_m, toward_m, radius_m, lead_frames, speed_m, assist, move, cue,
                  track_frames, watch_frames, draw_frames, cue_frames):
    key = str(item or "").strip().lower()
    speed = speed_m or SPEED.get(key) or SPEED_GUESS.get(key)
    if not speed:
        raise ValueError("item: one of %s" % ", ".join(sorted(set(SPEED) | set(SPEED_GUESS))))
    assign_name, ammo_item = km.ITEMS[key]
    st = km._st(client)
    out = progress["out"] = km._base(st)
    out.update(item=key, assist=bool(assist), target=None, aim={}, speed_m=speed)
    if not speed_m and key in SPEED_GUESS:
        out["speed_note"] = "a guess: misses behind the target need a lower speed_m, misses ahead a higher one"
    link = km._pos(st)
    if link is None:
        return km._out(out, "not fired", pc.no_position_reason(st), st)
    row, w = ph.look_near(client, ident)
    why = ph._no_list(w) or ("gone" if ph._gone(row, name) else None if row.get("pos") else "the target has no position")
    if why:
        return km._out(out, "not fired", why, st)
    name = name or row.get("name")
    out["target"] = {"id": row.get("id"), "name": name, "life": row.get("life"), "alive": row.get("alive")}
    ammo = out["ammo_before"] = km.ammo_of(st, ammo_item)
    if ammo_item and ammo == 0:
        return km._out(out, "not fired", "no ammo (%s is 0)" % "/".join(km._names(ammo_item)), st)
    watch = km._Watch(st, hurt_ok=True)           # (a boss hits: the shot goes on unless the item is lost)
    client.act("assign %s" % assign_name)
    client.step(2)
    turn = ph.turn_to(client, row["pos"][0], row["pos"][2], tol=10)
    out["turn"] = turn
    client.input(None, ["ZL"], 2)                 # the camera goes behind Link
    client.step(8)
    client.input(None, ["ZR"], draw_frames)
    out["frames"] += 12 + turn["frames"] + draw_frames

    target = _Target(up_m, toward_m)

    def look(reply=None):
        """(state, why not, frame), the target's newest place taken in. `reply`: an input's, whose own state and list
        save both requests (each one costs a held game a good part of a second)."""
        st = pc.game_of(reply or {})
        if not isinstance(st.get("view"), dict) or km._pos(st) is None:
            st, reply = km._st(client), {}
        stop = watch.stop(st)
        if stop:
            return st, stop, None
        w = st.get("world")
        row = pc.find_actor(w, ident) if isinstance(w, dict) and ph._no_list(w) is None else None
        if row is None:
            row, w = ph.look_near(client, ident)
        stop = ph._interrupted(st, watch.scene, w) or ("gone" if ph._gone(row, name) or not row.get("pos") else None)
        if stop:
            return st, stop, None
        frame = st.get("frame") or reply.get("frame") or out["frames"]
        target.look(row, w.get("frame") or frame, km._pos(st) or link)
        return st, None, frame

    st, stop, frame = look()
    if stop:
        return _put_away(client, out, "not fired", stop + " while drawing")
    ahead = _ahead(st, km._pos(st) or link)
    if ahead is None:
        return _put_away(client, out, "not aimed", "no camera view in the state")
    why, _, gains, which = km.learn_sticks(client, ahead, out)
    if why:
        return _put_away(client, out, "not aimed", why)

    pending, coast, last, used, cue_seen = [0.0, 0.0], 0.0, None, 0, cue is None
    cue_at = 0                                    # `used` when the cue came: the wait for it loosens nothing
    best, reply, kept = None, None, 0            # best: (off / tolerance, off, tolerance) of one look
    while True:
        st, stop, frame = look(reply)
        if stop:
            return _put_away(client, out, "not fired", stop + " while following")
        here = km._pos(st) or link
        if _ahead(st, here) is None:
            return _put_away(client, out, "not aimed", "no camera view in the state while following")
        point = target.at(frame)
        flight = math.dist(here, point) / speed + lead_frames + km.RELEASE_FRAMES
        missed_by = target.judge(flight)
        point = target.at(frame + flight)
        s = km.on_screen(st.get("view"), point)
        if not cue_seen and cue():
            cue_seen, cue_at, best = True, used, None     # (how near it was before the cue explains no shot kept after it)
        if s is None:                             # behind the camera: turn to its side until it is in front again
            if used - cue_at >= (track_frames if cue_seen else cue_frames):
                return _put_away(client, out, "not aimed", "the target stayed behind the camera")
            x, y = km.stick_for(gains, (_side(st["view"], point), 0.0), 1)
            reply = km._turn(client, which, x, y, TRACK_FRAMES * 2)
            pending, coast, last = [0.0, 0.0], 0.0, None
            used += TRACK_FRAMES * 2
            out["frames"] += TRACK_FRAMES * 2
            continue
        err = (s[0] - km.RETICLE[0], s[1] - km.RETICLE[1])
        cam, own = (0.0, 0.0), (0.0, 0.0)
        if last:
            view0, point0, frame0, sent = last
            n = max(1, frame - frame0)
            a, b = km.on_screen(view0, point0), km.on_screen(st.get("view"), point0)
            if a and b:
                cam = ((b[0] - a[0]) / n, (b[1] - a[1]) / n)            # what the view did, per frame
                own = ((s[0] - b[0]) / n, (s[1] - b[1]) / n)            # what the target did
                # (it leaks: a stick that turns less than learnt must not pile up as a turn still to come)
                pending = [(pending[i] + sent[i] - cam[i] * n) * PENDING_KEEP for i in (0, 1)]
                speed_now = math.hypot(*cam)
                if speed_now < km.AIM_STILL / 2:
                    pending, coast = [0.0, 0.0], coast * 0.5
                else:                                                   # how long the view coasts on, smoothed
                    along = (pending[0] * cam[0] + pending[1] * cam[1]) / speed_now ** 2
                    coast += (max(0.0, min(COAST_MAX, along)) - coast) * 0.3
        size = km.on_screen(st.get("view"), [point[0], point[1] + radius_m, point[2]])
        tol = min(TOL_MAX, max(km.AIM_TOL / 2, abs(size[1] - s[1]) * AIM_SHARE if size else 0.0))
        wait, off = _soonest(err, own, cam, coast)
        best = min(best or (9e9,), (off / tol, off, tol))
        out["aim"].update(error=[round(v, 3) for v in err], tolerance=round(tol, 3), best=round(best[1], 3), best_needed=round(best[2], 3),
                          guess_off_m=None if missed_by is None else round(missed_by, 2),
                          velocity=[round(v, 3) for v in target.velocity()], flight_frames=round(flight, 1),
                          distance_m=round(math.dist(here, point), 2), steps=out["aim"].get("steps", 0) + 1)
        steady = missed_by is not None and missed_by <= radius_m * (1.0 + (used - cue_at) / STEADY_FRAMES)
        if off <= tol and steady and cue_seen and last:
            if wait:
                client.input(None, ["ZR"], wait)
                out["frames"] += wait
                point = target.at(frame + wait + flight)
            out["aim"]["waited"] = wait
            break
        kept += off <= tol and cue_seen
        if used - cue_at >= (track_frames if cue_seen else cue_frames):
            if not cue_seen:
                return _put_away(client, out, "not aimed", "the cue did not come in %d frames: the `on_log` line was not "
                                 "written, so no shot; the boss may not make that move from where it is (use the test `hit`, "
                                 "or a longer `cue_frames` and `budget_s`)" % used)
            why = "on the target in %d looks, but its path was not foretold within %.2f m" % (kept, radius_m) if kept else \
                "not on the target"
            return _put_away(client, out, "not aimed", "%s in %d frames (nearest %.3f, needed %.3f at that look)" % (
                why, used - cue_at, best[1], best[2]))
        n = TRACK_FRAMES if cue_seen else CUE_CHUNK
        ahead = coast + n
        want = [err[i] + pending[i] + own[i] * ahead for i in (0, 1)]
        x, y = (0.0, 0.0) if math.hypot(*want) < km.AIM_STILL * 2 else km.stick_for(gains, want, n)
        if x or y:
            reply = km._turn(client, which, x, y, n)
        else:
            reply = client.input(None, ["ZR"], n)
        sent = [(gains[0][i] * x + gains[1][i] * y) * n for i in (0, 1)]
        last = (st.get("view"), point, frame, sent)
        used += n
        out["frames"] += n

    if assist:                                    # (taken by the arrow when it is let go; a nudge of 4 degrees at most)
        out["assist_reply"] = client.act("aim %.2f %.2f %.2f" % tuple(point))
    row, w = ph.look_near(client, ident)
    if ph._gone(row, name):
        return _put_away(client, out, "not fired", "gone before the shot")
    effect = _Effect([row], {name: move})
    if key == "boomerang":                        # (it leaves with B; letting ZR go only lowers it)
        client.input(None, *km.THROW)
        out["frames"] += km.THROW[1]
    client.input(None, [], km.RELEASE_FRAMES)
    progress["released"] = True
    out["frames"] += km.RELEASE_FRAMES
    seen, end, passed = 0, int(math.ceil(flight)) + watch_frames, None
    while seen < end:
        client.step(LOOK)
        seen += LOOK
        out["frames"] += LOOK
        row, w = ph.look_near(client, ident)
        st = km._st(client)
        passed = ph._interrupted(st, watch.scene, w)
        if passed or effect.see(w):
            break
    out["effect"] = effect.report()
    out["ammo_after"] = after = km.ammo_of(st, ammo_item)
    if effect.found:
        return km._out(out, effect.found[0], effect.found[1], st)
    if ammo_item and ammo is not None and after == ammo:
        return km._out(out, "not fired", "the ammo did not move (%s)" % ammo, st)
    if passed:
        return km._out(out, "fired", passed + " after the shot (not judged)", st)
    if ph._gone(row, name):
        return km._out(out, "fired", "the target left the list after the shot (not judged)", st)
    if not ammo_item:                             # (nothing shows that it left Link: `_in_time` makes it `not shown`)
        return km._out(out, "fired", effect.none(seen), st)
    return km._out(out, "no effect", effect.none(seen), st)


# --- the Mirror Shield ------------------------------------------------------------------------------------------------

def _named(w, *parts):
    return [r for r in (w or {}).get("actors") or [] if any(p in (r.get("name") or "").lower() for p in parts)]


def _off(st, row):
    """Degrees Link's facing is off the way to `row`, -180..180; None when either is not readable."""
    pos, facing = km._pos(st), st.get("facing")
    if row is None or not row.get("pos") or pos is None or facing is None:
        return None
    return (pc.yaw_to(pos, row["pos"][0], row["pos"][2]) - facing + 180.0) % 360.0 - 180.0


def reflect(client, ident, name=None, to=None, moves=None, beams=1, max_frames=REFLECT_MAX, budget_s=BUDGET_S,
            clock=time.monotonic):
    """Stand still, turn to the boss, and hold ZL BEFORE her beam comes; watch until `beams` beams ended, or a boss took
    something. `to` (part of a name): while the beam is on the shield, turn toward that actor, to send it into her. With
    `moves` ({name: reader}) Link turns to the watched boss that starts a beam. Between beams he turns to her again when he
    is more than REFLECT_OFF degrees off (she moved, or `to` turned him away); `beam_off` has the degrees at each beam.
    The joined Twinrova shoots bullets: each counts as a beam once it was seen within BULLET_NEAR of Link (another
    player's does not), `blocked` when it ended with no life lost; `bullets` has every one with how near it came."""
    end = clock() + budget_s
    st = km._st(client)
    out = km._base(st)
    out.update(beams=0, reflected=0, blocked=0, turns=0, steer=None, beam_off=[], bullets=[])
    shield = (st.get("equips") or {}).get("shield")
    out["shield"] = shield
    if "mirror" not in str(shield or "").lower():
        return km._out(out, "not shielded", "no Mirror Shield in the state's equips (shield: %s)" % shield, st)
    w = client.world()["world"] or {}
    boss = pc.find_actor(w, ident)
    why = ph._no_list(w) or ("gone" if ph._gone(boss, name) else None)
    if why:
        return km._out(out, "stopped", why, st)
    # (without `to` the other sister is watched too: she may be the one who shoots, or who takes the beam)
    parts = [to.lower()] if to else list(SISTERS) if any(p in boss["name"].lower() for p in SISTERS) else []
    others = [r for r in _named(w, *parts) if r["id"] != boss["id"]]
    alive = [r for r in others if isinstance(r.get("life"), (int, float))]    # (not Enemy_KotakeKoumeBattleManager)
    watched = [boss] + (alive or (others if to else []))
    if to and len(watched) < 2:
        return km._out(out, "stopped", "no actor whose name holds %r" % to, st)
    aim_at = watched[1]["id"] if to else None
    moves = moves or {}
    effect = _Effect(watched, {r["name"]: moves.get(r["name"]) for r in watched})
    watch = km._Watch(st, hurt_ok=True)
    life = km._life(st)
    source, on, was_reflected, ended_at, tried, looks = None, False, False, None, {}, [0]
    flying = {}                                   # the bullets in the air: id -> its row of `bullets`

    while True:
        # Who shoots: the watched boss in a beam move, else the one named.
        charging = [r for r in watched if str(effect.move_last.get(r["name"]) or "").startswith(CHARGE)]
        want = source if on and source else (charging[0] if charging else source or boss)
        now = pc.find_actor(w, want["id"]) or want
        off = _off(st, now)
        if source is None or want["id"] != source["id"] or (not on and off is not None and abs(off) > REFLECT_OFF):
            t = ph.turn_to(client, now["pos"][0], now["pos"][2])
            out["frames"] += t["frames"]
            out["turns"] += 1
            source = want
        steer = None
        if on and aim_at is not None:
            steer = _steer(st, pc.find_actor(w, aim_at), tried, looks)
        if steer:
            how, stick = steer
            facing = st.get("facing")
            client.input(stick if how == "left" else None, ["ZL"], LOOK, rstick=stick if how == "right" else None)
            out["frames"] += LOOK
            now = km._st(client).get("facing")
            if facing is not None and now is not None:
                tried[how] = tried.get(how, 0.0) + abs((now - facing + 180.0) % 360.0 - 180.0)
        else:
            n = LOOK if flying or any(str(m or "").startswith(JOINED) and k.endswith("_Twinrova")
                                      for k, m in effect.move_last.items()) else SHIELD_CHUNK
            client.input(None, ["ZL"], n)
            out["frames"] += n
        reply = client.world()
        w = reply["world"] or {}
        st = km._st(client)
        stop = watch.stop(st) or ph._interrupted(st, watch.scene, w)
        if stop:
            out["effect"] = effect.report()
            return km._out(out, "stopped", stop, st)
        back = _named(w, REFLECT)
        beam = [r for r in _named(w, *BEAM) if r not in back]
        here = km._pos(st)
        now = {r["id"]: r for r in _named(w, *BULLET) if r.get("pos") and here}
        for i, r in now.items():
            if i not in flying:
                flying[i] = {"name": r["name"], "near_m": None, "life": km._life(st), "came": False}
                out["bullets"].append(flying[i])
            b, near = flying[i], round(math.dist(here, r["pos"]), 1)
            b["near_m"] = near if b["near_m"] is None else min(near, b["near_m"])
            if b["near_m"] <= BULLET_NEAR and not b["came"]:
                b["came"] = True
                out["beams"] += 1
                off = _off(st, pc.find_actor(w, source["id"]))
                out["beam_off"].append(None if off is None else round(off, 1))
        for i in [i for i in flying if i not in now]:
            b, life_now = flying.pop(i), km._life(st)
            b["life"] = [b["life"], life_now]
            if b["came"]:
                ended_at = out["frames"]
                out["blocked"] += None not in b["life"] and life_now >= b["life"][0]
        if back and not was_reflected:
            out["reflected"] += 1
        was_reflected = bool(back)
        if (beam or back) and not on:
            out["beams"] += 1
            off = _off(st, pc.find_actor(w, source["id"]))
            out["beam_off"].append(None if off is None else round(off, 1))
            tried, looks = {}, [0]
        elif on and not (beam or back):
            ended_at = out["frames"]
        on = bool(beam or back)
        if tried:
            out["steer"] = {k: round(v, 1) for k, v in tried.items()}
        if effect.see(w):
            break
        over = clock() >= end or out["frames"] >= max_frames
        if over or (out["beams"] >= beams and not on and not flying and out["frames"] - ended_at >= REFLECT_AFTER):
            break
    out["effect"] = effect.report()
    now = km._life(st)
    lost = life is not None and now is not None and now < life
    if effect.found:
        return km._out(out, effect.found[0], effect.found[1], st)
    if not out["beams"]:
        return km._out(out, "no beam", "no beam came in %d frames (%s)%s" % (
            out["frames"], "budget_s" if clock() >= end else "max_frames",
            "; %d bullets went elsewhere, nearest %s m" % (len(out["bullets"]), min(b["near_m"] for b in out["bullets"]))
            if out["bullets"] else ""), st)
    why = effect.none(out["frames"])
    if out["beams"] < beams:
        why = "%d of %d came before %s ran out: call again, what the shield took still counts; %s" % (
            out["beams"], beams, "budget_s" if clock() >= end else "max_frames", why)
    if aim_at is not None and tried and max(tried.values()) < 3.0:
        why += "; neither stick turned Link with the shield up"
    if out["blocked"]:                            # (by life and place only: the pictures show whether it was the shield)
        return km._out(out, "hurt" if lost else "no effect", "%d of %d bullets ended with no life lost (nearest %.1f m)%s; %s" % (
            out["blocked"], out["beams"], min(b["near_m"] for b in out["bullets"] if b["came"]),
            ", but Link was hurt: life %s -> %s" % (life, now) if lost else "", why), st)
    if not out["reflected"]:
        return km._out(out, "hurt" if lost else "no effect", "the beam never bounced off the shield; " + why, st)
    return km._out(out, "no effect", "reflected, but " + why, st)


def _steer(st, row, tried, looks):
    """The stick that turns Link toward `row` with the shield up: the right one first, the left when it turned nothing in
    12 frames. ("right" or "left", [angle, strength]), or None when he faces it or nothing turns him."""
    off = _off(st, row)
    if off is None or abs(off) < 4.0:
        return None
    count = looks[0]
    looks[0] += 1
    if count < 3 or tried.get("right", 0.0) >= 3.0:
        return "right", [270.0 if off > 0 else 90.0, 0.6]     # (yaw grows to the left of the screen)
    if count < 6 or tried.get("left", 0.0) >= 3.0:
        stick = km.move_stick(st.get("view"), pc.yaw_to(km._pos(st), row["pos"][0], row["pos"][2]), 0.4)
        return ("left", stick) if stick else None
    return None


# --- a bomb into an open mouth ----------------------------------------------------------------------------------------

def bomb_mouth(client, ident, name, move, on_move="Inhale", out_frames=BOMB_OUT, strength=1.0, max_frames=BOMB_MAX,
               budget_s=BUDGET_S, clock=time.monotonic):
    """Wait, the game running, until the boss BEGINS a move whose name starts with `on_move`, then turn to it, take a bomb
    out (ZR), and throw it (A with the stick toward the boss, `strength`)."""
    if move is None:
        raise ValueError("bomb_mouth reads the boss's moves from the co-op log: it needs --session (live.py start)")
    end = clock() + budget_s
    st = km._st(client)
    out = km._base(st)
    row, w = ph.look_near(client, ident)
    why = ph._no_list(w) or ("gone" if ph._gone(row, name) else None)
    if why:
        return km._out(out, "not thrown", why, st)
    assign_name, ammo_item = km.ITEMS["bomb"]
    ammo = out["ammo_before"] = km.ammo_of(st, ammo_item)
    if ammo == 0:
        return km._out(out, "not thrown", "no ammo (%s is 0)" % ammo_item, st)
    watch = km._Watch(st, hurt_ok=True)
    client.act("assign %s" % assign_name)
    client.step(2)
    out["frames"] += 2
    seen = [move()]
    out["moves"] = seen

    def see(st, used):
        out["waited"] = used
        stop = watch.stop(st)
        if stop:
            return "stop", stop
        now = move()
        if now != seen[-1]:
            seen.append(now)
            del seen[:-12]
            if str(now or "").startswith(on_move) and not str(seen[-2] or "").startswith(on_move):
                return "go", now
        if used >= max_frames or clock() >= end:
            return "stop", "no '%s' move began in %d frames (moves seen: %s)%s" % (
                on_move, used, ", ".join(str(m) for m in seen),
                "; the log named no new move: it stops after a few hundred" if len(seen) == 1 else "")
        return None

    what, why = ph.let_run(client, see, max_frames, ph.FREE_CHUNK)
    out["frames"] += out["waited"]
    st = km._st(client)
    if what == "stop":
        return km._out(out, "not thrown", why, st)
    row, w = ph.look_near(client, ident)
    if ph._no_list(w) or ph._gone(row, name) or not row.get("pos"):
        return km._out(out, "not thrown", ph._no_list(w) or "gone", st)
    at = row["pos"]
    turn = ph.turn_to(client, at[0], at[2])
    client.input(None, ["ZR"], 4)
    client.step(out_frames)
    st = km._st(client)
    pos = km._pos(st)
    out["frames"] += turn["frames"] + 4 + out_frames
    out["distance_m"] = round(math.hypot(at[0] - pos[0], at[2] - pos[2]), 2) if pos else None
    stick = km.move_stick(st.get("view"), pc.yaw_to(pos, at[0], at[2]), strength) if pos else None
    out["move_at_throw"] = move()
    effect = _Effect([row], {name: move})
    client.input(stick, ["A"], 4)
    out["frames"] += 4
    used, stop = 0, None
    while used < BOMB_WATCH and not effect.found and not stop:
        client.step(LOOK * 2)
        used += LOOK * 2
        row, w = ph.look_near(client, ident)
        st = km._st(client)
        stop = ph._interrupted(st, watch.scene, w)
        if not stop:
            effect.see(w)
            if clock() >= end + BOMB_LATE_S:
                stop = "budget_s passed %d frames" % used
    out["frames"] += used
    out["effect"] = effect.report()
    after = out["ammo_after"] = km.ammo_of(st, ammo_item)
    if effect.found:
        return km._out(out, effect.found[0], effect.found[1], st)
    if ammo is not None and after == ammo:
        return km._out(out, "not thrown", "no bomb left the bag (%s): was he hit, or is a lid prompt on A?" % ammo, st)
    if stop:
        return km._out(out, "thrown", stop + " after the throw (not judged)", st)
    late = "" if str(out["move_at_throw"] or "").startswith(on_move) else (
        "; thrown late, in '%s': stand nearer or lower out_frames" % out["move_at_throw"])
    return km._out(out, "no effect", effect.none(used) + late, st)
