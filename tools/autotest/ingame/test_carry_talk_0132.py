"""0.13.2 gate (release-0132, Coordinator #251 GO 22:0x UTC 2026-12-03): carrying a player with the native other Player ON,
then NPC talk, a sign and a chest with that copy in the game (native-veto, patch 0069; reports/design-native-veto.md s5).

| Test | Rows | Boot | Kind |
|---|---|---|---|
| test_carry_then_talk_sign_chest | 438 (carry back), native-veto 0069 | default (the kit's LICHII_COOP_NATIVE_PLAYER=1) | module log + state `event` + LOOK shots of both games (7) |

Steps (A lifts, B is carried, as in the owner's 0.13.0 rc carry):
1. Both child in Kokiri Forest at FrontDekuTree (test_lift_317 OPEN: open ground), A placed NEAR_M beside B, facing B.
2. A presses A: A's log 'our Link lifted P2's copy: asking' then 'P2 answered our lift N: yes' (coop_lift_player_game.cpp
   :409 / :302), B's 'P1 lifts our Link (lift N): yes' (:460). Held HOLD_FRAMES (> kNoHoldUs 2 s, carry-edge-0121):
   no 'our Link freed itself' on B (:580; the 0.13.0/0.13.1 bug: freed after 2 s), B's input 'off' and not 'back'
   (:560), B's own Link within CARRY_M of A's and ABOVE_M above A's feet (both games' state). Shots of both games.
3. A presses A again (the game's throw / put down): B's input back (:560). Shots of both games.
4. B talks to the nearest NPC, then reads Kokiri Forest's sign (SIGN_AT, cited); A talks to an NPC too (the copy of B is in A's game):
   each talk's event begins (state `event` true) and must end (`event` false again) by pressing A (test_ux_sweep talk_until_over). 0.13.0 with
   native ON: the event never began (design-native-veto s1). Shots: B at its talk, B at the sign.
5. Both to InsideTheDekuTree Entrance (coop_start_points.inc:79); B to the nearest chest of its world list that offers
   an A prompt (an opened chest offers none: the save's opened chests are skipped) and opens it: the event begins and ends. Shot: B at the chest.
Places come from the world list (actor `pos`, `kind` npc/chest) of the game that acts, the sign's from a scenario; nothing is guessed.
"""
import math
import os
import re
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_dbno_crawl as dc   # noqa: E402  (to_place, dist)
import playtest_helpers as ph   # noqa: E402  (no_prompt)

OPEN = ("KokiriForest_Child", "FrontDekuTree")        # test_lift_317.py OPEN (test_downed_move.py open ground)
DEKU = ("InsideTheDekuTree", "Entrance")              # lichii/hook/coop_start_points.inc:79
NEAR_M = 0.8          # test_lift_317 NEAR_M (Ruto's Grab client CheckLength 0.85 m)
PRESS_FRAMES = 8      # one press (pair.press default)
LIFT_FRAMES = 150     # test_lift_317 LIFT_FRAMES 120 + the answer's round trip (kAnswerWaitUs 1.5 s)
HOLD_FRAMES = 120     # 4 s at 30 fps: past kNoHoldUs (2 s), when 0.13.0/0.13.1 freed the carried Link
THROW_FRAMES = 120
SETTLE = 20
# Kokiri Forest's sign Obj_SignBoard_A_01 at (-30.38 111.65 13.88), front (-0.48 -0.88); 1.5 m in front of it:
# tools/autotest/scenarios/hs-teleport-room.A.txt:30 (Banc KokiriForest_Child_Static). Signs are kind 'other' in the
# world list (docs/playtest.md world), so the sign's place is this cited one.
SIGN_AT = (-30.38, 111.65, 13.88)
SIGN_STAND = (-31.1, 111.7, 12.6)
TALK_M = 1.0          # stand this far from the NPC / sign / chest before the walk-in (ph INTERACT_M is 1.2)
ASKING = r"coop: lift: our Link lifted P2's copy: asking \(lift (\d+)\)"          # coop_lift_player_game.cpp:409
ANSWERED = r"coop: lift: P2 answered our lift (\d+): (.*)"                         # :302
TAKEN = r"coop: lift: P1 lifts our Link \(lift (\d+)\): (.*)"                      # :460
CANNOT = r"coop: lift: our Link cannot be carried in this game"                    # :464 (native off: refused)
FREED = r"coop: lift: our Link freed itself from P1"                               # :580
INPUT = r"coop: lift: our Link's input (off|back) \(held by P1\)"                  # :560
VETO = r"coop: native player: the Player's event veto vote wrapped"               # hookshot/src/coop_hookshot.cpp:2933
CARRY_M = 1.5         # carried: B's own Link this close to A's own Link across the ground (reviewer's bound; NEAR_M 0.8 at the lift)
ABOVE_M = 0.3         # and its feet this far above A's feet (held overhead; a Link stands ~1 m tall)
CHESTS = 4            # the nearest chests tried for one the save has not opened (an opened chest offers no A prompt)


def found(pair, x, pattern, pos=0):
    rx = re.compile(pattern)
    hits = [rx.search(ln) for ln in pair.log[x].since(pos)]
    return [m for m in hits if m]


def by_distance(pair, x, kind, within=60.0):
    """Game x's world-list actors of `kind` within `within` m, nearest first (docs/playtest.md world: id, name, kind,
    pos, dist)."""
    acts = (pair.c[x].world().get("world") or {}).get("actors") or []
    me = pair.state(x)["pos"]
    near = [(dc.dist(me, a["pos"]), i, a) for i, a in enumerate(acts) if a.get("kind") == kind and a.get("pos")]
    return [a for d, i, a in sorted(near) if d <= within]


def nearest(pair, x, kind, within=60.0):
    near = by_distance(pair, x, kind, within)
    return near[0] if near else None


def stand_by(pair, x, a):
    """x placed TALK_M from actor a, on the line from a toward x, facing it (docs/playtest.md place / face)."""
    me, at = pair.state(x)["pos"], a["pos"]
    dx, dz = me[0] - at[0], me[2] - at[2]
    n = math.hypot(dx, dz) or 1.0
    pair.act(x, "place %.2f %.2f %.2f" % (at[0] + dx / n * TALK_M, at[1] + 0.3, at[2] + dz / n * TALK_M))
    pair.act(x, "face %.2f %.2f" % (at[0], at[2]))
    pair.step_both(SETTLE)


def event_runs(pair, x, what, start_frames=240, end_frames=1800):
    """Press A until x's event begins (FAIL if it never does: the veto), then A every 20 frames until it ends.
    Returns the prompt seen before the first press."""
    prompt = pair.state(x).get("prompt")

    def started():
        pair.press(x, ["A"], frames=4)
        return pair.state(x).get("event")
    try:
        pair.until("%s: %s begins (prompt was %r)" % (x, what, prompt), started, max_frames=start_frames)
    except AssertionError as e:
        raise AssertionError("%s: %s never began with the native other Player on (prompt %r): %s"
                             % (x, what, prompt, e))
    spent = 0
    while spent < end_frames and pair.state(x).get("event"):
        pair.press(x, ["A"], frames=4)
        pair.step_both(16)
        spent += 20
    assert not pair.state(x).get("event"), "%s: %s began but never ended in %d frames (stuck event)" % (x, what, end_frames)
    return prompt


@pytest.mark.budget(600)   # ESTIMATED: two warps + ~2500 frames + 7 shots
@pytest.mark.look
@pytest.mark.needs_kit   # the gate's kit pair only (--kit-ls): the fake game has no lift or veto to answer
@pytest.mark.row("438 carry back + native-veto 0069: lift/carry/throw a player, then NPC talk, sign and chest (0.13.2 gate)")
def test_carry_then_talk_sign_chest(pair):
    notes = {}
    with pair.setup():
        pair.need_boot_place("child")
        dc.to_place(pair, "child", *OPEN)
        b = pair.state("B")["pos"]
        pair.act("A", "place %.2f %.2f %.2f" % (b[0] + NEAR_M, b[1], b[2]))
        pair.act("A", "face %.2f %.2f" % (b[0], b[2]))
        pair.step_both(SETTLE)
    for x in ("A", "B"):        # patch 0069's wrap is in this game and the module uses it (native-veto)
        assert found(pair, x, VETO), "%s: no '%s' line: the event veto wrap (patch 0069) is not in this game" % (x, VETO)
    a0, b0 = pair.log["A"].mark(), pair.log["B"].mark()
    # 2. lift and hold
    notes["prompt_near"] = pair.state("A").get("prompt")
    pair.press("A", ["A"], frames=PRESS_FRAMES)
    ran = 0
    while ran < LIFT_FRAMES and not found(pair, "A", ANSWERED, a0):
        pair.step_both(10)
        ran += 10
    asked, answered = found(pair, "A", ASKING, a0), found(pair, "A", ANSWERED, a0)
    taken, cannot = found(pair, "B", TAKEN, b0), found(pair, "B", CANNOT, b0)
    assert not cannot, "B: 'our Link cannot be carried in this game': the native other Player is off in the kit pair"
    assert asked, "A: no 'our Link lifted P2's copy: asking' line after the press (prompt %r)" % notes["prompt_near"]
    assert answered and answered[-1].group(2).startswith("yes"), \
        "A: P2's answer to the lift: %r" % (answered[-1].group(2) if answered else None)
    assert taken and taken[-1].group(2).startswith("yes"), "B: 'P1 lifts our Link': %r" % (taken[-1].group(2) if taken else None)
    pair.step_both(HOLD_FRAMES)
    freed = found(pair, "B", FREED, b0)
    assert not freed, "B: our Link freed itself while carried (the 0.13.0/0.13.1 drop): %s" % freed[-1].group(0)
    held = [m.group(1) for m in found(pair, "B", INPUT, b0)]
    assert held and held[0] == "off" and "back" not in held, "B: input lines while carried %s (want 'off', no 'back')" % held
    pa, pb = pair.state("A")["pos"], pair.state("B")["pos"]      # each game's own Link
    notes["held_apart_m"], notes["held_above_m"] = round(dc.dist(pa, pb), 2), round(pb[1] - pa[1], 2)
    assert notes["held_apart_m"] <= CARRY_M and notes["held_above_m"] >= ABOVE_M,         "carried: B's Link %.2f m from A's across, %.2f m above A's feet (want <= %.1f and >= %.1f): not held" % (
            notes["held_apart_m"], notes["held_above_m"], CARRY_M, ABOVE_M)
    notes["held_frames"] = HOLD_FRAMES
    for x in ("A", "B"):
        pair.check_shot(x, "carry0132-held", tolerance=0.80)
    # 3. throw / put down
    before = pair.state("B")["pos"]
    pair.press("A", ["A"], frames=PRESS_FRAMES)
    pair.step_both(THROW_FRAMES)
    inputs = [m.group(1) for m in found(pair, "B", INPUT, b0)]
    notes["B_input"] = inputs
    notes["B_moved_m"] = round(dc.dist(before, pair.state("B")["pos"]), 2)
    assert "back" in inputs, "B: its input never came back after the throw (lines %s)" % inputs
    for x in ("A", "B"):
        pair.check_shot(x, "carry0132-thrown", tolerance=0.80)
    # 4. talks and a sign with the copies in both games
    npc = nearest(pair, "B", "npc")
    assert npc is not None, "B: no npc in the world list within 60 m of FrontDekuTree"
    stand_by(pair, "B", npc)
    notes["B_npc"] = npc.get("name")
    notes["B_npc_prompt"] = event_runs(pair, "B", "the talk to %s" % npc.get("name"))
    pair.check_shot("B", "carry0132-talk", tolerance=0.80)
    pair.act("B", "place %.2f %.2f %.2f" % SIGN_STAND)
    pair.act("B", "face %.2f %.2f" % (SIGN_AT[0], SIGN_AT[2]))
    pair.step_both(SETTLE)
    notes["B_sign_prompt"] = event_runs(pair, "B", "reading the sign Obj_SignBoard_A_01")
    pair.check_shot("B", "carry0132-sign", tolerance=0.80)
    npc_a = nearest(pair, "A", "npc")
    assert npc_a is not None, "A: no npc in the world list within 60 m"
    stand_by(pair, "A", npc_a)
    notes["A_npc"] = npc_a.get("name")
    notes["A_npc_prompt"] = event_runs(pair, "A", "the talk to %s" % npc_a.get("name"))
    # 5. a chest
    with pair.setup():
        pair.warp_both(*DEKU)
        pair.step_both(60)
    chests = by_distance(pair, "B", "chest", within=80.0)[:CHESTS]
    assert chests, "B: no chest in the world list in %s" % (DEKU,)
    chest = None
    for c in chests:            # one the save has not opened: an opened chest offers no A prompt (ph.no_prompt)
        stand_by(pair, "B", c)
        if not ph.no_prompt(pair.state("B").get("prompt")):
            chest = c
            break
    assert chest is not None, "B: none of the %d nearest chests %s offers an A prompt (all opened in the save?)" % (
        len(chests), [c.get("name") for c in chests])
    notes["B_chest"] = chest.get("name")
    notes["B_chest_prompt"] = event_runs(pair, "B", "opening %s" % chest.get("name"))
    pair.check_shot("B", "carry0132-chest", tolerance=0.80)
    pair.notes.append("carry0132: " + ", ".join("%s=%r" % kv for kv in sorted(notes.items())))
