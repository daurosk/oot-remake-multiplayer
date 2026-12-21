"""Unit tests of tools/release/rebuild_plan.py: plan() sorts a diff's files into game / pack / module, minutes()
adds up the measured times. No git, no build.

    python tools/release/tests/test_rebuild_plan.py -v
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import rebuild_plan  # noqa: E402

plan = rebuild_plan.plan
minutes = rebuild_plan.minutes
M = rebuild_plan.MINUTES


class PackRule(unittest.TestCase):
    def test_top_level_py_is_pack(self):
        self.assertEqual(plan(["tools/puppet_pack/x.py"])["pack"], ["tools/puppet_pack/x.py"])

    def test_top_level_json_is_pack(self):
        # row 489: Get-PuppetToolHash / build.py tool_hash also hash the *.json directly in the folder
        self.assertEqual(plan(["tools/puppet_pack/voice_table.json"])["pack"], ["tools/puppet_pack/voice_table.json"])

    def test_subfolders_and_data_are_not_pack(self):
        # Get-PuppetToolHash / build.py tool_hash: only the *.py and *.json files directly in the folder
        found = plan(["tools/puppet_pack/tests/t.py", "tools/puppet_pack/charsel/make_data.py",
                      "tools/puppet_pack/charsel/data/manifest.json", "tools/puppet_pack/strings/en.txt"])
        self.assertEqual(found, {"game": [], "pack": [], "module": []})


class GameRule(unittest.TestCase):
    def test_patch_and_pin_are_game(self):
        files = ["hookshot/patches-v4/0064-x.patch", "hookshot/PIN-v4"]
        self.assertEqual(plan(files)["game"], sorted(files))

    def test_only_top_level_patches(self):
        # hs.py stamp lists patches-v4/*.patch (no subfolders)
        found = plan(["hookshot/patches-v4/README.md", "hookshot/patches-v4/old/0001-x.patch"])
        self.assertEqual(found["game"], [])

    def test_tools_txt_is_not_game(self):
        # (the kits' pack Python only: no part of the v4 stamp)
        self.assertEqual(plan(["tools/release/kit/hookshot/TOOLS.txt"])["game"], [])


class ModuleRule(unittest.TestCase):
    def test_lichii_hook_change_rebuilds_module(self):
        # hookshot/CMakeLists.txt:19 builds hookshot_coop from ../lichii/hook (review-b220-1)
        found = plan(["lichii/hook/coop_puppet.cpp"])
        self.assertEqual(found["module"], ["lichii/hook/coop_puppet.cpp"])
        self.assertEqual(found["game"], [])
        self.assertEqual(found["pack"], [])

    def test_module_sources(self):
        files = ["hookshot/src/a.cpp", "hookshot/compat/core/x.h", "lichii/hook/core.cmake", "coop/net.cpp",
                 "server/main.cpp", "cmake/enet.cmake", "CMakeLists.txt", "hookshot/CMakeLists.txt"]
        self.assertEqual(plan(files)["module"], sorted(files))

    def test_not_module(self):
        found = plan(["tests/protocol/codec_test.cpp", "tools/coop_test/main.cpp", "hookshot/dropin/dropin.c",
                      "tools/notes/design.md", "tools/autotest/pair.py"])
        self.assertEqual(found, {"game": [], "pack": [], "module": []})


class Minutes(unittest.TestCase):
    def test_empty_plan_is_zero(self):
        self.assertEqual(minutes(plan([])), (0, 0))
        self.assertEqual(minutes(plan(["lichii/hook/coop_puppet.cpp"]), games=2), (0, 0))

    def test_two_games_double_only_the_pack(self):
        found = plan(["hookshot/patches-v4/0064-x.patch", "tools/puppet_pack/x.py"])
        one = minutes(found, games=1)
        two = minutes(found, games=2)
        self.assertEqual(one, (round(M["game"][0] + M["pack"][0], 1), round(M["game"][1] + M["pack"][1], 1)))
        self.assertAlmostEqual(two[0] - one[0], M["pack"][0], places=1)
        self.assertAlmostEqual(two[1] - one[1], M["pack"][1], places=1)

    def test_game_only_not_doubled(self):
        found = plan(["hookshot/PIN-v4"])
        self.assertEqual(minutes(found, games=2), minutes(found, games=1))


if __name__ == "__main__":
    unittest.main()
