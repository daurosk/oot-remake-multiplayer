"""pytest plugin of the in-game test system (docs/ingame-tests.md): lanes, one game-pair boot per lane, results.

    python -I -m pytest tools/autotest/ingame --lanes 1 --out DIR            (one lane)
    python -I -m pytest tools/autotest/ingame -n 2 --lanes 1,2 --out DIR     (both lanes at once: xdist worker N -> lane N+1)
    ... --fake                                                               (no game: fake bridges, for the selftests)
    ... --repeat 10 --no-smoke-gate                                          (the pilot: everything 10 times, one boot)

Results (one summary per run, DIR/summary.json + summary.md, and pytest's --junitxml if asked):
  PASS        every assert held
  FAIL        an assert failed or the test ran past its budget ('timeout'); rerun once: FAIL again stays FAIL
  FLAKY       failed, then passed on the one rerun (never counted as a pass)
  SETUP-FAIL  the lane, the boot or the test's own set-up (Pair.setup(), < 30 s) did not hold; not rerun
  NO-REF      a look check has no stored reference yet (its shot is kept under DIR/new/); not a pass
  VOID        a FAIL/SETUP-FAIL caused by an NVIDIA driver reset of the whole GPU (gpu_reset.py: System nvlddmkm 14/153 in
              the session window AND the game's log has VK_ERROR_DEVICE_LOST after it); never a pass, not rerun in the
              run (the games are gone): the job is rerun once; a second gpu-reset of that rerun (same test + commit) is FAIL
Smoke gate: a smoke test (marker `smoke`) that FAILs or SETUP-FAILs stops the run there (the rc is broken), unless
--no-smoke-gate.
HARD / SOFT (rollout step 9, owner 12-02): the results above are HARD (boot, load, connect, pause, no crash): they alone
decide whether the owner's games open. A SOFT problem (Pair.soft_problem: the smoke's pause shot SSIM score, a title or
load wait past its usual time but still arrived) never FAILs a test: it is kept in the row's 'soft' list and
summary.json 'soft', and the RESULT line ends '; SOFT n: <first>' (for the harness owner; 'RESULT: PASS' stays PASS).
"""
import hashlib
import json
import re
import os
import shutil
import subprocess
import sys
import time

import pytest
from _pytest.runner import runtestprotocol

HERE = os.path.dirname(os.path.abspath(__file__))
AUTOTEST = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, AUTOTEST)
import pair as P   # noqa: E402
import testpack    # noqa: E402
import testsave    # noqa: E402
import solo        # noqa: E402
import stale_paths  # noqa: E402
import windowshot  # noqa: E402
import fmtcheck    # noqa: E402
import gpu_reset   # noqa: E402

RESULTS = ("PASS", "FAIL", "FLAKY", "SETUP-FAIL", "NO-REF", "VOID", "SKIP", "NOT-RUN")
DEFAULT_BUDGET = 120


class GameCrash(AssertionError):
    """A game crashed while the lane booted or loaded (its module log has a CRASH line): every test of the lane is
    FAIL with that line, never SETUP-FAIL, because that window is what crash rows guard (review-c123-7 08:53)."""


NoRef = P.NoRef     # (the typed NO-REF path lives in pair.py, so row tests need only `pair`)


def _exc_kind(e):
    """A failure's kind from its exception TYPE (B #130 / kokiri-band-c124-4 09:41: never from traceback text, which a
    FAIL's source lines or message can contain): 'crash', 'noref', 'setup' or 'other'."""
    if isinstance(e, GameCrash):
        return "crash"
    if isinstance(e, NoRef):
        return "noref"
    if isinstance(e, P.SetupFail):
        return "setup"
    return "other"


@pytest.hookimpl(hookwrapper=True)
def pytest_runtest_makereport(item, call):
    outcome = yield
    rep = outcome.get_result()
    rep.bt_kind = _exc_kind(call.excinfo.value) if call.excinfo is not None else None
    # (the lane's pair is 'dirty' after a test that did not pass or one that leaves play on purpose: the next test
    # starts with the recovery, the pair fixture's boot_ready; a miss cannot cascade into the tests after it)
    if rep.failed or (rep.when == "call" and item.get_closest_marker("leaves_play")):
        item.config._bt_dirty = True


def _fake_window_shooter(lanefake):
    """The fake lane's Pair.window_shooter. BT_FAKE_WINDOW_COVERED=A[,B] (selftest): that game's window is covered,
    the SETUP-FAIL windowshot.Shooter gives for screen-shot.ps1's exit 3."""
    def shoot(x, path):
        if x in (os.environ.get("BT_FAKE_WINDOW_COVERED") or "").split(","):
            raise P.SetupFail("window shot %s: not taken (exit 3: COVERED %s: fake cover)" % (x, path))
        return lanefake.window_picture(x, path)
    return shoot


def pytest_addoption(parser):
    g = parser.getgroup("ingame")
    g.addoption("--lanes", default="1", help="test lanes, comma separated; xdist worker N takes the Nth")
    g.addoption("--out", default=None, help="results folder (summary.json, summary.md, shots)")
    g.addoption("--fake", action="store_true", help="fake games (fakegame.py): no game, for the selftests")
    g.addoption("--repeat", type=int, default=1, help="run every test N times on the same boot (the pilot: 10)")
    g.addoption("--no-smoke-gate", action="store_true", help="go on after a smoke test that did not pass")
    g.addoption("--no-rerun", action="store_true", help="no FLAKY rerun of a failed test")
    g.addoption("--kit-ls", default=None, help="the lanes folder (default: lanes.py's kit root + ls); given, the games "
                "booted are ITS laneN-A/-B (e.g. the packaged kit's pair of the short gate) and needs_kit tests run")
    g.addoption("--expect-commit", default=None, help="SETUP-FAIL unless the lane's lane-server.txt commit starts so")
    g.addoption("--session-minutes", type=float, default=240, help="live.py --max-minutes of each lane's session")
    g.addoption("--env", action="append", default=[], metavar="NAME=VALUE", help="a game switch for this boot, set at "
                "the game launch (live.py start --env; repeatable): NAME=VALUE for both games, A:NAME=VALUE / "
                "B:NAME=VALUE for one; a scenario's '#! switches' line. Kept in summary.json 'identity'")
    g.addoption("--deadline-min", type=float, default=None, metavar="N", help="the run's wall-clock limit in minutes "
                "(set it below the queue's Minutes): past N no new test starts and no rerun, the rest are NOT-RUN "
                "(never a pass), the games are closed and the lane let go (live.py stop), then summary.json is written")
    g.addoption("--boot", default=DEFAULT_BOOT, metavar="NAME", help="the lane's boot: scenarios/NAME.A.txt + NAME.B.txt "
                "(default %(default)s); tests run only with their own boot (@pytest.mark.needs_boot(NAME), else the default)")
    g.addoption("--pack", action="append", default=[], metavar="NAME[,NAME]", help="pack files for this boot "
                "(testpack.py: ingame/packs/NAME.py made from the tested sha's tools, put into both lane games' co-op "
                "pack before the boot, taken out after live.py stop); tests marked needs_pack(NAME) run only with it")
    g.addoption("--save", default=None, metavar="NAME", help="a save profile for this boot (testsave.py: "
                "ingame/saves/NAME.py FLAGS set in both lane games' autotest-save before the boot, the baseline put "
                "back after live.py stop); tests marked needs_save(NAME) run only with it")
    g.addoption("--solo", action="store_true", help="the SOLO boot (solo.py): lane game A alone, no co-op session "
                "(no server, no Host/Join); only tests marked needs_solo run, every other test is deselected")
    g.addoption("--pack-game", default=None, metavar="NUP", help="the game's .nup for a pack maker (default: the .nup "
                "beside the kit root, kit_pair.find_game_file; the one lane-game-for.ps1:31 names)")
    g.addoption("--lane-check-only", action="store_true", help="the setup proof of every --lanes lane (lane_check + "
                "--expect-commit + the tests collect; no game boot, no test run): one SETUP-OK/SETUP-FAIL line per "
                "lane, OUT/setup.json; exit 0 only if every lane is OK (pytest's own --setup-only is another thing)")


def pytest_configure(config):
    config.addinivalue_line("markers", "smoke: the rc smoke tier (runs first; a miss stops the run)")
    config.addinivalue_line("markers", "needs_kit: a check of the PACKAGED kit (the short gate's kit pair): runs only "
                            "with --kit-ls, deselected otherwise (the dev lanes are not the kit players install)")
    config.addinivalue_line("markers", "budget(seconds): the test's own hard deadline (default %d)" % DEFAULT_BUDGET)
    config.addinivalue_line("markers", "row(text): the rc row the test proves (in the summary)")
    config.addinivalue_line("markers", "look: a user-facing look check (bridge shots on each game, compared to refs)")
    config.addinivalue_line("markers", "leaves_play: the test leaves play on purpose (the title): it runs last in its "
                            "round and the next test starts after the lane's recovery (Pair.boot_ready)")
    config.addinivalue_line("markers", "needs_boot(NAME): the test boots with scenarios/NAME.A/B.txt (run with --boot NAME); "
                            "without it a test needs the default boot")
    config.addinivalue_line("markers", "needs_env(*'NAME=VALUE'): game switches the test needs; a run whose "
                            "--env lacks them deselects it (named in the output and summary.json 'deselected')")
    config.addinivalue_line("markers", "needs_pack(*NAMES): pack files the test needs (testpack.py); a run whose "
                            "--pack lacks one deselects it")
    config.addinivalue_line("markers", "needs_solo: the test runs on the SOLO boot only (solo.py, --solo)")
    config.addinivalue_line("markers", "needs_save(NAME): the save profile the test needs (testsave.py); a run "
                            "with another --save, or none, deselects it")
    config._bt_rows, config._bt_deselected, config._bt_pack, config._bt_game_b = [], [], {}, {}
    config._bt_save = {}
    if config.getoption("lane_check_only") and getattr(config.option, "numprocesses", None):
        raise pytest.UsageError("--lane-check-only runs in one process: leave out -n (it checks every --lanes lane)")
    boot_env(config)        # (a malformed --env stops the run before any boot)
    if config.getoption("solo") and nocs_wanted(config):
        raise pytest.UsageError("--solo boots game A only: %s (game B) does not go with it" % NOCS_ENV)
    if config.getoption("save") and not config.getoption("fake"):
        try:                # (a bad --save profile too: --lane-check-only shows it; fake runs SETUP-FAIL it per test)
            testsave.load(config.getoption("save"))
        except testsave.SaveProfileError as e:
            raise pytest.UsageError(str(e))
    boot_paths(config.getoption("boot"))   # (an unknown --boot too)
    config._bt_started = time.time()


# -- repeat and order: smoke first, then rows; repeat r of everything before repeat r+1 ------------------------
@pytest.fixture(autouse=True)
def bt_rep(request):
    return getattr(request, "param", 0)


def pytest_generate_tests(metafunc):
    n = metafunc.config.getoption("repeat")
    if n > 1 and "bt_rep" in metafunc.fixturenames:
        metafunc.parametrize("bt_rep", range(n), ids=lambda i: "r%d" % (i + 1))


def _rep_of(item):
    cs = getattr(item, "callspec", None)
    return cs.params.get("bt_rep", 0) if cs else 0


# pytest-timeout is only the backstop for a call that never returns (pytest.ini: timeout 1800, thread method: it ends
# the whole worker). It times the test FUNCTION only (timeout_func_only: the pair fixture's recovery, up to
# Pair.RECOVER_RELAUNCH_S, is not in it), so each test's backstop is its own budget plus this margin, never under the
# ini's: the budget's own deadline always FAILs the test first. (Was the ini's 1800 s for all: test_host_menu's
# budget 2400 and test_lan251's 3000 could be ended by the backstop first; review-c123-15 22:37 on crawl-337-11.)
BACKSTOP_MARGIN_S = 300


def _backstop(config, items):
    try:
        floor = float(config.getini("timeout") or 0)
    except (ValueError, TypeError):      # (no pytest-timeout in this environment: no ini key)
        floor = 0.0
    for it in items:
        m = it.get_closest_marker("budget")
        budget = m.args[0] if m else DEFAULT_BUDGET
        if not it.get_closest_marker("timeout"):
            it.add_marker(pytest.mark.timeout(max(floor, budget + BACKSTOP_MARGIN_S)))


def pytest_collection_modifyitems(config, items):
    _backstop(config, items)
    order = {id(it): i for i, it in enumerate(items)}
    items.sort(key=lambda it: (_rep_of(it), 1 if it.get_closest_marker("leaves_play") else 0,
                               0 if it.get_closest_marker("smoke") else 1, order[id(it)]))
    _deselect_needs_env(config, items)
    bad = _source_problems(items)
    _mark_stale(config, items)
    config._bt_bad = bad      # (--lane-check-only reads it in pytest_collection_finish, once -k / -m have run)
    if bad and not config.getoption("lane_check_only"):
        raise pytest.UsageError("SETUP-FAIL source: " + "; ".join(bad))


def _source_problems(items):
    """fmtcheck over the collected test files + the harness files next to this plugin (probe0121-c53046a6 22:41:
    a '%' with 5 placeholders and 4 values killed a lane run after --lane-check-only said OK)."""
    here = os.path.dirname(os.path.abspath(__file__))
    files = {os.path.join(here, f) for f in os.listdir(here) if f.endswith(".py") and not f.startswith("test_")}
    files |= {str(it.fspath) for it in items if str(it.fspath).endswith(".py")}
    return fmtcheck.check_files(files)


def _mark_stale(config, items):
    """stale_paths.py (B #156): each collected test file is scanned once; a hit is kept on each of its items, whose
    set-up is then SETUP-FAIL by name (pytest_runtest_setup below), and --lane-check-only prints it as SETUP-FAIL."""
    seen, config._bt_stale = {}, []
    for it in items:
        path = str(getattr(it, "path", None) or it.fspath)
        if path not in seen:
            try:
                seen[path] = stale_paths.scan_file(path)
            except OSError:
                seen[path] = []
            config._bt_stale.extend(seen[path])
        it._bt_stale = seen[path]


@pytest.hookimpl(tryfirst=True)
def pytest_runtest_setup(item):
    hits = getattr(item, "_bt_stale", None)
    if hits:          # (before any fixture: no lane boot, no game input for a test that reads a path the module lacks)
        raise P.SetupFail("; ".join(stale_paths.line_of(h) for h in hits))


@pytest.hookimpl(trylast=True)
def pytest_collection_finish(session):
    """--lane-check-only once collection is done (after EVERY plugin's modifyitems), so its 'tests collected N' is what
    the run gets: pytest's own -k / -m deselection (the mark plugin's modifyitems) ran after ours before, and the chk
    line counted the tests -k/-m leaves out (B #158: gate-hilt 23:09 'collected 49', pause-press 23:27 'collected 6
    not 2'). (Not a renamed modifyitems impl: pytest registers only functions named pytest_*, CI 46086753563.)"""
    if session.config.getoption("lane_check_only"):
        _lane_check_only(session.config, session.items, getattr(session.config, "_bt_bad", ()))


def _deselect_line(d):
    if d.get("needs_solo"):
        return "deselected: needs_solo %s" % d["test"]
    if d.get("needs_pair"):
        return "deselected: needs_pair (a --solo run) %s" % d["test"]
    if d.get("needs_save"):
        return "deselected: needs_save %s %s" % (d["needs_save"], d["test"])
    if d.get("needs_pack"):
        return "deselected: needs_pack %s %s" % (" ".join(d["needs_pack"]), d["test"])
    if d.get("needs_boot"):
        return "deselected: needs_boot %s %s" % (d["needs_boot"], d["test"])
    if d.get("needs_kit"):
        return "deselected: needs_kit (no --kit-ls) %s" % d["test"]
    return "deselected: needs_env %s %s" % (" ".join(d["needs_env"]), d["test"])


def _deselect_needs_env(config, items):
    """A test this run cannot run is DESELECTED (B #129, 2026-11-26), with one 'deselected: ...' line each and a
    summary.json 'deselected' list: never hidden, and never a SETUP-FAIL of the default run (the rc summary, rc_tests.py
    summary --plan, makes it NOT-RUN if no session ran it):
    - needs_env: a switch this run's --env lacks;
    - needs_boot: a test boots with ONE boot (@pytest.mark.needs_boot(NAME), else DEFAULT_BOOT); a run with another
      --boot leaves it out (a boss boot is not the Kakariko boot the smoke tier and the rows assume);
    - needs_kit: a run without --kit-ls (the packaged kit's pair) leaves it out."""
    have, boot, kit = boot_env(config), config.getoption("boot"), config.getoption("kit_ls")
    packs = set(testpack.names_of(config.getoption("pack")))
    keep, drop = [], []
    for it in items:
        m = it.get_closest_marker("needs_boot")
        want = m.args[0] if m else DEFAULT_BOOT
        lack = [e for mk in it.iter_markers("needs_env") for e in mk.args if not env_has(have, e)]
        no_pack = sorted({n for mk in it.iter_markers("needs_pack") for n in mk.args} - packs)
        ms = it.get_closest_marker("needs_save")
        is_solo = it.get_closest_marker("needs_solo") is not None
        if is_solo != bool(config.getoption("solo")):
            config._bt_deselected.append({"test": it.nodeid, ("needs_solo" if is_solo else "needs_pair"): True,
                                          "needs_env": lack})
        elif want != boot:
            config._bt_deselected.append({"test": it.nodeid, "needs_boot": want, "needs_env": lack})
        elif ms and ms.args[0] != config.getoption("save"):
            config._bt_deselected.append({"test": it.nodeid, "needs_save": ms.args[0], "needs_env": lack})
        elif no_pack:
            config._bt_deselected.append({"test": it.nodeid, "needs_pack": no_pack, "needs_env": lack})
        elif lack:
            config._bt_deselected.append({"test": it.nodeid, "needs_env": lack})
        elif it.get_closest_marker("needs_kit") and not kit:
            config._bt_deselected.append({"test": it.nodeid, "needs_kit": True, "needs_env": []})
        else:
            keep.append(it)
            continue
        drop.append(it)
    if not drop:
        return
    tr = config.pluginmanager.get_plugin("terminalreporter")
    for d in config._bt_deselected[-len(drop):]:
        line = _deselect_line(d)
        tr.write_line(line) if tr else print(line)
    config.hook.pytest_deselected(items=drop)
    items[:] = keep


# The lane's boot (live.py start): the documented live.py start boot, scenarios/live-kakariko-child.A/B.txt (its own
# header: "boot for live.py start": child save, warp to Kakariko by the well, through the title; '#! noload' + its
# switches line). --no-load: the boot scripts take the title themselves (live.py start --no-load help; the same form
# as offline/desync-275-run.ps1:41-42). hookshot.py run needs --script-a (its own check: '--script-a (or --only B)').
DEFAULT_BOOT = "live-kakariko-child"
BOOT_A = os.path.join(AUTOTEST, "scenarios", DEFAULT_BOOT + ".A.txt")
BOOT_B = os.path.join(AUTOTEST, "scenarios", DEFAULT_BOOT + ".B.txt")
# Boots whose game A hosts through its own Multiplayer > Host (the A script's `menu host` step, LICHII_COOP_TEST_HOST,
# 127.0.0.1 only: hookshot/src/coop_host_menu.cpp:401-404) and whose B joins it on 127.0.0.1: live.py start
# --host-in-game, no --server (rows 292, 170; B #138: B joins on 127.0.0.1, the LAN-list path is test_lan251's).
HOST_IN_GAME_BOOTS = ("live-kakariko-host",)


def boot_paths(name):
    """--boot NAME: scenarios/NAME.A.txt and NAME.B.txt (both must exist; e.g. live-twinrova-room for a boss stage,
    where the bridge's warp answers not_in_event in free play: docs/playtest.md warp)."""
    if not re.fullmatch(r"[A-Za-z0-9_.-]+", name or ""):
        raise pytest.UsageError("--boot %r: a scenario name (scenarios/NAME.A.txt + NAME.B.txt)" % name)
    a, b = (os.path.join(AUTOTEST, "scenarios", "%s.%s.txt" % (name, x)) for x in ("A", "B"))
    for f in (a, b):
        if not os.path.isfile(f):
            raise pytest.UsageError("--boot %s: no %s" % (name, f))
    return a, b


def boot_place(name=DEFAULT_BOOT):
    """(scene, start) the boot puts both games at: its scripts' first `warp SCENE [start]` line (hookshot.py parse:
    'warp' takes a scene and an optional start; start None when the line has none). Both scripts must name the same
    scene (a boot with none: (None, None), any scene). The one source of a test's way back to the lane's boot place."""
    got = []
    for path in boot_paths(name):
        place = (None, None)
        with open(path, encoding="utf-8", errors="replace") as f:
            for ln in f:
                w = ln.split("#", 1)[0].split()
                if len(w) >= 2 and w[0] == "warp":
                    place = (w[1], w[2] if len(w) >= 3 else None)
                    break
        got.append(place)
    if got[0][0] != got[1][0]:
        raise pytest.UsageError("--boot %s: the A and B scripts warp to different scenes (%s / %s)"
                                % (name, got[0][0], got[1][0]))
    return got[1] if got[1][1] else got[0]


def boot_scene(name=DEFAULT_BOOT):
    """The scene the boot puts both games in (boot_place's scene). Pair.boot_ready proves each game is there, in play,
    with no event, before any test (NO REPEAT VOIDS, test-bridge-pilot-fa63e90f r1: B stayed in Graveyard_Child in an
    event)."""
    return boot_place(name)[0]


BOOT_READY_S = P.BOOT_READY_S   # the boot proof's own deadline (one value, pair.py: Pair.recover's relaunch uses it too)
RECOVER_S = P.RECOVER_BASE_S + 2 * P.RECOVER_WARP_S   # the recovery's ceiling: both games warped (Pair.recover)


def boot_identity(name=DEFAULT_BOOT):
    """What the boot itself brings, for the proof key (review-c123-7): each boot script's path (repo-relative), sha256
    and its '#! switches' header (hookshot.header_switches: the A script's go to both games, an --env of the same name
    wins; live-kakariko-child.A.txt turns LICHII_COOP_CHEATS=1 on). A different boot, or one without those switches,
    is a different identity."""
    import hookshot
    out = {}
    for x, path in zip(("A", "B"), boot_paths(name)):
        with open(path, "rb") as f:
            sha = hashlib.sha256(f.read()).hexdigest()
        out[x] = {"script": os.path.relpath(path, os.path.dirname(os.path.dirname(AUTOTEST))).replace(os.sep, "/"),
                  "sha256": sha, "switches": ["%s=%s" % kv for kv in hookshot.header_switches(path)]}
    return out


def _opt(config, name):
    """An option of this plugin, None where a caller's config has no such option (a test's small config)."""
    try:
        return config.getoption(name)
    except (KeyError, ValueError):
        return None


def boot_args(config, lane, server, session):
    """live.py start's arguments for this lane's boot (after 'start'): the ONE list lane_pair boots with and
    --lane-check-only proves (live.py start --dry-run = hookshot.py run's own parser + script parse)."""
    boot = config.getoption("boot")
    a, b = boot_paths(boot)
    if _opt(config, "solo"):         # (solo.py: game A alone, no --server, so no LICHII_COOP_SERVER: hookshot.py run)
        args = ["--session", session, "--lane", str(lane), "--only", solo.GAME, "--playtest", "--boot-a", a, "--no-load"]
    else:
        host = ["--host-in-game"] if boot in HOST_IN_GAME_BOOTS else ["--server", server]
        args = ["--session", session, "--lane", str(lane), "--playtest"] + host + ["--boot-a", a, "--boot-b", b,
                                                                                  "--no-load"]
    for e in boot_env(config):
        args += ["--env", e]
    kit_ls = _opt(config, "kit_ls")
    if kit_ls:   # (live.py start --lane N boots lanes.py's laneN folders unless --game-a/-b name others: live.py resolve)
        args += ["--game-a", game_a_folder(config, lane)]
    if kit_ls or nocs_wanted(config):   # (live.py resolve: --game-b wins over the lane's B with --lane; ONE --game-b)
        args += ["--game-b", game_b_folder(config, lane)]
    return args + ["--max-minutes", str(config.getoption("session_minutes")), "--idle-minutes", "15"]


NOCS_ENV = "B:COOP_TEST_NO_CHARACTER_SELECT=1"   # (tools/autotest/ingame/no_cs.py ENV, the tests' one switch)


def nocs_wanted(config):
    """Game B boots from lane<N>-B-nocs (lanes.py nocs: no Character Select) when the run's --env gives NOCS_ENV."""
    return env_has(boot_env(config), NOCS_ENV)


def _kit_ls(config):
    """The ls folder this run's lane games live in: --kit-ls, else lanes.py's kit_root()/ls (what P.lane_check reads)."""
    import lanes as L
    return _opt(config, "kit_ls") or os.path.join(L.kit_root(), "ls")


def game_a_folder(config, lane):
    """Game A's folder for this lane: <kit ls>/lane<N>-A, the folder boot_args boots and P.lane_check proves."""
    return os.path.join(_kit_ls(config), "lane%d-A" % lane)


def game_b_folder(config, lane):
    """Game B's folder for this lane: <kit ls>/lane<N>-B, lane<N>-B-nocs with NOCS_ENV = the folder
    P.lane_check(kit_ls, lane, nocs) proves (pair.py NOCS)."""
    return os.path.join(_kit_ls(config), "lane%d-B%s" % (lane, P.NOCS if nocs_wanted(config) else ""))


def _real_lane_info(config, lane):
    """A real lane's setup proof before any boot: lane-server.txt twin (P.lane_check) + the module commit. With
    NOCS_ENV game B is lane<N>-B-nocs (P.nocs_check: lane B's module, commit and server, no Character Select code)."""
    import lanes as L
    kit_ls = config.getoption("kit_ls") or os.path.join(L.kit_root(), "ls")
    try:
        info = P.lane_check(kit_ls, lane, nocs=nocs_wanted(config))
    except P.SetupFail as e:
        if nocs_wanted(config) and not os.path.isfile(os.path.join(game_b_folder(config, lane), L.SERVER_TXT)):
            raise P.SetupFail("%s (make it first: lanes.py nocs --lane %d)" % (e, lane))
        raise
    config._bt_game_b[str(lane)] = {"folder": os.path.basename(info["game_b"]), "exefs": info.get("game_b_exefs", "")}
    want = config.getoption("expect_commit")
    if not want:
        raise P.SetupFail("--expect-commit is required on a real lane (worker-rules SETUP PROOF: the right module sha)")
    if not info["commit"].startswith(want):
        raise P.SetupFail("lane%d runs commit %s, not %s" % (lane, info["commit"], want))
    return info


def _lane_check_only(config, items, bad=()):
    lanes = [int(x) for x in str(config.getoption("lanes")).split(",") if x.strip()]
    res = {"collected": len(items), "smoke": sum(1 for it in items if it.get_closest_marker("smoke")),
           "look": sum(1 for it in items if it.get_closest_marker("look")), "lanes": {}, "source": list(bad)}
    for lane in lanes:
        try:
            if config.getoption("fake"):
                info = {"fake": True}
            else:
                info = _real_lane_info(config, lane)
                session = os.path.join(_out_dir(config, lane), "session")
                dry = _live(["start"] + boot_args(config, lane, info["server"], session) + ["--dry-run"], timeout=120)
                if not dry.get("ok"):
                    raise P.SetupFail("lane%d boot command: %s" % (lane, dry.get("error")))
                info = dict(info, boot="live.py start --dry-run OK")
            res["lanes"][str(lane)] = dict(info, ok=True)
        except P.SetupFail as e:
            res["lanes"][str(lane)] = {"ok": False, "why": str(e)}
    # (the items left after -k / -m, not config._bt_stale = every collected file's hits: a deselected test's stale path
    # must not SETUP-FAIL a chk whose run never sets it up; items of one file share one hits list, so once per list)
    lists = {id(h): h for h in (getattr(it, "_bt_stale", None) for it in items) if h}
    res["stale"] = [stale_paths.line_of(h) for hits in lists.values() for h in hits]
    res["ok"] = bool(lanes) and bool(items) and not bad and all(v["ok"] for v in res["lanes"].values()) and not res["stale"]
    out = config.getoption("out") or os.path.join(os.getcwd(), "ingame-out")
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "setup.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    tr = config.pluginmanager.get_plugin("terminalreporter")
    say = tr.write_line if tr else print
    for lane, v in res["lanes"].items():
        for x, left in sorted((v.get("lane_files") or {}).items()):   # (the boot puts them back: lane_files.py)
            say("lane%s-%s lane files the boot puts back: %s" % (lane, x, "; ".join(left) if left else "none"))
        say("lane%s %s %s" % (lane, "SETUP-OK" if v["ok"] else "SETUP-FAIL",
                              ("commit %s dll %s" % (v.get("commit"), (v.get("dll_sha256") or "")[:16])) if v["ok"]
                              and not v.get("fake") else v.get("why", "fake")))
    for b in bad:
        say("SETUP-FAIL source: " + b)
    for why in res["stale"]:
        say("SETUP-FAIL %s" % why)
    say("tests collected %d (smoke %d, look %d); RESULT: %s" % (res["collected"], res["smoke"], res["look"],
                                                               "SETUP-ONLY OK" if res["ok"] else "SETUP-FAIL"))
    config._bt_setup = res
    config.hook.pytest_deselected(items=list(items))
    items[:] = []


# -- the lane: one boot for every test this process runs -------------------------------------------------------
def _lane_for(config):
    lanes = [int(x) for x in str(config.getoption("lanes")).split(",") if x.strip()]
    wid = getattr(config, "workerinput", {}).get("workerid", "gw0")
    n = int(wid[2:]) if wid.startswith("gw") else 0
    if n >= len(lanes):
        raise P.SetupFail("xdist worker %s has no lane (--lanes %s): give one lane per worker" % (wid, config.getoption("lanes")))
    return lanes[n]


def _out_dir(config, lane):
    out = config.getoption("out") or os.path.join(os.getcwd(), "ingame-out")
    d = os.path.join(out, "lane%d" % lane)
    os.makedirs(d, exist_ok=True)
    return d


def last_json(text):
    """The last JSON object in `text` (live.py's answer comes last; a live.py without 3383fb731+'s stdout fix also
    printed the runner's boot lines before it on stdout, sometimes on the same line as the '{': C #132 11:05,
    party-hud-bridge-fa63e90f 'scenario played { "ok": true ...'). The object must run to the end of the text
    (trailing white space only). None if there is none."""
    dec = json.JSONDecoder()
    i = text.rfind("{")
    while i >= 0:
        try:
            v, end = dec.raw_decode(text, i)
        except ValueError:
            v, end = None, -1
        if isinstance(v, dict) and not text[end:].strip():
            return v
        i = text.rfind("{", 0, i)
    return None


def _live(args, timeout):
    """tools/autotest/live.py as its own process: its answer is the JSON object its stdout ends with."""
    cmd = [sys.executable, "-I", os.path.join(AUTOTEST, "live.py")] + args
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    v = last_json(p.stdout or "")
    if v is not None:
        return v
    return {"ok": False, "error": "live.py %s: exit %s, no JSON answer: %s" % (
        args[0], p.returncode, " ".join((p.stderr or p.stdout or "").split())[-600:])}


def _pack_in(config, lane, folders, out, romfs):
    """A test pack left by a run that died is undone first (always, --pack or not: the lane must be as it was);
    then this run's --pack files go into both games. config._bt_pack = {name: {rel: sha256}} (summary identity)."""
    err = lambda m: print(m, file=sys.stderr, flush=True)
    for f in folders:
        testpack.undo(f, say=err)
        testsave.undo(f, say=err)
    if config.getoption("save"):
        config._bt_save = {"name": config.getoption("save"),
                           "sha256": testsave.put_in(folders, config.getoption("save"),
                                                     testsave.load(config.getoption("save")), say=err)}
    names = testpack.names_of(config.getoption("pack"))
    if not names:
        return
    import kit_pair
    import lanes as L
    nup = config.getoption("pack_game") or kit_pair.find_game_file(L.kit_root())
    ctx = testpack.Ctx(tools=os.path.dirname(AUTOTEST), romfs=romfs, game_nup=nup, lane=lane,
                       say=lambda m: print("lane%d %s" % (lane, m), file=sys.stderr, flush=True))
    made = testpack.make(names, out, ctx)
    config._bt_pack = testpack.put_in(folders, made, say=ctx.say)


def _pack_out(config, folders):
    """This run's pack out of each game; a failure is noted in the summary (pack_out_errors), never raised (a
    finally must not hide the test's own error)."""
    errs = []
    for f in folders:
        try:
            testpack.undo(f, say=lambda m: print(m, file=sys.stderr, flush=True))
        except (testpack.PackError, OSError) as e:
            errs.append(str(e))
        try:
            testsave.undo(f, say=lambda m: print(m, file=sys.stderr, flush=True))
        except (testsave.SaveProfileError, OSError) as e:
            errs.append(str(e))
    if errs:
        config._bt_pack_out = errs


def _stop_own_session(session, began):
    """live.py stop of the session lane_pair's start wrote; None when there is none of this run (the start was refused
    before it wrote session.json: no game, no watchdog, no lock). A failed stop is the answer, never an exception
    (the finally that calls it must not hide the test's own error)."""
    try:
        with open(os.path.join(session, "session.json"), encoding="utf-8") as f:
            started = float((json.load(f) or {}).get("started") or 0)
    except (OSError, ValueError, TypeError, AttributeError):
        return None
    if started < began - 1:       # (an earlier run's session in the same --out: not ours)
        return None
    try:
        return _live(["stop", "--session", session], timeout=180)
    except Exception as e:        # (e.g. subprocess.TimeoutExpired)
        return {"ok": False, "error": "live.py stop: %s" % e}


CRASH_LINE = "CRASH: exception"   # the crash line a game's module log gets (review-c123-7: not any 'CRASH' mention)


def _crash_why(session):
    """'; A: CRASH: ...' for each game of the session that crashed: the first 'CRASH: exception' line of its module
    log (session.json's games.X.log), or else a crash report the game wrote since the session started
    (<its folder>/bug-reports/pending/crash-*.txt newer than session.json's 'started'; pganon-cct-287-3 10:23: a game
    can crash with no module line). A failed boot with either is a GameCrash (FAIL), not a SETUP-FAIL."""
    try:
        with open(os.path.join(session, "session.json"), encoding="utf-8") as f:
            s = json.load(f)
    except (OSError, ValueError):
        return ""
    games, since = s.get("games") or {}, float(s.get("started") or 0)
    out = []
    for x in sorted(games):
        g = games[x] or {}
        try:
            with open(g.get("log"), encoding="utf-8", errors="replace") as f:
                line = next((ln.strip() for ln in f if CRASH_LINE in ln), None)
        except (OSError, TypeError):
            line = None
        if not line and g.get("folder"):
            pend = os.path.join(g["folder"], "bug-reports", "pending")
            try:
                new = sorted(n for n in os.listdir(pend) if re.fullmatch(r"crash-[^/]*\.txt", n)
                             and os.path.getmtime(os.path.join(pend, n)) >= since)
            except OSError:
                new = []
            if new:
                line = "crash report %s" % os.path.join(pend, new[0])
        if line:
            out.append("%s: %s" % (x, line[:300]))
    return ("; " + "; ".join(out)) if out else ""


# -- the queue's memory stop (B #141 17:5x, STOP-file contract with the queue runner) ---------------------------------
# songs-frogs-175889ac (17:50): memwatch wrote STOP-OFFLINE-QUEUE (free commit 1.9 GB), B #141 closed the lane-2 games,
# and at 17:51 this run's pytest booted the pair AGAIN in the same session folder (its steps.txt: a second 'live.py
# start' at 17:51:17): free commit 2.1 GB again. The contract both sides follow:
#   - the file is coord-multiplayer/STOP-OFFLINE-QUEUE (tools/offline-queue.ps1:29); a MEMORY stop is one whose first
#     line has 'memwatch' or 'free commit' (offline-queue.ps1:207-208, the queue's pause test); any other STOP is the
#     runner's own exit and lets a running job end, as before.
#   - on a memory stop a running pytest run boots nothing more: the next test (and every one after it) is not started,
#     the first gets SETUP-FAIL 'memwatch-stop: <the STOP line>', the rest NOT-RUN, and the lane's session is stopped
#     at once (live.py stop: the games closed, the lock let go). The runner ends the job's process tree (its side).
#   - a lane's games that are gone without a crash (closed from outside) end the run the same way ('games-closed').
#   - one lane boot per pytest run: a second live.py start is refused (SETUP-FAIL), whatever asked for it.
STOP_NAME = "STOP-OFFLINE-QUEUE"
MEM_STOP = re.compile(r"memwatch|free commit", re.I)   # (PowerShell -match ignores case too: review-c123-13 18:03)


def stop_file():
    """coord-multiplayer/STOP-OFFLINE-QUEUE beside the kit root (lanes.kit_root(): OOT REMAKE/coop-kit); BT_STOP_FILE
    names another (selftests)."""
    if os.environ.get("BT_STOP_FILE"):
        return os.environ["BT_STOP_FILE"]
    import lanes as L
    return os.path.join(os.path.dirname(L.kit_root()), "coord-multiplayer", STOP_NAME)


def memwatch_stop():
    """'memwatch-stop: <first line>' while a MEMORY stop file is there, else None (no file, or another stop)."""
    try:
        with open(stop_file(), encoding="utf-8", errors="replace") as f:
            first = f.readline().strip()
    except OSError:
        return None
    return ("memwatch-stop: %s" % first[:200]) if MEM_STOP.search(first) else None


def games_closed(session, alive=None):
    """'games-closed: ...' when a game of the lane's live.py session is no longer running and did not crash (closed
    from outside: B #141 17:50), else None. A crash is left to the crash handling (GameCrash: FAIL)."""
    if not session:
        return None
    import live
    alive = alive or live.lanes.hs.pid_alive
    try:
        pids = live.game_pids(session)[0]
    except Exception:            # noqa: BLE001 (no pids.json: nothing known, nothing judged)
        return None
    gone = [x for x, pid in sorted(pids.items()) if pid and not alive(pid)]
    if not gone or _crash_why(session):
        return None
    return "games-closed: game %s (pid %s) ended with no crash: closed from outside" % (
        ", ".join(gone), ", ".join(str(pids[x]) for x in gone))


def _void_why(config, kind, test):
    """(result, why) for a FAIL / SETUP-FAIL of this lane's session that a GPU reset caused, else None (B #161 guards:
    only those two results, only with the driver event AND the game's DEVICE_LOST right after it; see gpu_reset.py):
    ("VOID", 'VOID gpu-reset: ...') the first time, ("FAIL", 'gpu-reset twice: maybe ours ...') when this test on this
    commit was VOID gpu-reset in an earlier run (the job's rerun)."""
    if kind not in ("FAIL", "SETUP-FAIL"):
        return None
    session = getattr(config, "_bt_session", None) or getattr(config, "_bt_boot_session", None)
    try:
        why = gpu_reset.judge(session, time.time())
        if not why:
            return None
        old = gpu_reset.second_reset(test, config.getoption("expect_commit"), getattr(config, "_bt_started", None), why)
    except Exception:            # noqa: BLE001 (the check itself failing never hides the result: it stays as it was)
        return None
    if old:
        return "FAIL", "gpu-reset twice: maybe ours (first VOID %s) | %s" % (old.get("when"), why)
    return "VOID", why


def _stop_why(config):
    return memwatch_stop() or games_closed(getattr(config, "_bt_session", None))


def _solo_proof(pair, lane):
    """The SOLO boot's setup proof: game A only, and its module log says co-op idle (solo.IDLE, no session line)."""
    try:
        solo.prove(pair)
    except AssertionError as e:
        raise P.SetupFail("lane%d solo: %s" % (lane, e))


@pytest.fixture(scope="session")
def lane_pair(request):
    config = request.config
    lane = _lane_for(config)
    out = _out_dir(config, lane)
    refs = os.path.join(HERE, "refs")
    _one_boot(config, lane)                     # (a memory stop or a second boot: SETUP-FAIL, nothing started)
    if config.getoption("fake"):
        folders = [os.path.join(out, "fake", "lane%d-%s" % (lane, x)) for x in ("A", "B")]   # (FakeLane's folders)
        if os.environ.get("BT_FAKE_PACK_DIR"):    # (selftest: the fake games have a co-op pack to put files into)
            for f in folders:
                if not os.path.exists(os.path.join(f, testpack.MANIFEST)):
                    shutil.copytree(os.environ["BT_FAKE_PACK_DIR"], os.path.join(f, testpack.PACK_REL),
                                    dirs_exist_ok=True)
        if os.environ.get("BT_FAKE_SAVE_DIR"):    # (selftest: the fake games have a save baseline)
            for f in folders:
                if not os.path.exists(os.path.join(f, testsave.MANIFEST)):
                    shutil.copytree(os.environ["BT_FAKE_SAVE_DIR"], os.path.join(f, testsave.BASE), dirs_exist_ok=True)
        try:
            _pack_in(config, lane, folders, out, romfs="")
        except (testpack.PackError, testsave.SaveProfileError, OSError) as e:   # (OSError: review-c123-9 nit a)
            _pack_out(config, folders)
            raise P.SetupFail("lane%d pack/save: %s" % (lane, e))
        if os.environ.get("BT_FAKE_BOOT_CRASH"):        # (selftest: a game crashed in the boot's save load)
            if os.environ.get("BT_FAKE_BOOT_LOG"):      # (selftest: one line per boot tried)
                with open(os.environ["BT_FAKE_BOOT_LOG"], "a", encoding="utf-8") as f:
                    f.write("boot\n")
            raise GameCrash("lane%d boot: game A ended; A: %s" % (lane, os.environ["BT_FAKE_BOOT_CRASH"]))
        import fakegame
        lanefake = fakegame.FakeLane(out, env=boot_env(config),     # (fakes/*.py hooks see the boot's switches)
                                     fakes_dir=os.environ.get("BT_FAKE_FAKES_DIR") or fakegame.FAKES,
                                     solo_log=(os.environ.get("BT_FAKE_SOLO_LOG") or solo.IDLE)
                                     if config.getoption("solo") else None,
                                     boot=config.getoption("boot"))   # (and its name: game.boot)
        games = lanefake.games()
        if config.getoption("solo"):     # (the fake A logs what the real module logs with no server: solo.IDLE)
            games = {solo.GAME: games[solo.GAME]}
        # (--fake never reads the repo refs: fake shots are not game shots, so a real ref the repo adds would turn a
        #  fake selftest red (B #166, CI 46093151892 party-hud). BT_FAKE_REFS if set, else an empty dir: NO-REF.)
        #  (BT_FAKE_REFS is never created here: selftests copytree candidates into it after a NO-REF run; CI 46106069466)
        fake_refs = os.environ.get("BT_FAKE_REFS")
        if not fake_refs:
            fake_refs = os.path.join(out, "fake", "no-refs")
            os.makedirs(fake_refs, exist_ok=True)
        pair = P.Pair(games, out_dir=out, refs_dir=fake_refs)
        pair.lane, pair.info = lane, {"fake": True}
        pair.window_shooter = _fake_window_shooter(lanefake)
        pair.has_switch = boot_switch_check(config)
        try:
            _module_proof(pair, lane)
            if config.getoption("solo"):
                _solo_proof(pair, lane)
            _boot_proof(config, pair, lane)   # (solo too: game A in play in the boot's scene; Pair helpers read pair.c)
            yield pair
        finally:
            pair.close()
            lanefake.close()
            config._bt_lane_closed = True
            _pack_out(config, folders)
        return
    t0 = time.monotonic()
    info = _real_lane_info(config, lane)                    # (SetupFail: every test of this lane is SETUP-FAIL)
    session = os.path.join(out, "session")
    began = time.time()
    game_a = game_a_folder(config, lane)                    # (the folders this lane boots: --kit-ls's, not its parent's)
    folders = [game_a, info.get("game_b") or game_b_folder(config, lane)]   # (lane<N>-B-nocs with NOCS_ENV: the pack goes where B boots)
    if config.getoption("solo"):
        folders = folders[:1]                                 # (--solo: game A only; B is not touched)
        if os.environ.get("LICHII_COOP_SERVER"):
            raise P.SetupFail("--solo: this run's environment has LICHII_COOP_SERVER=%s (game A would join it)"
                              % os.environ["LICHII_COOP_SERVER"])
    import memsample
    mem = memsample.Sampler(session, out).start()           # (each game's commit from the boot start: C #134)
    try:
        try:                                    # (after lane_check, before the boot: test-bridge-c127-3 11:18)
            _pack_in(config, lane, folders, out, romfs=os.path.join(game_a, "romfs"))
        except (testpack.PackError, testsave.SaveProfileError, OSError) as e:   # (OSError: review-c123-9 nit a)
            raise P.SetupFail("lane%d pack/save: %s" % (lane, e))
        config._bt_boot_session = session       # (gpu_reset: a driver reset during the boot is judged on this session)
        started = _live(["start"] + boot_args(config, lane, info["server"], session), timeout=1200)
        if not started.get("ok"):
            crash = _crash_why(session)
            why = "lane%d boot: %s%s" % (lane, started.get("error") or started.get("boot"), crash)
            raise GameCrash(why) if crash else P.SetupFail(why)
        config._bt_session = session            # (games_closed watches its pids from here on)
        put_back = _lane_files_proof(session, folders, lane)
        pair = P.Pair(P.read_session(session), out_dir=out, refs_dir=refs)
        pair.lane, pair.info, pair.session = lane, dict(info, boot_s=round(time.monotonic() - t0, 1)), session
        pair.info["lane_files"] = put_back
        pair.live = _live                       # (Pair.rejoin: live.py quit + relaunch in this session)
        pair.boot = dict(zip(("A", "B"), boot_paths(config.getoption("boot"))))   # (rejoin: the lane's own boot)
        if config.getoption("boot") in HOST_IN_GAME_BOOTS:
            # (A hosts the session itself: relaunching A ends B's session, and boot_ready alone would not see it;
            # review-c123-15 22:37. The recovery never relaunches A here: a stuck A loses the lane)
            pair.no_relaunch = {"A": "A hosts the session in game (boot %s): its relaunch would end B's session"
                                     % config.getoption("boot")}
        pair.window_shooter = windowshot.Shooter(session)   # (screen-shot.ps1 on the session's game pids)
        pair.has_switch = boot_switch_check(config)          # (Pair.ocarina_out: the probe switch on this boot)
        _module_proof(pair, lane)               # (before any bridge call: a game with no module refuses the connection)
        for x in pair.c:                        # (a solo pair: A only)
            h = pair.c[x].hello()
            if not h.get("control"):
                raise P.SetupFail("lane%d %s: the bridge has no Longshot control (HOS_CONTROL)" % (lane, x))
        if config.getoption("solo"):
            _solo_proof(pair, lane)                 # (--solo: game A only, co-op idle)
        _boot_proof(config, pair, lane)             # (inside the try; solo too: A in play in the boot's scene)
        yield pair
        pair.close()
    finally:
        # EVERY way out stops the session this run started: a refused or misread start, a boot that did not play, a
        # crash, a hello without control, a live.py start timeout, the tests' end (C #133 11:2x: party-hud-bridge-
        # fa63e90f's 11:05 SETUP-FAIL raised before this try, both lane-2 games stayed up, 47 GB commit, lane lock
        # gone: the queue stopped). Only a session this start wrote (session.json 'started' >= began): an older
        # session's pids.json could name pids that are another program's by now.
        config._bt_lane_closed = _stop_own_session(session, began)
        _pack_out(config, folders)              # (after the games are closed: they hold the pack's files open)
        config._bt_commit = dict(getattr(config, "_bt_commit", None) or {}, **{"lane%d" % lane: mem.stop()})


def _lane_files_proof(session, folders, lane):
    """The boot put each game's co-op files back (steps.txt 'X: lane files: ...', hookshot.py restore_lane_files, as
    'X: save baseline restored'), and no kept difficulty is there after it (pair.kept_difficulty: the module reads it
    once at start); else SetupFail 'lane N boot: ...'. Returns {X: the line}. gate-tunic-309d7180 (0.12.0): lane1-A's
    look leftovers in coop-options.ini; harness-kept-difficulty 9aef275d7: a kept coop-difficulty.ini."""
    try:
        with open(os.path.join(session, "steps.txt"), encoding="utf-8", errors="replace") as f:
            steps = f.read().splitlines()
    except OSError as e:
        raise P.SetupFail("lane%d boot: no steps.txt (%s)" % (lane, e))
    got = {}
    for x, folder in zip(("A", "B"), folders):
        line = next((ln.split(" ", 1)[1] for ln in reversed(steps) if (" %s: lane files: " % x) in " " + ln), None)
        if line is None or " lane files: KEPT" in " " + line:
            raise P.SetupFail("lane%d boot: %s's co-op files were not put back (no '%s: lane files:' line in steps.txt: "
                              "a harness before lane_files.py, or --no-restore)" % (lane, x, x))
        try:
            P.kept_difficulty(folder)
        except P.SetupFail as e:
            raise P.SetupFail("lane%d boot: %s" % (lane, e)) from e
        got[x] = line
    return got


def _module_proof(pair, lane):
    """Each game's module started (Pair.module_started), else SetupFail 'lane N boot: X: the module never started': every
    test of the lane is SETUP-FAIL boot at once (B #137 14:57, party-hud-bridge-85e3b255: ConnectionRefusedError 336 s in)."""
    try:
        pair.module_started()
    except P.SetupFail as e:
        raise P.SetupFail("lane%d boot: %s" % (lane, e)) from e


def _one_boot(config, lane):
    """The lane's boot may start: no memory stop (memwatch_stop) and no boot before it in this run (songs-frogs-175889ac
    booted the pair a second time after its games were closed from outside); else SetupFail, nothing started."""
    why = memwatch_stop()
    if why:
        raise P.SetupFail("lane%d %s (no boot)" % (lane, why))
    if getattr(config, "_bt_booted", False):
        raise P.SetupFail("lane%d: no second boot in one run (this run's first boot's games are gone: closed from "
                          "outside or by a stop)" % lane)
    config._bt_booted = True


def _boot_proof(config, pair, lane):
    """Both games in play, no event, in the boot's scene (Pair.boot_ready), else SetupFail 'lane N boot: ...': every
    test of the lane is SETUP-FAIL boot. Its notes (a game warped there) go into pair.info['boot_proof']."""
    pair.begin(BOOT_READY_S)
    pair.boot_scene = boot_scene(config.getoption("boot"))   # (every test's start place: Pair.need_boot_place)
    try:
        pair.boot_ready(pair.boot_scene)
    except P.SetupFail as e:
        raise P.SetupFail("lane%d %s" % (lane, e)) from e
    pair.info = dict(pair.info, boot_proof="; ".join(pair.notes) or "both in play, no event, in the boot scene")
    # (in summary.json 'boot_proof' too: its waits, e.g. 'A: in play with its play UI down: waited N frames', were
    # nowhere a run's reader could see them; pause-press-0121, gate-pause-309d7180)
    config._bt_boot_proof = dict(getattr(config, "_bt_boot_proof", None) or {},
                                 **{"lane%d" % lane: pair.info["boot_proof"]})


BASE_ENV = ["LICHII_COOP_PUPPET=1", "LICHII_COOP_TEST_TO_TITLE=1"]   # every boot (lane_pair's live.py start)


ENV_RX = re.compile(r"^(?:[AB]:)?[A-Za-z_][A-Za-z0-9_]*=[^\r\n]*$")


def boot_env(config):
    """The boot's game switches: BASE_ENV + --env, each NAME=VALUE or A:/B:NAME=VALUE (live.py start --env's form)."""
    out = list(BASE_ENV)
    for e in config.getoption("env") or []:
        if not ENV_RX.match(e.strip()):
            raise pytest.UsageError("--env %r is not NAME=VALUE, A:NAME=VALUE or B:NAME=VALUE" % e)
        out.append(e.strip())
    return out


def boot_switch_check(config):
    """want -> bool for Pair.has_switch: the boot's switches as the games get them, its A script's '#! switches'
    header (hookshot.header_switches: they go to both games) then boot_env (an --env of the same name wins, later)."""
    have = list(boot_identity(config.getoption("boot"))["A"]["switches"]) + boot_env(config)
    return lambda want: env_has(have, want)


def env_has(have, want):
    """Does the boot's env give `want`? 'X=1' needs X=1 on both games ('X=1', or both 'A:X=1' and 'B:X=1');
    'A:X=1' needs it on A ('A:X=1' or 'X=1'). The last setting of a name on a game wins, as in live.py's argv."""
    def per_game(g):
        d = {}
        for e in have:
            tag, _, kv = e.partition(":") if re.match(r"^[AB]:", e) else ("", "", e)
            if tag in ("", g):
                k, _, v = kv.partition("=")
                d[k] = v
        return d
    tag, _, kv = want.partition(":") if re.match(r"^[AB]:", want) else ("", "", want)
    k, _, v = kv.partition("=")
    return all(per_game(g).get(k) == v for g in ([tag] if tag else ["A", "B"]))


@pytest.fixture
def pair(request, lane_pair):
    lost = getattr(request.config, "_bt_lane_lost", None)
    if lost:
        # (the recovery and its one relaunch failed after an earlier test: no doomed recovery per test, crawl-337-11)
        raise P.SetupFail("lane lost after %s" % lost)
    have = boot_env(request.config)
    for m in request.node.iter_markers("needs_env"):
        lack = [e for e in m.args if not env_has(have, e)]
        if lack:
            raise P.SetupFail("this boot lacks the switch(es) %s (run it with --env %s)" % (", ".join(lack), lack[0]))
    if getattr(request.config, "_bt_dirty", False):
        # (the test before did not pass, or left play on purpose: the lane's recovery first, as its own set-up)
        # (on state, bounded per game it warps: Pair.recover; was setup(limit=30 s), and two warps measure 27-31 s)
        # (its bound covers the one relaunch of a stuck game, P.Pair.RECOVER_RELAUNCH_S; the stepped part keeps its own)
        lane_pair.begin(P.Pair.RECOVER_RELAUNCH_S + 5)
        try:
            lane_pair.recover(boot_scene(request.config.getoption("boot")), max_frames=P.READY_FRAMES * 2)
        except P.SetupFail as e:
            # (its notes go on this test either way: they were dropped on a failed recovery, tb-pilot-f9f3b9c2 'notes: []')
            request.node.user_properties.append(("notes", list(lane_pair.notes)))
            if isinstance(e, P.LaneLost):
                request.config._bt_lane_lost = "%s: %s" % (request.node.nodeid.split("::")[-1], e)
            raise P.SetupFail("recovery after the test before: %s" % e) from e
        request.config._bt_dirty = False
        request.node.user_properties.append(("recovery", list(lane_pair.notes)))
    m = request.node.get_closest_marker("budget")
    lane_pair.begin(m.args[0] if m else DEFAULT_BUDGET)
    if getattr(lane_pair, "session", None):
        import live
        live.touch(lane_pair.session)          # (the session's watchdog counts it as a tester's command)
    yield lane_pair
    if not getattr(request.config, "_bt_dirty", False):
        # (a test that PASSED but left a game away from the boot's place, e.g. no put-back after a warp: the next
        # test starts with the recovery instead of running in the wrong map; row 285, B #136 14:38. Named here, on
        # the test that left it, so its owner sees the missing put-back)
        away = lane_pair.away_from_boot()
        if away:
            request.config._bt_dirty = True
            lane_pair.notes.append("left the boot's place (the next test recovers first): %s" % "; ".join(away))
    request.node.user_properties.append(("shots", list(lane_pair.shots)))
    request.node.user_properties.append(("notes", list(lane_pair.notes)))
    request.node.user_properties.append(("soft", list(getattr(lane_pair, "soft", None) or [])))
    missing = lane_pair.no_ref()
    if missing:
        raise NoRef("NO-REF: no stored reference for %s (candidates under new/)" % ", ".join(missing))


# -- results ---------------------------------------------------------------------------------------------------
def _kind(reports):
    """One run's result from its setup / call / teardown reports."""
    kind = lambda r: getattr(r, "bt_kind", None)      # (pytest_runtest_makereport: the exception's type)
    for r in reports:
        if r.when == "setup" and r.failed:
            return "FAIL" if kind(r) == "crash" else "SETUP-FAIL"
        if r.when == "setup" and r.skipped:
            return "SKIP"
    for r in reports:
        if r.when == "call" and r.failed:
            return {"setup": "SETUP-FAIL", "noref": "NO-REF"}.get(kind(r), "FAIL")
        if r.when == "call" and r.skipped:
            return "SKIP"
    for r in reports:
        if r.when == "teardown" and r.failed and kind(r) == "noref":
            return "NO-REF"
    if any(r.failed for r in reports):
        return "FAIL"
    return "PASS"


def _past_deadline(config):
    n = config.getoption("deadline_min")
    return n is not None and time.time() - config._bt_started >= n * 60


def _not_run(item, why):
    """A NOT-RUN row for an item that never started (its own report, so xdist's controller gets it too)."""
    from _pytest.reports import TestReport
    rep = TestReport(item.nodeid, item.location, {}, "skipped", (str(item.path), 0, why), "teardown",
                     user_properties=[("result", "NOT-RUN"), ("seconds", 0), ("why", why)])
    item.ihook.pytest_runtest_logreport(report=rep)


def _stop_run(item, why):
    """A memory stop or the lane's games closed from outside (_stop_why): the first test not started is SETUP-FAIL
    `why`, every one after it NOT-RUN, and the session's fixtures are torn down at once (lane_pair -> live.py stop:
    the games closed, the lock let go) so nothing is booted again."""
    config = item.config
    first = not getattr(config, "_bt_stopped", None)
    item.ihook.pytest_runtest_logstart(nodeid=item.nodeid, location=item.location)
    if first:
        from _pytest.reports import TestReport
        void = _void_why(config, "SETUP-FAIL", item.nodeid)
        result, row_why = (void[0], "%s | was SETUP-FAIL: %s" % (void[1], why)) if void else ("SETUP-FAIL", why)
        rep = TestReport(item.nodeid, item.location, {}, "failed", row_why, "teardown",
                         user_properties=[("result", result), ("seconds", 0), ("why", row_why)])
        item.ihook.pytest_runtest_logreport(report=rep)
        config._bt_stopped = why
        item.session._setupstate.teardown_exact(None)
    else:
        _not_run(item, "NOT-RUN: %s" % config._bt_stopped)
    item.ihook.pytest_runtest_logfinish(nodeid=item.nodeid, location=item.location)
    return True


def _stop_at_deadline(item):
    """Past --deadline-min: this item is NOT-RUN (and so is each one after it, as pytest offers it: under xdist a worker
    sees only its own share). The first time, the session's fixtures are torn down at once (the lane's games: lane_pair
    -> live.py stop: each game asked to quit through its bridge, killed only if still up after the wait, the lock let
    go), so the games are closed before pytest_sessionfinish writes the summary."""
    config = item.config
    why = "NOT-RUN: --deadline-min %g passed before it started" % config.getoption("deadline_min")
    item.ihook.pytest_runtest_logstart(nodeid=item.nodeid, location=item.location)
    _not_run(item, why)
    item.ihook.pytest_runtest_logfinish(nodeid=item.nodeid, location=item.location)
    if not getattr(config, "_bt_stopped", None):
        config._bt_stopped = why
        item.session._setupstate.teardown_exact(None)
    return True


@pytest.hookimpl(tryfirst=True)
def pytest_runtest_protocol(item, nextitem):
    if _past_deadline(item.config):
        return _stop_at_deadline(item)
    stop = getattr(item.config, "_bt_stopped", None)
    stop = stop if stop and stop.startswith(("memwatch-stop", "games-closed")) else _stop_why(item.config)
    if stop:
        return _stop_run(item, stop)
    item.ihook.pytest_runtest_logstart(nodeid=item.nodeid, location=item.location)
    t0 = time.monotonic()
    reports = runtestprotocol(item, nextitem=nextitem, log=False)
    kind, first = _kind(reports), None
    void = _void_why(item.config, kind, item.nodeid)      # (a GPU reset: no rerun, the lane's games are gone)
    # a FAIL reruns once, but never one from set-up (the lane's boot: a GameCrash): that would boot the lane again
    in_setup = any(r.when == "setup" and r.failed for r in reports)
    if kind == "FAIL" and not void and not in_setup and not item.config.getoption("no_rerun") and not _past_deadline(item.config):
        first = reports
        again = runtestprotocol(item, nextitem=nextitem, log=False)
        rerun = _kind(again)
        kind = "FLAKY" if rerun == "PASS" else "FAIL"
        reports = first      # (ALWAYS the first run's failure: review-rows-c130 11:10, a FAIL-then-SKIP kept the
        #                      SKIP's empty why; the rerun's own result goes into the row as 'rerun')
        def _why(r):          # (a skip's longrepr is a (file, line, message) tuple: review-c123-9 nit)
            lr = r.longrepr
            if isinstance(lr, tuple) and len(lr) == 3:
                return str(lr[2])
            return str(getattr(getattr(lr, "reprcrash", None), "message", None) or lr)
        rerun_why = next((" ".join(_why(r).split())[:200] for r in again if r.failed or r.skipped), "")
        for r in reports:
            r.user_properties.append(("rerun", "%s%s" % (rerun, (": " + rerun_why) if rerun_why else "")))
    secs = round(time.monotonic() - t0, 1)
    why = ""
    for r in reports:
        if r.failed:
            crash = getattr(r.longrepr, "reprcrash", None)
            why = " ".join((crash.message if crash else str(r.longrepr)).split())[:400]
            break
    if void:
        kind, why = void[0], ("%s | was %s: %s" % (void[1], kind, why))[:700]
    for r in reports:
        r.user_properties.append(("result", kind))
        r.user_properties.append(("seconds", secs))
        r.user_properties.append(("why", why))
        item.ihook.pytest_runtest_logreport(report=r)
    item.ihook.pytest_runtest_logfinish(nodeid=item.nodeid, location=item.location)
    if item.get_closest_marker("smoke") and kind in ("FAIL", "SETUP-FAIL", "VOID") and not item.config.getoption("no_smoke_gate"):
        item.session.shouldstop = "smoke %s %s: the rc stops here" % (item.name, kind)
    return True


def pytest_runtest_logreport(report):
    if report.when != "teardown":
        return
    props = dict(report.user_properties)
    if "result" not in props:
        return
    cfg = _CONFIG.get("c")
    if cfg is not None:
        cfg._bt_rows.append({"test": report.nodeid, "result": props["result"], "seconds": props.get("seconds"),
                             "why": props.get("why", ""), "shots": props.get("shots", []),
                             "notes": props.get("notes", []), "soft": props.get("soft", []), "rerun": props.get("rerun"),
                             "worker": getattr(report, "node", None) and getattr(report.node, "gateway", None)
                             and report.node.gateway.id})


_CONFIG = {}


@pytest.hookimpl(optionalhook=True)
def pytest_testnodedown(node, error):
    """xdist controller: a worker's needs_env deselections (each worker collects the whole suite, so the same test can
    come from several: kept once), its lines printed here, so summary.json 'deselected' is right under -n too."""
    config = node.config
    config._bt_commit = dict(getattr(config, "_bt_commit", None) or {},
                             **((getattr(node, "workeroutput", None) or {}).get("bt_commit") or {}))
    config._bt_boot_proof = dict(getattr(config, "_bt_boot_proof", None) or {},
                                 **((getattr(node, "workeroutput", None) or {}).get("bt_boot_proof") or {}))
    seen = {d["test"] for d in config._bt_deselected}
    tr = config.pluginmanager.get_plugin("terminalreporter")
    wo = getattr(node, "workeroutput", None) or {}
    config._bt_pack.update(wo.get("bt_pack") or {})
    if wo.get("bt_save"):
        config._bt_save = dict(wo["bt_save"], sha256=dict(config._bt_save.get("sha256") or {}, **wo["bt_save"]["sha256"]))
    config._bt_game_b.update(wo.get("bt_game_b") or {})
    if wo.get("bt_pack_out"):
        config._bt_pack_out = list(getattr(config, "_bt_pack_out", None) or []) + list(wo["bt_pack_out"])
    for d in wo.get("bt_deselected") or []:
        if d["test"] in seen:
            continue
        seen.add(d["test"])
        config._bt_deselected.append(d)
        line = _deselect_line(d)
        tr.write_line(line) if tr else print(line)


def pytest_sessionstart(session):
    _CONFIG["c"] = session.config


def pytest_sessionfinish(session, exitstatus):
    config = session.config
    if config.option.collectonly:
        return     # (--collect-only: no summary, no ingame-out/, pytest's own exit status: test-speed-c127-4)
    if getattr(config, "_bt_setup", None) is not None:
        session.exitstatus = 0 if config._bt_setup["ok"] else 1      # (--lane-check-only: no summary.json)
        return
    if hasattr(config, "workerinput"):
        config.workeroutput["bt_deselected"] = list(config._bt_deselected)
        config.workeroutput["bt_pack"] = dict(config._bt_pack)
        config.workeroutput["bt_save"] = dict(config._bt_save)
        config.workeroutput["bt_game_b"] = dict(config._bt_game_b)
        config.workeroutput["bt_pack_out"] = list(getattr(config, "_bt_pack_out", None) or [])   # (merged by the controller, below)
        config.workeroutput["bt_commit"] = getattr(config, "_bt_commit", None) or {}
        config.workeroutput["bt_boot_proof"] = getattr(config, "_bt_boot_proof", None) or {}
        return     # (xdist: the controller writes the one summary)
    rows = config._bt_rows
    counts = {k: sum(1 for r in rows if r["result"] == k) for k in RESULTS}
    out = config.getoption("out") or os.path.join(os.getcwd(), "ingame-out")
    os.makedirs(out, exist_ok=True)
    summary = {"started": config._bt_started, "minutes": round((time.time() - config._bt_started) / 60, 2),
               "lanes": config.getoption("lanes"), "fake": bool(config.getoption("fake")),
               "repeat": config.getoption("repeat"), "counts": counts, "tests": rows,
               "identity": {"env": boot_env(config), "expect_commit": config.getoption("expect_commit"),
                            "boot": dict(boot_identity(config.getoption("boot")), name=config.getoption("boot")),
                            "pack": config._bt_pack, "nocs": nocs_wanted(config), "game_b": config._bt_game_b,
                            "save": config._bt_save, "solo": bool(config.getoption("solo"))},
               "pack_out_errors": getattr(config, "_bt_pack_out", None),
               "deselected": config._bt_deselected,
               "stopped": getattr(config, "_bt_stopped", None),
               "lane_closed": getattr(config, "_bt_lane_closed", None),
               "commit": getattr(config, "_bt_commit", None),
               "boot_proof": getattr(config, "_bt_boot_proof", None),
               "verdict": "PASS" if rows and counts["PASS"] == len(rows) else "NOT PASS",
               "soft": soft_list(rows)}
    with open(os.path.join(out, "summary.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=1)
    lines = ["# In-game tests: %s" % summary["verdict"], "",
             "%s; %.1f min; lanes %s%s" % (", ".join("%s %d" % (k, v) for k, v in counts.items() if v),
                                         summary["minutes"], summary["lanes"], " (fake games)" if summary["fake"] else ""),
             "", "| Result | Test | s | Why |", "|---|---|---|---|"]
    for r in rows:
        lines.append("| %s | %s | %s | %s |" % (r["result"], r["test"], r["seconds"], r["why"].replace("|", "/")))
    if summary["soft"]:
        lines += ["", "## SOFT (reported, not blocking: the harness owner looks)", ""]
        lines += ["- %s: %s" % (x["test"], x["what"].replace("|", "/")) for x in summary["soft"]]
    with open(os.path.join(out, "summary.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    if summary["verdict"] != "PASS" and session.exitstatus == 0:
        session.exitstatus = 1        # (NOT-RUN / SKIP rows are pytest skips: a NOT PASS run never exits 0)
    print(result_line(summary), flush=True)   # (stdout: the queue's log shows the reason, never NO-REASON)


def soft_list(rows):
    """Every row's SOFT problems, in run order: [{"test", "what"}]."""
    return [{"test": r["test"], "what": w} for r in rows for w in (r.get("soft") or [])]


def result_line(summary):
    """The run's one line: 'RESULT: PASS', 'RESULT: SETUP-FAIL <why>' when nothing got past set-up, else
    'RESULT: NOT PASS <counts>; first: <test> <why>'. SOFT problems (HARD/SOFT split) add '; SOFT n: <test> <what>'
    at the end and never change the verdict word ('^RESULT: PASS' readers keep working)."""
    line = _result_line(summary)
    soft = summary.get("soft")
    if soft is None:
        soft = soft_list(summary.get("tests") or [])
    if soft:
        line += "; SOFT %d: %s %s" % (len(soft), soft[0]["test"], soft[0]["what"][:200])
    return line


def _result_line(summary):
    rows, c = summary["tests"], summary["counts"]
    if rows and c["PASS"] == len(rows):
        return "RESULT: PASS (%d tests, %.1f min)" % (len(rows), summary["minutes"])
    if not rows:
        return "RESULT: NOT PASS (no test ran%s)" % ("; deselected %d" % len(summary.get("deselected") or []))
    counts = ", ".join("%s %d" % (k, v) for k, v in c.items() if v)
    bad = next(r for r in rows if r["result"] != "PASS")
    if c["SETUP-FAIL"] == len(rows):
        return "RESULT: SETUP-FAIL %s" % bad["why"]
    if c.get("VOID") and all(r["result"] in ("PASS", "VOID", "NOT-RUN") for r in rows):
        void = next(r for r in rows if r["result"] == "VOID")
        return "RESULT: VOID (%s); first: %s %s; rerun the job once (a second gpu-reset of the rerun is FAIL: maybe ours)" % (
            counts, void["test"], void["why"][:300])
    return "RESULT: NOT PASS (%s); first: %s %s %s" % (counts, bad["test"], bad["result"], bad["why"][:300])
