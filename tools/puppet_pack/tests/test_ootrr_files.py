"""Rule R1 of design-ootrr-buttons (B2): the co-op packs never ship OOTRR's quick gear files. Synthetic data only.

    python tools/puppet_pack/tests/test_ootrr_files.py

OOTRR (0.9.0 and later) makes quick gear switching (hold D-pad Up: next mask or Lens; hold D-pad Down: other boots) with
two files of every seed (randomizer/core/src/qol/gear_cycle.rs):
- Sequence/UpdateShortCutOpenHoldFrameCounter.module.ainb: the hold counter. A pack that shipped its own copy would
  win over the seed's or be merged with it, and the hold would stop working. No co-op pack writes it.
- AI/Player.scheduler.bootschange.module.ainb inside Pack/Actor/Player_Child.pack and Player_Adult.pack: the boots
  change without the hop. The pack's own Player_Child pack (row 419, Ruto's LiftableRef) carries the game's copy
  unchanged, and when a seed ships that pack too the merge keeps the seed's copy and only puts the LiftableRef on
  (merge_tables.give_liftable).
FullBuildTest.test_main_ships_neither_ootrr_file (test_puppet_pack.py) runs ootrr_clashes on a whole build.
"""
import os
import sys
import tempfile
import shutil
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import byml, sarc  # noqa: E402
from puppet_pack import merge_tables as mt  # noqa: E402

HOLD_COUNTER = "Sequence/UpdateShortCutOpenHoldFrameCounter.module.ainb"
BOOTS_MEMBER = "AI/Player.scheduler.bootschange.module.ainb"
PLAYER_PACKS = ("Pack/Actor/Player_Child.pack.zs", "Pack/Actor/Player_Adult.pack.zs")
PACK_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def _files(root):
    for dirpath, _, names in os.walk(root):
        for n in names:
            yield os.path.relpath(os.path.join(dirpath, n), root).replace(os.sep, "/")


def ootrr_clashes(out_romfs, game_romfs):
    """What in the pack output `out_romfs` breaks rule R1: [message]. The hold counter graph anywhere (plain or .zs);
    a player pack whose bootschange member is not the game's own copy (game_romfs) byte for byte."""
    bad = []
    codec = mt.Codec(game_romfs)
    for rel in _files(out_romfs):
        plain = rel[:-3] if rel.endswith(".zs") else rel
        if plain.endswith(HOLD_COUNTER.rsplit("/", 1)[-1]):
            bad.append(f"{rel}: OOTRR's quick gear hold counter")
        if rel in PLAYER_PACKS:
            with open(os.path.join(out_romfs, rel), "rb") as f:
                ours, _ = mt._members(codec.unpack(f.read()))
            if BOOTS_MEMBER not in ours:
                continue
            game = os.path.join(game_romfs, *rel.split("/"))
            theirs = {}
            if os.path.isfile(game):
                with open(game, "rb") as f:
                    theirs, _ = mt._members(codec.unpack(f.read()))
            if ours[BOOTS_MEMBER] != theirs.get(BOOTS_MEMBER):
                bad.append(f"{rel}: {BOOTS_MEMBER} is not the game's own copy")
    return bad


class OotrrFilesTest(unittest.TestCase):

    def test_no_writer_names_ootrr_files(self):
        # Every pack writer (and its data files): neither file name, so no build step can write either one.
        hits = []
        for rel in _files(PACK_DIR):
            if rel.startswith("tests/") or not rel.endswith((".py", ".json", ".txt", ".toml", ".yml", ".yaml")):
                continue
            with open(os.path.join(PACK_DIR, rel), "rb") as f:
                text = f.read()
            for word in (b"UpdateShortCutOpenHoldFrameCounter", b"bootschange"):
                if word in text:
                    hits.append(f"{rel}: {word.decode()}")
        self.assertEqual(hits, [])

    def test_clash_check_sees_both_files(self):
        d = tempfile.mkdtemp(prefix="ootrr_files_test_")
        try:
            game, out = os.path.join(d, "game"), os.path.join(d, "out")
            for root, boots in ((game, b"game hop"), (out, b"game hop")):
                p = os.path.join(root, *PLAYER_PACKS[0].split("/"))
                os.makedirs(os.path.dirname(p))
                with open(p, "wb") as f:
                    f.write(sarc.write({BOOTS_MEMBER: boots, "X": b"x"}))
            self.assertEqual(ootrr_clashes(out, game), [])      # the game's own copy: fine
            with open(os.path.join(out, *PLAYER_PACKS[0].split("/")), "wb") as f:
                f.write(sarc.write({BOOTS_MEMBER: b"our own hop"}))
            seq = os.path.join(out, "Sequence", "UpdateShortCutOpenHoldFrameCounter.module.ainb.zs")
            os.makedirs(os.path.dirname(seq))
            with open(seq, "wb") as f:
                f.write(b"graph")
            bad = ootrr_clashes(out, game)
            self.assertEqual(len(bad), 2, bad)
            self.assertTrue(any("hold counter" in b for b in bad), bad)
            self.assertTrue(any(BOOTS_MEMBER in b for b in bad), bad)
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_lift_merge_keeps_the_seeds_boots_change(self):
        # A seed's Player_Child pack merged with ours (row 419): the seed's bootschange stays, only the ref goes on.
        rel = mt.PACK_ARCHIVES[0]
        ap = mt.player_actor_param(rel)
        lift = "Component/LiftableParam/Ruto.game__component__LiftableParam.bgyml"
        own = {ap: [byml.dumps({"Components": {"LiftableRef": "?" + lift}})], lift: [b"ruto"],
               BOOTS_MEMBER: [b"game hop"]}
        seed = [(ap, byml.dumps({"Components": {}})), (BOOTS_MEMBER, b"seed: no hop")]
        out, changed = mt.give_liftable(rel, seed, own)
        self.assertTrue(changed)
        self.assertEqual(dict(out)[BOOTS_MEMBER], b"seed: no hop")
        self.assertEqual([n for n, _ in out].count(BOOTS_MEMBER), 1)


if __name__ == "__main__":
    unittest.main()
