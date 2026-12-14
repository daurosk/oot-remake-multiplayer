"""Tests for the Linux kit's problem reports (tools/release/kit/linux-longshot/scripts/problem_report.py): the same
checks as problem_report_test.ps1 and problem_send_test.ps1 for the Windows kit. Made-up log lines only.

    python tools/release/tests/test_problem_report_py.py -v
"""

import http.server
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "kit" / "linux-longshot" / "scripts"))
import problem_report as pr  # noqa: E402

USER, PC = "testuser", "testpc-01"
PROBLEMS = [
    "[hos sead::MainThread] coop: on, server 192.168.1.20:27510, name 'Saria', join password set",
    "[hos sead::MainThread] coop: pose: Player_Child 309 bones, 0 moving; 0 sent/s, 0 received/s, 0 refused/s",
    "[hos Presentation Thread] coop: boss: could not move into the boss room after 5 tries; giving up",
    "[hos Presentation Thread] coop: boss: could not move into the boss room after 5 tries; giving up",
    "[hos host] coop: host: player 2 left: Mido (timed out: nothing heard for 10003 ms from 203.0.113.9:27510)",
    "[hos host] warning: coop: save: could not write /home/testuser/Squadala/data/game/save/slot_01",
    "[hos host] coop: guard: a fault in co-op at 0x80021234 was caught (peer fe80::1c2b:3a4d:5e6f:7a8b%12)",
    "[hos host] coop: invite: could not copy: invite code: ABCDE-FGHJK-LMNPQ-RSTUV",
    "[hos host] coop: player 3 'Ruto' joined",
    "[hos host] coop: boss: could not hand Gohma to Saria or Ruto",
]


def zip_text(path):
    with zipfile.ZipFile(path) as z:
        return {n: z.read(n).decode("utf-8") for n in z.namelist()}


class Masking(unittest.TestCase):
    def test_addresses(self):
        m = pr.Mask()
        t = pr.protect("a 192.168.1.20 b 192.168.1.20 c 203.0.113.9 d 10.0.26200.0 v1.2.3.4 e ::ffff:192.168.1.20", m, USER, PC)
        self.assertEqual(t, "a <lan-1> b <lan-1> c <public-1> d 10.0.26200.0 v1.2.3.4 e <lan-1>")
        self.assertEqual(pr.protect("fe80::1%12 and 2001:db8::5 and 00:11:22:33:44:55", pr.Mask(), USER, PC),
                         "<lan-1> and <public-1> and <mac>")

    def test_secrets_and_names(self):
        t = pr.protect("password = hunter2", pr.Mask(), USER, PC)
        self.assertEqual(t, "password = (removed)")
        self.assertIn("(removed)", pr.protect("invite code: ABCDE-FGHJK-LMNPQ", pr.Mask(), USER, PC))
        self.assertEqual(pr.protect("/home/testuser/x on testpc-01", pr.Mask(), USER, PC), "/home/<user>/x on <pc>")
        self.assertEqual(pr.protect("C:\\Users\\Bob\\x", pr.Mask(), "", ""), "C:\\Users\\<user>\\x")
        self.assertEqual(pr.protect("link is here", pr.Mask(), "link", ""), "link is here")
        self.assertEqual(pr.protect("server = myhost.example.org", pr.Mask(), "", ""), "server = <host>")

    def test_idempotent(self):
        once = pr.protect(" ".join(PROBLEMS), pr.Mask(), USER, PC)
        self.assertEqual(pr.protect(once, pr.Mask(), USER, PC), once)

    def test_problem_lines(self):
        self.assertTrue(pr.is_problem(PROBLEMS[2]))
        self.assertFalse(pr.is_problem(PROBLEMS[1]))
        self.assertFalse(pr.is_problem("[hos host] coop: scene: Lost Woods, entrance 3"))
        self.assertFalse(pr.is_problem("[hos host] coop: guard: crash handler is on"))
        self.assertFalse(pr.is_problem("[hos host] coop: actors: unfailing wrongness"))
        # (row 1113, patches-v4 0057) the exe's row 502 guard line, its H1/H2 verdict inside the 300-character cut
        guard = ("[hos GraphicsWorker] nvn: nvnCommandBufferEndRecording with no command buffer (lr 0x8007bc58, 0 more since the last line): answered 0x1c0000a1b2c3d4, "
                 "row 502 guard; coop: draw slots: H1: the table ran out (taken 9 of 8 a frame set, total 40, most 9, frame set 1 of 2, slot index 0)")
        self.assertTrue(pr.is_problem(guard))
        self.assertIn("draw slots: H1: the table ran out", guard[:300])
        # (row 1149, patches-v4 0059) the row 1149 guard and the native NVN layer's trouble lines; not its statistics
        for line in (
                "[hos ModuleSystemWorker5] nvn: nvnCommandBufferEndRecording on another job's command buffer 0x1006c6ad88 (lr 0x8008678c, 0 more since the last line): run on its own 0x1006c6b010, row 1149 guard; coop: draw slots: H2: the frame set moved (taken 3 of 8 a frame set, total 40, most 5, frame set 1 of 2, slot index 11)",
                "[hos ModuleSystemWorker5] nvn: nvnCommandBufferFinalize with a finalized command buffer 0x1006c6ad88 (lr 0x80001234, 0 more since the last line): answered 0, row 1149 guard",
                "[hos ModuleSystemWorker5] nvn: pool class 16 link 0x800000002 is not a block: a block written after its free (row 1149); that list dropped, its blocks from the heap",
                "[hos ModuleSystemWorker5] nvn: BeginRecording while recording",
                "[hos ModuleSystemWorker5] nvn: command buffer 0x1006c6ad88 names slot 12, which is not its own: a new one",
        ):
            self.assertTrue(pr.is_problem(line), line)
        self.assertFalse(pr.is_problem("[hos host] nvn: native NVN layer: 512 procs"))
        self.assertTrue(pr.is_problem("[hos host] CRASH: access violation at 0x1234"))
        self.assertTrue(pr.is_problem("[hos host] Warning: coop: x"))

    def test_frame_lines_filter6(self):
        for line in ["[hos sead::MainThread] coop: frame: 1 of 290 calls of our frame work took over 25 ms in 5.0 s (the slowest 28.6 ms, site 1, part pick-guard-and-stuck-load 23.4 ms)", "[hos sead::MainThread] coop: boss kill frame: 40.1 ms ours=28.6 ms top=pick-guard-and-stuck-load 23.4 ms"]:
            self.assertFalse(pr.is_problem(line), line)
        self.assertTrue(pr.is_problem("[hos host] coop: stuck load: a scene load Kokiri Forest has run 120 s and not ended"))
        self.assertTrue(pr.is_problem("[hos host] coop: net: lost the link, no packets from the server for 10 s"))

    def test_routine_lines_0141(self):
        for line in ["[hos host] coop: flags: traffic: 415 not sent, 3 failures",
                     "[hos host] coop: host: stopping; relayed 12 not sent",
                     "[hos host] coop: host: flags relayed 4, refused 0",
                     "[hos host] coop: event run: Mido's non-member pauses refused 3",
                     "[hos host] coop: event run: the first non-member pause refused",
                     "[hos host] coop: bosses: boss shots: 4 refused",
                     "[hos host] coop: bosses: shots: 9 refused",
                     "[hos host] coop: objects: copies: 7 own plays refused",
                     "[hos host] coop: pvp native: 2 refused",
                     "[hos host] coop: pvp stun: ended, not taken",
                     "[hos host] coop: pvp stun: our Link plays 'Damage_Stun' 0.5 s in (rule 3 not taken yet)",
                     "[hos host] coop: drops: Rupee unloaded here, not taken",
                     "[hos host] coop: refused: server refused: server full",
                     "[hos host] coop: refused: server the host ended the session",
                     "[hos host] coop: actors: 'Octorok' not made: a copy enemy's own shot",
                     "[hos host] coop: save: our game's gate took the autosave ask after 0 refusals",
                     "[hos sead::MainThread] coop: save: our game's gate took the autosave ask (an earlier ask was still marked) after 0 refusals: it saves at its own next step",
                     "[hos host] coop: stuck load: it ended after all",
                     "[hos host] coop: title: a load never ended last time",
                     "[hos host] coop: puppet: P2 real Player's poses, last 60 frames: 60 seen, 0 refused",
                     "[hos host] coop: host: refused a connection, reason 11",
                     "[hos host] warning: coop: flags: a load window open for 12 s (title menu up: yes)",
                     "[hos host] CRASH:   x0 0000000000000001 x1 0000000000000002",
                     "[hos host] coop: host: UPnP: could not remove the forward of UDP port 7777: the router drops it by itself within 60 minutes",
                     "[hos Presentation Thread] coop: world: b47325837019c730 Obj_LiftRock_A_01: the mover's break came: ours not sent",
                     "[hos host] coop: teleport: B asked to come here: refused, reason 1",
                     "[hos host] coop: teleport: B asked to come here: refused, reason 2",
                     "[hos host] coop: teleport: B asked to come here: refused, reason 3",
                     "[hos host] coop: teleport: B asked to come here: refused (off)",
                     "[hos host] coop: host: UPnP: the router refused to forward UDP port 27510 (HTTP 500, UPnP error 403)",
                     "[hos host] coop: multiplayer tab: local co-op: launcher: 2 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [], not refit []",
                     "[hos host] coop: lift: P2's copy is left to our Link's lift (carrying Pot), not asked: asked already in this lift (refused or ended)",
                     "[hos host] coop: drops: P2 Rupee lost, actor deleted",
                     "[hos host] coop: puppet: P2: create refused 10 times; trying again every 5 s",
                     "[hos host] coop: hearts: save check: MaxLife 12 expected 14 (a b) -> refused: a randomizer seed is served (its placements may hold other items)",
                     "[hos host] coop: hearts: save check: MaxLife 12 expected 14 (a b) -> refused: a mod's saved values list is served",
                     "[hos host] coop: multiplayer tab: host: a pasted answer code was not taken: No answer code found in what you copied",
                     "[hos host] coop: puppet: P2 lift: our Link's lift would take it, but its game is known to refuse (carrying Pot): not left to the game, placed again (no rise, no ask)",
                     "[hos host] coop: puppet: P2's real Player is taken out from under our thrown Link (it stood 1.13 m under it, 0.15 m flat): parked until the throw is over, its donor stands in (the game's throw is one speed, lost at once by a Link that stands on something)",
                     "[hos host] coop: drops: P1#0x2ade188 Obj_Rupee_Green lost to P2#0xf6b875a, actor kept",
                     "[hos host] coop: puppet: P66: Ocarina module 0x108a9ef5a8, user +0x40 0x108a9ef908 '' accessor 0x0 flags 0x2 fails the user check, back link 0x108a9ef658, its +0x8 0x108a9ef6a8 'Ocarina' accessor 0x108a65f908 passes the user check",
                     "[hos host] coop: puppet: P66 shield 'Weapon_Shield_Deku_Look1_A': its slot holds nothing (the game's equip from our save, after ours on a new actor): worn again (gear-refused-0130)",
                     "[hos host] coop: world: efdc0a94a9a0cc67 sign word c+0x268+0x98 not written: holds 42fec1154304d300 here (a pointer or two floats), 42dd6b2ec225545d not written over it",
                     "[hos host] coop: host: refused a connection, reason 9: the host left before answering",
                     "[hos host] CRASH: [x1+00000] 00 11 22 33",
                     "[hos host] coop: host: boss fight: a boss in InsideTheDekuTree: owner changes 1 (turn 0, stun 0, finder 0, unready 0, other 1); stuns asked 0 given 0, refused: cooldown 0, owner hit 0, ask pending 0, stunner unfit 0, finish 0 (its end)",
                     "[hos host] coop: host: boss fight: Enemy_MiddleBoss_FlareDancer in FireTemple: owner changes 1 (turn 0, stun 0, finder 0, unready 0, other 1); stuns asked 0 given 0, refused: cooldown 2, owner hit 0, ask pending 0, stunner unfit 0, finish 0 (its end)"]:
            self.assertFalse(pr.is_problem(line), line)
        for line in ["[hos host] coop: host: refused a connection, reason 9: the host did not like it",
                     "[hos host] coop: host: refused a connection, reason 4: name taken"]:
            self.assertTrue(pr.is_problem(line), line)
        for v, ok in [("v0.14.1", True), ("v0.14.1-rc2", True), ("Squadala kit v0.14.1", True),
                      ("lane-0141", False), ("", False), (None, False), ("v0.14", False)]:
            self.assertEqual(pr.is_release_version(v), ok, v)
        for line in ["[hos host] coop: world: b47325837019c730 Obj_LiftRock_A_01: sign word 3 not written",
                     "[hos host] coop: teleport: B asked to come here: refused, reason 4",
                     "[hos host] coop: teleport: B asked to come here: refused, reason 11",
                     "[hos host] coop: multiplayer tab: the invite code is on the clipboard (it could not be)",
                     "[hos host] coop: multiplayer tab: local co-op: launcher: 1 started, 0 ran already, 1 did not start; restart asked [], restarted [], lost [], not refit []",
                     "[hos host] coop: multiplayer tab: local co-op: launcher: 2 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [2], not refit []",
                     "[hos host] coop: multiplayer tab: local co-op: launcher: 2 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [], not refit []: the launcher failed",
                     "[hos host] coop: puppet: P2: create refused (most often the game does not know Octorok: no row); trying again each second",
                     "[hos host] coop: puppet: P2 real Player's poses, last 60 frames: 60 seen, 5 refused",
                     "[hos host] warning: coop: flags: a load window open for 12 s (title menu up: no)",
                     "[hos host] warning: coop: flags: a load window open for 12 s",
                     "[hos host] coop: hearts: save check: MaxLife 12 expected 14 (a b) -> refused: no one-time list with heart lines",
                     "[hos host] coop: multiplayer tab: host: a pasted answer code was not taken: it could not be used",
                     "[hos host] CRASH: exception 0xc0000005 (read 0x8) at longshot.exe+0x1a2b3c",
                     "[hos host] CRASH: guest backtrace 0x1 0x2",
                     "[hos host] CRASH: host backtrace longshot.exe+0x10",
                     "[hos host] coop: stuck load: the load has run 30 s",
                     "[hos host] coop: net: lost the link, no packets from the server for 10 s",
                     "[hos host] coop: lift: Pot has no Liftable, refused",
                     "[hos host] coop: owner: the owner's move for Pot was not taken",
                     "[hos host] coop: puppet: P66: the Ocarina sound user is lost",
                     "[hos host] coop: world: efdc0a94a9a0cc67 sign word c+0x268+0x98 not written: the component moved",
                     "[hos host] coop: pvp native: the client refused to send message type 542",
                     "[hos host] coop: bosses: En_Goma: the owner's move (verb 4) was asked again 3 times, not taken",
                     "[hos host] coop: pvp native: the client refused to send message type 12 (1 so far)"]:
            self.assertTrue(pr.is_problem(line), line)

    def test_filter10_lines(self):
        for line in [
                     "[hos host] coop: flags: count 0x04735978 +1 here was a pickup another player had taken: put back, not sent",
                     "[hos host] coop: scrubs: brother One 9b04ae25f50c7fca hit by another game's hit given here: not sent back",
                     "[hos host] coop: boss: Dm_Deku_BossOut: our game asked it again, not taken (refused at the request once its event is over): its death cutscene played here already (one per game)",
                     "[hos host] coop: boss: Dm_DodongoCave_BossOut: our game asked it again, not taken (refused at the request once its event is over): its death cutscene played here already (one per game)",
                     "[hos host] coop: boss: our boss left its pre-battle phase or lost life here: ready to own it without our intro",
                     "[hos host] coop: native player: P2's copy's own PreAbyss (the game's void-out reaction) not taken: its player's game judges its fall (600 times)",
                     "[hos host] coop: host: player 2: 1 flag change(s) refused just after the host's save load (sent before its game had the reset; report 138)",
                     "[hos host] coop: seed gate: the host's game refused this one for the randomizer seed: Mido plays randomizer seed 5",
                     "[hos host] coop: host: refused a connection, reason 6: wrong join password",
                     "[hos host] coop: flags: reward Bottle (0x12) got here while another player's copy of the same reward had come: put back, not sent",
                     "[hos host] coop: drops: P1#12 Obj_DekuNut listed again but taken or lost meanwhile: deleted"]:
            self.assertFalse(pr.is_problem(line), line)
        for line in [
                     "[hos host] coop: no packets from the server for 10 s: stuck",
                     "[hos host] coop: connection lost; reconnecting",
                     "[hos host] coop: puppet: P1: actor 0x12 is a stray (its create timed out)",
                     "[hos host] coop: look: row 198 cross guard refused",
                     "[hos host] coop: boss: Dm_Deku_BossOut: our game asked it again, not taken (its death cutscene is not over)",
                     "[hos host] coop: native player: our held Link's own PreAbyss (x) not taken: lift",
                     "[hos host] coop: host: refused a connection, reason 7: wrong thing",
                     "boss end: InsideTheDekuTree (boss 0): missing outro from player 3",
                     "boss watch: BossGoma end win: drifts anim=2 verb=0 life=0 parts=0 worst=anim 40 ms"]:
            self.assertTrue(pr.is_problem(line), line)
        self.assertFalse(pr.is_problem("boss end: InsideTheDekuTree (boss 0): players 2 intro 2 outro 2 beaten 2"))
        self.assertFalse(pr.is_problem("boss watch: BossGoma end win: drifts anim=0 verb=0 life=0 parts=0 worst=none 0 ms"))

    def test_filter12_lines_0142(self):
        for line in [
                "[hos host] coop: refused",
                "[hos host] coop: cutscene: our game started the story cutscene Cs_DekuTree: not sent",
                "[hos host] coop: save: resync from host: refused (not a guest in a session)",
                "[hos host] coop: host: refused a connection, reason 4",
                "[hos host] coop: hearts: save check: MaxLife 12 expected 12 -> refused: no one-time list"]:
            self.assertFalse(pr.is_problem(line), line)
        for line in [
                "[hos host] coop: refused: server refused: name taken",
                "[hos host] coop: save: resync from host: refused (race mode)",
                "[hos host] coop: save: resync from host: refused (save folder not writable)",
                "[hos host] coop: host: refused a connection, reason 9: not let in",
                "[hos host] coop: hearts: save check: MaxLife 64 expected 12 -> refused: no one-time list"]:
            self.assertTrue(pr.is_problem(line), line)

    def test_filter14_lines(self):
        for line, routine in [
                ("[hos host] coop: lift probe: the manager refused our Link's request 'Obj_Bombchu': actor 0x80a1 +30 0x1c", True),
                ("[hos host] coop: bosses: BossGoma: copy key Dm_Goma (0x4a3): 3 put back, 0 refused", True),
                ("[hos host] coop: bosses: BossGoma: copy key Dm_Goma (0x4a3): 3 put back, 2 refused", False),
                ("[hos host] coop: world: 0x80b2 'Obj_Rock': another game's life 0 not written: our Link moves it (fix-rock-midair-0140)", True),
                ("[hos host] coop: save: our game's gate refused the autosave ask (its cooldown after a save, +0x15c = 40): asked again every 250 ms for 6 s", True),
                ("[hos host] warning: coop: save: our game's gate refused the autosave the whole window", False),
                ("[hos host] warning: coop: save: our game did not save within 6 s", False),
                ("[hos host] warning: coop: server refused: the host restarted its server (it has a new join password now): ask the host for the new invite, then join again", True),
                ("[hos host] warning: coop: server refused: the version differs", False),
                ("[gst guest] warning: coop: server refused: the host took you out of the game: you can join again", True),]:
            self.assertEqual(pr.is_problem(line), not routine, line)

    def test_filter15_lines(self):
        for line, routine in [
                ("[hos host] coop: save: the host's save not written: this game uses its own saves (C:/x/save.bin)", True),
                ("[hos host] warning: coop: save: the host's save not written: the file is locked (C:/x/save.bin)", False),
                ("[hos host] warning: coop: puppet: P2: create refused (most often the game does not know Octorok: no row); trying again each second", False),
                ("[hos host] coop: net: lost the link, no packets from the server for 3000 ms", False),]:
            self.assertEqual(pr.is_problem(line), not routine, line)

    def test_filter19_lines(self):
        for line, routine in [
                ("[hos host] coop: multiplayer tab: the pause menu's Multiplayer page says: Turned away: wrong protocol version", True),
                ("[hos host] coop: multiplayer tab: the join was turned away (wrong protocol version): co-op stopped, the Join rows again", True),
                ("[gst guest] warning: coop: server refused: wrong protocol version: this game and the server are different releases; run Update.bat in every kit, the host's too", True),
                ("[hos host] coop: save: our game's gate refused the autosave ask (step 3, its cooldown after a save, +0x15c = 39.5): asked again every 250 ms for 6 s", True),
                ("[hos host] warning: coop: save: our game did not save within 6 s: sending our last save on disk at once", False),]:
            self.assertEqual(pr.is_problem(line), not routine, line)

    def test_life_step_refused_0144(self):
        # fix-life-step-give-refused-0144: the Life step table's refusal (counted, with why) and its scene total
        for line in ["[hos Presentation Thread] warning: coop: objects: the game's Life step table refused a change for 0x1053035c70 'Enemy_DungeonBoss_Gohma_Egg' (its table is full; 256 of 256 slots live, refusal 1 in this scene): an enemy's is lost, anything else's life written",
                     "[hos Presentation Thread] warning: coop: objects: the game's Life step table refused 40 changes in all (the scene ended)"]:
            self.assertTrue(pr.is_problem(line), line)

    def test_filter19_other_seed_refusal(self):
        for line, routine in [
                ("[gst guest] warning: coop: server refused: the host plays another randomizer seed than this game (or none, or this game plays one the host does not): only games on the host's seed join", True),
                ("[gst guest] coop: multiplayer tab: the join was turned away (the host plays another randomizer seed than this game (or none, or this game plays one the host does not)): co-op stopped, the Join rows again", True),
                ("[gst guest] coop: multiplayer tab: the pause menu's Multiplayer page says: Turned away: the host plays another randomizer seed than this game (or none, or this game plays one the host does not)", True),
                ("[gst guest] warning: coop: rando: the host plays another randomizer seed than this game could not be applied", False),]:
            self.assertEqual(pr.is_problem(line), not routine, line)

    def test_filter19_failed_merge_keeps_its_reason(self):
        for end, kept in [("ended with 1 after 900 ms (failed: it said why above)", True),
                          ("did not end in 30000 ms (timed out) and was stopped; the game starts with the mods as they are", True),
                          ("ended with 0 after 900 ms", False)]:
            with tempfile.TemporaryDirectory() as tmp:
                log = Path(tmp) / "longshot_log.txt"
                lines = ["[hos host] coop: merge: step %s of the tool" % c for c in "abcdefg"]
                lines += ["[hos host] coop: merge: " + end, "[hos host] warning: coop: flags: could not apply"]
                log.write_text("\n".join(lines) + "\n", encoding="utf-8")
                events = pr.read_run(str(log), pr.Mask(), USER, PC, [])[1].values()
                steps = [e["line"].split("step ")[1][0] for e in events if "step " in e["line"]]
                self.assertEqual(steps, list("cdefg") if kept else [], end)
                self.assertTrue(all(e["kind"] == "context" and e["count"] == 1 for e in events if "step " in e["line"]))

    def test_filter18_lines_0142(self):
        for line, routine in [
                ("[hos host] coop: sound count 60 s: ours 22 emits (steps 0), copies' own 105 (steps 102), relayed started 19 / still playing 1 / dropped 0; system-actor pauses kept 0 (a 0, b 0); copy event asks refused 0 ('')", True),
                ("[hos host] coop: bosses: Gohma: the owner's move was not taken by the game (3: its slot had taken a request this frame)", True),
                ("[hos host] coop: bosses: Gohma: the owner's move (verb 233) was asked again 3 times, not taken: left until its next change", False),
                ("[hos host] coop: bosses: Gohma: the owner's move was not taken by the game (2)", False),
                ("[hos host] coop: bosses: Gohma: its own move made late was not taken by the game (3: its slot had taken a request this frame)", False),]:
            self.assertEqual(pr.is_problem(line), not routine, line)

    def test_refused_sends_lines_0144(self):
        head = "[hos host] coop: host: messages the server could not send: "
        for tail, routine in [
                ("reliable 0, unreliable 1 (OBJECT_SAMPLE 1); players dropped to rejoin 0", True),
                ("reliable 0, unreliable 3; players dropped to rejoin 0", True),
                ("reliable 1, unreliable 0 (FLAGS 1); players dropped to rejoin 0", False),
                ("reliable 10, unreliable 1 (FLAGS 10, OBJECT_SAMPLE 1); players dropped to rejoin 0", False),
                ("reliable 0, unreliable 1 (OBJECT_SAMPLE 1); players dropped to rejoin 1", False),]:
            self.assertEqual(pr.is_problem(head + tail), not routine, tail)

    def test_lock_line_one_largest_0141(self):
        mask = pr.Mask()
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            lock = "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock %s %d ms"
            log.write_text("\n".join([lock % ("held", 90), lock % ("waited", 200), lock % ("held", 680),
                                      lock % ("waited", 160)]) + "\n", encoding="utf-8")
            key, events, _module = pr.read_run(str(log), mask, USER, PC, [])
            self.assertEqual(len(events), 1)
            self.assertIn("held 680 ms", list(events.values())[0]["line"])
            log.write_text(lock % ("held", 499) + "\n", encoding="utf-8")
            self.assertEqual(pr.read_run(str(log), pr.Mask(), USER, PC, [])[1], {})

    def test_crash_context(self):
        lines = ["[hos host] coop: menu: step %d end" % i for i in range(1, 41)] + [
            "[hos host] coop: host: player 2 joined: Mido", "[hos host] fs: not a coop line",
            "[hos host] coop: pause tab: back to the title with Mido at 203.0.113.9:27510",
            "[hos host] CRASH: exception 0xc0000005 (read 0x150) at longshot.exe+0x1a2b3c",
            "[hos host] coop: menu: after the crash"]
        with tempfile.TemporaryDirectory() as d:
            logs = []
            for n in (1, 2):
                log = Path(d) / ("longshot_log.%d.txt" % n)
                log.write_text("\n".join(["[hos host] run_id: %032d" % n] + lines) + "\n", encoding="utf-8")
                logs.append(str(log))
            state = pr.read_report_state(Path(d) / "state.json")
            tails = []
            text = pr.new_report(logs[:1], state, Path(d), "", USER, PC, None, None, tails)[2]
            self.assertEqual(text.count("Before the crash"), 1)
            self.assertEqual(len([t for t in tails if t.startswith("  ")]), 30)
            self.assertIn("step 13 end", text)
            self.assertNotIn("step 12 end", text)
            self.assertIn("back to the title with <name> at <public-1>", text)
            for absent in ("Mido", "203.0.113", "after the crash", "not a coop line"):
                self.assertNotIn(absent, text, absent)
            again = []   # a crash seen before: no report, the lines kept for the record
            self.assertIsNone(pr.new_report(logs[1:], state, Path(d), "", USER, PC, None, None, again))
            self.assertEqual(len(again), 32)

    def test_crash_context_short_and_no_log(self):
        with tempfile.TemporaryDirectory() as d:
            state = pr.read_report_state(Path(d) / "state.json")
            tails = []
            self.assertIsNone(pr.new_report([str(Path(d) / "missing.txt")], state, Path(d), "", USER, PC, None, None, tails))
            self.assertEqual(tails, [])
            bare = Path(d) / "bare.txt"   # (a crash with no coop: line before it: no heading)
            bare.write_text("[hos host] CRASH: exception 0xc0000005\n", encoding="utf-8")
            self.assertNotIn("Before the crash",
                             pr.new_report([str(bare)], state, Path(d), "", USER, PC, None, None, tails)[2])
            short = Path(d) / "short.txt"   # (the LAN host's name is on this line only)
            short.write_text("[hos host] coop: multiplayer tab: join_lan: joining Saria's game on this network (5 ms after "
                             "the start)\n[hos host] CRASH: exception 0x80000003\n", encoding="utf-8")
            pr.new_report([str(short)], state, Path(d), "", USER, PC, None, None, tails)
            self.assertEqual(len(tails), 3)
            self.assertIn("joining <name>'s game", tails[2])

    def test_crash_line_uncut_0142(self):
        frames = " ".join("longshot-game+0x%x" % (0x1000 + i * 16) for i in range(60))[:900]
        crash = "[hos host] CRASH: host backtrace: " + frames
        other = "[hos host] warning: coop: puppet: refused " + "x" * 900
        short = "[hos host] CRASH: access violation at 0x1234"
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            log.write_text("\n".join([crash, other, short]) + "\n", encoding="utf-8")
            events = pr.read_run(str(log), pr.Mask(), USER, PC, [])[1]
        out = [e["line"] for e in events.values()]
        self.assertIn(crash.strip(), out)
        self.assertTrue(all(len(l) == 300 for l in out if "refused xxx" in l))
        self.assertIn(short, out)
        self.assertEqual(pr.fingerprint(short), pr.fingerprint(short[:300]))

    def test_merge_and_look_lines_uncut_0143(self):
        lines = ["[hos host] warning: coop: merge: could not open the pack's table, failed: " + "x" * 900,
                 "[hos host] warning: coop: look: the look worker's pass failed: " + "y" * 900]
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            log.write_text("\n".join(lines) + "\n", encoding="utf-8")
            events = pr.read_run(str(log), pr.Mask(), USER, PC, [])[1]
        self.assertEqual([len(e["line"]) for e in events.values()], [700, 700])
        self.assertFalse(pr.has_address('guest_memory: x3 0x100002d000 "Talk.buil" 0000'))

    def test_relay_vram_and_long_why_filter25(self):
        relay = "[hos host] coop: host: relay: a guest asked for the direct way: not taken, they come through the relay"
        head = ("[hos host] coop: multiplayer tab: local co-op: launcher: 0 started, 0 ran already, 1 did not start; "
                "restart asked [], restarted [], lost [], not refit []: ")
        why = ("Local co-op: 2 games need about 4 GB of video memory each; this PC's NVIDIA GeForce RTX 2060 has 6 GB. "
               "Play with fewer players on this PC, or online with a second PC.")
        self.assertEqual(pr.line_kind(relay), "context")
        self.assertEqual(pr.line_kind(head + why), "")
        for l in (head + "Player 2's game did not start: access denied", head + why + " Game 2 closed at its start.",
                  head.replace("lost []", "lost [2]") + why):
            self.assertEqual(pr.line_kind(l), "problem", l)
        cuts = ["coop: mods: randomizer: the game reads it, failed: ", "coop: hearts: save check: refused: ",
                "coop: lift: Pot has no Liftable, refused: "]
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            log.write_text("".join("[hos host] warning: " + c + "z" * 900 + "\n" for c in cuts), encoding="utf-8")
            events = pr.read_run(str(log), pr.Mask(), USER, PC, [])[1]
        self.assertEqual([len(e["line"]) for e in events.values()], [700, 700, 700])

    def test_crash_record_age_0141(self):
        with tempfile.TemporaryDirectory() as d:
            old = Path(d) / "crash-20261119T180000Z.txt"
            old.write_text("version: 3.0.0\nwhen: 2026-11-19T18:00:00Z\nException\n", encoding="utf-8")
            new = Path(d) / "crash-20261210T180000Z.txt"
            new.write_text("version: 3.2.0\nException\n", encoding="utf-8")
            plain = Path(d) / "crash-20261120T180000Z.txt"
            plain.write_text("Exception\n", encoding="utf-8")
            inst = 1796860800   # 2026-12-10 00:00 UTC
            self.assertFalse(pr.crash_current(old, "kit: Squadala 0.14.1 (Longshot 3.2.0)", inst))
            self.assertTrue(pr.crash_current(new, "kit: Squadala 0.14.1 (Longshot 3.2.0)", inst))
            self.assertFalse(pr.crash_current(plain, "", inst))
            self.assertTrue(pr.crash_current(plain, "", None))
            gone = []
            got = pr.crash_records([d.replace("\\", "/")], [], "kit: 3.2.0", inst, gone)
            self.assertEqual(got, [])   # (crash records are read from bug-reports/pending, not from d itself)

    def test_gate(self):
        self.assertTrue(pr.has_address("lost 203.0.113.9"))
        self.assertTrue(pr.has_address("lost myhost.duckdns.org"))
        self.assertTrue(pr.has_address("lost myhost:27510"))
        self.assertFalse(pr.has_address("lost <public-1>:27510 in hookshot_coop.dll"))
        for pci in ("10de:25a2", "1002:73ff", "10de:1f95", "8086:a788", "10005:0000"):
            line = "[hos host] vk: device 0: Some GPU, Vulkan 1.4, driver 0x9b4bc000, type 2, id " + pci
            self.assertFalse(pr.has_address(line), line)
        self.assertFalse(pr.has_address("vk: policy: facts 10de:2504 (arch nvidia_ampere), driver id 4; VRAM 11997 MB"))
        for line in ("vk: policy: facts 10de:2786, driver id 4, version 0x9b460000 (621.24), type 2",
                     'hid: controller "Pad" connected (SDL); id=1; serial=2; vid:pid=054c:09cc; transport=usb',
                     'hid: motion: "Pad" (057e:2009) is the Steam Input pad used last'):
            self.assertFalse(pr.has_address(line), line)
        for bad in ("myhost:27510", "cafe:27510", "id cafe:27510", "connected to abcd:2751", "2001:db8::1",
                    "203.0.113.9", "id 10de:25a2, then myhost:27510"):
            self.assertTrue(pr.has_address("lost " + bad), bad)

    def test_fingerprint(self):
        self.assertEqual(pr.fingerprint("[a] coop: x <lan-1> 5 tries"), pr.fingerprint("[b] coop: x <lan-2> 7 tries"))
        self.assertNotEqual(pr.fingerprint("coop: x"), pr.fingerprint("coop: y"))


class Kit(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.root = Path(self._td.name)
        self.kit = pr.Kit(self.root / "kit")
        self.kit.logs.mkdir(parents=True)
        (self.root / "kit" / "scripts").mkdir()
        self.game = self.root / "game"
        (self.game / "bug-reports" / "pending").mkdir(parents=True)

    def tearDown(self):
        self._td.cleanup()

    def log(self, name, run_id, lines):
        p = self.game / name
        p.write_text("\r\n".join([f"[hos host] run_id: {run_id}"] + lines), encoding="utf-8")
        return str(p)

    def add(self, logs, version="kit: test"):
        return pr.add_report(self.kit, version, logs, [self.game], USER, PC)

    def test_url(self):
        self.assertEqual(self.kit.url(), "")
        f = self.root / "kit" / "scripts" / "problem-send-url.txt"
        f.write_text("# comment\n\nhttps://reports.example.org/v1/problem-report\n")
        self.assertEqual(self.kit.url(), "https://reports.example.org/v1/problem-report")
        f.write_text("http://reports.example.org/v1/problem-report\n")
        self.assertEqual(self.kit.url(), "")

    def at_start(self):
        env = {k: os.environ.get(k) for k in ("OOT_COOP_PROBLEM_ADDRESS_LOOKUP", "OOT_COOP_PROBLEM_SEND_URL")}
        os.environ["OOT_COOP_PROBLEM_ADDRESS_LOOKUP"] = "off"
        os.environ.pop("OOT_COOP_PROBLEM_SEND_URL", None)
        old_in, old_out = sys.stdin, sys.stdout
        sys.stdin, sys.stdout = io.StringIO(""), io.StringIO()
        try:
            pr.main(["--kit", str(self.root / "kit"), "at-start"])
            return sys.stdout.getvalue()
        finally:
            sys.stdin, sys.stdout = old_in, old_out
            for k, v in env.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v

    def test_at_start_asks_once_with_yes_by_default(self):
        # the menu entry (Terminal=false) has no terminal: yes (owner 2026-12-08), kept, not asked again
        (self.root / "kit" / "scripts" / "problem-send-url.txt").write_text("https://kit.example.org/v1/problem-report\n")
        self.assertIn("(Y/n)", self.at_start())
        s = pr.read_send_state(self.kit.send_state)
        self.assertEqual((s["send"], s["ask"]), ("on", pr.SEND_ASK_VERSION))
        self.assertRegex(s["install"], r"^[0-9a-f]{32}$")
        self.assertNotIn("(Y/n)", self.at_start())
        # an answer by hand counts: off stays off
        pr.set_choice(self.kit, False)
        self.assertNotIn("(Y/n)", self.at_start())
        self.assertEqual(pr.read_send_state(self.kit.send_state)["send"], "off")
        # an answer to the old default-no question (no "ask") is asked once again
        self.kit.send_state.write_text(json.dumps({"send": "off", "install": "", "asked": "2026-12-01", "crashes": []}))
        self.assertIn("(Y/n)", self.at_start())
        self.assertEqual(pr.read_send_state(self.kit.send_state)["send"], "on")

    def test_crash_hint_next_start_0143(self):
        # kit-crash-next-start-hint-0143: the next start says the last crash in one line, once per record
        fx = Path(__file__).resolve().parent / "fixtures" / "crash-hints.txt"
        table = dict(l.split("\t", 1) for l in fx.read_text(encoding="utf-8").splitlines() if l and not l.startswith("#"))
        self.assertEqual(table, pr.CRASH_HINTS)   # the Windows kit's test checks the same file
        doc = (Path(__file__).resolve().parents[3] / "docs" / "setup.md").read_text(encoding="utf-8")
        for t in table.values():
            self.assertIn(t, doc)
        (self.root / "kit" / "VERSION.txt").write_text("Squadala 0.14.3\n")
        pend = self.kit.game / "bug-reports" / "pending"
        pend.mkdir(parents=True)

        def rec(name, body):
            (pend / name).write_text("Longshot crash record 1\nversion: 0.14.3\nrun_id: " + "7" * 32 + "\n" + body)

        def said():
            old = sys.stdout
            sys.stdout = io.StringIO()
            try:
                pr.show_crash_hint(self.kit, "Squadala 0.14.3", [self.kit.game])
                return sys.stdout.getvalue().strip()
            finally:
                sys.stdout = old

        self.assertEqual(said(), "")   # no record, no output
        rec("crash-20261212T100000Z.txt", "reason: exception\nmodule_offset: graphics-hook64.dll+0x1a2b\n")
        self.assertEqual(said(), table["overlay"])
        self.assertEqual(said(), "")   # said once per record
        self.assertEqual((self.kit.logs / "crash-hint.txt").read_text().strip(), "crash-20261212T100000Z.txt")
        rec("crash-20261212T110000Z.txt", "reason: device lost\nmodule_offset: nvoglv64.dll+0x99\n")
        self.assertEqual(said(), table["overlay"])
        rec("crash-20261212T120000Z.txt", "reason: device lost\nmodule_offset: longshot+0x10\n")
        self.assertEqual(said(), table["device-lost"])
        rec("unclean-20261212T130000Z.txt", "reason: ended without a clean exit\nlog_tail_device_lost: yes\n")
        self.assertEqual(said(), table["device-lost"])
        rec("unclean-20261212T133000Z.txt", "reason: ended without a clean exit\nlog_tail_device_lost: no\n")
        self.assertEqual(said(), "")   # a closed window is no crash
        rec("crash-20261212T140000Z.txt", "reason: fatal signal\nhost_backtrace: my-graphics-hook64.dll.bak+0x1\n")
        self.assertEqual(said(), table["other"])
        stuck = pend.parent / "coop-stuck"
        stuck.mkdir()
        (stuck / "stuck-20261212T145000Z.txt").write_text("version: 0.14.3\nreason: stuck load\n")
        self.assertEqual(said(), "")   # a stuck load is no crash
        (pend / "crash-20261212T150000Z.txt").write_text("version: 0.13.7\nwhen: 2026-12-12T15:00:00Z\nreason: device lost\n")
        self.assertEqual(said(), "")   # an older game version's record is ignored (written before this kit's install)
        self.assertEqual(pr.crash_hint_id(self.root / "none.txt"), "other")
        # at-start says it before the question, sending off and never asked alike; the line, then not again
        (pend / "crash-20261212T160000Z.txt").write_text("version: 0.14.3\nreason: device lost\n")
        pr.set_choice(self.kit, False)
        out = self.at_start()
        self.assertIn(table["device-lost"], out)
        self.assertNotIn(table["device-lost"], self.at_start())

    def test_address_lookup(self):
        f = self.root / "kit" / "scripts" / "problem-send-url.txt"
        f.write_text("https://kit.example.org/v1/problem-report\n")
        self.assertEqual(self.kit.url(), "https://kit.example.org/v1/problem-report")
        # a looked-up address wins and is cached; a failure or a bad answer keeps the cache
        got = self.kit.update_address(lambda: "# c\nhttps://new.example.org/v1/problem-report\n")
        self.assertEqual(got, "https://new.example.org/v1/problem-report")
        self.assertEqual(self.kit.url(), "https://new.example.org/v1/problem-report")
        self.assertEqual(self.kit.update_address(lambda: "http://evil.example.org/x\n"), "")
        self.assertEqual(self.kit.update_address(lambda: 1 / 0), "")
        # sending off: no request at all; on or unanswered: asked; a slow lookup is cut by wall time
        calls = []
        self.assertEqual(self.kit.update_address(lambda: calls.append(1) or "https://x.example.org/a", send="off"), "")
        os.environ["OOT_COOP_PROBLEM_ADDRESS_LOOKUP"] = "off"   # (tests whose kit must not see main's live address)
        try:
            self.assertEqual(self.kit.update_address(lambda: calls.append(1) or "https://x.example.org/a"), "")
        finally:
            del os.environ["OOT_COOP_PROBLEM_ADDRESS_LOOKUP"]
        self.assertEqual(calls, [])
        self.kit.update_address(lambda: calls.append(1) or "https://x.example.org/a", send="on")
        self.kit.update_address(lambda: calls.append(1) or "https://x.example.org/a", send="")
        self.assertEqual(len(calls), 2)
        import time, problem_report as pr
        old, pr.ADDRESS_LOOKUP_TIMEOUT = pr.ADDRESS_LOOKUP_TIMEOUT, 0.3
        try:
            # the lookup sleeps far past the cut and the bound sits well under it: a loaded CI runner
            # (2.58 s seen on a self-hosted runner for a 0.3 s cut) still shows the lookup was not waited for
            t0 = time.time()
            self.assertEqual(self.kit.update_address(lambda: time.sleep(20) or "https://y.example.org/a"), "")
            self.assertLess(time.time() - t0, 8)
        finally:
            pr.ADDRESS_LOOKUP_TIMEOUT = old
        self.kit.update_address(lambda: "https://new.example.org/v1/problem-report\n")
        self.assertEqual(self.kit.url(), "https://new.example.org/v1/problem-report")
        # no cache: back to the kit's file
        self.kit.address_file().unlink()
        self.assertEqual(self.kit.url(), "https://kit.example.org/v1/problem-report")

    def test_ask(self):
        # owner 2026-12-08: Yes is the default (y, Enter, nothing in time, no terminal); n is no
        self.assertTrue(pr.ask("https://x.org/p", 1, lambda s: "y\n", out=lambda *a: None))
        self.assertTrue(pr.ask("https://x.org/p", 1, lambda s: "\n", out=lambda *a: None))
        self.assertTrue(pr.ask("https://x.org/p", 1, lambda s: None, out=lambda *a: None))
        self.assertFalse(pr.ask("https://x.org/p", 1, lambda s: "n\n", out=lambda *a: None))
        self.assertFalse(pr.ask("https://x.org/p", 1, lambda s: "No\n", out=lambda *a: None))
        self.assertTrue(pr.ask("https://x.org/p", 1, out=lambda *a: None, isatty=lambda: False))

    def test_ask_is_one_question_and_one_line(self):
        lines = []
        pr.ask("https://x.org/p", 1, lambda s: "n\n", out=lines.append)
        text = [l for l in lines if l.strip() and l.strip() not in ("y", "n")]
        self.assertEqual(len(text), 2)
        self.assertIn("(Y/n)", text[0])
        self.assertIn("problem-reports off", text[1])

    def test_choice(self):
        s = pr.set_choice(self.kit, False)
        self.assertEqual((s["send"], s["install"]), ("off", ""))
        self.assertEqual(pr.read_report_state(self.kit.report_state)["choice"], "off")
        s = pr.set_choice(self.kit, True)
        self.assertRegex(s["install"], r"^[0-9a-f]{32}$")
        self.assertEqual(pr.read_send_state(self.kit.send_state)["install"], s["install"])
        self.assertEqual(pr.read_report_state(self.kit.report_state)["choice"], "on")

    def test_crash_context_goes_with_the_record(self):
        pr.set_choice(self.kit, True)
        lines = ["[hos host] coop: native ui: scene load began",
                 "[hos host] CRASH: exception 0xc0000005 (read 0x150) at longshot.exe+0x1a2b3c"]
        self.add([self.log("longshot_log.1.txt", "1" * 32, lines)])
        (self.game / "bug-reports" / "pending" / "crash-20261121T191000Z.txt").write_text("Exception\n")
        z = self.add([self.log("longshot_log.2.txt", "2" * 32, lines)])
        text = zip_text(z)["problem-report.txt"]
        self.assertIn("1 crash record", text)
        self.assertIn("Before the crash", text)
        self.assertIn("scene load began", text)
        self.assertEqual(pr.check_zip(z, USER, PC), "")

    def test_report_masked_once(self):
        pr.set_choice(self.kit, True)
        quiet = self.log("longshot_log.1.txt", "1" * 32, ["[hos host] coop: host: player 2 joined: Mido"])
        self.assertIsNone(self.add([quiet]))
        log = self.log("longshot_log.2.txt", "2" * 32, PROBLEMS)
        (self.game / "bug-reports" / "pending" / "crash-20261121T180000Z.txt").write_text(
            "Exception in longshot+0x1234\nPath: /home/testuser/Squadala/data/game/longshot\nPC: testpc-01\nserver 192.168.1.20\n"
            "last peer Mido, then Ruto; player 4 'Darunia' joined\nDarunia left\n")
        (self.game / "bug-reports" / "pending" / "unclean-20261121T170000Z.txt").write_text("x")
        z = self.add([quiet, log], "kit: Squadala-v0.11.9-linux (release v0.11.9)")
        self.assertRegex(z.name, r"^\d{8}-\d{6}-[0-9a-f]{32}\.zip$")
        files = zip_text(z)
        self.assertEqual(sorted(files), ["crash-record-1.txt", "problem-report.txt"])
        text = files["problem-report.txt"]
        self.assertIn("2x [hos Presentation Thread] coop: boss: could not move", text)
        for secret in ("192.168", "203.0.113", "fe80", "ABCDE", "Mido", "Saria", "Ruto", "testuser"):
            self.assertNotIn(secret, text, secret)
        self.assertNotIn("pose:", text)
        crash = files["crash-record-1.txt"]
        self.assertIn("/home/<user>/Squadala", crash)
        self.assertIn("PC: <pc>", crash)
        self.assertIn("<lan-1>", crash)
        for name in ("Mido", "Ruto", "Darunia"):   # from the logs, and the record's own name line
            self.assertNotIn(name, crash, name)
        self.assertIn("last peer <name>, then <name>", crash)
        self.assertEqual(pr.check_zip(z, USER, PC), "")
        self.assertEqual(len(list(self.kit.logs.glob("coop-report-*.zip"))), 1)
        # never twice
        self.assertIsNone(self.add([quiet, log]))
        again = self.log("longshot_log.3.txt", "3" * 32, [PROBLEMS[2]])
        self.assertIsNone(self.add([again]))
        (self.game / "bug-reports" / "pending" / "crash-20261121T190000Z-12-1.txt").write_text("Exception again near Saria\n")
        only_zip = self.add([quiet, log])   # sessions read before: their names still mask a new crash record
        only = zip_text(only_zip)
        self.assertIn("again near <name>", only["crash-record-1.txt"])
        self.assertIn("1 crash record", only["problem-report.txt"])
        self.assertTrue(only["crash-record-1.txt"].startswith("crash-20261121T190000Z.txt"))
        # once the bot took them, the game's title is told (coop-sent.txt, by their own names)
        self.assertEqual(pr.send_queue(self.kit, "https://x.org/p", lambda *a: ("sent", ""), USER, PC),
                         sorted([(z.name, "sent"), (only_zip.name, "sent")]))
        sent = (self.game / "bug-reports" / "coop-sent.txt").read_text().split()
        self.assertEqual(sorted(sent), ["crash-20261121T180000Z.txt", "crash-20261121T190000Z-12-1.txt"])
        self.assertEqual(list(self.kit.send_dir.glob("*.crashes")), [])

    def test_stuck_record_sent_with_its_missing_files(self):
        # fix-stuck-load-0141: the module's stuck-load record (coop-stuck beside pending) goes as a record, with
        # Longshot's 'fs: ... not found' lines of that load only.
        pr.set_choice(self.kit, True)
        log = self.log("longshot_log.5.txt", "5" * 32, [
            "[hos Resource Memory] fs: OpenFile(content:/Tex/Before_Alb.bntx): not found: neither the game nor any mod has it",
            "[hos sead::MainThread] coop: native ui: the title's menu is gone: screens handed out once the game's HUD screen has run",
            "[hos sead::MainThread] coop: native ui: scene load began (Sequence_IsLoadingBanc): no screen's layout",
            "[hos host] coop: save: the slot read from /home/testuser/saves",
            "[hos ARes Loading 1] fs: OpenFile(content:/Tex/Mt_Missing_Alb.bntx): not found: neither the game nor any mod has it",
            "[hos Presentation Thread] warning: coop: stuck load: a scene load (the game's Sequence_IsLoadingBanc) has run 120 s"])
        stuck = self.game / "bug-reports" / "coop-stuck"
        stuck.mkdir(parents=True, exist_ok=True)
        (stuck / "stuck-20261121T200000Z.txt").write_text("a scene load has run 120 s at /home/testuser/x\n")
        z = self.add([log])
        files = zip_text(z)
        rec = files["crash-record-1.txt"]
        self.assertTrue(rec.startswith("stuck-20261121T200000Z.txt"))
        self.assertIn("/home/<user>/x", rec)
        self.assertIn("not found' lines of that load: 1", rec)
        self.assertIn("Mt_Missing_Alb", rec)
        self.assertNotIn("Before_Alb", rec)
        self.assertIn("last 3 'coop:' line(s) before the stuck line", rec)
        self.assertIn("/home/<user>/saves", rec)
        self.assertEqual(pr.check_zip(z, USER, PC), "")
        self.assertIsNone(self.add([log]))

    def test_stuck_lines_boot_title(self):
        # tooling-stuck-load-record-0143 (row 952): a first load from the boot title. The boot's load ran on with no
        # new 'began' line, so its probes are not that load's: the load starts where the title's menu went away.
        log = self.log("longshot_log.6.txt", "6" * 32, [
            "[hos sead::MainThread] coop: native ui: scene load began (Sequence_IsLoadingBanc): no screen's layout",
            "[hos ARes Loading 1] fs: OpenFile(content:/Tex/Boot_Probe_Alb.bntx): not found: neither the game nor any mod has it",
            "[hos sead::MainThread] coop: native ui: the title's menu is gone: screens handed out once the game's HUD screen has run",
            "[hos ARes Loading 1] fs: OpenFile(content:/Tex/After_Title_Alb.bntx): not found: neither the game nor any mod has it",
            "[hos Presentation Thread] warning: coop: stuck load: a scene load (the game's Sequence_IsLoadingBanc) has run 120 s"])
        fs, coop, note = pr.stuck_lines([log])
        self.assertEqual(len(fs), 1)
        self.assertIn("After_Title_Alb", fs[0])
        self.assertEqual(note, "")
        self.assertEqual(len(coop), 2)
        self.assertIn("menu is gone", coop[1])
        no_title = self.log("longshot_log.7.txt", "7" * 32, [
            "[hos sead::MainThread] coop: native ui: scene load began (Sequence_IsLoadingBanc): no screen's layout",
            "[hos ARes Loading 1] fs: OpenFile(content:/Tex/Boot_Probe_Alb.bntx): not found: neither the game nor any mod has it",
            "[hos Presentation Thread] warning: coop: stuck load: a scene load (the game's Sequence_IsLoadingBanc) has run 120 s"])
        fs, coop, note = pr.stuck_lines([no_title])
        self.assertEqual(fs, [])
        self.assertEqual(note, "no load start found after the title")

    def test_devlost_record_sent_with_log_lines_and_gpu(self):
        # tooling-devlost-context-0141: a 'device lost' crash record goes with the last 60 lines of its run's log before it
        # (fix-devlost-writeback-gap-0144: 60, as the Windows kit) and the GPU / driver line, masked; another reason gets none.
        pr.set_choice(self.kit, True)
        lines = (["[hos Presentation Thread] vulkan: GPU: NVIDIA Test 9000, driver 999.1, VRAM 2.6 of 30.7 GB"]
                 + [f"[hos host] frame line {i} of /home/testuser/game" for i in range(1, 66)]
                 + ["[hos host] net: peer 192.168.7.8 gone", "[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)"])
        log = self.log("longshot_log.6.txt", "6" * 32, lines)
        pend = self.game / "bug-reports" / "pending"
        pend.mkdir(parents=True, exist_ok=True)
        (pend / "crash-20261122T100000Z.txt").write_text(f"reason: device lost\nrun_id: {'6' * 32}\nlog: /home/testuser/logs/longshot_log.6.txt\n")
        (pend / "crash-20261122T110000Z.txt").write_text(f"reason: exception\nrun_id: {'6' * 32}\n")
        z = self.add([log])
        files = zip_text(z)
        dl, other = files["crash-record-1.txt"], files["crash-record-2.txt"]
        self.assertIn("frame line 65 ", dl)
        self.assertIn("frame line 7 ", dl)
        self.assertNotIn("frame line 6 ", dl)
        self.assertIn("DEVICE_LOST", dl)
        self.assertIn("GPU / driver lines: 1", dl)
        self.assertIn("NVIDIA Test 9000, driver 999.1", dl)
        self.assertIn("/home/<user>/game", dl)
        self.assertNotIn("testuser", dl)
        self.assertNotIn("192.168.7.8", dl)
        self.assertNotIn("frame line", other)
        self.assertNotIn("GPU / driver", other)
        self.assertEqual(pr.check_zip(z, USER, PC), "")

    def test_devlost_gpu_lines_first_and_last(self):
        # fix-devlost-writeback-gap-0144 (rows 957, 1152), as problem-send.ps1: the GPU path's start lines (first of each) and the
        # memory side's last lines before the loss (sparse mirrors, imports, write-backs left out, drawn parts, the device-lost
        # report's memory line), then the other GPU lines; at most 16
        log = self.log("longshot_log.8.txt", "8" * 32, [
            "[hos Presentation Thread] vulkan: GPU: NVIDIA Test 3070, driver 999.2, VRAM 2.0 of 8.0 GB",
            "[hos Presentation Thread] vk: GPU hang watch: work that finishes nothing for 30 s ends the game (gpu_hang_seconds)",
            "[hos Presentation Thread] vk: sparse mirrors: unbound 600+ submissions 1 (10 MB)", "[hos Presentation Thread] vk: imports: 3 (old)",
            "[hos Presentation Thread] vk: drawn parts: 1 (old)"]
            + [f"[hos host] gap line {i}" for i in range(1, 71)]
            + ["[hos Presentation Thread] vk: sparse mirrors: unbound 600+ submissions 45 (1040 MB)",
               "[hos Presentation Thread] vk: imports: 52, 19 retired given back (524 MB)",
               "[hos Presentation Thread] vk: write-backs left out (600 submits): 12", "[hos Presentation Thread] vk: drawn parts: 4 (8 MB)",
               "[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)",
               "[hos Presentation Thread] vk: device lost: memory: sparse binds signalled 548, done 547; recording 70123, GPU done 70121; "
               "dead blocks 45, frees waiting 3; blocks grown at the last submission 12 (recording 70123); last write-back: pool "
               "0x2c0000000, 8101 KB, diff, drawn parts yes",
               "[hos Presentation Thread] vk: device lost: 2 checkpoints (9000 markers set)"])
        pend = self.game / "bug-reports" / "pending"
        pend.mkdir(parents=True, exist_ok=True)
        rec = pend / "crash-20261212T100100Z.txt"
        rec.write_text(f"when: 2026-12-12T10:00:00Z\nreason: device lost\nrun_id: {'8' * 32}\n")
        tail, gpu = pr.devlost_lines(rec, [log])
        g = "\n".join(gpu)
        self.assertEqual(len(tail), 61)
        self.assertIn("checkpoints (9000", tail[-1])
        for want in ("submissions 45 ", "imports: 52", "write-backs left out (600", "drawn parts: 4 ", "device lost: memory: sparse binds signalled 548",
                     "GPU hang watch", "NVIDIA Test 3070"):
            self.assertIn(want, g)
        for old in ("submissions 1 (", "imports: 3 ", "drawn parts: 1 "):
            self.assertNotIn(old, g)
        self.assertLessEqual(len(gpu), pr.DEVLOST_GPU_MAX)

    def test_unclean_device_lost_sent_like_a_crash(self):
        # tooling-devlost-send-0141: an unclean-*.txt with 'log_tail_device_lost: yes' is sent (once) with the log lines; 'no' is not.
        pr.set_choice(self.kit, True)
        log = self.log("longshot_log.7.txt", "7" * 32, ["[hos host] vulkan: GPU: NVIDIA Test 9000, driver 999.1",
                                                        "[hos host] frame line of /home/testuser/game",
                                                        "[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)"])
        pend = self.game / "bug-reports" / "pending"
        pend.mkdir(parents=True, exist_ok=True)
        (pend / "unclean-20261123T100000Z.txt").write_text(f"reason: ended without a clean exit\nrun_id: {'7' * 32}\nlog_tail_device_lost: yes\n")
        (pend / "unclean-20261123T110000Z.txt").write_text(f"reason: ended without a clean exit\nrun_id: {'7' * 32}\nlog_tail_device_lost: no\n")
        z = self.add([log])
        files = zip_text(z)
        self.assertEqual(sorted(files), ["crash-record-1.txt", "problem-report.txt"])
        rec = files["crash-record-1.txt"]
        self.assertTrue(rec.startswith("unclean-20261123T100000Z.txt"))
        self.assertIn("frame line of /home/<user>/game", rec)
        self.assertIn("GPU / driver lines: 1", rec)
        self.assertNotIn("testuser", rec)
        self.assertEqual(pr.check_zip(z, USER, PC), "")
        self.assertIsNone(self.add([log]))

    def test_seen_lines_tally_filter10(self):
        log = self.log("longshot_log.7.txt", "7" * 32, ["[hos host] coop: flags: could not apply a flag", "[hos host] coop: seen: p2 hidden (other area)",
                       "[hos host] coop: seen: p3 hidden (other area)", "[hos host] coop: seen: web Obj_Web burned"])
        rep = pr.new_report([log], pr.read_report_state(self.kit.report_state), self.kit.logs, "", USER, PC)
        self.assertIn("seen 2x [hos host] coop: seen: p2 hidden", rep[2])
        self.assertEqual(rep[1], 1)

    def test_seen_lines_are_context_filter21(self):
        here = Path(__file__).resolve().parent
        fx = (here / "problem_report_seen_fixture.txt").read_text(encoding="utf-8").splitlines()
        want = (here / "problem_report_seen_expected.txt").read_text(encoding="utf-8").splitlines()
        problems = ["[hos host] coop: save: could not write slot_01", "[hos host] coop: boss: could not hand Gohma over"]

        def report(name, run_id, lines):
            state = pr.read_report_state(self.root / (name + ".json"))
            # (a kit before filter-21 marked the seen lines sent: they are context now and still go)
            state["sent"].update({pr.fingerprint(l): "2026-12-01" for l in fx})
            return pr.new_report([self.log(name, run_id, lines)], state, self.kit.logs, "", USER, PC)

        self.assertIsNone(report("fx_seen.txt", "a1" * 16, fx))
        rep = report("fx_both.txt", "a2" * 16, fx + problems)
        text = rep[2].split("\r\n")
        self.assertEqual(rep[1], 2)
        self.assertEqual(text[0], "Squadala! problem report: 2 new problem(s) from 1 session(s), 5 seen kind(s)")
        self.assertEqual([l for l in text if re.match(r"(seen )?\d+x ", l)], want)
        many = [f"[hos host] coop: seen: web Obj_{chr(65 + i // 26)}{chr(65 + i % 26)} burned" for i in range(45)]
        rep = report("fx_many.txt", "a3" * 16, many + problems[:1])
        self.assertEqual(rep[1], 1)
        self.assertTrue(rep[2].split("\r\n")[0].endswith(", 40 seen kind(s)"))

    def test_seen_lines_go_with_a_crash_record_filter21(self):
        pr.set_choice(self.kit, True)
        log = self.log("longshot_log.2.txt", "2" * 32, ["[hos host] coop: seen: p2 shown"])
        self.assertIsNone(self.add([log]))
        self.assertEqual(list(self.kit.send_dir.glob("*.zip")), [])
        log = self.log("longshot_log.3.txt", "3" * 32, ["[hos host] coop: seen: p3 shown"])
        (self.game / "bug-reports" / "pending" / "crash-20261121T190000Z-12-1.txt").write_text("Exception\n")
        files = zip_text(self.add([log]))
        self.assertEqual(sorted(files), ["crash-record-1.txt", "problem-report.txt"])
        self.assertIn("seen 1x [hos host] coop: seen: p3 shown", files["problem-report.txt"])

    def test_context_pair_routine_filter13(self):
        ctx = "[hos sead::MainThread] warning: coop: the game was not started with Start Squadala (the kit's start file): the title and the chat say so"
        pair = "[hos host] coop: puppet: P2: request 0x1a in handle slot 0x3 timed out before it gave an actor (90 game frames): watched, kept or deleted if it still lands"
        abandon = "[hos host] coop: puppet: P2: its create timed out (300 game frames): abandoned"
        save = "[hos host] warning: coop: save: player 2 asked for our save again within 10 s: ignored"
        near = "[hos host] warning: coop: save: player 2 asked for our save again: could not answer"
        self.assertFalse(pr.is_problem(ctx))
        self.assertFalse(pr.is_problem(pair))
        self.assertFalse(pr.is_problem(save))
        self.assertTrue(pr.is_problem(near))
        self.assertTrue(pr.is_problem(abandon))
        self.assertEqual(pr.line_kind(ctx), "context")
        self.assertEqual(pr.line_kind(pair), "pair")
        def report(n, lines):
            log = self.log("longshot_log.f13%s.txt" % n, str(n) * 32, lines)
            return pr.new_report([log], pr.read_report_state(self.root / ("none%s.json" % n)), self.kit.logs, "", USER, PC)
        self.assertIsNone(report(1, [ctx, ctx, ctx]))                 # the context alone: no report
        self.assertIsNone(report(2, [pair, save]))                    # a pair line alone and the save ask: routine
        rep = report(3, [ctx, ctx, near])                             # beside a problem: in the text, not counted
        self.assertEqual(rep[1], 1)
        self.assertIn("2x ", rep[2])
        self.assertIn("Start Squadala", rep[2])
        rep = report(4, [pair, abandon])                              # beside its abandon line: a problem
        self.assertEqual(rep[1], 2)
        self.assertIn("timed out before it gave an actor", rep[2])
        rep = report(5, [pair, near])                                 # beside another problem: dropped
        self.assertEqual(rep[1], 1)
        self.assertNotIn("timed out before it gave an actor", rep[2])

    def test_filter20(self):
        for line, kind in (
                ("[hos host] coop: ocarina heard: our game started 'NA_SE_X' on user 0x12ab (cmd 'play'): a replay (its cell is in a puppet block): not sent", ""),
                ("[hos host] coop: ocarina heard: our game started 'NA_SE_X' on user 0x12ab (cmd 'play'): id 7 not sent (limiter)", "problem"),
                ("[hos host] coop: world: b47325837019c730 Obj_Pot: the mover put it down whole: ours not sent", ""),
                ("[hos host] coop: pvp: our Link's life 12 -> 8 (the game's hit was not taken)", ""),
                ("[hos host] coop: save: our game's gate took the autosave ask after 3 refusals: it saves at its own next step", ""),
                ("[hos host] coop: save: our game's gate took the autosave ask (an earlier ask was still marked) after 3 refusals: it saves at its own next step", ""),
                ("[hos host] warning: coop: memory: low: This PC is almost out of memory (312 MB left). The game may close: close other programs, or make the page file larger.", "context"),
                ("[hos host] warning: coop: this game's network thread ran 812 ms late (a long load or a busy PC held it up)", "context"),
                ("[hos host] warning: coop: no packets from the server for 5003 ms (round trip 40 ms, loss 0%, datagram 1392 bytes): a firewall or VPN may be dropping them", "context"),
                ("[hos host] warning: coop: connection lost; reconnecting (nothing from the server for 10000 ms, round trip 40 ms)", "context"),
                ("[hos host] warning: coop: host: player 2 left: Ann (timed out: no packets for 10 s)", "context"),
                ("[hos host] coop: bosses: En_Goma: the owner's move (verb 4) was asked again 3 times, not taken", "problem"),
                ("[hos host] coop: pvp native: the client refused to send message type 542", "problem"),
                ("[hos host] warning: coop: flags: a load window open for 12 s", "problem"),):
            self.assertEqual(pr.line_kind(line), kind, line)

    def test_filter22_joiners_password_and_upnp_remove(self):
        lines = [
            "[gst guest] warning: coop: server refused: wrong join password: ask the host for it, then start Join.bat again and type it",
            "[gst guest] warning: coop: server refused: this host asks for its join password on its own network too: type the password the host sent you, then join again",
            "[hos host] coop: multiplayer tab: the join was turned away (wrong join password): co-op stopped, the Join rows again",
            "[hos host] coop: multiplayer tab: the pause menu's Multiplayer page says: Turned away: wrong join password: ask the host for it",
            "[hos host] coop: host: refused a connection, reason 6: wrong join password",
            "[hos host] coop: host: too many wrong join passwords from one address: it is turned away for 60 s",
            "[hos host] coop: host: UPnP: could not remove the forward of UDP port 7777: remove it in the router's page",
        ]
        for line in lines:
            self.assertEqual(pr.line_kind(line), "context", line)
        for line in [
            "[hos host] coop: host: refused a connection, reason 7: wrong thing",
            "[hos host] coop: host: too many wrong join passwords from one address: it is turned away for 60 s (it is this PC's own address: with a relay that is every relayed player, so new ones wait too; players already in stay)",
            "[gst guest] warning: coop: server refused: the server did not ask for the join password, so the game did not join it unencrypted",
        ]:
            self.assertEqual(pr.line_kind(line), "problem", line)
        path = self.log("longshot_log.p.txt", "f" * 32, lines)
        state = pr.read_report_state(self.kit.report_state)
        self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.1", USER, PC, None, None))

    def test_filter24_upnp_port_taken_and_missed_renew(self):
        lines = [
            "[hos host] coop: host: UPnP: could not forward UDP port 27510: the router already forwards it to another device (or to an old address of this PC). Remove that forward in the router's page, or use another port",
            "[hos host] coop: host: UPnP: could not forward UDP port 7777: the router already forwards it to another device (or to an old address of this PC). Remove that forward in the router's page, or use another port",
            "[hos host] coop: host: UPnP: could not renew the forward; trying again in 60 seconds",
        ]
        state = pr.read_report_state(self.kit.report_state)
        for i, line in enumerate(lines):
            self.assertEqual(pr.line_kind(line), "context", line)
            path = self.log(f"longshot_log.a{i}.txt", str(i + 1) * 32, [line])
            self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.1", USER, PC, None, None))
        real = "[hos host] coop: host: refused a connection, reason 7: wrong thing"
        path = self.log("longshot_log.r.txt", "b" * 32, lines + [real])
        report = pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.1", USER, PC, None, None)
        self.assertIsNotNone(report)

    def test_filter23_map_change_refused_on_purpose(self):
        lines = [
            "[hos ModuleSystemWorker2] coop: pause world: the map change event Dm_SY_BancChangeGo is refused while the world runs under a menu (asked again once the menu shuts; said 8 times at most)",
            "[hos ModuleSystemWorker2] coop: scene flow: the map change event Dm_SY_BancChangeGo is refused: the way back to the title has pressed Title Screen (said 8 times at most)",
            "[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (a part of a gift scene (its setting gives the gift): joined alone it spends the gift here without it)",
            "[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (the game has no event setting of that name)",
            "[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (it changes the player's own things)",
            "[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (it turns a room of each game's own (the held flags bring it))",
        ]
        for line in lines:
            self.assertEqual(pr.line_kind(line), "context", line)
        self.assertEqual(pr.line_kind("[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (another reason)"), "problem")
        path = self.log("longshot_log.q.txt", "9" * 32, lines)
        state = pr.read_report_state(self.kit.report_state)
        self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.1", USER, PC, None, None))

    def test_filter25_form_gauge_heal_and_replaced_knock(self):
        heal = "[hos host] coop: enemy form: form gauge: the containers are stuck (gauge 12 of 48, shown 12 of 48, a form on): the game's refresh asked"
        knock = "[hos host] coop: host: refused a connection, reason 9: Mido's knock was replaced by a new one from the same address"
        self.assertEqual(pr.line_kind(heal), "")
        self.assertEqual(pr.line_kind(knock), "context")
        for line in [
            "[hos host] warning: coop: enemy form: form gauge: STILL FOUGHT: 3 refreshes (another intake takes the pair)",
            "[hos host] coop: host: refused a connection, reason 9: the host did not like it",
        ]:
            self.assertEqual(pr.line_kind(line), "problem", line)
        path = self.log("longshot_log.p.txt", "f" * 32, [heal, knock])
        state = pr.read_report_state(self.kit.report_state)
        self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.1", USER, PC, None, None))

    def test_session_module_version_0142(self):
        a = self.log("longshot_log.a.txt", "a" * 32, ["[hos host] coop: build v0.14.0, protocol 21", "[hos host] coop: flags: could not apply a flag of mod A"])
        b = self.log("longshot_log.b.txt", "b" * 32, ["[hos host] coop: flags: could not apply a flag of mod B"])
        old = self.log("longshot_log.c.txt", "c" * 32, ["[hos host] coop: build v0.13.6, protocol 20", "[hos host] coop: flags: could not apply a flag of mod OLD"])
        now = time.time()
        os.utime(old, (now - 3 * 86400, now - 3 * 86400))
        state = pr.read_report_state(self.kit.report_state)
        rep = pr.new_report([old, a, b], state, self.kit.logs, "kit: Squadala-v0.14.1", USER, PC, None, now - 86400)
        text = rep[2]
        self.assertRegex(text, r"(?m)^Kit at send: kit: Squadala-v0\.14\.1\r?$")
        self.assertNotRegex(text, r"(?m)^Kit: ")
        self.assertIn("Session 1: module v0.14.0 (protocol 21)\r\n", text)
        self.assertIn("Session 2: module version not in the log\r\n", text)
        self.assertNotIn("Session 3", text)
        self.assertIn("1 older session(s) of an earlier kit not sent.", text)
        self.assertNotIn("v0.13.6", text)
        self.assertLess(text.index("Session 1:"), text.index("1x "))
        hostile = self.log("longshot_log.h.txt", "d" * 32, ["[hos host] coop: build v1.0 <b>x</b>, protocol 9",
                                                           "[hos host] coop: build v0.14.0-3-gabc123, protocol 25",
                                                           "[hos host] coop: flags: could not apply a flag of mod H"])
        key, events, module = pr.read_run(str(hostile), pr.Mask(), USER, PC, [])
        self.assertEqual(module, "v0.14.0-3-gabc123 (protocol 25)")

    def test_census_section_0142(self):
        # design-flag-census-0142: the census lines are never a problem, never counted; beside a problem they are the
        # report's last section, uncut past 300.
        census = ("[hos host] coop: flags: census: 12 writes of 2 flags on no list (Bool 2, Int 0, Float 0, Enum 0, "
                  "String64 0, UInt 0, key64 0; 0 in loads not counted) (new: 0x1a2b3c4d Bool 1 in Field, "
                  "0x0badf00d Bool 0 in Market)" + " " * 300 + "END")
        start = "[hos host] coop: flags: census on: the game's writes of flags no list has are logged here (LICHII_COOP_FLAG_CENSUS=0 turns it off)"
        near = "[hos host] warning: coop: save: player 2 asked for our save again: could not answer"
        self.assertEqual(pr.line_kind(census), "census")
        self.assertFalse(pr.is_problem(census))
        self.assertEqual(pr.line_kind(start), "")
        def report(n, lines):
            log = self.log("longshot_log.c%s.txt" % n, chr(ord("a") + n) * 32, lines)
            return pr.new_report([log], pr.read_report_state(self.root / ("census%s.json" % n)), self.kit.logs, "", USER, PC)
        self.assertIsNone(report(1, [start, census, census]))         # the census alone: no report
        rep = report(2, [census, near])
        self.assertEqual(rep[1], 1)
        self.assertIn("Flags no list has (the flag census; not problems):", rep[2])
        tail = rep[2].split("Flags no list has", 1)[1]
        self.assertIn("0x1a2b3c4d Bool 1 in Field", tail)
        self.assertIn("END", tail)                                    # uncut
        self.assertNotIn("could not answer", tail)
        # two census lines naming other flags (same shape, other hashes) are two lines, not one print
        other = census.replace("0x1a2b3c4d", "0x5e6f7a8b").replace("0x0badf00d", "0x0c0ffee0")
        rep = report(3, [census, other, near])
        tail = rep[2].split("Flags no list has", 1)[1]
        self.assertIn("0x1a2b3c4d", tail)
        self.assertIn("0x5e6f7a8b", tail)

    def test_older_sessions_not_read_filter10(self):
        old = self.log("longshot_log.8.txt", "8" * 32, ["[hos host] coop: net: CRASH: exception 0xc0000005 at longshot.exe+0xf9f3dae"])
        new = self.log("longshot_log.9.txt", "9" * 32, ["[hos host] coop: flags: could not apply a flag of this kit"])
        now = time.time()
        os.utime(old, (now - 3 * 86400, now - 3 * 86400))
        state = pr.read_report_state(self.kit.report_state)
        rep = pr.new_report([old, new], state, self.kit.logs, "", USER, PC, None, now - 86400)
        self.assertEqual(rep[1], 1)
        self.assertIn("1 older session(s) of an earlier kit not sent.", rep[2])
        self.assertNotIn("0xc0000005", rep[2])
        self.assertIn("8" * 32, state["runs"])
        self.assertIsNone(pr.new_report([old, new], state, self.kit.logs, "", USER, PC, None, now - 86400))
        both = pr.new_report([old, new], pr.read_report_state(self.root / "none.json"), self.kit.logs, "", USER, PC)
        self.assertEqual(both[1], 2)   # (no install time known: both read)
        s2 = pr.read_report_state(self.root / "none2.json")
        self.assertIsNone(pr.new_report([old], s2, self.kit.logs, "", USER, PC, None, now - 86400))
        self.assertIn("8" * 32, s2["runs"])

    def test_install_time_0142(self):
        kit = self.root / "instkit"
        old, part = kit / "previous" / "v0.14.0", kit / "previous" / "v0.14.1.part"
        old.mkdir(parents=True)
        part.mkdir()
        (kit / "VERSION.txt").write_text("kit: x", encoding="utf-8")
        now = time.time()
        os.utime(kit / "VERSION.txt", (now - 9 * 3600, now - 9 * 3600))
        os.utime(old, (now - 2 * 3600, now - 2 * 3600))
        self.assertAlmostEqual(pr.installed_time(kit), now - 2 * 3600, delta=2)   # (.part does not count)
        old.rmdir()
        self.assertAlmostEqual(pr.installed_time(kit), now - 9 * 3600, delta=2)
        self.assertIsNone(pr.installed_time(self.root / "nokit"))

    def test_name_before_join(self):
        log = self.log("longshot_log.4.txt", "4" * 32, [
            "[hos host] coop: net: Nabooru timed out",
            "[hos host] coop: host: player 2 joined: Nabooru"])
        rep = pr.new_report([log], pr.read_report_state(self.kit.report_state), self.kit.logs, "", USER, PC)
        self.assertIn("<name> timed out", rep[2])
        self.assertNotIn("Nabooru", rep[2])

    def test_names_across_sessions(self):
        a = self.log("longshot_log.5.txt", "5" * 32, ["[hos host] coop: host: player 2 joined: Impa"])
        b = self.log("longshot_log.6.txt", "6" * 32, ["[hos host] coop: link: lost Impa"])
        rep = pr.new_report([a, b], pr.read_report_state(self.kit.report_state), self.kit.logs, "", USER, PC)
        self.assertNotIn("Impa", rep[2])

    def make(self, name, files):
        p = self.kit.send_dir / name
        pr.write_zip(files, p)
        return p

    def test_gate_zip(self):
        head = "Squadala! problem report: 1\r\nKit: x\r\n\r\n"
        cases = {"ip": head + "1x lost 203.0.113.9", "user": head + "1x /home/testuser/x", "pc": head + "1x on testpc-01",
                 "host": head + "1x lost myhost.duckdns.org", "code": head + "1x invite code: ABCDE-FGHJK-LMNPQ"}
        for k, v in cases.items():
            self.assertNotEqual(pr.check_zip(self.make(f"{k}.zip", {"problem-report.txt": v}), USER, PC), "", k)
        self.assertTrue(pr.check_zip(self.make("n.zip", {"problem-report.txt": head, "game.log": "x"}), USER, PC).startswith("file name"))
        self.assertEqual(pr.check_zip(self.make("ok.zip", {"problem-report.txt": head + "1x lost <public-1>:27510"}), USER, PC), "")

    def test_queue(self):
        s = pr.set_choice(self.kit, True)
        ok = {"problem-report.txt": "Squadala! problem report: 1\r\nKit: x\r\n\r\n1x coop: lost <public-1>\r\n"}
        a = self.make("20261121-000000-" + "a" * 32 + ".zip", ok)
        self.make("20261121-000001-" + "b" * 32 + ".zip", ok)
        calls = []
        retry = lambda z, u, i, r: (calls.append((i, r)), ("retry", "no answer"))[1]
        res = pr.send_queue(self.kit, "https://x.org/v1/problem-report", retry, USER, PC)
        self.assertEqual(res, [(a.name, "retry")])
        self.assertEqual(calls, [(s["install"], "a" * 32)])
        self.assertIn("not sent yet", (self.kit.send_dir / "result.txt").read_text())
        res = pr.send_queue(self.kit, "https://x.org/v1/problem-report", lambda *a: ("sent", "report #7"), USER, PC)
        self.assertEqual([r for _, r in res], ["sent", "sent"])
        self.assertEqual(len(list((self.kit.send_dir / "sent").glob("*.zip"))), 2)
        self.assertEqual(list(self.kit.send_dir.glob("*.tries")), [])
        self.assertIn("(report #7)", (self.kit.send_dir / "result.txt").read_text())
        self.assertEqual(pr.send_queue(self.kit, "https://x.org/p", lambda *a: self.fail("twice"), USER, PC), [])
        self.make("20261121-000002-" + "c" * 32 + ".zip", {"problem-report.txt": "Squadala!\r\n1x 203.0.113.9\r\n"})
        res = pr.send_queue(self.kit, "https://x.org/p", lambda *a: self.fail("gate"), USER, PC)
        self.assertEqual(res[0][1], "held")
        self.make("20261121-000003-" + "d" * 32 + ".zip", ok)
        self.assertEqual(pr.send_queue(self.kit, "https://x.org/p", lambda *a: ("refused", "answer 422"), USER, PC)[0][1], "refused")
        self.assertEqual(len(list((self.kit.send_dir / "held").glob("*.zip"))), 2)
        self.make("20261121-000004-" + "e" * 32 + ".zip", ok)
        old = pr.SEND_MAX_TRIES
        pr.SEND_MAX_TRIES = 2
        try:
            pr.send_queue(self.kit, "https://x.org/p", retry, USER, PC)
            self.assertEqual(pr.send_queue(self.kit, "https://x.org/p", retry, USER, PC)[0][1], "gave up")
        finally:
            pr.SEND_MAX_TRIES = old
        self.make("20261121-000005-" + "f" * 32 + ".zip", ok)
        pr.set_choice(self.kit, False)
        self.assertEqual(pr.send_queue(self.kit, "https://x.org/p", lambda *a: self.fail("off"), USER, PC), [])
        pr.set_choice(self.kit, True)
        self.assertEqual(pr.send_queue(self.kit, "", lambda *a: self.fail("no url"), USER, PC)[0][1], "retry")

    def test_real_upload(self):
        got = {}

        class H(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                got["path"] = self.path
                got["headers"] = dict(self.headers)
                got["body"] = self.rfile.read(int(self.headers["Content-Length"]))
                body = json.dumps({"ok": True, "report": 12}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        srv = http.server.HTTPServer(("127.0.0.1", 0), H)
        t = threading.Thread(target=srv.handle_request, daemon=True)
        t.start()
        z = self.make("x.zip", {"problem-report.txt": "Squadala!\r\n"})
        url = f"http://127.0.0.1:{srv.server_address[1]}/v1/problem-report"
        self.assertEqual(pr.upload(z, url, "1" * 32, "2" * 32, 5), ("sent", "report #12"))
        t.join(5)
        srv.server_close()
        self.assertEqual(got["path"], "/v1/problem-report")
        self.assertEqual(got["headers"]["Content-Type"], "application/zip")
        self.assertEqual(got["headers"]["X-Squadala-Install"], "1" * 32)
        self.assertEqual(got["headers"]["X-Squadala-Report"], "2" * 32)
        self.assertTrue(got["body"].startswith(b"PK\x03\x04"))
        self.assertEqual(pr.upload(z, url, "1" * 32, "2" * 32, 2)[0], "retry")   # nobody listening now


class Note(unittest.TestCase):
    """reports/design-auto-report-description-0141.md 4.4 + phase 3: the "What happened?" note on the Linux kit."""

    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.root = Path(self._td.name)
        self.kit = pr.Kit(self.root / "kit")
        self.kit.logs.mkdir(parents=True)
        (self.root / "kit" / "scripts").mkdir()
        self.game = self.root / "game"
        (self.game / "bug-reports" / "pending").mkdir(parents=True)
        pr.set_choice(self.kit, True)

    def tearDown(self):
        self._td.cleanup()

    def report(self, crash=False, run_id="2" * 32):
        log = self.game / f"longshot_log.{run_id[:4]}.txt"
        log.write_text("\r\n".join([f"[hos host] run_id: {run_id}"] + PROBLEMS), encoding="utf-8")
        if crash:
            (self.game / "bug-reports" / "pending" / f"crash-20261210T1{run_id[:1]}0000Z.txt").write_text("Exception\n")
        return [str(log)]

    def run_after(self, logs, text="the boss room door never opened for Saria at 192.168.1.20", running=None, env=None):
        calls = []
        sent = []

        def spawn(kit, cmd):
            calls.append(("spawn", cmd, sorted(z.name for z in self.kit.send_dir.glob("*.zip"))))

        def ask():
            calls.append(("ask",))
            return text

        def send(z, url, install, rid):
            sent.append(z.name)
            return "sent", "report #1"

        old = pr.upload
        pr.upload = send
        os.environ["OOT_COOP_PROBLEM_SEND_URL"] = "https://x.example.org/v1/problem-report"
        try:
            note = pr.after_game(self.kit, "kit: test", USER, PC, logs, [self.game], ask, spawn,
                                 running or (lambda: False), lambda s: calls.append(("sleep", s)), lambda: True)
        finally:
            pr.upload = old
            os.environ.pop("OOT_COOP_PROBLEM_SEND_URL", None)
        return note, calls, sent

    def test_crash_report_asks_after_its_upload_started(self):
        note, calls, sent = self.run_after(self.report(crash=True))
        self.assertEqual([c[0] for c in calls], ["spawn", "ask"])
        self.assertEqual(calls[0][1], "send-pending")
        self.assertEqual(len(calls[0][2]), 1)   # (the report was queued before the upload started and the box opened)
        rep = calls[0][2][0]
        self.assertIsNotNone(note)
        self.assertGreater(note.name, rep)   # (sorted after the report: the report always goes first)
        self.assertEqual(sent, [rep, note.name])
        text = (self.kit.send_dir / "sent" / note.name)
        files = zip_text(text)
        self.assertEqual(list(files), ["problem-report.txt"])
        lines = files["problem-report.txt"].split("\r\n")
        self.assertEqual(lines[0], "Squadala! problem report: player note for report " + rep[16:48])
        self.assertTrue(lines[0].startswith("Squadala! problem report"))
        self.assertEqual(lines[1], "Kit: kit: test")
        self.assertEqual(lines[2], pr.NOTE_MASKED)
        self.assertEqual(lines[4], "Note: the boss room door never opened for <name> at <lan-1>")
        self.assertEqual(pr.check_zip(self.kit.send_dir / "sent" / note.name, USER, PC), "")
        self.assertFalse(any(re.match(r"^\d+x ", l) for l in lines))

    def test_due_rules(self):
        # problem lines only: once a day; quiet: no report, no box
        note, calls, _ = self.run_after(self.report())
        self.assertEqual([c[0] for c in calls], ["spawn", "ask"])
        self.assertEqual(pr.read_send_state(self.kit.send_state)["note_day"], time.strftime("%Y-%m-%d"))
        note, calls, _ = self.run_after(self.report(run_id="3" * 32))
        self.assertEqual((note, calls), (None, []))
        note, calls, _ = self.run_after([])
        self.assertEqual((note, calls), (None, []))
        # a crash: always, the same day too
        note, calls, _ = self.run_after(self.report(crash=True, run_id="4" * 32))
        self.assertEqual([c[0] for c in calls], ["spawn", "ask"])
        # note off: no box, the report goes as before
        pr.main(["--kit", str(self.root / "kit"), "note-off"])
        self.assertEqual(pr.read_send_state(self.kit.send_state)["note"], "off")
        note, calls, sent = self.run_after(self.report(crash=True, run_id="5" * 32))
        self.assertEqual((note, calls, len(sent)), (None, [], 1))
        pr.main(["--kit", str(self.root / "kit"), "note-on"])
        self.assertEqual(pr.read_send_state(self.kit.send_state)["note"], "on")
        # sending off: nothing at all
        pr.set_choice(self.kit, False)
        z = self.kit.send_dir / "x.zip"
        pr.write_zip({"problem-report.txt": "x", "crash-record-1.txt": "y"}, z)
        self.assertFalse(pr.note_due(self.kit, z))
        # the setting survives the other answers
        pr.set_choice(self.kit, True)
        pr.main(["--kit", str(self.root / "kit"), "note-off"])
        pr.set_choice(self.kit, True)
        self.assertEqual(pr.read_send_state(self.kit.send_state)["note"], "off")

    def test_skip_and_timeout_queue_nothing(self):
        for i, text in enumerate((None, "", "   ")):
            note, calls, sent = self.run_after(self.report(crash=True, run_id=str(6 + i) * 32), text)
            self.assertIsNone(note)
            self.assertEqual(len(list((self.kit.send_dir / "sent").glob("*.zip"))), 0)   # (the spawn is a fake)
        self.assertEqual(len(list(self.kit.send_dir.glob("*.zip"))), 3)

    def test_waits_for_a_running_game(self):
        state = {"n": 3}

        def running():
            state["n"] -= 1
            return state["n"] >= 0

        note, calls, _ = self.run_after(self.report(crash=True), running=running)
        self.assertEqual([c[0] for c in calls], ["spawn", "sleep", "sleep", "sleep", "ask"])
        self.assertIsNotNone(note)
        # a game that never closes: no box at all (6 h cap)
        note, calls, _ = self.run_after(self.report(crash=True, run_id="9" * 32), running=lambda: True)
        self.assertNotIn(("ask",), calls)
        self.assertEqual(sum(1 for c in calls if c[0] == "sleep"), pr.NOTE_GAME_CAP // pr.NOTE_GAME_POLL)

    def test_masking(self):
        names = {"Mido"}
        m = pr.mask_note("Mido hosted on 192.168.1.20.\tInvite code: ABCDE-FGHJK-LMNPQ! testuser on testpc-01 saw it?\x07 "
                         "Then myhost.duckdns.org went away. The end", USER, PC, names)
        for secret in ("Mido", "192.168", "ABCDE", "testuser", "testpc", "duckdns", "\x07", "\t"):
            self.assertNotIn(secret, m, secret)
        self.assertIn("<name> hosted on <lan-1>.", m)
        self.assertIn("(a part with an address was left out)", m)
        self.assertIn("<user> on <pc> saw it?", m)
        self.assertTrue(m.endswith("The end"))
        self.assertEqual(len(pr.mask_note("x" * 900)), pr.NOTE_MAX)
        self.assertEqual(pr.mask_note("line one\r\nline two"), "line one line two")
        # "3x crash" typed in a note is a Note: line, never a problem line; lines stay <= 200 and pass the gate
        rep = self.kit.send_dir / ("20261210-120000-" + "a" * 32 + ".zip")
        z = pr.new_note_zip(self.kit, rep, "3x crash " + "word " * 120, "kit: test", USER, PC)
        lines = zip_text(z)["problem-report.txt"].split("\r\n")
        self.assertTrue(lines[4].startswith("Note: 3x crash"))
        self.assertTrue(all(len(l) <= pr.NOTE_LINE for l in lines))
        self.assertGreater(len([l for l in lines if l.startswith("Note: ")]), 1)
        self.assertEqual(pr.check_zip(z, USER, PC), "")
        self.assertGreater(z.name, rep.name)
        self.assertIsNone(pr.new_note_zip(self.kit, rep, " \x00 ", "kit: test", USER, PC))

    def test_gate_holds_a_hand_made_unmasked_note(self):
        head = "Squadala! problem report: player note for report " + "b" * 32 + "\r\nKit: x\r\n\r\n"
        for bad in ("Note: host 192.168.1.20", "Note: invite code: ABCDE-FGHJK-LMNPQ", "Note: testuser here"):
            p = self.kit.send_dir / "bad.zip"
            pr.write_zip({"problem-report.txt": head + bad + "\r\n"}, p)
            self.assertNotEqual(pr.check_zip(p, USER, PC), "", bad)

    def test_box(self):
        desk = {"DISPLAY": ":0"}
        ran = []

        def run(cmd, **k):
            ran.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, "it froze\n", "")

        tools = lambda have: (lambda n: f"/usr/bin/{n}" if n in have else None)
        self.assertEqual(pr.ask_note(desk, tools({"zenity", "kdialog"}), run), "it froze")
        self.assertEqual(ran[-1][:2], ["/usr/bin/zenity", "--entry"])
        self.assertIn(f"--timeout={pr.NOTE_ASK_SECONDS}", ran[-1])
        self.assertIn("Please leave out names.", ran[-1][ran[-1].index("--text") + 1])
        self.assertEqual(pr.ask_note({"WAYLAND_DISPLAY": "wayland-0"}, tools({"kdialog"}), run), "it froze")
        self.assertEqual(ran[-1][:2], ["/usr/bin/kdialog", "--title"])
        n = len(ran)
        for env in ({}, {"DISPLAY": ":0", "XDG_CURRENT_DESKTOP": "gamescope"}, {"DISPLAY": ":0", "SteamGamepadUI": "1"},
                    {"DISPLAY": ":0", "GAMESCOPE_WAYLAND_DISPLAY": "gamescope-0"}):
            self.assertIsNone(pr.ask_note(env, tools({"zenity"}), run), env)
        self.assertIsNone(pr.ask_note(desk, tools(set()), run))
        self.assertEqual(len(ran), n)
        # Cancel / timeout (exit 1, zenity's timeout 5), a tool that fails
        self.assertIsNone(pr.ask_note(desk, tools({"zenity"}), lambda c, **k: subprocess.CompletedProcess(c, 5, "", "")))
        self.assertIsNone(pr.ask_note(desk, tools({"zenity"}), lambda c, **k: subprocess.CompletedProcess(c, 1, "x", "")))

        def boom(c, **k):
            raise subprocess.TimeoutExpired(c, 1)

        self.assertIsNone(pr.ask_note(desk, tools({"kdialog"}), boom))

    def test_no_desktop_sends_as_before(self):
        logs = self.report(crash=True)
        calls = []
        sent = []
        old = pr.upload
        pr.upload = lambda z, *a: (sent.append(z.name), ("sent", ""))[1]
        os.environ["OOT_COOP_PROBLEM_SEND_URL"] = "https://x.example.org/v1/problem-report"
        try:
            self.assertIsNone(pr.after_game(self.kit, "kit: test", USER, PC, logs, [self.game],
                                            lambda: calls.append("ask"), lambda *a: calls.append("spawn"),
                                            lambda: False, lambda s: None, lambda: pr.note_display({})))
        finally:
            pr.upload = old
            os.environ.pop("OOT_COOP_PROBLEM_SEND_URL", None)
        self.assertEqual((calls, len(sent)), ([], 1))


if __name__ == "__main__":
    unittest.main()
