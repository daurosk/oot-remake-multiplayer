"""The short gate's kit smoke on the PACKAGED kit (needs_kit: runs only with --kit-ls, the kit pair the gate built from
the kit zip; the dev lanes are not what players install). Replaces the old groups.py smoke of
coord-multiplayer/offline/testkit-01113.ps1 ('[rc7]' hs-players + hs-puppets):

| Old check (testkit-01113.ps1 smoke group) | Here |
|---|---|
| A + B 'coop: connected' | test_smoke.py test_connect (same line + both games list two connected players) |
| A "coop: drawing over Hookshot's picture" | test_kit_overlay_game_look: the line on A AND B, in the game look (not the 'plain look' fallback of a game built without our patch) |
| A 'coop: mods: oot-remake-randomizer .*: on' | test_kit_randomizer_on: the mod list line on A, its exact form cited below |
| B P1 / A P2 CoopPuppet spawned | test_rows.py test_puppets_spawn (same lines + each game's world list) |
| (none: no screenshot, so every run was UNPROVEN) | the smoke tier's pause shots + a bridge shot of each game here, compared to refs |

Run (the gate's kit pair laid out as KIT_LS/lane1-A/-B, lane-server.txt by lane_record.py):
  pytest tools/autotest/ingame --lanes 1 --kit-ls KIT_LS --expect-commit SHA -k "test_smoke or test_puppets_spawn or test_kit"

Sources:
- the overlay lines: hookshot/src/coop_hookshot.cpp DrawGameLook ("coop: drawing over Hookshot's picture: chat lines,
  name tags (WxH)" + optional "; no turned pictures") and the fallback ("...); plain look: this Hookshot has no
  hos_coop_draw2"), each said once per game.
- the mod line: hookshot/src/coop_mods.cpp Loader (line = name + " (" + id + " " + version + "): " + "on"/"off"), with
  the "coop: mods: " prefix (coop_mods_runtime.cpp hooks); the mod folder and id 'oot-remake-randomizer' are the kit's
  (tools/release/kit/scripts/kit-paths.ps1 '$mods\\oot-remake-randomizer'); 0.11.13's gate log:
  "coop: mods: oot-remake-randomizer (oot-remake-randomizer " (offline/testkit-01113/result.txt).
"""
import pytest

from pair import CHUNK, FPS
from test_rows import need_child_in_play

pytestmark = pytest.mark.needs_kit

OVERLAY = r"coop: drawing over Hookshot's picture: chat lines, name tags \(\d+x\d+\)"
PLAIN_LOOK = r"coop: drawing over Hookshot's picture: .*plain look"
RANDO_ON = r"coop: mods: oot-remake-randomizer \(oot-remake-randomizer \S+\): on"

# Row 432 (0.13.0 gate: kit-in-play-A colour SSIM 0.30 on the whole frame; grass and leaves move in the wind, the other
# player stands somewhere else each run, and B's shot was never taken because A's assert came first).
# (1) LOOK_QUIET: the shot waits until, on BOTH games, the other player's puppet is in the world list (CoopPuppet_ or
#     CoopNative_, as test_rows.test_puppets_spawn) and no menu has shown for 5 s of game: co-op's menus shut
#     (state coop_menu 'closed', menu.minus / menu.coop not open), not loading, no event, and a fresh Link sample (the
#     game's own pause screen runs no Link update, so its 'pos' is null: docs/playtest.md "State"). Any frame that
#     fails one of these starts the 5 s again, so the place-name banner and a closing pause are gone (Coordinator #246).
# (2) Whole frame, as before. A HUD-box compare was tried and dropped (release-0131, 12-03): the 0.13.0 native-ON
#     ref and the native-OFF ref have the same HUD but the camera stands elsewhere, and the world behind the HUD
#     moves with it: per-box colour SSIM 0.15 / 0.34 / 0.73 / 0.72 even at full size (hearts, party list, item box,
#     minimap), while blanking a heart gave 0.96: no tolerance tells the two apart.
# (3) Both games' shots are taken before either is judged.
LOOK_QUIET_FRAMES = 5 * FPS     # 5 s of game
LOOK_WAIT_FRAMES = 1800         # ~60 s of game at most for the puppets + the quiet


def puppet_in_world(pair, x):
    w = pair.c[x].world().get("world") or {}
    return any((a.get("name") or "").startswith(("CoopPuppet_", "CoopNative_")) for a in w.get("actors") or ())


def look_quiet(pair, x):
    """Game x shows play with no menu now: why not (a short text), or '' when quiet."""
    st = pair.state(x)
    menu = st.get("menu") or {}
    if st.get("loading") or st.get("event"):
        return "loading or in an event"
    if (st.get("coop_menu") or "closed") != "closed" or (menu.get("minus") or {}).get("open") or (menu.get("coop") or {}).get("open"):
        return "a co-op menu is open"
    if st.get("pos") is None:
        return "no fresh Link sample (a pause screen or a load): %s" % st.get("not_ready")
    if not puppet_in_world(pair, x):
        return "no CoopPuppet_/CoopNative_ in the world list"
    return ""


def wait_look_ready(pair, games=("A", "B"), quiet_frames=LOOK_QUIET_FRAMES, max_frames=LOOK_WAIT_FRAMES):
    """Steps both games until every game of `games` has been look_quiet for quiet_frames frames in a row."""
    quiet, ran, why = 0, 0, ""
    while True:
        why = "; ".join("%s: %s" % (x, w) for x, w in ((x, look_quiet(pair, x)) for x in games) if w)
        quiet = 0 if why else quiet
        if not why and quiet >= quiet_frames:
            return ran
        if ran >= max_frames:
            raise AssertionError("the look shot's wait: not %d quiet frames with both puppets after %d frames (last: %s)"
                                 % (quiet_frames, ran, why or "quiet %d frames" % quiet))
        pair.step_both(CHUNK)
        ran += CHUNK
        if not why:
            quiet += CHUNK


@pytest.mark.budget(120)
@pytest.mark.look
@pytest.mark.row("kit smoke: co-op overlay in the game look on each game (hs-players overlay)")
def test_kit_overlay_game_look(pair):
    with pair.setup():
        need_child_in_play(pair)
    for x in ("A", "B"):
        line = pair.log[x].find(OVERLAY, pos=0)
        assert line, "%s: no '%s' since the start (the overlay never drew)" % (x, OVERLAY)
        assert not pair.log[x].find(PLAIN_LOOK, pos=0), (
            "%s draws the plain look: the kit's game misses our hos_coop_draw2 patch: %s" % (x, line))
    ran = wait_look_ready(pair)
    pair.notes.append("look shot after %d frames of wait (puppets in both worlds, %d quiet frames)" % (ran, LOOK_QUIET_FRAMES))
    fails = []
    for x in ("A", "B"):       # both shots first (row 432: B's was never taken when A failed)
        try:
            pair.check_shot(x, "kit-in-play")
        except AssertionError as e:
            fails.append(str(e))
    assert not fails, " | ".join(fails)


@pytest.mark.budget(60)
@pytest.mark.row("kit smoke: the kit's randomizer mod on (hs-players randomizer)")
def test_kit_randomizer_on(pair):
    with pair.setup():
        need_child_in_play(pair)
    assert pair.log["A"].find(RANDO_ON, pos=0), "A: no '%s' since the start (the kit's randomizer is not on)" % RANDO_ON
    if not pair.log["B"].find(RANDO_ON, pos=0):
        pair.notes.append("B: no randomizer-on line (the old smoke judged A only)")
