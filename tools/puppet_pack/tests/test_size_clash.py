"""Tests for size-table entries of files whose path has the crc32 of another file (fix-models-size-table-clash-0144): the
row a path gets (rstb.py), an installed model (coop_models.py, skin.py) and a mod's loose files at the game's start
(merge_tables.loose_shorts). Made-up names and files only.

    python tools/puppet_pack/tests/test_size_clash.py
"""
import os
import sys
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import test_coop_models as models_test  # noqa: E402
import test_merge_tables as merge_test  # noqa: E402
from puppet_pack import coop_models, merge_tables as mt, rstb, skin  # noqa: E402

zstandard = merge_test.zstandard
NAME, PACK = merge_test.NAME, merge_test.PACK
crc = rstb.Rstb.crc

# Two made-up paths with one crc32.
TEX = "Tex/Mt_Made_196642_Alb.bntx"
MODEL = "Model/Made_98400.Made.bfres"


class RowsTest(unittest.TestCase):
    def test_the_two_names_have_one_crc(self):
        self.assertEqual(crc(TEX), crc(MODEL))

    def both(self, t):
        """What either file gets, whichever rows the game looks in first."""
        return [t.by_name.get(p, t.by_crc.get(crc(p))) for p in (TEX, MODEL)] + [t.by_crc.get(crc(TEX))]

    def test_a_clash_with_a_smaller_entry_gives_both_files_room(self):
        t = rstb.Rstb(by_crc={crc(MODEL): 16040})
        t.add_new(TEX, 401808)
        self.assertEqual(t.get(TEX), 401808)
        self.assertEqual(self.both(t), [401808] * 3)
        self.assertEqual(self.both(rstb.Rstb.loads(t.dumps())), [401808] * 3)

    def test_a_clash_with_a_larger_entry_keeps_the_larger(self):
        t = rstb.Rstb(by_crc={crc(MODEL): 900000})
        t.add_new(TEX, 401808)
        self.assertEqual(t.get(TEX), 401808)
        self.assertEqual(t.by_crc[crc(TEX)], 900000)   # (the other file's room stays)

    def test_a_clash_with_a_name_row_gets_a_name_row(self):
        t = rstb.Rstb(by_name={MODEL: 900000, "x/y.bgyml": 8})
        t.add_new(TEX, 401808)
        self.assertEqual(t.by_name, {MODEL: 900000, "x/y.bgyml": 8, TEX: 401808})
        self.assertEqual(t.by_crc, {})   # (a crc row would be read for the other file too)

    def test_name_rows_written_directly_are_seen(self):
        t = rstb.Rstb()
        t.add_new("a/b.pack", 1)
        t.by_name[MODEL] = 5
        t.add_new(TEX, 9)
        self.assertEqual(t.by_name, {MODEL: 5, TEX: 9})

    def test_no_clash_is_a_crc_row(self):
        t = rstb.Rstb(by_crc={1: 2})
        t.add_new(TEX, 401808)
        self.assertEqual((t.by_crc, t.by_name), ({1: 2, crc(TEX): 401808}, {}))

    def test_a_name_too_long_for_a_name_row_shares_the_crc_row(self):
        path = "Tex/" + "M" * 200 + ".bntx"
        t = rstb.Rstb(by_crc={crc(path): 7})
        t.add_new(path, 500)
        self.assertEqual((t.by_crc, t.by_name), ({crc(path): 500}, {}))
        t.dumps()

    def test_raising_a_named_path_raises_its_crc_row(self):
        t = rstb.Rstb(by_crc={crc(MODEL): 10})
        t.add_new(TEX, 20)
        t.set(TEX, 30)
        self.assertEqual(self.both(t), [30] * 3)

    def test_a_mods_own_entry_counts_only_where_the_file_fits(self):
        self.assertEqual(rstb.file_entry(TEX, 401520, 401800), 401800)
        self.assertEqual(rstb.file_entry(TEX, 401520, 16040), 401520 + 0x1000)
        self.assertEqual(rstb.file_entry(TEX, 401520), 401520 + 0x1000)
        self.assertEqual(rstb.file_entry(MODEL, 1000, 900), 1000 + 0x80000)
        self.assertEqual(rstb.file_entry("UI/Tex/Icon/Made.bntx", 1000, 1300), 1000 + 0x3000)


@unittest.skipIf(zstandard is None, "needs zstandard")
class ModelClashTest(unittest.TestCase):
    """An installed model (coop_models) with a file whose path has the crc32 of a row in the table."""
    T = models_test.CoopModelsTest
    setUp, tearDown, put, plain, model, skins = T.setUp, T.tearDown, T.__dict__["put"], T.__dict__["plain"], T.model, T.skins

    def test_a_texture_with_another_files_crc_is_built_with_its_room(self):
        tex = "Tex/Mt_Body_SSOld_Alb.bntx"
        need = len(models_test.fake_tex()) + coop_models.TEX_MARGIN
        for other in (40, 900000):
            with self.subTest(other=other):
                self.tearDown()
                self.setUp()
                self.table.by_crc[crc(tex)] = other
                made, said, out = self.skins([("SS", self.model(child=True))])
                self.assertEqual([e["variants"] for _, _, e in made], [["Child", "Adult"]], said)
                self.assertEqual(self.table.get(tex), need)
                self.assertEqual(self.table.by_crc[crc(tex)], max(need, other))
                self.assertTrue(os.path.isfile(os.path.join(out, *(tex + ".zs").split("/"))))

    def test_a_model_path_with_another_files_crc_has_its_room_for_both_ages(self):
        paths = [coop_models.skin_model("SS", v)[:-3] for v in ("Child", "Adult")]
        for p in paths:
            self.table.by_crc[crc(p)] = 40
        made, said, _ = self.skins([("SS", self.model(child=True))])
        self.assertEqual(len(made), 1, said)
        for p in paths:
            self.assertGreaterEqual(self.table.get(p), 300000)
            self.assertEqual(self.table.by_crc[crc(p)], self.table.get(p))

    def test_a_texture_neither_shipped_nor_the_games_is_still_refused_when_its_crc_is_taken(self):
        self.table.by_crc[crc("Tex/Mt_Gone_Alb.bntx")] = 40
        made, said, _ = self.skins([("SS", self.model(materials=[("Mt_Body", ["Mt_Gone_Alb"]),
                                                                 ("Mt_Hair", ["Mt_Hair_Game_Alb"])]))])
        self.assertEqual(made, [])
        self.assertTrue(any("Mt_Gone_Alb" in s for s in said), said)

    def test_a_pack_form_mods_new_file_is_taken_whatever_row_has_its_crc(self):
        sk = mock.Mock(files=["Tex/New.bntx.zs", "Tex/Game.bntx.zs"])
        t = rstb.Rstb(by_crc={crc("Tex/New.bntx"): 40, crc("Tex/Game.bntx"): 50})
        self.assertEqual(skin.new_files(sk, t, (), lambda f: f == "Tex/Game.bntx.zs"), ["Tex/New.bntx.zs"])


@unittest.skipIf(zstandard is None, "needs zstandard")
class LooseFilesTest(unittest.TestCase):
    """A mod's loose files against the table the game reads, at the game's start."""
    O = merge_test.OtherActorsTest
    setUp, tearDown, say, path, put_table, table, mark_ours, run_merge, files = (
        O.setUp, O.tearDown, O.say, O.path, O.put_table, O.table, O.mark_ours, O.run_merge, O.files)
    ADULT = "Model/Player_Adult.Player_Adult.bfres"
    CHILD = "Model/Player_Child.Player_Child.bfres"

    def put(self, folder, rel, length):
        p = os.path.join(folder, *(rel + ".zs").split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(b"x" * length))

    def game(self, by_crc=None, by_name=None):
        rows = {crc(self.ADULT): 300000, crc(self.CHILD): 200000}
        rows.update(by_crc or {})
        p = os.path.join(self.romfs, "System", "Resource", NAME)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(rstb.Rstb(by_crc=rows, by_name=by_name).dumps())
        self.put(self.romfs, self.ADULT, 100000)
        self.put(self.romfs, self.CHILD, 60000)

    def mod(self, files, name="zz-tunic", **rows):
        self.put_table(name, {1: 1}, **rows)
        for rel, length in files.items():
            self.put(self.path(name, "romfs"), rel, length)

    def merged(self, winner="zz-tunic"):
        self.assertEqual(self.run_merge(), 0, self.lines)
        return self.table(winner)

    def test_a_row_the_pack_put_there_no_longer_sizes_a_mods_texture(self):
        # (the player's case: the pack's entry of another file, merged into the table the game reads)
        self.game()
        self.put_table(PACK, {crc(MODEL): 16040}, {"Puppet/new.bfres": 77})
        self.mod({TEX: 401520})
        t = self.merged()
        self.assertEqual(t.get(TEX), 401520 + 0x1000)
        self.assertEqual(t.get(MODEL), 401520 + 0x1000)
        self.assertTrue(any("zz-tunic: 1 of its files given more room" in l and TEX in l for l in self.lines), self.lines)
        # the next start: the kept answer, nothing measured, nothing written
        before = self.files()
        with mock.patch.object(mt, "loose_shorts", side_effect=AssertionError("measured again")):
            self.merged()
        self.assertEqual(self.files(), before)
        # the file gone: the pack's own size is back
        os.remove(self.path("zz-tunic", "romfs", *(TEX + ".zs").split("/")))
        self.assertEqual(self.merged().get(MODEL), 16040)

    def test_a_game_row_and_a_larger_one(self):
        for theirs, want in ((16040, 401520 + 0x1000), (900000, 900000), (401800, 401800)):
            with self.subTest(theirs=theirs):
                self.game({crc(MODEL): theirs})
                self.put_table(PACK, {3: 3})
                self.mod({TEX: 401520})
                self.assertEqual(self.merged().by_crc.get(crc(TEX), theirs), want)

    def test_no_clash_and_a_name_row_add_nothing(self):
        # (a file without an entry loads: the game measures it)
        self.game(by_name={MODEL: 16040})
        self.put_table(PACK, {3: 3})
        self.mod({TEX: 401520, "Tex/Mt_Other_Alb.bntx": 5000})
        t = self.merged()
        self.assertIsNone(t.get(TEX))
        self.assertIsNone(t.get("Tex/Mt_Other_Alb.bntx"))
        self.assertFalse(any("more room" in l for l in self.lines), self.lines)

    def test_both_ages_models_grow_by_the_games_own(self):
        self.game()
        self.put_table(PACK, {3: 3})
        self.mod({self.ADULT: 107000, self.CHILD: 60000})
        t = self.merged()
        self.assertEqual(t.get(self.ADULT), 307000)
        self.assertIsNone(t.by_crc.get(crc(self.CHILD)))   # (as large as the game's: nothing to raise)

    def test_a_new_model_that_finds_a_game_files_row_gets_a_models_room(self):
        self.game({crc(TEX): 130000})
        self.put_table(PACK, {3: 3})
        self.mod({MODEL: 120000})
        self.assertEqual(self.merged().get(MODEL), 120000 + 0x80000)

    def test_every_other_kind_of_file(self):
        rels = ["AS/Made.root.asb", "Phive/Cloth/Made.bphcl", "Pack/Actor/Made.pack", "Effect/Made.bytes.byml"]
        self.game({crc(r): 90 for r in rels})
        self.put_table(PACK, {3: 3})
        self.put_table("zz-tunic", {1: 1})
        for r in rels:
            self.put(self.path("zz-tunic", "romfs"), r, 5000)
        os.makedirs(os.path.join(self.romfs, "Pack", "Actor"))
        t = self.merged()
        for r in rels:
            self.assertEqual(t.get(r), rstb.entry_for(r, 5000), r)

    def test_our_seed_wins_the_room_goes_into_the_packs_table(self):
        self.game()
        self.put_table(PACK, {crc(MODEL): 16040})
        self.mod({TEX: 401520}, name="aaa-tunic")
        self.put_table("randomizer-1", {1: 100, crc(MODEL): 16040})
        self.mark_ours("randomizer-1")
        self.assertEqual(self.merged(PACK).get(TEX), 401520 + 0x1000)
        before = self.files()
        self.run_merge()
        self.assertEqual(self.files(), before)

    def test_a_game_in_a_nup_is_measured_there(self):
        # (the folder then holds only the files the merge takes out: no Model folder in it)
        frame = zstandard.ZstdCompressor(write_content_size=True).compress(b"x" * 100000)
        n = mock.Mock(read=lambda rel: frame)
        n.listdir = lambda d: {"Player_Adult.Player_Adult.bfres.zs": ("f", 0)}
        with mock.patch.object(mt.nup, "Nup", return_value=n):
            lengths = mt.GameLengths(self.romfs, "made.nup")
            self.assertEqual(lengths.of(self.ADULT + ".zs"), 100000)
            self.assertIsNone(lengths.of(MODEL + ".zs"))
            lengths.close()
        n.close.assert_called_once()
        self.assertEqual(mt.GameLengths(self.romfs).of(self.ADULT + ".zs"), -1)   # (not known without it)


if __name__ == "__main__":
    unittest.main()
