"""Tests for song_of_time.py (the Song of Time signs' saved bools). Synthetic data, and the game's own files
with COOP_TEST_ROMFS (the game's romfs, read only; skipped without).

    COOP_TEST_ROMFS=<romfs> python tools/puppet_pack/tests/test_song_of_time.py
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import song_of_time as sot  # noqa: E402
from puppet_pack.autogen_flags import murmur3  # noqa: E402

GAME = os.environ.get("COOP_TEST_ROMFS", "")


def sign(h, once=False, saved=True):
    return {"Gyaml": sot.SIGN, "Hash": h, "Dynamic": {"isOnceOnly": once, "isSaveGameData": saved}}


def world():
    """-> (rows, members, bools, table): one toggle sign, one once-only sign in two maps, one unsaved."""
    meadow = ("SacredForestMeadow", {"Actors": [sign(2, once=True)]})
    rows = sot.signs([("FireTemple", {"Actors": [sign(1), sign(3, saved=False)]}), meadow, meadow])
    members = {murmur3(str(r["sign"])): r["hash"] for r in rows}
    tab = [(r["hash"], r["scene"], r["sign"], r["once"]) for r in rows if r["saved"]]
    return rows, members, set(members.values()), tab


class SongOfTimeTest(unittest.TestCase):
    def test_a_good_table_passes_and_holds_only_saved_signs(self):
        rows, members, bools, tab = world()
        self.assertEqual((len(rows), len(tab)), (3, 2))
        sot.check(rows, members, bools, tab)

    def test_a_sign_that_does_not_say_is_saved(self):
        a = {"Gyaml": sot.SIGN, "Hash": 5, "Dynamic": {"isDefaultActive": False}}
        self.assertTrue(sot.signs([("SpiritTemple", {"Actors": [a]})])[0]["saved"])

    def test_wrong_rows_fail(self):
        rows, members, bools, tab = world()
        h, scene, s, once = tab[0]
        for bad in (tab[1:], tab + tab[:1], [(h, scene, s, not once)] + tab[1:], [(h, "IceCavern", s, once)] + tab[1:],
                    [(h ^ 1, scene, s, once)] + tab[1:]):
            with self.assertRaises(sot.SongOfTimeError):
                sot.check(rows, members, bools, bad)

    def test_a_bool_the_game_does_not_have_fails(self):
        rows, members, bools, tab = world()
        for m, b in (({}, bools), (members, set()), (members | {9: 9}, bools | {9})):
            with self.assertRaises(sot.SongOfTimeError):
                sot.check(rows, m, b, tab)

    def test_the_sources_table_reads(self):
        with open(sot.SOURCE, encoding="utf-8") as f:
            tab = sot.table(f.read())
        self.assertEqual(len(tab), 13)
        for h, _, s, _ in tab:
            self.assertEqual(h, murmur3(sot.bool_name(s)))

    @unittest.skipUnless(GAME and os.path.isdir(GAME), "COOP_TEST_ROMFS: the game's romfs (read only), for the real files")
    def test_the_table_is_the_games(self):
        rows, members, bools = sot.read_romfs(GAME)
        with open(sot.SOURCE, encoding="utf-8") as f:
            tab = sot.table(f.read())
        sot.check(rows, members, bools, tab)
        self.assertEqual((len(rows), len(members), len(tab)), (13, 13, 13))


if __name__ == "__main__":
    unittest.main()
