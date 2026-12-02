"""The rc smoke tier (the first 10 minutes of an rc: a broken rc stops here): boot, co-op connect, warp, pause,
back to the title, load again. One boot per lane (bt_plugin.lane_pair); the session loads the save first
(live.py start: the runner's to_play, A until play), so 'menu -> load' is proven here by the title + load again test.

Sources of every value (worker-rules "no guessed values"):
- 'coop: connected': tools/autotest/groups/hookshot-smoke.txt [g1] walk's expect (the module's connect line).
- state members scene/loading/event/not_ready/coop.players: docs/playtest.md "State" (hookshot/src/coop_playtest.cpp).
- 'KakarikoVillage_Child': a map of Longshot's teleport list (villages; docs/playtest.md `warp`), the warp of
  9 boot scripts (scenarios/*.txt 'warp KakarikoVillage_Child ...').
- PLUS = the Switch '+' (the game's pause screen): coop_playtest_core.cpp kButtons; a held pause runs no Link update,
  so the snapshot goes stale (docs/playtest.md "State": 'a title, a pause or a load: no Link update runs').
- to-title.now + its two log lines: hookshot/src/coop_pause.cpp (LICHII_COOP_TEST_TO_TITLE=1, set by bt_plugin).
- 'back to the title: given up': hookshot/src/coop_pause_tab_module.cpp ToTitleStep (after kToTitleMs = 25000 ms of
  wall clock, coop_pause_tab.h); seen on both games every round of test-bridge-pilot-fa63e90f (game-out-A.txt :6614).
- AT_TITLE 'coop: live events: the title: ...': lichii/hook/coop_hook.cpp (no scene loaded); written at the boot's
  title (pilot game-out-A.txt :696, game-out-B.txt :715) and never after the given-up way back. Counted only since the
  to-title ask, with the state not in play.
- BOOT_SCENE: the boot scripts' warp line (bt_plugin.boot_scene, scenarios/live-kakariko-child.A/B.txt).
- the title test is marked leaves_play: it runs last in its round (bt_plugin order) and the next test starts after
  the lane's recovery (Pair.boot_ready), so a miss here cannot cascade into the next round.
- TITLE_UP: hookshot/src/coop_hookshot.cpp (the frame site, CoopNativeUi::SetTitleUp); MAP_TITLE: coop_map_page.cpp
  Frame (party-hud-crash-c126-6: the title reached from play has no scene load; both games crashed there in
  party-hud-bridge-ece368dd-2, ~2 s after the title came up: game-out-A.txt :6784 'loading -> menu' to :6829 CRASH).
- CRASH_LINE: bt_plugin.CRASH_LINE (the module's crash handler line).
- TITLE_HOLD 600 frames (~20 s at pair.FPS = 30) at the title: 10x that crash's ~2 s.
- NATIVE_FALLBACKS (row 11, the native player ON by default): the module's three lines that say a remote player is
  the plain puppet instead of the game's own Player: lichii/hook/coop_native_player_game.cpp:62 (no input wraps,
  LOG_INFO) and :77 (Fail: "P<n>'s real Player <why>", LOG_WARNING), lichii/hook/coop_puppet_config.cpp:436 (the pack
  has no CoopNative copies). B #187: a smoke where one is in a log is a native FAIL, not a SETUP-FAIL. The present-line
  is NOT asserted yet: no real log has shown it; the test prints every "native player:" line of both logs into the
  report notes until it is pinned.
- CREATES (smoke-drop-check, B #203 11:35): create_check.py's docstring cites every create line. The rc17d smoke PASSED
  while no session of that build showed the native Link (its games made only the plain _Pvp puppet; the rc17b shot
  tour's game A had all its CoopNative creates dropped by the game, state 4). test_coop_creates and the end of
  test_title_and_load_again FAIL on any dropped/failed Coop* create, on a create timeout never made after, and, where
  the game's own log says the native player is used (on, its input wraps, no fallback; PvP on
  or off since native-pvp-0130, B #203 11:52: a PvP copy is CoopNative_<Age>_Pvp), on
  a game that never made the other player's CoopNative copy.
- CREATE_FRAMES 1200 (~40 s of game): a puppet create times out after kCreateTimeoutMs 10000 ms and is tried again 5 s
  later (lichii/hook/coop_puppet.h :669, coop_puppet.cpp :629); rc15 smoke2 (rc0121-d7af52031-smoke2) game B made its
  CoopNative_Child 24255 ms after the create (game-out-B.txt :5014), after one timeout.
"""
import os
import re

import pytest

import create_check
from bt_plugin import CRASH_LINE, DEFAULT_BOOT, boot_scene
from pair import READY_FRAMES, TestTimeout

pytestmark = pytest.mark.smoke

CONNECTED = r"coop: connected"
TO_TITLE_ON = r"coop: multiplayer tab: test: to-title\.now in .* starts the way back to the title"
TO_TITLE_ASKED = r"coop: multiplayer tab: test: back to the title asked \(to-title\.now\)"
TO_TITLE_GAVE_UP = r"coop: pause tab: back to the title: given up"
AT_TITLE = r"coop: live events: the title: "
TITLE_FRAMES = 1500   # 50 s of game for the menu's way back (its own give-up is 25 s of wall clock: kToTitleMs)
# HARD / SOFT (rollout step 9, owner 12-02 "use the fable workers new plan"): boot, load, connect, pause and no crash are
# HARD (they decide the owner's games); the pause shot's SSIM score and the title/load waits' usual times are SOFT
# (Pair.soft_problem: reported in the RESULT line, never a FAIL). A SOFT-late wait gets LATE_* more frames once; a game
# that is still not there then is HARD FAIL (a hang, not a slow lane). 3 of 13 rc smokes failed on SOFT checks only.
LATE_TITLE_FRAMES = TITLE_FRAMES      # +50 s of game for the way back to the title
LATE_LOAD_FRAMES = 1800               # +60 s of game for the load from the title (load_both's own 3600)
LATE_READY_FRAMES = READY_FRAMES      # +10 s of game for in play after the load
WARP_TO = "KakarikoVillage_Child"
NATIVE_LINE = r"coop: native player:"
NATIVE_FALLBACKS = (
    (r"coop: native player: this game has no input wraps", "no input wraps (patch 0017)"),
    (r"coop: native player: P\d+'s real Player", "a real Player failed, every copy is the plain puppet"),
    (r"coop: native player: the puppet pack has no CoopNative copies", "the pack has no CoopNative copies"),
)
TITLE_UP = r"coop: native ui: the title's menu is up: no play scene"
MAP_TITLE = r"coop: map: the title is up: the panes found are forgotten"
TITLE_HOLD = 600
BOOT_SCENE = boot_scene(DEFAULT_BOOT)
# The pause page's OPAQUE parts only. The page is drawn over the dimmed live world: its right half, the tab bar's
# wavy lower edge (y 8-10 %) and the panel's right rim (x > 53 %) are translucent, so whatever the world behind looks
# like (the camera faces another way each run) leaks into the score: rc17h smoke rc0121-38f7030bd (test_pause FLAKY,
# 0.8839) had the same items and ammo as the ref, only the backdrop differed. Boxes (each must score >= tolerance):
# 1. left 53 %: tabs, item grid (0.975 on the stored shots); 2. top 8 % over the full width: the tab bar's hearts,
# tabs and rupee count (1.0 on the stored shots, 0.91 at 10 %); 3. the item column (x 4-23 %, y 15-87 %), a tight
# crop so one wrong ammo digit (43 -> 7x) drops its tile to ~0.7 where the whole page would hide it
# (tools/autotest/tests/test_pause_ssim.py). The item card text right of the page is not steady and stays out.
PAUSE_PAGE_BOX = [(0.0, 0.0, 0.53, 1.0), (0.0, 0.0, 1.0, 0.08), (0.04, 0.15, 0.23, 0.87)]


@pytest.mark.budget(60)
@pytest.mark.row("smoke: boot")
def test_boot(pair):
    with pair.setup():
        for x in ("A", "B"):
            assert pair.state(x).get("control") is True, "%s: Longshot's control bridge did not answer" % x
    # (stepped until both are in play, never one read: a stale sample right after the boot is not a FAIL. The lane's
    # boot proof, Pair.boot_ready, already put both in the boot scene, in play, with no event; this proves it held.)
    pair.until_in_play("both games in play after the boot", max_frames=READY_FRAMES)
    for x in ("A", "B"):
        s = pair.state(x)
        assert (s.get("scene") or "").lower() == BOOT_SCENE.lower(), "%s is in %s, not the boot's %s" % (
            x, s.get("scene"), BOOT_SCENE)


@pytest.mark.budget(90)
@pytest.mark.row("smoke: co-op connect")
def test_connect(pair):
    for x in ("A", "B"):
        assert pair.log[x].find(CONNECTED, pos=0), "%s log has no '%s' since the start" % (x, CONNECTED)

    def both_listed():
        out = {}
        for x in ("A", "B"):
            players = ((pair.state(x).get("coop") or {}).get("players")) or []
            if len([p for p in players if p.get("state") == "connected"]) < 2:
                return None
            out[x] = players
        return out
    pair.until("both games list two connected players", both_listed, max_frames=600)


@pytest.mark.budget(150)
@pytest.mark.row("smoke: warp")
def test_warp(pair):
    st = pair.warp_both(WARP_TO)
    for x, s in st.items():
        assert pair.in_play(s), "%s after the warp: not in play (%s)" % (x, s.get("not_ready"))
        assert (s.get("scene") or "").lower() == WARP_TO.lower(), "%s is in %s, not %s" % (x, s.get("scene"), WARP_TO)


@pytest.mark.budget(30)
@pytest.mark.row("smoke: native player (no fallback to the plain puppet)")
def test_native_player(pair):
    """Row 11 (the native player ON by default): after the warp neither game's log says a remote player is the plain
    puppet. Every 'coop: native player:' line of both logs goes into the report notes (nothing asserted on them yet:
    the present-line is pinned once a real log shows it). A hit is a native FAIL (B #187), never a SETUP-FAIL."""
    hits = []
    for x in ("A", "B"):
        for ln in pair.log[x].since(0):
            if not re.search(NATIVE_LINE, ln):
                continue
            pair.notes.append("%s: %s" % (x, ln.strip()))
            for rx, what in NATIVE_FALLBACKS:
                if re.search(rx, ln):
                    hits.append("%s: %s (%s)" % (x, what, ln.strip()[:120]))
    assert not hits, "native FAIL (the real Player did not stay): " + "; ".join(hits)


CREATE_FRAMES = 1200
# smoke-copy-rc4 (rc4 smoke 00:26 12-02 FAIL 'B: never made the other player's native copy'): the module makes a copy
# only after 750 ms of UNBROKEN drawing (Director::Drawn kDrawnMs, lichii/hook/coop_puppet.cpp), broken by any frame gap
# over 250 ms (StampDrawing): wall clock. Stepped CHUNK (10) frames a game at a time, each game is held while the other
# steps and while clean() reads both logs, and runs ~0.5 s (10 frames at the lane's ~20 fps): the gate never passed in
# 1200 frames (rc0121-6e1b7a209-smoke game-out-B: 121 'camera lost' = one a chunk; the copy made :10296 right after
# ':10248 the client left: the game runs again'). 60 frames a game a step (2 s at 30 fps, ~3 s at the lane's ~20 fps)
# give each step one unbroken run past 750 ms + the 1 s settle; the bridge allows a step 5 s + 100 ms a frame
# (coop_playtest_core.cpp Gate::Step), 11 s here, > 60 frames even at the boot's 6.6 stepped fps (9.1 s).
CREATE_CHUNK = 60


def _creates_ok(pair, what, native_pos=None):
    """Both games' module logs read for the co-op creates (create_check): FAIL at once on a dropped/failed Coop* create
    anywhere in the log; waits up to CREATE_FRAMES for every timed-out create to be made after all and, where the log
    says the native player is used, for the other player's CoopNative copy (made since native_pos: a mark, or the
    log's start). The notes say per game what was expected and made."""
    last = {}
    dropped = []

    def clean():
        for x in ("A", "B"):
            r = create_check.read(pair.log[x].since(0))
            if native_pos is not None:
                r["native_made"] = create_check.read(pair.log[x].since(native_pos[x]))["native_made"]
            last[x] = r
            dropped.extend("%s: %s" % (x, d) for d in r["drops"])
        assert not dropped, "a co-op create the game dropped: " + "; ".join(dropped)
        return all(not create_check.problems(x, last[x]) for x in ("A", "B"))
    try:
        pair.until(what, clean, max_frames=CREATE_FRAMES, chunk=CREATE_CHUNK)
    except TestTimeout:
        raise
    except AssertionError as e:
        if dropped:
            raise
        raise AssertionError("%s: %s" % (e, "; ".join(p for x in sorted(last) for p in create_check.problems(x, last[x]))))
    finally:
        for x in sorted(last):
            pair.notes.append("%s creates: native %s (%s), made %s" % (
                x, "expected" if last[x]["native_expected"] else "not expected", last[x]["native_why"],
                ", ".join(last[x]["native_made"][:4]) or "none"))


@pytest.mark.budget(90)    # (CREATE_FRAMES ~40 s of game at most)
@pytest.mark.row("smoke: co-op creates (no dropped Coop* create, the other player's native copy made)")
def test_coop_creates(pair):
    """smoke-drop-check (B #203): after the warp, no Coop* create the game dropped, no create timeout never made after,
    and the other player's native copy made on each game where its log says the native player is used."""
    _creates_ok(pair, "both games' co-op creates made (no drop, no lost timeout, native copy where used)")


# pause-close-0121 (rc4 smoke rc0121-48acee02-smoke, test_pause FAIL twice): the + of each game is pressed on its own,
# right after THAT game is in play, and its menu is confirmed before the other's. At the boot's warp spot
# (KakarikoVillage_Child, start -) the soldier Npc_Hylia_Soldier_001 starts a talk event with a Link that stands near
# him, again and again (every smoke: rc2 game-out-B.txt 4 events; rc4 B :4948 'the actors our event is with:
# Npc_Hylia_Soldier_001', :6353 began at try 1's press, :7692 began before try 2's press). The game ignores + in an
# event, so B never opened a menu. A + that went into an event or a load is pressed again (PRESS_TRIES); a + pressed
# in play that opens nothing is the FAIL. A game whose menu is already up is never pressed (+ would close it: the
# rerun closed A's menu that try 1 had left open, A :7375 PlusMenu_00 state 3); the set-up closes such a menu first.
# Longshot's 'control: state play -> menu / menu -> play' lines are its draw count, not the menu: with row 299 the
# world draws under the menu (A's menu was up from :6011 to :7375 while that line said 'play').
PRESS_TRIES = 3
OPEN_FRAMES = 60      # a + in play shows its menu (pause_world.menu_up) within a few frames; 2 s of game
# The in-play waits (the set-up's, and before each +) run on the event rule (Pair.until event_frames): past READY_FRAMES while game x is IN
# AN EVENT, up to PAUSE_EVENT_FRAMES. rc8 smoke rc0121-888cafab-smoke FAILed 'B in play before its + (try 2): not
# after 300 frames ... event=True': B's soldier talk events there ran 46-60 s each (lane1/session/game-out-B.txt
# :6826 'ended after 51.0 s' .. :9953 '60.1 s'); a stepped game runs at most 30 frames a wall second, so 60 s of wall
# is at most 1800 frames. While x is in its event the deadline is kept EVENT_SLACK_S ahead, never past the test's own
# start deadline + PAUSE_EVENT_CAP_S (budget 180 + 240 = 420 s, under bt_plugin's backstop budget + 300 s).
PAUSE_EVENT_FRAMES = 1800
PAUSE_EVENT_CAP_S = 240.0


@pytest.mark.budget(180)   # (+90 s: up to PRESS_TRIES waits for the soldier's event to end; the event rule grows it
#                            by up to PAUSE_EVENT_CAP_S while a game is in its event)
@pytest.mark.look
@pytest.mark.row("smoke: pause menu open / close (pause page shot on each game)")
def test_pause(pair):
    cap = pair.deadline.end + PAUSE_EVENT_CAP_S      # (the event rule's growth, set-up and presses together)
    with pair.setup():
        for x in ("A", "B"):
            if _menu_up(pair.state(x)):      # (a menu a failed try left open: its + closes it, never the test's)
                pair.notes.append("%s: a menu was up at the set-up (%s): closed with + first" % (x, pair.why_not(x)))
                pair.press(x, ["PLUS"], frames=4)
        pair.until("no menu up before the pause", lambda: not any(_menu_up(pair.state(x)) for x in ("A", "B")),
                   max_frames=120)
        pair.until_in_play("both games in play before the pause", max_frames=READY_FRAMES,
                           event_frames=PAUSE_EVENT_FRAMES, cap=cap)
        if (pair.event_growth or {}).get("past") is not None:
            pair.notes.append("%s in an event past %d frames at the set-up: waited on (event rule, up to %d)" % (
                "/".join(pair.event_growth.get("games") or []), READY_FRAMES, PAUSE_EVENT_FRAMES))
    since = {x: pair.log[x].mark() for x in ("A", "B")}
    before = {}
    try:
        for x in ("A", "B"):
            before[x] = _pause_snap(x, pair.state(x))
            _open_menu(pair, x, cap)
        # Row 299 is on by default since 2026-11-29: in a session the world runs under the menu (Link's update goes
        # on, so no stale sample); the module says so in state pause_world.world_runs / menu_up
        # (coop_pause_world_module.cpp StateJson). A fake or solo boot pauses (no fresh Link sample).
        pair.until("both games in the pause menu at once",
                   lambda: all(_menu_up(pair.state(x)) for x in ("A", "B")), max_frames=120)
    except AssertionError:
        # rc4 diag (B #189, smoke-pause-diag-0121 623864bcb): each game's state now and the control-state /
        # pause-world / pause-tab / event lines since the first + (the report notes; the pass path adds none of them)
        for x in ("A", "B"):
            if x in before:
                pair.notes.append("diag before its +: " + before[x])
            try:
                pair.notes.append("diag at the FAIL: " + _pause_snap(x, pair.state(x)))
            except AssertionError:
                pass
            for ln in pair.log[x].since(since[x]):
                if any(k in ln for k in ("control: state", "pause world:", "pause tab:", "event: our Link's event")):
                    pair.notes.append("diag %s log: %s" % (x, ln.strip()[:200]))
        raise
    pair.step_both(30)                    # (the page's open animation; the shot is the open page)
    for x in ("A", "B"):
        pair.check_shot(x, "smoke-pause", tolerance=0.90, box=PAUSE_PAGE_BOX, soft=True)   # (SOFT: the score)
    for x in ("A", "B"):
        pair.press(x, ["PLUS"], frames=4)
    pair.until("both games back in play after the second +",
               lambda: all(pair.in_play(pair.state(x)) and not _menu_up(pair.state(x)) for x in ("A", "B")),
               max_frames=300)


def _open_menu(pair, x, cap=None):
    """Game x's + until its menu is up: in play first (past READY_FRAMES while x is in an event, up to
    PAUSE_EVENT_FRAMES: the event rule, deadline never past `cap`), then +; a + that went into an event or a load (the
    game ignores it there) is pressed again, at most PRESS_TRIES times. A + in play that opens nothing FAILs."""
    for n in range(1, PRESS_TRIES + 1):
        if _menu_up(pair.state(x)):
            return
        pair.until_in_play("%s in play before its + (try %d)" % (x, n), games=(x,), max_frames=READY_FRAMES,
                           event_frames=PAUSE_EVENT_FRAMES, cap=cap)
        if (pair.event_growth or {}).get("past") is not None:
            pair.notes.append("%s: in an event past %d frames before its + (try %d): waited on (event rule, up to %d)"
                              % (x, READY_FRAMES, n, PAUSE_EVENT_FRAMES))
        pair.press(x, ["PLUS"], frames=4)
        try:
            pair.until("%s: its pause menu up after its + (try %d)" % (x, n), lambda: _menu_up(pair.state(x)),
                       max_frames=OPEN_FRAMES)
            if n > 1:
                pair.notes.append("%s: the menu came up on try %d" % (x, n))
            return
        except TestTimeout:
            raise
        except AssertionError:
            st = pair.state(x)
            if not (st.get("event") or st.get("loading")):
                raise AssertionError("%s: + pressed in play, no pause menu after %d frames (%s)" % (
                    x, OPEN_FRAMES, pair.why_not(x, st)))
            pair.notes.append("%s: try %d's + went into an event or a load (%s): pressed again" % (
                x, n, pair.why_not(x, st)))
    raise AssertionError("%s: no pause menu after %d tries, each + went into an event or a load (%s)" % (
        x, PRESS_TRIES, pair.why_now(x)))


def _pause_snap(x, st):
    pw = st.get("pause_world") or {}
    return "%s scene=%s loading=%s event=%s not_ready=%s menu_up=%s world_runs=%s in_force=%s" % (
        x, st.get("scene"), st.get("loading"), st.get("event"), st.get("not_ready"), pw.get("menu_up"),
        pw.get("world_runs"), pw.get("in_force"))


def _world_runs(st):
    return (st.get("pause_world") or {}).get("world_runs") is True


def _menu_up(st):
    """A game menu in front: the module's pause_world.menu_up (the game's menu screens, coop_hookshot.cpp
    hos_coop_game_screen), or the world running under it, or a held menu's stale sample (no fresh Link sample) that is
    not a load or an event (a fake or an older module has no menu_up)."""
    if (st.get("pause_world") or {}).get("menu_up") is True or _world_runs(st):
        return True
    return st.get("not_ready") is not None and not st.get("loading") and not st.get("event")


@pytest.mark.budget(450)   # (+30 s: TITLE_HOLD, ~20 s at the title; +120 s: the SOFT-late waits, LATE_* at 30 fps)
@pytest.mark.leaves_play
@pytest.mark.row("smoke: back to the title, menu -> load again")
def test_title_and_load_again(pair):
    with pair.setup():
        for x in ("A", "B"):
            assert pair.log[x].find(TO_TITLE_ON, pos=0), "%s: LICHII_COOP_TEST_TO_TITLE is not on (no '%s')" % (
                x, "to-title.now in ... starts")
        pair.until_in_play("both games in play before the way back", max_frames=READY_FRAMES)
    asked = {x: pair.log[x].mark() for x in ("A", "B")}
    for x in ("A", "B"):
        pair.trigger(x, "to-title.now")
    for x in ("A", "B"):
        pair.expect_log(x, TO_TITLE_ASKED, max_frames=300)

    def at_title(x):
        return pair.log[x].find(AT_TITLE, pos=asked[x]) is not None

    def gave_up(x):
        return pair.log[x].find(TO_TITLE_GAVE_UP, pos=asked[x])

    def both_at_title():
        if any(gave_up(x) is not None for x in ("A", "B")):
            return True       # (stops the wait: the HARD assert below names it, never a SOFT 'late')
        return all(at_title(x) and not pair.in_play(pair.state(x)) for x in ("A", "B"))
    # (left play = the title's own line since the ask, never 'not in play': an open pause menu is not in play too,
    # pilot test-bridge-pilot-fa63e90f: 'left play' passed on A's menu, then A was pressed in play for 3600 frames)
    _late_soft(pair, lambda n: pair.until("both games at the title", both_at_title, max_frames=n),
               TITLE_FRAMES, LATE_TITLE_FRAMES)
    for x in ("A", "B"):
        g = gave_up(x)
        assert g is None, "%s: the way back to the title gave up: %s" % (x, g.strip())
    for x in ("A", "B"):   # (party-hud-crash-c126-6: the title from play is no play scene: nothing is called into)
        pair.expect_log(x, TITLE_UP, max_frames=300)
        pair.expect_log(x, MAP_TITLE, max_frames=300)
    pair.step_both(TITLE_HOLD)   # (frames run at the title: a game that crashed there stops answering)
    for x in ("A", "B"):
        pair.never_log(x, CRASH_LINE)
    _late_soft(pair, lambda n: pair.load_both(at_title, max_frames=n), 3600, LATE_LOAD_FRAMES)
    _late_soft(pair, lambda n: pair.until_in_play("both games in play after the load", max_frames=n),
               READY_FRAMES, LATE_READY_FRAMES)
    for x in ("A", "B"):
        pair.never_log(x, CRASH_LINE)
    pair.until("both games list two connected players again",
               lambda: all(len([p for p in ((pair.state(x).get("coop") or {}).get("players") or [])
                                if p.get("state") == "connected"]) >= 2 for x in ("A", "B")), max_frames=900)
    # (smoke-drop-check: the whole session's creates once more at its end, and the native copy made again after the load)
    _creates_ok(pair, "both games' co-op creates made after the load again", native_pos=asked)


def _late_soft(pair, wait, frames, late_frames):
    """wait(frames); past its usual time (an AssertionError, not the test's budget) it is a SOFT problem ('late: ...')
    and wait(late_frames) runs once more: arriving then PASSes with the SOFT note, not arriving is the HARD FAIL."""
    try:
        return wait(frames)
    except TestTimeout:
        raise
    except AssertionError as e:
        pair.soft_problem("late: %s; waited %d frames more" % (" ".join(str(e).split())[:200], late_frames))
    for x in ("A", "B"):
        pair.never_log(x, CRASH_LINE)     # (a crash is HARD at once: no more waiting on a game that is gone)
    return wait(late_frames)
