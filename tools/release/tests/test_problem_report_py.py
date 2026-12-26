"""Tests for the Linux kit's problem reports (tools/release/kit/linux-longshot/scripts/problem_report.py): the same
checks as problem_report_test.ps1 and problem_send_test.ps1 for the Windows kit. Made-up log lines only.

    python tools/release/tests/test_problem_report_py.py -v
"""

import contextlib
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
        t = pr.protect("kept_password = ABCDEFGHJKLMNPQRSTUV\nkept_password_room = forest-gang", pr.Mask(), USER, PC)
        self.assertEqual(t, "kept_password = (removed)\nkept_password_room = (removed)")
        self.assertIn("(removed)", pr.protect("invite code: ABCDE-FGHJK-LMNPQ", pr.Mask(), USER, PC))
        self.assertEqual(pr.protect("/home/testuser/x on testpc-01", pr.Mask(), USER, PC), "/home/<user>/x on <pc>")
        self.assertEqual(pr.protect("C:\\Users\\Bob\\x", pr.Mask(), "", ""), "C:\\Users\\<user>\\x")
        self.assertEqual(pr.protect("link is here", pr.Mask(), "link", ""), "link is here")
        self.assertEqual(pr.protect("server = myhost.example.org", pr.Mask(), "", ""), "server = <host>")

    def test_idempotent(self):
        once = pr.protect(" ".join(PROBLEMS), pr.Mask(), USER, PC)
        self.assertEqual(pr.protect(once, pr.Mask(), USER, PC), once)

    def test_filter_39_diagnostics(self):
        # filter-39 (0144): v0.15.0 diagnostic lines are routine; non-zero refused counts stay problems
        quiet = ["[hos ModuleSystemWorker2] coop: puppet: P66 lift probe (changed): held CoopPuppet_Adult_Red_Pvp (a Link copy): body tilt 1 deg, upright; its AS slot 0 'Wait', its player's command 'Wait'; its player's AS variables 0 (not written on a Link copy)","[hos ModuleSystemWorker2] coop: puppet: P66 lift probe: held CoopPuppet_Adult_Red_Pvp (a Link copy): body tilt 0 deg, upright; its AS slot 0 'Wait', its player's command 'Wait'; its player's AS variables 0 (not written on a Link copy)","[hos ModuleSystemWorker2] coop: puppet: P66 lift probe: held X (a Character Select character's copy): body tilt 0 deg, upright (not written on this copy while carried: round 2)","[hos host] coop: puppet: P66 lift probe: CoopPuppet_Adult_Red_Pvp no longer held","[hos ModuleSystemWorker2] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 0 seat 0; new keys 0 (total 0); leaks 0, stale 0, full 0, deep 0; open now 0","[hos ModuleSystemWorker2] coop: live use: copy shot guard on (a copy's shoot node is refused, patches-v4 0082); aim off (LICHII_COOP_LIVE_AIM; N-U4 not proven): bow, slingshot and hookshot stay on their donor; aim camera watch off","[hos ModuleSystemWorker2] coop: copy ctx: refuse on (LICHII_COOP_COPY_CTX_REFUSE=0 turns it off): a copy's save writes, a seat's PlayerStatus members","[hos ModuleSystemWorker2] coop: copy ctx guess: a copy needs none of its save writes (allow list empty, N5); confirmed by \"copy ctx: copy ... wrote ... (refused)\" lines","[hos ModuleSystemWorker2] coop: copy ctx guess: another player's copy asks our pad, camera and HUD for nothing we should feel (rumble, camera shake, HUD notice refused in a copy's update; no play counted them yet)","[hos ModuleSystemWorker2] coop: copy ctx: feel requests (rumble, camera shake, HUD notice) wrapped: refused inside another player's copy's update (counted)","[hos host] coop: puppet: live use: P1 given 0 edges (roll 0, bomb 0), dropped 1 unconfirmed, matched 0, donor fallbacks 0, copy feel refused 0 (family off: none)","[hos host] coop: host: spawns refused (fix-spawn-grief-0144): actor not allowed 0, too many alive 0, too fast 0, far from its Link 0; drops refused 0, room event floods 0, boss deaths not kept 0, world changes refused 0, placed announces refused 0","[hos host] coop: host: save load fence: refused 0, acks 2, acks refused 0, timed out 0","[hos host] coop: awake: held Enemy_Tektite_Red of player 1: its game's far-skip is refused (requests 0x2a000 -> 0x2a000)"]
        loud = ["[hos host] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 2 seat 0; new keys 0 (total 0); leaks 0, stale 0, full 0, deep 0; open now 0","[hos host] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 0 seat 0; new keys 0 (total 0); leaks 1, stale 0, full 0, deep 0; open now 0","[hos host] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 0 seat 0; new keys 0 (total 0); leaks 0, stale 0, full 3, deep 0; open now 0","[hos host] coop: puppet: P66 lift probe: held X (a Link copy): refused by the game (not written on a Link copy)","[hos host] coop: puppet: live use: P1 given 0 edges (roll 0), dropped 1 unconfirmed, matched 0, donor fallbacks 0, copy feel refused 4 (family off: none)","[hos host] coop: host: spawns refused (fix-spawn-grief-0144): actor not allowed 0, too many alive 2, too fast 0, far from its Link 0; drops refused 0","[hos host] coop: host: save load fence: refused 0, acks 2, acks refused 0, timed out 1","[hos host] coop: host: save load fence: refused 1, acks 2, acks refused 0, timed out 0","[hos host] coop: host: spawn guard: refused player 2 ... placed announce 5: far from its Link","warning: coop: title: the title screen is gone without its destructor's call"]
        for line in quiet:
            self.assertFalse(pr.is_problem(line), line)
        for line in loud:
            self.assertTrue(pr.is_problem(line), line)

    def test_filter_42_designed_notes(self):
        # filter-42 (0151): designed notes of kit v0.15.0 row 1912 are routine; spawn guard and cap skips stay problems
        quiet = ["[hos ModuleSystemWorker2] coop: copy ctx: feel (totals): rumble copy 1 seat 0 named 0; camera shake copy 0 seat 0 named 0; HUD notice copy 0 seat 0 named 0; callers 1; refused rumble 1 camera shake 0 HUD notice 0",
                 "[hos host] coop: awake: held now 0 (cap 6), holds 1, cap skips 0, refused skip asks 216 calc, 216 level, 0 tier",
                 "[hos ModuleSystemWorker2] coop: copy ctx: feel: copy+named 0x1a2b3c (Enemy_Tektite_Red, P2) asked rumble at main+0x7ae3c4 (refused: skipped with its own nothing answer)",
                 "[hos host] coop: objects: 0x1a2b3c4d: its own play 'CeilingWait' was refused in the frame it became ours: played now",
                 "[hos host] coop: world: 0123456789abcdef Obj_Tombstone_A_01 moved here with no Link of ours at it: not a push of ours, not sent (the pusher's game owns it); our Link 12.0 m across"]
        loud = ["[hos host] coop: awake: held now 6 (cap 6), holds 9, cap skips 3, refused skip asks 216 calc, 216 level, 0 tier",
                "[hos host] coop: host: spawn guard: refused player 2 (Bob) in Kokiri Forest: placed announce 5: far from its Link"]
        for line in quiet:
            self.assertFalse(pr.is_problem(line), line)
        for line in loud:
            self.assertTrue(pr.is_problem(line), line)

    def test_loader_preload_notice(self):
        # fix-linux-child-env-steam-0152 (row 2098): Steam's 32-bit overlay notice in a merge helper is no problem line
        quiet = ["[hos host] coop: merge: ERROR: ld.so: object '/var/home/u/.local/share/Steam/steamrt32/gameoverlayrenderer.so' from LD_PRELOAD cannot be preloaded (wrong ELF class: ELFCLASS32): ignored.",
                 "[hos host] coop: merge: ld.so note (not an error): object '/home/u/.steam/root/ubuntu12_32/gameoverlayrenderer.so' from LD_PRELOAD cannot be preloaded (wrong ELF class: ELFCLASS32): ignored."]
        loud = ["[hos host] coop: merge: ended with 1 after 2000 ms (failed: it said why above)",
                "[hos host] coop: merge: ERROR: the pack is wrong"]
        for line in quiet:
            self.assertFalse(pr.is_problem(line), line)
        for line in loud:
            self.assertTrue(pr.is_problem(line), line)

    def test_problem_lines(self):
        self.assertTrue(pr.is_problem(PROBLEMS[2]))
        self.assertFalse(pr.is_problem(PROBLEMS[1]))
        self.assertFalse(pr.is_problem("[hos host] coop: scene: Lost Woods, entrance 3"))
        self.assertFalse(pr.is_problem("[hos host] coop: guard: crash handler is on"))
        # filter-38: a mod's own name in the Mods start list line
        self.assertFalse(pr.is_problem("[hos sead::MainThread] coop: mods: 03-Lost Woods Ensemble Carry-over (03-lost-woods-ensemble-carry-over 0): off, game files"))
        self.assertFalse(pr.is_problem("[hos host] coop: mods: stuck fix (stuck-fix 1.2): on, code"))
        self.assertFalse(pr.is_problem("[hos host] coop: mods: lost (x): y (a-b 1): on"))
        self.assertFalse(pr.is_problem('[hos host] coop: mods: lost mod: "wrong" changes at the next start.'))
        self.assertTrue(pr.is_problem("[hos sead::MainThread] coop: mods: 03-Lost Woods Ensemble Carry-over (03-lost-woods-ensemble-carry-over 0): off, game files; its mod.json is not valid"))
        self.assertTrue(pr.is_problem("[hos host] coop: mods: lost mod: Its code crashed or hung the game at the last start, so it was not loaded this time."))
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
                # (row 2367, patches-v4 0100) the row 2367 guard's two lines
                "[hos ModuleSystemWorker2] nvn: a draw job's slot 0x10334641e0 holds 0x1006c6ac00 at the job's end, not its context 0x1006235c00 (lr 0x800867fc, 0 more since the last line): left as it is, row 2367 guard; coop: draw slots: H1: the table ran out (taken 202 of 200 a frame set, total 400, most 168, frame set 1 of 2, slot index 0)",
                "[hos ModuleSystemWorker2] nvn: a draw job's slot 0x10334641e0 named no job at its start (lr 0x8008533c, 0 more since the last line): named its own 0x1006235c00 again, row 2367 guard",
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
                ("[gst guest] warning: coop: server refused: wrong protocol version: this game and the server are different releases; the player with the older one: close the game, start Squadala again and say yes to the update", True),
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
                lines = ["[hos host] coop: merge: Game files: not read: OoT.nup is gone"]   # (the first line, still kept)
                lines += ["[hos host] coop: merge: step %s of the tool" % c for c in "abcdefg"]
                lines += ["[hos host] coop: merge: " + end, "[hos host] warning: coop: flags: could not apply"]
                log.write_text("\n".join(lines) + "\n", encoding="utf-8")
                events = pr.read_run(str(log), pr.Mask(), USER, PC, [])[1].values()
                steps = [e["line"].split("step ")[1][0] for e in events if "step " in e["line"]]
                self.assertEqual(steps, list("cdefg") if kept else [], end)
                game = [e for e in events if "Game files:" in e["line"]]
                self.assertEqual([(e["kind"], e["count"]) for e in game], [("context", 1)] if kept else [], end)
                self.assertTrue(all(e["kind"] == "context" and e["count"] == 1 for e in events if "step " in e["line"]))

    def test_filter18_lines_0142(self):
        for line, routine in [
                ("[hos host] coop: sound count 60 s: ours 22 emits (steps 0), copies' own 105 (steps 102), relayed started 19 / still playing 1 / dropped 0; system-actor pauses kept 0 (a 0, b 0); copy event asks refused 0 ('')", True),
                ("[hos host] coop: bosses: Gohma: the owner's move was not taken by the game (3: its slot had taken a request this frame)", True),
                ("[hos host] coop: bosses: Gohma: the owner's move (verb 233) was asked again 3 times, not taken (let go: record free; record free; update full, actor state 4; our Link 15-30 m; slot runs verb 40)", False),
                ("[hos host] coop: bosses: Gohma: the owner's move was not taken by the game (2)", False),
                ("[hos host] coop: bosses: Gohma: its own move made late was not taken by the game (3: its slot had taken a request this frame)", False),]:
            self.assertEqual(pr.is_problem(line), not routine, line)

    def test_teleport_stopped_connection_lost_filter36(self):
        line = "[hos Presentation Thread] coop: teleport: stopped: the connection was lost"
        self.assertEqual(pr.line_kind(line), "context")
        self.assertFalse(pr.is_problem(line))
        for other in ["coop: teleport: stopped: the new scene did not settle",
                      "coop: teleport: stopped: your game got busy"]:
            # (no problem word in them: they were never counted; the point is the new context rule leaves them alone)
            self.assertNotEqual(pr.line_kind("[hos host] " + other), "context", other)
        self.assertEqual(pr.line_kind("[hos host] warning: coop: teleport: stopped: the new scene did not settle: failed"), "problem")

    def test_refused_sends_lines_0144(self):
        head = "[hos host] coop: host: messages the server could not send: "
        for tail, routine in [
                ("reliable 0, unreliable 1 (OBJECT_SAMPLE 1); players dropped to rejoin 0", True),
                ("reliable 0, unreliable 3; players dropped to rejoin 0", True),
                ("reliable 1, unreliable 0 (FLAGS 1); players dropped to rejoin 0", True),   # (filter-28: no one dropped: sends to a player already going, counted only; context)
                ("reliable 10, unreliable 1 (FLAGS 10, OBJECT_SAMPLE 1); players dropped to rejoin 0", True),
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

    # fix-crash-line-never-deduped-0152 (report 2197 came without its "CRASH: exception" line)
    TRACE = ("longshot-game+0xfb12f12 longshot-game+0xfbbe6f8 libc.so.6+0x3e270 hookshot_coop.so+0x12d53c0 "
             "hookshot_coop.so+0x109f4fa longshot-game+0x3e47b11")

    def crash_run(self, d, n, off="0x12d53c0", read="0x10", mod="/home/testuser/.local/share/squadala/mods/hookshot_coop.so",
                  trace=TRACE, more=()):
        tag = "[hos Presentation Thread] "
        log = Path(d) / ("run%d.txt" % n)
        log.write_text("\n".join(["[hos host] run_id: %032d" % n, *more,
                                  tag + "CRASH: exception 0xc0000005 (read %s, guest 0xfffff00000000010) at %s+%s" % (read, mod, off),
                                  tag + "CRASH: host registers: fault %s rip 0x7f12ab34cd58 rax 0x0 rdx 0x7f1200000010" % read,
                                  tag + "CRASH: host backtrace: " + trace,
                                  tag + "CRASH: thread Presentation Thread, sp 0x10073c9f50",
                                  tag + "CRASH:   x0  0000000000000001  x1  0000000000000002",
                                  tag + "CRASH: guest backtrace: lr 0x80547f7c 0x805904b8 0"]) + "\n", encoding="utf-8")
        return str(log)

    def test_abort_line_fix_linux_report_abort_line_0152(self):
        crash = "[hos guest] CRASH: abort on thread main at libc.so.6+0x9eb2c"
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            run, old = "a" * 32, "b" * 32
            before = ["line %d" % n for n in range(8)] + ["/home/testuser/x.so loaded"]
            # the run's own log holds it
            log = d / "longshot_log.txt"
            log.write_text("\n".join(["[hos host] run_id: " + run, *before, "free(): invalid pointer", crash]) + "\n", encoding="utf-8")
            text = pr.new_report([str(log)], {"choice": "on", "runs": [], "sent": {}}, d, "", USER, PC)[2]
            self.assertIn("1x free(): invalid pointer", text)
            self.assertIn(pr.ABORT_HEADING, text)
            self.assertIn("  line 4", text)
            self.assertNotIn("  line 3", text)
            self.assertNotIn("testuser", text)
            # only game-output.log holds it: the crashed run's by run_id, not an older run's
            log.write_text("\n".join(["[hos host] run_id: " + run, crash]) + "\n", encoding="utf-8")
            (d / "game-output.log").write_text("\n".join(
                ["[hos host] run_id: " + old, "double free or corruption (out)", "[hos host] run_id: " + run,
                 "before it", "malloc(): corrupted top size", crash]) + "\n", encoding="utf-8")
            text = pr.new_report([str(log)], {"choice": "on", "runs": [], "sent": {}}, d, "", USER, PC)[2]
            self.assertIn("malloc(): corrupted top size", text)
            self.assertIn("  before it", text)
            self.assertNotIn("double free", text)
            # the crash itself is grouped as without the line
            self.assertEqual(pr.crash_key([crash]), pr.crash_key(pr.crash_groups([crash])[0]))
            # a known abort line and a known crash: the lines still go with the record
            tails = []
            state = {"choice": "on", "runs": [], "sent": {}}
            pr.new_report([str(log)], state, d, "", USER, PC)
            state["runs"] = []
            self.assertIsNone(pr.new_report([str(log)], state, d, "", USER, PC, crash_tails=tails))
            self.assertIn("  malloc(): corrupted top size", tails)
            # no game-output.log: no error, no abort block
            (d / "game-output.log").unlink()
            text = pr.new_report([str(log)], {"choice": "on", "runs": [], "sent": {}}, d, "", USER, PC)[2]
            self.assertNotIn(pr.ABORT_HEADING, text)

    def test_abort_line_malloc_assert_fix_linux_report_abort_line_0152(self):
        for line in ("longshot-game: malloc.c:2617: sysmalloc: Assertion 'x' failed.",
                     "Fatal glibc error: malloc.c:4330 (_int_malloc): assertion failed: x"):
            with tempfile.TemporaryDirectory() as d:
                d = Path(d)
                log = d / "longshot_log.txt"
                log.write_text("[hos host] run_id: " + "a" * 32 + "\n" + line + "\n", encoding="utf-8")
                tails = []
                text = pr.new_report([str(log)], {"choice": "on", "runs": [], "sent": {}}, d, "", USER, PC,
                                     crash_tails=tails)[2]
                self.assertIn(line, text)
                self.assertIn("  " + line, tails)
        self.assertTrue(pr.has_address("join example.c:2751"))

    def test_crash_lines_never_deduped_by_their_numbers_0152(self):
        path = "[hos host] CRASH: exception 0xc0000005 (read 0) at /home/x/.local/share/squadala/s/longshot-game+0x12"
        self.assertEqual(pr.line_kind(path), "problem")   # (no routine rule is asked: "/s.*/s" took it)
        self.assertEqual(pr.line_kind("[longshot pre-crash] " + path), "problem")
        self.assertEqual(pr.line_kind("[hos host] CRASH: [x1+00000] 00 11"), "")
        self.assertEqual(pr.line_kind("[hos host] warning: coop: could not open /home/x/.local/share/squadala/a"), "problem")
        self.assertEqual(pr.line_kind("[hos host] coop: samples: 3.0 written/s, 0 refused/s"), "")
        with tempfile.TemporaryDirectory() as d:
            state = pr.read_report_state(Path(d) / "state.json")
            # an install that sent a crash with the old prints: they hide nothing
            old = pr.read_run(self.crash_run(d, 1), pr.Mask(), USER, PC, [])[1]
            state["sent"].update({pr.fingerprint(e["line"]): "2026-12-01" for e in old.values()})
            count, text = pr.new_report([self.crash_run(d, 2)], state, Path(d), "", USER, PC)[1:]
            self.assertEqual(count, 5)
            self.assertIn("(read 0x10, guest 0xfffff00000000010) at hookshot_coop.so+0x12d53c0", text)   # (no folders)
            self.assertIn("CRASH: host registers: fault 0x10 rip 0x7f12ab34cd58", text)
            # the same place again, other addresses: no report
            self.assertIsNone(pr.new_report([self.crash_run(d, 3, read="0x7f0012345678")], state, Path(d), "", USER, PC))
            # another place: every line of it
            count, text = pr.new_report([self.crash_run(d, 4, off="0x12d5400")], state, Path(d), "", USER, PC)[1:]
            self.assertEqual(count, 5)
            for part in ("+0x12d5400", "host backtrace", "guest backtrace", "thread Presentation"):
                self.assertIn(part, text)
            # a known crash with another new problem, or a crash record: its lines go too, not counted
            new = "[hos host] warning: coop: flags: could not apply"
            count, text = pr.new_report([self.crash_run(d, 5, read="0x20", more=[new])], state, Path(d), "", USER, PC)[1:]
            self.assertEqual(count, 1)
            self.assertIn("(read 0x20,", text)
            count, text = pr.new_report([self.crash_run(d, 6, read="0x30")], state, Path(d), "", USER, PC, has_crash=True)[1:]
            self.assertEqual(count, 0)
            self.assertIn("(read 0x30,", text)

    def test_crash_key_0152(self):
        with tempfile.TemporaryDirectory() as d:
            state = pr.read_report_state(Path(d) / "state.json")
            # two crashes in one report: both whole; one crash twice: once, counted twice
            logs = [self.crash_run(d, 1), self.crash_run(d, 2, off="0x99"), self.crash_run(d, 3, read="0x44")]
            count, text = pr.new_report(logs, state, Path(d), "", USER, PC)[1:]
            self.assertEqual(count, 10)
            self.assertIn("2x [hos Presentation Thread] CRASH: exception 0xc0000005 (read 0x10,", text)
            self.assertIn("1x [hos Presentation Thread] CRASH: exception 0xc0000005 (read 0x10, guest 0xfffff00000000010) at hookshot_coop.so+0x99", text)
        key = lambda head, trace: pr.crash_key(["[hos a] CRASH: " + head, "[hos a] CRASH: host backtrace: " + trace])
        libc = "exception 0xc0000005 (read 0x8, guest 0x1) at libc.so.6+0x50"
        one = "longshot-game+0x1 libc.so.6+0x3e270 libc.so.6+0x50 hookshot_coop.so+0x%x longshot-game+0x7"
        self.assertNotEqual(key(libc, one % 5), key(libc, one % 6))       # stopped in libc: our caller tells
        self.assertEqual(key(libc, one % 5), key(libc.replace("0x8", "0x9"), one % 5))
        self.assertEqual(key("exception 0xc0000005 (read 0x8) at ?+0x7f01", "x"), key("exception 0xc0000005 (read 0x8) at ?+0x7f99", "x"))
        abort = "abort() on thread ModuleSystemWorker%d at ucrtbase.dll+0x7a: the process ends here"
        self.assertEqual(key(abort % 3, one % 5), key(abort % 5, one % 5))
        self.assertNotEqual(key(abort % 3, one % 5), key(abort % 3, one % 6))

    def test_crash_lines_past_a_full_run_0152(self):
        with tempfile.TemporaryDirectory() as d:
            full = ["[hos host] warning: coop: could not take %d" % i for i in range(20000)]
            events = pr.read_run(self.crash_run(d, 1, more=full), pr.Mask(), USER, PC, [])[1]
            self.assertEqual(len([e for e in events.values() if e.get("crash")]), 5)

    def test_mem_commit_lines_tooling_problem_mem_lines_0144(self):
        # Longshot's own commit-limit lines have no "coop:": problem lines, masked, and in a crash's tail
        for line in ("[hos host] mem: commit of 0x10000 bytes at 0x83bb7000 failed (error 1455)",
                     "[hos host] mem: Windows is out of memory: the commit limit (RAM + page file) is used up",
                     "[hos host] mem: write at 0x83bb7000 still refused after 5 s at the commit limit"):
            self.assertEqual(pr.line_kind(line), "problem", line)
        self.assertEqual(pr.line_kind("[hos host] mem: commit_free=900 ours=1"), "")
        lines = ["[hos host] coop: menu: open",
                 "[hos host] mem: commit of 0x10000 bytes at 0x83bb7000 failed (error 1455): /home/testuser/kit/longshot-game on testpc-01",
                 "[hos host] mem: Windows is out of memory: the commit limit (RAM + page file) is used up",
                 "[hos host] mem: write at 0x83bb7000 still refused after 5 s at the commit limit",
                 "[hos host] mem: commit_free=900 ours=1"] + ["[hos host] coop: menu: step %d end" % i for i in range(1, 41)] + [
                 "[hos host] CRASH: exception 0xc0000005 (write 0x83bb7000) at longshot.exe+0x1a2b3c"]
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.1.txt"
            log.write_text("\n".join(["[hos host] run_id: %032d" % 7] + lines) + "\n", encoding="utf-8")
            state = pr.read_report_state(Path(d) / "state.json")
            tails = []
            text = pr.new_report([str(log)], state, Path(d), "", USER, PC, None, None, tails)[2]
            for kept in ("mem: commit of", "Windows is out of memory", "still refused after 5 s"):
                self.assertIn(kept, text, kept)
            for absent in ("testuser", "testpc", "commit_free"):
                self.assertNotIn(absent, text, absent)
            self.assertIn("<user>", text)
            self.assertEqual(len([t for t in tails if t.startswith("  ")]), 33)

    def test_crash_context_keeps_every_boss_brain_line(self):
        # tooling-crash-record-boss-brains-0144 (row 1313): the boss brain lines before the crash go with the last 30
        # coop: lines (each once, the log's order; the newest CRASH_BRAIN_LINES), other boss lines do not
        brain = ["[hos host] coop: bosses: Enemy_Guay: a copy's brain verb is 0, the owner's 18 (own sets skipped 0, "
                 "started 1)",
                 "[hos host] coop: bosses: Enemy_Guay: brain verb 18 put back 3 times, refused: left until the owner's next "
                 "state",
                 "[hos host] coop: bosses: Enemy_Guay: action stream: copy 2 verb 4"]
        early = ["[hos host] coop: bosses: Enemy_Peahat: a copy's brain verb is %d, the owner's 3 (own sets skipped 0, "
                 "started 0)" % i for i in range(100, 170)]
        lines = early + brain + ["[hos host] coop: menu: step %d end" % i for i in range(1, 41)] + [
            "[hos host] coop: bosses: Enemy_Guay: a copy's brain verb is 12, the owner's 18 (own sets skipped 2, started 1)",
            "[hos host] CRASH: exception 0xc0000005 (read 0x1f) at longshot.exe+0x1a2b3c",
            "[hos host] coop: bosses: Enemy_Guay: a copy's brain verb is 44, the owner's 18 (after)"]
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            log.write_text("\n".join(["[hos host] run_id: %032d" % 7] + lines) + "\n", encoding="utf-8")
            tail = []
            pr.read_run(str(log), pr.Mask(), USER, PC, [], None, tail)
            self.assertEqual(len(tail), 30 + pr.CRASH_BRAIN_LINES - 1, tail[:3])   # (the last one in both: once)
            self.assertIn("a copy's brain verb is 0, the owner's 18", tail[-32])
            self.assertIn("put back 3 times, refused", tail[-31])
            self.assertIn("brain verb is 12, the owner's 18", tail[-1])
            self.assertEqual(tail[-30], "[hos host] coop: menu: step 12 end")
            self.assertFalse(any("action stream" in t or "(after)" in t for t in tail))
            self.assertIn("brain verb is 113,", tail[0])   # (the newest 60 brain lines: 113..169 and the three Guay ones)
            self.assertFalse(any("brain verb is 112," in t for t in tail))

    def test_crash_context_keeps_the_boss_aim_lines(self):
        # fix-crash-gohma-fight-update-0152: whom a boss was set at before the crash, its refills, a target that was gone
        gohma = "[hos sead::MainThread] coop: boss aim: "
        aim = [gohma + "Enemy_DungeonBoss_Gohma goes at P1 (nearest, 4.0 m)",
               gohma + "Enemy_DungeonBoss_Gohma lost its target: slot 0 holds no actor for 3000 ms (kind 0)",
               gohma + "Enemy_DungeonBoss_Gohma refill: slot 0 holds no actor (kind 0): our Link put back",
               gohma + "refill: link bound, now put in slot 0",
               gohma + "P1's copy is gone (its record names it no more): no boss is set at it"]
        other = gohma + "Enemy_DungeonBoss_Gohma slot 0 = ours"
        lines = aim + [other] + ["[hos host] coop: menu: step %d end" % i for i in range(1, 41)] + [
            "[hos host] CRASH: exception 0xc0000005 (read 0x1f) at longshot.exe+0x1a2b3c"]
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            log.write_text("\n".join(["[hos host] run_id: %032d" % 9] + lines) + "\n", encoding="utf-8")
            tail = []
            pr.read_run(str(log), pr.Mask(), USER, PC, [], None, tail)
            self.assertEqual(tail[:5], aim)
            self.assertEqual(len(tail), 35)

    def test_crash_context_keeps_the_switched_exefs_lines(self):
        # fix-crash-record-fatal-text-0144: the start's switched ExeFS patch lines go with a crashed run's lines, first
        lines = (["[hos host] mods: OoT Character Select: its ExeFS patches are on at this start (built in behind a switch)",
                  "[hos host] mods: ExeFS patches: 1 of 1 switched mods on; 12 bytes of the game's data set to match"]
                 + ["[hos host] coop: menu: step %d end" % i for i in range(1, 41)]
                 + ["[hos host] CRASH: exception 0xc0000005 (read 0x1f) at longshot.exe+0x1a2b3c",
                    "[hos host] mods: Late Mod: its ExeFS patches are off at this start (built in behind a switch)"])
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            log.write_text("\n".join(["[hos host] run_id: %032d" % 8] + lines) + "\n", encoding="utf-8")
            tail = []
            pr.read_run(str(log), pr.Mask(), USER, PC, [], None, tail)
            self.assertEqual(len(tail), 32, tail[:3])
            self.assertIn("OoT Character Select: its ExeFS patches are on at this start", tail[0])
            self.assertIn("1 of 1 switched mods on", tail[1])
            self.assertEqual(tail[2], "[hos host] coop: menu: step 11 end")
            self.assertFalse(any("Late Mod" in t for t in tail))

    def test_exefs_switch_text_beside_a_crash_record(self):
        # fix-crash-record-fatal-text-0144: the game folder's switch table: header and switch lines only, masked, both
        # layouts
        with tempfile.TemporaryDirectory() as d:
            for game, pending in ((Path(d) / "flat", Path(d) / "flat" / "bug-reports" / "pending"),
                                  (Path(d) / "org", Path(d) / "org" / "diagnostics" / "bug-reports" / "pending")):
                pending.mkdir(parents=True)
                rec = pending / "crash-20261121T180000Z.txt"
                self.assertIn("exefs_switch.txt: none", pr.exefs_switch_text(rec, pr.Mask(), USER, PC))
                (game / "exefs_switch.txt").write_text(
                    "# exefs_switch.txt 2 2 4\nswitch\t0\tOoT Character Select\nswitch\t1\t/home/testuser/mods/cheat menu\n"
                    "write\t3c462f0\t00\tgame\nwrite\t3c462f0\t1f\t0\nswitch\t9\tlate\n", encoding="utf-8")
                text = pr.exefs_switch_text(rec, pr.Mask(), USER, PC)
                self.assertIn("2 switch(es)", text)
                self.assertIn("# exefs_switch.txt 2 2 4\r\nswitch 0 OoT Character Select\r\nswitch 1 /home/<user>/mods", text)
                for gone in ("write", "3c462f0", "testuser", "switch 9"):
                    self.assertNotIn(gone, text, gone)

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

    def test_load_window_line_keeps_its_scene_row_2422(self):
        warn = "[hos Presentation Thread] warning: coop: flags: a load window open for 300 s (held by no Link of ours read: a load, or a cutscene that takes our Link away; title menu up: no): our own flag changes are not sent while it lasts (held 300.0 s of it in 1 stretch(es), 0 s of it at the title; reader misses since the last line 359 (last at: the player actor's address); scene spot00)"
        info = "[hos Presentation Thread] info: coop: flags: a load window open for 300 s: its hold of our own flag changes ended 280 s in (no Link of ours read: a load, or a cutscene that takes our Link away); our Link is read, they are sent now (held 280.0 s of it in 41 stretch(es), 0 s of it at the title; reader misses since the last line 359 (last at: the player actor's address); scene spot00)"
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot_log.txt"
            log.write_text(warn + "\n" + info + "\n", encoding="utf-8")
            events = pr.read_run(str(log), pr.Mask(), USER, PC, [])[1]
        lines = [e["line"] for e in events.values()]
        self.assertTrue(lines)
        for l in lines:
            self.assertTrue(l.endswith("scene spot00)"), l)
        self.assertEqual(pr.line_cut(info), 700)

    def test_desktop_mode_advice_filter35(self):
        head = ("[hos host] coop: multiplayer tab: local co-op: launcher: 0 started, 0 ran already, 1 did not start; "
                "restart asked [], restarted [], lost [], not refit [%s]: ")
        why = ("Local co-op on one Steam Deck needs Desktop Mode (or a docked screen in Desktop Mode): "
               "Game Mode shows one game window at a time.")
        self.assertEqual(pr.line_kind(head % "" + why), "")
        self.assertEqual(pr.line_kind(head % "1" + why), "")
        for l in (head.replace("lost []", "lost [2]") % "" + why, head % "" + "python3 was not found",
                  head % "" + "Squadala's program was not found", head % "" + why + " More."):
            self.assertEqual(pr.line_kind(l), "problem", l)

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

    def test_fingerprint_takeover_stuck(self):
        # design-boss-takeover-stuck-0153 P0: the line's "; plan ..." is no kind of its own (nor a new one: 0.15.1's line)
        head = ("coop: bosses: Enemy_DungeonBoss_Volvagia: take-over stuck: restarted ('DownDamage' 180 frames in one "
                "place with no hit, 3 s after it was made ours")
        tail = "): its AI chooses again from its root (1 of 2)"
        old = pr.fingerprint(head + tail)
        for proof in ("; plan hit, 0 late, handed in same, held from 0 s, brain ? owner 4, attacking ?",
                      "; plan rechoose, 0 late, handed in 'Fly_Loop', held from 2 s, brain 7 owner 4, attacking 1"):
            self.assertEqual(pr.fingerprint(head + proof + tail), old)
            self.assertFalse(pr.has_address(head + proof + tail))
        self.assertNotEqual(pr.fingerprint(head.replace("DownDamage", "Wait") + tail), old)

    def test_takeover_stuck_is_one_problem(self):
        head = ("[hos Presentation Thread] coop: bosses: Enemy_DungeonBoss_Volvagia: take-over stuck: restarted "
                "('DownDamage' 180 frames in one place with no hit, 3 s after it was made ours")
        tail = "): its AI chooses again from its root (1 of 2)"
        proofs = ("; plan hit, 0 late, handed in same, held from 0 s, brain ? owner 4, attacking ?",
                  "; plan rechoose, 0 late, handed in 'Fly_Loop', held from 2 s, brain 7 owner 4, attacking 1")
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "longshot.log"
            log.write_text("\n".join(head + p + tail for p in proofs) + "\n", encoding="utf-8")
            events = list(pr.read_run(str(log), pr.Mask(), USER, PC, [])[1].values())
        self.assertEqual([(e["count"], e["kind"]) for e in events], [(2, "problem")])
        self.assertIn(proofs[0], events[0]["line"])


class UpdateLines(unittest.TestCase):
    """rca-old-version-installs-0152: the newest 3 lines of logs/update-starts.txt (start.sh kit_update_line) go in the
    report as 'Update at start:' lines, masked as the rest; none without the file."""

    def test_update_lines_in_report(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(pr.update_lines(d), [])
            Path(d, "update-starts.txt").write_text("\n".join([
                "2026-12-20 10:00 UTC kit v0.14.3-linux: update: checked: no newer release for this kit (v0.14.3-linux)",
                "2026-12-20 11:00 UTC kit v0.14.3-linux: update: failed: the check: GitHub did not answer", "",
                "2026-12-20 12:00 UTC kit v0.14.3-linux: update: skipped: v0.15.0 is out; the player said no",
                "2026-12-20 13:00 UTC kit v0.14.3-linux: update: failed: the update to v0.15.0 ended 1 (said why above) /home/%s/x" % USER]) + "\n",
                encoding="utf-8")
            got = pr.update_lines(d)
            self.assertEqual(len(got), 3)
            self.assertIn("failed: the check", got[0])
            log = Path(d) / "longshot_log.txt"
            log.write_text("[hos host] run_id: %032d\n[hos host] coop: boss: could not hand Gohma to Saria or Ruto\n" % 152,
                           encoding="utf-8")
            text = pr.new_report([str(log)], pr.read_report_state(Path(d) / "s.json"), Path(d), "kit: v0.14.3", USER, PC)[2]
            self.assertEqual(len(re.findall(r"(?m)^Update at start: ", text)), 3)
            self.assertIn("the player said no", text)
            self.assertNotIn(USER, text)


class Kit(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.root = Path(self._td.name)
        self.kit = pr.Kit(self.root / "kit")
        self.kit.logs.mkdir(parents=True)
        (self.root / "kit" / "scripts").mkdir()
        self.game = self.root / "game"
        (self.game / "bug-reports" / "pending").mkdir(parents=True)
        # (fix-devlost-steamdeck-0144: a device-lost record reads the kernel log; never this PC's in a test)
        self.real_kernel_lines_read = pr.kernel_lines_read
        self.addCleanup(setattr, pr, "kernel_lines_read", pr.kernel_lines_read)
        pr.kernel_lines_read = lambda t0, t1: None
        self.real_cards_read = pr.cards_read
        self.addCleanup(setattr, pr, "cards_read", pr.cards_read)
        pr.cards_read = lambda: ["NVIDIA Test 9000, driver nvidia (570.86.16)"]   # (never this PC's own)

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
        self.assertIn("0 new problem(s) from 1 session(s)", text)
        self.assertIn("1x [hos host] CRASH: exception 0xc0000005 (read 0x150) at longshot.exe+0x1a2b3c", text)
        self.assertIn("Before the crash", text)
        self.assertIn("scene load began", text)
        self.assertEqual(pr.check_zip(z, USER, PC), "")

    def test_boot_crash_adds_mods_and_size_tables(self):
        pr.set_choice(self.kit, True)
        mods = self.game / "mods"
        (mods / "bigskin" / "romfs" / "Model").mkdir(parents=True)
        (mods / "bigskin" / "romfs" / "Model" / "Player_Adult.bfres.zs").write_text("x")
        (mods / "gfx" / "romfs" / "System" / "GameGraphics").mkdir(parents=True)
        (mods / "gfx" / "romfs" / "System" / "GameGraphics" / "a.byml").write_text("x")
        (mods / "_hidden").mkdir()
        (mods / "coop-mods.list").write_text("coop-mods 1\noff gfx\n")
        run = "4" * 32
        log = self.log("longshot_log.1.txt", run, [
            "[hos host] coop: merge: Size tables: for /home/testuser/x",
            "[hos host] fs: mounted save: -> /home/testuser/s",
            "[hos host] mods: RSDB/ActorInfo.Product.111.rstbl.byml.zs <- /home/testuser/m/x (merged)",
            "[hos host] mods: Model/Player_Adult.bfres.zs <- /home/testuser/m/y",
            "[hos host] mods: resource size table: 2 tables of mods merged (9 entries), 3 entries raised for mod files "
            "(0 added files estimated), 0 for the members of 0 packs, served from modcache, 4 ms",
            "[hos host] coop: merge: not run: no Python here has the zstandard package the merge needs",
            "[hos host] coop: native ui: boot",
            "[hos host] CRASH: hos_fatal"])
        for name, up in (("crash-20261217T091621Z.txt", 28), ("crash-20261217T101621Z.txt", 900)):
            (self.game / "bug-reports" / "pending" / name).write_text(
                f"Longshot crash record 1\nrun_id: {run}\nuptime_s: {up}\nreason: hos_fatal\n"
                "thread: sead::MainThread\nguest_backtrace: 0x80001000\n")
            z = self.add([log])
            text = zip_text(z)["problem-report.txt"]
            if up < 60:
                self.assertIn("bigskin: on, serves Model/Player_*", text)
                self.assertIn("gfx: off, serves System/GameGraphics", text)
                self.assertNotIn("_hidden", text)
                self.assertIn("Size tables lines of the crashed run: 1", text)
                # (fix-boot-abort-rsdb-0152: Longshot 4's own size table lines, the RSDB it serves, the merge, the tail)
                self.assertIn("Host lines of the crashed run (size table, RSDB, unread files, fs, start merge): 3", text)
                self.assertIn("  [hos host] mods: RSDB/ActorInfo.Product.111.rstbl.byml.zs <- ", text)
                self.assertIn("mods: resource size table: 2 tables of mods merged", text)
                self.assertIn("coop: merge: not run: no Python here", text)
                self.assertIn("The crashed run's last 9 lines:", text)   # (the log's run_id line too)
                self.assertIn("  [hos host] CRASH: hos_fatal", text)
                self.assertNotIn("testuser", text)
                self.assertEqual(pr.check_zip(z, USER, PC), "")
                rec = self.game / "bug-reports" / "pending" / name
                short = pr.boot_context([rec], [log], pr.Mask(), USER, PC, set(), tail=False)
                self.assertIn("Host lines of the crashed run", short)
                self.assertNotIn("The crashed run's last", short)
            else:
                self.assertNotIn("Mods at the start", text)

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
        self.assertIn("The game folder's exefs_switch.txt: none", crash)   # (fix-crash-record-fatal-text-0144)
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

    def test_failed_seed_sent_with_ootrr_output(self):
        # tooling-problem-filter-28-0144 (row 1385): a failed OOTRR seed goes with the last 40 lines of OOTRR's own
        # output (last-build.txt), masked as the rest, in problem-report.txt.
        pr.set_choice(self.kit, True)
        ob = self.game / "mods" / "oot-remake-randomizer"
        ob.mkdir(parents=True)
        (ob / "last-build.txt").write_text("\n".join([f"ootrr line {i}" for i in range(1, 51)] + [
            "error: /home/testuser/ootrr/settings.json is damaged", "fetching from 203.0.113.9:443 failed", ""]), encoding="utf-8")
        log = self.log("longshot_log.28.txt", "28" * 16, [
            f"[hos host] coop: mods: randomizer: OOTRR could not make the seed (exit 1): OOTRR's output is in {ob / 'last-build.txt'}"])
        z = self.add([log])
        text = zip_text(z)["problem-report.txt"]
        self.assertIn("OOTRR's output (last-build.txt): its last 40 of 52 line(s):", text)
        self.assertIn("ootrr line 50", text)
        self.assertIn("ootrr line 13\r\n", text)
        self.assertNotIn("ootrr line 12\r\n", text)
        self.assertIn("/home/<user>/ootrr", text)
        self.assertNotIn("203.0.113", text)
        self.assertIn("fetching from <public-1>:443", text)
        self.assertEqual(pr.check_zip(z, USER, PC), "")
        short = self.log("longshot_log.29.txt", "29" * 16, [
            "[hos host] coop: mods: randomizer: OOTRR could not make the seed (exit 2): see last-build.txt in the game's mods folder, oot-remake-randomizer (the chat has its full path)"])
        self.assertIn("OOTRR's output (last-build.txt)", zip_text(self.add([short]))["problem-report.txt"])
        plain = self.log("longshot_log.30.txt", "30" * 16, ["[hos host] coop: mods: randomizer: the game reads it, failed: 30"])
        self.assertNotIn("OOTRR's output", zip_text(self.add([plain]))["problem-report.txt"])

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

    def test_stuck_lines_title_page_and_periodic_lines(self):
        # fix-stuck-load-title-subscreen-0144: an Options page logs the menu's going; the load starts where the title
        # screen went, and the periodic coop: lines are not among the last STUCK_COOP_MAX.
        log = self.log("longshot_log.8.txt", "8" * 32, [
            "[hos sead::MainThread] coop: native ui: the title's menu is gone: screens handed out once the game's HUD screen has run",
            "[hos ARes Loading 1] fs: OpenFile(content:/Tex/Options_Page_Alb.bntx): not found: neither the game nor any mod has it",
            "[hos sead::MainThread] coop: title: the title screen is gone (a file's load starts, or the game ends; the focus was last on button 0)",
            "[hos coop] coop: mem: commit_free=5000 ours=1 actors=2 notes=3",
            "[hos coop] coop: memory: screen heap 12 MB",
            "[hos coop] coop: world wraps: the game's flag applier ran 9 times so far",
            "[hos ARes Loading 1] fs: OpenFile(content:/Tex/Picked_Alb.bntx): not found: neither the game nor any mod has it",
            "[hos Presentation Thread] warning: coop: stuck load: a scene load (the game's Sequence_IsLoadingBanc) has run 120 s"])
        fs, coop, note = pr.stuck_lines([log])
        self.assertEqual(len(fs), 1)
        self.assertIn("Picked_Alb", fs[0])
        self.assertEqual(note, "")
        self.assertEqual(len(coop), 2)
        self.assertIn("title screen is gone", coop[1])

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

    def test_devlost_late_recordings_line_kept(self):
        # fix-devlost-late-value-free-0144 (rows 1716 1618 1542, patches-v4 0085): the device-lost report's second memory line
        # (late recordings) is the last memory line among the GPU lines; the first (sparse binds) stays in the tail
        log = self.log("longshot_log.9.txt", "9" * 32, [
            "[hos Presentation Thread] vulkan: GPU: AMD Radeon Test 5600, driver 1.2.3, VRAM 5.0 of 6.0 GB"]
            + [f"[hos host] late line {i}" for i in range(1, 11)]
            + ["[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)",
               "[hos Presentation Thread] vk: device lost: memory: sparse binds signalled 548, done 547; recording 70123, GPU done 70121; "
               "dead blocks 45, frees waiting 3; blocks grown at the last submission 12 (recording 70123); last write-back: none",
               "[hos Presentation Thread] vk: device lost: memory: late recordings 3 (last at recording 70120, value 70118 under signal 70119); frees held by the fence 41 (compaction passes 1, images 38, arenas 2), last at recording 70120; compaction: run 4, last pass ended at recording 70121, 5 blocks (160 MB) given back, GPU done 70119; video memory 4710 MB used, driver allowance 4710 MB (taken as 4239), 812 MB free in blocks",
               "[hos Presentation Thread] vk: device lost: 2 checkpoints (9000 markers set)"])
        pend = self.game / "bug-reports" / "pending"
        pend.mkdir(parents=True, exist_ok=True)
        rec = pend / "crash-20261212T110100Z.txt"
        rec.write_text(f"when: 2026-12-12T11:00:00Z\nreason: device lost\nrun_id: {'9' * 32}\n")
        tail, gpu = pr.devlost_lines(rec, [log])
        g, t = "\n".join(gpu), "\n".join(tail)
        self.assertIn("device lost: memory: late recordings 3 (last at recording 70120, value 70118 under signal 70119)", g)
        self.assertIn("5 blocks (160 MB) given back", g)
        self.assertIn("memory: sparse binds signalled 548", t)
        self.assertIn("memory: late recordings 3 ", t)
        self.assertIn("checkpoints (9000", tail[-1])

    def test_devlost_evidence_lines_all_kept(self):
        # fix-devlost-w5700-over-share-r2-0152 (row 2147, patches-v4 0094): a log with every line of both lists, and other GPU
        # lines before them, keeps every one (the record of row 2147 sat at the old cap of 16)
        last = ["[hos Presentation Thread] " + p + " the last" for p in pr.DEVLOST_GPU_LAST]
        log = self.log("longshot_log.7.txt", "7" * 32, ["[hos Presentation Thread] " + p + " x" for p in pr.DEVLOST_GPU_FIRST]
                       + [f"[hos host] the driver says {i}" for i in range(30)]
                       + ["[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)"] + last
                       + ["[hos Presentation Thread] vk: device lost: 2 checkpoints (9000 markers set)"])
        pend = self.game / "bug-reports" / "pending"
        pend.mkdir(parents=True, exist_ok=True)
        rec = pend / "crash-20261212T120100Z.txt"
        rec.write_text(f"when: 2026-12-12T12:00:00Z\nreason: device lost\nrun_id: {'7' * 32}\n")
        _, gpu = pr.devlost_lines(rec, [log])
        for p in pr.DEVLOST_GPU_FIRST + pr.DEVLOST_GPU_LAST:
            self.assertTrue(any(p in l for l in gpu), p)
        for p in ("heaps:", "give-backs:", "sparse:"):
            self.assertIn(f"vk: device lost: {p}", pr.DEVLOST_GPU_LAST)
        self.assertLessEqual(len(gpu), pr.DEVLOST_GPU_MAX)

    def test_devlost_mesh_fallback_lines(self):
        # fix-devlost-w5700-record-r3-0153 (row 2262): the mesh fallback's records area refused, though another 'vk: fallback:'
        # line came after it, and its last cuts
        log = self.log("longshot_log.7.txt", "7" * 32, [
            "[hos host] vulkan: GPU: Test 5700",
            "[hos GameMain] vk: fallback: the mesh records area grows from 32 MB to 64 MB for a recording thread",
            "[hos GameMain] vk: mesh fallback cuts so far (600 frames): 1 mesh workgroups",
            "[hos GameMain] vk: mesh fallback cuts so far (1200 frames): 2 mesh workgroups",
            # (the renderer's own words: they name the cuts line, which must not take its place)
            "[hos GameMain] vk: fallback: the mesh records area stays 64 MB, not 128 MB: 3197 MB of the GPU's memory in use, "
            "2877 MB allowed; what does not fit is cut, and counted (vk: mesh fallback cuts); asked again in 600 frames",
            "[hos GameMain] vk: fallback: 0000000000000001's descriptors built again after a dispatch"]
            + [f"[hos host] line {i}" for i in range(70)] + ["[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)"])
        pend = self.game / "bug-reports" / "pending"
        pend.mkdir(parents=True, exist_ok=True)
        rec = pend / "crash-20261212T120100Z.txt"
        rec.write_text(f"when: 2026-12-12T12:00:00Z\nreason: device lost\nrun_id: {'7' * 32}\n")
        g = "\n".join(pr.devlost_lines(rec, [log])[1])
        for want in ("area stays 64 MB", "built again", "1200 frames", "Test 5700"):
            self.assertIn(want, g)
        for old in ("area grows", "(600 frames"):
            self.assertNotIn(old, g)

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
                ("[hos host] coop: look: the tunic wardrobe's step failed (bad allocation): tried again at the next step", "context"),
                ("[hos host] coop: look: the gear wardrobe's step failed (bad allocation): tried again at the next step (said no more)", "context"),
                ("[hos host] coop: look: the look worker's pass failed (bad allocation): tried again at the next one", "context"),
                ("[hos host] coop: look: the tunic wardrobe's step failed (vector too long): tried again at the next step", "problem"),
                ("[hos host] coop: look: the gear wardrobe's step failed (invalid map<K, T> key): tried again at the next step", "problem"),
                ("[hos host] warning: coop: memory: low: This PC is almost out of memory (312 MB left). The game may close: close other programs, or make the page file larger.", "context"),
                ("[hos host] warning: coop: this game's network thread ran 812 ms late (a long load or a busy PC held it up)", "context"),
                ("[hos host] warning: coop: host: the server's thread ran 1184 ms late (a long load or a busy PC held it up)", "context"),
                ("[hos host] warning: coop: no packets from the server for 5003 ms (round trip 40 ms, loss 0%, datagram 1392 bytes): a firewall or VPN may be dropping them", "context"),
                ("[hos host] warning: coop: connection lost; reconnecting (nothing from the server for 10000 ms, round trip 40 ms)", "context"),
                ("[hos host] coop: link ended: timeout (nothing came from the host's server: its game closed or stood still, or the network dropped; up 754 s; last packet 30012 ms ago; path relay)", "context"),
                ("[hos host] coop: link ended: kicked (you were kicked by the server (too many refused spawns or world changes); up 61 s; last packet 12 ms ago; path direct (LAN))", "context"),
                ("[hos host] coop: link ended: left (this game stopped co-op: Leave, another Host or Join, or its exit; up 90 s; path relay)", "context"),
                ("[hos host] coop: rejoin try 2 failed: no answer to the join (the host's server did not answer the join in time; last packet 4000 ms ago; path direct (server))", "context"),
                ("[hos host] coop: rejoin try 3 got back in", ""),
                ("[hos host] warning: coop: link loop: stopped after 4 drops in 62 s (timeout)", "problem"),
                ("[hos host] warning: coop: link keeps ending: timeout, 3 times in 5 min (the lines 'coop: link ended:' above say more)", "problem"),
                ("[hos host] warning: coop: host: player 2 left: Ann (timed out: no packets for 10 s)", "context"),
                ("[hos Presentation Thread] coop: dungeon: our game started the event SpritTemple_Room12_OpenShutter: not sent (reconnecting): kept until we are back", "context"),
                ("[hos Presentation Thread] coop: dungeon: our event SpritTemple_Room12_OpenShutter begun while not connected: not sent (its event is over)", "context"),
                ("[hos host] coop: dungeon: our event SpritTemple_Room12_OpenShutter begun while not connected: not sent (older than 20 s)", "problem"),
                ("[hos host] coop: bosses: En_Goma: the owner's move (verb 4) was asked again 3 times, not taken", "problem"),
                ("[hos host] coop: pvp native: the client refused to send message type 542", "problem"),
                ("[hos host] warning: coop: flags: a load window open for 12 s", "problem"),):
            self.assertEqual(pr.line_kind(line), kind, line)

    def test_filter22_joiners_password_and_upnp_remove(self):
        lines = [
            "[gst guest] warning: coop: server refused: wrong join password: ask the host for it, then start Join.bat again and type it",
            "[gst guest] warning: coop: server refused: wrong join password: ask the host for it, type it in the Password row and press Join again",
            "[hos host] coop: multiplayer tab: the pause menu's Multiplayer page says: Turned away: wrong join password Ask the host for it, type it in the Password row, then Join again.",
            "[gst guest] warning: coop: server refused: this host asks for its join password on its own network too: type the password the host sent you, then join again",
            "[hos host] coop: multiplayer tab: the join was turned away (wrong join password): co-op stopped, the Join rows again",
            "[hos host] coop: multiplayer tab: the pause menu's Multiplayer page says: Turned away: wrong join password: ask the host for it",
            "[hos host] coop: host: refused a connection, reason 6: wrong join password",
            "[hos host] coop: host: too many wrong join passwords from one address: it is turned away for 60 s",
            "[hos host] coop: multiplayer tab: host: a new join password typed: not taken: the join password is shorter than 6 characters",
            "[hos host] coop: pause tab: a new join password typed: not taken: the join password is shorter than 6 characters",
            "[hos host] coop: host: too many wrong join passwords from one Steam player: it is turned away for 60 s",
            "[hos host] coop: host: too many wrong join passwords from one relayed player: it is turned away for 60 s",
            "[hos host] coop: host: UPnP: could not remove the forward of UDP port 7777: remove it in the router's page",
        ]
        for line in lines:
            self.assertEqual(pr.line_kind(line), "context", line)
        for line in [
            "[hos host] coop: multiplayer tab: host: a new join password typed: not taken: the join password has a space; use one without",
            "[hos host] coop: pause tab: a new join password typed: not taken: the join password is longer than 128 bytes",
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
            "[hos ModuleSystemWorker2] coop: pause world: the map change event Dm_SY_BancChangeGo is refused while the world runs under a menu (not kept here: it goes only if its asker asks again; said 8 times at most)",
            "[hos ModuleSystemWorker2] coop: scene flow: the map change event Dm_SY_BancChangeGo is refused: the way back to the title has pressed Title Screen (said 8 times at most)",
            "[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (a part of a gift scene (its setting gives the gift): joined alone it spends the gift here without it)",
            "[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (the game has no event setting of that name)",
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

    def test_filter26_designed_notes(self):
        lines = [
            "[hos Presentation Thread] coop: enemy form: not taken again: no load followed the end (Enemy_Stalchild, after the form's actor went)",
            "[hos Presentation Thread] coop: enemy form: not taken again: no load followed the end (Enemy_Freezard, after an event)",
            "[hos Presentation Thread] coop: enemy form: not taken again: the re-take was refused (Enemy_Stalchild, after a loading zone)",
            "[hos Presentation Thread] coop: enemy form: not taken again: forms are off",
            "[hos sead::MainThread] coop: pvp stun: P1's copy never showed the stun pose in 2000 ms (last no shown body): no boomerang stun look (refused, or the shown body never played it)",
            "[hos Presentation Thread] coop: objects: share a hit for our enemy that was not here was lost (1 from player 2)",
        ]
        for line in lines:
            self.assertEqual(pr.line_kind(line), "context", line)
        for line in [
            "[hos host] coop: enemy form: the start was refused",
            "[hos host] coop: pvp native: the client refused the hit",
            "[hos host] coop: objects: share damage to our enemy was lost",
        ]:
            self.assertEqual(pr.line_kind(line), "problem", line)
        state = pr.read_report_state(self.kit.report_state)
        path = self.log("longshot_log.s.txt", "6" * 32, lines)
        self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.3", USER, PC, None, None))
        path = self.log("longshot_log.t.txt", "7" * 32, lines + ["[hos host] coop: enemy form: the start was refused"])
        text = pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.3", USER, PC, None, None)[2]
        for part in ("not taken again: no load followed", "never showed the stun pose", "enemy that was not here was lost"):
            self.assertIn(part, text)

    def test_filter27_designed_notes(self):
        lines = [
            "[hos sead::MainThread] warning: coop: server refused: the host banned you from this game: you cannot join it again until the host stops hosting",
            "[hos Presentation Thread] coop: bosses: Boss_Goma: ours held 'Wait' (brain 3, action 12, life 6) 20 s with no hit: stuck, its AI chooses again (1 of 3)",
            "[hos Presentation Thread] coop: bosses: Boss_Dodongo: ours held 'Roll' (brain 2, action none, life 12) 20 s with no hit: stuck, its AI chooses again (3 of 3)",
            "[hos Presentation Thread] coop: bosses: Enemy_Bari: ours held 'AttackLoop_R' (brain 12, action 112, life 2) 8 s with no hit, moved 0.0 m: stuck, its AI chooses again (1 of 1)",
            "[hos host] warning: coop: save: our game is in its autosave cooldown for longer than the wait and its last save is more than 30 s old: sending our last save on disk at once, not the game as it is now",
            "[hos host] coop: host: refused a connection, reason 3",
            "[hos host] coop: host: refused a connection, reason 3: 4 players wait for the host's answer already",
            "[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device is not connected; silence until it is back",
            "[hos host] coop: save: our game's gate refused the autosave ask (step 4, a player state it does not save in (a talk or a cutscene), +0x158 = 0x0, Bool 0x1a2b clear, no cooldown): asked again every 500 ms for 25 s",
            "[hos host] coop: save: our game's gate refuses the autosave ask for its player state alone (step 4, a player state it does not save in (a talk or a cutscene), +0x158 = 0x1, Bool 0x7c138e1f clear, no cooldown): asked again every 250 ms, the guests wait at most 25 s",
            "[hos host] warning: coop: save: our game did not save within 25 s of the ask (it took the ask or was in a talk or a cutscene the whole wait): sending our last save on disk, not the game as it is now",
            "[hos host] warning: coop: save: our game did not save within 60 s of the ask (it refused: a boss room, just saved at a door, or its own off bits): sending our last save on disk, not the game as it is now",
            "[hos host] warning: coop: save: our game's autosave is off (its own setting): sending our last save on disk at once, not the game as it is now",
            "[hos host] warning: coop: save: our game's own gate refused the autosave the whole window: the guests get our last save on disk",
            "[hos host] coop: save: our game's gate refused the autosave ask (step 2, the game's autosave-off Bool 0x1a2b is set, +0x158 = 0x0) after 1 refusals: the guests get our last save on disk at once",
            "[hos host] coop: multiplayer tab: local co-op: launcher: 1 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [], not refit [1]: Not enough free memory for 1 game (about 6 GB needed, 3 GB free: RAM + page file). The game may close: close other programs, or free space on drive C: (too full for the page file to grow).",
        ]
        for line in lines:
            self.assertEqual(pr.line_kind(line), "context", line)
        for line in [
            "[hos host] warning: coop: server refused: wrong game build",
            "[hos Presentation Thread] coop: bosses: Boss_Goma: ours held 'Wait' 60 s with no hit: stuck, its AI gave up",
            "[hos Presentation Thread] coop: bosses: Boss_Goma: ours held 'Wait' 60 s with no hit, moved 0.0 m: stuck, its AI gave up",
            "[hos host] warning: coop: save: could not send our save to player 2",
            "[hos host] coop: host: refused a connection, reason 13",
            "[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device could not be opened",
            "[hos host] warning: coop: save: our game's own gate refused the autosave the whole window: the test's autosave is not asked",
            "[hos host] coop: multiplayer tab: local co-op: launcher: 1 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [2], not refit [1]: Not enough free memory for 1 game (about 6 GB needed, 3 GB free: RAM + page file). The game may close: close other programs.",
        ]:
            self.assertEqual(pr.line_kind(line), "problem", line)
        state = pr.read_report_state(self.kit.report_state)
        path = self.log("longshot_log.u.txt", "8" * 32, lines)
        self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.3", USER, PC, None, None))
        path = self.log("longshot_log.v.txt", "9" * 32, lines + ["[hos host] warning: coop: save: could not send our save to player 2"])
        text = pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.3", USER, PC, None, None)[2]
        for part in ("the host banned you", "its AI chooses again", "autosave cooldown for longer", "reason 3", "could not send our save"):
            self.assertIn(part, text)

    def test_filter44_test_autosave_ask(self):
        ask = ("[hos host] coop: save: asked our game for its own autosave (an event's end request), for the test "
               "commands' autosave: the game's own gate may refuse it")
        self.assertEqual(pr.line_kind(ask), "")
        for line in [ask + ": the call failed",
                     "[hos host] warning: coop: save: could not send our save to player 2",
                     "[hos host] warning: coop: save: our game's own gate refused the autosave the whole window: the test's autosave is not asked"]:
            self.assertEqual(pr.line_kind(line), "problem", line)

    def test_filter29_designed_notes(self):
        for line in ["[hos sead::MainThread] warning: coop: server refused: the host did not let you in (they said no, did not answer in time, or left): ask them, then join again","[hos host] coop: host: refused a connection, reason 5: the game speaks protocol 12, older than this server's 14 (the host runs co-op v0.14.3): that player runs Update.bat in their kit","[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder; a whole new pack waits in _coop-puppet.new (made while a game ran: the next start puts it in)","[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder; the kit's start said: made while a Squadala game was running","[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device (only silence): the others hear nothing"]:
            self.assertEqual(pr.line_kind(line), "context", line)
        for line in ["[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder", "[hos host] warning: coop: server refused: wrong game build"]:
            self.assertEqual(pr.line_kind(line), "problem", line)
        state = pr.read_report_state(self.kit.report_state)
        path = self.log("longshot_log.w29.txt", "a" * 32, ["[hos sead::MainThread] warning: coop: server refused: the host did not let you in (they said no, did not answer in time, or left): ask them, then join again","[hos host] coop: host: refused a connection, reason 5: the game speaks protocol 12, older than this server's 14 (the host runs co-op v0.14.3): that player runs Update.bat in their kit","[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder; a whole new pack waits in _coop-puppet.new (made while a game ran: the next start puts it in)","[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder; the kit's start said: made while a Squadala game was running","[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device (only silence): the others hear nothing"])
        self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.3", USER, PC, None, None))

    def test_filter41_mic_off_in_longshot(self):
        self.assertEqual(pr.line_kind("[hos Presentation Thread] warning: coop: voice: microphone (Off in Longshot): the others hear nothing"), "context")
        self.assertEqual(pr.line_kind("[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device (did not start): the others hear nothing"), "problem")

    def test_filter34_not_in_a_room(self):
        for line in [
            "[hos BaseProcExecutor3] coop: dungeon: our game started the event DodongoCavern_Gimmick_SwitchShutter_Room19: not sent (not in a room: stopped)",
            "[hos BaseProcExecutor3] coop: cutscene: our story cutscene's end not sent (not in a room: idle)",
            "[hos BaseProcExecutor3] coop: pickup share: seq 4 not sent (not in a room: refused)",
        ]:
            self.assertEqual(pr.line_kind(line), "", line)
        for line in [
            "[hos BaseProcExecutor3] coop: dungeon: our game started the event DodongoCavern_Gimmick_SwitchShutter_Room19: not sent (joining: kept until we are in)",
            "[hos BaseProcExecutor3] warning: coop: dungeon: our game started the event X: not sent (our own check refused it: bad value)",
            "[hos BaseProcExecutor3] coop: dungeon: our game started the event X: not sent (link error): kept",
            "[hos BaseProcExecutor3] coop: dungeon: our game started the event X: not sent",
        ]:
            self.assertEqual(pr.line_kind(line), "problem", line)

    def test_filter40_solo_chat_note(self):
        for line in ["[hos host] coop: chat not sent (no session: Solo); the box stays open","[hos host] coop: chat not sent (co-op off: a code mod); the box stays open"]:
            self.assertEqual(pr.line_kind(line), "", line)
        for line in ["[hos host] coop: chat not sent (client reconnecting); the box stays open","[hos host] coop: chat not sent (the line was refused); the box stays open"]:
            self.assertEqual(pr.line_kind(line), "problem", line)

    def test_filter28_designed_notes(self):
        for line in [
            "[hos host] coop: horse hit: horse copy hit (P2's Epona, counted 4): not sent: not ours (an enemy's or another player's) (3 so far)",
            "[hos Presentation Thread] coop: native player: P2's copy's own PreDie (the game's death reaction, it would ask Delayed_GameOver) not taken: its player's game judges its death (600 times)",
            "[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (it changes the player's own things)",
            "[hos Presentation Thread] coop: bosses: Boss_Goma: its move started over as ours was not taken by the game (3: its slot had taken a request this frame)",
        ]:
            self.assertEqual(pr.line_kind(line), "", line)
        lines = [
            "[hos ModuleSystemWorker2] warning: coop: title: save list: not read again after 10 s (state 1, the game reading; a save yes, a Master Quest save no, latest slot -1): still watched",
            "[hos host] coop: host: messages the server could not send: reliable 2, unreliable 1 (PLAYER_LEFT 1, PLAYER_POSE 1, DIFFICULTY 1); players dropped to rejoin 0",
        ]
        for line in lines:
            self.assertEqual(pr.line_kind(line), "context", line)
        for line in [
            "[hos host] coop: horse hit: horse copy hit (P2's Epona, counted 4): not sent: the server is gone (3 so far)",
            "[hos ModuleSystemWorker2] warning: coop: title: save list: the game's re-read never ran after 10 s (state 1; a save yes): the new list shows when the title opens again",
            "[hos Presentation Thread] coop: bosses: Boss_Goma: its move started over as ours was not taken by the game (2)",
            "[hos Presentation Thread] coop: bosses: Boss_Goma: its own move made late was not taken by the game (3: its slot had taken a request this frame)",
            "[hos host] coop: host: messages the server could not send: reliable 1, unreliable 0 (PLAYER_LEFT 1); players dropped to rejoin 1",
        ]:
            self.assertEqual(pr.line_kind(line), "problem", line)
        state = pr.read_report_state(self.kit.report_state)
        path = self.log("longshot_log.w.txt", "7" * 32, lines)
        self.assertIsNone(pr.new_report([path], state, self.kit.logs, "kit: Squadala-v0.14.3", USER, PC, None, None))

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
        # 0144: the hookshot module's line has a name word before the version
        hs = self.log("longshot_log.hs.txt", "e" * 32, ["[hos host] coop: build hookshot v0.14.3, protocol 26", "[hos host] coop: flags: could not apply a flag of mod HS"])
        self.assertEqual(pr.read_run(str(hs), pr.Mask(), USER, PC, [])[2], "v0.14.3 (protocol 26)")
        hs2 = self.log("longshot_log.hs2.txt", "f" * 32, ["[hos host] coop: build hookshot v0.14.2-524-g3c128043a, protocol 26", "[hos host] coop: flags: could not apply a flag of mod HS2"])
        self.assertEqual(pr.read_run(str(hs2), pr.Mask(), USER, PC, [])[2], "v0.14.2-524-g3c128043a (protocol 26)")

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

    def test_ways_to_the_host_0144(self):
        # design-room-direct-way-0144 E: the direct way's outcome lines are never a problem, never counted; beside a
        # problem they are their own section, "Ways to the host" (as problem-report.ps1).
        ways = ["[hos host] coop: host: direct way: guest let through, after 1480 ms",
                "[hos host] coop: host: direct way: no, another join password",
                "[gst join] coop: join: direct way: result punched, 2210 ms",
                "[gst join] coop: join: direct way: silent 10 s, now through the relay"]
        near = "[hos host] warning: coop: save: player 2 asked for our save again: could not answer"
        for w in ways:
            self.assertEqual(pr.line_kind(w), "way")
            self.assertFalse(pr.is_problem(w))
        def report(n, lines):
            log = self.log("longshot_log.w%s.txt" % n, chr(ord("k") + n) * 32, lines)
            return pr.new_report([log], pr.read_report_state(self.root / ("ways%s.json" % n)), self.kit.logs, "", USER, PC)
        self.assertIsNone(report(1, ways))                            # the way lines alone: no report
        rep = report(2, ways + [near])
        self.assertEqual(rep[1], 1)
        self.assertIn("Ways to the host (how room guests reached the host; not problems):", rep[2])
        tail = rep[2].split("Ways to the host", 1)[1]
        for part in ("guest let through, after", "no, another join password", "result punched",
                     "silent 10 s, now through the relay"):
            self.assertIn(part, tail)
        self.assertNotIn("could not answer", tail)

    def test_filter32_held_link_void_out_and_made_not_run(self):
        for line in [
                "[hos host] coop: lift: our held Link's own PreAbyss (the game's void-out reaction) not taken 4 times in this hold",
                "[hos host] coop: lift: our held Link's own PreAbyss (the game's void-out reaction) not taken: it is in P2's hands at 1.00 -2.00 3.00",
                "[hos host] coop: lift: our held Link's own PreAbyss (the game's void-out reaction) not taken: it is in P2's hands (place not read)",
                "[hos host] coop: puppet: P2 Carry_Pvp made (actor 0x2ade188, state 3) but not run by the game after 10000 ms: kept and waited for (not a failed create)",
                "[hos host] coop: puppet: P1 Dm_Npc_Navi_Look1 made (actor 0x2ade190, state 5) but not run by the game after 10000 ms: kept and waited for (not a failed create)"]:
            self.assertFalse(pr.is_problem(line), line)
        for line in [
                "[hos host] coop: puppet: P1: actor 0x12 is a stray (its create timed out): deleted",
                "[hos host] warning: coop: native player: P2's real Player was made but not run by the game in 10000 ms, 3x: P2's copy is the plain puppet until our next zone load (failure 1 of 3 this session) (the other players keep theirs)",
                "[hos host] coop: lift: our held Link's own PreAbyss (the game's void-out reaction) not taken: something else failed"]:
            self.assertTrue(pr.is_problem(line), line)

    def test_filter33_boss_aim_no_place(self):
        self.assertFalse(pr.is_problem("[hos host] coop: bosses: Enemy_DungeonBoss_Dodongo: aim slot 1: owner (9.2, 73.4, -77.6), ours before (0.0, 0.0, 0.0): ours: no place: not written (it aims as its own)"))
        self.assertTrue(pr.is_problem("[hos host] coop: bosses: Enemy_DungeonBoss_Dodongo: aim slot 1: owner (9.2, 73.4, -77.6), ours before (0.0, 0.0, 0.0): ours: write failed: not written (it aims as its own)"))

    def test_filter43_routine_lines_0152(self):
        for line in (
            "[hos host] coop: hv preflight: Saria no ready fail",
            "[hos host] coop: copy ctx: named 0x1a2b3c (Enemy_X, P2) wrote set(w3) hash 0x1234abcd at main+0x7ae3c4 (seen, not refused)",
            "[hos host] coop: puppet: P2 CoopPuppet_Adult_Red: carried: its player's AS variables (row 307) are not written while carried, as its bones are not (its AS shows its player's command alone, as a Link copy's)",
            "[hos host] coop: boss aim guess: Barinade's beam aims at her own Target slot 0 (refused: none seen)",
            "[hos host] coop: objects: look guess: Enemy_X torch expected off: no line refused it",
            "[hos host] coop: enemy form: form root guess: a root-only move no AI asks plays when asked; overturned by it refused",
            "[hos host] coop: enemy form: form shot guess: verb 112 asked blind shoots the pack's CoopFormShot (N4); overturned by no shot (kind CoopForm_Octarock)",
            "[hos host] coop: enemy form: form water guess: a water kind made on land moves by its own Walk / Swim (N6); overturned by 'form loco: STALLED' or speed 0 (kind CoopForm_Tektite)",
            "[hos host] coop: enemy form: form wall guess: a wall / thread body made on the ground turns and bites (N5); overturned by it refused or the body falling (kind CoopForm_Skulltula)",
            "[hos host] coop: navi: our Npc_Navi is not on the actor list, sending NAVI_SAMPLE (not sent)",
            "[hos host] coop: drops: asked for the drops of Spot04 (not sent)",
            "[hos host] coop: objects: rolled Enemy_Keese shared as made 7 (not sent)",
            "[hos host] coop: ocarina heard: our game started 'Note_A' on user 0x12 (cmd 'Wait'): note, not sent (our command is not playing the Ocarina)",
            "[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 0; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x",
            "[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x",
            "[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 0; sample spacing avg 50 max 60 ms; draws 144: extrapolated 10%, starved 0%; x",
            "[hos host] coop: boss aim: Enemy_X not steered (N4 failed: no target): one owner, it goes at the owner's Link",
        ):
            self.assertFalse(pr.is_problem(line), line)
        for line in (
            "[hos host] coop: copy ctx: named 0x1a2b3c (Enemy_X, P2) wrote set(w3) hash 0x1234abcd at main+0x7ae3c4 (refused)",
            "[hos host] coop: enemy form: form move: slot B verb 112 asked, refused",
            "[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 2, own asks refused 0; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x",
            "[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; sample spacing avg 50 max 60 ms; draws 144: extrapolated 5%, starved 0%; x",
            "[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 3%; x",
            "[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 2, own asks refused 10; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x",
            "[hos host] coop: objects: share remove 0x1a reason 2 (not sent)",
            "[hos host] coop: drops: sent take P1#0x2 reason 1 (not sent)",
            "[hos host] coop: ocarina heard: our game started 'Song' on user 0x12 (cmd 'Wait'): id 4 not sent (limiter)",
            "[hos host] coop: net: Steam way lost: back on LAN",
        ):
            self.assertTrue(pr.is_problem(line), line)
        for line in (
            "[hos host] coop: net: ways: straight 40 ms, Steam 90 ms (3 of 20 lost): using straight",
            "[hos host] coop: net: ways: back on the straight way",
        ):
            self.assertEqual(pr.line_kind(line), "way", line)

    def test_quiet_mod_label_refused_0152(self):
        self.assertFalse(pr.is_problem("[hos host] coop: mod save-profiles: label_set refused: a slot is 0 to 7 (said once)"))
        for line in (
            "[hos host] coop: mod save-profiles: data_set refused: too big (said once)",
            "[hos host] coop: labels: label_set refused: a slot is 0 to 7",
        ):
            self.assertTrue(pr.is_problem(line), line)

    def test_customize_camera_lost_why_0152(self):
        head = "[hos BaseProcExecutor1] coop: look: the game camera is not turned by the Customize picture (the camera hook hands in state 4, the page is asked, a wanted direction: yes, the steer gave up on it for this opening (lost, no tries left; try 4 of 4 ended with: "
        tail = ")): the probe starts only in states 3 and 4 with a wanted direction"
        eye = head + "the eye turned 0.31 and 0.02 times the camera" + tail
        off = head + "off by 41 degrees across and 3 up for 45 frames" + tail
        for line in (eye, off):
            self.assertTrue(pr.is_problem(line), line)
            self.assertLess(len(line), pr.line_cut(line))   # (the reason and the line's end are not cut off)
        self.assertEqual(pr.fingerprint(eye), pr.fingerprint(eye.replace("0.31 and 0.02", "1.20 and 0.41")))
        self.assertNotEqual(pr.fingerprint(eye), pr.fingerprint(off))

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

    # --- fix-devlost-steamdeck-0144: the kernel's GPU lines of a device-lost record ---------------------------------------
    KWHEN = 1797069600   # (2026-12-12T10:00:00Z)
    KLINES = [
        (KWHEN - 700.0, "amdgpu: too early, outside the window"),
        (KWHEN - 30.0, "usb 1-1: new device"),
        (KWHEN - 12.0, "[drm:amdgpu_job_timedout [amdgpu]] *ERROR* ring gfx_0.0.0 timeout, signaled seq=1234, emitted seq=1236"),
        (KWHEN - 11.5, "amdgpu 0000:04:00.0: amdgpu: [gfxhub] page fault (src_id:0 ring:24 vmid:3 pasid:32771, for process "
                            "longshot pid 4242) at address 0x0000800102030000 from client 0x1b (UTCL2)"),
        (KWHEN - 11.4, "amdgpu 0000:04:00.0: amdgpu: GCVM_L2_PROTECTION_FAULT_STATUS:0x00341051"),
        (KWHEN + 2.0, "amdgpu 0000:04:00.0: amdgpu: GPU reset begin!"),
        (KWHEN + 90.0, "amdgpu: too late, outside the window"),
    ]

    def krec(self, name="crash-20261212T100000Z.txt", when=True):
        p = self.game / "bug-reports" / "pending" / name
        p.write_text(("when: 2026-12-12T10:00:00Z\n" if when else "") + f"reason: device lost\nrun_id: {'9' * 32}\n")
        return p

    def test_kernel_gpu_lines_window_filter_mask(self):
        asked = []
        got = pr.kernel_gpu_lines(self.krec(), lambda t0, t1: asked.append((t0, t1)) or self.KLINES)
        self.assertEqual(asked, [(self.KWHEN - 600, self.KWHEN + 60)])
        self.assertEqual(len(got), 4, got)
        self.assertTrue(got[0].startswith("-12.0s [drm:amdgpu_job_timedout"), got[0])
        self.assertIn("ring gfx_0.0.0 timeout", got[0])
        self.assertIn("amdgpu <addr>: amdgpu: [gfxhub] page fault (src_id=0 ring=24 vmid=3 pasid=32771, for process longshot pid 4242)", got[1])
        self.assertIn("at address <addr> from client <addr>", got[1])
        self.assertIn("FAULT_STATUS:<addr>", got[2])
        self.assertTrue(got[3].startswith("+2.0s ") and "GPU reset begin!" in got[3])
        for l in got:   # (kept, not left out: the hex and PCI addresses masked, nothing left an address)
            self.assertFalse(pr.has_address(pr.protect(l, pr.Mask(), USER, PC)), l)
        self.assertFalse(any("usb" in l or "outside" in l for l in got))

    def test_kernel_gpu_lines_nearest_twenty(self):
        lines = [(self.KWHEN - 300 + i * 10, f"amdgpu: line {i}") for i in range(40)]
        got = pr.kernel_gpu_lines(self.krec(), lambda t0, t1: lines)
        self.assertEqual(len(got), pr.KERNEL_GPU_MAX)
        nums = [int(l.rsplit(" ", 1)[1]) for l in got]
        self.assertEqual(nums, sorted(nums))   # (the log's order)
        self.assertIn(30, nums)   # (the record's time)
        self.assertNotIn(0, nums)

    def test_kernel_gpu_lines_unreadable_never_raises(self):
        self.assertIsNone(pr.kernel_gpu_lines(self.krec(), lambda t0, t1: None))
        def boom(t0, t1):
            raise RuntimeError("no")
        self.assertIsNone(pr.kernel_gpu_lines(self.krec(), boom))
        self.assertIsNone(pr.kernel_gpu_lines(self.krec("crash-x.txt", when=False), lambda t0, t1: self.KLINES))
        self.assertEqual(pr.record_when(self.krec("crash-20261212T100000Z-1.txt", when=False)), self.KWHEN)

    def test_kernel_lines_read_journal_then_dmesg(self):
        calls = []
        def fake(cmd):
            calls.append(cmd[0])
            if cmd[0] == "journalctl":
                return 0, ("1797069588.123456 steamdeck kernel: amdgpu: ring gfx timeout\n"
                           "-- Boot 1 --\n1797069590.5 steamdeck kernel: drm: x\n"), ""
            return None
        self.addCleanup(setattr, pr, "_command_out", pr._command_out)
        pr._command_out = fake
        self.assertEqual(self.real_kernel_lines_read(1, 2), [(1797069588.123456, "amdgpu: ring gfx timeout"), (1797069590.5, "drm: x")])
        self.assertEqual(calls, ["journalctl"])
        pr._command_out = lambda cmd: (0, "", "Hint: You are currently not seeing messages from other users and the system.") \
            if cmd[0] == "journalctl" else (1, "", "dmesg: read kernel buffer failed: Operation not permitted")
        self.assertIsNone(self.real_kernel_lines_read(1, 2))

    def test_devlost_record_sends_kernel_lines(self):
        pr.set_choice(self.kit, True)
        log = self.log("longshot_log.9.txt", "9" * 32, ["[hos host] frame", "[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST"])
        self.krec()
        (self.game / "bug-reports" / "pending" / "crash-20261212T110000Z.txt").write_text(
            f"when: 2026-12-12T11:00:00Z\nreason: exception\nrun_id: {'9' * 32}\n")
        pr.kernel_lines_read = lambda t0, t1: self.KLINES
        z = self.add([log])
        files = zip_text(z)
        dl, other = files["crash-record-1.txt"], files["crash-record-2.txt"]
        self.assertIn("The kernel's GPU lines: 4", dl)
        self.assertIn("ring gfx_0.0.0 timeout", dl)
        self.assertIn("GPU reset begin!", dl)
        self.assertNotIn("0000:04:00.0", dl)
        self.assertNotIn("address was left out", dl.split("The kernel's GPU lines")[1])   # (the record's 'when:' line is, as before)
        self.assertNotIn("kernel", other)
        self.assertEqual(pr.check_zip(z, USER, PC), "")

    def test_devlost_run_found_in_shared_log(self):
        # fix-devlost-no-log-context-0152 (rows 2169 2172), as problem-send.ps1: a run that started again in the same log
        a, b, c = "a1" * 16, "b2" * 16, "c3" * 16
        log = self.log("longshot_log.txt", a, ["[hos host] GPU: First Card"] + [f"[hos host] first run {i} " + "x" * 200 for i in range(500)]
                       + ["[hos host] error: VK_ERROR_DEVICE_LOST first", f"[hos host] run_id: {b}", "[hos host] GPU: Second Card",
                          "[hos host] second run", f"[hos host] coop: the last crash was run_id: {c}", "[hos host] error: VK_ERROR_DEVICE_LOST second",
                          f"[hos host] run_id: {'d4' * 16}", "[hos host] error: VK_ERROR_DEVICE_LOST third"])
        rec = self.krec()
        rec.write_text(f"reason: device lost\nrun_id: {b}\nlog: longshot_log.txt\n")
        tail, gpu = pr.devlost_lines(rec, [log])
        self.assertEqual(len(tail), 5)
        self.assertIn("LOST second", tail[-1])
        self.assertEqual(gpu, ["[hos host] GPU: Second Card"])
        self.assertEqual(len([l for l in pr.crashed_run(a, "", [log]) if l.strip()]), 503)
        self.assertIsNone(pr.crashed_run(c, "longshot_log.txt", [log]))   # (another run's log by its name, or a quoted id: no)
        self.assertIsNone(pr.crashed_run("", "longshot_log.txt", [log]))

    def test_crashed_run_of_a_huge_log(self):
        # review-fix-devlost-no-log-context-0152: only a huge run's first and last lines are kept; a log that is gone is passed over
        log = self.log("longshot_log.txt", "a1" * 16, [f"[hos host] line {i}" for i in range(300)])
        for k, v in (("RUN_HEAD", 10), ("RUN_TAIL", 100)):
            self.addCleanup(setattr, pr, k, getattr(pr, k))
            setattr(pr, k, v)
        got = [l for l in pr.crashed_run("a1" * 16, "", [str(log) + ".gone", log])]
        self.assertEqual(len(got), 110)
        self.assertIn("a1" * 16, got[0])
        self.assertIn("line 299", [l for l in got if l][-1])

    def test_devlost_record_without_its_log(self):
        # fix-devlost-no-log-context-0152: no log of the run: the record says so, the kernel's lines and the cards still go
        pr.set_choice(self.kit, True)
        log = self.log("longshot_log.txt", "8" * 32, ["[hos host] other run line", "[hos host] error: VK_ERROR_DEVICE_LOST other"])
        self.krec()
        pr.kernel_lines_read = lambda t0, t1: self.KLINES
        z = self.add([log])
        dl = zip_text(z)["crash-record-1.txt"]
        self.assertIn("The crashed run's log was not found (looked in 1 log file(s))", dl)
        self.assertIn("This PC's graphics cards: 1", dl)
        self.assertIn("NVIDIA Test 9000, driver nvidia (570.86.16)", dl)
        self.assertIn("The kernel's GPU lines: 4", dl)
        self.assertNotIn("other run line", dl)
        self.assertNotIn("The log's ", dl)
        self.assertEqual(pr.check_zip(z, USER, PC), "")

    def test_devlost_run_found_in_running_games_log(self):
        # fix-devlost-no-log-context-0152: another game still open: the reports leave longshot_log.txt out, a crashed run is found in it
        pr.set_choice(self.kit, True)
        self.kit.logs.mkdir(parents=True, exist_ok=True)
        (self.kit.logs / "longshot_log.txt").write_text(f"[hos host] run_id: {'9' * 32}\n[hos host] frame\n[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST\n")
        self.krec()
        old = pr.game_running
        self.addCleanup(setattr, pr, "game_running", old)
        pr.game_running = lambda: True
        z = pr.add_report(self.kit, "kit: test", None, [self.game], USER, PC)
        self.assertIn("up to the 'device lost' line", zip_text(z)["crash-record-1.txt"])

    def test_devlost_record_kernel_not_readable(self):
        pr.set_choice(self.kit, True)
        log = self.log("longshot_log.9.txt", "9" * 32, ["[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST"])
        self.krec()
        z = self.add([log])
        self.assertIn("kernel log: not readable (journalctl/dmesg)", zip_text(z)["crash-record-1.txt"])
        self.assertEqual(pr.check_zip(z, USER, PC), "")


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

    def test_address_words(self):
        """Only the address goes, the words beside it stay (the same as problem_send_test.ps1's list)."""
        for typed, want in (
                ("TEST text a.b@example.com and the door shut", "TEST text <address> and the door shut"),
                ("Mail me: me@home, or see (www.example.org/x?y=1).", "Mail me: <address>, or see <address>)."),
                ("Join myhost:27510 then 203.0.113.9:27510 failed", "Join <address> then <public-1>:27510 failed"),
                ("\u95e8example.com\u5f00", "\u95e8<address>\u5f00"),
                ("Sur b\u00fccher.example.com la porte", "Sur <address> la porte"),
                ("See https://myhost.example.org/x?y=1 or http://nas/x now", "See <address> or <address> now"),
                ("At my_host.example.org, a/host.example.org and host.example.org- too", "At <address>, <address> and <address> too"),
                ("Shared on \\\\MYNAS\\share\\x and v203.0.113.9 twice", "Shared on <address> and <address> twice"),
                ("Sur caf\u00e9.example ou \u00e9.example.com la", "Sur <address> ou <address> la"),
                ("To a.b@\u4f8b or host\u200b.example.org now", "To <address>\u4f8b or <address> now"),
                ("\uff12\uff10\uff13\uff0e\uff10\uff0e\uff11\uff11\uff13\uff0e\uff19 fell", "<public-1> fell"),
                ("It fell...then mods/foo.zip and/or v0.15.2 broke", "It fell...then mods/foo.zip and/or v0.15.2 broke"),
                ("Look in coop.ini and longshot_log.txt @ the door", "Look in coop.ini and longshot_log.txt @ the door")):
            self.assertEqual(pr.mask_note(typed, USER, PC, set()), want)

    def test_masking(self):
        names = {"Mido"}
        m = pr.mask_note("Mido hosted on 192.168.1.20.\tInvite code: ABCDE-FGHJK-LMNPQ! testuser on testpc-01 saw it?\x07 "
                         "Then myhost.duckdns.org went away. The end", USER, PC, names)
        for secret in ("Mido", "192.168", "ABCDE", "testuser", "testpc", "duckdns", "\x07", "\t"):
            self.assertNotIn(secret, m, secret)
        self.assertIn("<name> hosted on <lan-1>.", m)
        self.assertIn("Then <address> went away.", m)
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


class PlayerReport(unittest.TestCase):
    """The reports a player sends from the game: the same checks as player_report_test.ps1, on the same golden files."""
    FIXTURES = Path(__file__).resolve().parents[3] / "tests" / "fixtures" / "player-report"
    RELEASE = "kit: Squadala-v0.15.3-windows (release v0.15.3)"   # (the golden file's kit line)

    def setUp(self):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.root = Path(td.name)
        self.kit = pr.Kit(self.root / "kit")
        self.kit.logs.mkdir(parents=True)
        self.game = self.root / "game"
        self.game.mkdir()
        self.log = self.game / "longshot_log.txt"
        self.golden = json.loads((self.FIXTURES / "request-v1" / "report.json").read_text(encoding="utf-8"))
        self.calls = []
        for k, v in (("OOT_COOP_PROBLEM_SEND_URL", None), ("OOT_COOP_PROBLEM_ADDRESS_LOOKUP", "off")):
            old = os.environ.get(k)
            self.addCleanup(lambda k=k, old=old: os.environ.pop(k, None) if old is None else os.environ.__setitem__(k, old))
            os.environ.pop(k, None) if v is None else os.environ.__setitem__(k, v)

    def request(self, rid=None, picture=None, under="diagnostics/bug-reports", log=None, age=0, **values):
        rid = rid or self.golden["id"]
        f = self.game / under / "coop-player" / rid
        f.mkdir(parents=True)
        f.joinpath("picture.png").write_bytes(picture or (self.FIXTURES / "request-v1" / "picture.png").read_bytes())
        f.joinpath("report.json").write_text(json.dumps({**self.golden, "id": rid, **values}), encoding="utf-8")
        if age:
            os.utime(f / "report.json", (time.time() - age,) * 2)
        text = (self.FIXTURES / "request-v1" / "game-log.txt").read_text(encoding="utf-8")
        if log is not None:
            text = "\n".join(log) + f"\n[hos host] coop: player report {self.golden['id']} sent to the kit\n"
        self.log.write_text(text.replace(self.golden["id"], rid), encoding="utf-8")
        return f

    def sent(self, z, url, install, rid):
        self.calls.append((install, rid))
        return "sent", "report #42"

    def look(self, send=None, version=RELEASE, **more):
        return pr.player_reports(self.kit, version, [self.game], logs=[str(self.log)], send=send, url="https://x.example/v1",
                                 user=USER, pc=PC, **more)

    def result(self, f):
        try:
            return (f / "result.txt").read_text(encoding="utf-8").strip()
        except OSError:
            return ""

    def zips(self, sub=""):
        return sorted((self.kit.send_dir / sub).glob("*.zip"))

    def sent_text(self):
        with zipfile.ZipFile(self.zips("sent")[-1]) as z:
            return z.read("problem-report.txt").decode("utf-8")

    # --- the form with no game ("Report a problem": player-form) ---
    def window(self):
        f = pr.player_form_dir(self.kit) / "bug-reports" / "coop-player" / "7b1e9d04c2a84f6e9a3c5d8f0e6b2a41"
        f.mkdir(parents=True)
        f.joinpath("report.json").write_bytes((self.FIXTURES / "request-window-v1.json").read_bytes())
        return f

    def look_form(self, kit, version, pending, user, pc):
        return pr.player_reports(kit, self.RELEASE, [pr.player_form_dir(kit)], pending, [str(self.log)], self.sent,
                                 "https://x.example/v1", USER, PC)

    def form(self, *answers, tools=("zenity",)):
        """A form whose dialogs give these answers (None: Cancel); what each was asked is kept in self.asked."""
        self.asked, left = [], list(answers)

        def run(cmd, **_):
            self.asked.append(cmd)
            if "--info" in cmd or "--msgbox" in cmd:
                return subprocess.CompletedProcess(cmd, 0, "", "")
            a = left.pop(0)
            return subprocess.CompletedProcess(cmd, 1 if a is None else 0, "" if a is None else a + "\n", "")
        return pr.PlayerForm(env={"DISPLAY": ":0"}, which=lambda n: "/usr/bin/" + n if n in tools else None, run=run, isatty=False)

    def requests(self):
        return pr.player_folders([pr.player_form_dir(self.kit)])

    def test_window_golden(self):
        f = self.window()
        self.log.write_bytes((self.FIXTURES / "request-v1" / "game-log.txt").read_bytes())
        self.look_form(self.kit, "", True, "", "")
        self.assertEqual(self.result(f), "sent 42")
        self.assertEqual(self.sent_text().replace("\r\n", "\n"), (self.FIXTURES / "upload-window-v1.txt").read_text(encoding="utf-8"))
        with zipfile.ZipFile(self.zips("sent")[-1]) as z:
            self.assertEqual(z.namelist(), ["problem-report.txt"])

    def test_window_no_game(self):
        f = self.window()   # (no game built yet: no log)
        self.look_form(self.kit, "", True, "", "")
        self.assertEqual(self.result(f), "sent 42")
        self.assertIn("Log: not found", self.sent_text())

    def test_window_waiting(self):
        self.assertFalse(pr.player_waiting(self.kit))
        self.window()
        self.assertTrue(pr.player_waiting(self.kit))   # (closed before it was sent: the next start sends it)

    def test_form_request(self):
        f = pr.form_request(self.kit, "crash", "x" * 600)
        got = json.loads((f / "report.json").read_text(encoding="utf-8"))
        want = json.loads((self.FIXTURES / "request-window-v1.json").read_text(encoding="utf-8"))
        self.assertEqual((got.pop("id"), len(got.pop("text")), len(got.pop("made"))), (f.name, 500, len(want.pop("made"))))
        del want["id"], want["text"]
        self.assertEqual(got, want)
        self.assertEqual([p.name for p in f.iterdir()], ["report.json"])

    def test_form_zenity(self):
        self.assertEqual(pr.player_form(self.kit, form=self.form("Door or switch\tIt stays shut"), look=self.look_form), 0)
        self.assertEqual(self.asked[-1][-1], "Sent (report #42). Thank you!")
        self.assertIn("Kind: door", self.sent_text())
        self.assertIn("Said: It stays shut", self.sent_text())

    def test_form_cancel_sends_nothing(self):
        for tools, answers in ((("zenity",), [None]), (("kdialog",), [None]), (("kdialog",), ["door", None])):
            self.assertEqual(pr.player_form(self.kit, form=self.form(*answers, tools=tools), look=self.fail), 0)
            self.assertEqual(self.requests(), [])

    def test_form_too_little(self):
        pr.player_form(self.kit, form=self.form(" \tshort", "\tlong enough words"), look=self.look_form)
        self.assertEqual(self.asked[1][-1], pr.PLAYER_FORM_SHORT)
        self.assertIn("Kind: other", self.sent_text())
        self.assertEqual(len(self.requests()), 1)

    def test_form_kdialog(self):
        pr.player_form(self.kit, form=self.form("boss", "", tools=("kdialog",)), look=self.look_form)
        self.assertIn("Kind: boss", self.sent_text())
        self.assertIn("Said: (nothing typed)", self.sent_text())

    def test_form_terminal(self):
        for last, sent in (("n", 0), ("", 0), ("y", 1)):
            left, said = ["2", "The door", last], []
            form = pr.PlayerForm(env={}, which=lambda n: None, read=lambda _: left.pop(0), out=said.append, isatty=True)
            pr.player_form(self.kit, form=form, look=self.look_form)
            self.assertEqual(len(self.calls), sent)
        self.assertEqual(said[-1], "Sent (report #42). Thank you!")

    def test_form_nowhere_to_ask(self):
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(pr.player_form(self.kit, form=self.form(tools=()), look=self.fail), 1)
        self.assertIn("--report", err.getvalue())

    def test_form_said(self):
        f = pr.form_request(self.kit, "other", "words enough")
        self.assertIn("next start", pr.form_said(f))
        for line, said in (("sent", "Sent. Thank you!"), ("sent 7", "report #7"), ("kept offline", "No internet"), ("kept dev", "test build"),
                           ("limit", "Too many"), ("held bot too old", "collect-logs.sh")):
            pr.write_player_result(f, line)
            self.assertIn(said, pr.form_said(f))

    def test_golden(self):
        f = self.request()
        self.assertEqual([r for _, r in self.look(self.sent)], ["sent"])
        self.assertEqual(self.result(f), "sent 42")
        self.assertEqual(self.calls[0][1], self.golden["id"])
        s = pr.read_send_state(self.kit.send_state)
        self.assertEqual((s["send"], s["ask"], s["install"]), ("", 0, self.calls[0][0]))   # (automatic reports: still unanswered)
        text = self.sent_text()
        self.assertEqual(text.replace("\r\n", "\n"), (self.FIXTURES / "upload-v1.txt").read_text(encoding="utf-8"))
        self.assertIsNone(re.search(r"(?<!\r)\n", text))
        with zipfile.ZipFile(self.zips("sent")[0]) as z:
            self.assertEqual(sorted(z.namelist()), ["picture.png", "problem-report.txt"])
            self.assertEqual(z.read("picture.png"), (f / "picture.png").read_bytes())
        self.assertEqual(self.look(self.sent), [])
        self.assertEqual(len(self.calls), 1)
        self.assertEqual(list(self.kit.send_dir.glob("*.player")), [])

    def test_masked(self):
        f = self.request(text="My friend Saria at 203.0.113.9 on testpc-01 said: invite code: ABCDE-FGHJK-LMNPQ. See "
                              "myhost.duckdns.org. C:\\Users\\Bob\\x broke", scene="10.1.2.3 x", form="a\nb", module="v<1>",
                         players="many", kind="other thing",
                         log=["[hos host] coop: player 2 'Saria' joined", "[hos host] coop: lost 203.0.113.9:27510 of Saria",
                              "[hos host] coop: relay myhost.duckdns.org:27510", "[hos host] vk: a frame",
                              "[hos host] coop: " + "y" * 500, "[hos host] coop: bell\x07 testuser"])
        self.look(self.sent)
        self.assertEqual(self.result(f), "sent 42")
        t = self.sent_text()
        self.assertIsNone(re.search(r"Saria|203\.0\.113|testpc-01|ABCDE|duckdns|Bob|testuser|10\.1\.2\.3|\x07|vk: a frame", t), t)
        self.assertIn("Said: My friend <name> at <public-1> on <pc> said: invite code: (removed)", t)
        self.assertNotIn("a part with an address", t)
        for want in ("See <address>. ", "Kind: other      Picture: yes      About: -", "? players", "form ab,",
                     "Module: v1 (", "Log: the last 5 lines"):
            self.assertIn(want, t)
        self.assertLessEqual(max(len(l) for l in t.split("\r\n")), 300)

    def test_codes_and_own_name(self):
        f = self.request(text="Join HPAJ-ZC7K or s-0abcdefghjkmn or abcde-fghjk-lmnpq-rstuv-wx, says Cucco-5515. Door-side Wall-Trap ok",
                         log=["[hos host] coop: name: none in coop.ini: now Cucco-5515",
                              "[hos host] coop: host: relay: join code HPAJ-ZC7K. Give your friends HPAJ-ZC7K@203.0.113.9:27530 "
                              "(Join.bat takes it as the server address)",
                              '[hos host] coop: join: room "lake-gang" found on the relay: connecting through it'])
        self.look(self.sent)
        self.assertEqual(self.result(f), "sent 42")
        t = self.sent_text()
        self.assertIsNone(re.search(r"HPAJ|0abcdef|lmnpq|Cucco|lake-gang|203\.0", t), t)
        self.assertIn("Said: Join <code> or <code> or <code>, says <name>. Door-side Wall-Trap ok", t)
        self.assertIn("join code <code>. Give your friends <code>@<public-", t)

    def test_mark_with_no_zip(self):
        f = self.request()
        self.kit.send_dir.mkdir(parents=True, exist_ok=True)
        (self.kit.send_dir / f"20260101-000000-{f.name}.zip.player").write_text(str(f), encoding="utf-8")
        self.look(self.sent)
        self.assertEqual(self.result(f), "sent 42")
        self.assertEqual(list(self.kit.send_dir.glob("*.player")), [])

    @unittest.skipUnless(sys.platform.startswith("linux"), "flock")
    def test_the_next_game_has_its_own_watch(self):
        """The game before is closed and its watch still sends: the next game's watch looks all the same."""
        looks, starts = [], ["7", "7", "8"]
        with pr.Lock(self.kit.logs, "player-watch-1", 0):
            pr.player_watch(self.kit, 2, "v", USER, PC, sleep=lambda s: None, start=lambda pid: starts.pop(0),
                            look=lambda kit, version, dirs, pending=False, **k: looks.append(pending))
        self.assertEqual(looks, [False, True])
        self.assertFalse((self.kit.logs / ".problem-player-watch-2.lock").exists())

    def test_nothing_typed_and_a_long_log(self):
        self.request(text="", picture=None, role="solo", players=1, log=[f"[hos host] coop: line {i} " + "z" * 270 for i in range(1, 901)])
        self.look(self.sent)
        t = self.sent_text()
        self.assertIn("Said: (nothing typed)\r\n", t)
        self.assertIn("Session: solo, 1 players", t)
        self.assertLessEqual(len(t.encode("utf-8")), 96 * 1024)
        self.assertIn("line 900 ", t)
        self.assertIn(f"Log: the last {t.count('coop: line')} lines", t)

    def test_marker(self):
        f = self.request()
        self.log.write_text("[hos host] coop: no marker yet\n", encoding="utf-8")
        self.assertEqual(self.look(self.sent), [])
        self.assertEqual(self.result(f), "")
        os.utime(f / "report.json", (time.time() - 20,) * 2)
        self.look(self.sent)
        self.assertIn("\r\nLog: not found\r\n", self.sent_text())

    def test_marker_far_behind(self):
        self.request()
        self.addCleanup(setattr, pr, "PLAYER_LOG_WINDOW", pr.PLAYER_LOG_WINDOW)
        pr.PLAYER_LOG_WINDOW = 4096
        with open(self.log, "a", encoding="utf-8") as g:
            g.write("[hos host] vk: later\n" * 2000)
        self.look(self.sent)
        self.assertIn("Log: the last 5 lines", self.sent_text())

    def test_not_a_request(self):
        f = self.request()
        (f / "report.json").unlink()
        self.assertEqual(self.look(self.sent), [])
        self.assertEqual(self.result(f), "")
        os.utime(f, (time.time() - 90000,) * 2)
        self.look(self.sent, pending=True)
        self.assertFalse(f.exists())
        f = self.request()
        (f / "report.json").write_text('{"v":1,"id":"x"', encoding="utf-8")
        self.look(self.sent)
        self.assertEqual(self.result(f), "held report not readable")

    @staticmethod
    def png(w, h, form=b"\x08\x02\0\0\0", extra=b"", data=bytes(20)):
        def chunk(kind, d):
            return len(d).to_bytes(4, "big") + kind + d + bytes(4)
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", w.to_bytes(4, "big") + h.to_bytes(4, "big") + form) + extra
                + chunk(b"IDAT", data) + chunk(b"IEND", b""))

    def test_picture_rules(self):
        png = self.png
        self.assertEqual(pr.picture_problem(png(640, 360)), "")
        self.assertEqual(pr.picture_problem((self.FIXTURES / "request-v1" / "picture.png").read_bytes()), "")
        text = (3).to_bytes(4, "big") + b"tEXtA\0B" + bytes(4)
        for bad in (png(641, 360), png(640, 361), png(0, 5), png(8, 6, b"\x08\x06\0\0\0"), png(8, 6, b"\x10\x02\0\0\0"),
                    png(8, 6, b"\x08\x02\0\0\x01"), png(8, 6, extra=text), png(8, 6) + b"abc", png(8, 6)[:61], bytes(100),
                    png(8, 6, data=bytes(819200))):
            self.assertNotEqual(pr.picture_problem(bad), "")

    def test_picture_left_out(self):
        self.request(picture=self.png(641, 360))
        self.look(self.sent)
        self.assertIn("Picture: no (not taken)", self.sent_text())
        for z in self.zips("sent"):
            z.unlink()
        big = self.png(640, 360, data=os.urandom(700000))
        f = self.request("d" * 32, picture=big)
        self.look(self.sent)
        self.assertEqual(self.result(f), "sent 42")
        self.assertIn("Picture: yes", self.sent_text())   # (it does not shrink, and still fits the bot's 900 KB)
        for z in self.zips("sent"):
            z.unlink()
        self.addCleanup(setattr, pr, "PLAYER_ZIP_BYTES", pr.PLAYER_ZIP_BYTES)
        pr.PLAYER_ZIP_BYTES = 512 * 1024
        f = self.request("c" * 32, picture=big)
        self.look(self.sent)
        self.assertEqual(self.result(f), "sent 42")
        self.assertIn("Picture: no (too large)", self.sent_text())

    def test_gate(self):
        z = pr.write_zip({"problem-report.txt": "Squadala! problem report: 1 new problem(s)\r\n", "picture.png": self.png(8, 6)}, self.root / "a.zip")
        self.assertTrue(pr.check_zip(z).startswith("file name"))
        head = pr.PLAYER_HEADER + self.golden["id"] + "\r\n"
        z = pr.write_zip({"problem-report.txt": head, "crash-record-1.txt": "x"}, self.root / "b.zip")
        self.assertEqual(pr.check_zip(z), "files")
        z = pr.write_zip({"problem-report.txt": head, "picture.png": self.png(8, 6)}, self.root / "c.zip")
        self.assertEqual(pr.check_zip(z), "")

    def test_offline_then_sent(self):
        f = self.request()
        never = lambda *a: self.fail("must not be called")  # noqa: E731
        self.look(lambda *a: ("retry", "no answer"))
        self.assertEqual(self.result(f), "kept offline")
        self.assertEqual(self.look(never), [])
        auto = pr.write_zip({"problem-report.txt": "Squadala! problem report: 1 new problem(s)\r\n"},
                            self.kit.send_dir / f"20261121-000000-{'b' * 32}.zip")
        self.assertTrue(pr.player_waiting(self.kit))
        self.assertEqual([r for _, r in self.look(self.sent, pending=True)], ["sent"])
        self.assertEqual(self.result(f), "sent 42")
        self.assertTrue(auto.exists())   # (automatic reports are not on)
        pr.set_choice(self.kit, True)
        mark = auto.with_name(auto.name + ".player")
        mark.write_text(str(f), encoding="utf-8")
        self.assertEqual(pr.send_queue(self.kit, "https://x.example/v1", never), [])
        mark.unlink()
        self.assertEqual(len(pr.send_queue(self.kit, "https://x.example/v1", self.sent)), 1)
        os.utime(f / "result.txt", (time.time() - 90000,) * 2)
        self.look(self.sent, pending=True)
        self.assertFalse(f.exists())

    def test_the_bots_other_answers(self):
        f = self.request()
        self.look(lambda *a: ("refused", "answer 422"))
        self.assertEqual(self.result(f), "held bot too old")
        self.assertIn("collect-logs", (self.kit.send_dir / "result.txt").read_text(encoding="utf-8"))
        a, b = self.request("c" * 32, age=40), self.request("d" * 32, under="bug-reports", age=20)
        answers = [("retry", "answer 429"), ("duplicate", "report #9")]
        self.look(lambda *_: answers.pop(0))
        self.assertEqual({self.result(a), self.result(b)}, {"limit", "sent 9"})

    def test_day_limit_and_test_kit(self):
        for _ in range(10):
            self.assertTrue(pr.player_day(self.kit))
        f = self.request()
        self.look(lambda *a: self.fail("must not be called"))
        self.assertEqual((self.result(f), self.zips()), ("limit", []))
        self.assertTrue(pr.player_day(self.kit, "2099-01-01"))
        (self.kit.send_dir / "player-day.txt").unlink()
        f = self.request("c" * 32)
        self.assertEqual(self.look(None, "kit: test"), [])
        self.assertEqual((self.result(f), self.zips(), len(self.zips("held"))), ("kept dev", [], 1))

    def test_logs_and_watch(self):
        (self.kit.logs / "game-output.log").write_text("x\n")
        (self.kit.logs / "game-output-player2.log").write_text("x\n")
        self.assertEqual({Path(f).name for f in pr.player_logs(self.kit)}, {"game-output.log", "game-output-player2.log"})
        looks, starts = [], ["7", "7", "7", "8"]   # (the process id is another process's at the fourth look)
        pr.player_watch(self.kit, 1, "v", USER, PC, sleep=lambda s: None, start=lambda pid: starts.pop(0),
                        look=lambda kit, version, dirs, pending=False, **k: looks.append(pending))
        self.assertEqual(looks, [False, False, True])

    def test_start_sh_starts_the_watch(self):
        text = (Path(pr.__file__).parent / "start.sh").read_text(encoding="utf-8")
        self.assertIn('player-watch-bg "$$"', text)
        self.assertEqual(len(re.findall(r"^ +kit_player_watch$", text, re.M)), 2)   # (one game, local co-op)

    @unittest.skipUnless(sys.platform.startswith("linux"), "/proc and flock")
    def test_watch_as_the_kit_runs_it(self):
        (self.root / "kit" / "VERSION.txt").write_text(self.RELEASE + "\n")
        self.game = self.root / "kit" / "data" / "game"
        self.game.mkdir()
        self.log = self.game / "longshot_log.txt"
        pr.set_choice(self.kit, False)
        env = {**os.environ, "OOT_COOP_PROBLEM_SEND_URL": "http://127.0.0.1:1/v1/problem-report"}
        cmd = [sys.executable, "-I", "-B", pr.__file__, "--kit", str(self.root / "kit"), "player-watch"]
        with subprocess.Popen(["sleep", "60"]) as game:
            w = subprocess.Popen(cmd + [str(game.pid)], env=env)
            try:
                time.sleep(1)
                self.assertEqual(subprocess.run(cmd + [str(game.pid)], env=env, timeout=20).returncode, 0)   # (a second one ends)
                f = self.request()
                end = time.monotonic() + 30
                while not self.result(f) and time.monotonic() < end:
                    time.sleep(0.2)
                self.assertEqual(self.result(f), "kept offline")
                self.assertIsNone(w.poll())
            finally:
                game.kill()
                game.wait()
            self.assertEqual(w.wait(20), 0)


class PackTail(unittest.TestCase):
    """fix-pack-make-crash-0144: the failed pack make's kept lines (longshot-install.sh squadala_pack_fail_tail) go into a
    report that has the game's 'no puppet pack' line, masked, under their heading; never into one without it."""

    def test_pack_tail(self):
        with tempfile.TemporaryDirectory() as d:
            tail = Path(d) / "pack-make-failed.txt"
            tail.write_text("why: the make crashed (signal 6, SIGABRT: its Python or a native part stopped itself)\n"
                            "pack-make.log (last lines):\n"
                            '  File "/home/testuser/Squadala/data/tools/puppet_pack/bfres.py", line 120 in read\n', encoding="utf-8")
            log = Path(d) / "longshot_log.txt"
            log.write_text("[hos host] run_id: abcf3030abcf3030abcf3030abcf3030\n[hos host] coop: look: no puppet pack at <profile>/mods/"
                           "coop-puppet (Longshot 4): no such folder; the kit's start said: the make failed: it crashed (signal 6)\n", encoding="utf-8")
            state = {"choice": "on", "runs": [], "sent": {}}
            rep = pr.new_report([str(log)], state, Path(d), "", USER, PC, pack_tail_file=tail)
            self.assertIsNotNone(rep)
            self.assertEqual(rep[1], 1)
            self.assertIn(pr.PACK_TAIL_HEADING, rep[2])
            self.assertIn('bfres.py", line 120 in read', rep[2])
            self.assertNotIn("testuser", rep[2])
            log2 = Path(d) / "longshot_log.1.txt"
            log2.write_text("[hos host] run_id: abd03030abd03030abd03030abd03030\n[hos host] coop: boss: could not move into the boss "
                            "room after 5 tries; giving up\n", encoding="utf-8")
            rep2 = pr.new_report([str(log2)], {"choice": "on", "runs": [], "sent": {}}, Path(d), "", USER, PC, pack_tail_file=tail)
            self.assertIsNotNone(rep2)
            self.assertNotIn(pr.PACK_TAIL_HEADING, rep2[2])


class FaultMap(unittest.TestCase):
    """build-devlost-fault-map-0144 (patches-v4 0086): start.sh sets RX_VK_FAULT_MAP=1 for the game only when one of the newest
    5 crash records of its game folders (pending or sent) says the GPU device was lost; a player's own value is kept; and the
    renderer's 'vk: fault map:' start line is among a device-lost record's GPU lines."""

    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.root = Path(self._td.name)
        self.kit_dir = self.root / "kit"
        (self.kit_dir / "logs").mkdir(parents=True)
        self.game = self.root / "game"
        self.pend = self.game / "diagnostics" / "bug-reports" / "pending"
        self.pend.mkdir(parents=True)

    def tearDown(self):
        self._td.cleanup()

    def rec(self, name, reason, folder=None, extra=""):
        p = (folder or self.pend) / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(f"when: 2026-12-18T10:00:00Z\nreason: {reason}\nrun_id: {'a' * 32}\n{extra}", encoding="utf-8")
        return p

    def test_none_or_other_reasons(self):
        self.assertFalse(pr.devlost_recent([self.game]))
        self.rec("crash-20261218T100000Z.txt", "exception")
        self.rec("crash-20261218T110000Z.txt", "hos_fatal")
        self.rec("unclean-20261218T120000Z.txt", "ended without a clean exit", extra="log_tail_device_lost: no\n")
        self.assertFalse(pr.devlost_recent([self.game]))
        # (the words in another line, not the reason: no)
        self.rec("crash-20261218T130000Z.txt", "exception", extra="note: device lost\n")
        self.assertFalse(pr.devlost_recent([self.game]))

    def test_device_lost_record(self):
        self.rec("crash-20261218T100000Z.txt", "device lost")
        self.assertTrue(pr.devlost_recent([self.game]))

    def test_unclean_device_lost(self):
        self.rec("unclean-20261218T100000Z.txt", "ended without a clean exit", extra="log_tail_device_lost: yes\n")
        self.assertTrue(pr.devlost_recent([self.game]))

    def test_sent_record_counts(self):
        self.rec("crash-20261218T100000Z.txt", "device lost", folder=self.pend.parent / "sent")
        self.assertTrue(pr.devlost_recent([self.game]))

    def test_only_the_newest_five(self):
        self.rec("crash-20261218T090000Z.txt", "device lost")
        for h in range(10, 15):
            self.rec(f"crash-20261218T{h}0000Z.txt", "exception")
        self.assertFalse(pr.devlost_recent([self.game]))
        self.rec("crash-20261218T150000Z.txt", "device lost")
        self.assertTrue(pr.devlost_recent([self.game]))

    # --- fix-devlost-w5700-over-share-r2-0152 (row 2147): the loss leaves a mark in install.json that outlives its record -----
    def squadala(self, days=None):
        """A Squadala home with a build; days: a mark that old. pr.Kit finds it."""
        home = self.root / "sq"
        sq = home / "longshot-9" / "builds" / "aa"
        sq.mkdir(parents=True, exist_ok=True)
        mark = "" if days is None else f',\n  "devlost_seen": "{time.strftime("%Y-%m-%d", time.gmtime(time.time() - days * 86400))}"'
        (home / "install.json").write_text(f'{{\n  "v": "1",\n  "game_dir": "{sq.as_posix()}"{mark}\n}}\n', encoding="utf-8")
        old = pr.Kit.squadala_game, pr.Kit.game_dirs

        def game(kit):
            kit.squadala_dir = home
            return sq

        def back():
            pr.Kit.squadala_game, pr.Kit.game_dirs = old
        self.addCleanup(back)
        pr.Kit.squadala_game, pr.Kit.game_dirs = game, lambda kit: [sq]
        return home, sq

    def armed(self):
        return pr.main(["--kit", str(self.kit_dir), "fault-map"]) == 0

    def test_mark_written_and_outlives_the_record(self):
        home, sq = self.squadala()
        self.assertFalse(self.armed())   # (no loss: not armed, no mark)
        self.assertNotIn("devlost_seen", (home / "install.json").read_text())
        rec = self.rec("crash-20261218T100000Z.txt", "device lost", folder=sq / "diagnostics" / "bug-reports" / "pending")
        self.assertTrue(self.armed())
        d = json.loads((home / "install.json").read_text())
        self.assertEqual((d["devlost_seen"], d["v"], d["game_dir"]), (time.strftime("%Y-%m-%d", time.gmtime()), "1", sq.as_posix()))
        rec.unlink()
        self.assertTrue(self.armed())

    def test_mark_age(self):
        self.squadala(10)
        self.assertTrue(self.armed())
        self.squadala(59)
        self.assertTrue(self.armed())
        self.squadala(61)
        self.assertFalse(self.armed())

    def test_other_seats_folder(self):
        home, sq = self.squadala()
        self.rec("crash-20261218T100000Z.txt", "device lost", folder=sq.parent / "bb" / "diagnostics" / "bug-reports" / "sent")
        self.assertTrue(self.armed())
        self.assertTrue(pr.devlost_seen(home))

    def test_mark_on_send(self):
        for reason, want in (("exception", False), ("device lost", True)):
            home, _ = self.squadala()
            kit = pr.Kit(self.kit_dir)
            kit.send_dir.mkdir(parents=True, exist_ok=True)
            pr.write_send_state(kit.send_state, {**pr.read_send_state(kit.send_state), "send": "on", "install": "a" * 32})
            pr.write_zip({"problem-report.txt": "x\r\n", "crash-record-1.txt": f"crash-20261218T100000Z.txt\r\nreason: {reason}\r\n"},
                         kit.send_dir / f"20261218-100000-{'b' * 32}.zip")
            self.assertEqual([r for _, r in pr.send_queue(kit, "https://x.org/p", lambda *a: ("sent", ""), "testuser", "testpc")], ["sent"])
            self.assertEqual(pr.devlost_seen(home), want, reason)

    def test_no_install_json_no_mark(self):
        self.assertFalse(pr.mark_devlost_seen(self.root / "nowhere"))
        self.assertFalse(pr.devlost_seen(self.root / "nowhere"))

    def test_command(self):
        old = pr.Kit.game_dirs
        self.addCleanup(setattr, pr.Kit, "game_dirs", old)
        pr.Kit.game_dirs = lambda kit: [self.game]
        self.assertEqual(pr.main(["--kit", str(self.kit_dir), "fault-map"]), 1)
        self.rec("crash-20261218T100000Z.txt", "device lost")
        self.assertEqual(pr.main(["--kit", str(self.kit_dir), "fault-map"]), 0)

    def test_start_sh_sets_it_only_then(self):
        sh = (Path(__file__).resolve().parent.parent / "kit" / "linux-longshot" / "scripts" / "start.sh").read_text(encoding="utf-8")
        at = sh.index("fault-map")
        block = sh[sh.rindex("\n    if ", 0, at):sh.index("\n    fi\n", at)]
        self.assertIn("[[ -z @@{RX_VK_FAULT_MAP+x} ".replace("@@", "$"), block)   # (a player's own value, even empty or 0, is kept)
        self.assertIn('"$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" fault-map', block)
        self.assertIn("export RX_VK_FAULT_MAP=1", block)
        self.assertEqual(sh.count("RX_VK_FAULT_MAP=1"), sh.count("export RX_VK_FAULT_MAP=1"))   # (set nowhere else)
        # (before the game starts: after the kit's own exports, before local co-op's games or the solo start)
        self.assertLess(sh.index("export LONGSHOT_NO_UPDATE_CHECK=1"), at)
        self.assertLess(at, sh.index("export OOT_COOP_KIT_START=1"))

    def test_start_line_among_gpu_lines(self):
        self.assertIn("vk: fault map:", pr.DEVLOST_GPU_FIRST)
        log = self.game / "longshot_log.txt"
        log.write_text("\r\n".join([f"[hos host] run_id: {'a' * 32}",
                                    "[hos Presentation Thread] vk: fault map: on (the GPU address ranges bound and the last 256 unbound, "
                                    "named at a device fault; RX_VK_FAULT_MAP)"]
                                   + [f"[hos host] line {i}" for i in range(1, 80)]
                                   + ["[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)",
                                      "[hos Presentation Thread] vk: device lost: 2 checkpoints (9000 markers set)"]), encoding="utf-8")
        rec = self.rec("crash-20261218T100000Z.txt", "device lost")
        old = pr.kernel_lines_read
        self.addCleanup(setattr, pr, "kernel_lines_read", old)
        pr.kernel_lines_read = lambda t0, t1: None
        tail, gpu = pr.devlost_lines(rec, [str(log)])
        self.assertIn("vk: fault map: on (", "\n".join(gpu))

    def test_dlss_lines_among_gpu_lines(self):
        """fix-devlost-dlss-evaluate-0152 (row 2553): the last line of each DLSS kind, however early in the log it stands and
        however many other GPU lines there are; the GPU's own name line still has room beside every named line."""
        self.assertLessEqual(len(pr.DEVLOST_GPU_FIRST) + len(pr.DEVLOST_GPU_LAST) + 3, pr.DEVLOST_GPU_MAX)
        log = self.game / "longshot_log.txt"
        log.write_text("\r\n".join([f"[hos host] run_id: {'a' * 32}",
                                    "[hos host] vk: device 0: NVIDIA Test 9000, driver 0x1",
                                    "[hos host] vk: async DLSS: on, a compute queue for it (RX_VK_ASYNC_DLSS=0: off)",
                                    "[hos host] vk: NVIDIA DLSS: feature 1 made (first; frame 90, 8.0 ms of CPU): 1280x720",
                                    "[hos host] vk: NVIDIA DLSS: feature 2 made (size; frame 99, 8.0 ms of CPU): 1707x960",
                                    "[hos host] vk: DLSS Frame Gen (NGX): inputs 1707x960",
                                    "[hos host] vk: async DLSS: DLSS on the graphics queue now: frame generation"]
                                   + [f"[hos host] vk: GPU line {i}" for i in range(1, 80)]
                                   + ["[hos host] vk: device lost: 2 checkpoints (9000 markers set)"]), encoding="utf-8")
        _, gpu = pr.devlost_lines(self.rec("crash-20261226T001057Z.txt", "device lost"), [str(log)])
        text = "\n".join(gpu)
        for want in ("graphics queue now: frame generation", "feature 2 made", "DLSS Frame Gen (NGX): inputs", "NVIDIA Test 9000"):
            self.assertIn(want, text)
        for old in ("a compute queue for it", "feature 1 made"):   # (only the last of each)
            self.assertNotIn(old, text)
        self.assertLessEqual(len(gpu), pr.DEVLOST_GPU_MAX)


class CctWriterLine(unittest.TestCase):
    def test_gate_on_is_routine(self):
        said = "[hos host] coop: bosses: a boss copy's CCT move state "
        self.assertFalse(pr.is_problem(said + "has one writer, its owner (wrap 63, patch 0102 / patches-v4 0093): its own asks refused"))
        # (the routine rule is for the gate being on only: the two gate-off variants are not its business)
        self.assertIsNone(pr.PROBLEM_ROUTINE.search(said + "wrapped, off by LICHII_COOP_CCT_GATE: its own asks run"))
        self.assertIsNone(pr.PROBLEM_ROUTINE.search(said + "not wrapped in this hookshot.exe: its own asks run (put back each frame)"))


class DarkLinkBodyEndedLine(unittest.TestCase):
    def test_ended_with_no_session_is_routine_near_misses_count(self):
        said = "[hos host] coop: dark link bodies: our Dark Link's body ended ("
        self.assertFalse(pr.is_problem(said + "no session or switched off): off said (epoch 3) (no session: not sent)"))
        self.assertTrue(pr.is_problem(said + "no session or switched off): off said (epoch 3) (not sent)"))
        self.assertTrue(pr.is_problem(said + "dead): off said (epoch 3) (no session: not sent)"))


class CutsceneTheirsLine(unittest.TestCase):
    def test_held_start_is_routine_near_misses_count(self):
        said = "[hos host] coop: cutscene: our game started the story cutscene spot00_demo01"
        self.assertFalse(pr.is_problem(said + ", which player 2 started here earlier (held for us): theirs, not sent"))
        self.assertTrue(pr.is_problem(said + ", which player 2 started here earlier (held for us): could not be sent"))
        self.assertTrue(pr.is_problem(said + ", which player 2 started here earlier: theirs, not sent"))


class GearRetryLine(unittest.TestCase):
    def test_retry_is_routine_give_up_counts(self):
        said = ("[hos host] coop: puppet: P2 wears ocarina holder 'ItemOcarina' (returned 0): refused, "
                "its slot holds nothing; not worn, ")
        self.assertFalse(pr.is_problem(said + "asked again in 500 ms (try 1 of 3)"))
        self.assertTrue(pr.is_problem(said + "given up after 3 tries (asked anew after a park or when their gear changes)"))


class DeniedJoinAndLiveUseLines(unittest.TestCase):
    def test_denied_join_is_routine_live_use_off_is_context(self):
        said = "[hos host] coop: host: refused a connection, reason 9: the host did not let Mido in"
        for tail in ("", " (and keeps them out)"):
            self.assertEqual(pr.line_kind(said + tail), "")
        self.assertEqual(pr.line_kind(said + ": send failed"), "problem")
        self.assertEqual(pr.line_kind("[hos sead::MainThread] coop: puppet: live use: P2 family bow off until the scene "
                                      "changes (3 mismatches in 10 s): their donor shows it"), "context")


class ZzlLines(unittest.TestCase):  # tooling-problem-filter-zzl-0152 (row 2267)
    def test_designed_lines_are_routine_near_misses_count(self):
        for line in (
            "[hos host] coop: navi state: ours type 3 lock 1 hidden 0 target none, sending NAVI_STATE (not sent)",
            "[hos host] coop: navi state: ours type 2 lock 0 hidden 0 target P2 (1.00 -2.50 0.00 from their body), sending NAVI_STATE (not sent)",
            "[hos host] coop: navi: our Npc_Navi is out at 12.00 -3.50 0.25 from our Link, sending NAVI_SAMPLE (not sent)",
            "[hos host] coop: unstuck: you kept falling: refused: unstuck: not while you are down (the ask was refused, in spot04)",
            "[hos host] coop: unstuck: refused: unstuck: not while you are down",
            "[hos host] coop: boss aim: Boss_Goma lost its target: slot 0 holds no actor for 1500 ms (kind 2): its own AI picks again (a slot is set from outside only while it holds an actor)",
            "[hos host] coop: bosses: Boss_Goma: copy key eyeState (0x1a2b): 40 put back, 3 lag pairs, 34 catch-ups, 0 uncancelled, 0 refused",
        ):
            self.assertEqual(pr.line_kind(line), "", line)
        for line in (
            "[hos host] coop: unstuck: you kept falling: refused: unstuck: not during a cutscene or a talk (the ask was refused, in spot04)",
            "[hos host] coop: bosses: Boss_Goma: copy key eyeState (0x1a2b): 40 put back, 3 lag pairs, 34 catch-ups, 0 uncancelled, 1 refused",
            "[hos host] coop: bosses: Boss_Goma: copy key eyeState (0x1a2b): 40 put back, 3 lag pairs, 33 catch-ups, 1 uncancelled, 0 refused",
        ):
            self.assertEqual(pr.line_kind(line), "problem", line)
        # (the lost target stays in the crash tail of a crashed run)
        self.assertIsNotNone(pr.CRASH_BRAIN.search("[hos host] coop: boss aim: Boss_Goma lost its target: slot 0 holds no actor for 1500 ms (kind 2): its own AI picks again (a slot is set from outside only while it holds an actor)"))


class RunTeleportLine(unittest.TestCase):  # tooling-problem-filter-run-teleport-0152 (row 2316)
    def test_refusal_in_a_run_is_routine_other_refusals_count(self):
        self.assertEqual(pr.line_kind("[hos host] coop: rogue: /teleport refused: a run is on"), "")
        for line in (
            "[hos host] coop: rogue: /teleport refused: the target is gone",
            "[hos host] warning: coop: teleport: stopped: the new scene did not settle: failed",
            "[hos host] coop: teleport: B asked to come here: refused, reason 4",
        ):
            self.assertEqual(pr.line_kind(line), "problem", line)


class RelayRoomTakenLine(unittest.TestCase):  # tooling-problem-filter-room-taken-0152 (rows 2229, 2328)
    def test_taken_room_name_is_routine_other_refusals_count(self):
        said = "[hos host] coop: host: relay: the relay refused this host: "
        tail = "; trying again every 30 seconds"
        self.assertEqual(pr.line_kind(said + "another host has this room name (a host that just stopped keeps it for 30 seconds)" + tail), "")
        self.assertEqual(pr.line_kind(said + "the relay is full" + tail), "problem")


class IntendedRefusalLines(unittest.TestCase):  # tool-problem-filter-refusals-0152 (row 2305)
    def test_two_intended_refusals_are_routine_others_count(self):
        hit = "[hos host] coop: test hit Boss_Ganondrof 0x21a3f0c0: "
        intro = "[hos host] coop: boss: Dm_ForestTemple_BossAppear: our game asked it again 21 s after it ended here, not taken (refused at the request): one intro per fight"
        for line in (hit + "refused, out of reach: it rides in a painting", intro, intro + " (asked as Dm_Other)"):
            self.assertEqual(pr.line_kind(line), "", line)
        for line in (hit + "refused, another reason", intro + ": our game did not take it"):
            self.assertEqual(pr.line_kind(line), "problem", line)


class BossAskedEventLine(unittest.TestCase):  # fix-problem-filter-boss-asked-0152 (row 2368)
    def test_event_ask_note_is_routine_longer_line_counts(self):
        asked = "[hos host] coop: boss: the game asked the event "
        for tail in ("'Dm_SY_BancChangeArrive_InsideTheDekuTree_01' (not taken)",
                     "'InsideTheDekuTree_BossArea_ShutIn' (not taken): refused by co-op"):
            self.assertEqual(pr.line_kind(asked + tail), "", tail)
        self.assertEqual(pr.line_kind(asked + "'InsideTheDekuTree_BossArea_ShutIn' (not taken): our game failed"), "problem")


class VariationPutInLine(unittest.TestCase):  # fix-problem-filter-variation-put-0152 (rows 2376-2378)
    def test_variation_status_is_routine_other_not_taken_counts(self):
        put = "[hos host] coop: bosses: Enemy_IronKnuckle_Black: variation put in, not taken yet: "
        for tail in ("verb 112 plain (seq 1391)", "verb 22 'Quick' (seq 3873)", "verb 22 plain (seq 705) after 3 more plain"):
            self.assertEqual(pr.line_kind(put + tail), "", tail)
        self.assertEqual(pr.line_kind(put + "verb 22 plain (seq 705): failed"), "problem")
        other = "[hos host] coop: bosses: Enemy_IronKnuckle_Black: its own move made late was not taken"
        self.assertEqual(pr.line_kind(other), "problem")


class BossCopyCctLine(unittest.TestCase):  # fix-problem-filter-boss-cct-0152 (row 2386)
    def test_one_writer_notes_are_routine_other_refused_counts(self):
        cct = "[hos host] coop: bosses: boss copy CCT: Enemy_DungeonBoss_Ganondorf: "
        for tail in ("its own ask for move state 1 refused (its owner's 2): one writer, the body stays in its owner's state (design-boss-rally-0151 P-B)",
                     "own asks refused 1 while a copy (design-boss-rally-0151 P-B)"):
            self.assertEqual(pr.line_kind(cct + tail), "", tail)
        self.assertEqual(pr.line_kind(cct + "own asks refused 36"), "problem")


class RescueAndTrialWaitLines(unittest.TestCase):  # filter-45 (0152, rows 2511-2514)
    def test_designed_waits_are_quiet_failures_count(self):
        for kind, line in (
            ("", "coop: unstuck: you kept falling: fight arrival boss of Gohma: place move to 12.0 -3.5 100.2: asked (the ask was refused)"),
            ("", "coop: unstuck: you kept falling: entrance - of Kakariko Village: place move to -1.0 0.0 2.0: asked (no answer in time)"),
            ("problem", "coop: unstuck: you kept falling: entrance - of Kakariko Village: place move to -1.0 0.0 2.0: NOT asked (the ask was refused)"),
            ("problem", "coop: unstuck: you kept falling: entrance - of Kakariko Village: place move to -1.0 0.0 2.0: asked (the ask was refused), then failed"),
            ("", "coop: rogue: kit: our game's gate refuses for its cooldown after a save: waited for (about 12 s)"),
            ("", "coop: rogue: kit: our game's gate refuses for its cooldown after a save: waited for (not measured yet)"),
            ("problem", "coop: rogue: kit: our game's gate refuses for its cooldown after a save: waited for (about 12 s), gave up"),
            ("", "coop: rogue: kit: our autosave asked again (its window ended refused)"),
            ("problem", "coop: rogue: kit: our autosave asked again (its window ended refused), failed"),
            ("context", "coop: rogue: the menu stayed open, so your game could not save: no run. Press Start run again and close the menu."),
            ("problem", "coop: rogue: your game could not save: no run."),
            ("problem", "coop: save: our game's own gate refused the autosave the whole window: the test's autosave is not asked"),
        ):
            self.assertEqual(pr.line_kind("[hos host] " + line), kind, line)


class SteamLobbyRefusedLine(unittest.TestCase):
    def test_refused_lobby_is_context_other_steam_failures_count(self):
        why = "Steam did not let this game into that lobby (a wrong code, the host left, or not friends)"
        for said in ("[hos host] coop: host: Steam: ", "[hos sead::MainThread] coop: multiplayer tab: Steam: "):
            self.assertEqual(pr.line_kind(said + why), "context")
            self.assertEqual(pr.line_kind(said + "Steam could not make a lobby"), "problem")


if __name__ == "__main__":
    unittest.main()
