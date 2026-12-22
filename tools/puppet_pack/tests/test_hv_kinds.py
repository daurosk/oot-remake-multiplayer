"""Heroes vs Villains: the kinds a Villain may take (coop/protocol heroes_villains.hpp kHvKinds) are the enemy forms
kinds (enemy_forms.py KINDS) by the rule of design-hv-villain-world-0143 V3 (owner Q2, 2026-12-13). Reads files only.

    python tools/puppet_pack/tests/test_hv_kinds.py
"""
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(ROOT, "tools"))

from puppet_pack import build, enemy_forms, spirit_fairy  # noqa: E402

HPP = os.path.join(ROOT, "coop", "protocol", "include", "coop", "protocol", "heroes_villains.hpp")

# Kinds left out by name, with the reason (no flag in KINDS says it):
MINI_BOSS_PREFIX = "Enemy_MiddleBoss_"  # the mid-bosses (their packs' EnemyMiddleBoss battle presentation, enemy_forms.py)


def hv_kinds():
    """kHvKinds' names, in order, from the header."""
    with open(HPP, encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"kHvKinds\s*=\s*\{(.*?)\};", text, re.S)
    if not m:
        raise AssertionError("kHvKinds not found in " + HPP)
    count = re.search(r"std::array<std::string_view,\s*(\d+)>\s*kHvKinds", text)
    names = re.findall(r'"([^"]+)"', m.group(1))
    if not count or int(count.group(1)) != len(names):
        raise AssertionError("kHvKinds' array size is not its name count")
    return names


def wanted():
    """The rule: every forms kind with a Foe (not FOE_REFUSED) whose Foe swings (not FOE_ATTACK_OFF), no mini-boss;
    in KINDS' order. design-forms-missing-kinds-0152 phase 1: the Iron Knuckles and the FOE_ATTACK_OWN kind (the Like
    Like, whose Foe swallows with its own AttackParam, design-form-grab phase 3) are in."""
    attack_off = {enemy for enemy, _ in enemy_forms.FOE_ATTACK_OFF}
    return [enemy for enemy, _, _ in enemy_forms.KINDS
            if enemy not in enemy_forms.FOE_REFUSED and enemy not in attack_off
            and not enemy.startswith(MINI_BOSS_PREFIX)]


class HvKindsTest(unittest.TestCase):
    def test_kinds_follow_the_forms_list(self):
        self.assertEqual(hv_kinds(), wanted())

    def test_owner_q2_kinds(self):
        kinds = set(hv_kinds())
        for k in ("Enemy_Stalchild", "Enemy_Moblin", "Enemy_Stalfos", "Enemy_Wolfos", "Enemy_Dinolfos",
                  "Enemy_Wolfos_White", "Enemy_Tektite_Blue", "Enemy_Tektite_Red", "Enemy_Dodongo",
                  "Enemy_BabyDodongo", "Enemy_Freezard", "Enemy_TorchSlug", "Enemy_Gibdo", "Enemy_ReDead",
                  # design-forms-missing-kinds-0152 phase 1
                  "Enemy_LikeLike", "Enemy_IronKnuckle_Black", "Enemy_IronKnuckle_Silver", "Enemy_IronKnuckle_White"):
            self.assertIn(k, kinds)
        for k in ("Enemy_MiddleBoss_Lizalfos", "Enemy_MiddleBoss_BigOcto", "Enemy_MiddleBoss_DarkLink",
                  "Enemy_MiddleBoss_Poe_Meg", "Enemy_MiddleBoss_IronKnuckle_Nabooru"):
            self.assertNotIn(k, kinds)



class HvManifestTest(unittest.TestCase):
    """design-hv-setup-menu-0144: coop_puppet.json's "hv" key, which the game's setup check reads (coop_hv_setup.cpp)."""

    def forms(self, kinds, spirit=True):
        out = []
        for k in kinds:
            name = "CoopForm_" + k
            out.append({"actor": name, "from": k})
            out.append({"actor": enemy_forms.foe_name(name), "from": k, "copy_of": name, "foe": True})
            out.append({"actor": enemy_forms.villain_name(name), "from": k, "copy_of": name, "villain": True})
        if spirit:
            out.append({"actor": spirit_fairy.SPIRIT_NAME, "from": spirit_fairy.SPIRIT_SOURCE,
                        "copy_of": spirit_fairy.SPIRIT_SOURCE})
        return out

    def test_a_full_pack_holds_every_kind_the_mode_needs(self):
        hv = build.hv_manifest(self.forms(wanted()))
        self.assertTrue(hv["spirit"])
        self.assertEqual(set(hv["kinds"]), set(hv_kinds()))

    def test_a_kind_needs_both_its_villain_and_foe(self):
        forms = [f for f in self.forms(["Enemy_Moblin", "Enemy_Stalfos"], spirit=False)
                 if not (f["from"] == "Enemy_Stalfos" and f.get("villain"))]
        hv = build.hv_manifest(forms)
        self.assertEqual(hv, {"spirit": False, "kinds": ["Enemy_Moblin"]})
        self.assertEqual(build.hv_manifest([]), {"spirit": False, "kinds": []})

if __name__ == "__main__":
    unittest.main()
