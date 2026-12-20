"""Tests for tools/game_scan/rogue_base_hits.py on fake packs (no romfs needed)."""
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(os.path.dirname(HERE)))  # tools/
sys.path.insert(0, os.path.dirname(HERE))  # tools/game_scan/

import rogue_base_hits as rb  # noqa: E402
from puppet_pack import byml  # noqa: E402


def doc(d):
    return byml.dumps(d)


ATK = ".game__gamebalance__AttackParam.bgyml"


class FakeRomfs:
    def __init__(self, packs):
        self.packs = packs

    def pack(self, actor):
        if actor not in self.packs:
            raise rb.Missing("no pack " + actor)
        return self.packs[actor]


def full_packs():
    packs = {}
    for _, actor in rb.EFFECTS:
        packs[actor] = {"GameBalance/AttackParam/" + actor + ATK: doc({"BaseAttackPower": 2})}
    for actor in rb.SWORDS:
        packs[actor] = {"Component/WeaponParam/%s.game__component__WeaponParam.bgyml" % actor: doc({"BaseAttack": 1})}
    for kind in rb.KINDS:
        packs[kind] = {
            "Life/LifeParameters/%s.game__life__LifeParameters.bgyml" % kind: doc({"MaxLife": 9}),
            "GameBalance/AttackParam/%s%s" % (kind, ATK): doc({"BaseAttackPower": 4}),
            "Life/DamageParameters/%s.game__life__DamageParameters.bgyml" % kind: doc(
                {"ExternalDamageParameters": {"HammerShockwaveDamageParameters": {"Damage": 1, "IsEnable": True}}}),
        }
    return packs


class RogueBaseHitsTest(unittest.TestCase):
    def test_one_prefers_the_actors_own_file_else_the_only_one(self):
        files = {"GameBalance/AttackParam/BombFruit" + ATK: doc({"BaseAttackPower": 2})}
        self.assertEqual(rb.attack_power(files, "Item_Bomb"), 2)  # the only file
        files["GameBalance/AttackParam/Item_Bomb" + ATK] = doc({"BaseAttackPower": 5})
        self.assertEqual(rb.attack_power(files, "Item_Bomb"), 5)  # the own one wins
        files = {"GameBalance/AttackParam/A" + ATK: doc({}), "GameBalance/AttackParam/B" + ATK: doc({})}
        with self.assertRaises(rb.Missing):
            rb.attack_power(files, "Item_Bomb")  # two others: never a guess
        with self.assertRaises(rb.Missing):
            rb.attack_power({}, "Item_Bomb")

    def test_value_follows_the_parent_chain_in_the_pack(self):
        files = {
            "Component/WeaponParam/S.game__component__WeaponParam.bgyml":
                doc({"$parent": "Work/Component/WeaponParam/Base.game__component__WeaponParam.gyml"}),
            "Component/WeaponParam/Base.game__component__WeaponParam.bgyml": doc({"BaseAttack": 3}),
        }
        name, d = rb.one(files, "Component/WeaponParam", "S", ".game__component__WeaponParam.bgyml")
        self.assertEqual(rb.value(files, name, d, "BaseAttack"), 3)
        loop = {"X.bgyml": doc({"$parent": "Work/X.gyml"})}
        with self.assertRaises(rb.Missing):
            rb.value(loop, "X.bgyml", byml.loads(loop["X.bgyml"]), "BaseAttack")

    def test_read_and_block(self):
        data = rb.read(FakeRomfs(full_packs()))
        self.assertEqual(len(data["effects"]), len(rb.EFFECTS))
        self.assertEqual(data["kinds"][0], (rb.KINDS[0], 9, 4, 1, True))
        text = rb.block(data)
        self.assertTrue(text.startswith(rb.BEGIN))
        self.assertTrue(text.rstrip().endswith(rb.END))
        self.assertIn('{"bomb_bloom", "Item_Bomb", 2},', text)
        self.assertIn('{"Enemy_Moblin", 9, 4, 1, true},', text)

    def test_a_missing_pack_is_an_error(self):
        packs = full_packs()
        del packs["Enemy_Moblin"]
        with self.assertRaises(rb.Missing):
            rb.read(FakeRomfs(packs))

    def test_splice_replaces_only_the_block(self):
        old = "head\n%s\nold line\n%s\ntail\n" % (rb.BEGIN, rb.END)
        new = rb.splice(old, rb.BEGIN + "\nnew line\n" + rb.END + "\n")
        self.assertEqual(new, "head\n%s\nnew line\n%s\ntail\n" % (rb.BEGIN, rb.END))
        with self.assertRaises(ValueError):
            rb.splice("no block here\n", "x")

    def test_the_committed_block_is_well_formed(self):
        path = os.path.join(HERE, "..", "..", "..", "tests", "lichii", "rogue_balance_test.cpp")
        with open(path, encoding="utf-8") as f:
            text = f.read()
        self.assertEqual(text.count(rb.BEGIN), 1)
        self.assertEqual(text.count(rb.END), 1)
        for row, actor in rb.EFFECTS:
            self.assertIn('{"%s", "%s", ' % (row, actor), text)
        for kind in rb.KINDS:
            self.assertIn('{"%s", ' % kind, text)

    def test_check_mode_on_a_file(self):
        data = rb.read(FakeRomfs(full_packs()))
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "t.cpp")
            with open(p, "w", encoding="utf-8", newline="") as f:
                f.write("a\n" + rb.block(data) + "b\n")
            with open(p, encoding="utf-8", newline="") as f:
                text = f.read()
            self.assertEqual(rb.splice(text, rb.block(data)), text)


if __name__ == "__main__":
    unittest.main()
