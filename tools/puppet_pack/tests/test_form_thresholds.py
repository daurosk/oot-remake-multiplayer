"""Tests for the form kill thresholds table (design-form-unlock-counts phase 1, form_thresholds.py). Synthetic data
only: no game files.

    python tools/puppet_pack/tests/test_form_thresholds.py
"""
import os
import re
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import form_thresholds as ft  # noqa: E402
from puppet_pack.boss_beaten import murmur3  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
INC = os.path.join(REPO, "lichii", "hook", "coop_form_thresholds.inc")
HALL_INC = os.path.join(REPO, "lichii", "hook", "coop_hall_scenes.inc")
KINDS_H =os.path.join(REPO, "lichii", "hook", "coop_enemy_forms_kinds.h")

COUNTERS = {
    "Enemy_Stalchild": ("Enemy_Stalchild", 1),
    "Enemy_Stalchild_Big": ("Enemy_Stalchild", 1),
    "Enemy_Stalfos": ("Enemy_Stalfos", 2),
    "Enemy_Stalfos_ForChild": ("Enemy_Stalfos", 2),
    "Enemy_Wolfos": ("Enemy_Wolfos", 3),
    "Enemy_Boss": ("Enemy_Boss", 4),
    "Enemy_Unplaced": ("Enemy_Unplaced", 5),
    "Enemy_Guay": ("Enemy_Guay", 6),
}


class Rule(unittest.TestCase):
    def test_bands(self):
        for supply, n in ((0, 3), (1, 3), (2, 3), (3, 4), (5, 4), (6, 5), (11, 5), (12, 8), (19, 8), (20, 12),
                          (29, 12), (30, 20), (59, 20), (60, 30), (500, 30)):
            self.assertEqual(ft.needed(supply, False, False), n, supply)

    def test_endless_is_50_whatever_the_supply(self):
        self.assertEqual(ft.needed(0, True, False), 50)
        self.assertEqual(ft.needed(12, True, False), 50)

    def test_once_never_more_than_the_supply(self):
        self.assertEqual(ft.needed(1, False, True), 1)
        self.assertEqual(ft.needed(2, False, True), 2)
        self.assertEqual(ft.needed(4, False, True), 4)
        self.assertEqual(ft.needed(40, False, True), 20)  # (the rule's number is below the supply)
        self.assertEqual(ft.needed(0, False, True), 3)    # (no supply: the rule's floor)


class Tally(unittest.TestCase):
    def files(self):
        return [
            ("Banc/HyruleField/HyruleField_Child_Static.bcett.byml.zs",
             ["StalchildAutoPlacementArea", "Enemy_Wolfos", "Obj_Tree"]),
            ("Banc/HyruleField/HyruleField_Adult_Static.bcett.byml.zs",
             ["StalchildAutoPlacementArea", "Enemy_Wolfos", "Enemy_Wolfos", "Enemy_Wolfos"]),
            ("Banc/ForestTemple/ForestTemple_Static.bcett.byml.zs",
             ["Enemy_Stalfos", "Enemy_Stalfos_ForChild", "Enemy_Wolfos", "Enemy_Boss", "GuaySpawnPosAnchor"]),
            ("Banc/DreamWorld/EnemyMuseum_Static.bcett.byml.zs", ["Enemy_Wolfos"] * 50 + ["Enemy_Boss"]),
        ]

    def test_counts_fold_age_and_dreamworld(self):
        counts, placed, endless = ft.tally(self.files(), COUNTERS)
        self.assertEqual(counts["Enemy_Wolfos"], {"child": 1, "adult": 3, "other": 1})
        self.assertEqual(ft.supply_of(counts["Enemy_Wolfos"]), 4)          # max(1, 3) + 1; the museum left out
        self.assertEqual(ft.supply_of(counts["Enemy_Stalfos"]), 2)         # the ForChild variant folds on Stalfos
        self.assertEqual(placed["Enemy_Stalfos"], {"Enemy_Stalfos", "Enemy_Stalfos_ForChild"})
        self.assertEqual(endless, {"Enemy_Stalchild", "Enemy_Guay"})
        self.assertNotIn("Enemy_Stalchild", counts)                       # no Stalchild placed by hand

    def test_rows(self):
        counts, placed, endless = ft.tally(self.files(), COUNTERS)
        rows = ft.rows_of(COUNTERS, counts, placed, endless, lambda actor: actor == "Enemy_Boss")
        by = {r[0]: r for r in rows}
        self.assertEqual([r[0] for r in rows], sorted(by))
        self.assertEqual(by["Enemy_Stalchild"], ("Enemy_Stalchild", 1, 0, True, False, 50))
        self.assertEqual(by["Enemy_Guay"], ("Enemy_Guay", 6, 0, True, False, 50))
        self.assertEqual(by["Enemy_Wolfos"], ("Enemy_Wolfos", 3, 4, False, False, 4))
        self.assertEqual(by["Enemy_Boss"], ("Enemy_Boss", 4, 1, False, True, 1))  # NoRespawn, met once
        self.assertEqual(by["Enemy_Unplaced"], ("Enemy_Unplaced", 5, 0, False, False, 3))

    def test_once_needs_every_placed_actor_no_respawn(self):
        counts, placed, endless = ft.tally(self.files(), COUNTERS)
        rows = ft.rows_of(COUNTERS, counts, placed, endless, lambda actor: actor == "Enemy_Stalfos")
        by = {r[0]: r for r in rows}
        self.assertFalse(by["Enemy_Stalfos"][4])  # (the ForChild variant comes back)

    def test_render(self):
        text = ft.render([("Enemy_Wolfos", 3, 14, False, False, 8)])
        self.assertIn('{"Enemy_Wolfos", 3u, 14, false, false, 8},', text)

    def test_hall_scenes_only_from_dreamworld(self):
        # (phase 2a rule 2) a synthetic DreamWorld folder -> its scene names, once each, sorted; none from other folders
        paths = [os.path.join("Banc", "DreamWorld", "WolfosStage_Dynamic.bcett.byml.zs"),
                 os.path.join("Banc", "DreamWorld", "WolfosStage_Static.bcett.byml.zs"),
                 "Banc/DreamWorld/EnemyMuseum_Static.bcett.byml.zs",
                 "Banc/DreamWorld/BossRushIntervalRoom_Dynamic.bcett.byml.zs",
                 "Banc/HyruleField/HyruleField_Adult_Dynamic.bcett.byml.zs",
                 "Banc/GerudoTrainingGround/GerudoTrainingGround_Static.bcett.byml.zs",
                 "Banc/Other/DreamWorld.bcett.byml.zs"]
        self.assertEqual(ft.hall_scenes(paths), ["BossRushIntervalRoom", "EnemyMuseum", "WolfosStage"])
        text = ft.render_hall(["EnemyMuseum", "WolfosStage"])
        self.assertIn('\n"EnemyMuseum",\n"WolfosStage",\n', text)


class TheFile(unittest.TestCase):
    """The committed .inc (written from the romfs): every row hashes, every form kind has a row; prints the table."""

    @classmethod
    def setUpClass(cls):
        with open(INC, encoding="utf-8") as f:
            cls.rows = [(m.group(1), int(m.group(2)), int(m.group(3)), m.group(4) == "true", m.group(5) == "true",
                         int(m.group(6)))
                        for m in re.finditer(r'\{"([^"]+)", (\d+)u, (\d+), (true|false), (true|false), (\d+)\}',
                                             f.read())]
        cls.counters = ft.read_counters()

    def test_sorted_and_hashes_match(self):
        names = [r[0] for r in self.rows]
        self.assertEqual(names, sorted(names))
        for r in self.rows:
            self.assertEqual(r[1], murmur3("DefeatedEnemyNum." + r[0]), r[0])
            self.assertEqual(r[5], ft.needed(r[2], r[3], r[4]), r[0])

    def test_one_row_per_counter(self):
        self.assertEqual({r[0] for r in self.rows}, {c for c, _ in self.counters.values()})

    def test_every_form_kind_has_a_row(self):
        with open(KINDS_H, encoding="utf-8") as f:
            kinds = re.findall(r'\{\.enemy = "([^"]+)"', f.read())
        self.assertGreater(len(kinds), 10)
        by = {r[0]: r for r in self.rows}
        missing = [k for k in kinds if k not in self.counters or self.counters[k][0] not in by]
        self.assertEqual(missing, [], "form kinds with no threshold row")
        print("\nform kind                          kills needed (supply, endless, once)")
        for k in kinds:
            r = by[self.counters[k][0]]
            print(f"  {k:<34} {r[5]:>3}  ({r[2]}, {int(r[3])}, {int(r[4])})")

    def test_design_numbers(self):
        by = {r[0]: r[5] for r in self.rows}
        for counter, n in (("Enemy_Stalchild", 50), ("Enemy_Tektite_Blue", 30), ("Enemy_ReDead", 20),
                           ("Enemy_TorchSlug", 12), ("Enemy_Wolfos", 8), ("Enemy_LikeLike", 5),
                           ("Enemy_Dodongo", 4), ("Enemy_IronKnuckle_Black", 3), ("Enemy_MiddleBoss_BigOcto", 3)):
            self.assertEqual(by[counter], n, counter)

    def test_hall_file(self):
        # The committed hall list: the Boss Rush's 25 fight stages + the interval room + the Enemy Museum, sorted.
        with open(HALL_INC, encoding="utf-8") as f:
            scenes = re.findall(r'^"([^"]+)",$', f.read(), re.M)
        self.assertEqual(len(scenes), 27)
        self.assertEqual(scenes, sorted(set(scenes)))
        for s in ("BossRushIntervalRoom", "EnemyMuseum", "GohmaStage", "WolfosWhiteStage", "StalfosWeakStage"):
            self.assertIn(s, scenes)
        self.assertEqual(sum(s.endswith("Stage") for s in scenes), 25)


if __name__ == "__main__":
    unittest.main()
