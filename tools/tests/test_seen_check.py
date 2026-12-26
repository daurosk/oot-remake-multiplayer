# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for tools/seen_check.py on fake logs: SEEN, NOT REACHED and WRONG for every row.

The lines are the exact shapes of lichii/hook/coop_seen.h (tests/lichii/seen_test.cpp holds the same strings).
"""
from __future__ import annotations

import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import seen_check  # noqa: E402

P = "[  12.500000] Core <Info> coop: "

GOOD = [
    P + "seen: floor Obj_InsideTheDekuTree_FallingFloor_A_03 fell 6.0 m in 1200 ms, from p2",
    P + "seen: web Obj_InsideTheDekuTree_SpiderWeb_A_01 burned",
    P + "seen: boulder Obj_Boulder_A_01 moved 3.2 m, from p1",
    P + "seen: pot Obj_Pot_A_01 carried by p3",
    P + "seen: pot Obj_Pot_A_01 broken by p4",
    P + "seen: shot boomerang of p1 drawn 900 ms, reach 0.0 m",
    P + "seen: shot hook of p2 drawn 640 ms, reach 8.2 m",
    P + "seen: p3 hidden (other area)",
    P + "seen: p3 hidden (our cutscene)",
    P + "seen: p3 hidden (crawlspace)",
    P + "seen: p3 held (their cutscene)",
    P + "seen: p3 shown",
    P + "seen: ocarina in hand of p2",
    P + "seen: ocarina note 5 of p2",
    P + "seen: gear of p2 (adult): tunic Armor_Goron, boots none",
    P + "seen: local p2 moved by pad 1",
    P + "seen: p2 activity HorseRide",
]

# Lines the game already writes (shapes copied from the owner's 0.14.0 logs; probe-unseen-known-issues).
H = "[hos sead::MainThread] coop: "
KNOWN = [
    "[hos Presentation Thread] coop: ride: P2 rides Animal_Epona_Adult (horse copy CoopRide_Epona, the same copy)",
    "[hos Presentation Thread] coop: ride: P2's Animal_Epona_Adult is here, nobody on her (horse copy CoopRide_Epona)",
    H + "party hud: watch (row 434): 3 of the game's own heart parts under Pa_HeartGauge_00 found by path",
    H + 'party hud: text Pa_CoopName_0: set on 2 text pane(s): "x"',
    H + "seed gate: the host's game refused this one for the randomizer seed: x plays randomizer seed ABCD1234",
    "[hos BaseProcExecutor2] coop: multiplayer tab: difficulty asked",
    "[hos host] coop: join: room \"games\" found on the relay: connecting through it",
    H + "spawn: CoopShotTrail_Seed: copy 1 played its landing sound through the game's own emit",
    "[hos Presentation Thread] coop: teleport: respawn at the entrance Entrance of FireTemple in our boss fight: place move to 1.0 2.0 3.0: asked",
    H + "enemy form: anchor: form body 0x1234 on entity layer Player (was 5): floor switches see the form",
    H + "items: a reward Bool 0x12345678 had come: put back, not sent (row 272)",
    H + "pause tab: the Characters page is held (L on the tab left of it): x",
    "[hos host] coop: flags: Gold Skulltulas not shared: our race with this host put back 3 keys",
]
ALL = GOOD + KNOWN


def verdicts(*logs: list[str]) -> dict[str, str]:
    table = seen_check.check([(f"L{i}", lines) for i, lines in enumerate(logs)])
    return {f"{r.issue} {r.name}": line.split(": ", 1)[1] for r, line in zip(table, seen_check.report(table))}


class SeenCheckTest(unittest.TestCase):
    def test_all_seen(self):
        got = verdicts(ALL)
        self.assertEqual(len(got), len(GOOD) + len(KNOWN))
        for name, verdict in got.items():
            self.assertTrue(verdict.startswith("SEEN (1)"), f"{name}: {verdict}")

    def test_nothing_reached_in_a_solo_log(self):
        solo = ["[   1.000000] Core <Info> coop: world: 00ab Obj_Pot_A_01 put where another player left it",
                "some other line"]
        for name, verdict in verdicts(solo).items():
            self.assertEqual(verdict, "NOT REACHED", name)

    def test_two_logs_are_read_together(self):
        got = verdicts(ALL[:6], ALL[6:])
        self.assertTrue(all(v.startswith("SEEN") for v in got.values()), got)

    def test_wrong_lines(self):
        wrong = [
            P + "seen: floor Obj_InsideTheDekuTree_FallingFloor_A_01 fell 0.0 m in 0 ms, from p2",
            P + "seen: boulder Obj_Boulder_A_01 moved 0.1 m, from p1",
            P + "seen: shot boomerang of p1 drawn 0 ms, reach 0.0 m",
            P + "seen: shot longshot of p2 drawn 500 ms, reach 0.2 m",
            P + "seen: local p3 moved by pad 1",
        ]
        got = verdicts(wrong)
        self.assertEqual(got["#177 falling floor"],
                         "WRONG (L0 line 1: floor Obj_InsideTheDekuTree_FallingFloor_A_01 fell 0.0 m in 0 ms, from p2)")
        self.assertTrue(got["#84 boulder"].startswith("WRONG (L0 line 2:"))
        self.assertTrue(got["#85 boomerang"].startswith("WRONG (L0 line 3:"))
        self.assertTrue(got["#85 hookshot"].startswith("WRONG (L0 line 4:"))
        self.assertTrue(got["pads local pads"].startswith("WRONG (L0 line 5:"))
        self.assertEqual(got["#177 web burn"], "NOT REACHED")

    def test_wrong_wins_over_seen(self):
        got = verdicts([GOOD[6], P + "seen: shot hook of p2 drawn 0 ms, reach 0.0 m"])
        self.assertTrue(got["#85 hookshot"].startswith("WRONG"))

    def test_known_activities_prove_nothing_new(self):
        got = verdicts([P + "seen: p2 activity Wait", P + "seen: p2 activity Run"])
        self.assertEqual(got["activity new activity names"], "NOT REACHED")

    def test_main_exit_codes(self):
        with tempfile.TemporaryDirectory() as d:
            good, bad = os.path.join(d, "a.log"), os.path.join(d, "b.log")
            with open(good, "w", encoding="utf-8") as f:
                f.write("\n".join(ALL))
            with open(bad, "w", encoding="utf-8") as f:
                f.write(P + "seen: local p2 moved by pad 3\n")
            self.assertEqual(seen_check.main(["x", good]), 0)
            self.assertEqual(seen_check.main(["x", good, bad]), 1)
            self.assertEqual(seen_check.main(["x"]), 2)

    def test_known_lines_name_what_they_saw(self):
        got = verdicts(KNOWN)
        self.assertEqual(got["#199 Epona ridden by another player"], "SEEN (1) Animal_Epona_Adult")
        self.assertEqual(got["shots landing sound of another player's shot"], "SEEN (1) Seed")
        self.assertEqual(got["row 289 respawn in our boss fight"], "SEEN (1) FireTemple")

    def test_known_lines_wrong(self):
        ring = H + "party hud: watch (row 434): OURS drawn at the canvas centre: Pa_CoopHeart_0_00 (menu state 0): x"
        switch = H + ("enemy form: anchor: form body 0x1234 still on entity layer 5 after 30 frames: the layer change did not "
                      "take, the form presses no floor switch (F1a)")
        got = verdicts([KNOWN[2], ring, switch])
        self.assertTrue(got["row 434 no white ring of hearts (watch ran)"].startswith("WRONG (L0 line 2:"))
        self.assertTrue(got["forms form floor switch"].startswith("WRONG (L0 line 3:"))

    def test_respawn_outside_a_boss_fight_is_not_it(self):
        got = verdicts(["[hos x] coop: teleport: respawn inside our fight (its arrival spot) in WaterTemple in our boss "
                        "fight: place move to 1.0 2.0 3.0: asked"])
        self.assertEqual(got["row 289 respawn in our boss fight"], "SEEN (1) WaterTemple")
        got = verdicts(["[hos x] coop: teleport: respawn at the entrance FireTemple of FireTemple",
                        "[hos x] coop: teleport: respawn at the entrance Start_00 of FireTemple: place move to 1.0 2.0 3.0: "
                        "asked"])
        self.assertEqual(got["row 289 respawn in our boss fight"], "NOT REACHED")

    def test_room_name_setting_is_no_relay_join(self):
        got = verdicts(["[hos x] coop: multiplayer tab: the room name set (from the pause menu's Multiplayer page; x)",
                        "[hos x] coop: multiplayer tab: the room name copied from the pause menu's Multiplayer page",
                        "[hos x] coop: pause tab: a room name typed: saved",
                        '[hos host] coop: join: the relay has no room "games" right now: check the name with the host'])
        self.assertEqual(got["#261 relay room joined by its name"], "NOT REACHED")

    def test_ring_watch_spent_on_held_out_lines_is_blind(self):
        held = H + "party hud: watch (row 434): OURS drawn while held out: Pa_CoopHeart_0_00 (menu state 0): x"
        spent = [KNOWN[2]] + [held] * seen_check.RING_CAP
        got = verdicts(spent)
        self.assertTrue(got["row 434 no white ring of hearts (watch ran)"].startswith("BLIND (1 log(s)"), got)
        got = verdicts(spent, [KNOWN[2]] + [held] * (seen_check.RING_CAP - 1))
        self.assertEqual(got["row 434 no white ring of hearts (watch ran)"], "SEEN (1); BLIND in 1 log(s)")
        ring = H + "party hud: watch (row 434): OURS drawn at the canvas centre: Pa_CoopHeart_0_00 (menu state 0): x"
        got = verdicts(spent[:-1] + [ring])
        self.assertTrue(got["row 434 no white ring of hearts (watch ran)"].startswith("WRONG"), got)

    def test_self_test(self):
        self.assertEqual(seen_check.self_test(), 0)


if __name__ == "__main__":
    unittest.main()
