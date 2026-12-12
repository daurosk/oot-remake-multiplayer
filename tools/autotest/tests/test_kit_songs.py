"""Tests for kit_songs.py (play_song) against a fake client that records the pad: no game, no bridge.
Run: python -I tools/autotest/tests/test_kit_songs.py"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import kit_songs as ks  # noqa: E402
import mcp_playtest  # noqa: E402
import ocarina_notes as ON  # noqa: E402


class Pad:
    def __init__(self):
        self.log = []

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        self.log.append(("press", list(buttons), frames))

    def step(self, frames=1):
        self.log.append(("step", frames))
        return {"frame": 1}


class PlaySong(unittest.TestCase):
    def test_every_song_presses_its_keys_from_the_one_table(self):
        for song in ON.SONGS:
            pad = Pad()
            r = ks.play_song(pad, song)
            presses = [e[1][0] for e in pad.log if e[0] == "press"]
            self.assertEqual(presses, ["LEFT"] + ON.keys(song))
            self.assertEqual(r["keys"], ON.keys(song))
            self.assertEqual(len(r["notes"]), 6)

    def test_timing_and_take_out(self):
        pad = Pad()
        r = ks.play_song(pad, "TimeSong", take_out=False, hold=5, gap=7)
        self.assertEqual(pad.log[0], ("press", [ON.keys("TimeSong")[0]], 5))
        self.assertEqual(pad.log[1], ("step", 7))
        self.assertEqual(r["frames"], 6 * 5 + 5 * 7 + ks.TAIL_FRAMES)
        self.assertFalse(r["took_out"])

    def test_bad_input_is_refused(self):
        for kw in ({"song": "Nope"}, {"song": "TimeSong", "hold": 0}, {"song": "TimeSong", "gap": 9999},
                   {"song": "TimeSong", "hold": True}):
            with self.assertRaises(ValueError):
                ks.play_song(Pad(), **kw)

    def test_the_tool_is_listed_with_the_songs(self):
        t = {t["name"]: t for t in mcp_playtest.PLAYER_TOOLS}["play_song"]
        self.assertEqual(t["inputSchema"]["properties"]["song"]["enum"], sorted(ON.SONGS))


if __name__ == "__main__":
    unittest.main()
