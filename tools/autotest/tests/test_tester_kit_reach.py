#!/usr/bin/env python3
"""tester-kit-reach T1 (design-tester-kit-reach-0144 section 3): live.py relaunch --solo / --save, hookshot.py run --solo,
kit_saveplace.py, kit_fairy.py, kit_awake.py, on fake sessions and canned log lines (no game).

    python tools/autotest/tests/test_tester_kit_reach.py
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
AUTOTEST = os.path.dirname(HERE)
REPO = os.path.dirname(os.path.dirname(AUTOTEST))
sys.path.insert(0, AUTOTEST)
import hookshot  # noqa: E402
import kit_awake  # noqa: E402
import kit_fairy  # noqa: E402
import kit_saveplace  # noqa: E402
import live  # noqa: E402

UID = "5a3c9e1f0b7d24680000000000000001"


def put(path, text="x"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def get(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def link_dir(src, dst):
    """A directory link (symlink, else a Windows junction); None when this machine allows neither."""
    try:
        os.symlink(src, dst, target_is_directory=True)
        return dst
    except (OSError, NotImplementedError):
        pass
    if os.name == "nt":
        subprocess.run(["cmd", "/c", "mklink", "/J", dst, src], capture_output=True)
        if os.path.isdir(dst):
            return dst
    return None


class Kit:
    """<root>/kit/{A,B}/home (test homes: the kit's saves/ beside them) and a live.py session folder."""

    def __init__(self, root, saves_beside=True):
        self.kit = os.path.join(root, "kit")
        self.home = {x: os.path.join(self.kit, x, "home") for x in "AB"}
        self.d = os.path.join(root, "session")
        os.makedirs(self.d)
        if saves_beside:
            put(os.path.join(self.kit, "saves", "child-dekutree-ip31", "slot_00", "data.sav"), "child")
        for x in "AB":
            base = os.path.join(self.home[x], "profile", "saves")
            for n in range(4):
                put(os.path.join(base, "save", UID, "slot_%02d" % n, "data.sav"), "old %d" % n)
            put(os.path.join(base, "save-work", UID, "slot_00", "data.sav"), "work 0")
            put(os.path.join(base, "save-work", UID, "slot_05", "data.sav"), "work 5")
        runner = {"game_a": self.home["A"], "game_b": self.home["B"], "port": 27520, "pipe": "coop-lane1",
                  "env": ["LICHII_COOP_DEBUG_FLAGS=1"], "boot_timeout": 900, "password": "pw"}
        s = {"started": 1000.0, "dir": self.d, "lane": None, "port": 27520, "booted": True, "max_s": 1800,
             "idle_s": 600, "lock_wait": 0, "offsets": {}, "planned": {}, "runner": runner,
             "games": {x: {"pipe": "p-" + x, "commands": os.path.join(self.d, "commands-%s.txt" % x),
                           "log": os.path.join(self.d, "game-out-%s.txt" % x)} for x in live.TAGS}}
        live.save(self.d, s)
        with open(os.path.join(self.d, "pids.json"), "w", encoding="utf-8") as f:
            json.dump({"games": {"A": 11, "B": 22}, "server": 33}, f)
        self.alive_pids = {22, 33}   # A quit (11 dead), B runs
        self.argvs = []

    def alive(self, p):
        return p in self.alive_pids

    def runner(self, argv):
        self.argvs.append(argv)
        return 0

    def relaunch(self, x="A", **kw):
        a = argparse.Namespace(session=self.d, player=x, boot=None, no_load=False, restore=False, env=[],
                               solo=False, save=None)
        for k, v in kw.items():
            setattr(a, k, v)
        return live.relaunch(a, alive=self.alive, runner=self.runner, closer=lambda pids: {})

    def slots(self, x, kind):
        p = os.path.join(self.home[x], "profile", "saves", kind, UID)
        return sorted(os.listdir(p))


class HookshotSolo(unittest.TestCase):
    def ns(self, **kw):
        a = argparse.Namespace(solo=False, only="A", server=None, host_in_game=False, b_joins_in_game=False,
                               port=27520, password="pw")
        for k, v in kw.items():
            setattr(a, k, v)
        return a

    def test_solo_start_has_no_server_env_and_keeps_the_name(self):
        env = {"LICHII_COOP_SERVER": "10.0.0.1:1", "LICHII_COOP_PASSWORD": "x", "OTHER": "1"}
        hookshot.join_env(self.ns(solo=True), "A", env)
        self.assertEqual(env, {"OTHER": "1", "LICHII_COOP_NAME": "A"})

    def test_only_without_solo_still_joins_the_sessions_server(self):
        env = hookshot.join_env(self.ns(), "B", {})
        self.assertEqual(env["LICHII_COOP_SERVER"], "127.0.0.1:27520")
        self.assertEqual(env["LICHII_COOP_PASSWORD"], "pw")

    def test_solo_drops_every_host_and_join_way_from_the_callers_env(self):
        env = dict((k, "127.0.0.1:1:pw") for k in hookshot.SOLO_DROPPED)
        env["OTHER"] = "1"
        hookshot.join_env(self.ns(solo=True), "A", env)
        self.assertEqual(env, {"OTHER": "1", "LICHII_COOP_NAME": "A"})
        for k in ("LICHII_COOP_TEST_HOST", "OOT_COOP_LOCAL_HOST", "LICHII_COOP_TEST_RELAY"):
            self.assertIn(k, hookshot.SOLO_DROPPED)

    def test_an_env_switch_cannot_turn_a_solo_start_back_on(self):
        env = {"LICHII_COOP_SERVER": "127.0.0.1:1", "LICHII_COOP_NAME": "A"}
        self.assertEqual(hookshot.solo_env(env), {"LICHII_COOP_NAME": "A"})

    def test_solo_needs_only(self):
        with self.assertRaises(SystemExit):
            hookshot.main(["run", "--game-a", "a", "--script-a", "s.txt", "--out", "o", "--solo"])

    def test_relaunch_argv_passes_solo(self):
        r = {"game_a": "ga", "port": 1, "pipe": "p", "boot_timeout": 9}
        self.assertEqual(live.relaunch_argv(r, "d", "A", solo=True)[:4], ["run", "--only", "A", "--solo"])
        self.assertNotIn("--solo", live.relaunch_argv(r, "d", "A"))


class RelaunchSolo(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.k = Kit(t.name)

    def test_refused_when_the_homes_coop_ini_sets_a_server(self):
        put(os.path.join(self.k.home["A"], "longshot-4.1.0", "squadala", "coop.ini"), "name = A\nserver = 1.2.3.4:5\n")
        out = self.k.relaunch(solo=True)
        self.assertIn("sets server = 1.2.3.4:5", out["error"])
        self.assertEqual(self.k.argvs, [])

    def test_solo_start_says_so_and_state_keeps_it(self):
        put(os.path.join(self.k.home["A"], "coop.ini"), "name = A\n; server = 1.2.3.4\n# server = x\nserver =\n")
        out = self.k.relaunch(solo=True)
        self.assertTrue(out["ok"], out)
        self.assertIn("--solo", self.k.argvs[0])
        self.assertTrue(out["coop"].startswith("off"))
        self.assertEqual(live.load(self.k.d)["solo"], {"A": True})
        self.k.relaunch()   # back in the session: the mark goes
        self.assertEqual(live.load(self.k.d).get("solo"), {})

    def test_solo_and_a_server_env_is_refused(self):
        out = self.k.relaunch(solo=True, env=["LICHII_COOP_SERVER=1.2.3.4:5"])
        self.assertIn("pick one", out["error"])
        out = self.k.relaunch(solo=True, env=["A:LICHII_COOP_TEST_HOST=1:pw"])
        self.assertIn("pick one", out["error"])
        self.assertEqual(self.k.argvs, [])


class SaveSwap(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root = t.name
        self.k = Kit(t.name)

    def test_moves_slots_of_both_folders_and_copies_slot_00(self):
        out = self.k.relaunch(save="child-dekutree-ip31")
        self.assertTrue(out["ok"], out)
        for kind in ("save", "save-work"):
            self.assertEqual(self.k.slots("A", kind), ["slot_00"])
            self.assertEqual(get(os.path.join(self.k.home["A"], "profile", "saves", kind, UID, "slot_00", "data.sav")),
                             "child")
        keep = out["save"]["kept"]
        self.assertTrue(keep.startswith(os.path.join(self.k.d, "keep-slots-")))
        self.assertEqual(get(os.path.join(keep, "save", UID, "slot_03", "data.sav")), "old 3")
        self.assertEqual(get(os.path.join(keep, "save-work", UID, "slot_05", "data.sav")), "work 5")
        self.assertEqual(get(os.path.join(keep, "save", UID, "slot_00", "data.sav")), "old 0")   # (moved, never lost)
        self.assertEqual(len(out["save"]["moved"]), 6)
        self.assertEqual(self.k.slots("B", "save"), ["slot_00", "slot_01", "slot_02", "slot_03"])   # (B untouched)

    def test_a_dir_with_slot_00_works_too(self):
        src = os.path.join(self.root, "mine")
        put(os.path.join(src, "slot_00", "data.sav"), "mine")
        self.assertTrue(self.k.relaunch(save=src)["ok"])
        self.assertEqual(get(os.path.join(self.k.home["A"], "profile", "saves", "save", UID, "slot_00", "data.sav")),
                         "mine")

    def test_refused_while_the_game_runs(self):
        out = self.k.relaunch("B", save="child-dekutree-ip31")
        self.assertIn("still runs", out["error"])
        self.assertEqual(self.k.slots("B", "save"), ["slot_00", "slot_01", "slot_02", "slot_03"])

    def test_refused_for_a_missing_save(self):
        out = self.k.relaunch(save="no-such-save")
        self.assertIn("no slot_00", out["error"])
        self.assertEqual(self.k.slots("A", "save"), ["slot_00", "slot_01", "slot_02", "slot_03"])
        self.assertEqual(self.k.argvs, [])

    def test_refused_for_a_home_without_a_test_baseline(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        k = Kit(t.name, saves_beside=False)
        src = os.path.join(t.name, "mine")
        put(os.path.join(src, "slot_00", "data.sav"), "mine")
        out = k.relaunch(save=src)
        self.assertIn("no test save baseline", out["error"])
        self.assertEqual(k.slots("A", "save"), ["slot_00", "slot_01", "slot_02", "slot_03"])
        self.assertEqual(k.argvs, [])

    def test_refused_when_a_save_folder_leads_outside_the_game(self):
        outside = os.path.join(self.root, "outside")
        put(os.path.join(outside, "slot_01", "data.sav"), "precious")
        work = os.path.join(self.k.home["A"], "profile", "saves", "save-work", UID)
        import shutil
        shutil.rmtree(work)
        if not link_dir(outside, work):
            self.skipTest("no directory link possible here")
        out = self.k.relaunch(save="child-dekutree-ip31")
        self.assertIn("outside", out["error"])
        self.assertEqual(sorted(os.listdir(outside)), ["slot_01"])
        self.assertEqual(self.k.slots("A", "save"), ["slot_00", "slot_01", "slot_02", "slot_03"])   # nothing moved
        self.assertEqual(self.k.argvs, [])


class SaveSwapEdges(unittest.TestCase):
    """review-0144-jx: a failure after the first move, owner / rc homes, a source inside the game's own saves."""

    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root = t.name
        self.k = Kit(t.name)
        self.src = os.path.join(self.k.kit, "saves", "child-dekutree-ip31")
        self.before = self.tree()

    def tree(self):
        return {kind: self.k.slots("A", kind) for kind in live.SAVE_KINDS}

    def test_a_failed_move_puts_every_slot_back(self):
        import shutil
        calls = []

        def move(a, b):
            calls.append(a)
            if len(calls) == 5:   # (save/ done and copied, then save-work/'s second slot fails)
                raise OSError("locked")
            return shutil.move(a, b)

        with self.assertRaises(ValueError) as e:
            live.swap_save(self.k.d, self.k.home["A"], self.src, stamp="t", move=move)
        self.assertIn("every moved slot put back", str(e.exception))
        self.assertEqual(self.tree(), self.before)
        self.assertEqual(get(os.path.join(self.k.home["A"], "profile", "saves", "save", UID, "slot_00", "data.sav")),
                         "old 0")   # (the game's own slot_00, not the copy)

    def test_a_failed_copy_puts_every_slot_back(self):
        def copy(a, b):
            raise OSError("disk full")

        with self.assertRaises(ValueError):
            live.swap_save(self.k.d, self.k.home["A"], self.src, stamp="t", copy=copy)
        self.assertEqual(self.tree(), self.before)

    def test_rc_kit_and_owner_homes_are_never_test_homes(self):
        for name in ("rc-0144-2", "scratch-owner5", "owner-0140b-save"):
            k = Kit(os.path.join(self.root, name))   # (with the kit's saves/ beside its homes)
            out = k.relaunch(save="child-dekutree-ip31")
            self.assertIn("no test save baseline", out["error"])
            self.assertEqual(k.slots("A", "save"), ["slot_00", "slot_01", "slot_02", "slot_03"])
            self.assertEqual(k.argvs, [])

    def test_a_source_inside_the_games_own_saves_is_refused(self):
        own = os.path.join(self.k.home["A"], "profile", "saves", "save", UID)
        out = self.k.relaunch(save=own)
        self.assertIn("own save folders", out["error"])
        self.assertEqual(self.tree(), self.before)
        self.assertIn("drive", self.k.relaunch(save="C:x")["error"])


class SavePlace(unittest.TestCase):
    def test_verdicts(self):
        before = ("BossRoom", (0.0, 0.0, 0.0))
        same = ("DungeonEntrance", (1.0, 2.0, 3.0))
        self.assertEqual(kit_saveplace.verdict(before, same, ("DungeonEntrance", (2.0, 2.0, 3.0)))[0], "PASS")
        lvl, text = kit_saveplace.verdict(before, same, ("Field", (1.0, 2.0, 3.0)))
        self.assertEqual(lvl, "FAIL")
        self.assertIn("another map", text)
        self.assertEqual(kit_saveplace.verdict(before, same, ("DungeonEntrance", (9.0, 2.0, 3.0)))[0], "FAIL")
        self.assertEqual(kit_saveplace.verdict(before, same)[0], "NOT RUN")
        self.assertEqual(kit_saveplace.verdict(before, None, same)[0], "NOT RUN")

    def test_pos_of_and_compare_cli(self):
        self.assertEqual(kit_saveplace.pos_of({"map": "M", "pos": [1, 2, 3]}), ("M", (1.0, 2.0, 3.0)))
        self.assertEqual(kit_saveplace.pos_of({"map": "M", "pos": {"x": 1, "y": 2, "z": 3}}), ("M", (1.0, 2.0, 3.0)))
        self.assertIsNone(kit_saveplace.pos_of({"map": "M"}))
        self.assertEqual(kit_saveplace.main(["compare", "R 0 0 0", "E 1 2 3", "E 1 2 3.5"]), 0)
        self.assertEqual(kit_saveplace.main(["compare", "R 0 0 0", "E 1 2 3"]), 1)

    def test_run_quits_keeps_the_save_and_relaunches_coop_then_solo(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        k = Kit(t.name)
        places = iter([[0, 0, 0], [5, 0, 5], [5.5, 0, 5]])
        maps = iter(["BossRoom", "Entrance", "Entrance"])
        calls = []

        def call(argv):
            calls.append(argv)
            if argv[0] == "state":
                return {argv[-1]: {"map": next(maps), "pos": next(places)}}
            if argv[0] == "relaunch":
                return {"ok": True}
            return {"how": "quit asked"}
        lvl, text = kit_saveplace.run(k.d, "A", True, call=call, keep=lambda s, g: os.path.join(s, "saveplace-x"),
                                      sleep=lambda s: None, say=lambda s: None)
        self.assertEqual(lvl, "PASS", text)
        self.assertEqual([c[0] for c in calls], ["state", "quit", "relaunch", "state", "quit", "relaunch", "state"])
        self.assertEqual(calls[2][-2:], ["--save", os.path.join(k.d, "saveplace-x")])
        self.assertIn("--solo", calls[5])
        self.assertEqual(calls[5][-2:], ["--save", os.path.join(k.d, "saveplace-x")])

    def test_keep_save_takes_the_newest_slot(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        k = Kit(t.name)
        newest = os.path.join(k.home["A"], "profile", "saves", "save", UID, "slot_02", "data.sav")
        os.utime(newest, (4e9, 4e9))
        dst = kit_saveplace.keep_save(k.d, k.home["A"], stamp="t")
        self.assertEqual(get(os.path.join(dst, "slot_00", "data.sav")), "old 2")


def murmur3(name):
    """coop/protocol codec.cpp flag_hash: MurmurHash3_x86_32, seed 0."""
    data, h = name.encode(), 0
    m = 0xFFFFFFFF

    def rotl(x, r):
        return ((x << r) | (x >> (32 - r))) & m
    n4 = len(data) // 4 * 4
    for i in range(0, n4, 4):
        k = int.from_bytes(data[i:i + 4], "little")
        k = rotl(k * 0xcc9e2d51 & m, 15) * 0x1b873593 & m
        h = (rotl(h ^ k, 13) * 5 + 0xe6546b64) & m
    k = int.from_bytes(data[n4:], "little") if len(data) % 4 else 0
    if len(data) % 4:
        h ^= rotl(k * 0xcc9e2d51 & m, 15) * 0x1b873593 & m
    h ^= len(data)
    h ^= h >> 16
    h = h * 0x85ebca6b & m
    h ^= h >> 13
    h = h * 0xc2b2ae35 & m
    return h ^ (h >> 16)


class Fairy(unittest.TestCase):
    def test_hash_is_the_games(self):
        self.assertEqual(murmur3("Empty"), 0xbe69de49)   # game_items.hpp letters::kEmpty

    def test_bottle_names_are_the_games_hashes(self):
        with open(os.path.join(REPO, "coop", "host", "include", "coop", "host", "game_items.hpp"), encoding="utf-8") as f:
            text = f.read()
        pairs = re.findall(r"\{(0x[0-9a-f]{8}), (0x[0-9a-f]{8})\}", text[text.index("kBottles{{"):][:400])
        self.assertEqual(len(pairs), 5)
        for (letter, item), (valid_h, item_h) in zip(kit_fairy.BOTTLES, pairs):
            self.assertEqual(item, item_h)
            self.assertEqual(murmur3(kit_fairy.VALID % letter), int(valid_h, 16), letter)
            self.assertEqual(murmur3("PlayerStatus.AssignableItem.BottleInfo.Bottle%s.BottleItem" % letter),
                             int(item_h, 16), letter)

    def test_full_script(self):
        s = kit_fairy.full_script().split("; ")
        self.assertEqual(sum(w.startswith("setflag ") and w.endswith(" 1") for w in s), 5)
        self.assertEqual(sum(w.startswith("setenum 0x") and w.endswith(" Letter") for w in s), 5)
        self.assertIn("chat /rogue offer 239", s)
        self.assertNotIn("chat /rogue pick", s)   # Dev::DevPick never reads the bottles: a real level-up (trialkill) instead
        self.assertFalse(any("trialkill" in w for w in s))   # a commands file refuses it: the bridge sends it

    def test_kill_until_roll_stops_at_the_roll(self):
        log, acts = [], []
        def act(line):
            acts.append(line)
            if len(acts) == 3:
                log.extend(self.lines("coop: rogue (dev): offer 239 Bottled Fairy not put in: held now; the usual roll"))
        n = kit_fairy.kill_until_roll(act, lambda: log, kills=10, sleep=lambda s: None)
        self.assertEqual((n, acts), (3, ["trialkill"] * 3))
        self.assertEqual(kit_fairy.verdict(kit_fairy.check(log)), "PASS")

    def test_kill_until_roll_gives_up(self):
        acts = []
        n = kit_fairy.kill_until_roll(acts.append, lambda: self.lines(), kills=4, sleep=lambda s: None)
        self.assertEqual((n, len(acts)), (4, 4))

    def test_full_sends_kills_on_the_bridge(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        log = os.path.join(t.name, "g.txt")
        with open(log, "w", encoding="utf-8") as f:
            f.write("\n".join(self.lines()) + "\n")
        with open(os.path.join(t.name, "session.json"), "w", encoding="utf-8") as f:
            json.dump({"games": {"A": {"log": log, "playtest_port": 5001}}}, f)
        acts = []
        def act(line):
            acts.append(line)
            if len(acts) == 2:
                with open(log, "a", encoding="utf-8") as f:
                    f.write("coop: rogue (dev): offer 239 Bottled Fairy not put in: held now; the usual roll\n")
        class R:
            returncode, stdout = 0, "ok"
        rc = kit_fairy.main(["full", "--session", t.name, "A"], run=lambda *a, **k: R(),
                            bridge_act=lambda s, x: act, sleep=lambda s: None)
        self.assertEqual((rc, acts), (0, ["trialkill", "trialkill"]))
        rc = kit_fairy.main(["check", "--session", t.name, "A"])
        self.assertEqual(rc, 0)

    def lines(self, *after):
        return ["coop: rogue: offers 2 239,12,55",   # (before the fill: never counted)
                "coop: rogue (dev): next offer forced: 239 Bottled Fairy"] + list(after)

    def test_refused_card_passes(self):
        out = kit_fairy.check(self.lines("coop: rogue (dev): offer 239 Bottled Fairy not put in: held or full; the usual roll",
                                         "coop: rogue: offers 3 12,55,61"))
        self.assertEqual(kit_fairy.verdict(out), "PASS")

    def test_card_offered_or_given_fails(self):
        for bad in ("coop: rogue (dev): offer 239 Bottled Fairy in slot 1", "coop: rogue: offers 3 239,55,61",
                    "coop: rogue: grant Bottled Fairy lv 1: BottleA.BottleItem = Fairy set"):
            self.assertEqual(kit_fairy.verdict(kit_fairy.check(self.lines(bad))), "FAIL", bad)

    def test_not_given_line_passes(self):
        out = kit_fairy.check(self.lines("coop: rogue: grant Bottled Fairy lv 1: NOT given after 8 frames: every bottle "
                                         "holds something: no room for a fairy"))
        self.assertEqual(kit_fairy.verdict(out), "PASS")

    def test_not_run(self):
        self.assertEqual(kit_fairy.verdict(kit_fairy.check(["coop: rogue: offers 3 239,55,61"])), "NOT RUN")
        self.assertEqual(kit_fairy.verdict(kit_fairy.check(self.lines())), "NOT RUN")

    def test_check_cli_reads_a_log(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        p = os.path.join(t.name, "log.txt")
        put(p, "\n".join(self.lines("[hos host] coop: rogue (dev): offer 239 Bottled Fairy not put in: x; the usual roll")))
        self.assertEqual(kit_fairy.main(["check", p]), 0)


B_HIT = "[hos Presentation Thread] coop: test hit Enemy_Skulltula 1 0x1054d2ea68 (3.1 m, life 2): hit"
B_NOT_RUN = ("[hos Presentation Thread] coop: test hit Enemy_Skulltula 0x1054d2ea68: its Life step has not run in 260 ms: "
             "the game does not update it now (animation CeilingWait, 21 m from our Link); 1 waits for its next step")
B_TAKEN = "[hos Presentation Thread] coop: test hit Enemy_Skulltula 0x1054d2ea68: taken after 300 ms"
A_DROP = "[hos Presentation Thread] coop: objects: life Enemy_Skulltula 0x105473c9b0 hash 0xb448d69d2310c1b5: 2 -> 1 of 2 (copy 2 of 2)"
A_SAME = "[hos Presentation Thread] coop: objects: life Enemy_Skulltula 0x105473c9b0 hash 0xb448d69d2310c1b5: 2 -> 2 of 2 (copy 2 of 2)"


class Awake(unittest.TestCase):
    def v(self, events):
        return kit_awake.verdict_line(kit_awake.check(events))

    def test_drop_within_a_second_passes(self):
        self.assertEqual(self.v([(1.0, "B", B_HIT), (1.0, "A", A_SAME), (1.6, "A", A_DROP)]), "AWAKE-2 PASS")

    def test_late_drop_fails(self):
        self.assertEqual(self.v([(1.0, "B", B_HIT), (2.3, "A", A_DROP)]), "AWAKE-2 FAIL")

    def test_no_drop_fails(self):
        self.assertEqual(self.v([(1.0, "B", B_HIT), (1.2, "B", B_TAKEN), (1.5, "A", A_SAME)]), "AWAKE-2 FAIL")

    def test_asleep_copy_fails(self):
        asleep = "coop: objects: Enemy_Skulltula 0x10: its Life step did not take the change yet (asleep)"
        self.assertEqual(self.v([(1.0, "B", B_HIT), (1.2, "A", A_DROP), (1.3, "A", asleep)]), "AWAKE-2 FAIL")

    def test_hit_not_taken_is_not_run(self):
        self.assertEqual(self.v([(1.0, "B", B_HIT), (1.3, "B", B_NOT_RUN)]), "AWAKE-2 NOT RUN: hit not taken")
        self.assertEqual(self.v([(1.0, "B", B_HIT), (1.3, "B", B_NOT_RUN), (1.4, "B", B_TAKEN), (1.5, "A", A_DROP)]),
                         "AWAKE-2 PASS")

    def test_no_hit_is_not_run(self):
        self.assertEqual(self.v([(1.0, "A", A_DROP)]), "AWAKE-2 NOT RUN")

    def test_log_pair_has_no_clock(self):
        lines = kit_awake.check([(None, "A", A_DROP), (None, "B", B_HIT)])
        self.assertEqual(kit_awake.verdict(lines), "PASS")
        self.assertIn("not measured", lines[0][1])

    def test_watch_stamps_lines_as_they_come(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        logs = {x: os.path.join(t.name, "game-out-%s.txt" % x) for x in "AB"}
        put(logs["A"], "old line before the watch\n")
        put(logs["B"], "")
        now = [0.0]

        def send():
            with open(logs["B"], "a", encoding="utf-8") as f:
                f.write(B_HIT + "\r\n")

        def sleep(s):
            now[0] += s
            if abs(now[0] - 0.5) < 1e-6:
                with open(logs["A"], "a", encoding="utf-8") as f:
                    f.write(A_DROP + "\n" + "half a li")
        ev = kit_awake.watch(logs, 1.0, send, clock=lambda: now[0], sleep=sleep, every=0.1)
        self.assertEqual([(round(ts, 1), x) for ts, x, _ in ev], [(0.0, "B"), (0.5, "A")])
        self.assertEqual(kit_awake.verdict_line(kit_awake.check(ev)), "AWAKE-2 PASS")

    def test_boot_scripts_have_measure_lines(self):
        for x in "AB":
            with open(os.path.join(AUTOTEST, "scenarios", "live-deku-awake2.%s.txt" % x), encoding="utf-8") as f:
                text = f.read()
            self.assertIn("# MEASURE", text)
            self.assertFalse([ln for ln in text.splitlines() if ln.startswith("warp")])   # (from the save: no debug warp)


if __name__ == "__main__":
    unittest.main()
