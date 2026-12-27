"""Tests for merge_tables.py (#48: a seed from OOTRR's website beside the puppet pack). Made-up tables only.

    python tools/puppet_pack/tests/test_merge_tables.py
"""
import contextlib
import io
import json
import os
import re
import random
import shutil
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import byml, merge_tables as mt, rstb, sarc, texture, ui_pack  # noqa: E402

try:
    import zstandard
except ImportError:  # pragma: no cover
    zstandard = None

NAME = "ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs"
PACK = "contents/0400486024DEC000/coop-puppet"


def read(path):
    with open(path, "rb") as f:
        return f.read()


@contextlib.contextmanager
def stopped_at(*paths, nth=1):
    """merge_tables.write_atomic stops (OSError) at the nth write to any of `paths`, as a power cut or a killed
    process would between two writes of one merge: the writes before it are done, the later ones never happen."""
    real, seen = mt.write_atomic, []

    def stopping(path, data):
        if os.path.normcase(os.path.abspath(path)) in {os.path.normcase(os.path.abspath(p)) for p in paths}:
            seen.append(path)
            if len(seen) == nth:
                raise OSError("stopped")
        real(path, data)

    mt.write_atomic = stopping
    try:
        yield seen
    finally:
        mt.write_atomic = real


@unittest.skipIf(zstandard is None, "needs zstandard")
class MergeTablesTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_tables_test_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.lines = []
        os.makedirs(self.mods)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def say(self, line):
        self.lines.append(line)

    def path(self, mod, *rest):
        return os.path.join(self.mods, *mod.split("/"), *rest)

    def put_table(self, mod, by_crc, by_name=None, compress=True, dict_data=None):
        t = rstb.Rstb(by_crc=by_crc, by_name=by_name or {})
        raw = t.dumps()
        if compress:
            raw = zstandard.ZstdCompressor(dict_data=dict_data, write_content_size=True).compress(raw)
        p = self.path(mod, "romfs", "System", "Resource", NAME)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(raw)
        return p

    def table(self, mod):
        with open(self.path(mod, "romfs", "System", "Resource", NAME), "rb") as f:
            return mt.Codec(self.romfs).load(f.read())

    def mark_ours(self, mod):
        """A seed the game built (coop_rando writes coop-rando.txt into each); one put in by hand has none."""
        with open(self.path(mod, mt.SEED_MARK), "w", encoding="utf-8", newline="\n") as f:
            f.write("default\n")

    def run_merge(self):
        self.lines = []
        return mt.merge_mods(self.mods, self.romfs, self.say)

    def test_a_site_seed_that_wins_gets_the_pack_entries_and_keeps_its_own(self):
        self.put_table(PACK, {1: 100, 2: 50, 3: 9}, {"Puppet/new.bfres": 77})
        site = self.put_table("ootrr-site", {1: 120, 2: 40, 4: 5})
        with open(site, "rb") as f:
            own = f.read()
        self.assertEqual(self.run_merge(), 0)
        t = self.table("ootrr-site")
        self.assertEqual(t.by_crc, {1: 120, 2: 50, 3: 9, 4: 5})  # each entry, the larger size
        self.assertEqual(t.by_name, {"Puppet/new.bfres": 77})
        self.assertIn("ootrr-site", self.lines[0])
        self.assertIn("the puppet pack", self.lines[0])
        with open(self.path("ootrr-site", mt.KEEP_DIR, NAME), "rb") as f:
            self.assertEqual(f.read(), own)  # the original, kept
        # The next start: nothing to do; the stamp is what the module checks.
        self.run_merge()
        self.assertIn("already", self.lines[0])
        stamp = read(self.path("ootrr-site", mt.KEEP_DIR, mt.STAMP)).decode("utf-8").split("\n")
        self.assertEqual(stamp[0], "coop-merged 1")
        self.assertTrue(stamp[1].startswith(f"out ootrr-site/romfs/System/Resource/{NAME} "))
        self.assertTrue(stamp[2].startswith(f"in {PACK}/romfs/System/Resource/{NAME} "))
        # The module's mark (coop_rando MergedByKit): the table written and the pack's, by FNV-1a 64.
        mark = read(self.path("ootrr-site", mt.MARK)).decode("utf-8")
        table_hash = mt.fnv64(site)[0]
        pack_hash = mt.fnv64(self.path(PACK, "romfs", "System", "Resource", NAME))[0]
        self.assertEqual(mark, f"coop-merged 1\ntable {NAME} {table_hash}\npack {pack_hash}\nrule merged\n")
        # Undo puts the site's own table back.
        mt.undo(self.mods, self.say)
        self.assertFalse(os.path.exists(self.path("ootrr-site", mt.MARK)))
        with open(site, "rb") as f:
            self.assertEqual(f.read(), own)
        self.assertFalse(os.path.exists(self.path("ootrr-site", mt.KEEP_DIR)))

    def test_a_pack_made_again_is_merged_again_from_the_original(self):
        self.put_table(PACK, {1: 100})
        self.put_table("ootrr-site", {2: 5})
        self.run_merge()
        self.put_table(PACK, {1: 100, 3: 30})  # (a kit update made the pack again)
        self.run_merge()
        self.assertEqual(self.table("ootrr-site").by_crc, {1: 100, 2: 5, 3: 30})
        self.assertEqual(rstb.Rstb.loads(zstandard.ZstdDecompressor().decompress(read(
            self.path("ootrr-site", mt.KEEP_DIR, NAME)))).by_crc, {2: 5})  # still the site's own

    def test_a_new_seed_put_over_the_merged_one_is_kept_as_the_new_original(self):
        self.put_table(PACK, {1: 100})
        self.put_table("ootrr-site", {2: 5})
        self.run_merge()
        self.put_table("ootrr-site", {7: 70})  # another seed from the site, same folder
        self.run_merge()
        self.assertEqual(self.table("ootrr-site").by_crc, {1: 100, 7: 70})
        mt.undo(self.mods, self.say)
        self.assertEqual(self.table("ootrr-site").by_crc, {7: 70})

    def test_undo_leaves_a_new_seed_put_in_after_the_merge_alone(self):
        self.put_table(PACK, {1: 100})
        self.put_table("ootrr-site", {2: 5})
        self.run_merge()
        self.put_table("ootrr-site", {7: 70})  # another seed from the site, no start since
        mt.undo(self.mods, self.say)
        self.assertEqual(self.table("ootrr-site").by_crc, {7: 70})  # not the old seed's {2: 5}
        self.assertIn("left as it is", self.lines[-1])
        self.assertFalse(os.path.exists(self.path("ootrr-site", mt.KEEP_DIR)))
        self.assertFalse(os.path.exists(self.path("ootrr-site", mt.MARK)))

    def test_a_merge_stopped_after_the_stamp_keeps_the_true_original(self):
        self.put_table(PACK, {1: 100})
        self.put_table("ootrr-site", {2: 5})
        real = mt.write_atomic
        calls = []

        def stop_at_the_table(path, data):
            if path.endswith(NAME):
                calls.append(path)
                raise OSError("stopped")
            real(path, data)

        mt.write_atomic = stop_at_the_table
        try:
            self.assertEqual(self.run_merge(), 1)
        finally:
            mt.write_atomic = real
        self.assertTrue(calls)  # the stamp was written, the table not
        self.run_merge()
        self.assertEqual(self.table("ootrr-site").by_crc, {1: 100, 2: 5})
        mt.undo(self.mods, self.say)
        self.assertEqual(self.table("ootrr-site").by_crc, {2: 5})  # the site's own, not a merged one

    def test_no_zstandard_is_one_line_not_a_stop(self):
        self.put_table(PACK, {1: 100})
        self.put_table("ootrr-site", {2: 5})
        real = mt.zs._zstd

        def none():
            raise SystemExit("this tool needs the 'zstandard' Python package")

        mt.zs._zstd = none
        out = io.StringIO()
        try:
            with contextlib.redirect_stdout(out):
                self.assertEqual(mt.main(["--mods", self.mods]), 1)
        finally:
            mt.zs._zstd = real
        self.assertIn("no zstandard", out.getvalue())

    def test_our_seed_that_wins_gets_the_other_mods_entries_named_by_in_lines(self):
        # seed-rows-fit: a pack made again after the seed has its entries in the seed's table at this start, and the
        # stamp's `in` lines name every other mod's table as it is now (coop_rando BuiltCurrent: no refresh/restart).
        pack = self.put_table(PACK, {1: 100})
        buddy = self.put_table("bestbuddy", {3: 3})
        own = read(self.put_table("randomizer-S1", {2: 5, 3: 1}))  # ours: built by OOTRR
        self.mark_ours("randomizer-S1")
        self.put_table("randomizer-S0", {9: 9})  # another seed of ours: never an input
        self.mark_ours("randomizer-S0")
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table("randomizer-S1").by_crc, {1: 100, 2: 5, 3: 3})
        self.assertEqual(self.table(PACK).by_crc, {1: 100})   # (the pack's own: untouched)
        self.assertEqual(read(self.path("randomizer-S1", mt.KEEP_DIR, NAME)), own)
        stamp = read(self.path("randomizer-S1", mt.KEEP_DIR, mt.STAMP)).decode("utf-8").split("\n")
        ins = sorted(l for l in stamp if l.startswith("in "))
        self.assertEqual(ins, sorted(["in " + mt.file_line(self.mods, pack), "in " + mt.file_line(self.mods, buddy)]))
        live = self.path("randomizer-S1", "romfs", "System", "Resource", NAME)
        self.assertEqual(stamp[1], "out " + mt.file_line(self.mods, live))
        # The next start: nothing written.
        written = read(live)
        self.assertEqual(self.run_merge(), 0)
        self.assertTrue(any("merged at an earlier start" in l for l in self.lines), self.lines)
        self.assertEqual(read(live), written)
        # A pack made again: merged again from the seed's own table (not the earlier merge's).
        self.put_table(PACK, {1: 100, 4: 4})
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table("randomizer-S1").by_crc, {1: 100, 2: 5, 3: 3, 4: 4})
        self.assertEqual(read(self.path("randomizer-S1", mt.KEEP_DIR, NAME)), own)
        mt.undo(self.mods, self.say)
        self.assertEqual(read(live), own)
        self.assertFalse(os.path.exists(self.path("randomizer-S1", mt.KEEP_DIR)))

    def test_our_seed_alone_is_left_alone(self):
        self.put_table("randomizer-S1", {2: 5})
        self.mark_ours("randomizer-S1")
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.lines, [])
        self.assertFalse(os.path.exists(self.path("randomizer-S1", mt.KEEP_DIR)))

    def test_a_hand_put_seed_that_wins_is_merged_like_any_mod(self):
        # Nax 2026-11-20: a seed built with an OOTRR from source, its randomizer-<seed> folder copied to every player
        # (no coop-rando.txt). Not ours: it gets the pack's entries, its own table kept (which coop_rando's
        # SeedFilesHash reads, so two players' copies still match after their merges).
        self.put_table(PACK, {1: 100, 3: 9})
        hand = self.put_table("randomizer-NAX1", {1: 120, 2: 5})
        own = read(hand)
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table("randomizer-NAX1").by_crc, {1: 120, 2: 5, 3: 9})
        self.assertEqual(read(self.path("randomizer-NAX1", mt.KEEP_DIR, NAME)), own)
        self.assertTrue(os.path.isfile(self.path("randomizer-NAX1", mt.MARK)))
        self.assertIn("randomizer-NAX1", self.lines[0])

    def test_a_seed_the_kit_kept_is_merged_like_a_hand_put_one(self):
        # Row 474: a host's tab seed copied by hand onto another PC (coop-rando.txt, but no seed file here) is kept by
        # the kit with coop-seed-kept.txt: not built beside these tables, so it is merged when it wins and its entries
        # are taken when the pack wins, never left alone as one of ours.
        self.put_table(PACK, {1: 100, 3: 9})
        kept = self.put_table("randomizer-N8B", {1: 120, 2: 5})
        own = read(kept)
        self.mark_ours("randomizer-N8B")
        open(self.path("randomizer-N8B", mt.KEPT_MARK), "w").close()
        self.assertFalse(mt.is_ours("randomizer-N8B", self.path("randomizer-N8B")))
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table("randomizer-N8B").by_crc, {1: 120, 2: 5, 3: 9})
        self.assertEqual(read(self.path("randomizer-N8B", mt.KEEP_DIR, NAME)), own)
        self.assertIn("randomizer-N8B", self.lines[0])
        # Under a winning pack: its entries go into the pack's table (an "ours" seed's would not).
        self.put_table("randomizer-N8B", {4: 4})
        self.put_table(PACK, {1: 100})
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {PACK}\non randomizer-N8B\n")
        shutil.rmtree(self.path("randomizer-N8B", mt.KEEP_DIR))
        os.remove(self.path("randomizer-N8B", mt.MARK))
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], ["randomizer-N8B", PACK])
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table(PACK).by_crc, {1: 100, 4: 4})
        # Without the note it is ours again.
        os.remove(self.path("randomizer-N8B", mt.KEPT_MARK))
        self.assertTrue(mt.is_ours("randomizer-N8B", self.path("randomizer-N8B")))

    def test_a_hand_put_seed_under_a_winning_pack_is_merged_into_it(self):
        self.put_table(PACK, {1: 100})
        self.put_table("randomizer-NAX1", {4: 4})
        self.put_table("randomizer-S1", {5: 5})
        self.mark_ours("randomizer-S1")
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {PACK}\non randomizer-S1\non randomizer-NAX1\n")
        self.assertEqual(self.run_merge(), 0)
        # fix-rando-old-seed-merge-0144: one seed at most goes into a merge, the first row of them (our seed S1 here;
        # it is sized beside the tables already): the hand seed's entries are left out with it.
        self.assertEqual(self.table(PACK).by_crc, {1: 100})
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {PACK}\noff randomizer-S1\non randomizer-NAX1\n")
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table(PACK).by_crc, {1: 100, 4: 4})  # the hand seed alone: its entries are in

    def test_a_mod_under_the_pack_by_name_gets_its_entries_into_the_packs_table(self):
        # Player report 101: "bestbuddy" (RSDB tables made larger, its own size table) sorts under "contents/", so
        # the game reads the pack's table; without bestbuddy's sizes the game aborted 1 s into the start.
        pack = self.put_table(PACK, {1: 100, 2: 50}, {"Puppet/new.bfres": 77})
        own = read(pack)
        self.put_table("bestbuddy", {2: 80, 3: 3}, {"RSDB/Challenge.Product.111.rstbl.byml": 9000})
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], ["bestbuddy", PACK])
        self.assertEqual(self.run_merge(), 0)
        t = self.table(PACK)
        self.assertEqual(t.by_crc, {1: 100, 2: 80, 3: 3})
        self.assertEqual(t.by_name, {"Puppet/new.bfres": 77, "RSDB/Challenge.Product.111.rstbl.byml": 9000})
        self.assertIn("the puppet pack's", self.lines[0])
        self.assertIn("bestbuddy", self.lines[0])
        self.assertEqual(read(self.path(PACK, mt.KEEP_DIR, NAME)), own)  # the pack's own, kept
        self.assertEqual(self.table("bestbuddy").by_crc, {2: 80, 3: 3})  # never changed
        # The next start: nothing to write (a pack table rewritten at every start would make our seeds be built again).
        before = read(pack)
        self.run_merge()
        self.assertIn("already", self.lines[0])
        self.assertEqual(read(pack), before)
        # The pack made again (a kit update): merged again from the new pack table.
        self.put_table(PACK, {1: 100, 5: 55})
        self.run_merge()
        self.assertEqual(self.table(PACK).by_crc, {1: 100, 2: 80, 3: 3, 5: 55})
        # Undo: the pack's own table back.
        mt.undo(self.mods, self.say)
        self.assertEqual(self.table(PACK).by_crc, {1: 100, 5: 55})
        self.assertFalse(os.path.exists(self.path(PACK, mt.KEEP_DIR)))

    def test_our_seed_under_a_winning_pack_is_not_merged_into_it(self):
        self.put_table(PACK, {1: 100})
        self.put_table("bestbuddy", {3: 3})
        self.put_table("randomizer-S1", {4: 4})
        self.mark_ours("randomizer-S1")
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {PACK}\non randomizer-S1\n")
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], ["bestbuddy", "randomizer-S1", PACK])
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table(PACK).by_crc, {1: 100, 3: 3})  # bestbuddy's in, the seed's not
        self.assertNotIn("randomizer-S1", self.lines[0])
        self.assertEqual(self.table("randomizer-S1").by_crc, {4: 4})

    def test_a_mod_switched_off_under_the_pack_is_not_merged(self):
        self.put_table(PACK, {1: 100})
        self.put_table("bestbuddy", {3: 3})
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {PACK}\noff bestbuddy\n")
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.lines, [])
        self.assertEqual(self.table(PACK).by_crc, {1: 100})

    def mark_rule(self, mod):
        try:
            text = read(self.path(mod, mt.MARK)).decode("utf-8")
        except OSError:
            return None
        return next((l[5:] for l in text.split("\n") if l.startswith("rule ")), None)

    def test_a_table_holding_the_pack_entries_already_is_left_as_it_is_and_marked_contains(self):
        # (a skins mod whose maker merged the pack's entries in by hand: larger sizes and extra entries of its own)
        self.put_table(PACK, {1: 100, 2: 50}, {"Puppet/new.bfres": 77})
        own = read(self.put_table("skins", {1: 100, 2: 60, 5: 5}, {"Puppet/new.bfres": 80}))
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(read(self.path("skins", "romfs", "System", "Resource", NAME)), own)  # untouched
        self.assertFalse(os.path.exists(self.path("skins", mt.KEEP_DIR)))
        self.assertEqual(self.mark_rule("skins"), "contains")
        mark = read(self.path("skins", mt.MARK)).decode("utf-8").split("\n")
        self.assertEqual(mark[1], f"table {NAME} {mt.fnv64_bytes(own)}")
        self.assertIn("holds every puppet pack entry", self.lines[0])
        # A pack made again with a new entry: no longer contained, so merged as any other seed.
        self.put_table(PACK, {1: 100, 2: 50, 3: 9}, {"Puppet/new.bfres": 77})
        self.run_merge()
        self.assertEqual(self.table("skins").by_crc, {1: 100, 2: 60, 3: 9, 5: 5})
        self.assertEqual(self.mark_rule("skins"), "merged")

    def test_a_smaller_size_is_not_contained(self):
        self.put_table(PACK, {1: 100})
        self.put_table("skins", {1: 99})
        self.run_merge()
        self.assertEqual(self.mark_rule("skins"), "merged")
        self.assertEqual(self.table("skins").by_crc, {1: 100})

    def test_a_pack_name_row_held_as_a_crc_row_counts(self):
        name = "Puppet/new.bfres"
        self.put_table(PACK, {}, {name: 77})
        self.put_table("skins", {rstb.Rstb.crc(name): 77})
        self.assertEqual(mt.missing_pack_entries(self.table("skins"), self.table(PACK)), 0)
        self.put_table("skins", {rstb.Rstb.crc(name): 76})
        self.assertEqual(mt.missing_pack_entries(self.table("skins"), self.table(PACK)), 1)

    def test_with_another_mods_table_too_the_winner_is_still_merged(self):
        # (holding the pack's entries is not enough: the third mod's entries belong in the one table too)
        self.put_table(PACK, {1: 100})
        self.put_table("aaa-textures", {7: 7})
        self.put_table("skins", {1: 100})
        self.run_merge()
        self.assertEqual(self.table("skins").by_crc, {1: 100, 7: 7})
        self.assertEqual(self.mark_rule("skins"), "merged")

    def test_a_mod_under_contents_that_wins_is_merged_like_any_mod(self):
        # Player report 259: Classic Link Voices (mods/contents/<title>/, its own size table) won the table, was never
        # rewritten, and the game read it without the other mods' sizes: an abort at every boot.
        title_mod = "contents/0400486024DEC000/skins"   # (by name above coop-puppet: its table wins)
        self.put_table(PACK, {1: 100, 2: 50})
        own = read(self.put_table(title_mod, {1: 90, 4: 4}))
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table(title_mod).by_crc, {1: 100, 2: 50, 4: 4})
        self.assertEqual(self.mark_rule(title_mod), "merged")
        self.assertEqual(read(self.path(title_mod, mt.KEEP_DIR, NAME)), own)
        self.run_merge()
        self.assertIn("already", self.lines[0])
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(title_mod, "romfs", "System", "Resource", NAME)), own)
        self.assertIsNone(self.mark_rule(title_mod))
        # One that holds the pack's entries already is left as it is, as any mod.
        self.put_table(title_mod, {1: 100, 2: 50, 3: 3})
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.mark_rule(title_mod), "contains")
        # Without the pack's table, two other mods' tables are merged too (nothing of the pack's in either).
        os.remove(self.path(PACK, "romfs", "System", "Resource", NAME))
        self.put_table("aaa-textures", {7: 7})
        self.put_table(title_mod, {1: 1})
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table(title_mod).by_crc, {1: 1, 7: 7})

    def test_the_mods_list_decides_the_winner_and_mods_switched_off_are_left_out(self):
        self.put_table(PACK, {1: 100})
        self.put_table("zz-site", {2: 5})
        self.put_table("aa-site", {3: 6})
        self.put_table("off-mod", {9: 9})
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\non aa-site\non zz-site\noff off-mod\n")
        self.run_merge()
        self.assertEqual(self.table("aa-site").by_crc, {1: 100, 2: 5, 3: 6})  # the first row wins, 9 left out
        self.assertEqual(self.table("zz-site").by_crc, {2: 5})
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], [PACK, "zz-site", "aa-site"])

    def test_with_a_list_an_unlisted_mod_wins_only_over_the_pack_by_name(self):
        # Patch 0011: listed rows above everything; the unlisted mods and the pack by _stricmp name, the last wins.
        self.put_table(PACK, {1: 100})
        self.put_table("Aaa-Site", {2: 5})  # unlisted, sorts under contents/...: the pack's table is read
        self.put_table("listed-off", {9: 9})
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\noff listed-off\n")
        self.assertEqual(self.run_merge(), 0)
        # (report 101: the pack's table takes the unlisted mod's entries, never the switched-off one's)
        self.assertIn("the puppet pack's", self.lines[0])
        self.assertEqual(self.table(PACK).by_crc, {1: 100, 2: 5})
        self.assertEqual(self.table("Aaa-Site").by_crc, {2: 5})
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], ["Aaa-Site", PACK])
        self.put_table("Zzz-Site", {3: 6})  # unlisted, sorts over contents/...: it wins and gets the others
        self.run_merge()
        self.assertEqual(self.table("Zzz-Site").by_crc, {1: 100, 2: 5, 3: 6})
        self.assertEqual(self.table("Aaa-Site").by_crc, {2: 5})
        self.put_table("bbb-listed", {4: 4})  # a listed row is above every unlisted one
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\non bbb-listed\noff listed-off\n")
        self.run_merge()
        self.assertEqual(self.table("bbb-listed").by_crc, {1: 100, 2: 5, 3: 6, 4: 4})
        self.assertEqual([n for n, _ in mt.load_order(self.mods)][-1], "bbb-listed")

    def test_a_default_off_list_leaves_out_every_mod_it_does_not_name(self):
        # Original game (report 266, hos_coop_mods.h "default off"): a mod put in after the list was written is off,
        # as the game leaves it out; the pack too when not named on.
        self.put_table(PACK, {1: 100})
        self.put_table("late-seed", {2: 5})
        self.put_table("named-on", {3: 6})
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\r\ndefault off\r\non named-on\r\n")
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], ["named-on"])
        self.assertEqual(mt.read_list_default(self.mods), ([("named-on", False)], True))
        self.assertEqual(mt.read_list(self.mods), [("named-on", False)])
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\non named-on\n")   # without the line: the unnamed ones are on, as before
        self.assertEqual(sorted(n for n, _ in mt.load_order(self.mods)), sorted([PACK, "late-seed", "named-on"]))

    def test_folders_with_a_leading_dash_or_underscore_are_no_mods(self):
        self.put_table(PACK, {1: 100})
        self.put_table("-old-site", {2: 5})
        self.put_table("_backup", {3: 5})
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], [PACK])

    def test_an_uncompressed_table_stays_uncompressed(self):
        self.put_table(PACK, {1: 100})
        self.put_table("site", {2: 5}, compress=False)
        self.run_merge()
        raw = read(self.path("site", "romfs", "System", "Resource", NAME))
        self.assertEqual(rstb.Rstb.loads(raw).by_crc, {1: 100, 2: 5})

    def test_a_table_with_the_games_dictionary_is_merged_with_it(self):
        rnd = random.Random(2)
        samples = [bytes(rnd.randrange(8) for _ in range(200)) for _ in range(300)]
        d = zstandard.train_dictionary(2048, samples, dict_id=7)
        os.makedirs(os.path.join(self.romfs, "Pack"))
        with open(os.path.join(self.romfs, "Pack", "ZsDic.pack.zs"), "wb") as f:
            f.write(zstandard.ZstdCompressor().compress(sarc.write({"zs.zsdic": d.as_bytes()})))
        self.put_table(PACK, {1: 100}, dict_data=d)
        self.put_table("site", {2: 5}, dict_data=d)
        self.run_merge()
        raw = read(self.path("site", "romfs", "System", "Resource", NAME))
        self.assertEqual(mt.zs.frame_dict_id(raw), 7)  # compressed as the site's was
        self.assertEqual(self.table("site").by_crc, {1: 100, 2: 5})

    def test_a_table_that_needs_a_missing_dictionary_is_said_and_left_as_it_was(self):
        rnd = random.Random(3)
        d = zstandard.train_dictionary(2048, [bytes(rnd.randrange(8) for _ in range(200)) for _ in range(300)],
                                       dict_id=7)
        self.put_table(PACK, {1: 100})
        site = self.put_table("site", {2: 5}, dict_data=d)
        before = read(site)
        self.assertEqual(self.run_merge(), 1)
        self.assertIn("could not be merged", self.lines[0])
        self.assertEqual(read(site), before)
        self.assertFalse(os.path.exists(self.path("site", mt.KEEP_DIR, mt.STAMP)))
        self.assertFalse(os.path.exists(self.path("site", mt.MARK)))

    def test_the_stamp_line_is_the_modules(self):
        p = os.path.join(self.mods, "a b", "t.bin")
        os.makedirs(os.path.dirname(p))
        with open(p, "wb") as f:
            f.write(b"abc")
        self.assertEqual(mt.file_line(self.mods, p), "a b/t.bin 3 e71fa2190541574b")  # FNV-1a 64 of "abc"
        self.assertEqual(mt.fnv64(p), ("e71fa2190541574b", 3))


AI = "ActorInfo.Product.111.rstbl.byml.zs"
GAI = "GameActorInfo.Product.111.rstbl.byml.zs"
AI_KEY = "RSDB/ActorInfo.Product.111.rstbl.byml"
SEED = "randomizer-adzfteae2h83-s89dbd7a9"


MALS = "Mals/USen.Product.110.sarc.zs"
TITLE = "UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.blarc.zs"
SCREENS = "RSDB/UIScreen.Product.111.rstbl.byml.zs"   # (one of co-op's Characters tab's files)


class ParkMenusTest(unittest.TestCase):
    """Row 235: park_menus and main() move the pack's menu files aside when the merge cannot check the size table the
    game reads (no zstandard, a step that raised), but only where another mod that is on could win a pack table."""

    REL = "Mals/EUen.Nin_NX_NVN.zs"

    def make(self, other):
        d = tempfile.mkdtemp(prefix="merge_tables_park_")
        self.addCleanup(shutil.rmtree, d, True)
        self.mods = os.path.join(d, "mods")
        self.pack = os.path.join(self.mods, *PACK.split("/"))
        self.put(os.path.join(self.pack, "romfs", *self.REL.split("/")), b"x")
        self.put(os.path.join(self.pack, *mt.RESOURCE, NAME), b"pack table")
        self.put(os.path.join(self.pack, "coop_puppet.json"), b'{"title_menu": ["%s"], "pause_menu": []}' % self.REL.encode())
        if other:
            self.put(os.path.join(self.mods, "OoT Character Select", *mt.RESOURCE, NAME), b"cs table")
        return self.mods

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def in_play(self):
        return os.path.isfile(os.path.join(self.pack, "romfs", *self.REL.split("/")))

    def kept(self):
        return os.path.isfile(os.path.join(self.pack, mt.MENU_KEEP, *self.REL.split("/")))

    def test_another_mods_table_could_win_so_unchecked_park_moves_the_files(self):
        mods = self.make(other=True)
        lines = []
        self.assertEqual(mt.park_menus(mods, lines.append), 1)
        self.assertTrue(self.kept() and not self.in_play())
        self.assertEqual(len(lines), 1)
        self.assertEqual(mt.park_menus(mods, lines.append), 0)   # (nothing left to move)

    def test_the_pack_alone_keeps_its_menus(self):
        mods = self.make(other=False)
        self.assertEqual(mt.park_menus(mods, lambda _l: None), 0)
        self.assertTrue(self.in_play() and not self.kept())

    def test_a_mod_that_is_off_does_not_count(self):
        mods = self.make(other=True)
        self.put(os.path.join(mods, "coop-mods.list"), b"coop-mods 1\noff OoT Character Select\n")
        self.assertEqual(mt.park_menus(mods, lambda _l: None), 0)
        self.assertTrue(self.in_play())

    def run_main(self, other, boom):
        mods = self.make(other)
        real = mt.merge_rows
        mt.merge_rows = boom
        try:
            import contextlib, io
            with contextlib.redirect_stdout(io.StringIO()) as out:
                code = mt.main(["--mods", mods])
        finally:
            mt.merge_rows = real
        return code, out.getvalue()

    def test_main_parks_when_zstandard_is_missing(self):
        def boom(*_a):
            raise SystemExit(1)
        code, said = self.run_main(True, boom)
        self.assertEqual(code, 1)
        self.assertIn("zstandard", said)
        self.assertTrue(self.kept() and not self.in_play())

    def test_main_parks_when_a_merge_step_raises(self):
        def boom(*_a):
            raise KeyError("a table row")
        code, said = self.run_main(True, boom)
        self.assertEqual(code, 1)
        self.assertIn("not merged", said)
        self.assertTrue(self.kept() and not self.in_play())

    def test_main_with_the_pack_alone_parks_nothing_when_a_step_raises(self):
        def boom(*_a):
            raise KeyError("a table row")
        code, _said = self.run_main(False, boom)
        self.assertEqual(code, 1)
        self.assertTrue(self.in_play() and not self.kept())


@unittest.skipIf(zstandard is None, "needs zstandard")
class MenuGuardTest(unittest.TestCase):
    """guard_menus: the pack's menu files (--title-rows / --pause-tab) only where the size table the game reads holds
    their sizes (0.11.5's test: an old pack left as contents/.../coop-puppet.old-b26 won the table and the language
    archive failed to load at boot: a crash)."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_tables_menus_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.lines = []
        self.pack = os.path.join(self.mods, *PACK.split("/"))
        self.mals = 2373416 + 336         # the game's entry (made up near the real one)
        self.grown = self.mals + 1048 + 0x1000
        self.put_table(PACK, {self.crc(MALS): self.grown, self.crc(TITLE): 230000, 7: 70})
        for rel in (MALS, TITLE):
            self.put(os.path.join(self.pack, "romfs", *rel.split("/")), b"pack " + rel.encode())
        self.put(os.path.join(self.pack, "coop_puppet.json"),
                 b'{"title_rows": true, "title_menu": ["%s", "%s"], "pause_menu": ["%s"]}'
                 % (TITLE.encode(), MALS.encode(), MALS.encode()))

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def crc(rel):
        return rstb.Rstb.crc(rel[:-3])

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def put_table(self, mod, by_crc):
        raw = zstandard.ZstdCompressor(write_content_size=True).compress(rstb.Rstb(by_crc=by_crc).dumps())
        self.put(os.path.join(self.mods, *mod.split("/"), "romfs", "System", "Resource", NAME), raw)

    def guard(self):
        self.lines = []
        return mt.guard_menus(self.mods, self.romfs, self.lines.append)

    def in_play(self, rel):
        return os.path.isfile(os.path.join(self.pack, "romfs", *rel.split("/")))

    def kept(self, rel):
        return os.path.isfile(os.path.join(self.pack, mt.MENU_KEEP, *rel.split("/")))

    def test_the_menu_files_are_the_manifests_menu_lists(self):
        self.assertEqual(mt.menu_files(self.pack), [TITLE, MALS])
        os.remove(os.path.join(self.pack, "coop_puppet.json"))
        self.assertEqual(mt.menu_files(self.pack), [])

    def charsel_pack(self, menu_keys=True):
        """The pack with co-op's own Characters tab (charsel_native: one of its files, the screens table)."""
        self.put(os.path.join(self.pack, "romfs", *SCREENS.split("/")), b"pack screens")
        keys = b', "menu_keys": ["title_menu", "pause_menu", "charsel_native"]' if menu_keys else b""
        self.put(os.path.join(self.pack, "coop_puppet.json"),
                 b'{"title_menu": ["%s"], "pause_menu": ["%s"], "charsel_native": ["%s"]%s}'
                 % (TITLE.encode(), MALS.encode(), SCREENS.encode(), keys))
        self.put_table(PACK, {self.crc(MALS): self.grown, self.crc(TITLE): 230000, self.crc(SCREENS): 9000, 7: 70})

    def test_the_menu_files_are_the_lists_the_pack_names_in_menu_keys(self):
        # (charsel-native-0119: co-op's Characters tab's files go with the menus; one list, ui_pack.MENU_KEYS, written
        # by build.py into the pack's json; a pack without "menu_keys" has the two old lists)
        self.assertEqual(list(ui_pack.MENU_KEYS), ["title_menu", "pause_menu", "charsel_native"])
        self.charsel_pack()
        self.assertEqual(mt.menu_files(self.pack), [TITLE, MALS, SCREENS])
        self.charsel_pack(menu_keys=False)
        self.assertEqual(mt.menu_files(self.pack), [TITLE, MALS])

    def test_a_table_holding_the_menus_but_not_the_characters_tab_keeps_them_all_aside(self):
        # All or nothing: another mod's table wins with the menus' sizes but not the Characters tab's screens table
        # (a seed's own table): every one of them aside, the game keeps its own menus and screens.
        self.charsel_pack()
        self.put_table("oot-remake-randomizer", {self.crc(MALS): self.grown, self.crc(TITLE): 230000, 7: 70})
        self.guard()
        self.assertFalse(self.in_play(MALS) or self.in_play(TITLE) or self.in_play(SCREENS))
        self.assertTrue(self.kept(MALS) and self.kept(TITLE) and self.kept(SCREENS))

    def test_the_characters_tab_is_parked_exactly_while_its_files_are_kept_aside(self):
        # (MsgNotFound on slot 0: the kit's code-patch rule, kit-paths.ps1 Sync-KitCharselNativePatch and build.sh
        # charsel_native_sync, leaves the tab's code out while this says parked, so code and files never split)
        self.assertFalse(mt.charsel_native_parked(self.pack))   # (no charsel_native list)
        self.charsel_pack()
        self.assertFalse(mt.charsel_native_parked(self.pack))   # (in romfs: in play)
        self.put_table("oot-remake-randomizer", {self.crc(MALS): self.grown, self.crc(TITLE): 230000, 7: 70})
        self.guard()
        self.assertTrue(self.kept(SCREENS))
        self.assertTrue(mt.charsel_native_parked(self.pack))
        shutil.rmtree(os.path.join(self.mods, "oot-remake-randomizer"))
        self.guard()   # (put back: the code goes in again at the next need check)
        self.assertTrue(self.in_play(SCREENS))
        self.assertFalse(mt.charsel_native_parked(self.pack))
        # A pack made since (its file in romfs again) beside an old kept copy: in play, not parked.
        self.put(os.path.join(self.pack, mt.MENU_KEEP, *SCREENS.split("/")), b"old screens")
        self.assertFalse(mt.charsel_native_parked(self.pack))
        # The tab left out ("charsel_native": []) or an unreadable manifest: nothing parked.
        self.put(os.path.join(self.pack, "coop_puppet.json"), b'{"title_menu": [], "charsel_native": []}')
        self.assertFalse(mt.charsel_native_parked(self.pack))
        self.put(os.path.join(self.pack, "coop_puppet.json"), b"{")
        self.assertFalse(mt.charsel_native_parked(self.pack))

    def test_in_the_game_menus_kept_aside_stay_aside_and_are_still_taken_out(self):
        """--in-game (player report 288: the game runs the merge itself at a start the kit did not make): the game was
        built without the code that goes with menu files kept aside, so they stay there; taking them out still works."""
        old = PACK + ".old-b26"
        self.put_table(old, {self.crc(MALS): self.mals, 7: 70})
        self.assertEqual(mt.guard_menus(self.mods, self.romfs, self.lines.append, put_back=False), 0)
        self.assertTrue(self.kept(MALS) and self.kept(TITLE))            # (taken out: the game cannot load them)
        self.assertFalse(self.in_play(MALS) or self.in_play(TITLE))
        shutil.rmtree(os.path.join(self.mods, *old.split("/")))
        self.lines = []
        self.assertEqual(mt.guard_menus(self.mods, self.romfs, self.lines.append, put_back=False), 0)
        self.assertTrue(self.kept(MALS) and self.kept(TITLE))            # (they stay aside)
        self.assertFalse(self.in_play(MALS) or self.in_play(TITLE))
        self.assertIn("Start Squadala", " ".join(self.lines))
        self.assertEqual(self.guard(), 0)                                 # (the kit's start puts them back)
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))
        self.lines = []
        self.assertEqual(mt.guard_menus(self.mods, self.romfs, self.lines.append, put_back=False), 0)
        self.assertEqual(self.lines, [])                                  # (nothing aside: nothing to say)
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))

    def test_one_merge_at_a_time_on_a_mods_folder(self):
        """merge_lock (player report 288): two games of one folder started together do not both write the merged
        files; another folder is not held up; a merge that ended holds nothing."""
        first = mt.merge_lock(self.mods)
        self.assertTrue(first)
        try:
            self.assertIsNone(mt.merge_lock(self.mods, wait=0.3))        # (held: the second start waits, then gives up)
            wait, mt.LOCK_WAIT = mt.LOCK_WAIT, 0.3
            try:
                with contextlib.redirect_stdout(io.StringIO()) as out:
                    self.assertEqual(mt.main(["--mods", self.mods, "--romfs", self.romfs, "--in-game"]), 1)
            finally:
                mt.LOCK_WAIT = wait
            self.assertIn("Size tables: not merged (another start", out.getvalue())
            self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))   # (nothing moved by the start that waited)
            other = os.path.join(self.dir, "mods2")
            os.makedirs(other)
            second = mt.merge_lock(other, wait=0.3)
            self.assertTrue(second)
            second.close()
        finally:
            first.close()
        again = mt.merge_lock(self.mods, wait=0.3)
        self.assertTrue(again)
        again.close()
        self.assertEqual(os.listdir(self.mods), ["contents"])             # (nothing of the lock in the mods folder)

    def test_the_pack_reading_its_own_table_keeps_its_menus(self):
        self.assertEqual(self.guard(), 0)
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))
        self.assertEqual(self.lines, [])
        self.assertFalse(os.path.isdir(os.path.join(self.pack, mt.MENU_KEEP)))

    def test_an_old_pack_left_in_contents_takes_the_menus_out_and_they_come_back_without_it(self):
        old = PACK + ".old-b26"   # (sorts after the pack: its table wins; the guard alone, no merge)
        self.put_table(old, {self.crc(MALS): self.mals, 7: 70})
        self.assertEqual(self.guard(), 0)
        self.assertFalse(self.in_play(MALS) or self.in_play(TITLE))
        self.assertTrue(self.kept(MALS) and self.kept(TITLE))
        self.assertEqual(len(self.lines), 1)
        self.assertIn("coop-puppet.old-b26", self.lines[0])
        self.assertIn("Multiplayer tab are off", self.lines[0])
        self.guard()   # (every start while it wins: said again, nothing lost)
        self.assertTrue(self.kept(MALS) and self.kept(TITLE))
        shutil.rmtree(os.path.join(self.mods, *old.split("/")))
        self.assertEqual(self.guard(), 0)
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))
        self.assertFalse(os.path.isdir(os.path.join(self.pack, mt.MENU_KEEP)))
        self.assertIn("are back (2 files)", self.lines[0])
        with open(os.path.join(self.pack, "romfs", *MALS.split("/")), "rb") as f:
            self.assertEqual(f.read(), b"pack " + MALS.encode())

    def test_a_winning_table_without_one_entry_counts_as_lacking_it(self):
        self.put_table("zz-site-seed", {self.crc(TITLE): 230000})   # (no Mals entry: the game's own would be used)
        self.guard()
        self.assertFalse(self.in_play(MALS))
        self.assertIn("1 of the puppet pack's menu files", self.lines[0])

    def test_a_winning_table_that_holds_the_sizes_keeps_the_menus(self):
        self.put_table("zz-site-seed", {self.crc(MALS): self.grown + 5, self.crc(TITLE): 230000})   # (merged)
        self.assertEqual(self.guard(), 0)
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))
        self.assertEqual(self.lines, [])

    def test_a_pack_made_again_while_its_menus_were_out_keeps_its_new_files(self):
        self.put_table(PACK + ".old-b26", {self.crc(MALS): self.mals})
        self.guard()
        self.put(os.path.join(self.pack, "romfs", *MALS.split("/")), b"new pack")   # (build.py ran again)
        shutil.rmtree(os.path.join(self.mods, *(PACK + ".old-b26").split("/")))
        self.guard()
        with open(os.path.join(self.pack, "romfs", *MALS.split("/")), "rb") as f:
            self.assertEqual(f.read(), b"new pack")
        self.assertTrue(self.in_play(TITLE))
        self.assertFalse(os.path.isdir(os.path.join(self.pack, mt.MENU_KEEP)))

    def test_a_mod_switched_off_in_the_mods_list_does_not_take_the_menus_out(self):
        self.put_table("zz-site-seed", {self.crc(MALS): self.mals})
        self.put(os.path.join(self.mods, mt.LIST_FILE), b"coop-mods 1\noff zz-site-seed\n")
        self.guard()
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))

    SCREENS = "RSDB/UIScreen.Product.111.rstbl.byml.zs"

    def screens(self, mod, archives):
        """A UIScreen table a mod ships (Title_00's ArchiveCategory as given) beside its romfs size table."""
        raw = zstandard.ZstdCompressor(write_content_size=True).compress(
            byml.dumps([{"ArchiveCategory": ["Common"], "Name": "Other_00"},
                        {"ArchiveCategory": archives, "Name": "Title_00"}]))
        self.put(os.path.join(self.mods, *mod.split("/"), "romfs", *self.SCREENS.split("/")), raw)

    def with_screens_pack(self):
        """The pack with a UIScreen table in its menu files (CoopMenu_00 's row)."""
        self.put(os.path.join(self.pack, "coop_puppet.json"),
                 b'{"title_rows": true, "title_menu": ["%s", "%s", "%s"], "pause_menu": ["%s"]}'
                 % (TITLE.encode(), MALS.encode(), self.SCREENS.encode(), MALS.encode()))
        self.screens(PACK, ["Title", "Common"])

    def test_a_pack_with_a_screens_table_keeps_its_title_archive_whatever_screens_table_wins(self):
        """The title has no part from Common (the Host toggle is gone), so no UIScreen table parks the Title archive;
        the pack's UIScreen row for CoopMenu_00 (pause menu) must not park it either."""
        self.with_screens_pack()
        self.put_table("zz-site-seed", {self.crc(MALS): self.grown + 5, self.crc(TITLE): 230000})
        for archives in (["Title"], ["Title", "Common"]):
            self.screens("zz-site-seed", archives)
            self.assertEqual(self.guard(), 0)
            self.assertTrue(self.in_play(TITLE) and self.in_play(MALS))
            self.assertFalse(self.kept(TITLE))
            self.assertEqual(self.lines, [])
        os.remove(os.path.join(self.mods, "zz-site-seed", "romfs", *self.SCREENS.split("/")))   # (no screens table at all)
        self.assertEqual(self.guard(), 0)
        self.assertTrue(self.in_play(TITLE) and not self.kept(TITLE))

    def test_every_start_runs_the_guard_after_the_merge(self):
        # The guard sees the tables as the merge left them: another mod under contents/ that wins the table gets the
        # pack's entries (player report 259: merged like any mod), so the menus stay.
        old = "contents/0400486024DEC000/zz-site-seed"
        self.put_table(old, {self.crc(MALS): self.mals})
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            mt.main(["--mods", self.mods, "--romfs", self.romfs])
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))
        self.assertIn("Size tables: the game reads contents/0400486024DEC000/zz-site-seed's", out.getvalue())
        # A winning table the merge cannot read: the guard takes the menus out.
        self.put(os.path.join(self.mods, *old.split("/"), "romfs", "System", "Resource", NAME), b"not a table")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(mt.main(["--mods", self.mods, "--romfs", self.romfs]), 1)
        self.assertFalse(self.in_play(MALS))
        self.assertIn("Multiplayer tab are off", out.getvalue())


    def test_an_old_copy_of_the_pack_is_set_aside_before_the_merge(self):
        # fix-menus-merge-own-archive-0143 (row 883): a copy of the pack (coop-puppet*) is ours, never another mod: it
        # is set aside with '_' (the game and find_mods skip it), so the pack's own table and menus are the ones read.
        old = PACK + ".old-b26"   # (sorts after the pack: it would win the table)
        self.put_table(old, {self.crc(MALS): self.mals})
        self.assertEqual([n for n, _ in mt.own_copies(self.mods)], [old])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            mt.main(["--mods", self.mods, "--romfs", self.romfs])
        said = out.getvalue()
        self.assertIn(f"Mods: {old} is a second copy of the co-op puppet pack (the pack is {PACK}): set aside as "
                      "_coop-puppet.old-b26", said)
        self.assertNotIn("coop-puppet.old-b26's", said)   # (never a winner, never merged)
        self.assertFalse(os.path.exists(os.path.join(self.mods, *old.split("/"))))
        self.assertTrue(os.path.isdir(os.path.join(os.path.dirname(self.pack), "_coop-puppet.old-b26")))
        self.assertEqual([n for n, _ in mt.load_order(self.mods)], [PACK])
        self.assertTrue(self.in_play(MALS) and self.in_play(TITLE))
        # A second one of that name: _<name>.2; a start with none: nothing said
        self.put_table(old, {1: 1})
        lines = []
        self.assertEqual(mt.park_own_copies(self.mods, lines.append), 0)
        self.assertTrue(os.path.isdir(os.path.join(os.path.dirname(self.pack), "_coop-puppet.old-b26.2")))
        lines = []
        self.assertEqual(mt.park_own_copies(self.mods, lines.append), 0)
        self.assertEqual(lines, [])

    def test_a_copy_without_the_pack_and_other_mods_are_left_as_they_are(self):
        self.put_table("Coop Puppet Fan Seed", {1: 1})   # (not coop-puppet*: another mod)
        self.put_table("contents/0400486024DEC000/OoT Character Select", {1: 1})
        self.assertEqual(mt.own_copies(self.mods), [])
        shutil.move(self.pack, self.pack + "-mine")   # (no pack: the copy is the only one; nothing moved)
        self.assertEqual(mt.own_copies(self.mods), [])
        self.assertEqual(mt.park_own_copies(self.mods, self.lines.append), 0)
        self.assertTrue(os.path.isdir(self.pack + "-mine"))

    def test_a_copy_that_cannot_be_set_aside_is_said(self):
        from unittest import mock
        old = PACK + ".old-b26"
        self.put_table(old, {1: 1})
        with mock.patch.object(mt.os, "rename", side_effect=PermissionError(13, "Access is denied")):
            self.assertEqual(mt.park_own_copies(self.mods, self.lines.append), 1)
        self.assertIn("could not be set aside (Access is denied)", self.lines[0])
        self.assertTrue(os.path.isdir(os.path.join(self.mods, *old.split("/"))))


@unittest.skipIf(zstandard is None, "needs zstandard")
class MergeRowsTest(unittest.TestCase):
    """Player report 144/145: a seed with its own RSDB/ActorInfo hid the puppet pack's rows (create refused)."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_rows_test_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.lines = []
        os.makedirs(self.mods)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def say(self, line):
        self.lines.append(line)

    def path(self, mod, *rest):
        return os.path.join(self.mods, *mod.split("/"), *rest)

    def put_rows(self, mod, rows, fname=AI):
        p = self.path(mod, "romfs", "RSDB", fname)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps(rows)))
        return p

    def rows(self, mod, fname=AI):
        with open(self.path(mod, "romfs", "RSDB", fname), "rb") as f:
            return byml.loads(mt.Codec(self.romfs).unpack(f.read()))

    def put_sizes(self, mod, ai_size):
        t = rstb.Rstb(by_crc={rstb.Rstb.crc(AI_KEY): ai_size, 7: 70})
        p = self.path(mod, "romfs", "System", "Resource", NAME)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(t.dumps()))
        return p

    def sizes(self, mod):
        with open(self.path(mod, "romfs", "System", "Resource", NAME), "rb") as f:
            return mt.Codec(self.romfs).load(f.read())

    def with_pack(self, shipped):
        """A seed's size table as it shipped with the pack's merged in (merge_one: our seed wins, seed-rows-fit)."""
        codec = mt.Codec(self.romfs)
        table = codec.load(shipped)
        added, raised = mt.merge(table, [self.sizes(PACK)])
        return codec.save(table, shipped) if (added or raised) else shipped

    def stamp_lines(self, mod):
        return read(self.path(mod, mt.KEEP_DIR, mt.STAMP)).decode("utf-8").split("\n")

    def table_bytes(self, mod):
        return read(self.path(mod, "romfs", "RSDB", AI)), read(self.path(mod, "romfs", "System", "Resource", NAME))

    def run_all(self):
        self.lines = []
        failed, fit = mt.merge_rows(self.mods, self.romfs, self.say)
        return failed + mt.merge_mods(self.mods, self.romfs, self.say, fit), fit

    def game_rows(self):
        return [{"__RowId": "Npc_Mido", "Heap": 1}, {"__RowId": "Player_Child", "Heap": 2}]

    def pack_rows(self):
        return self.game_rows() + [{"__RowId": "CoopPuppet_Child", "Heap": 3}, {"__RowId": "CoopShot_Seed", "Heap": 4}]

    def seed_with_own_tables(self):
        self.put_rows(PACK, self.pack_rows())
        self.put_sizes(PACK, 5000)
        own = self.put_rows(SEED, [{"__RowId": "Npc_Mido", "Heap": 9}, {"__RowId": "Player_Child", "Heap": 2},
                                   {"__RowId": "Rando_Item", "Heap": 5}])
        self.put_sizes(SEED, 4000)
        with open(self.path(SEED, mt.SEED_MARK), "w", encoding="utf-8", newline="\n") as f:
            f.write("default\n")  # (a seed the game built)
        return read(own)

    def test_a_seed_with_its_own_actor_table_gets_the_pack_rows_and_a_size_that_fits(self):
        own = self.seed_with_own_tables()
        failed, fit = self.run_all()
        self.assertEqual(failed, 0)
        ids = [r["__RowId"] for r in self.rows(SEED)]
        self.assertEqual(ids, sorted(ids, key=lambda s: s.encode("utf-8")))
        self.assertEqual(set(ids), {"Npc_Mido", "Player_Child", "Rando_Item", "CoopPuppet_Child", "CoopShot_Seed"})
        self.assertEqual(next(r for r in self.rows(SEED) if r["__RowId"] == "Npc_Mido")["Heap"], 9)  # the seed's own
        self.assertEqual(read(self.path(SEED, mt.ROWS_KEEP, AI)), own)
        # The seed's own size table (the one the game reads) holds the merged file's size; the pack's is untouched.
        self.assertGreater(fit[AI_KEY], 5000)
        self.assertGreaterEqual(self.sizes(SEED).get(AI_KEY), fit[AI_KEY])
        self.assertEqual(self.sizes(PACK).get(AI_KEY), 5000)
        # The module's mark (coop_rando RowsMergedByKit): the table written and the pack's, by FNV-1a 64.
        mark = read(self.path(SEED, mt.ROWS_MARK)).decode("utf-8")
        ai = mt.fnv64(self.path(SEED, "romfs", "RSDB", AI))[0]
        pack = mt.fnv64(self.path(PACK, "romfs", "RSDB", AI))[0]
        self.assertEqual(mark, f"coop-rows 1\ntable {AI} {ai} {pack}\n")
        # The next start: nothing written.
        before = self.table_bytes(SEED)
        self.assertEqual(self.run_all()[0], 0)
        self.assertTrue(any("already" in line for line in self.lines))
        self.assertEqual(self.table_bytes(SEED), before)
        # Undo puts the seed's own actor table back.
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(SEED, "romfs", "RSDB", AI)), own)
        self.assertFalse(os.path.exists(self.path(SEED, mt.ROWS_MARK)))
        self.assertFalse(os.path.exists(self.path(SEED, mt.ROWS_KEEP)))

    def test_a_seed_with_its_own_tag_table_gets_the_pvp_rows(self):
        # pvp-cursor: the pack ships the tag table (its _Pvp actors' LockOnCursorAsEnemy). A mod with its own copy wins
        # it; unmerged, the _Pvp players keep the normal cursor (the module's OutsideActorRows holds no puppet for this
        # table since fix-rando-tag-table-rows-check: GatesPuppetCreate). Merged as rows by full path,
        # written back as a tag table: the seed's rows and tags kept, the pack's _Pvp rows added.
        from puppet_pack import tag_table as tt
        tag = "Tag.Product.111.rstbl.byml.zs"

        def put_tags(mod, rows, tags):
            p = self.path(mod, "romfs", "RSDB", tag)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps(tt.table(
                    [(tt.ACTOR_PREFIX, n, tt.ACTOR_SUFFIX, frozenset(t)) for n, t in rows], tags))))
            return p
        game = [("Npc_Mido", ()), ("Obj_AttentionRock_A_01", (tt.LOCK_ON_ENEMY,))]
        put_tags(PACK, game + [("CoopPuppet_Child_Pvp", (tt.LOCK_ON_ENEMY,))], [tt.LOCK_ON_ENEMY, "Npc"])
        own = read(put_tags(SEED, game + [("Rando_Item", ("Rando",))], [tt.LOCK_ON_ENEMY, "Npc", "Rando"]))
        self.put_sizes(PACK, 5000)
        self.put_sizes(SEED, 4000)
        failed, _ = self.run_all()
        self.assertEqual(failed, 0, self.lines)
        with open(self.path(SEED, "romfs", "RSDB", tag), "rb") as f:
            data = mt.Codec(self.romfs).unpack(f.read())
        rows = {r[1]: r[3] for r in tt.rows_of(byml.loads(data))}
        self.assertEqual(rows, {"Npc_Mido": set(), "Obj_AttentionRock_A_01": {tt.LOCK_ON_ENEMY},
                                "Rando_Item": {"Rando"}, "CoopPuppet_Child_Pvp": {tt.LOCK_ON_ENEMY}})
        self.assertEqual(byml.loads(data)["TagList"], sorted([tt.LOCK_ON_ENEMY, "Npc", "Rando"]))
        mark = read(self.path(SEED, mt.ROWS_MARK)).decode("utf-8")
        self.assertIn(f"table {tag} ", mark)   # (coop_rando RowsMergedByKit: no fairies)
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(SEED, "romfs", "RSDB", tag)), own)

    def test_a_pack_made_again_is_merged_again_from_the_kept_copy(self):
        self.seed_with_own_tables()
        self.run_all()
        self.put_rows(PACK, self.game_rows() + [{"__RowId": "CoopPuppet_Adult", "Heap": 7}])
        self.assertEqual(self.run_all()[0], 0)
        ids = {r["__RowId"] for r in self.rows(SEED)}
        self.assertIn("CoopPuppet_Adult", ids)
        self.assertNotIn("CoopPuppet_Child", ids)  # (from the kept copy, not the merged one)

    def test_the_size_a_merge_needs_never_counts_what_an_earlier_merge_raised(self):
        # The seed's size table is raised to the merged actor table's size (fit_in_place) and kept as it shipped. A
        # second merge (the pack made again) sized itself from the raised entry: need = E + d + d' for E + d'.
        own = self.seed_with_own_tables()
        own_sizes = read(self.path(SEED, "romfs", "System", "Resource", NAME))
        codec = mt.Codec(self.romfs)

        def want():
            """The size the merge needs, from the files as they shipped: the pack's table and the seed's kept ones."""
            new = len(codec.unpack(read(self.path(SEED, "romfs", "RSDB", AI))))
            pack = len(codec.unpack(read(self.path(PACK, "romfs", "RSDB", AI))))
            kept = len(codec.unpack(read(self.path(SEED, mt.ROWS_KEEP, AI))))
            return max(5000 + max(0, new - pack), 4000 + max(0, new - kept))

        fit1 = self.run_all()[1]
        self.assertEqual(fit1[AI_KEY], want())
        self.assertEqual(self.sizes(SEED).get(AI_KEY), fit1[AI_KEY])
        written = read(self.path(SEED, "romfs", "System", "Resource", NAME))
        self.run_all()
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), written)   # a second start: same
        self.put_rows(PACK, self.pack_rows() + [{"__RowId": "CoopPuppet_Adult", "Heap": 7}])   # (a longer pack)
        fit2 = self.run_all()[1]
        self.assertEqual(fit2[AI_KEY], want())
        self.assertEqual(self.sizes(SEED).get(AI_KEY), want())
        self.assertEqual(read(self.path(SEED, mt.KEEP_DIR, NAME)), own_sizes)   # (the seed's own, as it shipped)
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), own_sizes)
        self.assertFalse(os.path.exists(self.path(SEED, mt.KEEP_DIR)))
        self.assertEqual(read(self.path(SEED, "romfs", "RSDB", AI)), own)

    def test_a_size_table_that_needs_less_now_goes_back_down_to_the_one_the_mod_shipped(self):
        # fit_in_place raises from the table as it shipped; with nothing to raise now the earlier start's raise goes.
        own = self.seed_with_own_tables()
        own_sizes = read(self.path(SEED, "romfs", "System", "Resource", NAME))
        self.assertEqual(self.run_all()[0], 0)
        self.assertGreater(self.sizes(SEED).get(AI_KEY), 4000)
        self.assertTrue(os.path.isfile(self.path(SEED, mt.KEEP_DIR, mt.STAMP)))
        self.put_rows(PACK, self.game_rows())   # (a pack without puppets: the merged table grows no more)
        self.put_sizes(PACK, 3000)
        self.assertEqual(self.run_all()[0], 0)
        # (the pack's entries are merged in, none larger, the fit held: the table as it shipped)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), own_sizes)
        self.assertEqual(read(self.path(SEED, mt.KEEP_DIR, NAME)), own_sizes)
        self.assertEqual(self.run_all()[0], 0)   # (the next start: nothing to do, nothing written)
        self.assertTrue(any("merged at an earlier start" in l for l in self.lines), self.lines)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), own_sizes)

    def test_a_size_table_goes_back_down_also_when_the_fit_is_empty(self):
        # The pack's actor table is gone: the merged actor tables need nothing from the size table any more (fit {}).
        own = self.seed_with_own_tables()
        own_sizes = read(self.path(SEED, "romfs", "System", "Resource", NAME))
        self.assertEqual(self.run_all()[0], 0)
        self.assertGreater(self.sizes(SEED).get(AI_KEY), 4000)
        os.remove(self.path(PACK, "romfs", "RSDB", AI))
        failed, fit = self.run_all()
        self.assertEqual((failed, fit), (0, {}))
        # (no raise for the actor tables now: the shipped table with only the pack's size table merged in)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), self.with_pack(own_sizes))
        self.assertFalse([l for l in self.stamp_lines(SEED) if l.startswith("fit ")])
        self.assertEqual(self.run_all()[0], 0)   # (the next start: nothing to do)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), self.with_pack(own_sizes))

    def test_a_new_size_table_that_holds_the_fit_leaves_no_kept_copy_of_the_old_one(self):
        self.seed_with_own_tables()
        self.assertEqual(self.run_all()[0], 0)
        self.assertTrue(os.path.isfile(self.path(SEED, mt.KEEP_DIR, NAME)))
        new_sizes = read(self.put_sizes(SEED, 90000))   # (a new seed's table: larger than the fit needs)
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), new_sizes)
        # (it holds the pack's entries too: merged, nothing larger; the kept copy is the new table, not the old one)
        self.assertEqual(read(self.path(SEED, mt.KEEP_DIR, NAME)), new_sizes)
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), new_sizes)

    # A re-raise writes its stamp before the table. Stopped between the two, the stamp names a table that is not
    # there and the table is the earlier raise: it must not be taken as the mod's own table (restamp).
    def stop_a_re_raise(self):
        """A seed with its own tables, raised once; then a longer pack makes a second raise that stops after its
        stamp. Returns (the seed's size table as it shipped, as the first raise left it)."""
        self.seed_with_own_tables()
        shipped = read(self.path(SEED, "romfs", "System", "Resource", NAME))
        self.assertEqual(self.run_all()[0], 0)
        raised = read(self.path(SEED, "romfs", "System", "Resource", NAME))
        self.assertNotEqual(raised, shipped)
        self.put_rows(PACK, self.pack_rows() + [{"__RowId": "CoopPuppet_Adult", "Heap": 7}])   # (a longer pack, its
        self.put_sizes(PACK, 9000)   # entry larger: the fit grows, a second raise)
        with stopped_at(self.path(SEED, "romfs", "System", "Resource", NAME)) as seen:
            self.assertEqual(self.run_all()[0], 1)
        self.assertTrue(seen)   # (the stamp was written, the table not)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), raised)
        return shipped, raised

    def test_a_re_raise_stopped_after_its_stamp_leaves_undo_the_shipped_table(self):
        shipped, _ = self.stop_a_re_raise()
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), shipped)
        self.assertFalse(os.path.exists(self.path(SEED, mt.KEEP_DIR)))

    def test_a_re_raise_stopped_after_its_stamp_then_a_shorter_pack_gives_the_shipped_table_back(self):
        shipped, _ = self.stop_a_re_raise()
        self.put_rows(PACK, self.game_rows())   # (a pack without puppets: the fit is empty now)
        self.put_sizes(PACK, 3000)
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), shipped)
        self.assertEqual(read(self.path(SEED, mt.KEEP_DIR, NAME)), shipped)   # (the shipped one, not the raise)

    def test_a_re_raise_stopped_after_its_stamp_then_a_shorter_pack_raises_from_the_shipped_table(self):
        shipped, raised = self.stop_a_re_raise()
        self.put_rows(PACK, self.pack_rows())   # (the first pack again: the first raise's fit, not the second's)
        self.put_sizes(PACK, 5000)
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), raised)
        self.assertEqual(read(self.path(SEED, mt.KEEP_DIR, NAME)), shipped)   # (still the shipped one, not the raise)
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(SEED, "romfs", "System", "Resource", NAME)), shipped)

    def test_a_re_merge_of_actor_rows_stopped_after_its_stamp_leaves_undo_the_seeds_own_table(self):
        own = self.seed_with_own_tables()
        self.assertEqual(self.run_all()[0], 0)
        merged = read(self.path(SEED, "romfs", "RSDB", AI))
        self.assertNotEqual(merged, own)
        self.put_rows(PACK, self.pack_rows() + [{"__RowId": "CoopPuppet_Adult", "Heap": 7}])
        with stopped_at(self.path(SEED, "romfs", "RSDB", AI)) as seen:
            self.assertGreaterEqual(self.run_all()[0], 1)
        self.assertTrue(seen)
        self.assertEqual(read(self.path(SEED, "romfs", "RSDB", AI)), merged)
        self.assertEqual(self.run_all()[0], 0)   # (the next start finishes it, from the seed's own rows)
        self.assertEqual(sorted(r["__RowId"] for r in self.rows(SEED)),
                         sorted(["Npc_Mido", "Player_Child", "Rando_Item", "CoopPuppet_Child", "CoopShot_Seed",
                                 "CoopPuppet_Adult"]))
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(SEED, "romfs", "RSDB", AI)), own)

    def test_a_stamp_names_a_table_input_by_its_mod_folder(self):
        self.assertEqual(mt.mod_of_table(os.path.join("a", "b", "mods", "m x", *mt.RESOURCE, NAME)),
                         os.path.join("a", "b", "mods", "m x"))
        with self.assertRaises(ValueError):
            mt.mod_of_table(os.path.join("a", NAME))

    def test_a_new_seed_put_over_the_merged_one_is_kept_as_the_new_original(self):
        self.seed_with_own_tables()
        self.run_all()
        new_raw = read(self.put_rows(SEED, [{"__RowId": "Npc_Mido", "Heap": 11}]))
        self.put_sizes(SEED, 4000)
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(SEED, mt.ROWS_KEEP, AI)), new_raw)
        self.assertIn("CoopPuppet_Child", {r["__RowId"] for r in self.rows(SEED)})
        self.assertGreater(self.sizes(SEED).get(AI_KEY), 4000)

    def test_every_table_the_pack_ships_is_merged(self):
        self.seed_with_own_tables()
        self.put_rows(PACK, [{"__RowId": "Player_Child"}, {"__RowId": "CoopPuppet_Child"}], GAI)
        self.put_rows(SEED, [{"__RowId": "Player_Child"}], GAI)
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual([r["__RowId"] for r in self.rows(SEED, GAI)], ["CoopPuppet_Child", "Player_Child"])
        mark = read(self.path(SEED, mt.ROWS_MARK)).decode("utf-8").split("\n")
        self.assertEqual([line.split()[1] for line in mark[1:] if line], [AI, GAI])

    def test_the_pack_winning_or_a_seed_without_actor_tables_is_left_alone(self):
        self.put_rows(PACK, self.pack_rows())
        self.put_sizes(PACK, 5000)
        self.put_sizes(SEED, 4000)  # (an OOTRR 0.5.0 seed: no ActorInfo of its own)
        with open(self.path(SEED, mt.SEED_MARK), "w", encoding="utf-8", newline="\n") as f:
            f.write("default\n")  # (a seed the game built: no rows merged; the pack's size table merged in)
        pack_raw = read(self.path(PACK, "romfs", "RSDB", AI))
        self.assertEqual(self.run_all(), (0, {}))
        self.assertEqual(read(self.path(PACK, "romfs", "RSDB", AI)), pack_raw)
        self.assertFalse(os.path.exists(self.path(SEED, mt.ROWS_MARK)))
        self.assertEqual(self.sizes(SEED).get(AI_KEY), 5000)   # (the pack's larger entry: seed-rows-fit)
        self.assertFalse([l for l in self.stamp_lines(SEED) if l.startswith("fit ")])

    def test_a_site_mod_that_wins_both_tables_gets_the_rows_and_the_size_in_its_merged_table(self):
        self.put_rows(PACK, self.pack_rows())
        self.put_sizes(PACK, 5000)
        self.put_rows("ootrr-site", self.game_rows() + [{"__RowId": "Rando_Item"}])
        self.put_sizes("ootrr-site", 4000)
        failed, fit = self.run_all()
        self.assertEqual(failed, 0)
        self.assertIn("CoopPuppet_Child", {r["__RowId"] for r in self.rows("ootrr-site")})
        self.assertGreaterEqual(self.sizes("ootrr-site").get(AI_KEY), fit[AI_KEY])
        self.assertTrue(os.path.exists(self.path("ootrr-site", mt.MARK)))
        self.assertIn(f"fit {AI_KEY} {fit[AI_KEY]}",
                      read(self.path("ootrr-site", mt.KEEP_DIR, mt.STAMP)).decode("utf-8"))
        # The next start: both stamps hold; nothing written.
        before = self.table_bytes("ootrr-site")
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.table_bytes("ootrr-site"), before)

    def test_a_mod_under_contents_that_wins_the_actor_table_gets_the_rows_and_its_size(self):
        self.put_rows(PACK, self.pack_rows())
        self.put_sizes(PACK, 5000)
        title = "contents/0400486024DEC000/zz-skins"
        raw = read(self.put_rows(title, self.game_rows()))
        self.put_sizes(title, 4000)
        failed, fit = self.run_all()
        self.assertEqual(failed, 0)
        self.assertIn("CoopPuppet_Child", {r["__RowId"] for r in self.rows(title)})
        self.assertGreaterEqual(self.sizes(title).get(AI_KEY), fit[AI_KEY])
        self.assertTrue(os.path.exists(self.path(title, mt.ROWS_MARK)))
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(title, "romfs", "RSDB", AI)), raw)

    def test_a_mod_under_contents_with_only_a_size_table_that_wins_holds_the_merged_actor_tables_size(self):
        # Player report 259 as it was: the pack and the Character Select mod ship RSDB/ActorInfo (merged into the
        # Character Select mod's copy, larger than the game's), Classic Link Voices (under contents/) ships only its
        # own size table and wins it. The table the game reads must hold the merged actor table's size, in any order.
        import itertools
        cs, voices = "OoT Character Select", "contents/0400486024DEC000/Classic Link Voices"
        game = os.path.join(self.romfs, "RSDB", AI)
        os.makedirs(os.path.dirname(game), exist_ok=True)
        with open(game, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps(self.game_rows())))
        for order in itertools.permutations([PACK, cs, voices]):
            with self.subTest(order=order):
                shutil.rmtree(self.mods)
                os.makedirs(self.mods)
                self.put_rows(PACK, self.pack_rows())
                self.put_sizes(PACK, 5000)
                self.put_rows(cs, self.game_rows() + [{"__RowId": "Npc_CharSel_" + "x" * 40, "Heap": 6}] * 1
                              + [{"__RowId": "Player_Snail", "Heap": 7}])
                t = rstb.Rstb(by_crc={rstb.Rstb.crc(AI_KEY): 3000, 7: 70, 8: 80})   # (the game's sizes, its own)
                p = self.path(voices, "romfs", "System", "Resource", NAME)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "wb") as f:
                    f.write(zstandard.ZstdCompressor(write_content_size=True).compress(t.dumps()))
                with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
                    f.write("coop-mods 1\n" + "".join(f"on {n}\n" for n in order))   # (the first row wins)
                failed, fit = self.run_all()
                self.assertEqual(failed, 0, self.lines)
                order_now = mt.load_order(self.mods)
                rows_win = [n for n, p_ in order_now if AI in mt.rsdb_tables_of(p_)][-1]
                size_win = [n for n, p_ in order_now if NAME in mt.tables_of(p_)][-1]
                ids = {r["__RowId"] for r in self.rows(rows_win)}
                self.assertTrue({"CoopPuppet_Child", "Player_Snail"} <= ids)
                served = self.sizes(size_win)
                self.assertGreaterEqual(served.get(AI_KEY), fit[AI_KEY])   # (the abort: an entry too small)
                self.assertEqual((served.by_crc.get(7), served.by_crc.get(8)), (70, 80))   # (both tables' entries)
                self.assertTrue(os.path.exists(self.path(size_win, mt.MARK)) or size_win == PACK)

    def test_a_mod_switched_off_in_the_mods_list_is_not_merged(self):
        own = self.seed_with_own_tables()
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\noff {SEED}\n")
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(SEED, "romfs", "RSDB", AI)), own)

    # fix-rando-merge-seed-not-top-0152 (row 2308): the seed the module keeps on below another one.
    TOP, KEPT = "randomizer-NJTBQN97-s94a17062", "randomizer-NJTBQN97-s5d9b13ce"

    def seeds_kept_below_top(self, with_rows):
        """TOP over KEPT over the pack, KEPT in merge-seed.txt; `with_rows` ship an ActorInfo of their own ({mod: bytes})."""
        self.put_rows(PACK, self.pack_rows())
        self.put_sizes(PACK, 5000)
        own = {}
        for mod in (self.TOP, self.KEPT):
            self.put_sizes(mod, 4000)
            for name, text in ((mt.SEED_MARK, "default\n"), (mt.SEED_FILE, "NJTBQN97\n")):
                with open(self.path(mod, name), "w", encoding="utf-8", newline="\n") as f:
                    f.write(text)
            if mod in with_rows:
                own[mod] = read(self.put_rows(mod, self.game_rows() + [{"__RowId": "Of_" + mod, "Heap": 5}]))
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.TOP}\non {self.KEPT}\non {PACK}\n")   # (the first row wins)
        os.makedirs(os.path.join(self.mods, mt.CONTROL), exist_ok=True)
        with open(os.path.join(self.mods, mt.CONTROL, mt.SEED_KEEP_FILE), "w", encoding="utf-8") as f:
            f.write(self.KEPT + "\n")
        return own

    def assert_merged_as_read(self, mod):
        """`mod`'s ActorInfo has the pack's rows and the module's mark, and the top seed's size table holds it."""
        failed, fit = self.run_all()
        self.assertEqual(failed, 0, self.lines)
        ids = {r["__RowId"] for r in self.rows(mod)}
        self.assertTrue({"CoopPuppet_Child", "CoopShot_Seed", "Of_" + mod} <= ids, ids)
        self.assertIn(f"table {AI} ", read(self.path(mod, mt.ROWS_MARK)).decode("utf-8"))
        self.assertGreaterEqual(self.sizes(self.TOP).get(AI_KEY), fit[AI_KEY])
        return ids

    def test_the_seed_the_game_reads_gets_the_pack_rows_not_the_kept_one_below_it(self):
        own = self.seeds_kept_below_top((self.TOP, self.KEPT))
        self.assertNotIn("Of_" + self.KEPT, self.assert_merged_as_read(self.TOP))   # (one seed's rows only)
        self.assertEqual(read(self.path(self.KEPT, "romfs", "RSDB", AI)), own[self.KEPT])
        self.assertFalse(os.path.exists(self.path(self.KEPT, mt.ROWS_MARK)))
        # Its switch-off made at the next start: the kept seed gets the rows, the other one its own table back.
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\noff {self.TOP}\non {self.KEPT}\non {PACK}\n")
        self.assertEqual(self.run_all()[0], 0, self.lines)
        self.assertIn("CoopPuppet_Child", {r["__RowId"] for r in self.rows(self.KEPT)})
        self.assertEqual(read(self.path(self.TOP, "romfs", "RSDB", AI)), own[self.TOP])

    def test_a_table_only_the_lower_seed_ships_is_merged_there(self):
        # (the game reads each file from the topmost mod that has it: the lower seed's here)
        self.seeds_kept_below_top((self.KEPT,))
        self.assert_merged_as_read(self.KEPT)


@unittest.skipIf(zstandard is None, "needs zstandard")
class MergeRowsBetweenModsTest(MergeRowsTest):
    """Player report 206: a randomizer seed and the Character Select mod each ship RSDB/ActorInfo; the game read one
    mod's whole table and the other's rows were gone. Every lower mod's changed rows go into the winner's copy."""

    CS = "OoT Character Select"
    HAND = "OoT_Randomizer_0123456789abcdef"   # (a seed put in by hand: sorts after the Character Select mod, wins)

    def put_game(self):
        p = os.path.join(self.romfs, "RSDB", AI)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps(self.game_rows())))

    def both_mods(self):
        self.put_game()
        cs = self.put_rows(self.CS, [{"__RowId": "Npc_Mido", "Heap": 1}, {"__RowId": "Player_Child", "Heap": 22}])
        seed = self.put_rows(self.HAND, self.game_rows() + [{"__RowId": "Rando_Item", "Heap": 5}])
        return read(cs), read(seed)

    def heaps(self, mod):
        return {r["__RowId"]: r["Heap"] for r in self.rows(mod)}

    def test_the_winning_seed_gets_the_row_the_character_mod_changed(self):
        cs, seed = self.both_mods()
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.heaps(self.HAND), {"Npc_Mido": 1, "Player_Child": 22, "Rando_Item": 5})
        self.assertEqual(read(self.path(self.CS, "romfs", "RSDB", AI)), cs)   # the lower mod is not written
        self.assertFalse(os.path.exists(self.path(self.HAND, mt.ROWS_MARK)))  # no puppet pack: no mark for the module
        before = read(self.path(self.HAND, "romfs", "RSDB", AI))
        self.assertEqual(self.run_all()[0], 0)
        self.assertTrue(any("already" in line for line in self.lines))
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), before)
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), seed)

    def test_a_pack_taken_away_during_the_merge_keeps_the_other_mods_rows_and_says_so(self):
        """fix-merge-pack-gone-0143 (row 1098): the pack's folder left mods between the plan and the merge (a swap of
        another window, before the kit's swaps took merge_lock): the table fails for the pack's rows, says the folder went
        away, and the Character Select mod's rows still reach the winner (they were lost with the pack's)."""
        from unittest import mock
        self.both_mods()
        self.put_rows(PACK, self.pack_rows())
        real = mt.merge_rows_one

        def gone(root, codec, fname, win_name, win_path, pack_path, *rest):
            if pack_path and os.path.isdir(self.path(PACK)):
                shutil.rmtree(self.path(PACK))
            return real(root, codec, fname, win_name, win_path, pack_path, *rest)

        with mock.patch.object(mt, "merge_rows_one", gone):
            failed, _ = mt.merge_rows(self.mods, self.romfs, self.say)
        self.assertEqual(failed, 1)
        self.assertTrue(any("could not be merged with the puppet pack's rows" in line for line in self.lines), self.lines)
        self.assertTrue(any("went away during this merge" in line for line in self.lines), self.lines)
        self.assertEqual(self.heaps(self.HAND), {"Npc_Mido": 1, "Player_Child": 22, "Rando_Item": 5})
        self.assertFalse(os.path.exists(self.path(self.HAND, mt.ROWS_MARK)))   # (no pack rows: the module keeps no mark)

    def main_with_seed_change(self, change, times=1):
        """main() while `change` runs under the first `times` hashes of the seed's ActorInfo (where the player's log had
        it: fnv64 reads the file, hashes for seconds, then asks for it again). (exit code, output)."""
        from unittest import mock
        self.both_mods()
        self.put_rows(PACK, self.pack_rows())
        real, left = mt.fnv64_bytes, [times]
        seed = read(self.path(self.HAND, "romfs", "RSDB", AI))

        def hashing(data):
            if data == seed and left[0]:
                left[0] -= 1
                change()
            return real(data)

        with mock.patch.object(mt, "fnv64_bytes", hashing), mock.patch.object(mt, "mods_settled", lambda root: None), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = mt.main(["--mods", self.mods, "--romfs", self.romfs])
        self.assertEqual(left[0], 0, out.getvalue())
        return code, out.getvalue()

    def test_a_seed_taken_away_during_the_merge_leaves_the_other_mods_merged(self):
        """fix-merge-seed-gone-0152 (row 2143): the winning seed's folder was deleted under the merge; the pack's and the
        Character Select mod's rows were not merged with each other and the merge ended with 1."""
        _, out = self.main_with_seed_change(lambda: shutil.rmtree(self.path(self.HAND)))
        self.assertNotIn("could not be merged", out)
        self.assertEqual(out.count("your mods changed while they were merged"), 1, out)
        self.assertIn(f"{self.HAND} went away", out)
        self.assertFalse(os.path.exists(self.path(self.HAND)))
        order = [n for n, _ in mt.load_order(self.mods)]
        rows = self.heaps(order[-1])
        self.assertEqual(rows["Player_Child"], 22)                               # (the Character Select mod's row)
        self.assertTrue({r["__RowId"] for r in self.pack_rows()} <= set(rows))   # (and every row of the pack's)

    @unittest.skipUnless(os.name == "nt", "folder ids are read on Windows only")
    def test_a_seed_made_again_during_the_merge_is_merged(self):
        def again():
            shutil.copytree(self.path(self.HAND), self.path("_new"))
            shutil.rmtree(self.path(self.HAND))
            os.rename(self.path("_new"), self.path(self.HAND))

        _, out = self.main_with_seed_change(again)
        self.assertIn(f"{self.HAND} was put in, switched on or replaced", out)
        rows = self.heaps(self.HAND)
        self.assertEqual((rows["Player_Child"], rows["Rando_Item"]), (22, 5))
        self.assertTrue({r["__RowId"] for r in self.pack_rows()} <= set(rows))

    def test_mods_that_never_settle_end_the_merge_with_a_plain_line(self):
        from unittest import mock
        calls = []

        def changing(root):
            calls.append(root)
            return {f"mod{len(calls)}": ("", 1)}, [], ""

        self.both_mods()
        with mock.patch.object(mt, "mods_now", changing), mock.patch.object(mt, "mods_settled", lambda root: None), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(mt.main(["--mods", self.mods, "--romfs", self.romfs]), 1)
        self.assertEqual(len(calls), 2 * mt.MERGE_PASSES)
        self.assertIn("start Squadala again once your mods folder is as you want it", out.getvalue())

    def test_the_screens_table_has_no_row_id_its_rows_are_keyed_by_name(self):
        """The pack's Title_00 (Common added to its archives) and its CoopMenu_00 row, Character Select's CharacterMenu_00
        row: all in the winner's UIScreen table, in the game's order then added rows, the winner's own rows kept."""
        screens = "UIScreen.Product.111.rstbl.byml.zs"
        title = {"ArchiveCategory": ["Title"], "Class": "UITitleScreen", "Name": "Title_00"}
        other = {"ArchiveCategory": ["Common"], "Name": "Other_00"}
        p = os.path.join(self.romfs, "RSDB", screens)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps([title, other])))
        title_common = dict(title, ArchiveCategory=["Title", "Common"])
        coop = {"ArchiveCategory": ["Common"], "BodyLayoutFile": "CoopMenu_00", "Name": "CoopMenu_00"}
        charsel = {"ArchiveCategory": ["Common"], "BodyLayoutFile": "CharacterMenu_00", "Name": "CharacterMenu_00"}
        self.put_rows(PACK, [title_common, other, coop], screens)
        self.put_rows(self.CS, [title, other, charsel], screens)
        seed = read(self.put_rows(self.HAND, [title, other], screens))
        self.assertEqual(self.run_all()[0], 0)
        got = self.rows(self.HAND, screens)
        self.assertEqual([r["Name"] for r in got], ["CharacterMenu_00", "CoopMenu_00", "Other_00", "Title_00"])   # (sorted by Name, as the game's)
        self.assertEqual(got[3]["ArchiveCategory"], ["Title", "Common"])
        before = read(self.path(self.HAND, "romfs", "RSDB", screens))
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", screens)), before)   # (merged once: stamps hold)
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", screens)), seed)

    def test_a_table_is_keyed_by_row_id_or_by_name_never_a_mix(self):
        mt.rows_of(byml.dumps([{"__RowId": "A"}, {"__RowId": "B", "Name": "x"}]))
        mt.rows_of(byml.dumps([{"Name": "A"}, {"Name": "B"}]))
        with self.assertRaises(mt.MergeError):
            mt.rows_of(byml.dumps([{"__RowId": "A"}, {"Name": "B"}]))
        with self.assertRaises(mt.MergeError):
            mt.rows_of(byml.dumps([{"Heap": 1}]))

    def test_a_winner_that_changed_the_title_row_keeps_its_own(self):
        screens = "UIScreen.Product.111.rstbl.byml.zs"
        title = {"ArchiveCategory": ["Title"], "Name": "Title_00", "SortKey": 1}
        p = os.path.join(self.romfs, "RSDB", screens)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps([title])))
        self.put_rows(PACK, [dict(title, ArchiveCategory=["Title", "Common"])], screens)
        self.put_rows(self.HAND, [dict(title, SortKey=2)], screens)
        self.run_all()
        self.assertEqual(self.rows(self.HAND, screens), [dict(title, SortKey=2)])

    def test_the_other_order_gives_the_same_rows(self):
        self.both_mods()
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.CS}\non {self.HAND}\n")   # the first row wins
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.heaps(self.CS), {"Npc_Mido": 1, "Player_Child": 22, "Rando_Item": 5})

    def test_with_the_pack_all_three_are_in_the_table_the_game_reads(self):
        self.both_mods()
        self.put_rows(PACK, self.pack_rows())
        self.put_sizes(PACK, 5000)
        self.put_sizes(self.HAND, 4000)
        failed, fit = self.run_all()
        self.assertEqual(failed, 0)
        self.assertEqual(self.heaps(self.HAND), {"Npc_Mido": 1, "Player_Child": 22, "Rando_Item": 5,
                                                 "CoopPuppet_Child": 3, "CoopShot_Seed": 4})
        self.assertGreater(fit[AI_KEY], 5000)
        mark = read(self.path(self.HAND, mt.ROWS_MARK)).decode("utf-8")
        self.assertTrue(mark.startswith(f"coop-rows 1\ntable {AI} "))
        # The Character Select mod taken out: merged again from the seed's kept copy, without its row.
        shutil.rmtree(self.path(self.CS))
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.heaps(self.HAND)["Player_Child"], 2)
        self.assertIn("CoopPuppet_Child", self.heaps(self.HAND))

    def test_a_row_both_changed_stays_the_winners_and_is_named(self):
        self.put_game()
        self.put_rows(self.CS, [{"__RowId": "Npc_Mido", "Heap": 7}, {"__RowId": "Player_Child", "Heap": 22}])
        self.put_rows(self.HAND, [{"__RowId": "Npc_Mido", "Heap": 9}, {"__RowId": "Player_Child", "Heap": 2}])
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.heaps(self.HAND), {"Npc_Mido": 9, "Player_Child": 22})
        self.assertTrue(any("changed Npc_Mido too" in line for line in self.lines))

    # HEAPS_NOTE: Character Select's characters need larger heaps for Link than the seed's row gives.
    LINK = {"__RowId": "Player_Child", "InstanceHeapSize": 100, "PreActorRenderInfoHeapSize": 10, "Model": "Link"}
    THIRD = "Another Mod"

    def heap_mods(self):
        game = os.path.join(self.romfs, "RSDB", AI)
        os.makedirs(os.path.dirname(game), exist_ok=True)
        with open(game, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps([self.LINK])))
        cs = self.put_rows(self.CS, [dict(self.LINK, InstanceHeapSize=200, PreActorRenderInfoHeapSize=40)])
        seed = self.put_rows(self.HAND, [dict(self.LINK, InstanceHeapSize=byml.UInt(110), Item=1)])
        return read(cs), read(seed)

    def link(self, mod):
        return self.rows(mod)[0]

    def test_a_row_both_changed_adds_the_heap_sizes_up_and_keeps_the_winners_other_fields(self):
        cs, seed = self.heap_mods()
        self.assertEqual(self.run_all()[0], 0)
        got = self.link(self.HAND)
        self.assertEqual({k: mt._num(v) for k, v in got.items()},
                         dict(self.LINK, InstanceHeapSize=210, PreActorRenderInfoHeapSize=40, Item=1))   # (100 + 100 + 10)
        self.assertIsInstance(got["InstanceHeapSize"], byml.UInt)   # (the winner's kind of number kept)
        self.assertTrue(any("changed Player_Child too: its own kept. More than one changed Player_Child: the heap "
                            "sizes they add put together." in line for line in self.lines))
        self.assertEqual(read(self.path(self.CS, "romfs", "RSDB", AI)), cs)
        before = read(self.path(self.HAND, "romfs", "RSDB", AI))
        self.assertEqual(self.run_all()[0], 0)
        self.assertTrue(any("already" in line for line in self.lines))
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), before)
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), seed)

    def test_the_other_order_adds_the_same_heap_sizes_up(self):
        cs, _ = self.heap_mods()
        self.write_list(f"on {self.CS}\non {self.HAND}\n")
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.link(self.CS), dict(self.LINK, InstanceHeapSize=210, PreActorRenderInfoHeapSize=40))
        self.assertTrue(any("heap sizes they add" in line for line in self.lines))

    def test_a_row_only_one_mod_changed_keeps_its_own_heap_sizes(self):
        """A smaller heap than the game's is the mod's own choice: the game's row is not a copy that counts."""
        self.heap_mods()
        self.put_rows(self.CS, [dict(self.LINK)])
        self.put_rows(self.HAND, [dict(self.LINK, InstanceHeapSize=90), {"__RowId": "Rando_Item", "Heap": 5}])
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.link(self.HAND), dict(self.LINK, InstanceHeapSize=90))
        self.assertFalse(any("heap sizes they add" in line for line in self.lines))

    def test_two_lower_mods_that_changed_a_row_give_it_both_their_heap_sizes(self):
        self.heap_mods()
        self.put_rows(self.HAND, [dict(self.LINK), {"__RowId": "Rando_Item", "Heap": 5}])   # (Link's row as the game's)
        self.put_rows(self.THIRD, [dict(self.LINK, InstanceHeapSize=300, Model="Other")])
        self.write_list(f"on {self.HAND}\non {self.CS}\non {self.THIRD}\n")
        self.assertEqual(self.run_all()[0], 0)
        # The row of the mod nearer the winner, with the game's heap size plus what each adds (100 + 100 + 200).
        self.assertEqual(self.link(self.HAND), dict(self.LINK, InstanceHeapSize=400, PreActorRenderInfoHeapSize=40))

    def test_what_counts_as_an_addition_to_a_heap(self):
        def heap(own, others, game=100):
            rows = [{"InstanceHeapSize": v} for v in [own] + others]
            row, raised = mt.added_heaps(rows[0], [[r] for r in rows], None if game is None else {"InstanceHeapSize": game})
            return row["InstanceHeapSize"], raised
        F = ["InstanceHeapSize"]
        self.assertEqual(heap(110, [130, 150]), (190, F))
        self.assertEqual(heap(90, [130]), (130, F))     # (a smaller one takes nothing from the other's addition)
        self.assertEqual(heap(80, [90]), (90, F))       # (nobody raised it: the largest)
        self.assertEqual(heap(110, [100]), (110, []))
        self.assertEqual(heap(110, [130], None), (130, F))   # (a row the game does not have: the largest)
        self.assertEqual(mt.added_heaps({"Model": "x"}, [[{"Model": "x"}], [{"InstanceHeapSize": 9}]], {})[1], [])

    def test_the_pack_and_character_select_are_one_change(self):
        """The pack is built with Character Select's rows in its own: Link's heaps never grow by them twice."""
        self.heap_mods()
        link = dict(self.LINK, InstanceHeapSize=200, PreActorRenderInfoHeapSize=40)
        self.put_rows(PACK, [link, {"__RowId": "CoopPuppet_Child", "Heap": 3}])
        with open(self.path(self.CS, "characters.json"), "w") as f:
            f.write('{"mod": "OoT Character Select", "format": 1}')
        # Whichever wins, no seed: the sizes as Character Select's own (the largest, as before heaps were added up).
        for order in ((self.CS, PACK), (PACK, self.CS)):
            with self.subTest(order=order):
                self.write_list("".join(f"on {m}\n" for m in order) + f"off {self.HAND}\n")
                self.assertEqual(self.run_all()[0], 0)
                self.assertEqual(self.link_of(order[0]), link)
                self.assertFalse(any("heap sizes they add" in line for line in self.lines))
        # And a seed that adds 10 of its own: theirs once, and the seed's.
        self.write_list(f"on {self.HAND}\non {self.CS}\non {PACK}\n")
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.link_of(self.HAND), dict(link, InstanceHeapSize=210, Item=1))
        # The pack alone and the seed: two changes.
        self.write_list(f"on {self.HAND}\non {PACK}\noff {self.CS}\n")
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(self.link_of(self.HAND), dict(link, InstanceHeapSize=210, Item=1))

    def link_of(self, mod):
        return {k: mt._num(v) for r in self.rows(mod) if r["__RowId"] == "Player_Child" for k, v in r.items()}

    def test_a_table_merged_before_the_heap_rule_is_merged_again_once(self):
        _, seed = self.heap_mods()
        self.run_all()
        stamp_path = self.path(self.HAND, mt.ROWS_KEEP, AI + ".txt")
        stamp = read(stamp_path).decode("utf-8")
        self.assertIn(f"\nrule {mt.ROWS_RULE}\n", stamp)
        with open(stamp_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(stamp.replace(f"rule {mt.ROWS_RULE}\n", ""))   # (as an earlier kit wrote it)
        self.assertEqual(self.run_all()[0], 0)
        self.assertFalse(any("already" in line for line in self.lines if line.startswith("Actor tables")))
        self.assertEqual(mt._num(self.link(self.HAND)["InstanceHeapSize"]), 210)
        self.assertIn(f"\nrule {mt.ROWS_RULE}\n", read(stamp_path).decode("utf-8"))
        self.assertEqual(self.run_all()[0], 0)
        self.assertTrue(any("already" in line for line in self.lines if line.startswith("Actor tables")))
        mt.undo(self.mods, self.say)
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), seed)

    def test_without_the_games_own_table_nothing_is_written_and_it_is_said(self):
        cs, seed = self.both_mods()
        os.remove(os.path.join(self.romfs, "RSDB", AI))
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), seed)
        self.assertTrue(any("Not merged without the game's own copy" in line for line in self.lines))

    def write_list(self, text):
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\n" + text)

    def test_the_other_mod_off_gone_or_moved_up_gives_the_winner_its_own_table_back(self):
        cs, seed = self.both_mods()
        seed_file, cs_file = self.path(self.HAND, "romfs", "RSDB", AI), self.path(self.CS, "romfs", "RSDB", AI)
        self.run_all()
        self.assertNotEqual(read(seed_file), seed)
        self.write_list(f"on {self.HAND}\noff {self.CS}\n")   # switched off in the Mods tab
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(seed_file), seed)
        self.assertFalse(os.path.exists(self.path(self.HAND, mt.ROWS_KEEP)))
        self.assertTrue(any("own" in line and "back" in line for line in self.lines))
        self.write_list(f"on {self.HAND}\non {self.CS}\n")
        self.run_all()
        self.assertNotEqual(read(seed_file), seed)
        self.write_list(f"on {self.CS}\non {self.HAND}\n")    # moved over the seed: the mod wins now
        self.run_all()
        self.assertEqual(read(seed_file), seed)
        self.assertEqual(self.heaps(self.CS), {"Npc_Mido": 1, "Player_Child": 22, "Rando_Item": 5})
        shutil.rmtree(self.path(self.HAND))                    # the seed taken out
        self.run_all()
        self.assertEqual(read(cs_file), cs)

    def test_a_pack_taken_out_gives_the_seed_its_own_table_back_and_no_mark(self):
        own = self.seed_with_own_tables()
        self.run_all()
        self.assertTrue(os.path.exists(self.path(SEED, mt.ROWS_MARK)))
        shutil.rmtree(self.path(PACK))
        self.run_all()
        self.assertEqual(read(self.path(SEED, "romfs", "RSDB", AI)), own)
        self.assertFalse(os.path.exists(self.path(SEED, mt.ROWS_MARK)))

    def test_a_table_put_in_since_the_merge_is_not_overwritten_by_the_kept_copy(self):
        self.both_mods()
        self.run_all()
        new = self.put_rows(self.HAND, self.game_rows() + [{"__RowId": "Other_Seed", "Heap": 8}])
        shutil.rmtree(self.path(self.CS))
        self.run_all()
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), read(new))
        self.assertFalse(os.path.exists(self.path(self.HAND, mt.ROWS_KEEP)))

    def test_a_mod_switched_off_gives_no_rows(self):
        cs, seed = self.both_mods()
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.HAND}\noff {self.CS}\n")
        self.assertEqual(self.run_all()[0], 0)
        self.assertEqual(read(self.path(self.HAND, "romfs", "RSDB", AI)), seed)


GD = "GameDataList.Product.110.byml.zs"
GD_KEY = "GameData/GameDataList.Product.110.byml"


@unittest.skipIf(zstandard is None, "needs zstandard")
class MergeRowsUnderContentsTest(MergeRowsBetweenModsTest):
    """The same, both mods under contents/<title id>/ (player report 259: such a winner was never rewritten)."""
    CS = "contents/0400486024DEC000/OoT Character Select"
    HAND = "contents/0400486024DEC000/OoT_Randomizer_0123456789abcdef"


class MergeGameDataTest(unittest.TestCase):
    """Player report 206: a seed changes defaults in the game's list of saved values, the Character Select mod adds
    values and a save layout; the game read one mod's list. The winner's copy gets both."""

    CS = "OoT Character Select"
    HAND = "OoT_Randomizer_0123456789abcdef"   # (sorts after the Character Select mod: it wins)

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_gamedata_test_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.lines = []
        os.makedirs(self.mods)
        self.put(os.path.join(self.romfs, "GameData", GD), self.game_list())
        cs = self.game_list()
        cs["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 0})
        cs["MetaData"]["AllDataSaveSize"] = 108
        self.cs_raw = self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        seed = self.game_list()
        seed["Data"]["Bool"][1]["DefaultValue"] = True
        self.seed_raw = self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), seed)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def game_list():
        return {"Data": {"Bool": [{"Hash": byml.UInt(1), "DefaultValue": False},
                                  {"Hash": byml.UInt(2), "DefaultValue": False}],
                         "Int": [{"Hash": byml.UInt(3), "DefaultValue": 5}]},
                "MetaData": {"AllDataSaveSize": 100, "FormatVersion": 1, "SaveDataSize": [200, 30]}}

    @staticmethod
    def put(path, root):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        raw = zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps(root, big=True))
        with open(path, "wb") as f:
            f.write(raw)
        return raw

    def served(self, mod):
        data = mt.Codec(self.romfs).unpack(read(os.path.join(self.mods, mod, "romfs", "GameData", GD)))
        self.assertEqual(data[:2], b"BY")   # big-endian, as the game's own
        root = byml.loads(data)
        return ({(k, int(e["Hash"].v)): e["DefaultValue"] for k, es in root["Data"].items() for e in es},
                root["MetaData"]["AllDataSaveSize"])

    def merge(self):
        self.lines = []
        return mt.merge_gamedata(self.mods, self.romfs, self.lines.append)

    def test_the_winning_seed_keeps_its_defaults_and_gets_the_added_values_and_their_layout(self):
        self.merge()
        want = ({("Bool", 1): False, ("Bool", 2): True, ("Int", 3): 5, ("Int", 900): 0}, 108)
        self.assertEqual(self.served(self.HAND), want)
        self.assertEqual(read(os.path.join(self.mods, self.CS, "romfs", "GameData", GD)), self.cs_raw)
        before = read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD))
        self.merge()
        self.assertIn("already", self.lines[0])
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), before)
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), self.seed_raw)
        self.assertFalse(os.path.exists(os.path.join(self.mods, self.HAND, mt.GAMEDATA_KEEP)))

    def test_a_re_merge_stopped_after_its_stamp_leaves_undo_the_seeds_own_list(self):
        self.merge()
        served = read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD))
        cs = self.game_list()
        cs["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 1})   # (the mod's value changed)
        cs["MetaData"]["AllDataSaveSize"] = 108
        self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        with stopped_at(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)) as seen:
            self.merge()
        self.assertTrue(seen)   # (the stamp was written, the list not)
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), served)
        self.merge()   # (the next start finishes it)
        self.assertEqual(self.served(self.HAND)[0][("Int", 900)], 1)
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), self.seed_raw)

    def test_the_other_order_gives_the_same_list(self):
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.CS}\non {self.HAND}\n")   # the first row wins
        self.merge()
        self.assertEqual(self.served(self.CS),
                         ({("Bool", 1): False, ("Bool", 2): True, ("Int", 3): 5, ("Int", 900): 0}, 108))

    def test_the_size_the_merged_list_needs_is_given_for_the_size_table(self):
        t = rstb.Rstb(by_crc={rstb.Rstb.crc(GD_KEY): 3000})
        p = os.path.join(self.mods, self.HAND, "romfs", "System", "Resource", NAME)
        os.makedirs(os.path.dirname(p))
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(t.dumps()))
        self.assertGreater(self.merge()[GD_KEY], 3000)

    def adder_seed(self):
        """An OOTRR 0.9.0 seed: it adds values of its own (and grows the layout), and changes a default."""
        seed = self.game_list()
        seed["Data"]["Bool"][1]["DefaultValue"] = True
        seed["Data"]["Bool"].append({"Hash": byml.UInt(901), "DefaultValue": True})
        seed["Data"]["Bool"].append({"Hash": byml.UInt(902), "DefaultValue": False})
        seed["MetaData"]["AllDataSaveSize"] = 116
        seed["MetaData"]["SaveDataSize"] = [216, 30]
        return seed

    def test_two_mods_that_both_add_values_both_get_their_values_and_the_layout_grows_by_both(self):
        # charsel-swap-0130: the owner's 0.9.0 seed and Character Select both add values; the seed's list was served
        # whole and Character Select's picked characters had nowhere to go (a pick went back to Link).
        raw = self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), self.adder_seed())
        self.merge()
        values, size = self.served(self.HAND)
        self.assertEqual(values, {("Bool", 1): False, ("Bool", 2): True, ("Bool", 901): True, ("Bool", 902): False,
                                  ("Int", 3): 5, ("Int", 900): 0})
        self.assertEqual(size, 100 + 16 + 8)   # (the game's, + the seed's growth, + Character Select's)
        meta = byml.loads(mt.Codec(self.romfs).unpack(
            read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD))))["MetaData"]
        self.assertEqual(meta["SaveDataSize"], [216, 30])   # (only the seed grew it)
        self.assertIn("a save layout with room for all of them", self.lines[-1])
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), raw)

    def test_two_adders_in_the_other_order_give_the_same_values_and_layout(self):
        self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), self.adder_seed())
        self.merge()
        one = self.served(self.HAND)
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.CS}\non {self.HAND}\n")   # the first row wins
        self.merge()
        self.assertEqual(self.served(self.CS), one)

    def test_two_mods_that_add_the_same_value_are_said_and_nothing_is_written(self):
        seed = self.adder_seed()
        seed["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 1})
        raw = self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), seed)
        self.assertEqual(self.merge(), {})
        self.assertIn("both add the Int value", self.lines[0])
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), raw)

    def test_an_adder_that_changes_the_layouts_other_keys_is_said_and_nothing_is_written(self):
        cs = self.game_list()
        cs["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 0})
        cs["MetaData"]["FormatVersion"] = 2
        self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        raw = self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), self.adder_seed())
        self.assertEqual(self.merge(), {})
        self.assertIn("could not be merged", self.lines[0])
        self.assertIn("changed the save layout's FormatVersion", self.lines[0])

    def seed_adding(self, *rows, meta=None):
        """The seed's list (its changed default, setUp) with `rows` [(table, entry)] added and its layout grown 8 bytes
        a row (OOTRR ap/saved.rs grow_meta), or `meta` instead. Returns the raw file written."""
        seed = self.game_list()
        seed["Data"]["Bool"][1]["DefaultValue"] = True
        for kind, e in rows:
            seed["Data"][kind].append(e)
        # (the game's layout, game_list, with its AllDataSaveSize grown: d14fc2b7c gave it more keys)
        seed["MetaData"] = meta if meta is not None else dict(seed["MetaData"], AllDataSaveSize=100 + 8 * len(rows))
        return self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), seed)

    def test_two_mods_that_both_add_values_get_the_values_of_each_and_the_room_of_each(self):
        # TWO_ADDERS_NOTE: Character Select (Int 900, +8) and an OOTRR 0.9 seed (+16) were refused before.
        self.seed_adding(("Int", {"Hash": byml.UInt(901), "DefaultValue": 1}),
                         ("Bool", {"Hash": byml.UInt(950), "DefaultValue": True}))
        seed_raw = read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD))
        self.assertIn(GD_KEY, self.merge() or {GD_KEY: 0})
        want = ({("Bool", 1): False, ("Bool", 2): True, ("Bool", 950): True, ("Int", 3): 5, ("Int", 900): 0,
                 ("Int", 901): 1}, 100 + 8 + 16)
        self.assertEqual(self.served(self.HAND), want)
        self.assertIn("a save layout with room for all of them", self.lines[-1])
        self.assertEqual(read(os.path.join(self.mods, self.CS, "romfs", "GameData", GD)), self.cs_raw)
        self.merge()
        self.assertIn("already", self.lines[0])
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), seed_raw)

    def test_two_adders_in_the_other_order_give_the_same_values_and_room(self):
        self.seed_adding(("Int", {"Hash": byml.UInt(901), "DefaultValue": 1}))
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.CS}\non {self.HAND}\n")   # the first row wins
        self.merge()
        self.assertEqual(self.served(self.CS), ({("Bool", 1): False, ("Bool", 2): True, ("Int", 3): 5,
                                                 ("Int", 900): 0, ("Int", 901): 1}, 100 + 8 + 8))

    def test_each_layout_size_and_list_entry_grows_by_the_room_of_each_and_keeps_its_kind(self):
        game = self.game_list()
        game["MetaData"] = {"AllDataSaveSize": 100, "SaveDataSize": [byml.UInt(50), byml.UInt(7)],
                            "SaveDirectory": ["slot_%02d/progress.sav", "option.sav"]}
        self.put(os.path.join(self.romfs, "GameData", GD), game)
        cs = self.game_list()
        cs["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 0})
        cs["MetaData"] = {"AllDataSaveSize": 108, "SaveDataSize": [byml.UInt(58), byml.UInt(7)],
                          "SaveDirectory": ["slot_%02d/progress.sav", "option.sav"]}
        self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        self.seed_adding(("Int", {"Hash": byml.UInt(901), "DefaultValue": 1}),
                         meta={"AllDataSaveSize": 104, "SaveDataSize": [byml.UInt(54), byml.UInt(9)],
                               "SaveDirectory": ["slot_%02d/progress.sav", "option.sav"]})
        self.merge()
        data = mt.Codec(self.romfs).unpack(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)))
        meta = byml.loads(data)["MetaData"]
        self.assertEqual(meta["AllDataSaveSize"], 112)
        self.assertEqual(meta["SaveDataSize"], [byml.UInt(62), byml.UInt(9)])
        self.assertEqual(meta["SaveDirectory"], ["slot_%02d/progress.sav", "option.sav"])

    def test_an_adder_whose_values_another_adds_alike_is_merged_once(self):
        # Row 530 (was refused, PR #345's review): Character Select adds 900 (+8); the seed adds 900 alike and 901
        # (+16). Character Select adds nothing the seed does not, so the seed's layout already has its room: 116, not
        # the summed 124 (the save's sizes and offsets would not match that).
        self.seed_adding(("Int", {"Hash": byml.UInt(900), "DefaultValue": 0}),
                         ("Int", {"Hash": byml.UInt(901), "DefaultValue": 1}))
        self.merge()
        self.assertEqual(self.served(self.HAND), ({("Bool", 1): False, ("Bool", 2): True, ("Int", 3): 5,
                                                   ("Int", 900): 0, ("Int", 901): 1}, 116))
        self.assertIn(f"{self.CS} adds only values {self.HAND} adds alike: once", self.lines[-1])
        self.assertEqual(read(os.path.join(self.mods, self.CS, "romfs", "GameData", GD)), self.cs_raw)

    def test_two_adders_of_the_same_values_alike_give_one_room_in_either_order(self):
        # Row 530: the co-op pack made before Character Select came (its own Characters tab: his values) beside his
        # mod. "both add the Bool value 467009114: the save layout would get its room twice" -> his values missing.
        self.seed_adding(("Int", {"Hash": byml.UInt(900), "DefaultValue": 0}))
        self.merge()
        want = ({("Bool", 1): False, ("Bool", 2): True, ("Int", 3): 5, ("Int", 900): 0}, 108)
        self.assertEqual(self.served(self.HAND), want)
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.CS}\non {self.HAND}\n")   # the first row wins
        self.merge()
        self.assertEqual(self.served(self.CS), want)

    def test_a_third_adder_alike_beside_character_select_and_a_seed_is_merged_once(self):
        # Row 530 + 519: Character Select, a pack with his values (alike) and an OOTRR seed with its own: the seed's
        # values and his, the room of each once.
        twin = self.game_list()
        twin["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 0})
        twin["MetaData"]["AllDataSaveSize"] = 108
        self.put(os.path.join(self.mods, self.CS + " pack", "romfs", "GameData", GD), twin)
        self.seed_adding(("Bool", {"Hash": byml.UInt(950), "DefaultValue": True}))
        self.merge()
        self.assertEqual(self.served(self.HAND), ({("Bool", 1): False, ("Bool", 2): True, ("Bool", 950): True,
                                                   ("Int", 3): 5, ("Int", 900): 0}, 116))

    def test_adders_that_share_a_value_and_each_add_their_own_are_still_refused(self):
        # How much room the shared one took in each cannot be told from the layouts alone.
        cs = self.game_list()
        cs["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 0})
        cs["Data"]["Int"].append({"Hash": byml.UInt(905), "DefaultValue": 0})
        cs["MetaData"]["AllDataSaveSize"] = 116
        self.cs_raw = self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        self.seed_adding(("Int", {"Hash": byml.UInt(900), "DefaultValue": 0}),
                         ("Int", {"Hash": byml.UInt(901), "DefaultValue": 1}))
        self.assert_refused("both add the Int value 900: the save layout would get its room twice")

    def test_an_adder_alike_but_with_more_room_than_the_other_is_still_refused(self):
        self.seed_adding(("Int", {"Hash": byml.UInt(900), "DefaultValue": 0}),
                         meta=dict(self.game_list()["MetaData"], AllDataSaveSize=104))
        # (the seed grew 4 for 900, Character Select 8: neither covers the other's room)
        self.assertEqual(self.merge(), {})
        self.assertIn("room twice", self.lines[-1])

    # fix-rando-old-seed-merge-0144 (rows 1240, 1260): two seed folders on at one start.
    def two_seeds(self, first, second, keep=None, unmarked=()):
        """The setUp seed gone; `first` and `second` each add the seed's Bool 950 (+8), Character Select its Int 900;
        `keep`: the module's merge-seed.txt; `unmarked`: those without coop-seed.txt. Returns the lines said (the merge's and the one-seed line)."""
        shutil.rmtree(os.path.join(self.mods, self.HAND))
        self.raws = {}
        for mod in (first, second):
            seed = self.game_list()
            seed["Data"]["Bool"].append({"Hash": byml.UInt(950), "DefaultValue": True})
            seed["MetaData"]["AllDataSaveSize"] = 108
            self.raws[mod] = self.put(os.path.join(self.mods, mod, "romfs", "GameData", GD), seed)
            if mod in unmarked:
                continue
            with open(os.path.join(self.mods, mod, mt.SEED_FILE), "w", encoding="utf-8") as f:
                f.write("AT38ZZCL\n")
        if keep is not None:
            os.makedirs(os.path.join(self.mods, mt.CONTROL), exist_ok=True)
            with open(os.path.join(self.mods, mt.CONTROL, mt.SEED_KEEP_FILE), "w", encoding="utf-8") as f:
                f.write(keep + "\n")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.merge()
        return out.getvalue().splitlines() + self.lines

    def assert_one_seed(self, lines, kept, left, asked=False):
        self.assertFalse([ln for ln in lines if "room twice" in ln or "could not be merged" in ln], lines)
        self.assertEqual(self.served(kept), ({("Bool", 1): False, ("Bool", 2): False, ("Bool", 950): True,
                                              ("Int", 3): 5, ("Int", 900): 0}, 116))
        self.assertEqual(read(os.path.join(self.mods, left, "romfs", "GameData", GD)), self.raws[left])
        said = [ln for ln in lines if ln.startswith("Randomizer seeds:")]
        self.assertEqual(len(said), 1, lines)
        self.assertIn(f"{kept} is above {left} in the mods list", said[0])
        self.assertEqual(f"The randomizer's settings ask for {left}: switch {kept} off" in said[0], asked)

    def test_a_changed_preset_still_on_above_the_kept_seed_gets_the_merge(self):
        # Rows 1260, 2308: the old preset's folder sorts after the new one the module keeps, and is still on (its
        # switch-off not made yet): the game reads the old one's files, so they are the ones merged.
        old, new = "randomizer-AT38ZZCL-full_shuffle", "randomizer-AT38ZZCL-full_open-e0f7040b"
        self.assert_one_seed(self.two_seeds(new, old, keep=new), old, new, asked=True)

    def test_the_kept_seed_on_top_gets_the_merge(self):
        old, new = "randomizer-AT38ZZCL-full_open-e0f7040b", "randomizer-AT38ZZCL-full_shuffle"
        self.assert_one_seed(self.two_seeds(old, new, keep=new), new, old)

    def test_two_seeds_without_the_modules_word_keep_the_first_row(self):
        old, new = "randomizer-AT38ZZCL-full_shuffle", "randomizer-AT38ZZCL-full_open-e0f7040b"
        lines = self.two_seeds(new, old)
        self.assert_one_seed(lines, old, new)
        self.assertIn("Switch the others off", [ln for ln in lines if ln.startswith("Randomizer seeds:")][0])

    def test_a_hand_put_seed_above_a_built_one_gets_the_merge_neither_is_deleted(self):
        # Row 1240: "Randomizer" (put in by hand, first row: it wins) beside the kit-built seed the module keeps.
        built = "randomizer-AT4RP85L-open-4e21a872"
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non Randomizer\non {built}\non {self.CS}\n")   # the first row wins
        self.assert_one_seed(self.two_seeds(built, "Randomizer", keep=built), "Randomizer", built, asked=True)
        self.assertTrue(os.path.isdir(os.path.join(self.mods, built)))

    def test_ootrrs_own_output_folder_beside_a_built_seed_is_one_seed(self):
        # Report 2350 (v0.15.1): OOTRR-<seed> put in by hand, without coop-seed.txt, over the kit-built seed and
        # Character Select: both seeds add the same values, so the merge was refused and his values were missing.
        hand, built = "OOTRR-abcdefgh2345", "randomizer-AT4RP85L-s88e2e9f9"
        for top, low in ((hand, built), (built, hand)):
            with self.subTest(top=top):
                self.tearDown()
                self.setUp()
                with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
                    f.write(f"coop-mods 1\non {top}\non {low}\non {self.CS}\n")   # the first row wins
                self.assert_one_seed(self.two_seeds(low, top, keep=built, unmarked=(hand,)), top, low,
                                     asked=top == hand)

    def test_ootrrs_own_output_folder_of_another_seed_is_not_a_second_adder(self):
        # Report 2350 as it was: two different seeds, a value both add and one each of its own ("both add the Bool
        # value ...: the save layout would get its room twice").
        hand, built = "OOTRR-abcdefgh2345", "randomizer-AT4RP85L-s88e2e9f9"
        own = {hand: 960, built: 961}
        for top, low in ((hand, built), (built, hand)):
            with self.subTest(top=top):
                self.tearDown()
                self.setUp()
                shutil.rmtree(os.path.join(self.mods, self.HAND))
                with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
                    f.write(f"coop-mods 1\non {top}\non {low}\non {self.CS}\n")   # the first row wins
                for mod in (hand, built):
                    seed = self.game_list()
                    for h in (950, own[mod]):
                        seed["Data"]["Bool"].append({"Hash": byml.UInt(h), "DefaultValue": True})
                    seed["MetaData"]["AllDataSaveSize"] = 116
                    self.put(os.path.join(self.mods, mod, "romfs", "GameData", GD), seed)
                self.merge()
                self.assertFalse([ln for ln in self.lines if "could not be merged" in ln], self.lines)
                self.assertEqual(self.served(top), (
                    {("Bool", 1): False, ("Bool", 2): False, ("Bool", 950): True, ("Bool", own[top]): True,
                     ("Int", 3): 5, ("Int", 900): 0}, 124))

    def test_only_seed_names_are_seeds(self):
        # review-0144-al: a mod merely named like the randomizer is not a seed (two of them: one was left out)
        for name in ("Randomizer", "randomizer-AT38ZZCL-open", "OoT_Randomizer_0123456789abcdef", "zz_OOTRR-CUSTOM",
                     "zz_OOTRR-test", "OOTRR-abcdefgh2345", "ootrr-x",
                     "contents/0400486024DEC000/OOTRR-abcdefgh2345"):
            self.assertTrue(mt.is_seed(name, os.path.join(self.mods, "none")), name)
        for name in ("Randomizer Tracker", "randomizerHud", "OOTRR Fonts", "OOTRR", "OOTRR-", "My OOTRR-x", mt.CONTROL, mt.CONTROL + "/x"):
            self.assertFalse(mt.is_seed(name, os.path.join(self.mods, "none")), name)

    def assert_refused(self, why):
        raw = read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD))
        self.assertEqual(self.merge(), {})
        self.assertIn("could not be merged", self.lines[-1])
        self.assertIn(why, self.lines[-1])
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), raw)
        self.assertEqual(read(os.path.join(self.mods, self.CS, "romfs", "GameData", GD)), self.cs_raw)

    def test_one_value_both_add_each_its_own_way_is_refused_and_nothing_is_written(self):
        self.seed_adding(("Int", {"Hash": byml.UInt(900), "DefaultValue": 7}))
        self.assert_refused("both add the Int value 900, each its own")

    def test_a_hash_one_mod_adds_in_another_table_is_refused(self):
        self.seed_adding(("Bool", {"Hash": byml.UInt(900), "DefaultValue": True}))
        self.assert_refused("adds the Int value 900, a hash Bool has already")

    def test_a_layout_with_another_field_changed_is_refused(self):
        self.seed_adding(("Int", {"Hash": byml.UInt(901), "DefaultValue": 1}),
                         meta={"AllDataSaveSize": 108, "FormatVersion": 2})
        self.assert_refused("MetaData has other fields than the game's")

    def test_a_layout_made_smaller_is_refused(self):
        self.seed_adding(("Int", {"Hash": byml.UInt(901), "DefaultValue": 1}), meta=dict(self.game_list()["MetaData"], AllDataSaveSize=96))
        self.assert_refused("smaller than the game's")

    def test_a_second_adder_that_took_a_game_value_out_is_refused(self):
        seed = self.game_list()
        del seed["Data"]["Bool"][0]
        seed["Data"]["Int"].append({"Hash": byml.UInt(901), "DefaultValue": 1})
        seed["MetaData"]["AllDataSaveSize"] = 108
        self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), seed)
        self.assert_refused("of the game's saved values out of its list")

    def test_the_other_mod_off_gone_or_moved_up_gives_the_winner_its_own_list_back(self):
        seed_file = os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)
        cs_file = os.path.join(self.mods, self.CS, "romfs", "GameData", GD)

        def write_list(text):
            with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
                f.write("coop-mods 1\n" + text)
        self.merge()
        self.assertNotEqual(read(seed_file), self.seed_raw)
        write_list(f"on {self.HAND}\noff {self.CS}\n")   # switched off in the Mods tab
        self.merge()
        self.assertEqual(read(seed_file), self.seed_raw)
        self.assertFalse(os.path.exists(os.path.join(self.mods, self.HAND, mt.GAMEDATA_KEEP)))
        write_list(f"on {self.HAND}\non {self.CS}\n")
        self.merge()
        self.assertNotEqual(read(seed_file), self.seed_raw)
        write_list(f"on {self.CS}\non {self.HAND}\n")    # moved over the seed: the mod wins now
        self.merge()
        self.assertEqual(read(seed_file), self.seed_raw)
        self.assertEqual(self.served(self.CS)[0][("Bool", 2)], True)   # the seed's default, from its own list
        shutil.rmtree(os.path.join(self.mods, self.HAND))               # the seed taken out
        self.merge()
        self.assertEqual(read(cs_file), self.cs_raw)

    def test_a_value_the_adding_mod_took_out_is_said_not_a_stop(self):
        cs = self.game_list()
        del cs["Data"]["Bool"][1]   # (the value the seed changes)
        cs["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 0})
        self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        self.assertEqual(self.merge(), {})
        self.assertIn("could not be merged", self.lines[-1])
        self.assertIn("has no Bool value", self.lines[-1])
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), self.seed_raw)

    def test_without_the_games_own_list_nothing_is_written(self):
        os.remove(os.path.join(self.romfs, "GameData", GD))
        self.merge()
        self.assertIn("Not merged without the game's own copy", self.lines[0])
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD)), self.seed_raw)



@unittest.skipIf(zstandard is None, "needs zstandard")
class CharselValuesTest(unittest.TestCase):
    """Row 519 (3.5): the merge writes coop-charsel-values.txt beside the mods: one line per inline saved value the
    Character Select mod adds to the game's list, for the module's co-op own values."""

    CS = MergeGameDataTest.CS
    HAND = MergeGameDataTest.HAND
    game_list = staticmethod(MergeGameDataTest.game_list)
    put = staticmethod(MergeGameDataTest.put)

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="charsel_values_test_")
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.lines = []
        os.makedirs(self.mods)
        self.put(os.path.join(self.romfs, "GameData", GD), self.game_list())
        seed = self.game_list()
        seed["Data"]["Bool"][1]["DefaultValue"] = True
        self.put(os.path.join(self.mods, self.HAND, "romfs", "GameData", GD), seed)
        cs = self.game_list()
        cs["Data"]["Int"].append({"Hash": byml.UInt(900), "DefaultValue": 0})
        cs["Data"]["Bool"].append({"Hash": byml.UInt(0xd6b580ea), "DefaultValue": False})
        cs["Data"]["String64"] = [{"Hash": byml.UInt(77), "DefaultValue": "x"}]   # (not inline: left out)
        cs["MetaData"]["AllDataSaveSize"] = 124
        self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        layout = os.path.join(self.mods, self.CS, "romfs", *mt.pause_menu.COMMON_ARCHIVE.split("/"))
        os.makedirs(os.path.dirname(layout), exist_ok=True)
        with open(layout, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(
                sarc.write({mt.SNAIL_LAYOUT: b"his customize screen"}, data_align=16)))
        self.values = os.path.join(self.mods, mt.CHARSEL_VALUES)

    def merge(self):
        self.lines = []
        return mt.merge_gamedata(self.mods, self.romfs, self.lines.append)

    def test_the_merge_writes_his_added_inline_values(self):
        self.merge()
        self.assertEqual(read(self.values).decode("utf-8"), "coop-charsel-values 1\n0xd6b580ea Bool\n0x384 Int\n")
        self.assertTrue(any("each player's own" in line for line in self.lines))
        self.merge()   # (again, the winner's list now merged: his own copy is read, the same file)
        self.assertEqual(read(self.values).decode("utf-8"), "coop-charsel-values 1\n0xd6b580ea Bool\n0x384 Int\n")

    def test_alone_without_a_seed_it_is_written_too(self):
        shutil.rmtree(os.path.join(self.mods, self.HAND))
        self.merge()
        self.assertTrue(read(self.values).decode("utf-8").startswith("coop-charsel-values 1\n0xd6b580ea Bool\n0x384 Int\n"))

    def test_the_same_two_lists_are_read_once(self):
        # (speed-game-boot-0144: a later start with the same lists takes the kept answer; a changed list is read again)
        self.merge()
        self.assertTrue(os.path.isfile(os.path.join(self.mods, mt.CHARSEL_MEMO)))
        os.remove(self.values)
        with mock.patch.object(mt, "charsel_added_values", side_effect=AssertionError("read again")):
            self.merge()
        self.assertEqual(read(self.values).decode("utf-8"), "coop-charsel-values 1\n0xd6b580ea Bool\n0x384 Int\n")
        cs = self.game_list()
        cs["Data"]["Int"].append({"Hash": byml.UInt(901), "DefaultValue": 0})
        cs["MetaData"]["AllDataSaveSize"] = 116
        self.put(os.path.join(self.mods, self.CS, "romfs", "GameData", GD), cs)
        self.merge()
        self.assertEqual(read(self.values).decode("utf-8"), "coop-charsel-values 1\n0x385 Int\n")
        with open(os.path.join(self.mods, mt.CHARSEL_MEMO), "wb") as f:
            f.write(b"\xff broken")
        os.remove(self.values)
        self.merge()   # (a broken memo: read again, no error)
        self.assertEqual(read(self.values).decode("utf-8"), "coop-charsel-values 1\n0x385 Int\n")

    def test_a_memo_of_another_release_is_not_used(self):
        # (the memo names this file's hash: a release that reads the lists otherwise reads them again once)
        self.merge()
        os.remove(self.values)
        with mock.patch.object(mt, "_charsel_memo_tool", "0123456789abcdef"), \
                mock.patch.object(mt, "charsel_added_values", return_value=[(0x999, "Int")]) as read_again:
            self.merge()
        self.assertEqual(read_again.call_count, 1)
        self.assertEqual(read(self.values).decode("utf-8"), "coop-charsel-values 1\n0x999 Int\n")

    def test_no_file_when_character_select_is_off(self):
        self.merge()
        self.assertTrue(os.path.isfile(self.values))
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {self.HAND}\noff {self.CS}\n")
        self.merge()
        self.assertFalse(os.path.exists(self.values))

@unittest.skipIf(zstandard is None, "no zstandard package")
class OneTimeKeysTest(unittest.TestCase):
    """Row 219 (#84): a seed's shuffled pots dropped their item again in every other game, and a freestanding item
    taken before a save + reload was there again for another player: the one-time keys were only learned from what a
    game saw loaded. The kit's start lists them from the game as served."""

    SEED = "OoT_Randomizer_0123456789abcdef"
    # Hash: (actor in the game's Banc, the game's row (ResetTypeValue, ExtraByte) or None)
    GAME = {0x10: ("Obj_Heart_Piece", (24, None)),        # a heart piece: one-time pickup
            0x11: ("Obj_Rupee_Green", (88, 4)),           # a rupee the game resets: not one-time
            0x12: ("Obj_TBox_A_01", (24, None)),          # a chest: shared by its own list (CoopChests)
            0x13: ("Obj_Pot_A_01", (88, 2)),              # a pot: a holder once a seed keeps it
            0x14: ("Enemy_FlyingPot_IceCavern", (280, None)),
            0x15: ("Shop_Bottle", (25, None)),            # a shop row kept by a seed: no holder
            0x16: ("Enemy_Skulltula_Gold", (24, None)),
            0x17: ("Obj_DekuNut", (24, None)),
            0x18: ("Obj_GerudoValley_Heart_Piece", (24, 3)),   # an ExtraByte: not saved once
            0x19: ("Obj_Heart_Container_Boss", (24, None))}     # a boss's heart container (rows 514/515)

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="one_time_keys_test_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.lines = []
        os.makedirs(self.mods)
        self.put(os.path.join(self.romfs, "GameData", GD), self.rows({}))
        half = list(self.GAME.items())
        for name, part in (("HyruleField_Static", half[:5]), ("IceCavern_Dynamic", half[5:])):
            self.put(os.path.join(self.romfs, "Banc", name.split("_")[0], name + ".bcett.byml.zs"),
                     {"Actors": [{"Gyaml": g, "Hash": byml.UInt64(h)} for h, (g, _) in part]})

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def rows(self, kept):
        """The game's 64-bit-key rows, each of `kept` saved once (as OOTRR pots.rs one_time)."""
        out = []
        for h, (_, row) in self.GAME.items():
            reset, extra = (24, None) if h in kept else row
            r = {"Hash": byml.UInt64(h), "ResetTypeValue": reset}
            if extra is not None:
                r["ExtraByte"] = extra
            out.append(r)
        return {"Data": {"Bool64bitKey": out, "Bool": [{"Hash": byml.UInt(1), "DefaultValue": False}]}}

    put = staticmethod(MergeGameDataTest.put)

    def run_it(self, romfs=None):
        self.lines = []
        return mt.one_time_keys(self.mods, self.romfs if romfs is None else romfs, self.lines.append)

    def listed(self):
        text = read(os.path.join(self.mods, mt.ONE_TIME_FILE)).decode("utf-8").split("\n")
        self.assertEqual(text[0], "coop-one-time-keys 5")
        return (text[2], [int(l[7:], 16) for l in text if l.startswith("pickup ")],
                [int(l[7:], 16) for l in text if l.startswith("holder ")])

    def test_the_games_own_placed_pickups_that_stay_taken(self):
        self.assertEqual(self.run_it(), 0)
        self.assertEqual(self.listed(), ("served - -", [0x10, 0x16, 0x17, 0x19], []))

    def test_base_and_update_lists_the_newest_one(self):
        """fix-one-time-list-missing-0144 (rows 1317-1356): a .nup with the base game and an update (or a dump of both)
        keeps the base's GameDataList.Product.100 beside the update's: the list is the update's, never none."""
        older = {"Data": {"Bool64bitKey": [], "Bool": []}}
        self.put(os.path.join(self.romfs, "GameData", "GameDataList.Product.100.byml.zs"), older)
        self.assertEqual(self.run_it(), 0)
        self.assertEqual(self.listed(), ("served - -", [0x10, 0x16, 0x17, 0x19], []))
        self.assertIn(f"The game's list: {GD} (GameDataList.Product.100.byml.zs beside it", self.lines[0])
        self.assertEqual(mt.game_saved_list(["GameDataList.Product.111.byml.zs", "GameDataList.Product.99.byml.zs",
                                             "GameDataList.Product.110.byml.zs"]), "GameDataList.Product.111.byml.zs")
        self.assertEqual(mt.game_saved_list(["GameDataList.byml.zs"]), "GameDataList.byml.zs")
        self.assertIsNone(mt.game_saved_list([]))

    def test_not_listed_says_which_game_file_is_missing(self):
        shutil.rmtree(os.path.join(self.romfs, "Banc"))
        self.assertEqual(self.run_it(), 0)
        self.assertEqual(self.lines, [f"One-time pickups: not listed: no Banc folder in the game's files ({self.romfs}): "
                                      "each is shared once seen in a game, as before."])
        shutil.rmtree(os.path.join(self.romfs, "GameData"))
        self.run_it()
        self.assertIn("not listed: no GameData/GameDataList in the game's files", self.lines[0])
        self.run_it(romfs="")
        self.assertIn("not listed: the game's own files were not read (--romfs)", self.lines[0])
        self.assertFalse(os.path.exists(os.path.join(self.mods, mt.ONE_TIME_FILE)))

    def test_heart_pieces_and_containers_are_named_for_the_heart_check(self):
        """Rows 514/515: the host's save check counts the taken heart pieces and containers from these lines."""
        self.assertEqual(self.run_it(), 0)
        text = read(os.path.join(self.mods, mt.ONE_TIME_FILE)).decode("utf-8").split("\n")
        self.assertEqual([l for l in text if l.startswith("heart ")],
                         ["heart 0000000000000019 container", "heart 0000000000000010 piece"])
        self.assertIn("1 heart pieces (0 in chests, 0 rewards), 1 heart containers; 0 heart map anchors", self.lines[0])
        # A list an older kit wrote (head 2 or 3: no heart lines, no chest/reward lines) is written again.
        for old in ("coop-one-time-keys 2", "coop-one-time-keys 3", "coop-one-time-keys 4"):
            with open(os.path.join(self.mods, mt.ONE_TIME_FILE), "w", encoding="utf-8", newline="\n") as f:
                f.write("\n".join([old] + text[1:]))
            self.run_it()
            self.assertNotIn("listed already", self.lines[0])
            self.assertEqual(read(os.path.join(self.mods, mt.ONE_TIME_FILE)).decode("utf-8").split("\n")[0],
                             "coop-one-time-keys 5")

    def test_heart_map_anchors_name_chest_and_reward_pieces(self):
        """Design-fix-heart-restore phase 2: the game's heart piece map anchors (HeartPieceAnchor) give every piece:
        a reward's Bool, a chest's opened Bool (the GameData Struct 0xce0c4dfe, issue 87), or the placed piece; one
        anchor is one piece, also when a Child and an Adult file both have it."""
        reward, chest_open = "MiniGame_Fishing_GetHeartPiece", 0x689cebe8
        data = self.rows({})
        data["Data"]["Bool"].append({"Hash": byml.UInt(mt.autogen_flags.murmur3(reward)), "DefaultValue": False})
        data["Data"]["Struct"] = [{"Hash": byml.UInt(mt.CHEST_OPENED), "DefaultValue": [
            {"Hash": byml.UInt(mt.autogen_flags.murmur3(str(0x12))), "Value": byml.UInt(chest_open)}]}]
        self.put(os.path.join(self.romfs, "GameData", GD), data)

        def anchor(h, path=None, to=()):
            a = {"Gyaml": mt.HEART_ANCHOR, "Hash": byml.UInt64(h),
                 "Links": [{"Dst": byml.UInt64(d), "Gyaml": "Reference", "Name": "Reference", "Src": byml.UInt64(h)}
                           for d in to]}
            if path:
                a["Dynamic"] = {mt.HEART_ANCHOR_FLAG: path, "MapIconHeartPieceAnchorType": 2}
            return a
        for age in ("Child", "Adult"):   # (the same anchors in both ages' files: counted once)
            self.put(os.path.join(self.romfs, "Banc", "Market", f"Market_{age}_Static.bcett.byml.zs"),
                     {"Actors": [anchor(0x30, reward), anchor(0x31, to=(0x12,)), anchor(0x32, to=(0x77, 0x10)),
                                 anchor(0x33, "NoSuchFlag_IsGetHeartPiece"), anchor(0x34, to=(0x11,))]})
        self.assertEqual(self.run_it(), 0)
        text = read(os.path.join(self.mods, mt.ONE_TIME_FILE)).decode("utf-8").split("\n")
        self.assertEqual([l for l in text if l.startswith("heart ")],
                         [f"heart {chest_open:08x} chest", "heart 0000000000000019 container",
                          "heart 0000000000000010 piece", f"heart {mt.autogen_flags.murmur3(reward):08x} reward"])
        # 0x33: its Bool is not in the list; 0x34: it Links a rupee the game resets (no piece, no chest).
        self.assertIn("3 heart pieces (1 in chests, 1 rewards), 1 heart containers; 2 heart map anchors not matched",
                      self.lines[0])

    def test_heart_kind(self):
        self.assertEqual(mt.heart_kind("Obj_Heart_Piece"), "piece")
        self.assertEqual(mt.heart_kind("Obj_Heart_Piece_Digging_Hole"), "piece")
        self.assertEqual(mt.heart_kind("Obj_GerudoValley_Heart_Piece"), "piece")
        self.assertEqual(mt.heart_kind("Obj_Heart_Container"), "container")
        self.assertIsNone(mt.heart_kind("Obj_Heart"))
        self.assertIsNone(mt.heart_kind("Obj_Heart_InWater"))

    def test_a_seeds_kept_pots_are_holders_and_its_swapped_pickups_keep_their_key(self):
        seed = os.path.join(self.mods, self.SEED, "romfs")
        raw = self.put(os.path.join(seed, "GameData", GD), self.rows({0x13, 0x14, 0x15}))
        # The seed swaps the heart piece for another item (its own Banc): the placement's Hash stays.
        self.put(os.path.join(seed, "Banc", "HyruleField", "HyruleField_Static.bcett.byml.zs"),
                 {"Actors": [{"Gyaml": "Obj_Hookshot", "Hash": byml.UInt64(0x10)}]})
        self.run_it()
        self.assertEqual(self.listed(), (f"served {self.SEED}/romfs/GameData/{GD} {mt.fnv64_bytes(raw)}",
                                         [0x10, 0x16, 0x17, 0x19], [0x13, 0x14]))
        self.assertIn("2 one-time holders", self.lines[0])
        before = read(os.path.join(self.mods, mt.ONE_TIME_FILE))
        self.run_it()
        self.assertIn("listed already", self.lines[0])
        self.assertEqual(read(os.path.join(self.mods, mt.ONE_TIME_FILE)), before)
        # Another seed (its pots no longer kept): listed again, without holders.
        self.put(os.path.join(seed, "GameData", GD), self.rows(set()))
        self.run_it()
        self.assertEqual(self.listed()[1:], ([0x10, 0x16, 0x17, 0x19], []))
        mt.undo(self.mods, say=self.lines.append)
        self.assertFalse(os.path.exists(os.path.join(self.mods, mt.ONE_TIME_FILE)))

    def twin_lines(self):
        text = read(os.path.join(self.mods, mt.ONE_TIME_FILE)).decode("utf-8").split("\n")
        return ([int(l[5:], 16) for l in text if l.startswith("twin ")],
                [int(l[5:], 16) for l in text if l.startswith("flag ")])

    def test_the_gold_twin_formulas_of_ootrr(self):
        # Murmur3 x86 32 as OOTRR game/src/murmur.rs known_vectors; the flag name of h = 255 is
        # "RandoBrk.00000000000000ff" (twin.rs:238). The pick hash itself was matched against a real OOTRR 0.9.0
        # full_open seed (587 of its new saved-once rows; reports/fix-471.md), pinned here.
        self.assertEqual(mt.autogen_flags.murmur3(b"test", 0), 0xBA6BD213)
        self.assertEqual(mt.autogen_flags.murmur3(b"", 1), 0x514E28B7)
        self.assertEqual(mt.twin_flag_hash(255), mt.autogen_flags.murmur3("RandoBrk.00000000000000ff", 0))
        self.assertEqual(mt.twin_pick_hash(255), 0xB2D67103252C6C96)

    def test_an_ootrr_090_seeds_gold_twins_give_once(self):
        """Row 471: OOTRR 0.9.0 makes a shuffled pot a gold twin: its pickup on a new Hash saved once and the spot's
        RandoBrk.* Bool, both only in the seed's list. The child (0x13) and adult (0x20) copies share the flag
        named after the smallest Hash."""
        actors = [{"Gyaml": g, "Hash": byml.UInt64(h)} for h, (g, _) in list(self.GAME.items())[:5]]
        actors.append({"Gyaml": "Obj_Pot_A_02", "Hash": byml.UInt64(0x20)})
        self.put(os.path.join(self.romfs, "Banc", "HyruleField", "HyruleField_Static.bcett.byml.zs"),
                 {"Actors": actors})
        p13, p20 = mt.twin_pick_hash(0x13), mt.twin_pick_hash(0x20)
        served = self.rows(set())
        served["Data"]["Bool64bitKey"] += [{"Hash": byml.UInt64(h), "ResetTypeValue": 24} for h in (p13, p20, 0x99)]
        f13 = mt.twin_flag_hash(0x13)
        served["Data"]["Bool"] += [{"Hash": byml.UInt(f13), "DefaultValue": False},
                                   {"Hash": byml.UInt(mt.twin_flag_hash(0x99)), "DefaultValue": False}]
        seed = os.path.join(self.mods, self.SEED, "romfs")
        # An older kit's list of the same game and seed (head 1): written again with the twin lines.
        raw = self.put(os.path.join(seed, "GameData", GD), served)
        game_raw = read(os.path.join(self.romfs, "GameData", GD))
        with open(os.path.join(self.mods, mt.ONE_TIME_FILE), "w", encoding="utf-8") as f:
            f.write(f"coop-one-time-keys 1\ngame {mt.fnv64_bytes(game_raw)}\n"
                    f"served {self.SEED}/romfs/GameData/{GD} {mt.fnv64_bytes(raw)}\n")
        self.assertEqual(self.run_it(), 0)
        self.assertNotIn("listed already", self.lines[0])
        self.assertEqual(self.twin_lines(), (sorted([p13, p20]), [f13]))
        self.assertEqual(self.listed()[1:], ([0x10, 0x16, 0x17, 0x19], []))   # (no pick is a pickup or a holder)
        self.assertIn("2 gold-twin pickups, 1 gold-twin flags", self.lines[0])
        self.assertIn("1 new saved-once rows", self.lines[0])   # 0x99: neither a pick nor a placement
        # The game's own list: no twin lines.
        mt.undo(self.mods, say=self.lines.append)
        os.remove(os.path.join(seed, "GameData", GD))
        self.run_it()
        self.assertEqual(self.twin_lines(), ([], []))

    def chest_lines(self):
        text = read(os.path.join(self.mods, mt.ONE_TIME_FILE)).decode("utf-8").split("\n")
        return [l for l in text if l.startswith("chest ")]

    def test_every_chest_a_seed_can_fill_is_shared(self):
        """A seed makes a chest of a trap chest and of a boss's heart container, and gives it an unused saved Bool of
        its own pick, so CoopChests::OpenedFlags cannot have it: the opened flag was shared by no list, and each
        player took the item there. Every location of a seed (seed_chests.txt) must be in OpenedFlags or be
        listed here from the seed's own opened table; only the Treasure Chest Game's are left to each player."""
        here = os.path.dirname(os.path.abspath(__file__))
        spots = {}
        for l in read(os.path.join(here, "seed_chests.txt")).decode("utf-8").splitlines():
            if l and not l.startswith("#"):
                kind, h, name = l.split(" ", 2)
                spots[int(h, 16)] = (kind, name)
        src = read(os.path.join(here, "..", "..", "..", "lichii", "hook", "coop_chests.cpp")).decode("utf-8")
        own = {int(h, 16): int(f, 16) for f, h in re.findall(r"\{0x([0-9a-f]{8}), 0x([0-9a-f]{16}), ", src)}
        self.assertEqual(len(own), 194)
        made = sorted(h for h, (kind, _) in spots.items() if kind == "made")
        game = [h for h, (kind, _) in spots.items() if kind == "game"]
        self.assertEqual((len(spots), len(made), len(game)), (204, 14, 11))
        murmur = mt.autogen_flags.murmur3

        def opened(flags):
            return [{"Hash": byml.UInt(mt.CHEST_OPENED), "DefaultValue": [
                {"Hash": byml.UInt(murmur(str(h))), "Value": byml.UInt(f)} for h, f in flags.items()]}]
        # The game's table: its own chests and the Treasure Chest Game's. The seed's: + one Bool for each made chest.
        table = {**own, **{h: 0x100 + i for i, h in enumerate(game)}}
        spare = {h: 0x200 + i for i, h in enumerate(made)}
        self.put(os.path.join(self.romfs, "Banc", "HyruleField", "HyruleField_Static.bcett.byml.zs"), {"Actors": [
            {"Gyaml": "Obj_TBox_A_04", "Hash": byml.UInt64(h)} for h in spots]})
        base, served = self.rows(set()), self.rows(set())
        base["Data"]["Struct"] = opened(table)
        served["Data"]["Struct"] = opened({**table, **spare, 0xdead: 0x300})   # 0xdead: no placement of the game
        self.put(os.path.join(self.romfs, "GameData", GD), base)
        self.assertEqual(self.run_it(), 0)
        self.assertEqual(self.chest_lines(), [])   # (no seed: nothing more is shared)
        seed_list = os.path.join(self.mods, self.SEED, "romfs", "GameData", GD)
        self.put(seed_list, served)
        self.assertEqual(self.run_it(), 0)
        listed = {int(l.split(" ")[2], 16): int(l.split(" ")[1], 16) for l in self.chest_lines()}
        self.assertEqual(listed, spare)
        gaps = [name for h, (kind, name) in spots.items() if kind != "game" and h not in own and h not in listed]
        self.assertEqual(gaps, [])
        self.assertIn("14 chests the seed made listed, 1 not matched", self.lines[0])
        # A seed that leaves the trap chests and boss hearts alone adds none.
        self.put(seed_list, base)
        self.run_it()
        self.assertEqual(self.chest_lines(), [])

    def test_a_seed_that_is_off_is_not_served(self):
        self.put(os.path.join(self.mods, self.SEED, "romfs", "GameData", GD), self.rows({0x13}))
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8") as f:
            f.write(f"coop-mods 1\noff {self.SEED}\n")
        self.run_it()
        self.assertEqual(self.listed(), ("served - -", [0x10, 0x16, 0x17, 0x19], []))

    def test_without_the_games_files_an_old_list_goes(self):
        self.run_it()
        self.assertEqual(self.run_it(romfs=""), 0)
        self.assertIn("not listed", self.lines[0])
        self.assertFalse(os.path.exists(os.path.join(self.mods, mt.ONE_TIME_FILE)))

    def test_a_broken_list_writes_nothing(self):
        self.run_it()
        with open(os.path.join(self.romfs, "GameData", GD), "wb") as f:
            f.write(b"not a list")
        self.assertEqual(self.run_it(), 1)
        self.assertIn("not listed", self.lines[0])
        self.assertFalse(os.path.exists(os.path.join(self.mods, mt.ONE_TIME_FILE)))


def menu_sequence(root="old", more=(), links=(), modules=()):
    """A small menu sequence file of our own: the nodes "old" and "items" (a page), `more` new ones, `links` [(from, to)]
    by a "Prev" transition, `modules` more modules used; the menu starts at `root`."""
    from puppet_pack import ainb
    s = ainb.Sequence()
    s.version, s.pool, s.name = 0x408, b"\0", "TestMenu"
    s.header = {a: 0 for a in (0x14, 0x18, 0x1C, 0x44, 0x54, 0x58, 0x60, 0x64)}
    s.fixed = {h: bytes(4) for h in ainb._FIXED}

    def guid(name):
        return name.encode()[:16].ljust(16, b"_")
    s.nodes = {}
    for name in ("old", "items", *more):
        s.nodes[guid(name)] = {
            "kind": 1, "more": 0, "flags": 0, "name": name, "hash": 0, "zero": 0, "extra": (0,) * 5,
            "immediates": [[] for _ in range(6)], "inputs": [[] for _ in range(6)],
            "outputs": [[] for _ in range(6)], "links": [[] for _ in range(ainb.PLUGS)]}
    for a, b in links:
        s.nodes[guid(a)]["links"][ainb.TRANSITION].append((guid(b), (0x80000000, "Prev"), ()))
    s.commands = [("Root", guid("cmd"), guid(root), -1)]
    s.modules = [(m, "Sequence", 1) for m in ("Items.module.ainb", *modules)]
    return ainb.write_sequence(s)


class MergeMembersTest(unittest.TestCase):
    """merge_members: the pack's menu archives into another mod's copy that wins them (the Character Select mod ships
    Mals/USen and the Common layout archive too; the game read the mod's whole file and the co-op menus lost theirs)."""

    MOD = "OoT Character Select"   # (not in coop-mods.list: by name, after contents/...: it wins)

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_tables_members_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.pack = os.path.join(self.mods, *PACK.split("/"))
        self.mod = os.path.join(self.mods, self.MOD)
        self.game = {"A.msbt": b"game A", "Hdr.msbt": b"game header", "X.msbt": b"game X"}
        self.put(os.path.join(self.romfs, *MALS.split("/")), self.archive(self.game))
        self.put(os.path.join(self.pack, "romfs", *MALS.split("/")), self.archive(
            dict(self.game, **{"A.msbt": b"pack A", "Hdr.msbt": b"pack header", "Coop.msbt": b"pack only"})))
        self.put(os.path.join(self.pack, "coop_puppet.json"), b'{"pause_menu": ["%s"]}' % MALS.encode())
        self.mod_raw = self.archive(dict(self.game, **{"Hdr.msbt": b"mod header", "Char.msbt": b"mod only"}))
        self.put(os.path.join(self.mod, "romfs", *MALS.split("/")), self.mod_raw)
        raw = zstandard.ZstdCompressor(write_content_size=True).compress(
            rstb.Rstb(by_crc={rstb.Rstb.crc(MALS[:-3]): 5000}).dumps())
        self.put(os.path.join(self.pack, "romfs", "System", "Resource", NAME), raw)
        self.lines = []

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    @staticmethod
    def archive(members):
        return zstandard.ZstdCompressor(write_content_size=True).compress(sarc.write(members, data_align=16))

    def served(self):
        raw = read(os.path.join(self.mod, "romfs", *MALS.split("/")))
        return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))

    def merge(self, romfs=None):
        self.lines = []
        return mt.merge_members(self.mods, self.romfs if romfs is None else romfs, self.lines.append)

    def test_the_winners_copy_gets_the_packs_members_and_keeps_its_own(self):
        failed, fit = self.merge()
        self.assertEqual(failed, 0)
        got = self.served()
        self.assertEqual(got["A.msbt"], b"pack A")         # the pack changed it, the mod did not
        self.assertEqual(got["Coop.msbt"], b"pack only")   # the pack's own
        self.assertEqual(got["Char.msbt"], b"mod only")    # the mod's own
        self.assertEqual(got["Hdr.msbt"], b"mod header")   # both changed it: the mod's stays, and is named
        self.assertEqual(got["X.msbt"], b"game X")
        self.assertIn("Both changed Hdr.msbt", self.lines[0])
        self.assertGreaterEqual(fit[MALS[:-3]], 5000)    # the merged file's size for the table the game reads
        self.assertEqual(read(os.path.join(self.mod, mt.MEMBERS_KEEP, *MALS.split("/"))), self.mod_raw)
        self.merge()                                     # the next start: nothing new
        self.assertIn("already", self.lines[0])
        self.assertEqual(self.served()["A.msbt"], b"pack A")
        mt.undo(self.mods, say=self.lines.append)        # --undo: the mod's own archive back
        self.assertEqual(read(os.path.join(self.mod, "romfs", *MALS.split("/"))), self.mod_raw)
        self.assertFalse(os.path.isdir(os.path.join(self.mod, mt.MEMBERS_KEEP)))

    # fix-merge-damaged-zs-0144 (row 1832): a damaged zstd frame names its file; our own kept copy is taken again.
    @staticmethod
    def damaged(raw):
        return raw[:len(raw) // 2]

    def test_a_damaged_kept_copy_is_taken_again_from_the_merged_file_and_said(self):
        self.merge()
        kept = os.path.join(self.mod, mt.MEMBERS_KEEP, *MALS.split("/"))
        merged = read(os.path.join(self.mod, "romfs", *MALS.split("/")))
        self.put(kept, self.damaged(read(kept)))
        # the pack changes (a new kit): merged again from the kept copy
        self.put(os.path.join(self.pack, "romfs", *MALS.split("/")), self.archive(
            dict(self.game, **{"A.msbt": b"pack A", "Hdr.msbt": b"pack header", "Coop.msbt": b"pack only",
                               "New.msbt": b"pack new"})))
        failed, _ = self.merge()
        self.assertEqual(failed, 0, self.lines)
        said = [l for l in self.lines if "damaged on this PC" in l]
        self.assertEqual(len(said), 1, self.lines)
        self.assertIn("taken again", said[0])
        self.assertIn(f"{self.MOD}/{mt.MEMBERS_KEEP}/{MALS}", said[0])
        self.assertFalse(any("their changes are missing" in l.lower() for l in self.lines), self.lines)
        self.assertEqual(read(kept), merged)
        got = self.served()
        self.assertEqual(got["New.msbt"], b"pack new")
        self.assertEqual(got["Char.msbt"], b"mod only")
        self.merge()   # (healed: the next start has it already)
        self.assertIn("already", self.lines[0])

    def test_a_damaged_frame_of_another_copy_is_named_with_whose_it_is(self):
        pack_file = os.path.join(self.pack, "romfs", *MALS.split("/"))
        self.put(pack_file, self.damaged(read(pack_file)))
        failed, _ = self.merge()
        self.assertEqual(failed, 1)
        line = next(l for l in self.lines if "damaged on this PC" in l)
        self.assertIn(f"the puppet pack's {PACK}/romfs/{MALS} is damaged", line)
        self.assertEqual(read(os.path.join(self.mod, "romfs", *MALS.split("/"))), self.mod_raw)   # (left as it was)

    def test_a_damaged_game_copy_is_named_as_the_dumps(self):
        game_file = os.path.join(self.romfs, *MALS.split("/"))
        raw = bytearray(read(game_file))
        self.put(game_file, self.damaged(bytes(raw)))
        self.merge()
        line = next(l for l in self.lines if "damaged on this PC" in l)
        self.assertIn("the game's own " + "/".join(MALS.split("/")[-2:]) + " (in the dumped game files)", line)

    def test_the_winners_own_damaged_file_is_named_and_no_kept_copy_of_it_stays(self):
        mod_file = os.path.join(self.mod, "romfs", *MALS.split("/"))
        self.put(mod_file, self.damaged(self.mod_raw))
        self.merge()
        line = next(l for l in self.lines if "damaged on this PC" in l)
        self.assertIn(f"{self.MOD}'s own {self.MOD}/romfs/{MALS}", line)
        self.assertFalse(os.path.isfile(os.path.join(self.mod, mt.MEMBERS_KEEP, *MALS.split("/"))))

    def test_english_stand_in_names_a_damaged_mod_file(self):
        mod_file = os.path.join(self.mod, "romfs", *MALS.split("/"))
        self.put(mod_file, self.damaged(self.mod_raw))
        game_file = os.path.join(self.romfs, *MALS.split("/"))
        with self.assertRaises(mt.DamagedFile) as cm:
            mt.english_stand_in(mt.Codec(self.romfs), mod_file, game_file, game_file, self.mods, self.MOD)
        self.assertIn(f"{self.MOD}'s {self.MOD}/romfs/{MALS} is damaged on this PC", str(cm.exception))

    def test_the_winners_player_pack_gets_the_packs_liftable_ref(self):
        # Row 419: Character Select ships its own Pack/Actor/Player_Child.pack.zs and wins it; the pack's liftable
        # ActorParam and its LiftableParam go into his copy, his cloth/controller changes stay.
        rel = mt.PACK_ARCHIVES[0]
        ap = "Component/ActorParam/Player_Child.engine__actor__ActorParam.bgyml"   # (any member name: compared as bytes)
        lift = "Component/LiftableParam/Player_Child.game__component__LiftableParam.bgyml"
        cloth = "Phive/ClothParam/Player_Child.phive__ClothParam.bgyml"
        game = {ap: b"game ap", cloth: b"game cloth"}
        self.put(os.path.join(self.romfs, *rel.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *rel.split("/")), self.archive(
            dict(game, **{ap: b"ap with LiftableRef", lift: b"ruto's param"})))
        his = self.archive(dict(game, **{cloth: b"his cloth", "Phive/ClothReaction/Mant.bgyml": b"his"}))
        self.put(os.path.join(self.mod, "romfs", *rel.split("/")), his)
        failed, _ = self.merge()
        self.assertEqual(failed, 0)
        raw = read(os.path.join(self.mod, "romfs", *rel.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got[ap], b"ap with LiftableRef")
        self.assertEqual(got[lift], b"ruto's param")
        self.assertEqual(got[cloth], b"his cloth")
        self.assertEqual(got["Phive/ClothReaction/Mant.bgyml"], b"his")
        self.assertEqual(read(os.path.join(self.mod, mt.MEMBERS_KEEP, *rel.split("/"))), his)
        # A pack without it (a pack before row 419): his file is left as it is.
        os.remove(os.path.join(self.pack, "romfs", *rel.split("/")))
        mt.undo(self.mods, say=lambda line: None)
        self.merge()
        self.assertEqual(read(os.path.join(self.mod, "romfs", *rel.split("/"))), his)

    # Row 511 G3 (design-fix-511 E4): Link's Liftable survives a winner that changed the ActorParam too.
    LIFT_PARAM = "Component/LiftableParam/Player_Child.game__component__LiftableParam.bgyml"

    def liftable_packs(self, his_ap_changed):
        """The game's Player_Child (a real byml ActorParam), the pack's (with the LiftableRef and the LiftableParam
        member), the winner's (a seed: its walk AI; with `his_ap_changed` its own ActorParam key too)."""
        rel = mt.PACK_ARCHIVES[0]
        ap = mt.player_actor_param(rel)
        game_doc = {"Components": {"ModelInfoRef": "?Component/ModelInfo/Player_Child.bgyml"}, "Category": "Player"}
        pack_doc = {"Components": dict(game_doc["Components"], LiftableRef="?" + self.LIFT_PARAM),
                    "Category": "Player"}
        game = {ap: byml.dumps(game_doc), "AI/walk.ainb": b"game walk"}
        self.put(os.path.join(self.romfs, *rel.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *rel.split("/")), self.archive(
            dict(game, **{ap: byml.dumps(pack_doc), self.LIFT_PARAM: b"ruto's param"})))
        his = dict(game, **{"AI/walk.ainb": b"seed walk"})
        if his_ap_changed:
            his_doc = {"Components": dict(game_doc["Components"], SeedRef="?Component/Seed.bgyml"),
                       "Category": "Player", "SeedKey": 7}
            his[ap] = byml.dumps(his_doc)
        self.put(os.path.join(self.mod, "romfs", *rel.split("/")), self.archive(his))
        return rel, ap

    def served_members(self, rel):
        raw = read(os.path.join(self.mod, "romfs", *rel.split("/")))
        return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))

    def test_a_winner_that_left_the_actor_param_gets_links_liftable(self):
        rel, ap = self.liftable_packs(his_ap_changed=False)
        self.assertEqual(self.merge()[0], 0)
        got = self.served_members(rel)
        self.assertEqual(byml.loads(got[ap])["Components"]["LiftableRef"], "?" + self.LIFT_PARAM)
        self.assertEqual(got[self.LIFT_PARAM], b"ruto's param")
        self.assertEqual(got["AI/walk.ainb"], b"seed walk")
        self.merge()   # the next start: the stamp holds and the check passes
        line = next(l for l in self.lines if rel in l)
        self.assertIn("already", line)
        self.assertIn("Liftable (checked)", line)

    def test_a_winner_that_changed_the_actor_param_keeps_his_keys_and_gets_the_liftable_ref(self):
        # husky 0.13.4: a seed's Player_Child served, its ActorParam changed by the seed: before, "both changed" kept
        # the seed's alone and Link had no Liftable (every carry failed).
        rel, ap = self.liftable_packs(his_ap_changed=True)
        self.assertEqual(self.merge()[0], 0)
        got = self.served_members(rel)
        doc = byml.loads(got[ap])
        self.assertEqual(doc["Components"]["LiftableRef"], "?" + self.LIFT_PARAM)
        self.assertEqual(doc["Components"]["SeedRef"], "?Component/Seed.bgyml")   # his keys kept
        self.assertEqual(doc["SeedKey"], 7)
        self.assertEqual(got[self.LIFT_PARAM], b"ruto's param")
        line = next(l for l in self.lines if rel in l)
        self.assertIn("co-op's part made on", line)
        self.assertFalse(any(mt.LIFT_NOTE in l for l in self.lines))

    WORN = "Component/ModelInfo/CoopSkin_SS_Child.engine__component__ModelInfo.bgyml"

    def test_the_worn_model_shows_in_the_pause_menu_under_character_select(self):
        # fix-custom-model-pause-preview-0152: he ships PouchPlayer_<Age> too and wins it. While the pack has it (a
        # model worn) his copy names the model, his cloth kept; with Link again his file is as he shipped it.
        rel = mt.MODEL_ARCHIVES[0]
        ap = mt.player_actor_param(rel)
        cloth = "Phive/ClothParam/Player_Child.phive__ClothParam.bgyml"
        doc = {"Components": {"ModelInfoRef": "?Component/ModelInfo/Player_Child.bgyml", "ASRef": "?AS/P.asb"}}
        game = {ap: byml.dumps(doc), cloth: b"game cloth"}
        worn = {"Components": dict(doc["Components"], ModelInfoRef="?" + self.WORN)}
        ours = os.path.join(self.pack, "romfs", *rel.split("/"))
        self.put(os.path.join(self.romfs, *rel.split("/")), self.archive(game))
        for his_ap in (game[ap], byml.dumps(dict(doc, SeedKey=7))):   # (left as the game's, or changed by him too)
            self.put(ours, self.archive(dict(game, **{ap: byml.dumps(worn), self.WORN: b"the model"})))
            his = self.archive(dict(game, **{ap: his_ap, cloth: b"his cloth"}))
            self.put(os.path.join(self.mod, "romfs", *rel.split("/")), his)
            self.assertEqual(self.merge()[0], 0)
            got = self.served_members(rel)
            self.assertEqual(byml.loads(got[ap])["Components"], worn["Components"])
            self.assertEqual(byml.loads(got[ap]).get("SeedKey"), byml.loads(his_ap).get("SeedKey"))
            self.assertEqual((got[self.WORN], got[cloth]), (b"the model", b"his cloth"))
            os.remove(ours)
            self.merge()
            self.assertEqual(read(os.path.join(self.mod, "romfs", *rel.split("/"))), his)

    def test_a_seed_that_changed_links_actor_param_keeps_the_worn_model(self):
        rel, ap = self.liftable_packs(his_ap_changed=True)
        path = os.path.join(self.pack, "romfs", *rel.split("/"))
        mine = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(read(path)))
        doc = byml.loads(mine[ap])
        doc["Components"]["ModelInfoRef"] = "?" + self.WORN
        self.put(path, self.archive(dict(mine, **{ap: byml.dumps(doc), self.WORN: b"the model"})))
        self.assertEqual(self.merge()[0], 0)
        got = self.served_members(rel)
        comps = byml.loads(got[ap])["Components"]
        self.assertEqual((comps["ModelInfoRef"], comps["LiftableRef"], comps["SeedRef"]),
                         ("?" + self.WORN, "?" + self.LIFT_PARAM, "?Component/Seed.bgyml"))
        self.assertEqual(got[self.WORN], b"the model")

    def test_a_game_built_seed_winning_player_child_gets_links_liftable_at_every_start(self):
        # fix-lift-rando-seed-pack-0144 (rows 1149 1150, v0.14.2): a seed the game built (randomizer-*, coop-rando.txt:
        # is_ours, 'left alone' by the size tables only) wins Player_Child over Character Select and the pack. The
        # LiftableRef step runs for it as for any winner: merged with the ref, checked at the next start, and merged
        # again with it after the module put the seed's own copy back (coop_rando PutBackKeptRows at a refresh) or
        # the seed was made again (a seed built by 0.14.2 and kept after the update reaches the same path).
        cs_path = self.mod
        self.mod = os.path.join(self.mods, "randomizer-WTZNH2QT")
        rel, ap = self.liftable_packs(his_ap_changed=True)
        self.put(os.path.join(self.mod, mt.SEED_MARK), b"default\n")
        self.assertTrue(mt.is_ours("randomizer-WTZNH2QT", self.mod))
        game = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(
            read(os.path.join(self.romfs, *rel.split("/")))))
        self.put(os.path.join(cs_path, "romfs", *rel.split("/")), self.archive(dict(game, **{"Cloth/his": b"his"})))

        def has_ref():
            got = self.served_members(rel)
            return (byml.loads(got[ap])["Components"].get("LiftableRef") == "?" + self.LIFT_PARAM
                    and got.get(self.LIFT_PARAM) == b"ruto's param")
        self.assertEqual(self.merge()[0], 0)
        self.assertTrue(has_ref())
        self.assertEqual(self.served_members(rel)["Cloth/his"], b"his")   # Character Select's under it kept
        self.assertEqual(byml.loads(self.served_members(rel)[ap])["SeedKey"], 7)   # the seed's own keys kept
        self.merge()   # the next start: the stamp holds and the served file is checked
        line = next(l for l in self.lines if "Player_Child" in l)
        self.assertIn("Liftable (checked)", line)
        # the module's refresh puts the seed's own copy back and drops the kept folder (PutBackKeptRows)
        kept = os.path.join(self.mod, mt.MEMBERS_KEEP)
        shutil.copyfile(os.path.join(kept, *rel.split("/")), os.path.join(self.mod, "romfs", *rel.split("/")))
        shutil.rmtree(kept)
        self.assertFalse(has_ref())
        self.assertEqual(self.merge()[0], 0)
        self.assertTrue(has_ref())
        self.assertFalse(any(mt.LIFT_NOTE in l for l in self.lines), self.lines)

    def test_a_stamp_over_a_served_pack_without_the_liftable_ref_is_merged_again(self):
        # A kit merged by the tool before G3 (ii): the stamp holds, the served pack has no LiftableRef. Never the stamp
        # alone: merged again from the kept copy, now with the ref.
        rel, ap = self.liftable_packs(his_ap_changed=True)
        self.merge()
        path = os.path.join(self.mod, "romfs", *rel.split("/"))
        got = self.served_members(rel)
        del got[self.LIFT_PARAM]   # (as the old tool left it: his ActorParam, no LiftableParam)
        got[ap] = byml.dumps({"Components": {"SeedRef": "?Component/Seed.bgyml"}, "Category": "Player", "SeedKey": 7})
        data = self.archive(got)
        self.put(path, data)
        stamp = os.path.join(self.mod, mt.MEMBERS_KEEP, *rel.split("/")) + ".txt"
        old = read(stamp).decode("utf-8").split("\n")
        old = [f"out {mt.file_line(self.mods, path)}" if l.startswith("out ") else l for l in old]
        self.put(stamp, "\n".join(old).encode("utf-8"))
        self.merge()
        self.assertTrue(any("no LiftableRef though merged at an earlier start: merged again" in l for l in self.lines),
                        self.lines)
        got = self.served_members(rel)
        self.assertEqual(byml.loads(got[ap])["Components"]["LiftableRef"], "?" + self.LIFT_PARAM)
        self.assertEqual(got[self.LIFT_PARAM], b"ruto's param")

    def test_a_winner_actor_param_that_cannot_take_the_ref_says_so_loudly(self):
        rel, ap = self.liftable_packs(his_ap_changed=True)
        got = self.served_members(rel)
        got[ap] = b"not a byml"
        self.put(os.path.join(self.mod, "romfs", *rel.split("/")), self.archive(got))
        self.assertEqual(self.merge()[0], 0)
        self.assertTrue(any(mt.LIFT_NOTE in l for l in self.lines), self.lines)

    # fix-lift-pack-wins-charsel-0143 (rows 1043 905 821 1032): the pack itself wins Player_Child (a Longshot 4
    # profile lists coop-puppet last) over Character Select, who changed the ActorParam too.
    def pack_wins_over_charsel(self):
        rel, ap = self.liftable_packs(his_ap_changed=True)
        pack_name = os.path.relpath(self.pack, self.mods).replace(os.sep, "/")
        mod_name = os.path.relpath(self.mod, self.mods).replace(os.sep, "/")
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {pack_name}\non {mod_name}\n")   # the first row wins: the pack
        self.put(os.path.join(self.mod, "romfs", "UI", "Layout2Archive", "Snail.blarc.zs"),
                 self.archive({mt.SNAIL_LAYOUT: b"his customize layout"}))   # (he is Character Select)
        return rel, ap

    def pack_served(self, rel):
        raw = read(os.path.join(self.pack, "romfs", *rel.split("/")))
        return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))

    def test_the_pack_winning_over_character_select_keeps_links_liftable_when_his_actor_param_cannot_merge(self):
        # Before: his whole ActorParam was taken (merge_params could not run) and the served pack of our own was
        # never checked (lift_check needed pack_file): Link had no Liftable all session, nothing said.
        rel, ap = self.pack_wins_over_charsel()
        with mock.patch.object(mt, "merge_params", side_effect=byml.BymlError("not one document")):
            self.assertEqual(self.merge()[0], 0)
        got = self.pack_served(rel)
        doc = byml.loads(got[ap])
        self.assertEqual(doc["Components"]["LiftableRef"], "?" + self.LIFT_PARAM)
        self.assertEqual(doc["Components"]["SeedRef"], "?Component/Seed.bgyml")   # his keys kept
        self.assertEqual(doc["SeedKey"], 7)
        self.assertEqual(got[self.LIFT_PARAM], b"ruto's param")
        self.assertEqual(got["AI/walk.ainb"], b"seed walk")                      # his other change kept
        self.assertTrue(any("gives Link his Liftable (checked, put back on it)" in l for l in self.lines), self.lines)
        self.assertFalse(any(mt.LIFT_NOTE in l for l in self.lines))
        self.merge()   # the next start: the stamp holds, and the served pack of our own is checked
        line = next(l for l in self.lines if rel in l)
        self.assertIn("already", line)
        self.assertIn("Liftable (checked)", line)

    def test_a_held_stamp_over_our_own_served_pack_without_the_ref_is_merged_again(self):
        # A kit merged by v0.14.1 / v0.14.2 with the pack winning: the stamp holds, the served pack has no ref. Its
        # first 0.14.3 start checks the served file against the pack's kept copy and merges again.
        rel, ap = self.pack_wins_over_charsel()
        self.merge()
        path = os.path.join(self.pack, "romfs", *rel.split("/"))
        got = self.pack_served(rel)
        del got[self.LIFT_PARAM]
        got[ap] = byml.dumps({"Components": {"SeedRef": "?Component/Seed.bgyml"}, "Category": "Player", "SeedKey": 7})
        self.put(path, self.archive(got))
        stamp = os.path.join(self.pack, mt.MEMBERS_KEEP, *rel.split("/")) + ".txt"
        old = read(stamp).decode("utf-8").split("\n")
        old = [f"out {mt.file_line(self.mods, path)}" if l.startswith("out ") else l for l in old]
        self.put(stamp, "\n".join(old).encode("utf-8"))
        self.merge()
        self.assertTrue(any("no LiftableRef though merged at an earlier start: merged again" in l for l in self.lines),
                        self.lines)
        got = self.pack_served(rel)
        self.assertEqual(byml.loads(got[ap])["Components"]["LiftableRef"], "?" + self.LIFT_PARAM)
        self.assertEqual(got[self.LIFT_PARAM], b"ruto's param")

    def test_give_liftable_puts_the_ref_and_its_member_on_any_merged_pack(self):
        rel, ap = mt.PACK_ARCHIVES[0], mt.player_actor_param(mt.PACK_ARCHIVES[0])
        own = {ap: [byml.dumps({"Components": {"LiftableRef": "?" + self.LIFT_PARAM}})], self.LIFT_PARAM: [b"ruto"]}
        his = byml.dumps({"Components": {"SeedRef": "?S.bgyml"}})
        out, changed = mt.give_liftable(rel, [(ap, his), ("X", b"x")], own)
        self.assertTrue(changed)
        got = dict(out)
        self.assertEqual(byml.loads(got[ap])["Components"],
                         {"SeedRef": "?S.bgyml", "LiftableRef": "?" + self.LIFT_PARAM})
        self.assertEqual(got[self.LIFT_PARAM], b"ruto")
        self.assertEqual(mt.give_liftable(rel, out, own), (out, False))          # nothing more to do
        self.assertEqual(mt.give_liftable(rel, [(ap, his)], {ap: [his]}), ([(ap, his)], False))   # a pack without it

    ACTOR = "Pack/Actor/Player_Child.pack.zs"

    def actor_packs(self):
        """ACTOR_PACKS_NOTE: the game's Player_Child pack, a seed's that changes Link's walk AI and a parameter file, the
        mod's (Character Select, over the seed in coop-mods.list) that changes his cloth and adds a file of its own."""
        self.seed = os.path.join(os.path.dirname(self.mod), "zz_OOTRR-test")
        seed_name = os.path.relpath(self.seed, self.mods).replace(os.sep, "/")
        mod_name = os.path.relpath(self.mod, self.mods).replace(os.sep, "/")
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {mod_name}\non {seed_name}\n")   # the first row wins
        game = {"AI/Player.action.walk.module.ainb": b"game walk", "Phive/Cloth.bgyml": b"game cloth",
                "Player/PlayerGameParam.bgyml": b"game param"}
        self.put(os.path.join(self.romfs, *self.ACTOR.split("/")), self.archive(game))
        self.seed_pack = self.archive(dict(game, **{"AI/Player.action.walk.module.ainb": b"seed walk",
                                                     "Player/PlayerGameParam.bgyml": b"seed param"}))
        self.put(os.path.join(self.seed, "romfs", *self.ACTOR.split("/")), self.seed_pack)
        self.mod_pack = self.archive(dict(game, **{"Phive/Cloth.bgyml": b"his cloth", "Phive/His.bgyml": b"his own"}))
        self.put(os.path.join(self.mod, "romfs", *self.ACTOR.split("/")), self.mod_pack)
        return game

    def served_pack(self, where=None):
        raw = read(os.path.join(where or self.mod, "romfs", *self.ACTOR.split("/")))
        return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))

    def test_an_actor_pack_two_mods_change_gets_the_files_each_changed(self):
        self.actor_packs()
        failed, _ = self.merge()
        self.assertEqual(failed, 0)
        got = self.served_pack()
        self.assertEqual(got["AI/Player.action.walk.module.ainb"], b"seed walk")   # the seed's (Bunny Hood speed)
        self.assertEqual(got["Player/PlayerGameParam.bgyml"], b"seed param")
        self.assertEqual(got["Phive/Cloth.bgyml"], b"his cloth")                   # the mod's own changes kept
        self.assertEqual(got["Phive/His.bgyml"], b"his own")
        line = next(l for l in self.lines if self.ACTOR in l)
        self.assertTrue(line.startswith("Actor packs: the game reads"), line)
        self.assertEqual(read(os.path.join(self.seed, "romfs", *self.ACTOR.split("/"))), self.seed_pack)
        self.merge()
        self.assertTrue(any(self.ACTOR in l and "already" in l for l in self.lines))
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.mod, "romfs", *self.ACTOR.split("/"))), self.mod_pack)

    def test_an_actor_pack_file_both_changed_stays_the_winners_and_is_named(self):
        self.ACTOR = "Pack/Actor/Enemy_MiddleBoss_DarkLink.pack.zs"   # (not a player pack: PLAYER_PACKS has its own)
        game = self.actor_packs()
        self.put(os.path.join(self.seed, "romfs", *self.ACTOR.split("/")), self.archive(
            dict(game, **{"Phive/Cloth.bgyml": b"seed cloth", "AI/Player.action.walk.module.ainb": b"seed walk"})))
        self.merge()
        got = self.served_pack()
        self.assertEqual(got["Phive/Cloth.bgyml"], b"his cloth")
        self.assertEqual(got["AI/Player.action.walk.module.ainb"], b"seed walk")
        line = next(l for l in self.lines if self.ACTOR in l)
        self.assertIn("Both changed Phive/Cloth.bgyml", line)
        self.assertIn("other mod's change of it is missing", line)

    # Row 519 (design-fix-519 3.6): Link's player packs, a .bgyml both changed merged field by field, and what is
    # left is Character Select's (the mod whose own layout archive ships his Customize layout), whoever wins.
    PARAM = "Player/PlayerGameParam.bgyml"
    GAME_PARAM = {"LowHealthColor": 1, "Walk": {"Speed": 1.0, "Anim": "Walk"}, "Model": "Link"}

    def player_packs(self, seed_first, seed_param, his_param, seed_cloth=None):
        """actor_packs with PARAM as BYML (the seed's and his own changes given) and the mod made Character Select."""
        game = self.actor_packs()
        if seed_first:
            seed_name = os.path.relpath(self.seed, self.mods).replace(os.sep, "/")
            mod_name = os.path.relpath(self.mod, self.mods).replace(os.sep, "/")
            with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
                f.write(f"coop-mods 1\non {seed_name}\non {mod_name}\n")
        game = dict(game, **{self.PARAM: byml.dumps(self.GAME_PARAM)})
        self.put(os.path.join(self.romfs, *self.ACTOR.split("/")), self.archive(game))
        seed = dict(game, **{"AI/Player.action.walk.module.ainb": b"seed walk", self.PARAM: byml.dumps(seed_param)})
        if seed_cloth:
            seed["Phive/Cloth.bgyml"] = seed_cloth
        self.seed_pack = self.archive(seed)
        self.put(os.path.join(self.seed, "romfs", *self.ACTOR.split("/")), self.seed_pack)
        self.mod_pack = self.archive(dict(game, **{"Phive/Cloth.bgyml": b"his cloth", "Phive/His.bgyml": b"his own",
                                                   self.PARAM: byml.dumps(his_param)}))
        self.put(os.path.join(self.mod, "romfs", *self.ACTOR.split("/")), self.mod_pack)
        self.put(os.path.join(self.mod, "romfs", *mt.pause_menu.COMMON_ARCHIVE.split("/")),
                 self.archive({mt.SNAIL_LAYOUT: b"his customize screen"}))
        return game

    def served_from(self, seed_first):
        return self.served_pack(self.seed if seed_first else None)

    def test_a_player_pack_param_both_changed_in_different_fields_keeps_the_fields_of_each(self):
        for seed_first in (False, True):
            with self.subTest(seed_first=seed_first):
                self.setUp()
                seed = dict(self.GAME_PARAM, LowHealthColor=7)                       # the seed's low health colour
                his = dict(self.GAME_PARAM, Walk={"Speed": 1.0, "Anim": "HisWalk"}, Model="Saria")
                self.player_packs(seed_first, seed, his)
                failed, _ = self.merge()
                self.assertEqual(failed, 0)
                got = self.served_from(seed_first)
                self.assertEqual(byml.loads(got[self.PARAM]),
                                 {"LowHealthColor": 7, "Walk": {"Speed": 1.0, "Anim": "HisWalk"}, "Model": "Saria"})
                self.assertEqual(got["AI/Player.action.walk.module.ainb"], b"seed walk")
                self.assertEqual(got["Phive/Cloth.bgyml"], b"his cloth")
                line = next(l for l in self.lines if self.ACTOR in l)
                self.assertIn(f"Both changed {self.PARAM}: the fields of each kept.", line)
                self.assertNotIn("is missing", line)
                self.tearDown()

    def test_a_player_pack_field_or_file_both_changed_is_character_selects_whoever_wins(self):
        for seed_first in (False, True):
            with self.subTest(seed_first=seed_first):
                self.setUp()
                seed = dict(self.GAME_PARAM, LowHealthColor=7, Walk={"Speed": 2.0, "Anim": "Walk"})   # Bunny Hood
                his = dict(self.GAME_PARAM, Walk={"Speed": 1.5, "Anim": "HisWalk"})
                self.player_packs(seed_first, seed, his, seed_cloth=b"seed cloth")
                self.merge()
                got = self.served_from(seed_first)
                # The field both changed is his; the seed's other fields stay. A non-BYML file both changed: his.
                self.assertEqual(byml.loads(got[self.PARAM]),
                                 {"LowHealthColor": 7, "Walk": {"Speed": 1.5, "Anim": "HisWalk"}, "Model": "Link"})
                self.assertEqual(got["Phive/Cloth.bgyml"], b"his cloth")
                self.assertEqual(got["AI/Player.action.walk.module.ainb"], b"seed walk")
                line = next(l for l in self.lines if self.ACTOR in l)
                seed_name = os.path.relpath(self.seed, self.mods).replace(os.sep, "/")
                for n in ("Phive/Cloth.bgyml", self.PARAM):
                    self.assertIn(f"Both changed {n}: Character Select's kept so its characters can be shown "
                                  f"({seed_name}'s change of it is missing).", line)
                self.assertNotIn("other mod's change of it is missing", line)
                self.tearDown()

    def test_a_player_pack_without_character_select_keeps_the_winners_where_both_changed(self):
        seed = dict(self.GAME_PARAM, Walk={"Speed": 2.0, "Anim": "Walk"})
        his = dict(self.GAME_PARAM, Walk={"Speed": 1.5, "Anim": "Walk"}, Model="Saria")
        self.player_packs(False, seed, his, seed_cloth=b"seed cloth")
        os.remove(os.path.join(self.mod, "romfs", *mt.pause_menu.COMMON_ARCHIVE.split("/")))   # (not Character Select)
        self.merge()
        got = self.served_pack()
        self.assertEqual(byml.loads(got[self.PARAM]), his)
        self.assertEqual(got["Phive/Cloth.bgyml"], b"his cloth")
        line = next(l for l in self.lines if self.ACTOR in l)
        self.assertIn("other mod's change of it is missing", line)
        self.assertNotIn("Character Select's kept so its characters", line)

    def test_a_player_pack_merged_under_the_old_stamp_is_merged_again_once(self):
        seed = dict(self.GAME_PARAM, LowHealthColor=7)
        his = dict(self.GAME_PARAM, Model="Saria")
        self.player_packs(False, seed, his)
        self.merge()
        stamp = os.path.join(self.mod, mt.MEMBERS_KEEP, *self.ACTOR.split("/")) + ".txt"
        text = read(stamp).decode("utf-8")
        self.assertTrue(text.startswith(mt.MEMBERS_HEAD + "\n"))   # (4 then; 5 since fix-map-tab-missing-0142)
        with open(stamp, "wb") as f:
            f.write(text.replace(mt.MEMBERS_HEAD + "\n", "coop-members 3\n", 1).encode("utf-8"))
        self.merge()
        line = next(l for l in self.lines if self.ACTOR in l)
        self.assertNotIn("already", line)
        self.assertIn("the fields of each kept", line)
        self.merge()
        self.assertIn("already", next(l for l in self.lines if self.ACTOR in l))
        self.assertEqual(byml.loads(self.served_pack()[self.PARAM]), dict(self.GAME_PARAM, LowHealthColor=7,
                                                                           Model="Saria"))

    def test_merge_params_field_by_field(self):
        g = byml.dumps({"A": 1, "B": [1, 2], "C": {"D": "x"}})
        w = byml.dumps({"A": 2, "B": [1, 2], "C": {"D": "x"}, "New": 1})
        o = byml.dumps({"A": 1, "B": [1, 3], "C": {"D": "y"}})
        out, clash = mt.merge_params(g, w, o)
        self.assertEqual(byml.loads(out), {"A": 2, "B": [1, 3], "C": {"D": "y"}, "New": 1})
        self.assertEqual(clash, [])
        out, clash = mt.merge_params(g, w, byml.dumps({"A": 3, "B": [1, 2, 4], "C": {"D": "x"}}))
        self.assertEqual(clash, ["/A"])
        self.assertEqual(byml.loads(out)["A"], 2)
        self.assertEqual(byml.loads(out)["B"], [1, 2, 4])   # (only the other changed the list: its whole list)
        out, clash = mt.merge_params(g, w, g)
        self.assertIs(out, w)                                # nothing of the other's: the winner's bytes
        with self.assertRaises(ValueError):
            mt.merge_params(g, w, b"not byml")

    def test_the_other_mod_off_gives_the_winner_its_own_actor_pack_back(self):
        self.actor_packs()
        self.merge()
        mod_name = os.path.relpath(self.mod, self.mods).replace(os.sep, "/")
        seed_name = os.path.relpath(self.seed, self.mods).replace(os.sep, "/")
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"coop-mods 1\non {mod_name}\noff {seed_name}\n")
        self.merge()
        self.assertEqual(read(os.path.join(self.mod, "romfs", *self.ACTOR.split("/"))), self.mod_pack)

    def test_the_winners_player_pack_gets_the_packs_and_a_seeds_files(self):
        # Row 419 and ACTOR_PACKS_NOTE together: Character Select wins Player_Child over the pack (liftable ActorParam)
        # and a seed (walk AI, PlayerGameParam); his copy gets all of them, his cloth stays.
        game = self.actor_packs()
        ap = "Component/ActorParam/Player_Child.engine__actor__ActorParam.bgyml"
        self.put(os.path.join(self.romfs, *self.ACTOR.split("/")), self.archive(dict(game, **{ap: b"game ap"})))
        self.put(os.path.join(self.pack, "romfs", *self.ACTOR.split("/")), self.archive(
            dict(game, **{ap: b"ap with LiftableRef"})))
        failed, _ = self.merge()
        self.assertEqual(failed, 0)
        got = self.served_pack()
        self.assertEqual(got[ap], b"ap with LiftableRef")
        self.assertEqual(got["AI/Player.action.walk.module.ainb"], b"seed walk")
        self.assertEqual(got["Player/PlayerGameParam.bgyml"], b"seed param")
        self.assertEqual(got["Phive/Cloth.bgyml"], b"his cloth")
        self.assertEqual(got["Phive/His.bgyml"], b"his own")

    def test_the_puppet_packs_own_actor_packs_are_left_as_before(self):
        # (Player_Child and Player_Adult: packs the puppet pack ships whose members are merged on purpose for their
        # LiftableRef, PACK_ARCHIVES, are not this test's case: any other actor pack it ships is)
        self.assertNotIn("Pack/Actor/Npc_Zora_Ruto_Child_001.pack.zs", mt.PACK_ARCHIVES)
        self.ACTOR = "Pack/Actor/Npc_Zora_Ruto_Child_001.pack.zs"
        game = self.actor_packs()
        shutil.rmtree(self.seed)
        pack_pack = self.archive(dict(game, **{"AI/Player.action.walk.module.ainb": b"pack walk"}))
        self.put(os.path.join(self.pack, "romfs", *self.ACTOR.split("/")), pack_pack)
        self.merge()   # the mod wins over the pack: its whole pack, as before
        self.assertEqual(read(os.path.join(self.mod, "romfs", *self.ACTOR.split("/"))), self.mod_pack)
        self.assertFalse(any(self.ACTOR in l for l in self.lines))
        os.remove(os.path.join(self.mod, "romfs", *self.ACTOR.split("/")))
        self.put(os.path.join(self.seed, "romfs", *self.ACTOR.split("/")), self.seed_pack)
        self.merge()   # the pack and a seed: still nothing between the pack and another mod
        self.assertEqual(read(os.path.join(self.pack, "romfs", *self.ACTOR.split("/"))), pack_pack)
        self.assertEqual(read(os.path.join(self.seed, "romfs", *self.ACTOR.split("/"))), self.seed_pack)

    def test_a_menu_layout_both_changed_gets_co_ops_part_made_on_the_winners(self):
        # lane R1 (0.11.9): Character Select and the pack both change MenuOverlay_00.buil; his alone lost co-op's tabs.
        from unittest import mock
        common = mt.pause_menu.COMMON_ARCHIVE
        game = {"PlusMenu_00.buil": b"game pages", "MenuOverlay_00.buil": b"game strip", "Y.buil": b"game Y"}
        self.put(os.path.join(self.romfs, *common.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": b"pack strip", "Y.buil": b"pack Y"})))
        self.put(os.path.join(self.mod, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": b"his strip", "Y.buil": b"his Y"})))
        with mock.patch.object(mt.pause_menu, "shown_page", lambda pages: ((pages, 1.0), (2.0, 3.0))),                 mock.patch.object(mt.pause_menu, "add_tab", lambda d: d + b"+tabs"),                 mock.patch.object(mt.pause_menu, "add_minus_page", lambda d, place, size: d + b"+page"):
            self.merge()
        raw = read(os.path.join(self.mod, "romfs", *common.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got["MenuOverlay_00.buil"], b"his strip+tabs+page")   # his panes, then co-op's
        self.assertEqual(got["Y.buil"], b"his Y")                              # no co-op edit of it: his kept
        line = next(l for l in self.lines if common in l)
        self.assertIn("Both changed MenuOverlay_00.buil: co-op's part made on", line)
        self.assertIn("Both changed Y.buil:", line)

    def test_a_mod_that_changes_the_system_layout_keeps_it_and_gets_co_ops_frame(self):
        # collect-menu-nits A3: a folder mod that ships PaSystemMenu_00.buil wins Common over the pack. The pack's frame
        # (help, title, column, card, rows, note, keys: pause_menu.frame_layout) is made on HIS layout, from his
        # archive's pages and controller picture: both changes kept, never his alone or ours alone.
        from unittest import mock
        pm = mt.pause_menu
        common = pm.COMMON_ARCHIVE
        game = {pm.PAGES_LAYOUT: b"game pages", pm.CARD_LAYOUT: b"game card", pm.SYSTEM_LAYOUT: b"game system",
                pm.OVERLAY_LAYOUT: b"game strip"}
        self.put(os.path.join(self.romfs, *common.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *common.split("/")), self.archive(
            dict(game, **{pm.SYSTEM_LAYOUT: b"pack system", pm.OVERLAY_LAYOUT: b"pack strip"})))
        self.put(os.path.join(self.mod, "romfs", *common.split("/")), self.archive(
            dict(game, **{pm.SYSTEM_LAYOUT: b"his system", pm.CARD_LAYOUT: b"his card"})))
        with mock.patch.object(pm, "frame_layout", lambda d, pages, card: d + b"+frame(" + pages + b"," + card + b")"):
            failed, _ = self.merge()
        self.assertEqual(failed, 0)
        raw = read(os.path.join(self.mod, "romfs", *common.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got[pm.SYSTEM_LAYOUT], b"his system+frame(game pages,his card)")   # his panes, then ours
        self.assertEqual(got[pm.OVERLAY_LAYOUT], b"pack strip")   # (he left the strip as the game has it: the pack's)
        self.assertEqual(got[pm.CARD_LAYOUT], b"his card")
        line = next(l for l in self.lines if common in l)
        self.assertIn("Both changed %s: co-op's part made on" % pm.SYSTEM_LAYOUT, line)

    def test_a_seeds_title_layout_gets_co_ops_title_rows_made_on_it(self):
        # compat-0119: an OOTRR 0.8 seed points Title_00.buil at its own logo; the seed's alone lost co-op's title rows.
        from unittest import mock
        title = mt.title_menu.TITLE_ARCHIVE
        game = {"Title_00.buil": b"game title", "Z.buil": b"game Z"}
        self.put(os.path.join(self.romfs, *title.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *title.split("/")), self.archive(
            dict(game, **{"Title_00.buil": b"game title+rows", "Z.buil": b"pack Z"})))
        self.put(os.path.join(self.mod, "romfs", *title.split("/")), self.archive(
            dict(game, **{"Title_00.buil": b"seed logo", "Z.buil": b"seed Z"})))
        with mock.patch.object(mt.title_menu, "add_menu", lambda d: d + b"+rows"):
            self.merge()
        raw = read(os.path.join(self.mod, "romfs", *title.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got["Title_00.buil"], b"seed logo+rows")   # the seed's logo, then co-op's rows
        self.assertEqual(got["Z.buil"], b"seed Z")                   # no co-op edit of it: the seed's kept
        line = next(l for l in self.lines if title in l)
        self.assertIn("Both changed Title_00.buil: co-op's part made on", line)
        self.assertIn("Both changed Z.buil:", line)

    def test_a_title_message_file_both_changed_gets_the_title_rows(self):
        from unittest import mock
        game = {"LayoutMsg/Title_00.msbt": b"game T"}
        self.put(os.path.join(self.romfs, *MALS.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *MALS.split("/")), self.archive({"LayoutMsg/Title_00.msbt": b"pack T"}))
        self.put(os.path.join(self.mod, "romfs", *MALS.split("/")), self.archive({"LayoutMsg/Title_00.msbt": b"seed T"}))
        with mock.patch.object(mt.title_menu, "add_rows", lambda d, rows: d + b"+rows:" + str(len(rows)).encode()):
            self.merge()
        got = self.served()["LayoutMsg/Title_00.msbt"]
        self.assertTrue(got.startswith(b"seed T+rows:"), got)
        self.assertEqual(got, b"seed T+rows:" + str(len(mt.title_menu.rows_for(MALS))).encode())

    def _title_keys_merge(self, pack_keys):
        # native-tabs P6 (review CHANGES 1): real layouts, no mocks. The pack's Title_00 (rows, keys when pack_keys) and
        # its PaGuideKey_00 copies, a seed's own Title_00 (a button moved) without either.
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import test_title_menu as ttm
        tm = mt.title_menu
        title = tm.TITLE_ARCHIVE
        game = ttm.make_layout()
        seed = bytearray(game)
        button = next(p for p in tm.read_layout(game)[0] if p.name == "Pa_Button_00")
        struct.pack_into("<f", seed, button.record + 0x1c, 123.0)   # (the seed's change: not the game's copy)
        seed = bytes(seed)
        made = tm.add_menu(game)
        if pack_keys:
            made = tm.add_keys(made)
        key = tm.KEY_LAYOUT + ".buil"
        self.put(os.path.join(self.romfs, *title.split("/")), self.archive([(tm.TITLE_LAYOUT, game)] * 2))
        pack = [(tm.TITLE_LAYOUT, made)] * 2 + ([(key, ttm.make_layout())] * tm.COPIES if pack_keys else [])
        self.put(os.path.join(self.pack, "romfs", *title.split("/")), self.archive(pack))
        before = [(tm.TITLE_LAYOUT, seed)] * 2
        self.put(os.path.join(self.mod, "romfs", *title.split("/")), self.archive(before))
        failed, _ = self.merge()
        self.assertEqual(failed, 0)
        raw = read(os.path.join(self.mod, "romfs", *title.split("/")))
        entries = sarc.read_entries(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        return tm, before, entries, key, seed

    def test_a_seeds_title_layout_gets_the_packs_footer_keys_and_their_layout(self):
        tm, before, entries, key, seed = self._title_keys_merge(pack_keys=True)
        names = [n for n, _ in entries]
        self.assertEqual(names.count(key), tm.COPIES)                    # the key part's layout carried in
        ui_pack.check_own_parts(before, entries, tm.TITLE_ARCHIVE)        # (no part without its layout)
        layouts = [d for n, d in entries if n == tm.TITLE_LAYOUT]
        self.assertEqual(len(layouts), 2)
        for d in layouts:
            panes, _ = tm.read_layout(d)
            got = [p.name for p in panes]
            for name, _, _, _ in tm.KEYS:
                self.assertEqual(got.count(name), 1)                     # each of the 5 keys exactly once
            self.assertEqual(got.count(tm.MARKER), 1)
            self.assertEqual(tm._xy(d, "Pa_Button_00")[0], 123.0)        # the seed's own change kept
            self.assertEqual(dict(ui_pack.part_layouts(d))[tm.KEYS[0][0]], tm.KEY_LAYOUT)
        self.assertIn("Both changed Title_00.buil: co-op's part made on", next(l for l in self.lines if tm.TITLE_ARCHIVE in l))
        self.merge()   # the next start: the same archive, the keys still once
        raw = read(os.path.join(self.mod, "romfs", *tm.TITLE_ARCHIVE.split("/")))
        again = sarc.read_entries(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(again, entries)

    def test_a_seeds_title_layout_gets_no_keys_from_a_pack_without_them(self):
        tm, before, entries, key, seed = self._title_keys_merge(pack_keys=False)
        self.assertNotIn(key, [n for n, _ in entries])
        ui_pack.check_own_parts(before, entries, tm.TITLE_ARCHIVE)
        layouts = [d for n, d in entries if n == tm.TITLE_LAYOUT]
        self.assertEqual(len(layouts), 2)
        for d in layouts:
            self.assertFalse(tm.has_keys(d))
            self.assertEqual([p.name for p in tm.read_layout(d)[0]].count(tm.MARKER), 1)   # the rows still made

    def test_a_seeds_title_messages_get_the_key_labels_in_the_seeds_own_words(self):
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import test_title_menu as ttm
        tm = mt.title_menu
        msg = ttm.make_msbt(["0000"], ["seed"])
        guide = ttm.make_msbt(["Pa_Guide_00-T_Guide_00", "Pa_Guide_02-T_Guide_00"], ["Choose", "Return"])
        made = mt.pack_edit(MALS, tm.MSG_FILE, {tm.MSG_FILE: [msg], tm.GUIDE_MSG: [guide]})
        self.assertEqual(len(made), 1)
        _, _, labels, texts = tm.read_msbt(made[0])
        text = lambda l: texts[labels[l]].decode("utf-8").rstrip("\0")
        self.assertEqual(text("Pa_CoopKeyA_00-T_Guide_00"), "Choose")   # the seed's ShortCut_01 words
        self.assertEqual(text("Pa_CoopKeyB_00-T_Guide_00"), "Return")
        self.assertEqual(text("Pa_CoopKeyY_00-T_Guide_00"), "Refresh")
        self.assertEqual(text("0000"), "seed")
        for name, _, _, _ in tm.KEYS:
            self.assertEqual(sum(1 for l in labels if l == name + "-T_Guide_00"), 1)
        # (no ShortCut_01 in the winner or the game: the English words)
        made = mt.pack_edit(MALS, tm.MSG_FILE, {tm.MSG_FILE: [msg]})
        _, _, labels, texts = tm.read_msbt(made[0])
        self.assertEqual(texts[labels["Pa_CoopKeyA_00-T_Guide_00"]].decode("utf-8").rstrip("\0"), "Select")

    def test_a_title_layout_that_cannot_take_the_rows_keeps_the_winners(self):
        title = mt.title_menu.TITLE_ARCHIVE
        game = {"Title_00.buil": b"game title"}
        self.put(os.path.join(self.romfs, *title.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *title.split("/")), self.archive({"Title_00.buil": b"pack title"}))
        self.put(os.path.join(self.mod, "romfs", *title.split("/")), self.archive({"Title_00.buil": b"not a layout"}))
        failed, _ = self.merge()
        raw = read(os.path.join(self.mod, "romfs", *title.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got["Title_00.buil"], b"not a layout")
        self.assertTrue(any("could not be made" in l for l in self.lines))
        self.assertTrue(any("Both changed Title_00.buil: " in l and "kept" in l for l in self.lines))

    def test_a_message_file_both_changed_gets_co_ops_labels_added_to_the_winners(self):
        from unittest import mock
        added = lambda d, labels, replace=False: d + b"+" + ",".join(sorted(labels)).encode()
        with mock.patch.object(mt.ui_pack, "load_strings", lambda language, *a: {"Hdr.msbt": {"Coop_Row": "x"}}),                 mock.patch.object(mt.ui_pack, "add_labels", added):
            self.merge()
        self.assertEqual(self.served()["Hdr.msbt"], b"mod header+Coop_Row")
        self.assertIn("Both changed Hdr.msbt: co-op's part made on", self.lines[0])

    def test_a_layout_edit_that_fails_keeps_the_winners_and_says_why(self):
        from unittest import mock
        def fails(*a, **k):
            raise mt.ui_pack.UiPackError("no such pane")
        with mock.patch.object(mt.ui_pack, "load_strings", lambda language, *a: {"Hdr.msbt": {"Coop_Row": "x"}}),                 mock.patch.object(mt.ui_pack, "add_labels", fails):
            self.merge()
        self.assertEqual(self.served()["Hdr.msbt"], b"mod header")
        self.assertTrue(any("could not be made" in l and "no such pane" in l for l in self.lines))
        self.assertTrue(any("Both changed Hdr.msbt: " in l and "kept" in l for l in self.lines))

    def test_a_re_merge_stopped_after_its_stamp_leaves_undo_the_mods_own_archive(self):
        self.merge()
        served = read(os.path.join(self.mod, "romfs", *MALS.split("/")))
        self.put(os.path.join(self.pack, "romfs", *MALS.split("/")), self.archive(
            dict(self.game, **{"A.msbt": b"pack A2"})))
        with stopped_at(os.path.join(self.mod, "romfs", *MALS.split("/"))) as seen:
            self.merge()
        self.assertTrue(seen)   # (the stamp was written, the archive not)
        self.assertEqual(read(os.path.join(self.mod, "romfs", *MALS.split("/"))), served)
        self.merge()   # (the next start finishes it)
        got = self.served()
        self.assertEqual(got["A.msbt"], b"pack A2")
        self.assertNotIn("Coop.msbt", got)   # (merged from the mod's own archive, not from the earlier merge)
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.mod, "romfs", *MALS.split("/"))), self.mod_raw)

    def test_a_new_pack_merges_again_from_the_mods_own_copy(self):
        self.merge()
        self.put(os.path.join(self.pack, "romfs", *MALS.split("/")), self.archive(
            dict(self.game, **{"A.msbt": b"pack A2"})))
        self.merge()
        got = self.served()
        self.assertEqual(got["A.msbt"], b"pack A2")
        self.assertNotIn("Coop.msbt", got)               # from the kept copy, not from the last merge
        self.assertEqual(got["Char.msbt"], b"mod only")

    def test_nothing_without_the_games_copy_or_when_the_pack_wins(self):
        failed, _ = self.merge(romfs="")
        self.assertEqual(failed, 1)
        self.assertEqual(read(os.path.join(self.mod, "romfs", *MALS.split("/"))), self.mod_raw)
        self.assertIn("not merged", self.lines[0])
        os.remove(os.path.join(self.mod, "romfs", *MALS.split("/")))   # the mod without that archive
        self.assertEqual(self.merge(), (0, {}))
        self.assertEqual(self.lines, [])

    # Player report 206: a seed's messages and the Character Select mod's, in the same archive.
    HAND = "OoT_Randomizer_0123456789abcdef"   # (sorts after the Character Select mod: it wins)

    def put_seed(self):
        raw = self.archive(dict(self.game, **{"X.msbt": b"seed X"}))
        self.put(os.path.join(self.mods, self.HAND, "romfs", *MALS.split("/")), raw)
        return raw

    def served_by(self, mod, rel=MALS):
        raw = read(os.path.join(self.mods, mod, "romfs", *rel.split("/")))
        return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))

    def test_a_seed_that_wins_gets_the_character_mods_members_and_the_packs(self):
        seed = self.put_seed()
        self.assertEqual(self.merge()[0], 0)
        got = self.served_by(self.HAND)
        self.assertEqual(got["X.msbt"], b"seed X")          # the seed's own
        self.assertEqual(got["Char.msbt"], b"mod only")     # the Character Select mod's
        self.assertEqual(got["Hdr.msbt"], b"mod header")    # mod and pack changed it: the mod is nearer the winner
        self.assertEqual(got["A.msbt"], b"pack A")
        self.assertEqual(got["Coop.msbt"], b"pack only")
        self.assertEqual(read(os.path.join(self.mod, "romfs", *MALS.split("/"))), self.mod_raw)   # lower: not written
        before = read(os.path.join(self.mods, self.HAND, "romfs", *MALS.split("/")))
        self.assertEqual(self.merge()[0], 0)
        self.assertIn("already", self.lines[0])
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", *MALS.split("/"))), before)
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", *MALS.split("/"))), seed)

    def test_a_seed_that_wins_common_keeps_co_ops_frame_on_the_mods_system_layout(self):
        # collect-menu-nits A3 with a seed: a Mods-tab seed wins Common, a folder mod under it ships PaSystemMenu_00.
        # The frame is made on that mod's layout (the copy served), the seed's own members kept.
        from unittest import mock
        pm = mt.pause_menu
        common = pm.COMMON_ARCHIVE
        game = {pm.PAGES_LAYOUT: b"game pages", pm.CARD_LAYOUT: b"game card", pm.SYSTEM_LAYOUT: b"game system"}
        self.put(os.path.join(self.romfs, *common.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *common.split("/")), self.archive(
            dict(game, **{pm.SYSTEM_LAYOUT: b"pack system"})))
        self.put(os.path.join(self.mod, "romfs", *common.split("/")), self.archive(
            dict(game, **{pm.SYSTEM_LAYOUT: b"his system"})))
        self.put(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")), self.archive(
            dict(game, **{"Seed.buil": b"seed only", pm.PAGES_LAYOUT: b"seed pages"})))
        with mock.patch.object(pm, "frame_layout", lambda d, pages, card: d + b"+frame(" + pages + b"," + card + b")"):
            self.assertEqual(self.merge()[0], 0)
        raw = read(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got[pm.SYSTEM_LAYOUT], b"his system+frame(seed pages,game card)")
        self.assertEqual(got["Seed.buil"], b"seed only")
        self.assertEqual(got[pm.PAGES_LAYOUT], b"seed pages")
        line = next(l for l in self.lines if common in l and self.HAND in l)
        self.assertIn("Both changed %s: co-op's part made on" % pm.SYSTEM_LAYOUT, line)

    def common_with(self, seed_layout, name="Seed.buil", game=None):
        common = mt.pause_menu.COMMON_ARCHIVE
        game = dict({"Z.buil": b"game Z"}, **(game or {}))
        self.put(os.path.join(self.romfs, *common.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *common.split("/")), self.archive(dict(game, **{"Z.buil": b"pack Z"})))
        self.put(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")), self.archive(
            dict(game, **{name: seed_layout})))
        self.assertEqual(self.merge()[0], 0)
        raw = read(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")))
        return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))

    def test_a_seeds_layout_with_shared_objects_is_repaired_and_said(self):
        # fix-seed-layout-boot-crash-0152: a seed's PaSystemMenu_00.buil with one list for two parts crashed every start
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import test_snail_layout as tsl
        got = self.common_with(tsl.shared_list())
        self.assertEqual(mt.snail_layout.own_objects(got["Seed.buil"]), (got["Seed.buil"], 0))
        mt.snail_layout.Layout(got["Seed.buil"])
        self.assertEqual(got["Z.buil"], b"pack Z")
        self.assertTrue(any("damaged layout" in l and "Seed.buil" in l and "repaired" in l for l in self.lines))

    def test_a_seeds_layout_that_cannot_be_repaired_is_the_games_own(self):
        from unittest import mock
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import test_snail_layout as tsl
        with mock.patch.object(mt.snail_layout, "own_objects", side_effect=ValueError("x")):
            got = self.common_with(tsl.shared_list(), "S.buil", {"S.buil": b"game S"})
        self.assertEqual(got["S.buil"], b"game S")
        self.assertTrue(any("the game's own is used" in l and "S.buil" in l for l in self.lines))

    def test_a_seed_that_wins_common_keeps_co_ops_tabs_on_the_character_mods_strip(self):
        # Row 346 (owner 11-29, 0.12.0): a Mods-tab seed wins UI/Layout2Archive/Common with the Character Select mod
        # under it; both that mod and the pack change MenuOverlay_00.buil. The mod's strip alone was served (its
        # Characters tab, none of co-op's tabs), even after the kit's start.
        from unittest import mock
        common = mt.pause_menu.COMMON_ARCHIVE
        game = {"PlusMenu_00.buil": b"game pages", "MenuOverlay_00.buil": b"game strip", "Y.buil": b"game Y"}
        self.put(os.path.join(self.romfs, *common.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": b"pack strip", "Y.buil": b"pack Y"})))
        self.put(os.path.join(self.mod, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": b"his strip", "Y.buil": b"his Y"})))
        self.put(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")), self.archive(
            dict(game, **{"Seed.buil": b"seed only"})))
        with mock.patch.object(mt.pause_menu, "shown_page", lambda pages: ((pages, 1.0), (2.0, 3.0))), \
                mock.patch.object(mt.pause_menu, "add_tab", lambda d: d + b"+tabs"), \
                mock.patch.object(mt.pause_menu, "add_minus_page", lambda d, place, size: d + b"+page"):
            self.merge()
        raw = read(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got["MenuOverlay_00.buil"], b"his strip+tabs+page")   # his strip, then co-op's tabs
        self.assertEqual(got["Y.buil"], b"his Y")                              # no co-op edit of it: the nearer mod's
        self.assertEqual(got["Seed.buil"], b"seed only")
        line = next(l for l in self.lines if common in l and self.HAND in l)
        self.assertIn("Both changed MenuOverlay_00.buil: co-op's part made on", line)
        # A kit merged before this fix (stamp 'coop-members 2', his strip alone served) merges again once.
        stamp = os.path.join(self.mods, self.HAND, mt.MEMBERS_KEEP, *common.split("/")) + ".txt"
        text = read(stamp).decode("utf-8")
        self.assertTrue(text.startswith(mt.MEMBERS_HEAD + "\n"))
        old = sarc.write([(n, d) for n, d in sorted(dict(got, **{"MenuOverlay_00.buil": b"his strip"}).items())],
                         data_align=16)
        old_raw = zstandard.ZstdCompressor().compress(old)
        self.put(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")), old_raw)
        rel = os.path.relpath(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")), self.mods)
        lines = text.split("\n")
        lines[0] = "coop-members 2"
        lines[1] = f"out {rel.replace(os.sep, '/')} {len(old_raw)} {mt.fnv64_bytes(old_raw)}"
        with open(stamp, "wb") as f:
            f.write("\n".join(lines).encode("utf-8"))
        self.lines.clear()
        with mock.patch.object(mt.pause_menu, "shown_page", lambda pages: ((pages, 1.0), (2.0, 3.0))), \
                mock.patch.object(mt.pause_menu, "add_tab", lambda d: d + b"+tabs"), \
                mock.patch.object(mt.pause_menu, "add_minus_page", lambda d, place, size: d + b"+page"):
            self.merge()
        self.assertFalse(any(common in l and "already" in l for l in self.lines))
        raw = read(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")))
        got = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got["MenuOverlay_00.buil"], b"his strip+tabs+page")

    STRIP = __import__("random").Random(152).randbytes(600)   # (a strip whose every 8 bytes are found once)

    def flair_strips(self, seed_strip):
        """(fix-owner-pause-tabs-invisible-softlock-0152) A seed that wins Common with its own strip (an OOTRR nightly's
        Flair panes), the Character Select mod under it with his header changed in place, the pack's strip."""
        common = mt.pause_menu.COMMON_ARCHIVE
        game = {"PlusMenu_00.buil": b"game pages", "MenuOverlay_00.buil": self.STRIP}
        his = bytearray(self.STRIP)
        his[100:102] = b"\x40\x40"
        his[400:404] = b"\x00\x80\x3f\x00"
        self.put(os.path.join(self.romfs, *common.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": self.STRIP + b"+tabs+page"})))
        self.put(os.path.join(self.mod, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": bytes(his)})))
        self.put(os.path.join(self.mods, self.HAND, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": seed_strip})))
        return common, bytes(his)

    def merge_strip(self):
        from unittest import mock
        with mock.patch.object(mt.pause_menu, "shown_page", lambda pages: ((pages, 1.0), (2.0, 3.0))), \
                mock.patch.object(mt.pause_menu, "add_tab", lambda d: d + b"+tabs"), \
                mock.patch.object(mt.pause_menu, "add_minus_page", lambda d, place, size: d + b"+page"):
            return self.merge()

    def test_a_seeds_strip_over_the_character_mods_keeps_his_header_and_co_ops_tabs(self):
        # fix-owner-pause-tabs-invisible-softlock-0152 (Velvet_Charm, 0.15.1, OOTRR nightly with Flair): the seed's
        # strip alone was served (his header lost: the - menu's tab names gone, the Characters tab soft-locked).
        seed = b"flair panes" + self.STRIP[:250] + b"flair row" + self.STRIP[250:] + b"flair end"
        common, his = self.flair_strips(seed)
        failed, _ = self.merge_strip()
        self.assertEqual(failed, 0)
        want = bytearray(seed)
        want[11 + 100:11 + 102] = his[100:102]                 # (his runs, where the game's bytes are in the seed's)
        want[11 + 9 + 400:11 + 9 + 404] = his[400:404]
        got = self.served_by(self.HAND, common)
        self.assertEqual(got["MenuOverlay_00.buil"], bytes(want) + b"+tabs+page")   # the seed's, his, then co-op's
        line = next(l for l in self.lines if common in l and self.HAND in l)
        self.assertIn("%s and %s changed MenuOverlay_00.buil: the changes of each kept." % (self.HAND, self.MOD), line)
        self.assertIn("Both changed MenuOverlay_00.buil: co-op's part made on", line)
        self.merge_strip()   # the next start: nothing new
        self.assertIn("already", next(l for l in self.lines if common in l and self.HAND in l))

    def test_a_seeds_strip_his_header_cannot_be_put_on_keeps_his(self):
        # (the game's bytes around his change not found in the seed's strip: his strip, which his code needs, and
        # co-op's tabs; the seed's change of it named as missing, never his dropped)
        from unittest import mock
        common, his = self.flair_strips(b"a seed strip of its own")
        with mock.patch.object(mt, "ships_snail_layout", lambda root, codec, path: os.path.normcase(os.path.normpath(path)) == os.path.normcase(os.path.normpath(self.mod))):
            self.merge_strip()
        got = self.served_by(self.HAND, common)
        self.assertEqual(got["MenuOverlay_00.buil"], his + b"+tabs+page")
        line = next(l for l in self.lines if common in l and self.HAND in l)
        self.assertIn("changed MenuOverlay_00.buil: Character Select's kept (his - menu needs it; %s's change of it "
                      "is missing)." % self.HAND, line)

    def test_carry_in_place_puts_each_run_where_the_games_bytes_around_it_are_found_once(self):
        game = self.STRIP
        mod = bytearray(game)
        mod[300] ^= 0xFF
        target = b"head" + game + b"tail"
        got = mt.carry_in_place(game, bytes(mod), target)
        self.assertEqual(got, b"head" + bytes(mod) + b"tail")
        self.assertEqual(mt.carry_in_place(game, game, target), target)                # (nothing changed)
        self.assertIsNone(mt.carry_in_place(game, bytes(mod) + b"x", target))           # (not in place)
        self.assertIsNone(mt.carry_in_place(game, bytes(mod), b"other bytes"))          # (not found)
        self.assertIsNone(mt.carry_in_place(game, bytes(mod), target + target))         # (found twice: never guessed)
        self.assertEqual(mt.combine_layouts(game, [target, bytes(mod)]), got)          # (in place onto the nearer)
        self.assertEqual(mt.combine_layouts(game, [bytes(mod), target]), got)          # (the nearer's onto the other)
        self.assertIsNone(mt.combine_layouts(game, [target, b"x" + game]))             # (neither in place)

    def test_carry_in_place_finds_a_run_whose_offsets_moved_in_a_grown_layout(self):
        # (animation keys: an offset to a name, then the value. The other mod's layout grew, so its names are further on)
        def keys(shift, at=lambda i: 0x400 + 16 * i, value=lambda i: 0):
            return b"".join(struct.pack("<QII", at(i) + shift, 0, value(i)) for i in range(64))
        game = keys(0) + b"names of the game".ljust(0x400, b".")
        mod = bytearray(game)
        mod[16 * 20 + 12:16 * 20 + 16] = struct.pack("<f", 3.0)
        target = b"new pane" * 4 + keys(0x40) + b"names of the game and more".ljust(0x500, b".")
        want = bytearray(target)
        want[32 + 16 * 20 + 12:32 + 16 * 20 + 16] = struct.pack("<f", 3.0)
        # (every key looks like every other but for its name's offset: a single one is found by the kind before it)
        got = mt.carry_in_place(game, bytes(mod), target)
        self.assertIsNone(got)   # (one distance fits several places: never guessed)
        head = struct.pack("<QQ", 0x28, 77)
        game2, target2 = head + game, target[:32] + head + target[32:]
        mod2 = bytearray(game2)
        mod2[16 + 12:16 + 16] = struct.pack("<f", 3.0)
        want2 = bytearray(target2)
        want2[48 + 12:48 + 16] = struct.pack("<f", 3.0)
        self.assertEqual(mt.carry_in_place(game2, bytes(mod2), target2), bytes(want2))

    def test_carry_in_place_never_writes_a_moved_offset_back(self):
        # (review of the first fix: a run over an offset target has moved wrote the game's own value back)
        def layout(at, a=1, b=2, size=0x400):
            return (b"head of a pane, once in it".ljust(32, b"-") + struct.pack("<QQQ", a, at, b)
                    + b"tail of a pane, once in it".ljust(32, b"+")).ljust(size, b".")
        game = layout(0x200)
        grown = layout(0x240, size=0x440)
        self.assertEqual(mt.carry_in_place(game, layout(0x200, 5, 6), grown), layout(0x240, 5, 6, 0x440))
        self.assertIsNone(mt.carry_in_place(game, layout(0x210), grown))         # (the moved offset itself changed)
        self.assertIsNone(mt.carry_in_place(game, layout(0x210, 5, 6), grown))   # (... inside a longer run)
        self.assertIsNone(mt.carry_in_place(game, layout(0x210), layout(0x200, size=0x440)))   # (may have moved)
        self.assertEqual(mt.carry_in_place(game, layout(0x210), game[:-1] + b"!"),
                         layout(0x210)[:-1] + b"!")   # (same size: nothing moved)

    def test_the_stamp_says_whether_our_tabs_are_in_the_strip(self):
        # (the game holds its Characters page only by this line: coop_rando.cpp LayoutsWithOurs)
        from unittest import mock
        rel, strip = mt.pause_menu.COMMON_ARCHIVE, mt.pause_menu.OVERLAY_LAYOUT
        with mock.patch.object(mt.pause_menu, "has_tabs", lambda d: d.endswith(b"+tabs")):
            self.assertEqual(mt.tabs_line(rel, [("A", b"a"), (strip, b"his+tabs"), (strip, b"his+tabs")]),
                             mt.STAMP_TABS + "\n")
            self.assertEqual(mt.tabs_line(rel, [(strip, b"his+tabs"), (strip, b"his")]), "")   # (an edit that failed)
            self.assertEqual(mt.tabs_line(rel, [("A", b"a")]), "")
            self.assertEqual(mt.tabs_line(MALS, [(strip, b"his+tabs")]), "")
        self.assertFalse(mt.pause_menu.has_tabs(b"not a layout"))
        for rest in ("", "fit x 1\n", mt.STAMP_TABS + "\n", "fit x 1\n" + mt.STAMP_TABS + "\nprev a 1 2\n"):
            self.assertTrue(mt.stamp_holds("head\n" + rest, "head\n"), rest)
        self.assertFalse(mt.stamp_holds("head\nin another\n", "head\n"))

    def test_the_partys_bars_only_with_a_pack_that_has_their_layout(self):
        from unittest import mock
        n, seen = mt.party_hud.LAYOUT, []
        with mock.patch.object(mt.party_hud, "RED_BAR", "PaCoopBar_00", create=True), \
                mock.patch.object(mt.party_hud, "add_party", lambda d, bars=True: seen.append(bars) or d):
            for pack in ({"PaCoopBar_00.buil": [b""]}, {}):
                mt.pack_edit(mt.pause_menu.COMMON_ARCHIVE, n, {n: [b"seed"]}, None, pack)
        self.assertEqual(seen, [True, False])

    def test_the_hud_layout_a_seed_changed_gets_the_party_too(self):
        # (the seed's own counters on PlayerStatus_00: kept, with the other players' hearts made on each of its copies)
        n = mt.party_hud.LAYOUT
        with mock.patch.object(mt.party_hud, "add_party", lambda d, bars=True: d + b" + party"):
            got = mt.pack_edit(mt.pause_menu.COMMON_ARCHIVE, n, {n: [b"seed 1", b"seed 2"]}, [b"pack"])
        self.assertEqual(got, [b"seed 1 + party", b"seed 2 + party"])

    def test_a_layout_the_archive_holds_four_times_is_carried_too(self):
        # (the game's Common has each layout four times: the carry left those out, and Character Select's header was lost)
        game = bytes(range(200))
        his = bytearray(game)
        his[100] = 0xEE
        seed = b"grown" + game
        n = "MenuOverlay_00.buil"
        both = b"grown" + bytes(his)
        got = mt.carry_layouts({n: [game] * 4}, ("seed", {n: [seed] * 4}), [("cs", "cs", {n: [bytes(his)] * 4})],
                               lambda p: p == "cs")
        self.assertEqual(got, {n: ([both] * 4, ["seed", "cs"], [])})
        got = mt.carry_layouts({n: [game] * 4}, ("seed", {n: [seed]}), [("cs", "cs", {n: [bytes(his)] * 4})],
                               lambda p: p == "cs")
        self.assertEqual(got[n], ([bytes(his)] * 4, ["cs"], ["seed"]))   # (not combined: his, so his menu works)

    def test_carry_in_place_never_writes_into_an_added_copy_of_a_pane(self):
        # (a mod adds a copy of a part and changes the part itself: the game's bytes are then found once, at the copy)
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import test_snail_layout as tsl
        game = tsl.make_layout()
        rec = {p.name: p.record for p in mt.ui_pack.read_layout(game)[0]}["Pa_Src_00"]
        his = bytearray(game)
        struct.pack_into("<f", his, rec + 0x1c, 12.0)
        grown = mt.ui_pack.clone_part(game, "Pa_Src_00", "Pa_New_00")
        want = bytearray(grown)
        struct.pack_into("<f", want, rec + 0x1c, 12.0)
        got = mt.carry_in_place(game, bytes(his), grown)
        self.assertIn(got, (None, bytes(want)))      # (the part itself or nowhere)
        seed = bytearray(grown)
        struct.pack_into("<f", seed, rec + 0x20, 77.0)
        found = mt._place_of(game, rec + 0x1c, rec + 0x20, bytes(seed))
        self.assertIsNotNone(found)
        self.assertNotEqual(found, rec + 0x1c)       # (the search alone takes the copy)
        self.assertIsNone(mt.carry_in_place(game, bytes(his), bytes(seed)))

    def test_a_repaired_layout_still_takes_another_mods_changes(self):
        # (own_layouts writes a seed's damaged layout anew before the carry: what another mod changed in place in the
        # game's still finds its place in it, and the result is whole)
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import test_snail_layout as tsl
        n = "MenuOverlay_00.buil"
        game, seed = tsl.make_layout(), tsl.shared_list()   # (the seed's: grown, two parts with one list)
        mended, shared = mt.snail_layout.own_objects(seed)
        self.assertGreater(shared, 0)
        self.assertGreater(len(mended), len(game))
        at = game.index(struct.pack("<ff", 10.0, -5.0))     # (Pa_Src_00's place)
        self.assertEqual(mended.count(struct.pack("<ff", 10.0, -5.0)), 1)
        his = game[:at] + struct.pack("<f", 12.0) + game[at + 4:]
        got, kept, lost = mt.carry_layouts({n: [game]}, ("seed", {n: [mended]}), [("cs", "cs", {n: [his]})],
                                           lambda p: p == "cs")[n]
        self.assertEqual((kept, lost), (["seed", "cs"], []))
        self.assertEqual(got, [mended.replace(struct.pack("<ff", 10.0, -5.0), struct.pack("<ff", 12.0, -5.0))])
        self.assertEqual(mt.snail_layout.own_objects(got[0]), (got[0], 0))

    def test_two_mods_without_the_pack_are_merged_too(self):
        self.put_seed()
        shutil.rmtree(self.pack)
        self.assertEqual(self.merge()[0], 0)
        got = self.served_by(self.HAND)
        self.assertEqual((got["X.msbt"], got["Char.msbt"], got["Hdr.msbt"], got["A.msbt"]),
                         (b"seed X", b"mod only", b"mod header", b"game A"))
        seed_own = read(os.path.join(self.mods, self.HAND, mt.MEMBERS_KEEP, *MALS.split("/")))
        self.assertEqual(self.merge(romfs="")[0], 0)   # without the game's copy: said, no failure of the puppets
        self.assertTrue(any("Not merged without the game's own copy" in line for line in self.lines))
        # ... and what this start cannot merge is not left merged from an earlier one: the seed's own archive is back.
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", *MALS.split("/"))), seed_own)

    def test_a_seeds_player_packs_get_the_character_mods_and_the_packs_members(self):
        # ootrr-seed-merge (0.13.0): an OOTRR 0.9.0 seed always ships Player_Child and Player_Adult (the boots-hop
        # drop in AI/Player.scheduler.bootschange; Player_Base too with its Difficulty page) and wins them; the
        # Character Select mod's adult members were lost (only Player_Child was merged).
        sched = "AI/Player.scheduler.bootschange.module.ainb"
        cloth = "Phive/ClothParam/Player.phive__ClothParam.bgyml"
        anim = "Component/AnimationParam/Player.engine__component__AnimationParam.bgyml"
        ap = "Component/ActorParam/Player.engine__actor__ActorParam.bgyml"
        game = {sched: b"game hop", cloth: b"game cloth", anim: b"game anim", ap: b"game ap"}
        seeds = {}
        for age in ("Child", "Adult", "Base"):
            rel = f"Pack/Actor/Player_{age}.pack.zs"
            self.put(os.path.join(self.romfs, *rel.split("/")), self.archive(game))
            seeds[rel] = self.archive(dict(game, **{sched: b"seed no hop"}))
            self.put(os.path.join(self.mods, self.HAND, "romfs", *rel.split("/")), seeds[rel])
            if age != "Base":   # (Character Select ships the two player packs, not Player_Base)
                self.put(os.path.join(self.mod, "romfs", *rel.split("/")), self.archive(
                    dict(game, **{cloth: b"his cloth", anim: b"his anim", "Phive/ClothReaction/Mant.bgyml": b"his"})))
        child = "Pack/Actor/Player_Child.pack.zs"
        self.put(os.path.join(self.pack, "romfs", *child.split("/")), self.archive(
            dict(game, **{ap: b"ap with LiftableRef"})))
        # Player_Base: only the seed and the pack ship it. Outside PACK_ARCHIVES the puppet pack's own actor packs
        # stay out of the merge (PR #345 ACTOR_PACKS_NOTE; the real pack ships no Player_Base): the seed's whole pack.
        base = "Pack/Actor/Player_Base.pack.zs"
        self.put(os.path.join(self.pack, "romfs", *base.split("/")), self.archive(dict(game, **{ap: b"pack base ap"})))
        failed, fit = self.merge()
        self.assertEqual(failed, 0)

        def got(rel):
            raw = read(os.path.join(self.mods, self.HAND, "romfs", *rel.split("/")))
            return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        for rel in ("Pack/Actor/Player_Adult.pack.zs", child):
            g = got(rel)
            self.assertEqual(g[sched], b"seed no hop", rel)                  # the seed's own change stays
            self.assertEqual((g[cloth], g[anim], g["Phive/ClothReaction/Mant.bgyml"]),
                             (b"his cloth", b"his anim", b"his"), rel)     # Character Select's members are in
            self.assertEqual(read(os.path.join(self.mods, self.HAND, mt.MEMBERS_KEEP, *rel.split("/"))), seeds[rel])
        self.assertNotIn("Pack/Actor/Player_Adult.pack", fit)   # (no table entry for it in this fixture: no raise)
        self.assertEqual(got(child)[ap], b"ap with LiftableRef")              # row 419's pack member too
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", *base.split("/"))), seeds[base])
        mt.undo(self.mods, say=lambda line: None)                            # --undo: the seed's own packs back
        for rel, raw in seeds.items():
            self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", *rel.split("/"))), raw)

    def test_an_actor_pack_one_mod_ships_is_not_merged(self):
        rel = "Pack/Actor/Player_Adult.pack.zs"
        raw = self.archive({"a": b"seed"})
        self.put(os.path.join(self.mods, self.HAND, "romfs", *rel.split("/")), raw)
        self.assertEqual(mt.archives_of(os.path.join(self.dir, "missing")), [])
        self.merge()
        self.assertEqual(read(os.path.join(self.mods, self.HAND, "romfs", *rel.split("/"))), raw)

    def write_list(self, text):
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\n" + text)

    def test_the_other_mod_off_gone_or_moved_up_gives_the_winner_its_own_archive_back(self):
        seed = self.put_seed()
        shutil.rmtree(self.pack)
        seed_file = os.path.join(self.mods, self.HAND, "romfs", *MALS.split("/"))
        self.merge()
        self.assertNotEqual(read(seed_file), seed)
        self.write_list(f"on {self.HAND}\noff {self.MOD}\n")   # switched off in the Mods tab
        self.merge()
        self.assertEqual(read(seed_file), seed)
        self.assertFalse(os.path.exists(os.path.join(self.mods, self.HAND, mt.MEMBERS_KEEP)))
        self.write_list(f"on {self.HAND}\non {self.MOD}\n")
        self.merge()
        self.assertNotEqual(read(seed_file), seed)
        self.write_list(f"on {self.MOD}\non {self.HAND}\n")    # moved over the seed: the mod wins now
        self.merge()
        self.assertEqual(read(seed_file), seed)
        got = self.served_by(self.MOD)
        self.assertEqual((got["X.msbt"], got["Char.msbt"]), (b"seed X", b"mod only"))   # from the seed's own archive
        shutil.rmtree(os.path.join(self.mods, self.HAND))       # the seed taken out
        self.merge()
        self.assertEqual(read(os.path.join(self.mod, "romfs", *MALS.split("/"))), self.mod_raw)

    def test_the_layout_category_the_mod_wins_gets_co_ops_chat_window(self):
        # Row 356 (rc8): the pack's CoopTalk_00 (coop_talk.py) under Common was lost to Character Select's category
        # table (his four layouts): 'chat window: none (no CoopTalk_00 in the pack)', chat on the banner.
        cat = mt.CATEGORY_FILE
        screens = "RSDB/UIScreen.Product.111.rstbl.byml.zs"

        def table(d):
            return zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps(d))
        game = {"Common": ["ActionGuide_00", "MessageDialog_00", "SimpleInfo_00"], "Title": ["Title_00"]}
        self.put(os.path.join(self.romfs, *cat.split("/")), table(game))
        self.put(os.path.join(self.pack, "romfs", *cat.split("/")), table(
            {"Common": ["ActionGuide_00", "CoopTalk_00", "MessageDialog_00", "SimpleInfo_00"], "Title": ["Title_00"]}))
        his = {"Common": ["ActionGuide_00", "CharacterMenu_00", "MessageDialog_00", "SimpleInfo_00"],
               "Title": ["Title_00"]}
        his_raw = table(his)
        self.put(os.path.join(self.mod, "romfs", *cat.split("/")), his_raw)
        self.put(os.path.join(self.pack, "romfs", *screens.split("/")), table([{"Name": "CoopTalk_00"}]))
        self.put(os.path.join(self.mod, "romfs", *screens.split("/")), table([{"Name": "CharacterMenu_00"}]))
        self.put(os.path.join(self.pack, "coop_puppet.json"),
                 b'{"pause_menu": ["%s", "%s", "%s"]}' % (MALS.encode(), screens.encode(), cat.encode()))
        failed, _ = self.merge()
        self.assertEqual(failed, 0)   # (UIScreen is merge_rows' by row, not taken here as an archive)
        raw = read(os.path.join(self.mod, "romfs", *cat.split("/")))
        got = byml.loads(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        self.assertEqual(got["Common"], ["ActionGuide_00", "CharacterMenu_00", "CoopTalk_00", "MessageDialog_00",
                                         "SimpleInfo_00"])   # his kept, ours added in name order
        self.assertEqual(got["Title"], ["Title_00"])
        self.assertIn("Common/CoopTalk_00", next(l for l in self.lines if cat in l))
        self.merge()                                         # the next start: nothing new
        self.assertIn("already", next(l for l in self.lines if cat in l))
        mt.undo(self.mods, say=self.lines.append)            # --undo: his own table back
        self.assertEqual(read(os.path.join(self.mod, "romfs", *cat.split("/"))), his_raw)

    def test_a_seeds_menu_sequence_keeps_the_way_to_the_characters_page(self):
        # fix-ootrr-menu-3: an OOTRR seed that says order = "last" and Character Select each ship the - menu's sequence.
        # The seed's was served whole: L onto Characters went to a page nothing opens, and the menu took no button.
        from puppet_pack import ainb
        rel, page = "Sequence/MinusMenu.module.ainb", "CharacterMenu.module"
        his = menu_sequence(more=[page], links=[("items", page)], modules=[page + ".ainb"])
        seed_raw = menu_sequence(root="reload", more=["reload"], links=[("reload", "old")])
        seed = os.path.join(self.mods, "randomizer-S1")       # (by name after Character Select: its files win)
        path = os.path.join(seed, "romfs", *rel.split("/"))
        self.put(os.path.join(self.romfs, *rel.split("/")), menu_sequence())
        self.put(os.path.join(self.mod, "romfs", *rel.split("/")), his)
        self.put(path, seed_raw)
        failed, _ = self.merge()
        self.assertEqual(failed, 0, self.lines)
        got = ainb.read_sequence(read(path))
        by_name = {n["name"]: (g, n) for g, n in got.nodes.items()}
        self.assertEqual(sorted(by_name), sorted(["old", "items", "reload", page]))
        self.assertEqual(got.commands[0][2], by_name["reload"][0])                     # the seed's start
        self.assertEqual([x[0] for x in by_name["items"][1]["links"][ainb.TRANSITION]], [by_name[page][0]])
        self.assertIn(page + ".ainb", [m[0] for m in got.modules])
        self.assertTrue(any(line.startswith("Menus: the game reads ") and rel in line for line in self.lines), self.lines)
        self.assertEqual(read(mt.mod_original(seed, rel)), seed_raw)
        merged = read(path)
        self.merge()                                          # the next start: nothing new
        self.assertEqual(read(path), merged)
        mt.undo(self.mods, say=self.lines.append)             # --undo: its own file back
        self.assertEqual(read(path), seed_raw)

    def test_merge_sequence_rules(self):
        from puppet_pack import ainb
        game = menu_sequence()
        page = menu_sequence(more=["page"], links=[("items", "page")])
        self.assertEqual(ainb.merge_sequence(page, game, [game, page]), (page, 0))   # nothing new: as it was
        two, put = ainb.merge_sequence(page, game, [menu_sequence(more=["shop"], links=[("items", "shop")])])
        self.assertEqual(put, 1)                                                      # both add a way: both stay
        self.assertEqual([len(n["links"][ainb.TRANSITION]) for n in ainb.read_sequence(two).nodes.values()
                          if n["name"] == "items"], [2])
        with self.assertRaises(ainb.AinbError):                                       # two starts: neither is guessed
            ainb.merge_sequence(menu_sequence(root="a", more=["a"]), game, [menu_sequence(root="b", more=["b"])])
        with self.assertRaises(ainb.AinbError):
            ainb.read_sequence(game + b"more")

    def test_the_sound_lists_the_mod_wins_get_each_puppets_voice_list(self):
        # fix-puppet-voices-0144 (owner, 0.14.3: every other player spoke with Link's voice): Character Select ships
        # its own BarslistPack and wins it, so the puppets' rows named lists the game never had ('sound list
        # Player_Adult_V33' while the game read his file). The pack's lists go into his copy, his own stay.
        bl = "Sound/ResourceListPack/BarslistPack.Product.111.byml.zs"

        def table(d):
            return zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps(d))
        link = {"Bars": ["Player.bars", "Player_Adult.bars"]}
        game = {"BarslistTable": {"Player_Adult": link, "Npc": {"Bars": ["Npc.bars"]}}, "LargeBars": {"Player.bars": 0}}
        self.put(os.path.join(self.romfs, *bl.split("/")), table(game))
        his = {"BarslistTable": {"Player_Adult": link, "Npc": {"Bars": ["Npc.bars"]},
                                 "Player_Adult_V02": {"Bars": ["PlayerVoice_Adult_Saria.bars", "Player.bars", "Player_Adult.bars"]},
                                 "His_Own": {"Bars": ["his.bars"]}},
               "LargeBars": {"Player.bars": 0}}
        his_raw = table(his)
        self.put(os.path.join(self.mod, "romfs", *bl.split("/")), his_raw)
        v02 = {"Bars": ["CoopVoice_Adult_Custom_Saria.bars", "Player.bars", "Player_Adult.bars"]}
        v33 = {"Bars": ["CoopVoice_Adult_Hylia_Man_Spry.bars", "Player.bars", "Player_Adult.bars"]}
        ours = {"BarslistTable": dict(his["BarslistTable"], Player_Adult_V02=v02, Player_Adult_V33=v33, CoopPuppet_Adult=link),
                "LargeBars": {"Player.bars": 0}}
        self.put(os.path.join(self.pack, "romfs", *bl.split("/")), table(ours))
        failed, _ = self.merge()
        self.assertEqual(failed, 0)

        def served():
            raw = read(os.path.join(self.mod, "romfs", *bl.split("/")))
            return byml.loads(zstandard.ZstdDecompressor().decompressobj().decompress(raw))["BarslistTable"]
        got = served()
        self.assertEqual(got["Player_Adult_V33"], v33)        # a puppet's own voice list: now in the served table
        self.assertEqual(got["CoopPuppet_Adult"], link)       # Link's puppets: a list the mod's hook leaves alone
        self.assertEqual(got["Player_Adult_V02"], v02)        # the pack's voice (his own voice files the kit deleted)
        self.assertEqual(got["His_Own"], {"Bars": ["his.bars"]})
        self.assertEqual(got["Player_Adult"], link)
        line = next(l for l in self.lines if bl in l)
        self.assertTrue(line.startswith("Voices: the game reads ") and "sound lists" in line, line)
        self.assertIn("Player_Adult_V33", line)
        # The pack is made from his own copy, not the merged one (build.py character_voices, the kit's hash).
        self.assertEqual(read(mt.mod_original(self.mod, bl)), his_raw)
        self.merge()                                         # the next start: nothing new
        self.assertIn("already", next(l for l in self.lines if bl in l))
        self.assertEqual(served()["Player_Adult_V33"], v33)
        mt.undo(self.mods, say=self.lines.append)            # --undo: his own table back
        self.assertEqual(read(os.path.join(self.mod, "romfs", *bl.split("/"))), his_raw)
        self.assertEqual(mt.mod_original(self.mod, bl), os.path.join(self.mod, "romfs", *bl.split("/")))

    def test_sound_lists_not_merged_without_the_games_copy_say_the_voices(self):
        bl = "Sound/ResourceListPack/BarslistPack.Product.111.byml.zs"
        raw = zstandard.ZstdCompressor(write_content_size=True).compress(byml.dumps({"BarslistTable": {}}))
        self.put(os.path.join(self.mod, "romfs", *bl.split("/")), raw)
        self.put(os.path.join(self.pack, "romfs", *bl.split("/")), raw)
        failed, _ = self.merge()
        self.assertEqual(failed, 1)
        line = next(l for l in self.lines if bl in l)
        self.assertIn("speak with Link's voice", line)

    def test_merge_barslist_rules(self):
        same = {"Bars": ["Player.bars"]}
        game = byml.dumps({"BarslistTable": {"A": same, "B": same}})
        win = byml.dumps({"BarslistTable": {"A": same, "B": {"Bars": ["win.bars"]}}})
        near = byml.dumps({"BarslistTable": {"A": {"Bars": ["near.bars"]}, "B": {"Bars": ["near.bars"]},
                                             "N": {"Bars": ["near.bars"]}}})
        far = byml.dumps({"BarslistTable": {"N": {"Bars": ["far.bars"]}, "F": {"Bars": ["far.bars"]}}})
        pack = byml.dumps({"BarslistTable": {"B": {"Bars": ["pack.bars"]}, "A": same}})
        data, put = mt.merge_barslist(win, game, [near, far, pack], pack_last=True)
        got = byml.loads(data)["BarslistTable"]
        self.assertEqual(got["A"], {"Bars": ["near.bars"]})   # the winner had the game's: the nearer mod's
        self.assertEqual(got["B"], {"Bars": ["pack.bars"]})   # the pack's list wins over the winner's change
        self.assertEqual(got["N"], {"Bars": ["near.bars"]})   # two mods: the nearer one's
        self.assertEqual(got["F"], {"Bars": ["far.bars"]})
        self.assertEqual(sorted(put), ["BarslistTable/A", "BarslistTable/B", "BarslistTable/F", "BarslistTable/N"])
        self.assertEqual(mt.merge_barslist(win, game, [win], pack_last=False), (win, []))   # nothing new: as it was
        data, _ = mt.merge_barslist(win, game, [near], pack_last=False)
        self.assertEqual(byml.loads(data)["BarslistTable"]["B"], {"Bars": ["win.bars"]})   # the winner's change stays

    def test_the_pack_that_wins_gets_the_mods_members(self):
        os.rename(self.mod, os.path.join(self.mods, "a-menu-mod"))
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\n")   # (not named by the list, and under contents/ by name: the pack wins)
        self.assertEqual(self.merge()[0], 0)
        got = self.served_by(PACK)
        self.assertEqual((got["Char.msbt"], got["Hdr.msbt"], got["Coop.msbt"]),
                         (b"mod only", b"pack header", b"pack only"))

    def put_save_warp(self):
        """(a seed whose System page has a Save Warp button of its own, Pa_Button_05: its messages; the pack's have
        co-op's words under every name its button can have)"""
        from test_ui_pack import make_msbt
        pm = mt.pause_menu
        words = [("Pa_System_00-Pa_Button_04-T_Btn_00", "Title Screen")]
        game = {pm.PAGES_MSG: make_msbt(words)}
        ours = pm.button_labels({pm.BUTTON_LABELS[0]: "Longshot Settings"})
        self.put(os.path.join(self.romfs, *MALS.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *MALS.split("/")), self.archive(
            {pm.PAGES_MSG: ui_pack.add_labels(game[pm.PAGES_MSG], ours)}))
        self.put(os.path.join(self.mod, "romfs", *MALS.split("/")), self.archive(
            {pm.PAGES_MSG: make_msbt(words + [(pm.BUTTON_LABELS[0], "Save Warp")])}))

    def check_save_warp(self, served):
        pm = mt.pause_menu
        text = mt.msbt.read(served[pm.PAGES_MSG]).text
        self.assertEqual([text(n) for n in pm.BUTTON_LABELS],
                         [["Save Warp"], ["Longshot Settings"], ["Longshot Settings"]])
        self.assertNotIn("A label both changed", "\n".join(self.lines))

    def test_a_seeds_own_system_button_keeps_its_words_when_the_seed_wins(self):
        self.put_save_warp()
        self.assertEqual(self.merge()[0], 0)
        self.check_save_warp(self.served_by(os.path.relpath(self.mod, self.mods)))

    def test_a_seeds_own_system_button_keeps_its_words_when_the_pack_wins(self):
        self.pack_wins_common()
        self.put_save_warp()
        self.assertEqual(self.merge_strip()[0], 0)
        self.check_save_warp(self.served_by(PACK))

    def test_co_ops_words_made_on_a_seeds_messages_leave_its_button_alone(self):
        from test_ui_pack import make_msbt
        pm = mt.pause_menu
        d = make_msbt([(pm.BUTTON_LABELS[0], "Save Warp")])
        text = mt.msbt.read(mt.pack_edit(MALS, pm.PAGES_MSG, {pm.PAGES_MSG: [d]})[0]).text
        self.assertEqual([text(n) for n in pm.BUTTON_LABELS[:2]], [["Save Warp"], ["Longshot Settings"]])

    def pack_wins_common(self):
        """(the pack wins UI/Layout2Archive/Common over a mod that changed the - strip too: Longshot 4's profile
        listing coop-puppet last, the owner's 0.14.1 rc)"""
        os.rename(self.mod, os.path.join(self.mods, "a-menu-mod"))
        self.mod = os.path.join(self.mods, "a-menu-mod")
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\n")   # (not named by the list, and under contents/ by name: the pack wins)
        common = mt.pause_menu.COMMON_ARCHIVE
        game = {"PlusMenu_00.buil": b"game pages", "MenuOverlay_00.buil": b"game strip", "Y.buil": b"game Y"}
        self.put(os.path.join(self.romfs, *common.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": b"game strip+tabs+page", "Y.buil": b"pack Y"})))
        self.put(os.path.join(self.mod, "romfs", *common.split("/")), self.archive(
            dict(game, **{"MenuOverlay_00.buil": b"his strip", "Y.buil": b"his Y", "His.buil": b"his only"})))
        self.put(os.path.join(self.pack, "coop_puppet.json"),
                 b'{"pause_menu": ["%s", "%s"]}' % (MALS.encode(), common.encode()))
        return common

    def merge_strip(self):
        from unittest import mock
        with mock.patch.object(mt.pause_menu, "shown_page", lambda pages: ((pages, 1.0), (2.0, 3.0))), \
                mock.patch.object(mt.pause_menu, "add_tab", lambda d: d + b"+tabs"), \
                mock.patch.object(mt.pause_menu, "add_minus_page", lambda d, place, size: d + b"+page"):
            return self.merge()

    def test_the_pack_that_wins_common_makes_its_strip_on_the_mods_strip(self):
        # fix-map-tab-missing-0142 (owner, 0.14.1 rc: the Map tab missing from the - strip, L/R still reached the Map
        # page): the pack won Common, so "Both changed MenuOverlay_00.buil: coop-puppet's kept" served the pack's strip
        # without Character Select's header (the strip's slot 3, the Map once his Characters fills slot 0, hidden).
        common = self.pack_wins_common()
        failed, _ = self.merge_strip()
        self.assertEqual(failed, 0)
        got = self.served_by(PACK, common)
        self.assertEqual(got["MenuOverlay_00.buil"], b"his strip+tabs+page")   # his header, then co-op's tabs
        self.assertEqual(got["Y.buil"], b"pack Y")                            # no co-op edit of it: the pack's
        self.assertEqual(got["His.buil"], b"his only")
        line = next(l for l in self.lines if common in l)
        self.assertIn("Both changed MenuOverlay_00.buil: co-op's part made on a-menu-mod's (both kept).", line)
        self.assertIn("Both changed Y.buil: %s's kept (the other mod's change of it is missing)." % PACK, line)
        self.assertNotIn("co-op part of it is missing", line)
        self.merge_strip()                                                     # the next start: nothing new
        self.assertIn("already", next(l for l in self.lines if common in l))
        self.assertEqual(self.served_by(PACK, common)["MenuOverlay_00.buil"], b"his strip+tabs+page")
        mt.undo(self.mods, say=self.lines.append)   # --undo: the pack's own strip back
        raw = read(os.path.join(self.pack, "romfs", *common.split("/")))
        self.assertEqual(sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))["MenuOverlay_00.buil"],
                         b"game strip+tabs+page")

    def test_a_kit_merged_before_with_the_pack_winning_merges_again_once(self):
        # (the owner's profiles: stamp 'coop-members 4' over the pack's strip alone; the start after this fix
        # merges again from the kept copy)
        common = self.pack_wins_common()
        self.merge_strip()
        served = os.path.join(self.pack, "romfs", *common.split("/"))
        stamp = os.path.join(self.pack, mt.MEMBERS_KEEP, *common.split("/")) + ".txt"
        text = read(stamp).decode("utf-8")
        self.assertTrue(text.startswith(mt.MEMBERS_HEAD + "\n"))
        got = self.served_by(PACK, common)
        old = sarc.write([(n, d) for n, d in sorted(dict(got, **{"MenuOverlay_00.buil": b"game strip+tabs+page"}).items())],
                         data_align=16)
        old_raw = zstandard.ZstdCompressor().compress(old)
        self.put(served, old_raw)
        lines = text.split("\n")
        lines[0] = "coop-members 4"
        lines[1] = f"out {os.path.relpath(served, self.mods).replace(os.sep, '/')} {len(old_raw)} {mt.fnv64_bytes(old_raw)}"
        with open(stamp, "wb") as f:
            f.write("\n".join(lines).encode("utf-8"))
        self.merge_strip()
        self.assertFalse(any(common in l and "already" in l for l in self.lines))
        self.assertEqual(self.served_by(PACK, common)["MenuOverlay_00.buil"], b"his strip+tabs+page")

    def test_the_pack_that_wins_the_title_makes_its_rows_on_the_seeds_title(self):
        # (the same case on the Title archive: "Both changed Title_00.buil: coop-puppet's kept" dropped a seed's
        # title change, its Randomizer logo line)
        from unittest import mock
        tm = mt.title_menu
        self.pack_wins_common()
        title = tm.TITLE_ARCHIVE
        game = {tm.TITLE_LAYOUT: b"game title", "Z.buil": b"game Z"}
        self.put(os.path.join(self.romfs, *title.split("/")), self.archive(game))
        self.put(os.path.join(self.pack, "romfs", *title.split("/")), self.archive(
            dict(game, **{tm.TITLE_LAYOUT: b"game title+rows"})))
        self.put(os.path.join(self.pack, "coop_puppet.json"), b'{"pause_menu": ["%s", "%s", "%s"]}' % (
            MALS.encode(), mt.pause_menu.COMMON_ARCHIVE.encode(), title.encode()))
        self.put(os.path.join(self.mod, "romfs", *title.split("/")), self.archive(
            dict(game, **{tm.TITLE_LAYOUT: b"seed title"})))
        with mock.patch.object(tm, "has_keys", lambda d: False), \
                mock.patch.object(tm, "add_menu", lambda d: d + b"+rows"):
            self.assertEqual(self.merge_strip()[0], 0)
        self.assertEqual(self.served_by(PACK, title)[tm.TITLE_LAYOUT], b"seed title+rows")
        line = next(l for l in self.lines if title in l)
        self.assertIn("Both changed %s: co-op's part made on a-menu-mod's (both kept)." % tm.TITLE_LAYOUT, line)



class BootSpeedTest(unittest.TestCase):
    """speed-game-boot-0144: a later start (every file merged at an earlier one) asked Windows os.path.isfile for every
    archive of every mod in both of merge_members' steps (36771 calls, 32 of 40 s in one player's mods folder), and
    hashed every stamped file again in pure Python. Now one listing a folder, and a kept hash for an unchanged file."""

    MOD = MergeMembersTest.MOD
    setUp = MergeMembersTest.setUp
    tearDown = MergeMembersTest.tearDown
    put = staticmethod(MergeMembersTest.put)
    archive = staticmethod(MergeMembersTest.archive)
    merge = MergeMembersTest.merge
    served = MergeMembersTest.served

    def test_a_later_start_lists_each_mod_once_not_a_question_a_file(self):
        for m in range(30):   # (mods of their own archives: each one mod's only, nothing to merge)
            for k in range(6):
                self.put(os.path.join(self.mods, f"extra-{m:02d}", "romfs", "Mals", f"EU{m:02d}{k}.Product.100.sarc.zs"),
                         b"x")
        self.assertEqual(self.merge()[0], 0)
        real = os.path.isfile
        with mock.patch.object(mt.os.path, "isfile", side_effect=real) as asked:
            failed, _ = self.merge()
        self.assertEqual(failed, 0)
        self.assertIn("already", self.lines[0])
        self.assertEqual(self.served()["A.msbt"], b"pack A")
        # (before: 180 archives x 32 mods x 2 steps; now the game's copies and the kept files only)
        self.assertLess(asked.call_count, 60, asked.call_count)

    def test_the_listing_sees_every_write_this_tool_makes(self):
        base = os.path.join(self.mod, "romfs")
        new = os.path.join(base, "Mals", "New.Product.100.sarc.zs")
        with mt.tree_index():
            self.assertTrue(mt.tree_has(base, MALS))
            self.assertFalse(mt.tree_has(base, "Mals/New.Product.100.sarc.zs"))
            mt.write_atomic(new, b"n")
            self.assertTrue(mt.tree_has(base, "Mals/New.Product.100.sarc.zs"))
            with mt.tree_index():   # (an inner block shares the outer listing)
                self.assertTrue(mt.tree_has(base, "Mals/New.Product.100.sarc.zs"))
            mt.replace_settled(new, new + ".moved")
            self.assertFalse(mt.tree_has(base, "Mals/New.Product.100.sarc.zs"))
            self.assertTrue(mt.remove_settled(os.path.join(base, "Mals")))
            self.assertFalse(mt.tree_has(base, MALS))
        self.assertIsNone(mt._TREES)
        self.assertFalse(mt.tree_has(base, MALS))   # (outside the block: the file system itself)

    def test_a_kept_hash_is_used_only_for_the_same_file(self):
        path = os.path.join(self.dir, "t.bin")
        self.put(path, b"abcd")
        want = mt.fnv64_bytes(b"abcd")
        mt.hashes_load(self.dir)
        try:
            self.assertEqual(mt.fnv64(path), (want, 4))
            mt.hashes_save()
            self.assertTrue(os.path.isfile(os.path.join(self.dir, mt.HASHES_FILE)))
            mt.hashes_load(self.dir)
            with mock.patch.object(mt, "fnv64_bytes", side_effect=AssertionError("read again")):
                self.assertEqual(mt.fnv64(path), (want, 4))   # the next run: not read
            st = os.stat(path)
            with open(path, "r+b") as f:   # (same size, same file, a new write time)
                f.write(b"wxyz")
            os.utime(path, ns=(st.st_atime_ns, st.st_mtime_ns + 1_000_000))
            self.assertEqual(mt.fnv64(path), (mt.fnv64_bytes(b"wxyz"), 4))
            mt.write_atomic(path, b"0123")   # (this tool's write: a new file)
            self.assertEqual(mt.fnv64(path), (mt.fnv64_bytes(b"0123"), 4))
            with open(os.path.join(self.dir, mt.HASHES_FILE), "wb") as f:
                f.write(b"\xff\xfe broken")
            mt.hashes_load(self.dir)   # (a broken file: no hashes, no error)
            self.assertEqual(mt._hashes["known"], {})
        finally:
            mt._hashes.update(path=None, known={}, changed=False)

    def test_without_a_run_nothing_is_kept(self):
        path = os.path.join(self.dir, "t.bin")
        self.put(path, b"abcd")
        self.assertEqual(mt.fnv64(path), (mt.fnv64_bytes(b"abcd"), 4))
        self.assertEqual(mt._hashes["known"], {})


class SnailCustomizeTest(MergeMembersTest):
    """0.11.9: co-op's customization in Character Select's Customize screen: its message file gets the placeholders
    the module writes co-op's words through (Coop_Custom_00..12), its own messages kept."""

    def test_his_customize_messages_get_the_placeholders(self):
        from puppet_pack import msbt
        from test_ui_pack import make_msbt
        his = make_msbt([("T_Label_00", "Hair Color"), ("T_Val_00_00", "Default")])
        self.mod_raw = self.archive(dict(self.game, **{"Hdr.msbt": b"mod header", mt.SNAIL_MSG: his}))
        self.put(os.path.join(self.mod, "romfs", *MALS.split("/")), self.mod_raw)
        failed, _ = self.merge()
        self.assertEqual(failed, 0)
        got = msbt.read(self.served()[mt.SNAIL_MSG])
        self.assertEqual(got.text("T_Label_00"), ["Hair Color"])   # (his own kept)
        for i in range(mt.SNAIL_SLOTS):
            self.assertEqual(got.text("Coop_Custom_%02d" % i), [mt.SNAIL_PLACEHOLDER])
        self.assertIn("placeholders", self.lines[0])
        self.merge()                                               # the next start: nothing new
        self.assertIn("already", self.lines[0])

    def test_his_picker_names_are_made_readable(self):
        # (menu-customize-01113: his model ids, "Gerudo_GEN_002", were the labels under his icons; charsel_names.py)
        from puppet_pack import charsel_names, msbt
        from test_ui_pack import make_msbt
        his = make_msbt([("T_Slot_000", "Link"), ("T_CellName_000", "Link"), ("T_Slot_001", "Goron_GON_001"),
                         ("T_CellName_001", "Goron_GON_001")])
        self.mod_raw = self.archive(dict(self.game, **{"Hdr.msbt": b"mod header", charsel_names.PICKER_MSG: his}))
        self.put(os.path.join(self.mod, "romfs", *MALS.split("/")), self.mod_raw)
        failed, _ = self.merge()
        self.assertEqual(failed, 0)
        got = msbt.read(self.served()[charsel_names.PICKER_MSG])
        self.assertEqual((got.text("T_Slot_001"), got.text("T_CellName_001")), (["Goron"], ["Goron"]))
        self.assertEqual(got.text("T_Slot_000"), ["Link"])
        self.merge()                                               # the next start: nothing new
        self.assertIn("already", self.lines[0])

    def test_without_his_customize_screen_nothing_is_added(self):
        failed, _ = self.merge()
        self.assertEqual(failed, 0)
        self.assertNotIn(mt.SNAIL_MSG, self.served())


class SnailKeysTest(unittest.TestCase):
    """menu-customize-01113: his Customize screen's Y and A as the game's guide keys (two hidden PaGuideKey_00 parts on
    the footer's line, their words and button letters in his message file); the title then drops its worded hints."""

    # (his layout's shape: RootPane > N_All_00 > N_Custom_00 > N_Mark_00 > Pa_MarkL_00, then his overlay after it)
    TREE = [("RootPane", -1), ("N_All_00", 0), ("N_Custom_00", 1), ("T_Head_00", 2), ("N_Mark_00", 2),
            ("Pa_MarkL_00", 4), ("P_Overlay_00", 0)]

    def entries(self):
        from test_ui_pack import make_layout, make_msbt
        return [(mt.SNAIL_LAYOUT, make_layout(self.TREE, {"Pa_MarkL_00": ("PaCharacterKey_00", [])})),
                (mt.SNAIL_MSG, make_msbt([("T_Head_00", "Customize")])), ("Other.buil", b"other")]

    def test_two_hidden_guide_keys_on_the_footer_line_with_their_messages(self):
        from puppet_pack import msbt
        out, changed = mt.add_snail_keys(self.entries())
        self.assertTrue(changed)
        got = dict(out)
        d = got[mt.SNAIL_LAYOUT]
        panes, _ = ui_pack.read_layout(d)
        names = [p.name for p in panes]
        self.assertEqual(names[-2:], ["Pa_CoopKeyY_00", "Pa_CoopKeyA_00"])
        self.assertEqual(ui_pack.part_layouts(d)[-2:], [("Pa_CoopKeyY_00", "PaGuideKey_00"),
                                                         ("Pa_CoopKeyA_00", "PaGuideKey_00")])
        root = names.index("RootPane")
        for p in panes[-2:]:
            self.assertEqual(struct.unpack_from("<I", d, p.record + 0x28)[0], root)
            self.assertEqual(struct.unpack_from("<I", d, p.record + 0x38)[0] & 1, 0)   # (stored hidden)
        xs = [struct.unpack_from("<ff", d, p.record + 0x1c) for p in panes[-2:]]
        self.assertEqual(xs, [(1510.0, -1018.0), (1050.0, -1018.0)])
        m = msbt.read(got[mt.SNAIL_MSG])
        self.assertEqual(m.text("Pa_CoopKeyY_00-T_Icon_00"), ["\ue043"])
        self.assertEqual(m.text("Pa_CoopKeyY_00-T_Guide_00"), ["Next page"])
        self.assertEqual(m.text("Pa_CoopKeyA_00-T_Icon_00"), ["\ue040"])
        self.assertEqual(m.text("Pa_CoopKeyA_00-T_Guide_00"), ["Fine-tune"])
        self.assertEqual(m.text("T_Head_00"), ["Customize"])   # (his own kept)
        self.assertEqual(got["Other.buil"], b"other")
        again, changed = mt.add_snail_keys(out)                      # (the next start: nothing new)
        self.assertFalse(changed)
        self.assertEqual(again, out)

    def test_a_layout_without_his_key_part_is_left_alone(self):
        from test_ui_pack import make_layout
        d = make_layout([("RootPane", -1), ("N_All_00", 0)], {})
        out, changed = mt.add_snail_keys([(mt.SNAIL_LAYOUT, d)])
        self.assertEqual((out, changed), ([(mt.SNAIL_LAYOUT, d)], False))


class MessageLabelsTest(unittest.TestCase):
    """Row 224: Character Select's - menu tab read 'msgnotfound' (and his page crashed). His messages are only in USen
    and EUen: every other language's archive the game reads (the pack's, a seed's) lacked them. And a message file two
    mods change was taken whole from one, the other's labels lost (the pack's - menu labels too, when he gave it)."""

    MOD = "OoT Character Select"
    SEED = "OoT_Randomizer_0123456789abcdef"   # (sorts after him: it wins)
    US = "Mals/USen.Product.110.sarc.zs"
    FR = "Mals/EUfr.Product.110.sarc.zs"
    OV = "LayoutMsg/MenuOverlay_00.msbt"
    PM = "LayoutMsg/PlusMenu_00.msbt"
    CM = "LayoutMsg/CharacterMenu_00.msbt"

    def setUp(self):
        from test_ui_pack import make_msbt
        self.msbt = make_msbt
        self.dir = tempfile.mkdtemp(prefix="merge_tables_labels_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        self.pack = os.path.join(self.mods, *PACK.split("/"))
        self.mod = os.path.join(self.mods, self.MOD)
        self.words = {self.US: ("Items", "Save"), self.FR: ("Objets", "Sauvegarder")}
        for rel, (cat, save) in self.words.items():
            self.put(os.path.join(self.romfs, *rel.split("/")), self.archive(self.game(rel)))
            self.put(os.path.join(self.pack, "romfs", *rel.split("/")), self.archive({
                self.OV: make_msbt([("Pa_Category_00", cat), ("Coop_Minus_00", "Co-op")], encoding=1),
                self.PM: make_msbt([("Save", save), ("Coop_Live_00", "....")], encoding=1)}))
        self.put(os.path.join(self.pack, "coop_puppet.json"),
                 ('{"pause_menu": ["%s", "%s"]}' % (self.US, self.FR)).encode())
        self.put(os.path.join(self.mod, "romfs", *self.US.split("/")), self.archive({
            self.OV: make_msbt([("Pa_Category_00", "Items"), ("Characters", "Characters")], encoding=1),
            self.PM: make_msbt([("Save", "Save")], encoding=1),
            self.CM: make_msbt([("T_Title_00", "Characters")], encoding=1)}))
        self.lines = []

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def game(self, rel):
        cat, save = self.words[rel]
        return {self.OV: self.msbt([("Pa_Category_00", cat)], encoding=1),
                self.PM: self.msbt([("Save", save)], encoding=1)}

    put = staticmethod(MergeMembersTest.put)
    archive = staticmethod(MergeMembersTest.archive)

    def served(self, mod_path, rel):
        from puppet_pack import msbt
        raw = read(os.path.join(mod_path, "romfs", *rel.split("/")))
        files = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))
        return {n: dict((k, "".join(x for x in v if isinstance(x, str))) for k, v in msbt.read(d).rows())
                for n, d in files.items()}

    def merge(self):
        self.lines = []
        return mt.merge_members(self.mods, self.romfs, self.lines.append)

    def test_a_language_he_does_not_ship_gets_his_english_messages(self):
        fr_own = read(os.path.join(self.pack, "romfs", *self.FR.split("/")))
        self.assertEqual(self.merge()[0], 0)
        fr = self.served(self.pack, self.FR)   # (the pack's EUfr: the one the game reads in French)
        self.assertEqual(fr[self.OV]["Pa_Category_00"], "Objets")    # the game's French words stay
        self.assertEqual(fr[self.OV]["Characters"], "Characters")    # his tab's label, in his English
        self.assertEqual(fr[self.OV]["Coop_Minus_00"], "Co-op")      # the pack's own
        self.assertEqual(fr[self.CM]["T_Title_00"], "Characters")    # his page's message file
        self.assertEqual(fr[self.PM]["Save"], "Sauvegarder")
        line = next(l for l in self.lines if self.FR in l)
        self.assertIn("OoT Character Select: no archive in this language, its English messages taken", line)
        us = self.served(self.mod, self.US)    # (his USen wins: the pack's labels in it, his kept)
        self.assertEqual((us[self.OV]["Characters"], us[self.OV]["Coop_Minus_00"], us[self.PM]["Coop_Live_00"]),
                         ("Characters", "Co-op", "...."))
        self.merge()                                                 # the next start: nothing new
        self.assertTrue(all("already" in l for l in self.lines if "Menus:" in l))
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(read(os.path.join(self.pack, "romfs", *self.FR.split("/"))), fr_own)

    def tree(self, top):
        """Every file under top: {path under top: bytes}."""
        out = {}
        for dirpath, _, names in os.walk(top):
            for n in names:
                p = os.path.join(dirpath, n)
                out[os.path.relpath(p, top).replace(os.sep, "/")] = read(p)
        return out

    def test_every_start_gives_the_same_bytes_whatever_the_order_of_the_languages(self):
        # His English archive (USen) stands in for the language he has none of (EUfr) and is itself merged with the
        # pack's members. The pack lists EUfr first, so a pass merged EUfr from his USen before USen was merged:
        # the next start read the merged USen, and merged EUfr again with other bytes (CNzh and EUde: -352 B).
        self.put(os.path.join(self.pack, "coop_puppet.json"),
                 ('{"pause_menu": ["%s", "%s"]}' % (self.FR, self.US)).encode())
        before = self.tree(os.path.join(self.mods, self.MOD))
        fresh = os.path.join(self.dir, "fresh_mods")
        shutil.copytree(self.mods, fresh)
        shutil.copytree(self.mods, os.path.join(self.dir, "fresh_other_order"))
        self.assertEqual(self.merge()[0], 0)
        first = self.tree(self.mods)
        self.assertNotEqual(first, self.tree(fresh))   # (the merge wrote something)
        self.merge()
        self.assertTrue(all("already" in l for l in self.lines if "Menus:" in l), self.lines)
        self.assertEqual(self.tree(self.mods), first)   # the second start: not one byte moved
        self.merge()
        self.assertEqual(self.tree(self.mods), first)
        self.assertEqual(mt.merge_members(fresh, self.romfs, lambda line: None)[0], 0)
        self.assertEqual(self.tree(fresh), first)       # a fresh run gives the settled bytes at once
        # The other order (USen first) must give the same bytes: the stand-in is his own, never what a pass wrote.
        other = os.path.join(self.dir, "fresh_other_order")
        self.put(os.path.join(other, *PACK.split("/"), "coop_puppet.json"),
                 ('{"pause_menu": ["%s", "%s"]}' % (self.US, self.FR)).encode())
        self.assertEqual(mt.merge_members(other, self.romfs, lambda line: None)[0], 0)
        got, want = self.tree(other), dict(first)
        for tree in (got, want):
            tree.pop("/".join(PACK.split("/") + ["coop_puppet.json"]), None)
        self.assertEqual(got, want)
        self.assertEqual(self.served(os.path.join(self.mods, self.MOD), self.US)[self.OV]["Coop_Minus_00"], "Co-op")
        # The kept original is what stands in, also when his English was merged at an earlier start.
        fr = self.served(self.pack, self.FR)
        self.assertEqual((fr[self.OV]["Characters"], fr[self.OV]["Pa_Category_00"]), ("Characters", "Objets"))
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(self.tree(os.path.join(self.mods, self.MOD)), before)   # --undo: his own files back

    def test_a_message_file_three_mods_change_keeps_each_ones_labels(self):
        for rel in (self.US, self.FR):     # a seed: every language, a label of its own in the pause menu's file
            cat, save = self.words[rel]
            self.put(os.path.join(self.mods, self.SEED, "romfs", *rel.split("/")), self.archive({
                self.OV: self.msbt([("Pa_Category_00", cat)], encoding=1),
                self.PM: self.msbt([("Save", save), ("Warp", "Warp")], encoding=1)}))
        self.assertEqual(self.merge()[0], 0)
        for rel in (self.US, self.FR):
            got = self.served(os.path.join(self.mods, self.SEED), rel)
            self.assertEqual(got[self.OV]["Characters"], "Characters")   # his (given before the pack's: kept)
            self.assertEqual(got[self.OV]["Coop_Minus_00"], "Co-op")     # the pack's: was lost after his
            self.assertEqual((got[self.PM]["Warp"], got[self.PM]["Coop_Live_00"]), ("Warp", "...."))
            self.assertEqual(got[self.CM]["T_Title_00"], "Characters")
        self.assertEqual(self.served(os.path.join(self.mods, self.SEED), self.FR)[self.OV]["Pa_Category_00"], "Objets")

    def test_a_label_two_mods_changed_stays_the_nearer_ones_and_is_named(self):
        self.put(os.path.join(self.mods, self.SEED, "romfs", *self.US.split("/")), self.archive({
            self.OV: self.msbt([("Pa_Category_00", "Seed items")], encoding=1),
            self.PM: self.msbt([("Save", "Save")], encoding=1)}))
        self.put(os.path.join(self.mod, "romfs", *self.US.split("/")), self.archive({
            self.OV: self.msbt([("Pa_Category_00", "His items"), ("Characters", "Characters")], encoding=1),
            self.PM: self.msbt([("Save", "Save")], encoding=1)}))
        self.merge()
        got = self.served(os.path.join(self.mods, self.SEED), self.US)
        self.assertEqual((got[self.OV]["Pa_Category_00"], got[self.OV]["Characters"]), ("Seed items", "Characters"))
        self.assertTrue(any("A label both changed, the nearer mod's kept: " + self.OV + " Pa_Category_00" in l
                            for l in self.lines))

    def test_attributes_travel_with_the_labels(self):
        size = 4
        def atr(*xs):
            return (b"ATR1", struct.pack("<II", len(xs), size) + b"".join(xs))
        game = self.msbt([("A", "a")], encoding=1, extra=[atr(b"\1\0\0\0")])
        base = self.msbt([("A", "a"), ("B", "b")], encoding=1, extra=[atr(b"\1\0\0\0", b"\2\0\0\0")])
        theirs = self.msbt([("A", "a"), ("C", "c")], encoding=1, extra=[atr(b"\1\0\0\0", b"\3\0\0\0")])
        out, clash = mt.merge_msbt(base, game, theirs)
        self.assertEqual(clash, [])
        header, sects, have, texts = mt.ui_pack.read_msbt(out)
        self.assertEqual(sorted(have), ["A", "B", "C"])
        self.assertEqual(mt._msbt_attrs(sects)[1][have["C"]], b"\3\0\0\0")
        self.assertEqual(mt.merge_msbt(base, game, base)[0], base)   # nothing to add: the same bytes
        with self.assertRaises(ValueError):
            mt.merge_msbt(b"not a message file", game, theirs)


class SelfModelsTest(unittest.TestCase):
    """Row 202: Character Select's own Link models win Model/Player_<Age>; each copy gets co-op's own tunic names, in
    the old top folder and under contents/ alike, so whichever wins your Link names your own tunic textures."""

    def setUp(self):
        from puppet_pack import tunic
        self.tunic = tunic
        self.dir = tempfile.mkdtemp(prefix="merge_tables_models_")
        self.mods = os.path.join(self.dir, "mods")
        self.pack = os.path.join(self.mods, *PACK.split("/"))
        own = tunic.tile_name("green", tunic.SELF_LETTER)
        self.put(os.path.join(self.pack, "romfs", "Tex", own + ".bntx.zs"), b"own tile")
        self.child = b"FRES" + bytes(12) + b"Angin_Tile_A_Alb\x00Angin_Tile_A_Dark_Alb\x00Mt_Cloth_Parts_Player_Child_Alb\x00"
        self.adult = b"FRES" + bytes(12) + b"Angin_Tile_A_Alb\x00Mt_Vest_Player_Adult_Alb\x00"
        self.top = os.path.join(self.mods, "OoT Character Select")
        self.under = os.path.join(self.mods, "contents", "0400486024DEC000", "OoT Character Select UI")
        for m in (self.top, self.under):
            self.put(os.path.join(m, "romfs", "Model", "Player_Child.Player_Child.bfres"), b"")   # (not the .zs)
            self.put(os.path.join(m, "romfs", *mt.SELF_MODELS["Child"].split("/")), self.child)
            self.put(os.path.join(m, "romfs", *mt.SELF_MODELS["Adult"].split("/")), self.adult)
        self.lines = []

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def model(self, mod, age):
        return read(os.path.join(mod, "romfs", *mt.SELF_MODELS[age].split("/")))

    def test_every_copy_names_your_own_tunic_textures_and_undo_puts_them_back(self):
        t = self.tunic
        own_tile = t.tile_name("green", t.SELF_LETTER).encode() + b"\x00"
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        for m in (self.top, self.under):   # (both: whichever wins, your Link names yours)
            child, adult = self.model(m, "Child"), self.model(m, "Adult")
            self.assertIn(own_tile, child)
            self.assertNotIn(b"Angin_Tile_A_Alb\x00", child)
            self.assertIn(t.dark_name("green", t.SELF_LETTER).encode() + b"\x00", child)
            self.assertNotIn(b"Mt_Cloth_Parts_Player_Child_Alb\x00", child)   # (the child's extra too)
            self.assertIn(own_tile, adult)
            self.assertNotIn(b"Mt_Vest_Player_Adult_Alb\x00", adult)
            self.assertEqual(len(child), len(self.child))                      # (the same length: its size entry holds)
            self.assertEqual(read(os.path.join(m, mt.MODELS_KEEP, *mt.SELF_MODELS["Child"].split("/"))), self.child)
        self.assertEqual(len(self.lines), 4)
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)   # the next start: nothing
        self.assertEqual(self.lines, [])
        mt.undo(self.mods, say=self.lines.append)                                      # --undo: theirs back
        for m in (self.top, self.under):
            self.assertEqual(self.model(m, "Child"), self.child)
            self.assertEqual(self.model(m, "Adult"), self.adult)
            self.assertFalse(os.path.isdir(os.path.join(m, mt.MODELS_KEEP)))

    def test_a_start_stopped_between_the_model_and_its_stamp_leaves_undo_the_mods_own_model(self):
        # (the stamp is written before the model, as the tables': stopped in between, the model is still the mod's own)
        target = os.path.join(self.top, "romfs", *mt.SELF_MODELS["Child"].split("/"))
        stamp = os.path.join(self.top, mt.MODELS_KEEP, *mt.SELF_MODELS["Child"].split("/")) + ".txt"
        with stopped_at(target, stamp, nth=2) as seen:   # (the second of the two writes)
            self.assertGreaterEqual(mt.merge_self_models(self.mods, "", self.lines.append), 1)
        self.assertEqual(len(seen), 2)
        mt.merge_self_models(self.mods, "", self.lines.append)   # (the next start does it again)
        self.assertIn(self.tunic.tile_name("green", self.tunic.SELF_LETTER).encode() + b"\x00", self.model(self.top, "Child"))
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(self.model(self.top, "Child"), self.child)

    def test_a_new_copy_of_the_mod_is_done_again_from_its_own(self):
        mt.merge_self_models(self.mods, "", self.lines.append)
        newer = self.child.replace(b"FRES", b"FRES", 1) + b"new\x00"
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Child"].split("/")), newer)
        self.lines = []
        mt.merge_self_models(self.mods, "", self.lines.append)
        self.assertEqual(len(self.lines), 1)
        self.assertEqual(read(os.path.join(self.top, mt.MODELS_KEEP, *mt.SELF_MODELS["Child"].split("/"))), newer)
        self.assertTrue(self.model(self.top, "Child").endswith(b"new\x00"))

    def assert_put_back(self, warned=0):
        for m in (self.top, self.under):
            self.assertEqual(self.model(m, "Child"), self.child)
            self.assertEqual(self.model(m, "Adult"), self.adult)
            self.assertFalse(os.path.isdir(os.path.join(m, mt.MODELS_KEEP)))
        self.assertEqual(len(self.lines), 2 + warned)   # (one line a mod, and a warning a mod when the pack is on)
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)   # (the next start: the warnings)
        self.assertEqual(len(self.lines), warned)

    def test_the_pack_off_puts_every_mods_own_models_back(self):
        # (their copies named co-op's own tunic textures, which no mod has with the pack off: never left so)
        mt.merge_self_models(self.mods, "", self.lines.append)
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\noff %s\n" % PACK)
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        self.assert_put_back()

    def test_the_pack_gone_puts_every_mods_own_models_back(self):
        mt.merge_self_models(self.mods, "", self.lines.append)
        shutil.rmtree(self.pack)
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        self.assert_put_back()

    def test_your_own_tunic_textures_gone_puts_every_mods_own_models_back(self):
        mt.merge_self_models(self.mods, "", self.lines.append)
        os.remove(os.path.join(self.pack, "romfs", "Tex",
                               self.tunic.tile_name("green", self.tunic.SELF_LETTER) + ".bntx.zs"))
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        self.assert_put_back(warned=2)   # (row 265: the pack on without them, each mod's Link models named)
        self.assertTrue(all("none of your own tunic textures" in l and "self_tunic.py" in l for l in self.lines))

    def test_the_pack_off_keeps_a_model_changed_since(self):
        # (a new copy of the mod since the start that named it: its own, never the old kept one over it)
        mt.merge_self_models(self.mods, "", self.lines.append)
        newer = self.child + b"new\x00"
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Child"].split("/")), newer)
        shutil.rmtree(self.pack)
        mt.merge_self_models(self.mods, "", self.lines.append)
        self.assertEqual(self.model(self.top, "Child"), newer)
        self.assertEqual(self.model(self.top, "Adult"), self.adult)
        self.assertFalse(os.path.isdir(os.path.join(self.top, mt.MODELS_KEEP)))

    def test_nothing_without_your_own_tunic_textures_in_the_pack(self):
        os.remove(os.path.join(self.pack, "romfs", "Tex",
                               self.tunic.tile_name("green", self.tunic.SELF_LETTER) + ".bntx.zs"))
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        self.assertEqual(self.model(self.top, "Child"), self.child)
        # Row 265: said, a line for each mod whose Link models win (the lane proof had Character Select's own model
        # and a pack whose start never put your tunic textures in: the tunic stayed the model's green, silently)
        self.assertEqual(len(self.lines), 2)
        self.assertTrue(any("OoT Character Select has its own " + mt.SELF_MODELS["Child"] + ", " +
                            mt.SELF_MODELS["Adult"] in l for l in self.lines))

    def test_no_word_about_a_mod_without_link_models_or_with_the_pack_off(self):
        os.remove(os.path.join(self.pack, "romfs", "Tex",
                               self.tunic.tile_name("green", self.tunic.SELF_LETTER) + ".bntx.zs"))
        for m in (self.top, self.under):
            for rel in mt.SELF_MODELS.values():
                os.remove(os.path.join(m, "romfs", *rel.split("/")))
        mt.merge_self_models(self.mods, "", self.lines.append)
        self.assertEqual(self.lines, [])
        shutil.rmtree(self.pack)   # (no pack: nothing of yours to name, nothing said)
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Child"].split("/")), self.child)
        mt.merge_self_models(self.mods, "", self.lines.append)
        self.assertEqual(self.lines, [])

    def keep_of(self, mod, age):
        return os.path.join(mod, mt.MODELS_KEEP, *mt.SELF_MODELS[age].split("/"))

    def test_a_model_that_names_your_own_tunic_textures_already_is_left_and_its_game_names_kept(self):
        # (row 606 candidate A: an earlier start's output, its stamp and kept copy lost: a mod folder copied, a move)
        mt.merge_self_models(self.mods, "", self.lines.append)
        done = {m: (self.model(m, "Child"), self.model(m, "Adult")) for m in (self.top, self.under)}
        for m in (self.top, self.under):
            shutil.rmtree(os.path.join(m, mt.MODELS_KEEP))
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        self.assertEqual(self.lines, [])   # (no "could not be given", no line at all)
        for m in (self.top, self.under):
            self.assertEqual((self.model(m, "Child"), self.model(m, "Adult")), done[m])   # (nothing written)
            self.assertEqual(read(self.keep_of(m, "Child")), self.child)   # (the game's names kept, not our output)
            self.assertEqual(read(self.keep_of(m, "Adult")), self.adult)
            self.assertTrue(os.path.isfile(self.keep_of(m, "Child") + ".txt"))
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)   # (the second start: silent)
        self.assertEqual(self.lines, [])
        mt.undo(self.mods, say=self.lines.append)   # (--undo: the mod's own names back, never co-op's left)
        for m in (self.top, self.under):
            self.assertEqual(self.model(m, "Child"), self.child)
            self.assertEqual(self.model(m, "Adult"), self.adult)
            self.assertFalse(os.path.isdir(os.path.join(m, mt.MODELS_KEEP)))

    def own_tunic_mod(self):
        # (row 606 candidate B, proven: an OOTRR 0.9.1 app seed with a tunic colour names its own Link tile)
        for m in (self.top, self.under):
            shutil.rmtree(os.path.join(m, "romfs"))
        child = self.child.replace(b"Angin_Tile_A_Alb\x00", b"Angin_Tile_L_Alb\x00")
        adult = self.adult.replace(b"Angin_Tile_A_Alb\x00", b"Angin_Tile_L_Alb\x00")
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Child"].split("/")), child)
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Adult"].split("/")), adult)
        return child, adult

    def test_a_model_with_its_own_tunic_textures_is_said_once_plainly(self):
        child, adult = self.own_tunic_mod()
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        self.assertEqual(len(self.lines), 1)   # (one line for the mod, both models in it)
        self.assertIn("OoT Character Select's Link wears its own tunic textures", self.lines[0])
        self.assertIn(mt.SELF_MODELS["Child"], self.lines[0])
        self.assertIn(mt.SELF_MODELS["Adult"], self.lines[0])
        self.assertNotIn("could not", self.lines[0])
        self.assertEqual((self.model(self.top, "Child"), self.model(self.top, "Adult")), (child, adult))
        self.assertFalse(os.path.isfile(self.keep_of(self.top, "Child")))   # (no kept copy: nothing renamed)
        self.assertFalse(os.path.isfile(self.keep_of(self.top, "Adult")))
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)   # (the second start: silent)
        self.assertEqual(self.lines, [])
        newer = child + b"new\x00"   # (a changed file: said again)
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Child"].split("/")), newer)
        mt.merge_self_models(self.mods, "", self.lines.append)
        self.assertEqual(len(self.lines), 1)
        self.assertIn(mt.SELF_MODELS["Child"], self.lines[0])
        self.assertNotIn(mt.SELF_MODELS["Adult"], self.lines[0])
        self.lines = []
        mt.undo(self.mods, say=self.lines.append)   # (--undo: the files as they are, the stamps gone, nothing said)
        self.assertEqual((self.model(self.top, "Child"), self.model(self.top, "Adult")), (newer, adult))
        self.assertFalse(os.path.isdir(os.path.join(self.top, mt.MODELS_KEEP)))
        self.assertFalse(any("Link's colours" in l for l in self.lines))

    def test_the_line_of_own_tunic_textures_is_no_problem_line(self):
        import importlib.util
        here = os.path.dirname(os.path.abspath(__file__))
        path = os.path.join(here, "..", "..", "release", "kit", "linux-longshot", "scripts", "problem_report.py")
        spec = importlib.util.spec_from_file_location("problem_report_606", path)
        pr = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(pr)
        self.own_tunic_mod()
        mt.merge_self_models(self.mods, "", self.lines.append)
        self.assertFalse(pr.is_problem("[hos sead::MainThread] coop: merge: " + self.lines[0]))
        self.assertTrue(pr.is_problem("[hos sead::MainThread] coop: merge: Your Link's colours: X's Model/a could not be "
                                      "given co-op's own tunic names (expected 1..1): with it on, your Link's tunic "
                                      "colour does not change."))   # (a real failure stays counted)

    def test_a_model_naming_the_tunic_texture_twice_gets_your_names_in_both_and_undo_puts_them_back(self):
        # fix-tunic-names-count-0144 (rows 1438/1466: a mod's Player_Adult named 'Angin_Tile_A_Alb' twice, "expected
        # 1..1 ... found 2", and the whole start merge read as failed): each string-table entry of the name is renamed
        entry = lambda s: struct.pack("<H", len(s)) + s.encode() + b"\x00"
        twice = b"FRES" + bytes(12) + entry("Angin_Tile_A_Alb") + entry("Mt_Vest_Player_Adult_Alb") + bytes(2) + \
            entry("Angin_Tile_A_Alb")
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Adult"].split("/")), twice)
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        adult = self.model(self.top, "Adult")
        own = self.tunic.tile_name("green", self.tunic.SELF_LETTER).encode() + b"\x00"
        self.assertEqual(adult.count(own), 2)
        self.assertNotIn(b"Angin_Tile_A_Alb\x00", adult)
        self.assertEqual(len(adult), len(twice))
        self.assertFalse(any("could not be given" in l or "kept as the mod ships it" in l for l in self.lines))
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(self.model(self.top, "Adult"), twice)

    def test_a_model_this_cannot_rename_is_kept_said_once_and_no_failure(self):
        import importlib.util
        here = os.path.dirname(os.path.abspath(__file__))
        path = os.path.join(here, "..", "..", "release", "kit", "linux-longshot", "scripts", "problem_report.py")
        spec = importlib.util.spec_from_file_location("problem_report_tunic_count", path)
        pr = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(pr)
        twice = self.child + b"Angin_Tile_A_Alb\x00"   # (two copies, neither a string-table entry: not readable)
        self.put(os.path.join(self.top, "romfs", *mt.SELF_MODELS["Child"].split("/")), twice)
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        said = [l for l in self.lines if "kept as the mod ships it" in l]
        self.assertEqual(len(said), 1)
        self.assertIn("OoT Character Select's " + mt.SELF_MODELS["Child"], said[0])
        self.assertFalse(pr.is_problem("[hos sead::MainThread] coop: merge: " + said[0]))
        self.assertEqual(self.model(self.top, "Child"), twice)   # (the mod's own, untouched)
        self.lines = []
        self.assertEqual(mt.merge_self_models(self.mods, "", self.lines.append), 0)
        self.assertFalse(any("kept as the mod ships it" in l for l in self.lines))   # (the next start: silent)
        mt.undo(self.mods, say=self.lines.append)
        self.assertEqual(self.model(self.top, "Child"), twice)


class MergeGameDataUnderContentsTest(MergeGameDataTest):
    """The saved values list, both mods under contents/<title id>/ (player report 259)."""
    CS = "contents/0400486024DEC000/OoT Character Select"
    HAND = "contents/0400486024DEC000/OoT_Randomizer_0123456789abcdef"


class MergeMembersUnderContentsTest(MergeMembersTest):
    """The menu archives, the winning mod under contents/<title id>/ beside the pack (player report 259)."""
    MOD = "contents/0400486024DEC000/zz-voices"


@unittest.skipIf(zstandard is None, "needs zstandard")
class OtherActorsTest(unittest.TestCase):
    """Row 506 (chubblex, 0.13.2: crash entering Goron City): a seed made on ootrando.com (zz_OOTRR-CUSTOM) adds
    Obj_Rando_BrokenRock_A_01, the game's rock with 11 Components for 9, sized near the game's 6,728: the table the game
    reads gets the room (other_actor_fit), in the winner's managed copy or, when our seed wins, in the pack's own table."""

    setUp, tearDown, say, path, put_table, table, mark_ours, run_merge = (
        MergeTablesTest.setUp, MergeTablesTest.tearDown, MergeTablesTest.say, MergeTablesTest.path,
        MergeTablesTest.put_table, MergeTablesTest.table, MergeTablesTest.mark_ours, MergeTablesTest.run_merge)

    PARENT = "Work/Actor/WallCrack.engine__actor__ActorParam.gyml"
    GAME_AP = "Actor/Obj_BrokenRock_A_01.engine__actor__ActorParam.bgyml"
    RANDO_AP = "Actor/Obj_Rando_BrokenRock_A_01.engine__actor__ActorParam.bgyml"
    PUPPET = "Puppet/new.bfres"

    def ap(self, n):
        return byml.dumps({"$parent": self.PARENT, "Components": {f"C{i}": f"Work/Component/X{i}.gyml" for i in range(n)}})

    def put_pack(self, folder, actor, members):
        d = os.path.join(folder, "Pack", "Actor")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, actor + ".pack.zs"), "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(sarc.write(members)))

    def put_game(self):
        self.put_pack(self.romfs, "Obj_BrokenRock_A_01", {self.GAME_AP: self.ap(9)})
        t = rstb.Rstb(by_crc={rstb.Rstb.crc(self.GAME_AP): 6728})
        p = os.path.join(self.romfs, "System", "Resource", NAME)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(t.dumps()))

    def put_seed(self, name, entry=6728):
        self.put_table(name, {rstb.Rstb.crc(self.RANDO_AP): entry})
        self.put_pack(self.path(name, "romfs"), "Obj_Rando_BrokenRock_A_01", {self.RANDO_AP: self.ap(11)})

    def need(self):
        return 6728 + 2 * (len(self.ap(11)) - len(self.ap(9))) + 0x1000

    def files(self):
        out = {}
        for d, _, fs in os.walk(self.mods):
            for f in fs:
                out[os.path.relpath(os.path.join(d, f), self.mods)] = read(os.path.join(d, f))
        return out

    def test_a_site_seed_that_wins_gets_the_room_in_its_merged_table(self):
        self.put_game()
        self.put_table(PACK, {1: 100}, {self.PUPPET: 77})
        self.put_seed("zz_OOTRR-CUSTOM")
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table("zz_OOTRR-CUSTOM").get(self.RANDO_AP), self.need())
        self.assertIn(f"Size tables: zz_OOTRR-CUSTOM: 1 files of its actors given more room ({self.RANDO_AP} 6728 -> "
                      f"{self.need()}).", self.lines)
        # The next start: the cache, no pack read, the merge already done.
        before = self.files()
        real = mt.size_guard.other_shorts
        mt.size_guard.other_shorts = lambda *a: self.fail("scanned again")
        try:
            self.assertEqual(self.run_merge(), 0)
        finally:
            mt.size_guard.other_shorts = real
        self.assertTrue(any("already" in l for l in self.lines), self.lines)
        self.assertEqual(self.files(), before)
        # A seed made again with the room: nothing raised, the cache read again.
        self.put_seed("zz_OOTRR-CUSTOM", entry=self.need() + 10)
        self.run_merge()
        self.assertEqual(self.table("zz_OOTRR-CUSTOM").get(self.RANDO_AP), self.need() + 10)
        self.assertFalse(any("given more room" in l for l in self.lines), self.lines)

    def test_our_seed_wins_the_room_goes_into_the_pack_table_only(self):
        self.put_game()
        self.put_table(PACK, {1: 100}, {self.PUPPET: 77})
        self.put_seed("aaa-site")            # (a hand-put seed under the pack: not the winner)
        self.put_table("randomizer-1", {1: 100})
        self.mark_ours("randomizer-1")
        site = read(self.path("aaa-site", "romfs", "System", "Resource", NAME))
        self.assertEqual(self.run_merge(), 0)
        self.assertEqual(self.table(PACK).get(self.RANDO_AP), self.need())
        self.assertEqual(self.table(PACK).get(self.PUPPET), 77)
        self.assertEqual(read(self.path("aaa-site", "romfs", "System", "Resource", NAME)), site)  # (never written)
        self.assertFalse(os.path.exists(self.path("aaa-site", mt.KEEP_DIR)))
        seed_stamp = read(self.path("randomizer-1", mt.KEEP_DIR, mt.STAMP))
        # The site seed taken out: the pack's own table back, our seed's stamp as it was (not made again).
        shutil.rmtree(self.path("aaa-site"))
        self.run_merge()
        self.assertIsNone(self.table(PACK).get(self.RANDO_AP))
        self.assertFalse(os.path.exists(self.path(PACK, mt.KEEP_DIR, NAME)))
        self.assertFalse(os.path.exists(os.path.join(self.mods, mt.OTHER_ACTORS_FILE)))
        # (the pack named in our seed's stamp as it shipped, before and after: the raise never makes the seed again)
        pack_in = [l for l in seed_stamp.split(b"\n") if l.startswith(b"in contents/")]
        self.assertEqual(len(pack_in), 1)
        self.assertIn(pack_in[0], read(self.path("randomizer-1", mt.KEEP_DIR, mt.STAMP)).split(b"\n"))

    def test_our_seeds_table_does_not_change_the_fit_or_its_key(self):
        # fix-rando-players-0142: a seed made again beside the raised pack table holds the raise; read as one of the
        # tables, it made the fit empty and the pack's table flip back at the next start (the seed stale again).
        self.put_game()
        self.put_table(PACK, {1: 100}, {self.PUPPET: 77})
        self.put_seed("zz_OOTRR-CUSTOM")
        self.put_table("randomizer-1", {1: 100})
        self.mark_ours("randomizer-1")
        order = [("zz_OOTRR-CUSTOM", self.path("zz_OOTRR-CUSTOM")), ("randomizer-1", self.path("randomizer-1")),
                 (PACK, self.path(PACK))]
        codec = mt.Codec(self.romfs)
        cache = os.path.join(self.mods, mt.OTHER_ACTORS_FILE)
        fit = mt.other_actor_fit(self.mods, self.romfs, order, codec, self.say)
        self.assertEqual(fit, {NAME: {self.RANDO_AP: self.need()}})
        key = read(cache).split(b"\n")[1]
        # The seed made again with the raised entry: the same fit, the same key (from the cache, nothing scanned).
        self.put_table("randomizer-1", {1: 100, rstb.Rstb.crc(self.RANDO_AP): self.need()})
        os.remove(cache)
        self.assertEqual(mt.other_actor_fit(self.mods, self.romfs, order, codec, self.say), fit)
        self.assertEqual(read(cache).split(b"\n")[1], key)

    def test_the_pack_that_wins_writes_the_same_table_after_a_seed_refresh(self):
        # fix-rando-players-0142 (owner's rc-0141-3 home: Character Select, the seed, then the pack last): two merges
        # with the seed made again between them write the same pack table (it was 28 then 25 entries made larger).
        self.put_game()
        self.put_table(PACK, {1: 100}, {self.PUPPET: 77})
        self.put_seed("zz_OOTRR-CUSTOM")
        self.put_table("randomizer-1", {1: 100})
        self.mark_ours("randomizer-1")
        order = [("zz_OOTRR-CUSTOM", self.path("zz_OOTRR-CUSTOM")), ("randomizer-1", self.path("randomizer-1")),
                 (PACK, self.path(PACK))]
        real = mt.mods_on
        mt.mods_on = lambda root: list(order)
        try:
            self.assertEqual(self.run_merge(), 0)
            first = read(self.path(PACK, "romfs", "System", "Resource", NAME))
            self.assertEqual(self.table(PACK).get(self.RANDO_AP), self.need())
            # The seed made again beside the pack's table as the game reads it now (the raised entry in it).
            self.put_table("randomizer-1", {1: 100, rstb.Rstb.crc(self.RANDO_AP): self.need()})
            self.assertEqual(self.run_merge(), 0)
            self.assertEqual(read(self.path(PACK, "romfs", "System", "Resource", NAME)), first)
            self.assertEqual(self.run_merge(), 0)
            self.assertEqual(read(self.path(PACK, "romfs", "System", "Resource", NAME)), first)
        finally:
            mt.mods_on = real

    def test_a_broken_pack_is_left_out_and_the_start_goes_on(self):
        # (review-504 s9: a SARC cut short inside a valid zstd frame raised struct.error out of the start)
        self.put_game()
        self.put_table(PACK, {1: 100}, {self.PUPPET: 77})
        self.put_seed("zz_OOTRR-CUSTOM")
        d = self.path("zz_OOTRR-CUSTOM", "romfs", "Pack", "Actor")
        whole = sarc.write({self.RANDO_AP: self.ap(11)})
        with open(os.path.join(d, "Obj_Broken.pack.zs"), "wb") as f:
            f.write(zstandard.ZstdCompressor(write_content_size=True).compress(whole[:30]))
        self.assertEqual(self.run_merge(), 0)
        self.assertTrue(any("Obj_Broken.pack.zs could not be read" in l for l in self.lines), self.lines)
        self.assertEqual(self.table("zz_OOTRR-CUSTOM").get(self.RANDO_AP), self.need())   # (the good pack still checked)

    def test_without_other_actor_packs_nothing_new_is_written(self):
        # Our pack and our seed only (every 0.13.3 player without such a seed): stamps byte-identical to a merge
        # without the guard, no cache file, no new line.
        self.put_game()
        self.put_table(PACK, {1: 100}, {self.PUPPET: 77})
        self.put_pack(self.path(PACK, "romfs"), "CoopPuppet", {self.PUPPET: b"x" * 50})
        self.put_table("randomizer-1", {1: 90})
        self.mark_ours("randomizer-1")
        self.put_pack(self.path("randomizer-1", "romfs"), "Obj_Rando_BrokenRock_A_01", {self.RANDO_AP: self.ap(11)})
        real = mt.other_actor_fit
        mt.other_actor_fit = lambda *a, **k: {}
        try:
            self.run_merge()
        finally:
            mt.other_actor_fit = real
        before = self.files()
        self.run_merge()
        self.assertEqual(self.files(), before)
        self.assertEqual(self.lines, ["Size tables: randomizer-1 has the other mods' entries already (merged at an "
                                      "earlier start)."])
        self.assertFalse(os.path.exists(os.path.join(self.mods, mt.OTHER_ACTORS_FILE)))

    def test_an_other_mod_with_room_changes_no_stamp(self):
        self.put_game()
        self.put_table(PACK, {1: 100}, {self.PUPPET: 77})
        self.put_seed("zz_OOTRR-CUSTOM", entry=self.need())
        real = mt.other_actor_fit
        mt.other_actor_fit = lambda *a, **k: {}
        try:
            self.run_merge()
        finally:
            mt.other_actor_fit = real
        stamp = read(self.path("zz_OOTRR-CUSTOM", mt.KEEP_DIR, mt.STAMP))
        self.run_merge()
        self.assertEqual(read(self.path("zz_OOTRR-CUSTOM", mt.KEEP_DIR, mt.STAMP)), stamp)
        self.assertTrue(any("already" in l for l in self.lines), self.lines)


@unittest.skipIf(zstandard is None, "needs zstandard")
class RandoSeedOverlayTest(unittest.TestCase):
    """Player report 393 (0.12.0, a seed made on the Mods tab, then the Insert menu's Restart now): the seed's romfs won
    the actor table (no CoopPuppet_* rows: the others invisible) and the menus' layout and message archives (the
    Characters tab read MsgNotFound / ???), over Character Select and the puppet pack. The whole start merge, as the game
    runs it at that restart (host/mods.c coop_start_merge: merge_tables.py --in-game) and as the kit's start runs it
    after Update-KitRandoSeeds built the seed again (a new folder: no stamps), on a seed that ships its own copy of every
    file the two share: the rows, the members and the marks the module checks (coop_rando RowsMergedByKit, KitKeptCopy
    for OutsideLayouts) must all be there, with the seed's own changes kept."""

    SEED = "randomizer-AUEVJ9CN-open-4e21a872"
    CS = "OoT Character Select"
    COMMON = "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.blarc.zs"
    CATEGORY = "UI/LayoutArchiveCategory.Product.100.byml.zs"

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_tables_rando_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        os.makedirs(os.path.join(self.mods, "oot-remake-randomizer"))   # (the control folder: no romfs, not a mod)
        self.game_rows = [{"__RowId": "Npc_Mido", "Heap": 1}, {"__RowId": "Player_Child", "Heap": 2}]
        self.game_mals = {"Item.msbt": b"game items", "Hint.msbt": b"game hints", "Pause.msbt": b"game pause"}
        self.game_common = {"PlusMenu_00.buil": b"game pages", "Logo_00.buil": b"game logo", "Y.buil": b"game Y"}
        self.game_category = {"Common": ["Logo_00", "PlusMenu_00"]}
        self.put_game()
        self.put_pack()
        self.put_cs()
        self.seed_raw = self.put_seed()
        # The Mods tab's list after the seed was made: the seed first (it wins), then his mod, then the pack.
        self.put(os.path.join(self.mods, mt.LIST_FILE),
                 f"coop-mods 1\non {self.SEED}\non {self.CS}\non {PACK}\n".encode("utf-8"))

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    @staticmethod
    def zs(data):
        return zstandard.ZstdCompressor(write_content_size=True).compress(data)

    @staticmethod
    def unzs(data):
        return zstandard.ZstdDecompressor().decompressobj().decompress(data)

    def mod(self, name, *rel):
        return os.path.join(self.mods, *name.split("/"), *rel)

    def file(self, name, rel):
        return self.mod(name, "romfs", *rel.split("/"))

    def put_files(self, root, rows, mals, common, category):
        self.put(os.path.join(root, "RSDB", AI), self.zs(byml.dumps(rows)))
        self.put(os.path.join(root, *MALS.split("/")), self.zs(sarc.write(mals, data_align=16)))
        self.put(os.path.join(root, *self.COMMON.split("/")), self.zs(sarc.write(common, data_align=16)))
        self.put(os.path.join(root, *self.CATEGORY.split("/")), self.zs(byml.dumps(category)))

    def put_sizes(self, name, size):
        keys = [f"RSDB/{AI[:-3]}", MALS[:-3], self.COMMON[:-3], self.CATEGORY[:-3]]
        t = rstb.Rstb(by_crc={rstb.Rstb.crc(k): size for k in keys})
        self.put(self.file(name, f"System/Resource/{NAME}"), self.zs(t.dumps()))

    def put_game(self):
        self.put_files(self.romfs, self.game_rows, self.game_mals, self.game_common, self.game_category)

    def put_pack(self):
        root = self.mod(PACK, "romfs")
        self.put_files(root, self.game_rows + [{"__RowId": "CoopPuppet_Child_Red", "Heap": 3}],
                       dict(self.game_mals, **{"Pause.msbt": b"pack pause", "Coop.msbt": b"pack co-op labels"}),
                       dict(self.game_common, **{"CoopTab_00.buil": b"pack tab", "Y.buil": b"pack Y"}),
                       {"Common": ["CoopTab_00", "Logo_00", "PlusMenu_00"]})
        self.put(self.mod(PACK, "coop_puppet.json"),
                 ('{"pause_menu": ["%s", "%s", "%s"]}' % (MALS, self.COMMON, self.CATEGORY)).encode("utf-8"))
        self.put_sizes(PACK, 5000)

    def put_cs(self):
        root = self.mod(self.CS, "romfs")
        self.put_files(root, self.game_rows + [{"__RowId": "Snail_Npc", "Heap": 4}],
                       dict(self.game_mals, **{"Char.msbt": b"his characters"}),
                       dict(self.game_common, **{"CharSelect_00.buil": b"his page"}),
                       {"Common": ["CharSelect_00", "Logo_00", "PlusMenu_00"]})
        self.put_sizes(self.CS, 5000)

    def put_seed(self):
        """A seed as OOTRR builds it (from the game's files, not the pack's), with the game's own mark (coop-rando.txt)."""
        root = self.mod(self.SEED, "romfs")
        self.put_files(root, [{"__RowId": "Npc_Mido", "Heap": 9}, {"__RowId": "Player_Child", "Heap": 2},
                              {"__RowId": "Rando_Item", "Heap": 5}],
                       dict(self.game_mals, **{"Item.msbt": b"seed items"}),
                       dict(self.game_common, **{"Logo_00.buil": b"seed logo"}),
                       {"Common": ["Logo_00", "PlusMenu_00", "RandoLogo_00"]})
        self.put_sizes(self.SEED, 6000)
        self.put(self.mod(self.SEED, mt.SEED_MARK), b"open\n")
        self.put(self.mod(self.SEED, "coop-seed.txt"), b"AUEVJ9CN\n")
        return {rel: read(self.file(self.SEED, rel)) for rel in (f"RSDB/{AI}", MALS, self.COMMON, self.CATEGORY)}

    def restart_merge(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = mt.main(["--mods", self.mods, "--romfs", self.romfs, "--in-game"])
        return code, out.getvalue()

    def served_members(self, rel):
        return sarc.read(self.unzs(read(self.file(self.SEED, rel))))

    def stamp_names_live(self, kept_dir, rel, kept_rel=None):
        """KitKeptCopy's rule: the kept copy counts while its stamp's `out` (or `prev`) line names the live file."""
        live = mt.file_line(self.mods, self.file(self.SEED, rel))
        kept = os.path.join(self.mod(self.SEED, kept_dir), *(kept_rel or rel).split("/"))
        self.assertTrue(os.path.isfile(kept), kept)
        stamp = read(kept + ".txt").decode("utf-8")
        return f"\nout {live}\n" in stamp or f"\nprev {live}\n" in stamp

    def assert_served_is_merged(self):
        # Rows: the pack's puppets and his row join the seed's own (its changed Mido stays), and the module's mark names
        # the table the game reads and the pack's, by FNV-1a 64 (RowsMergedByKit; else OutsideActorRows: no puppets).
        rows = {r["__RowId"]: r for r in byml.loads(self.unzs(read(self.file(self.SEED, f"RSDB/{AI}"))))}
        self.assertEqual(set(rows), {"Npc_Mido", "Player_Child", "Rando_Item", "CoopPuppet_Child_Red", "Snail_Npc"})
        self.assertEqual(rows["Npc_Mido"]["Heap"], 9)
        seed_ai, pack_ai = self.file(self.SEED, f"RSDB/{AI}"), self.file(PACK, f"RSDB/{AI}")
        self.assertIn(f"table {AI} {mt.fnv64(seed_ai)[0]} {mt.fnv64(pack_ai)[0]}",
                      read(self.mod(self.SEED, mt.ROWS_MARK)).decode("utf-8").split("\n"))
        self.assertTrue(self.stamp_names_live(mt.ROWS_KEEP, f"RSDB/{AI}", AI))
        # Messages: co-op's labels and his beside the seed's item texts (MsgNotFound on the tab bar without them).
        mals = self.served_members(MALS)
        self.assertEqual((mals["Coop.msbt"], mals["Pause.msbt"], mals["Char.msbt"], mals["Item.msbt"]),
                         (b"pack co-op labels", b"pack pause", b"his characters", b"seed items"))
        self.assertTrue(self.stamp_names_live(mt.MEMBERS_KEEP, MALS))
        # Layouts: co-op's tab and his page beside the seed's logo, stamped (OutsideLayouts: else the page is held).
        common = self.served_members(self.COMMON)
        self.assertEqual((common["CoopTab_00.buil"], common["CharSelect_00.buil"], common["Logo_00.buil"],
                          common["Y.buil"]), (b"pack tab", b"his page", b"seed logo", b"pack Y"))
        self.assertTrue(self.stamp_names_live(mt.MEMBERS_KEEP, self.COMMON))
        names = byml.loads(self.unzs(read(self.file(self.SEED, self.CATEGORY))))["Common"]
        self.assertTrue({"CoopTab_00", "CharSelect_00", "RandoLogo_00"} <= set(names))
        # The size table the game reads (the seed's: it wins) fits every file the merge made larger.
        table = mt.Codec(self.romfs).load(read(self.file(self.SEED, f"System/Resource/{NAME}")))
        for rel in (f"RSDB/{AI}", MALS, self.COMMON, self.CATEGORY):
            self.assertGreaterEqual(table.get(rel[:-3]) or 0, len(self.unzs(read(self.file(self.SEED, rel)))), rel)

    def test_the_restart_merge_gives_an_in_game_seed_co_ops_rows_texts_and_layouts(self):
        code, said = self.restart_merge()
        self.assertEqual(code, 0, said)
        self.assert_served_is_merged()
        # The seed's own files are kept as OOTRR wrote them (undo, and the next merge, start from them).
        self.assertEqual(read(os.path.join(self.mod(self.SEED, mt.ROWS_KEEP), AI)), self.seed_raw[f"RSDB/{AI}"])
        self.assertEqual(read(os.path.join(self.mod(self.SEED, mt.MEMBERS_KEEP), *MALS.split("/"))),
                         self.seed_raw[MALS])
        # The next start (kit or restart): nothing written again.
        before = {rel: read(self.file(self.SEED, rel)) for rel in self.seed_raw}
        code, said = self.restart_merge()
        self.assertEqual(code, 0, said)
        self.assertEqual({rel: read(self.file(self.SEED, rel)) for rel in self.seed_raw}, before)

    def test_a_seed_built_again_by_the_kit_is_merged_again_at_that_start(self):
        # Update-KitRandoSeeds (a new puppet pack) puts a freshly built seed folder in place of the merged one: OOTRR's
        # files again and none of the marks. The merge after it (play.ps1's loop and its last merge before the game)
        # must merge that seed again, never trust a mark of the old folder.
        self.assertEqual(self.restart_merge()[0], 0)
        shutil.rmtree(self.mod(self.SEED))
        self.put_seed()
        self.assertFalse(os.path.exists(self.mod(self.SEED, mt.ROWS_MARK)))
        code, said = self.restart_merge()
        self.assertEqual(code, 0, said)
        self.assert_served_is_merged()

    def test_a_seed_switched_off_gives_his_mod_its_merge_back(self):
        # The Mods tab's Randomizer off (Akira's last run): his mod wins again and must hold the pack's rows/members.
        self.assertEqual(self.restart_merge()[0], 0)
        self.put(os.path.join(self.mods, mt.LIST_FILE),
                 f"coop-mods 1\noff {self.SEED}\non {self.CS}\non {PACK}\n".encode("utf-8"))
        code, said = self.restart_merge()
        self.assertEqual(code, 0, said)
        rows = {r["__RowId"] for r in byml.loads(self.unzs(read(self.file(self.CS, f"RSDB/{AI}"))))}
        self.assertIn("CoopPuppet_Child_Red", rows)
        self.assertIn(f"table {AI} ", read(self.mod(self.CS, mt.ROWS_MARK)).decode("utf-8"))
        common = sarc.read(self.unzs(read(self.file(self.CS, self.COMMON))))
        self.assertEqual((common["CoopTab_00.buil"], common["CharSelect_00.buil"]), (b"pack tab", b"his page"))


COMMON_TEX = "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.bntx.zs"


def make_textures(textures, tail=b"_RLT test tail"):
    """A small .bntx laid out as the game's: [(name, format, width, image)], one mip each, each image at a 0x200
    boundary in the data block, then `tail` (the relocation table's place)."""
    n = len(textures)
    table, brti_size = 0x40, 0xA0
    brti_at = table + 8 * n
    names_at = brti_at + brti_size * n
    names, name_offs = b"", []
    for t in textures:
        name_offs.append(names_at + len(names))
        nb = t[0].encode()
        names += struct.pack("<H", len(nb)) + nb + b"\0" * ((-len(nb) - 2) % 8)
    ptrs_at = names_at + len(names)
    data_at = (ptrs_at + 8 * n + 0x1FF) & ~0x1FF
    data, data_offs = b"", []
    for t in textures:
        data_offs.append(data_at + len(data))
        data += t[3] + b"\0" * ((-len(t[3])) % 0x200)
    b = bytearray(data_at + len(data))
    b[0:4] = b"BNTX"
    b[0x20:0x24] = b"Ounc"
    struct.pack_into("<IQ", b, 0x24, n, table)
    for i, (name, fmt, w, image) in enumerate(textures):
        p = brti_at + brti_size * i
        struct.pack_into("<Q", b, table + 8 * i, p)
        b[p:p + 4] = b"BRTI"
        struct.pack_into("<H", b, p + 0x16, 1)
        struct.pack_into("<IIIIIII", b, p + 0x1C, fmt, 0, w, 1, 1, 1, 0)
        struct.pack_into("<I", b, p + 0x50, len(image))
        struct.pack_into("<I", b, p + 0x58, 0x05040302)
        struct.pack_into("<Q", b, p + 0x60, name_offs[i])
        struct.pack_into("<Q", b, p + 0x70, ptrs_at + 8 * i)
        struct.pack_into("<Q", b, ptrs_at + 8 * i, data_offs[i])
    b[names_at:names_at + len(names)] = names
    b[data_at:] = data
    return bytes(b) + tail


@unittest.skipIf(zstandard is None, "needs zstandard")
class MergeTexturesTest(unittest.TestCase):
    """TEXTURES_NOTE: an OOTRR 0.9 seed over the Character Select mod served the seed's menus' texture archive (only its
    title logo changed), so the picker had none of Character Select's portraits; the other order lost the logo."""

    CS = "OoT Character Select"
    SEED = "zz_OOTRR-test"
    GAME = [("Logo_USEU_00", 0x2d06, 16, b"game logo " * 6), ("HeartW_00", 0x1d02, 8, b"game heart" * 3),
            ("Icon_00", 0x1d02, 8, b"game icon " * 3)]

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_tables_textures_")
        self.mods = os.path.join(self.dir, "mods")
        self.romfs = os.path.join(self.dir, "romfs")
        os.makedirs(self.mods)
        self.put(os.path.join(self.romfs, *COMMON_TEX.split("/")), self.zs(make_textures(self.GAME)))
        self.portraits = [("CharacterPortrait_000", 0x1d02, 8, b"portrait 0" * 4),
                          ("CharacterPortrait_002", 0x1d02, 8, b"portrait 2" * 4)]
        self.cs_raw = self.put_tex(self.CS, self.GAME + self.portraits)
        self.logo = b"seed logo " * 6
        self.seed_raw = self.put_tex(self.SEED, self.with_tex(self.GAME, "Logo_USEU_00", self.logo))
        self.write_list(f"on {self.SEED}\non {self.CS}\n")   # (the first row wins: the seed)
        self.lines = []

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def zs(data):
        return zstandard.ZstdCompressor(write_content_size=True).compress(data)

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        return data

    @staticmethod
    def with_tex(textures, name, image, fmt=None):
        return [(n, fmt if fmt is not None and n == name else f, w, image if n == name else d)
                for n, f, w, d in textures]

    def path(self, mod, rel=COMMON_TEX):
        return os.path.join(self.mods, *mod.split("/"), "romfs", *rel.split("/"))

    def put_tex(self, mod, textures, rel=COMMON_TEX, tail=b"_RLT test tail"):
        return self.put(self.path(mod, rel), self.zs(make_textures(textures, tail)))

    def write_list(self, text):
        with open(os.path.join(self.mods, mt.LIST_FILE), "w", encoding="utf-8", newline="\n") as f:
            f.write("coop-mods 1\n" + text)

    def served(self, mod, rel=COMMON_TEX):
        """{texture name: image} of a mod's file as written."""
        data = zstandard.ZstdDecompressor().decompressobj().decompress(read(self.path(mod, rel)))
        return {n: t.data for n, t in texture.read_bntx(data).items()}

    def merge(self):
        self.lines = []
        return mt.merge_members(self.mods, self.romfs, self.lines.append)

    def said(self, text):
        return any(text in line for line in self.lines)

    def expected(self):
        return {n: d for n, _, _, d in self.with_tex(self.GAME, "Logo_USEU_00", self.logo) + self.portraits}

    def test_the_winning_seed_gets_the_portraits_and_keeps_its_logo(self):
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(self.served(self.SEED), self.expected())
        self.assertTrue(self.said(f"made on {self.CS}'s copy") and self.said("(1: Logo_USEU_00)"), self.lines)
        self.assertEqual(read(self.path(self.CS)), self.cs_raw)   # (the lower mod is not written)
        before = read(self.path(self.SEED))
        self.assertEqual(self.merge()[0], 0)
        self.assertTrue(self.said("textures already"))
        self.assertEqual(read(self.path(self.SEED)), before)
        mt.undo(self.mods, self.lines.append)
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)
        self.assertFalse(os.path.exists(os.path.join(self.mods, self.SEED, mt.MEMBERS_KEEP)))

    def test_the_other_order_gives_the_same_file(self):
        self.merge()
        seed_first = zstandard.ZstdDecompressor().decompressobj().decompress(read(self.path(self.SEED)))
        self.write_list(f"on {self.CS}\non {self.SEED}\n")
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)   # (no longer the winner: its own back)
        self.assertEqual(self.served(self.CS), self.expected())
        cs_first = zstandard.ZstdDecompressor().decompressobj().decompress(read(self.path(self.CS)))
        self.assertEqual(cs_first, seed_first)
        self.assertFalse(self.said("made on"))   # (the winner's copy is the one that adds textures)

    def test_a_mod_switched_off_or_taken_out_gives_the_others_their_own_file_back(self):
        self.write_list(f"on {self.SEED}\noff {self.CS}\n")    # Character Select off: nothing to merge
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)
        self.assertFalse(self.said("Textures"))
        self.write_list(f"on {self.SEED}\non {self.CS}\n")
        self.merge()
        self.assertNotEqual(read(self.path(self.SEED)), self.seed_raw)
        self.write_list(f"on {self.SEED}\noff {self.CS}\n")    # switched off after a merge: the seed's own back
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)
        self.assertFalse(os.path.exists(os.path.join(self.mods, self.SEED, mt.MEMBERS_KEEP)))
        self.write_list(f"off {self.SEED}\non {self.CS}\n")    # the seed off: Character Select's own, untouched
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(read(self.path(self.CS)), self.cs_raw)
        self.write_list(f"on {self.SEED}\non {self.CS}\n")
        self.merge()
        shutil.rmtree(os.path.join(self.mods, self.CS))        # taken out
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)

    def test_a_texture_both_changed_stays_the_nearer_ones_and_is_named(self):
        self.put_tex(self.CS, self.with_tex(self.GAME, "Logo_USEU_00", b"cs logo   " * 6) + self.portraits)
        self.merge()
        self.assertEqual(self.served(self.SEED), self.expected())
        self.assertTrue(self.said("More than one changed Logo_USEU_00: the nearer mod's kept."), self.lines)
        self.write_list(f"on {self.CS}\non {self.SEED}\n")
        self.merge()
        self.assertEqual(self.served(self.CS)["Logo_USEU_00"], b"cs logo   " * 6)

    def test_two_mods_that_both_add_textures_keep_the_winners_file_and_it_is_said(self):
        self.merge()   # (merged first: the new seed copy below must not leave that merge behind)
        seed_raw = self.put_tex(self.SEED, self.with_tex(self.GAME, "Logo_USEU_00", self.logo)
                                + [("Race_00", 0x1d02, 8, b"race icon " * 2)])
        for _ in range(2):   # (said again at the next start: nothing is stamped as merged)
            self.assertEqual(self.merge()[0], 0)
            self.assertEqual(read(self.path(self.SEED)), seed_raw)
            self.assertTrue(self.said(f"{self.SEED}, {self.CS} each add, take out or resize textures"), self.lines)
            self.assertTrue(self.said("the others' textures are missing"))
            self.assertFalse(os.path.exists(os.path.join(self.mods, self.SEED, mt.MEMBERS_KEEP, *COMMON_TEX.split("/"))))
        mt.undo(self.mods, self.lines.append)
        self.assertEqual(read(self.path(self.SEED)), seed_raw)

    def test_a_texture_the_adding_copy_resized_keeps_its_size_and_is_named(self):
        self.put_tex(self.CS, self.with_tex(self.GAME, "Logo_USEU_00", b"big cs logo " * 10) + self.portraits)
        self.merge()
        got = self.served(self.SEED)
        self.assertEqual(got["Logo_USEU_00"], b"big cs logo " * 10)   # (it has no room for the seed's)
        self.assertIn("CharacterPortrait_000", got)
        self.assertTrue(self.said(f"{self.CS} resized or took out Logo_USEU_00: another mod's change of it is "
                                  "missing."), self.lines)

    def test_a_resized_image_or_a_change_outside_the_textures_counts_as_reshaping(self):
        seed_raw = self.put_tex(self.SEED, self.with_tex(self.GAME, "Logo_USEU_00", self.logo + b"longer"))
        self.merge()
        self.assertEqual(read(self.path(self.SEED)), seed_raw)   # (both reshape: nothing merged)
        self.assertTrue(self.said("each add, take out or resize textures"))
        seed_raw = self.put_tex(self.SEED, self.with_tex(self.GAME, "Logo_USEU_00", self.logo), tail=b"_RLT seed tail")
        self.merge()
        self.assertEqual(read(self.path(self.SEED)), seed_raw)
        self.assertTrue(self.said("each add, take out or resize textures"))

    def test_a_texture_whose_record_changed_in_place_goes_into_the_adding_copy_with_its_record(self):
        # (an OOTRR nightly's Flair sets one texture's channel order: counted as reshaping, the portraits were lost)
        self.put_tex(self.SEED, self.with_tex(self.GAME, "Logo_USEU_00", self.logo, fmt=0x2d02))
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(self.served(self.SEED), self.expected())
        got = mt.bntx_layout(zstandard.ZstdDecompressor().decompressobj().decompress(read(self.path(self.SEED))))
        self.assertEqual(struct.unpack_from("<I", got["Logo_USEU_00"][0], 0x1C - 0x10)[0], 0x2d02)

    def test_a_texture_archive_anywhere_in_romfs_is_merged(self):
        rel = "Tex/Npc_Test.bntx.zs"
        self.put(os.path.join(self.romfs, *rel.split("/")), self.zs(make_textures(self.GAME)))
        self.put_tex(self.CS, self.GAME + self.portraits, rel)
        self.put_tex(self.SEED, self.with_tex(self.GAME, "Logo_USEU_00", self.logo), rel)
        self.assertEqual(self.merge()[0], 0)
        self.assertEqual(self.served(self.SEED, rel), self.expected())

    def test_the_puppet_packs_texture_archive_is_left_as_before(self):
        pack = os.path.join(self.mods, *PACK.split("/"))
        pack_raw = self.put(os.path.join(pack, "romfs", *COMMON_TEX.split("/")),
                            self.zs(make_textures(self.with_tex(self.GAME, "HeartW_00", b"pack heart" * 3))))
        shutil.rmtree(os.path.join(self.mods, self.SEED))
        self.merge()   # (the mod over the pack: its whole file, as before)
        self.assertEqual(read(self.path(self.CS)), self.cs_raw)
        self.assertFalse(self.said("Textures"))
        self.assertEqual(read(os.path.join(pack, "romfs", *COMMON_TEX.split("/"))), pack_raw)

    def test_a_damaged_copy_is_said_and_an_earlier_merge_does_not_stay(self):
        self.merge()
        self.put(self.path(self.CS), self.zs(b"not a texture archive"))
        self.assertEqual(self.merge()[0], 0)
        self.assertTrue(self.said("could not be merged") and self.said("not a texture archive"), self.lines)
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)   # (the seed's own, not the earlier merge)
        self.put(self.path(self.CS), b"\x28\xb5\x2f\xfd damaged")
        self.merge()
        # fix-merge-damaged-zs-0144: a damaged frame names its file
        self.assertTrue(self.said("not merged") and self.said(f"{self.CS}/romfs/{COMMON_TEX} is damaged on this PC"),
                        self.lines)
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)

    def test_the_merged_file_gets_a_size_that_fits_the_larger_copy(self):
        key = COMMON_TEX[:-3]
        cs_len = len(make_textures(self.GAME + self.portraits))
        seed_len = len(make_textures(self.GAME))
        for mod, entry in ((self.CS, cs_len + 1000), (self.SEED, seed_len + 500)):
            self.put(os.path.join(self.mods, mod, "romfs", "System", "Resource", NAME),
                     self.zs(rstb.Rstb(by_crc={rstb.Rstb.crc(key): entry}).dumps()))
        failed, fit = self.merge()
        self.assertEqual(failed, 0)
        self.assertEqual(fit[key], max(cs_len + 1000, seed_len + 500 + cs_len - seed_len))

    def test_without_the_games_copy_nothing_is_written_and_it_is_said(self):
        os.remove(os.path.join(self.romfs, *COMMON_TEX.split("/")))
        self.merge()
        self.assertEqual(read(self.path(self.SEED)), self.seed_raw)
        self.assertTrue(self.said("Not merged without the game's own copy"))

    def test_a_large_frame_reads_as_decompressobj_gives_it_and_a_cut_one_is_refused(self):
        data = os.urandom(1 << 16) * 64
        raw = self.zs(data)
        self.assertEqual(mt.unpack_large(mt.Codec(self.romfs), raw), data)
        with self.assertRaises(mt.MergeError):
            mt.unpack_large(mt.Codec(self.romfs), raw[:100])


class CutFrameTest(unittest.TestCase):
    """fix-merge-damaged-zs-0144: a zstd frame cut short is a ZsError (decompressobj gave the start without one)."""

    def test_a_cut_or_changed_frame_is_refused_and_a_whole_one_reads(self):
        decompress_plain, ZsError = mt.zs.decompress_plain, mt.zs.ZsError
        data = os.urandom(1 << 12) * 16
        raw = zstandard.ZstdCompressor(write_content_size=True).compress(data)
        self.assertEqual(decompress_plain(raw), data)
        with self.assertRaises(ZsError):
            decompress_plain(raw[:len(raw) // 2])
        flipped = bytearray(raw)
        flipped[len(raw) // 2] ^= 0xFF
        try:
            out = decompress_plain(bytes(flipped))
        except ZsError:
            out = None
        self.assertNotEqual(out, data)


class MergeTexturesUnderContentsTest(MergeTexturesTest):
    """The same, both mods under contents/<title id>/ (player report 259)."""
    CS = "contents/0400486024DEC000/OoT Character Select"
    SEED = "contents/0400486024DEC000/zz_OOTRR-test"


class ProfileOrderTest(unittest.TestCase):
    """--profile (Longshot v4, design-longshot4-p4 2.9 P-B): order and switches from <profile>/profile.json."""

    setUp = MergeTablesTest.setUp
    path = MergeTablesTest.path
    put_table = MergeTablesTest.put_table
    table = MergeTablesTest.table

    def tearDown(self):
        mt._profile["dir"] = None
        mt._profile["store"] = set()
        os.environ.pop(mt.STORE_ENV, None)
        shutil.rmtree(self.dir, ignore_errors=True)

    def write_profile(self, mods, **extra):
        import json
        with open(os.path.join(self.dir, mt.PROFILE_LIST), "w", encoding="utf-8", newline="\n") as f:
            json.dump({"v": 1, "name": "test", "mods": mods, **extra}, f)

    def order(self):
        mt._profile["dir"] = self.dir
        return [n for n, _ in mt.load_order(self.mods)]

    def test_the_list_s_order_then_unnamed_folders_by_name_off_ones_left_out(self):
        for m in ("a", "b", "c", "d"):
            self.put_table(m, {1: 1})
        self.put_table("e", {1: 1})
        with open(self.path("e", "mod.toml"), "w") as f:   # (a manifest mod the list does not name: off)
            f.write('id = "local/e-mod"\n')
        self.write_profile([{"id": "local/c", "path": "mods/c"}, {"id": "local/b", "path": "mods/b", "on": False},
                            {"id": "local/a", "path": "mods/a", "on": True}, {"id": "local/a", "path": "mods/a",
                                                                               "on": False}])
        self.assertEqual(self.order(), ["c", "a", "d"])   # (the last one's file wins: lower in the list wins)
        self.write_profile([{"id": "local/c", "path": "mods/c"}], mods_recorded=True)
        self.assertEqual(self.order(), ["c"])             # (recorded: a folder it does not name was copied in since)

    def test_row_1224_a_nested_unnamed_folder_wins_over_a_listed_one_as_v4_orders(self):
        # (fix-rows-winner-mod-order-0144, row 1224: 'Fierce Deity Mask - OG' listed, the nested
        # MajorasMask-v1.0.2/MajorasMask-v1.0.2/MajorasMask dropped in and not named, both ship RSDB/ActorInfo: v4 puts the
        # rows the list names first and the others after them by id, the last one's file wins; the module's
        # LongshotOrder orders the same, mods_v4_test "row 1224")
        fierce, nested = "Fierce Deity Mask - OG", "MajorasMask-v1.0.2/MajorasMask-v1.0.2/MajorasMask"
        for m in (fierce, nested):
            self.put_table(m, {1: 1})
        self.write_profile([{"id": f"local/{fierce}", "path": f"mods/{fierce}"}])
        self.assertEqual(self.order(), [fierce, nested])
        self.write_profile([{"id": f"local/{nested}", "path": f"mods/{nested}"}])
        self.assertEqual(self.order(), [nested, fierce])
        self.write_profile([])
        self.assertEqual(self.order(), [fierce, nested])   # (both unnamed: by id, local/majoras... last)
        self.write_profile([{"id": f"local/{fierce}", "path": f"mods/{fierce}"}], mods_recorded=True)
        self.assertEqual(self.order(), [fierce])            # (recorded: the nested one was copied in since: off)

    def test_a_mod_that_asks_to_load_last_goes_below_every_other(self):
        # (fix-ootrr-menu-0152: a randomizer seed's mod.toml says order = "last". Longshot 4 puts such a mod below every
        # other row, the ones the list does not name too, each group in the list's order (loader/mod.rs put_last), so its
        # files win wherever the list has it; the merge wrote into Character Select's, which the game did not read)
        for m in ("seed", "cs", "tail", "free"):
            self.put_table(m, {len(m): 1})
        for m, body in (("seed", 'id = "local/seed"\norder = "last"   # wins\n'),
                        ("tail", "id = 'local/tail'\norder = 'last'\n"),
                        ("cs", 'id = "local/cs"\norder = "normal"\n[x]\norder = "last"\n')):
            with open(self.path(m, "mod.toml"), "w") as f:
                f.write(body)
        self.write_profile([{"id": "local/seed"}, {"id": "local/tail"}, {"id": "local/cs"}])
        self.assertEqual(self.order(), ["cs", "free", "seed", "tail"])
        self.write_profile([{"id": "local/tail"}, {"id": "local/cs"}, {"id": "local/seed"}])
        self.assertEqual(self.order(), ["cs", "free", "tail", "seed"])
        # (a mod.toml without an id Longshot takes is no manifest: its order is not read)
        with open(self.path("seed", "mod.toml"), "w") as f:
            f.write('order = "last"\n')
        self.write_profile([{"id": "local/seed"}, {"id": "local/cs"}], mods_recorded=1)
        self.assertEqual(self.order(), ["seed", "cs"])

    def test_a_folder_under_a_mod_toml_folder_is_no_mod(self):
        # (Longshot v4 code_mods::walk and the module's Find stop at a folder with mod.toml: a romfs under it is never
        # served, so the merge must not take its tables as the winner's)
        self.put_table("Fierce Deity Mask - OG", {1: 1})
        self.put_table("MajorasMask-v1.0.2/MajorasMask", {1: 1})
        with open(self.path("MajorasMask-v1.0.2", "mod.toml"), "w") as f:
            f.write('name = "Majora"\n')
        self.put_table(".hidden/x", {1: 1})
        self.assertEqual(sorted(mt.find_mods(self.mods)), ["Fierce Deity Mask - OG"])
        self.write_profile([])
        self.assertEqual(self.order(), ["Fierce Deity Mask - OG"])

    def test_a_folder_is_switched_by_its_exact_id_only(self):
        # (review CHANGES round 4: Longshot v4 loader/mod.rs read_state, the module's FromList + TomlRows, kit-paths.ps1
        # Test-KitModListOff: only the first entry with the folder's exact id switches it; a mod.toml folder with no
        # such entry is off (:1568), a plain one off once the list is recorded (:1840))
        for m in ("plain", "seed", "case", "empty"):
            self.put_table(m, {1: 1})
        with open(self.path("seed", "mod.toml"), "w") as f:
            f.write('name = "Seed"\nid = "local/randomizer-ab"\n')
        open(self.path("empty", "mod.toml"), "w").close()   # (no id Longshot takes: its romfs is an emulator mod's)
        self.assertEqual(mt.mod_id(self.mods, "seed"), "local/randomizer-ab")
        self.assertEqual(mt.mod_id(self.mods, "empty"), "local/empty")
        # a stale local/<folder> entry (with its path, on) is not the seed's switch; another case is not a plain one's
        self.write_profile([{"id": "local/seed", "path": "mods/seed", "on": True},
                            {"id": "local/Case", "path": "mods/case", "on": False}])
        self.assertEqual(self.order(), ["case", "empty", "plain"])
        # the seed's own id (no path needed) switches it; the list's order first
        self.write_profile([{"id": "local/randomizer-ab"}, {"id": "local/plain", "on": False}])
        self.assertEqual(self.order(), ["seed", "case", "empty"])
        # an id twice: its first entry; "mods_recorded" with any value: a folder the list does not name is off
        self.write_profile([{"id": "local/randomizer-ab", "on": False}, {"id": "local/randomizer-ab"},
                            {"id": "local/plain", "path": "mods/plain"}], mods_recorded=1)
        self.assertEqual(self.order(), ["plain"])
        # a renamed mod's stale entry (another id, this folder's path, off) is not the plain folder's switch: on, not recorded
        self.write_profile([{"id": "someone/old", "path": "mods/plain", "on": False}])
        self.assertEqual(self.order(), ["case", "empty", "plain"])

    def test_a_file_that_is_not_a_list_reads_as_none(self):
        self.put_table("b", {1: 1})
        self.put_table("a", {1: 1})
        with open(os.path.join(self.dir, mt.PROFILE_LIST), "w", encoding="utf-8") as f:
            f.write('{"mods": [{"id": 3}]}')
        self.assertEqual(self.order(), ["a", "b"])   # (as v4: emulator mods on, by the folders' names)

    def test_the_merge_runs_on_the_profile_s_mods(self):
        self.put_table("low", {1: 100})
        self.put_table("high", {2: 5})
        self.put_table("off", {3: 7})
        self.write_profile([{"id": "local/low", "path": "mods/low"}, {"id": "local/off", "path": "mods/off", "on": False},
                            {"id": "local/high", "path": "mods/high"}])
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(mt.main(["--profile", self.dir, "--romfs", self.romfs]), 0)
        self.assertEqual(self.table("high").by_crc, {1: 100, 2: 5})   # (the winner gets the other's rows; off: none)

    def test_a_downloaded_mod_that_wins_a_shared_table_is_not_merged(self):
        store = os.path.join(self.dir, "store")
        os.environ[mt.STORE_ENV] = store
        pin = os.path.join(store, "@pin", "owner/x".encode().hex(), "1.0.0".encode().hex(), "abcd")
        self.put_table("mine", {1: 100})
        theirs = self.put_table("../store/@pin/" + "owner/x".encode().hex() + "/" + "1.0.0".encode().hex() + "/abcd",
                                {2: 5})
        theirs = os.path.normpath(theirs)
        self.assertTrue(theirs.startswith(pin))
        before = open(theirs, "rb").read()
        self.write_profile([{"id": "local/mine", "path": "mods/mine"},
                            {"id": "owner/x", "version": "1.0.0", "hash": "ABCD"}])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(mt.main(["--profile", self.dir, "--romfs", self.romfs]), 1)
        self.assertIn("owner/x is a downloaded mod and wins it: not merged; move a mod from your mods folder below it",
                      out.getvalue())
        self.assertEqual(open(theirs, "rb").read(), before)
        self.assertEqual(self.table("mine").by_crc, {1: 100})
        # (below a mod of the folder it does not win: merged as any)
        self.write_profile([{"id": "owner/x", "version": "1.0.0", "hash": "ABCD"},
                            {"id": "local/mine", "path": "mods/mine"}])
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(mt.main(["--profile", self.dir, "--romfs", self.romfs]), 0)
        self.assertEqual(self.table("mine").by_crc, {1: 100, 2: 5})

    def test_a_v3_copy_of_the_pack_beside_the_v4_pack_is_set_aside(self):
        # fix-menus-merge-own-archive-0143 (row 883, v0.14.2 on Longshot 4): <profile>/mods/contents/<title>/coop-puppet
        # beside the pack <profile>/mods/coop-puppet. The list names the pack; the copy, a folder it does not name, came
        # after it and won the Title and Common archives (its layouts held co-op's panes already: "could not be made on
        # contents/0400486024DEC000/coop-puppet's"). It is set aside; an off copy (the game does not read it) stays.
        copy = "contents/0400486024DEC000/coop-puppet"
        self.put_table("coop-puppet", {1: 100})
        self.put_table(copy, {2: 5})
        self.put_table("coop-puppet-old", {3: 7})
        self.write_profile([{"id": "local/coop-puppet", "path": "mods/coop-puppet"},
                            {"id": "local/coop-puppet-old", "path": "mods/coop-puppet-old", "on": False}])
        self.assertEqual(self.order(), ["coop-puppet", copy])   # (the copy last: it wins)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(mt.main(["--profile", self.dir, "--romfs", self.romfs]), 0)
        self.assertIn(f"Mods: {copy} is a second copy of the co-op puppet pack (the pack is coop-puppet): set aside as "
                      "_coop-puppet", out.getvalue())
        self.assertNotIn(f"{copy}'s", out.getvalue())
        self.assertEqual(self.order(), ["coop-puppet"])
        self.assertTrue(os.path.isdir(self.path("contents/0400486024DEC000/_coop-puppet")))
        self.assertTrue(os.path.isdir(self.path("coop-puppet-old")))   # (off: left as it is)
        self.assertEqual(self.table("coop-puppet").by_crc, {1: 100})
        # (without --profile the v3 name is the pack: the same folders, the v4 one is the copy)
        mt._profile["dir"] = None
        self.assertEqual([n for n, _ in mt.own_copies(self.mods)], [])   # (no v3 pack here: nothing is a copy)

    def test_one_of_mods_or_profile(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            mt.main([])


@unittest.skipIf(zstandard is None, "needs zstandard")
class ProfileGameNupTest(unittest.TestCase):
    """fix-native-tabs-cs (owner, 0.14.0-rc1): on Longshot 4 the game is the profile's .nup (profile.json "game") and
    the pack is <profile>/mods/coop-puppet. The module's start merge ran without the game's files and took the pack for
    a plain mod, so Character Select's menu archives won whole: co-op's - menu tabs gone, its pages black."""

    CS = "OoT Character Select"

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merge_tables_nup_")
        self.home = os.path.join(self.dir, "Squadala")
        self.profile = os.path.join(self.home, "profile")
        self.mods = os.path.join(self.profile, "mods")
        self.pack = os.path.join(self.mods, "coop-puppet")
        self.cs = os.path.join(self.mods, self.CS)
        self.game = {"A.msbt": b"game A", "Hdr.msbt": b"game header", "X.msbt": b"game X"}
        self.nup = os.path.join(self.dir, "OoT.nup")
        self.write_nup({MALS: MergeMembersTest.archive(self.game)})
        MergeMembersTest.put(os.path.join(self.pack, "romfs", *MALS.split("/")), MergeMembersTest.archive(
            dict(self.game, **{"A.msbt": b"pack A", "Coop.msbt": b"pack only"})))
        MergeMembersTest.put(os.path.join(self.pack, "coop_puppet.json"), b'{"pause_menu": ["%s"]}' % MALS.encode())
        MergeMembersTest.put(os.path.join(self.cs, "romfs", *MALS.split("/")), MergeMembersTest.archive(
            dict(self.game, **{"Hdr.msbt": b"his header", "Char.msbt": b"his only"})))
        self.write_profile(self.nup)

    def tearDown(self):
        mt._profile["dir"] = None
        mt._profile["store"] = set()
        shutil.rmtree(self.dir, ignore_errors=True)

    def write_nup(self, files):
        from puppet_pack import nup
        nup.write_nup(self.nup, [(0x0100000000010000, 0, nup.KIND_BASE,
                                  {k: (v, nup.CODEC_RAW) for k, v in files.items()})])

    def write_profile(self, game):
        import json
        with open(os.path.join(self.profile, mt.PROFILE_LIST), "w", encoding="utf-8", newline="\n") as f:
            json.dump({"v": 1, "name": "Squadala", "game": game, "mods_recorded": 1,
                       "mods": [{"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": True},
                                {"id": "local/" + self.CS, "path": "mods/" + self.CS, "on": True}]}, f)

    def run_main(self, *more):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            mt.main(["--profile", self.profile, "--in-game", *more])
        return out.getvalue()

    def served(self):
        raw = read(os.path.join(self.cs, "romfs", *MALS.split("/")))
        return sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(raw))

    def test_the_profile_s_nup_is_the_game_s_romfs(self):
        said = self.run_main()
        got = self.served()
        self.assertEqual(got["A.msbt"], b"pack A")         # (the pack's change, told from the game's in the .nup)
        self.assertEqual(got["Coop.msbt"], b"pack only")
        self.assertEqual(got["Char.msbt"], b"his only")
        self.assertEqual(got["Hdr.msbt"], b"his header")
        self.assertIn("Game files: 1 of the game's files taken out of OoT.nup", said)
        self.assertIn("merged in the puppet pack's members", said)   # (mods/coop-puppet is the pack on v4)
        self.assertNotIn("without the game's own copy", said)
        copies = os.listdir(os.path.join(self.home, mt.GAME_FILES_DIR))
        self.assertEqual(len(copies), 1)                  # (beside the profiles: one copy for every player's profile)
        # The next start: the copy kept, nothing taken out again.
        self.assertNotIn("Game files:", self.run_main())
        # A new .nup (another size): taken out again, the old copy gone.
        self.write_nup({MALS: MergeMembersTest.archive(dict(self.game, **{"X.msbt": b"game X, update 2"}))})
        self.assertIn("Game files: 1 of the game's files taken out", self.run_main())
        self.assertEqual(len(os.listdir(os.path.join(self.home, mt.GAME_FILES_DIR))), 1)
        self.assertNotEqual(os.listdir(os.path.join(self.home, mt.GAME_FILES_DIR)), copies)

    def test_a_given_romfs_folder_stays_and_a_given_nup_is_read(self):
        folder = os.path.join(self.dir, "romfs")
        MergeMembersTest.put(os.path.join(folder, *MALS.split("/")), MergeMembersTest.archive(self.game))
        said = self.run_main("--romfs", folder)
        self.assertNotIn("Game files:", said)
        self.assertEqual(self.served()["A.msbt"], b"pack A")
        mt._profile["dir"] = None
        self.assertEqual(mt.game_romfs(folder, self.home, say=lambda line: None), "")   # (no dictionaries: no game's RomFS)
        MergeMembersTest.put(os.path.join(folder, "Pack", "ZsDic.pack.zs"), b"dictionaries")
        self.assertEqual(mt.game_romfs(folder, self.home), folder)
        self.assertTrue(mt.game_romfs(self.nup, self.home, say=lambda line: None).endswith(os.path.join("coop-game-files",
                        os.listdir(os.path.join(self.home, mt.GAME_FILES_DIR))[0], "romfs")))

    def test_a_game_that_cannot_be_read_merges_as_before_and_says_so(self):
        with open(self.nup, "wb") as f:
            f.write(b"not a nup")
        said = self.run_main()
        self.assertIn("Game files: ", said)
        self.assertIn("merged without the game's own files", said)
        self.assertIn("without the game's own copy (--romfs)", said)   # (the steps say what they skipped)
        self.assertNotIn(self.dir, said)   # (the file's name only: the line goes into problem reports)
        # (a .nup cut short: its error names the file, never the folder it is in)
        with open(self.nup, "wb") as f:
            f.write(mt.nup.MAGIC + b"cut")
        said = self.run_main()
        self.assertIn("Game files: not read from OoT.nup (NupError: OoT.nup is cut short", said)
        self.assertNotIn(self.dir, said)
        # (fix-merge-game-files-unread-0152: each way to end up without the game's files says its line)
        os.remove(self.nup)
        self.assertIn("Game files: not read: OoT.nup is not where the profile names it", self.run_main())
        self.write_profile("")
        self.assertIn("Game files: not read: the profile's profile.json names no game", self.run_main())
        said = []
        self.assertEqual(mt.profile_game(os.path.join(self.dir, "none"), said.append), "")
        self.assertIn("Game files: not read: the profile's profile.json could not be read (FileNotFoundError", said[0])
        self.assertNotIn(self.dir, said[0])

    def test_the_profile_s_dump_folder_is_read_by_its_romfs(self):
        # fix-merge-game-files-unread-0152 (rows 2323-2326): a game built from an earlier kit's files is a folder with
        # romfs and exefs in profile.json; the merge took that folder for the RomFS and found none of the game's files.
        dump = os.path.join(self.home, "game-files")
        MergeMembersTest.put(os.path.join(dump, "exefs", "main"), b"code")
        MergeMembersTest.put(os.path.join(dump, "romfs", *MALS.split("/")), MergeMembersTest.archive(self.game))
        self.write_profile(dump)
        said = self.run_main()   # (a dump without the dictionaries: said, nothing merged)
        self.assertIn("Game files: not read: the game folder game-files has no romfs/Pack/ZsDic.pack.zs", said)
        self.assertNotIn("A.msbt", said)
        MergeMembersTest.put(os.path.join(dump, "romfs", "Pack", "ZsDic.pack.zs"), zstandard.ZstdCompressor().compress(
            sarc.write({"zs.zsdic": zstandard.train_dictionary(2048, [bytes((i * j) % 8 for j in range(200))
                                                                      for i in range(300)], dict_id=7).as_bytes()})))
        self.assertEqual(mt.game_romfs(dump, self.home), os.path.join(dump, "romfs"))
        said = self.run_main()
        self.assertNotIn("Game files:", said)
        self.assertNotIn("without the game's own copy", said)
        self.assertEqual(self.served()["A.msbt"], b"pack A")
        self.assertEqual(self.served()["Hdr.msbt"], b"his header")
        self.assertFalse(os.path.isdir(os.path.join(self.home, mt.GAME_FILES_DIR)))   # (read in place, no copy)

    def test_the_pack_is_mods_coop_puppet_with_a_profile_only(self):
        mt._profile["dir"] = self.profile
        self.assertTrue(mt.is_pack("coop-puppet"))
        self.assertFalse(mt.is_pack(PACK))
        self.assertEqual(mt.pack_dir(), "coop-puppet")
        mt._profile["dir"] = None
        self.assertTrue(mt.is_pack(PACK))
        self.assertTrue(mt.is_pack(PACK.replace("/", "\\").upper()))
        self.assertFalse(mt.is_pack("coop-puppet"))

    def test_the_mark_names_the_v4_pack_s_table(self):
        # (the module's MergedByKit reads <winner>/coop-merged.txt: on v4 write_mark looked for the pack's table under
        # contents/... and wrote none, so the puppets' check found no kit merge)
        table = rstb.Rstb(by_crc={1: 5}).dumps()
        for d in (self.pack, self.cs):
            MergeMembersTest.put(os.path.join(d, "romfs", "System", "Resource", NAME), table)
        mt._profile["dir"] = self.profile
        self.assertIsNotNone(mt.write_mark(self.mods, self.cs, NAME))
        self.assertIn("pack ", read(os.path.join(self.cs, mt.MARK)).decode())



class MenusFirstTest(unittest.TestCase):
    """fix-rc-menu-tabs-0141: a start merge cut at its time limit has merged the menus' layouts and category table."""

    def test_ui_files_first_order_kept(self):
        files = ["Mals/CNzh.Product.110.sarc.zs", "Mals/USen.Product.110.sarc.zs",
                 "UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.blarc.zs",
                 "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.blarc.zs",
                 "Pack/Actor/Player_Child.pack.zs", mt.CATEGORY_FILE]
        self.assertEqual(mt.menus_first(files), [
            "UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.blarc.zs",
            "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.blarc.zs", mt.CATEGORY_FILE,
            "Mals/CNzh.Product.110.sarc.zs", "Mals/USen.Product.110.sarc.zs", "Pack/Actor/Player_Child.pack.zs"])

    def test_sound_lists_after_ui_before_the_rest(self):
        bl = "Sound/ResourceListPack/BarslistPack.Product.111.byml.zs"
        self.assertEqual(mt.menus_first(["Mals/USen.Product.110.sarc.zs", bl, mt.CATEGORY_FILE]),
                         [mt.CATEGORY_FILE, bl, "Mals/USen.Product.110.sarc.zs"])
        self.assertTrue(mt.is_barslist(bl))
        self.assertFalse(mt.is_barslist("Sound/ResourceListPack/BarslistPack.Product.111.byml"))


class StartMergeEssentialsTest(ProfileGameNupTest):
    """fix-start-merge-essentials-0142 (rows 715/718/728/729: no one-time list with heart lines, no Liftable on our
    Link): the co-op lists run whatever the size-table steps do; the game files survive a killed start and are taken
    out once for a home's games; a relative profile "game"."""

    def run_steps(self, won=(), raising=(), models=0):
        from unittest import mock
        ran = []

        def fake(name, value):
            def f(*a, **k):
                ran.append(name)
                if name in raising:
                    raise mt.MergeError(f"{name} broke")
                return value
            return f

        with mock.patch.object(mt, "store_winners", lambda root, order: list(won)), \
                mock.patch.object(mt, "merge_rows", fake("rows", (0, {}))), \
                mock.patch.object(mt, "merge_gamedata", fake("gamedata", {})), \
                mock.patch.object(mt, "one_time_keys", fake("once", 0)), \
                mock.patch.object(mt, "merge_members", fake("members", (0, {}))), \
                mock.patch.object(mt, "merge_self_models", fake("models", models)), \
                mock.patch.object(mt, "merge_mods", fake("mods", 0)), \
                mock.patch.object(mt, "guard_menus", fake("guard", 0)), \
                mock.patch.object(mt, "park_menus", fake("park", 0)):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                code = mt.main(["--profile", self.profile, "--in-game"])
        return code, ran, out.getvalue()

    def test_a_store_winner_still_leaves_the_one_time_list_and_the_liftable(self):
        code, ran, said = self.run_steps(won=["GameDataList.Product.byml.zs: Seed"])
        self.assertEqual(code, 1)
        self.assertEqual(ran, ["once", "members", "mods", "guard"])   # (not the steps that write the store mod's tables)
        self.assertIn("is a downloaded mod and wins it", said)
        # A store mod's size table: the members cannot fit it, so they wait; the list still comes.
        code, ran, said = self.run_steps(won=["ResourceSizeTable.Product.rsizetable.zs: Seed"])
        self.assertEqual((code, ran), (1, ["once", "guard"]))
        self.assertIn("Actor packs: Player_Child and the menus' archives not merged", said)

    def test_a_size_step_that_raised_does_not_skip_the_lists(self):
        code, ran, said = self.run_steps(raising=("rows",))
        self.assertEqual(code, 1)
        self.assertEqual(ran, ["rows", "gamedata", "once", "members", "models", "mods", "park"])
        self.assertIn("Size tables: not merged (MergeError: rows broke).", said)
        code, ran, said = self.run_steps(raising=("once", "members"))
        self.assertEqual(ran, ["rows", "gamedata", "once", "members", "models", "mods", "park"])
        self.assertIn("One-time pickups: not listed (MergeError: once broke).", said)
        self.assertEqual(self.run_steps()[:2], (0, ["rows", "gamedata", "once", "members", "models", "mods", "guard"]))

    def test_a_self_model_miss_is_said_not_a_failed_merge(self):
        # fix-tunic-names-count-0144 (rows 1438/1466): one Link model not given co-op's tunic names changes only your
        # own Link's colour; it made the start's merge "ended with 1 (failed)" beside tables that all merged
        self.assertEqual(self.run_steps(models=1)[0], 0)
        code, ran, said = self.run_steps(raising=("models",))
        self.assertEqual((code, ran), (0, ["rows", "gamedata", "once", "members", "models", "mods", "guard"]))
        self.assertIn("Self models: not merged (MergeError: models broke).", said)

    def test_a_relative_game_is_the_profile_folder_s(self):
        self.write_profile(os.path.join("..", "..", "OoT.nup"))
        self.assertTrue(os.path.samefile(mt.profile_game(self.profile), self.nup))
        self.assertIn("Game files: 1 of the game's files taken out of OoT.nup", self.run_main())

    def test_a_killed_take_out_goes_on_and_dead_parts_go(self):
        quiet = lambda line: None
        romfs = mt.game_romfs(self.nup, self.home, say=quiet)
        out = os.path.dirname(romfs)
        base, key = os.path.split(out)
        # Killed after its one file was whole: the next start keeps it (no stamp yet) and puts the copy in place.
        os.remove(os.path.join(out, mt.GAME_FILES_STAMP))
        os.replace(out, out + ".part")
        kept = os.path.join(out + ".part", "romfs", *MALS.split("/"))
        with open(kept, "wb") as f:
            f.write(b"taken before the cut")
        said = []
        self.assertEqual(mt.game_romfs(self.nup, self.home, say=said.append), romfs)
        self.assertIn("1 of them by a start that was stopped", said[0])
        self.assertEqual(read(os.path.join(romfs, *MALS.split("/"))), b"taken before the cut")
        self.assertFalse(os.path.exists(out + ".part"))
        # v0.14.0's <key>.part<pid>: gone once its process is; a running one's stays.
        dead, live = f"{key}.part999999999", f"{key}.part{os.getpid()}"
        for d in (dead, live):
            os.makedirs(os.path.join(base, d, "romfs"))
        self.assertEqual(mt.game_romfs(self.nup, self.home, say=quiet), romfs)
        self.assertFalse(os.path.exists(os.path.join(base, dead)))
        self.assertTrue(os.path.isdir(os.path.join(base, live)))
        self.assertTrue(os.path.isfile(os.path.join(romfs, *MALS.split("/"))))

    def test_one_take_out_at_a_time_for_a_home(self):
        base = os.path.join(self.home, mt.GAME_FILES_DIR)
        held = mt.hold_lock(open(os.path.join(self.home, mt.GAME_FILES_LOCK), "a+b"), 0)
        self.assertTrue(held)
        try:
            # Round 2 (review must-fix): a start that waited for a slow holder takes out its own copy beside, never
            # merges without the game's files (that deleted the one-time list and left Player_Child unmerged).
            holders = os.path.join(base, "0" * 16 + ".part")
            os.makedirs(os.path.join(holders, "romfs"))   # (the holder's resumable take-out: not this start's)
            said = []
            romfs = mt.game_romfs(self.nup, self.home, say=said.append, wait=0.3)
            self.assertTrue(romfs)
            self.assertIn("another start of the game was still taking them out", said[0])
            self.assertIn("this start took out its own (1 files", said[0])
            self.assertTrue(os.path.isfile(os.path.join(romfs, *MALS.split("/"))))
            self.assertTrue(os.path.isdir(os.path.join(holders, "romfs")))   # (left to its holder)
            self.assertFalse([d for d in os.listdir(base) if d.endswith(f".part{os.getpid()}")])
        finally:
            held.close()
        self.assertEqual(mt.game_romfs(self.nup, self.home, say=lambda line: None), romfs)

    def test_a_waiter_whose_own_take_out_fails_leaves_no_part(self):
        from unittest import mock
        base = os.path.join(self.home, mt.GAME_FILES_DIR)
        held = mt.hold_lock(open(os.path.join(self.home, mt.GAME_FILES_LOCK), "a+b"), 0)
        self.assertTrue(held)
        try:
            said = []
            real = mt.nup.write_under

            def full_after_one(root, rel, data):   # (one file written, then the disk is full)
                real(root, rel, data)
                raise OSError("disk full")

            with mock.patch.object(mt.nup, "write_under", side_effect=full_after_one):
                self.assertEqual(mt.game_romfs(self.nup, self.home, say=said.append, wait=0.3), "")
            self.assertIn("Game files: not read", said[-1])
            self.assertFalse([d for d in os.listdir(base) if d.endswith(f".part{os.getpid()}")])
        finally:
            held.close()

    def test_a_holder_finishing_after_a_waiter_s_copy_keeps_it(self):
        from unittest import mock
        romfs = mt.game_romfs(self.nup, self.home, say=lambda line: None)
        out = os.path.dirname(romfs)
        stamp = read(os.path.join(out, mt.GAME_FILES_STAMP))
        os.remove(os.path.join(out, mt.GAME_FILES_STAMP))   # (as if no copy yet when this start looked)
        real = mt.nup.Nup

        class WaiterDoneMeanwhile(real):
            def __exit__(self, *e):   # (the waiter's copy is put in place while this start takes its files)
                with open(os.path.join(out, mt.GAME_FILES_STAMP), "wb") as f:
                    f.write(stamp)
                with open(os.path.join(out, "waiter"), "wb") as f:
                    f.write(b"w")
                return super().__exit__(*e)

        said = []
        with mock.patch.object(mt.nup, "Nup", WaiterDoneMeanwhile):
            self.assertEqual(mt.game_romfs(self.nup, self.home, say=said.append), romfs)
        self.assertTrue(os.path.isfile(os.path.join(out, "waiter")))   # (the copy in place was not replaced)
        self.assertFalse(os.path.exists(out + ".part"))

    def test_a_leftover_file_in_use_does_not_lose_the_copy(self):
        from unittest import mock
        romfs = mt.game_romfs(self.nup, self.home, say=lambda line: None)
        base = os.path.dirname(os.path.dirname(romfs))
        os.remove(os.path.join(os.path.dirname(romfs), mt.GAME_FILES_STAMP))
        with open(os.path.join(base, "stray.tmp"), "wb") as f:
            f.write(b"x")

        def busy(p):
            raise PermissionError(13, "in use", p)

        said = []
        with mock.patch.object(mt.os, "remove", busy):
            self.assertEqual(mt.game_romfs(self.nup, self.home, say=said.append), romfs)
        self.assertFalse([line for line in said if "not read" in line])
        self.assertTrue(os.path.isfile(os.path.join(base, "stray.tmp")))   # (left for a later start)

    def _refuse(self, when, times):
        """os.replace refused (WinError 5, as a virus scanner holding a file does) `times` times for calls when(src, dst)."""
        real, left = os.replace, [times]

        def refusing(src, dst, *a, **k):
            if when(str(src), str(dst)) and left[0]:
                left[0] -= 1
                raise PermissionError(13, "Access is denied", str(src), 5)
            return real(src, dst, *a, **k)
        return refusing, left

    def test_a_folder_rename_refused_for_a_moment_is_tried_again(self):
        from unittest import mock
        refusing, left = self._refuse(lambda s, d: s.endswith(".part"), 3)
        said = []
        with mock.patch.object(mt, "_settle_sleep", lambda s: None), mock.patch.object(mt.os, "replace", refusing):
            romfs = mt.game_romfs(self.nup, self.home, say=said.append)
        self.assertEqual(left[0], 0)
        self.assertTrue(romfs.endswith(os.path.join(mt.GAME_FILES_DIR, os.path.basename(os.path.dirname(romfs)), "romfs")))
        self.assertFalse(os.path.dirname(romfs).endswith(".part"))
        self.assertTrue(os.path.isfile(os.path.join(romfs, *MALS.split("/"))))
        self.assertFalse([line for line in said if "not read" in line])

    def test_a_folder_rename_refused_for_good_uses_the_whole_part_copy(self):
        from unittest import mock
        refusing, left = self._refuse(lambda s, d: s.endswith(".part"), 10 ** 6)
        said = []
        with mock.patch.object(mt, "_settle_sleep", lambda s: None), mock.patch.object(mt.os, "replace", refusing):
            romfs = mt.game_romfs(self.nup, self.home, say=said.append)
        part = os.path.dirname(romfs)
        self.assertTrue(part.endswith(".part"))
        self.assertTrue(os.path.isfile(os.path.join(romfs, *MALS.split("/"))))
        self.assertFalse([line for line in said if "not read" in line])
        self.assertIn("this start uses it where it is", said[-1])
        # The next start puts that whole copy in place, taking nothing out again.
        said = []
        put = mt.game_romfs(self.nup, self.home, say=said.append)
        self.assertEqual(put, os.path.join(part[:-len(".part")], "romfs"))
        self.assertFalse(os.path.exists(part))
        self.assertIn("an earlier start took out", said[0])
        self.assertTrue(os.path.isfile(os.path.join(put, *MALS.split("/"))))

    def test_a_part_copy_an_earlier_start_still_merges_from_is_not_moved(self):
        from unittest import mock
        refusing, left = self._refuse(lambda s, d: s.endswith(".part"), 10 ** 6)
        with mock.patch.object(mt, "_settle_sleep", lambda s: None), mock.patch.object(mt.os, "replace", refusing):
            romfs = mt.game_romfs(self.nup, self.home, say=lambda line: None)
        part = os.path.dirname(romfs)
        self.assertTrue(os.path.isfile(os.path.join(part, f"{mt.GAME_FILES_USER}{os.getpid()}")))
        # That start (another process, still running) merges from it: the next start uses it where it is too.
        os.rename(os.path.join(part, f"{mt.GAME_FILES_USER}{os.getpid()}"), os.path.join(part, f"{mt.GAME_FILES_USER}4242"))
        said = []
        with mock.patch.object(mt, "_pid_alive", lambda pid: pid == 4242):
            self.assertEqual(mt.game_romfs(self.nup, self.home, say=said.append), romfs)
        self.assertIn("still merges from the copy", said[-1])
        # Once it is gone, the copy is put in place, without the marks.
        with mock.patch.object(mt, "_pid_alive", lambda pid: False):
            put = mt.game_romfs(self.nup, self.home, say=lambda line: None)
        self.assertEqual(put, os.path.join(part[:-len(".part")], "romfs"))
        self.assertFalse(os.path.exists(part))
        self.assertFalse([u for u in os.listdir(os.path.dirname(put)) if u.startswith(mt.GAME_FILES_USER)])

    def test_a_per_file_rename_refused_once_is_taken_on_the_retry(self):
        from unittest import mock
        refusing, left = self._refuse(lambda s, d: os.sep + "taking" + os.sep in s, 1)
        said = []
        with mock.patch.object(mt, "_settle_sleep", lambda s: None), mock.patch.object(mt.os, "replace", refusing):
            romfs = mt.game_romfs(self.nup, self.home, say=said.append)
        self.assertEqual(left[0], 0)
        self.assertTrue(os.path.isfile(os.path.join(romfs, *MALS.split("/"))))
        self.assertIn("1 of the game's files taken out", said[0])

    def test_a_waiter_whose_rename_is_refused_uses_its_own_copy(self):
        from unittest import mock
        held = mt.hold_lock(open(os.path.join(self.home, mt.GAME_FILES_LOCK), "a+b"), 0)
        self.assertTrue(held)
        try:
            refusing, left = self._refuse(lambda s, d: s.endswith(f".part{os.getpid()}"), 10 ** 6)
            said = []
            with mock.patch.object(mt, "_settle_sleep", lambda s: None), mock.patch.object(mt.os, "replace", refusing):
                romfs = mt.game_romfs(self.nup, self.home, say=said.append, wait=0.3)
            self.assertTrue(os.path.dirname(romfs).endswith(f".part{os.getpid()}"))
            self.assertTrue(os.path.isfile(os.path.join(romfs, *MALS.split("/"))))
            self.assertIn("this start uses it where it is", said[-1])
        finally:
            held.close()

    def test_replace_settled_gives_up_after_the_waits(self):
        from unittest import mock
        waits = []

        def refused(src, dst):
            raise PermissionError(13, "Access is denied", src, 5)

        with mock.patch.object(mt, "_settle_sleep", waits.append), mock.patch.object(mt.os, "replace", refused):
            with self.assertRaises(PermissionError):
                mt.replace_settled("a", "b")
        self.assertEqual(tuple(waits), mt.SETTLE_WAITS)
        self.assertLess(sum(waits), 5)

    def test_game_files_not_read_keep_an_earlier_one_time_list(self):
        from unittest import mock
        mods = os.path.join(self.profile, "mods")
        os.makedirs(mods, exist_ok=True)
        listed = os.path.join(mods, mt.ONE_TIME_FILE)
        with open(listed, "w", encoding="utf-8") as f:
            f.write(mt.ONE_TIME_HEAD + "\ngame 1\nserved - -\nheart 0000000000000001 piece\n")
        out = io.StringIO()
        with mock.patch.object(mt, "game_romfs", lambda *a, **k: ""), contextlib.redirect_stdout(out):
            mt.main(["--profile", self.profile, "--in-game"])
        self.assertIn("One-time pickups: kept from an earlier start", out.getvalue())
        self.assertIn("heart 0000000000000001 piece", read(listed).decode("utf-8"))
        # Without a game at all, an old list still goes (it may be another game's).
        said = []
        self.assertEqual(mt.one_time_keys(mods, "", say=said.append), 0)
        self.assertFalse(os.path.exists(listed))

    def test_the_waits_fit_the_game_s_start_merge_limit(self):
        import re
        header = os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "hos_coop_mods.h")
        with open(header, encoding="utf-8") as f:
            ms = re.search(r"#define HOS_COOP_MODS_START_MERGE_MS (\d+)", f.read())
        self.assertEqual(int(ms.group(1)) / 1000, mt.START_MERGE_CUT)
        self.assertLess(mt.LOCK_WAIT, mt.START_MERGE_CUT)
        self.assertLess(mt.GAME_FILES_WAIT, mt.START_MERGE_CUT / 2)   # (room for its own take-out and the merge)


class V4PackSwapRowsTest(MergeRowsTest):
    """fix-rando-rows-not-merged-0143 (rows 1028 -> 1029/1030, Longshot 4): a pack that waited in _coop-puppet.new
    (made while a game ran) goes in at the next start; the merge of that same start gives the seed's actor table the
    pack's rows and the module's mark. A pack whose folder is there but not on in the list is said, never silent."""

    SEED = "randomizer-AB"

    def tearDown(self):
        mt._profile["dir"] = None
        mt._profile["store"] = set()
        shutil.rmtree(self.dir, ignore_errors=True)

    def profile(self, mods, **extra):
        import json
        with open(os.path.join(self.dir, mt.PROFILE_LIST), "w", encoding="utf-8", newline="\n") as f:
            json.dump({"v": 1, "name": "test", "mods": mods, **extra}, f)
        mt._profile["dir"] = self.dir

    def seed(self):
        self.put_rows(self.SEED, [{"__RowId": "Npc_Mido", "Heap": 9}, {"__RowId": "Player_Child", "Heap": 2}])
        with open(self.path(self.SEED, mt.SEED_MARK), "w", encoding="utf-8", newline="\n") as f:
            f.write("default\n")

    def mark_holds(self):
        mark = self.path(self.SEED, mt.ROWS_MARK)
        if not os.path.isfile(mark):
            return False
        ai = mt.fnv64(self.path(self.SEED, "romfs", "RSDB", AI))[0]
        pack = mt.fnv64(self.path(mt.PACK_V4, "romfs", "RSDB", AI))[0]
        return f"table {AI} {ai} {pack}" in read(mark).decode("utf-8").split("\n")

    def test_a_pack_put_in_from_new_is_merged_into_the_seed_at_that_same_start(self):
        self.seed()
        new = "_" + mt.PACK_V4 + ".new"
        self.put_rows(new, [{"__RowId": "Player_Child", "Heap": 2}, {"__RowId": "CoopPuppet_Child", "Heap": 3}])
        entries = [{"id": "local/" + mt.PACK_V4, "path": "mods/" + mt.PACK_V4},
                   {"id": "local/" + self.SEED, "path": "mods/" + self.SEED}]
        self.profile(entries, mods_recorded=True)
        # Start N: the pack waits (Longshot and the merge skip a folder starting with _): nothing to merge, no mark.
        self.assertEqual(mt.merge_rows(self.mods, self.romfs, self.say)[0], 0)
        self.assertFalse(os.path.exists(self.path(self.SEED, mt.ROWS_MARK)))
        # Start N+1: the kit's start puts it in by a rename (Stop-SquadalaPackLeftover) before the game's boot merge.
        os.rename(self.path(new), self.path(mt.PACK_V4))
        self.assertEqual(mt.merge_rows(self.mods, self.romfs, self.say)[0], 0)
        self.assertIn("CoopPuppet_Child", {r["__RowId"] for r in self.rows(self.SEED)})
        self.assertTrue(self.mark_holds())
        # A new pack (an update made it again): its copy's hash moves, the next merge marks the seed again.
        self.put_rows(mt.PACK_V4, [{"__RowId": "Player_Child", "Heap": 2}, {"__RowId": "CoopPuppet_Child", "Heap": 3},
                                   {"__RowId": "CoopShot_Seed", "Heap": 4}])
        self.assertFalse(self.mark_holds())
        self.assertEqual(mt.merge_rows(self.mods, self.romfs, self.say)[0], 0)
        self.assertIn("CoopShot_Seed", {r["__RowId"] for r in self.rows(self.SEED)})
        self.assertTrue(self.mark_holds())

    def test_a_pack_off_in_the_list_is_said(self):
        self.seed()
        self.put_rows(mt.PACK_V4, [{"__RowId": "Player_Child", "Heap": 2}, {"__RowId": "CoopPuppet_Child", "Heap": 3}])
        self.profile([{"id": "local/" + mt.PACK_V4, "path": "mods/" + mt.PACK_V4, "on": False},
                      {"id": "local/" + self.SEED, "path": "mods/" + self.SEED}], mods_recorded=True)
        mt.merge_rows(self.mods, self.romfs, self.say)
        self.assertFalse(os.path.exists(self.path(self.SEED, mt.ROWS_MARK)))
        said = [l for l in self.lines if "is not on in the mods list" in l]
        self.assertEqual(len(said), 1, self.lines)
        self.assertIn(self.SEED, said[0])
        # On again: merged, and nothing said of it.
        self.lines = []
        self.profile([{"id": "local/" + mt.PACK_V4, "path": "mods/" + mt.PACK_V4},
                      {"id": "local/" + self.SEED, "path": "mods/" + self.SEED}], mods_recorded=True)
        mt.merge_rows(self.mods, self.romfs, self.say)
        self.assertTrue(self.mark_holds())
        self.assertFalse([l for l in self.lines if "is not on in the mods list" in l])


@unittest.skipIf(zstandard is None, "needs zstandard")
class EnemyBasesTest(unittest.TestCase):
    """design-enhanced-enemies-shared 5: a seed's custom enemies and the game's own enemy each is a copy of."""
    SEED = "randomizer-1"

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="enemy_bases_test_")
        self.mods, self.lines = os.path.join(self.dir, "mods"), []
        os.makedirs(self.mods)
        self.out = os.path.join(self.mods, mt.ENEMY_BASES_FILE)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def put(self, name, parent, mod=SEED, raw=None):
        p = os.path.join(self.mods, mod, "romfs", "Pack", "Actor", name + ".pack.zs")
        os.makedirs(os.path.dirname(p), exist_ok=True)
        if raw is None:
            param = {"$parent": f"Work/Actor/{parent}.engine__actor__ActorParam.gyml", "Components": {}} if parent \
                else {"Components": {}}
            raw = zstandard.ZstdCompressor(write_content_size=True).compress(sarc.write({
                f"Actor/{name}.engine__actor__ActorParam.bgyml": byml.dumps(param),
                "Actor/Enemy_Other.engine__actor__ActorParam.bgyml": byml.dumps({"$parent": "Work/Actor/Wrong.gyml"})}))
        with open(p, "wb") as f:
            f.write(raw)

    def run_it(self):
        self.lines = []
        return mt.enemy_bases(self.mods, "", self.lines.append)

    def test_each_custom_enemy_is_listed_with_the_games_own(self):
        self.put("Enemy_C_BigOcto", "Enemy_MiddleBoss_BigOcto")
        self.put("Enemy_C_XL_BigOcto", "Enemy_C_BigOcto")           # (a sized copy of a custom enemy)
        self.put("Enemy_C_S_Stalfos", "Enemy_Stalfos")
        self.put("Enemy_C_MimicGossipStone", "Obj_GossipStone_A_01")   # (no enemy: its own name)
        self.put("Enemy_C_NoParent", None)
        self.put("Enemy_C_L_Gone", "Enemy_C_NotHere")
        self.put("Enemy_Moblin", "Enemy_Base")                       # (a changed pack of the game's own)
        want = {"Enemy_C_BigOcto": "Enemy_MiddleBoss_BigOcto", "Enemy_C_XL_BigOcto": "Enemy_MiddleBoss_BigOcto",
                "Enemy_C_S_Stalfos": "Enemy_Stalfos"}
        self.assertEqual(self.run_it(), want)
        text = read(self.out).decode("utf-8").split("\n")
        self.assertEqual(text[0], "coop-enemy-bases 1")
        self.assertEqual(text[2:-1], [f"base {n} {b}" for n, b in sorted(want.items())])
        self.assertEqual(self.run_it(), want)
        self.assertIn("already", self.lines[0])
        self.put("Enemy_C_S_Stalfos", "Enemy_Stalfos_Weak")         # (another seed)
        self.assertEqual(self.run_it()["Enemy_C_S_Stalfos"], "Enemy_Stalfos_Weak")
        mt.undo(self.mods, self.lines.append)
        self.assertFalse(os.path.exists(self.out))

    def test_without_a_custom_enemy_there_is_no_file_and_no_word(self):
        self.put("Enemy_Moblin", "Enemy_Base")
        with open(self.out, "w") as f:
            f.write("an old seed's")
        self.assertEqual((self.run_it(), self.lines), ({}, []))
        self.assertFalse(os.path.exists(self.out))

    def test_a_broken_pack_is_said_left_out_and_tried_again(self):
        self.put("Enemy_C_Dodongo", "Enemy_Dodongo")
        self.put("Enemy_C_Anubis", None, raw=b"\x28\xb5\x2f\xfdbroken")
        self.assertEqual(self.run_it(), {"Enemy_C_Dodongo": "Enemy_Dodongo"})
        self.assertIn("Not read: Enemy_C_Anubis", self.lines[0])
        self.put("Enemy_C_Anubis", "Enemy_Anubis")
        self.assertEqual(self.run_it()["Enemy_C_Anubis"], "Enemy_Anubis")


class EnemySetTest(unittest.TestCase):
    """design-enhanced-enemies-squadala-side-0153 phase 1: the builder's manifest in the module's words."""
    SEED = "randomizer-1"

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="enemy_set_test_")
        self.mods, self.lines = os.path.join(self.dir, "mods"), []
        os.makedirs(self.mods)
        self.out = os.path.join(self.mods, mt.ENEMY_SET_FILE)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def manifest(self, **changes):
        m = {"foundation_version": 1, "catalogue_sha256": "0" * 64, "builder_version": "0.9.2+abc", "custom": False,
             "enhanced": True, "extra_behaviors_sha256": None, "built_files_sha256": "a" * 64, "skipped": [],
             "actors": {"Enemy_Moblin_Club": {"base": "Enemy_Moblin_Club", "in_place": True, "layers": ["enhanced"]}},
             "projectiles": [{"actor": "Octorok_Bullet_Enemy_Moblin_Club", "maker": "Enemy_Moblin_Club", "sync": "shared"},
                             {"actor": "BeamosBeam_Enemy_A", "maker": "Enemy_A", "sync": "lasting_beam"}],
             "gamedata_flags": [{"name": "Squadala_FightPlayerCount", "type": "Int", "default": 1, "save": False}]}
        m.update(changes)
        return m

    def put(self, manifest, mod=SEED):
        os.makedirs(os.path.join(self.mods, mod, "romfs"), exist_ok=True)
        if manifest is not None:
            with open(os.path.join(self.mods, mod, mt.ENEMY_MANIFEST), "w", encoding="utf-8") as f:
                f.write(manifest if isinstance(manifest, str) else json.dumps(manifest))

    def run_it(self):
        self.lines = []
        return mt.enemy_set(self.mods, self.lines.append)

    def text(self):
        return read(self.out).decode("utf-8").split("\n")[:-1]

    def test_the_seeds_manifest_becomes_the_modules_list(self):
        self.put(self.manifest())
        self.assertTrue(self.run_it())
        self.assertEqual(self.text(), [
            "coop-enemies 1", "source randomizer-1", "built " + "a" * 64, "extra -", "bits 2", "skipped 0",
            "flag Squadala_FightPlayerCount", "shot BeamosBeam_Enemy_A Enemy_A lasting_beam",
            "shot Octorok_Bullet_Enemy_Moblin_Club Enemy_Moblin_Club shared"])
        before = os.stat(self.out).st_mtime_ns
        self.assertTrue(self.run_it())
        self.assertEqual(os.stat(self.out).st_mtime_ns, before)   # (the same list is not written again)
        self.put(self.manifest(extra_behaviors_sha256="B" * 64, custom=True, skipped=[
            {"file": "010-club.json", "enemy": "Enemy_Moblin_Club", "reason": "x"}]))
        self.assertTrue(self.run_it())
        self.assertEqual(self.text()[3:7], ["extra " + "b" * 64, "bits 7", "skipped 1", "skip 010-club.json"])
        mt.undo(self.mods, self.lines.append)
        self.assertFalse(os.path.exists(self.out))

    def test_no_manifest_no_file_and_no_word(self):
        self.put(None)
        with open(self.out, "w") as f:
            f.write("an old seed's")
        self.assertEqual((self.run_it(), self.lines), (False, []))
        self.assertFalse(os.path.exists(self.out))

    def test_one_source_the_seed_else_the_kits_own(self):
        self.put(self.manifest(built_files_sha256="c" * 64), mod=mt.OWN_ENEMIES)
        self.put(self.manifest(built_files_sha256="d" * 64), mod="some-mod")   # (neither: the mods check names it)
        self.assertTrue(self.run_it())
        self.assertEqual(self.text()[1:3], ["source " + mt.OWN_ENEMIES, "built " + "c" * 64])
        self.put(self.manifest())
        self.assertTrue(self.run_it())
        self.assertEqual(self.text()[1], "source randomizer-1")
        shutil.rmtree(os.path.join(self.mods, self.SEED))
        shutil.rmtree(os.path.join(self.mods, mt.OWN_ENEMIES))
        self.assertFalse(self.run_it())
        self.assertFalse(os.path.exists(self.out))

    def test_a_manifest_the_kit_does_not_know_is_said_and_not_used(self):
        for bad in (self.manifest(foundation_version=None), self.manifest(foundation_version=0),
                    self.manifest(foundation_version=True), "{", "[]", "[" * 100000,
                    self.manifest(built_files_sha256="a"), self.manifest(extra_behaviors_sha256=""),
                    self.manifest(projectiles={}), self.manifest(custom=1), self.manifest(skipped=[1])):
            with self.subTest(bad=str(bad)[:60]):
                self.put(self.manifest())
                self.assertTrue(self.run_it())
                self.put(bad)
                self.assertFalse(self.run_it())
                self.assertIn("not used", self.lines[0])
                self.assertFalse(os.path.exists(self.out))

    def test_a_newer_foundation_leaves_the_word_for_the_player_and_no_list(self):
        self.put(self.manifest())
        self.assertTrue(self.run_it())
        self.put(self.manifest(foundation_version=2))
        for _ in range(2):   # (written, then found as it is)
            self.assertFalse(self.run_it())
            self.assertIn("foundation version 2, this kit knows 1", self.lines[0])
            self.assertEqual(self.text(), ["coop-enemies 1", "source randomizer-1", "unknown foundation"])
        self.put(self.manifest())
        self.assertTrue(self.run_it())
        self.assertNotIn("unknown foundation", self.text())

    def test_projectile_rows(self):
        shot = {"actor": "S", "maker": "Enemy_A", "sync": "per_player"}
        self.put(self.manifest(projectiles=[shot, dict(shot, actor="a b"), dict(shot, maker="Obj_Pot"),
                                            dict(shot, actor="x" * 65), {"actor": "T", "maker": "Enemy_A"}]))
        self.run_it()
        self.assertEqual(self.text()[-2:], ["shot S Enemy_A per_player", "shot T Enemy_A -"])
        self.assertIn("3 of its projectiles left out", self.lines[0])
        self.put(self.manifest(projectiles=[dict(shot, actor=f"S{i:02}") for i in range(70)]))
        self.run_it()
        self.assertEqual(sum(l.startswith("shot ") for l in self.text()), mt.ENEMY_SET_SHOTS)
        self.assertIn("6 of its projectiles left out", self.lines[0])


if __name__ == "__main__":
    unittest.main()
