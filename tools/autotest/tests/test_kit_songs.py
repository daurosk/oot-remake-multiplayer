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

    def state(self):
        return {"coop": {"players": []}}

    def step(self, frames=1):
        self.log.append(("step", frames))
        return {"frame": 1}


class Game(Pad):
    """A connected game: the ocarina comes out (or not) and Link plays `late` frames after it; the first-use box holds
    that back until B. `opened`: the last song's session is still open. `form`: the module keeps the session closed."""

    def __init__(self, box=False, comes_out=True, mute=False, late=0, opened=False, form=False, out=False, life=12,
                 takes=None, after=0):
        super().__init__()
        self.takes, self.after, self.played = takes, after, []   # the song the game takes, `after` frames of its last note
        self.box, self.comes_out, self.mute, self.late, self.form, self.life = box, comes_out, mute, late, form, life
        self.lines = ["coop: ocarina note 4 (Ocarina_D) sent"]   # (an old line: not this song's)
        self.out, self.open, self.put_away = out, False, False
        self.say(opened)

    def say(self, on):
        if on != self.open:
            self.open = on
            self.lines.append("coop: ocarina heard: session " + ("open (cmd 'DemoOcarina')" if on else
                                                                 "closed (3 names seen)"))

    def state(self):
        return {"life": self.life, "coop": {"players": [{"state": "connected"}]}}

    def step(self, frames=1):
        self.late -= frames if self.out else 0
        if self.out and not self.box and not self.form and self.late <= 0:
            self.say(True)
        if self.takes and self.played == ON.SONGS[self.takes]:
            self.after -= frames
            if self.after <= 0:   # (the line as the game run of 2026-12-23 wrote it)
                self.lines.append("coop: ocarina heard: our game started 'Melody_%s' on user 0x6000 "
                                  "(cmd 'DemoOcarinaCorrect'): not on the list" % self.takes)
                self.takes = None
        return super().step(frames)

    def input(self, stick=None, buttons=(), frames=1, rstick=None):
        super().input(stick, buttons, frames)
        key = buttons[0]
        if key == "LEFT" and self.comes_out:
            self.out = True
            self.lines.append("coop: event: the running event is our free Ocarina (by the game's request)")
        elif key == "B" and self.box:
            self.box = False
        elif key == "B":
            self.out, self.put_away = False, True   # never wanted
        elif key in ON.KEY_NOTE and self.out and not self.box and self.late <= 0 and not self.mute:
            self.played.append(ON.KEY_NOTE[key])
            self.lines += ["coop: ocarina note 4 (Ocarina_%s) sent" % ON.KEY_NOTE[key], "coop: ocarina note 0 (ended) sent"]

    def new_lines(self):
        got, self.lines = self.lines, []
        return got

    def b_presses(self):
        return sum(e[0] == "press" and e[1] == ["B"] for e in self.log)


class PlaySong(unittest.TestCase):
    def test_every_song_presses_its_keys_from_the_one_table(self):
        for song in ON.SONGS:
            pad = Pad()
            r = ks.play_song(pad, song)
            presses = [e[1][0] for e in pad.log if e[0] == "press"]
            self.assertEqual(presses, ["LEFT"] + ON.keys(song))
            self.assertEqual(r["keys"], ON.keys(song))
            self.assertEqual(r["notes"], ON.SONGS[song])
            self.assertEqual((r["box"], r["heard"]), ("not checked", None))
            self.assertEqual("next" in r, song in ON.WARP_SONGS)

    def test_timing_and_take_out(self):
        pad = Pad()
        r = ks.play_song(pad, "TimeSong", take_out=False, hold=5, gap=7)
        self.assertEqual(pad.log[0], ("press", [ON.keys("TimeSong")[0]], 5))
        self.assertEqual(pad.log[1], ("step", 7))
        self.assertEqual(r["frames"], 6 * 5 + 5 * 7 + ks.TAIL_FRAMES)
        self.assertFalse(r["took_out"])

    def test_the_whole_song_is_heard_and_b_is_pressed_for_the_box_only(self):
        for song in ON.SONGS:
            for kw in ({}, {"box": True}, {"late": 200}, {"opened": True}, {"opened": True, "late": 100}):
                with self.subTest(song=song, **kw):
                    g = Game(**kw)
                    r = ks.play_song(g, song, hold=1, gap=1, new_lines=g.new_lines)
                    self.assertEqual(r["heard"], ON.SONGS[song])
                    self.assertEqual(r["box"], "closed" if "box" in kw else "none")
                    self.assertEqual(g.b_presses(), int("box" in kw))
                    self.assertFalse(g.put_away)
                    self.assertEqual(r["frames"], sum(e[-1] for e in g.log))

    def test_the_song_the_game_took_is_said_also_when_its_sound_comes_late(self):
        for song in ON.SONGS:
            for after in (0, 200):
                with self.subTest(song=song, after=after):
                    g = Game(takes=song, after=after)
                    self.assertIs(ks.play_song(g, song, hold=1, gap=1, new_lines=g.new_lines)["song_heard"], True)
        g = Game()   # the game did not take it
        self.assertIs(ks.play_song(g, "ForestMinuet", hold=1, gap=1, new_lines=g.new_lines)["song_heard"], False)

    def test_two_songs_one_after_the_other(self):
        g = Game()
        for _ in range(2):
            r = ks.play_song(g, "SunSong", new_lines=g.new_lines)
            self.assertEqual(r["heard"], ON.SONGS["SunSong"])
            g.lines.insert(0, "coop: ocarina heard: session open (cmd 'DemoOcarina')")   # (the reader starts at 0 again)
        self.assertEqual(g.b_presses(), 0)

    def test_an_ocarina_already_out(self):
        g = Game(out=True, opened=True)
        self.assertEqual(ks.play_song(g, "SunSong", take_out=False, new_lines=g.new_lines)["heard"], ON.SONGS["SunSong"])

    def test_what_cannot_play_is_said_and_b_is_not_pressed(self):
        for kw, out, why in (({"comes_out": False}, True, "no ocarina came out"), ({"mute": True}, True, "no note heard"),
                             ({"life": 0}, True, "is down"), ({"form": True, "out": True}, False, "B was not pressed"),
                             ({"box": True, "out": True}, False, "B was not pressed")):
            with self.subTest(**kw):
                g = Game(**kw)
                with self.assertRaisesRegex(ValueError, why):
                    ks.play_song(g, "WaterSerenade", take_out=out, new_lines=g.new_lines)
                self.assertEqual(g.b_presses(), 0)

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
