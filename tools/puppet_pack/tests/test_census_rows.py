"""Tests for census_rows.py (the flag census's rows, design-flag-census-0142 phase 3). Synthetic lines only.

    python tools/puppet_pack/tests/test_census_rows.py
"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import census_rows as cr  # noqa: E402

NEW = ("[hos host] coop: flags: census: 5 writes of 3 flags on no list (Bool 2, Int 1; 0 in loads not counted) "
       "(new: 0x0000000a Bool 1 in FireTemple, 0x0000000b Int 7 in ?, 0x0000000c Bool 1 in Market_Child)")
END = ("[hos host] coop: flags: census: session end: 99999 writes of 2 flags on no list (Bool 1; 0 in loads not counted) "
       "(most written: 0x0000000d Bool 0 in KokiriForest_Child x20000, 0x0000000a Bool 1 in FireTemple x3)")


class CensusRowsTest(unittest.TestCase):
    def test_parse_counts_reports_values_scenes_and_most(self):
        seen = {}
        cr.parse([NEW, "unrelated line", END], "r1", seen)
        cr.parse([NEW], "r2", seen)
        self.assertEqual(set(seen), {"0x0000000a", "0x0000000b", "0x0000000c", "0x0000000d"})
        a = seen["0x0000000a"]
        self.assertEqual(a.reports, {"r1", "r2"})
        self.assertEqual(a.types, {"Bool"})
        self.assertEqual(a.scenes, {"FireTemple"})
        self.assertEqual(a.most, 3)
        self.assertEqual(seen["0x0000000b"].scenes, set())  # "?" is no scene
        self.assertEqual(seen["0x0000000d"].most, 20000)

    def test_classes(self):
        seen = cr.parse([NEW, END], "r", {})
        seen["0x0000000e"] = cr.Seen("0x0000000e")
        tables = {0xA: ("Bool", 8), 0xB: ("Int", 1), 0xD: ("Bool", 24)}
        autogen = {0xC: ("Market", "GossipStoneWithFairySpirit_d931", "a gossip stone's fairy", "player")}
        got = {s.hash: cls for cls, s, _ in cr.rows(seen, tables, autogen)}
        self.assertEqual(got, {"0x0000000a": "saved-unnamed", "0x0000000b": "scene-reset", "0x0000000c": "player",
                               "0x0000000d": "per-frame", "0x0000000e": "not-in-list"})
        autogen[0xC] = autogen[0xC][:3] + ("room",)
        self.assertEqual(cr.classify(seen["0x0000000c"], tables, autogen)[0], "room")

    def test_no_romfs_is_unresolved_and_main_writes_md(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "rep1"))
            with open(os.path.join(d, "rep1", "log.txt"), "w", encoding="utf-8") as f:
                f.write(NEW + "\n")
            out = os.path.join(d, "rows.md")
            self.assertEqual(cr.main(["--logs", d, "--md", out]), 0)
            with open(out, encoding="utf-8") as f:
                text = f.read()
        self.assertTrue(text.startswith("3 hashes from 1 reports: unresolved 3"))
        self.assertIn("| 0x0000000a | Bool | unresolved | 1 |", text)

    def test_game_tables_reads_hash_and_reset(self):
        data = {"Bool": [{"Hash": 10, "ResetTypeValue": 8}], "Int": [{"Hash": "0xb"}], "Misc": 3}
        self.assertEqual(cr.game_tables(data), {10: ("Bool", 8), 11: ("Int", 0)})


if __name__ == "__main__":
    unittest.main()
