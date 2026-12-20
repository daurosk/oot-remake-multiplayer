"""hookshot/patches-v4/0055: integrated GPUs and AMD RDNA 3/3.5 cards draw the Render resolution row's fixed shares with the
plain upscale (rows 1064-1066, issue 436, fix-igpu-wmma-network-stub-0143); the 75% gameplay network takes its stand-in there
on WMMA; AMD buffer markers by default on those AMD cards. NVIDIA, RDNA 4, older cards and the movie networks are untouched."""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", "0055-coop-v4-igpu-fixed-share-stub.patch")


def file_hunks(text, path):
    """The +/- and context lines of one file's diff in the patch."""
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1).splitlines() if m else None


def added(lines):
    return [l[1:] for l in lines if l.startswith("+") and not l.startswith("+++")]


def removed(lines):
    return [l[1:] for l in lines if l.startswith("-") and not l.startswith("---")]


class IgpuFixedShareStub(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.draw = file_hunks(cls.text, "gpu/vk/vk_draw.cpp")
        cls.main = file_hunks(cls.text, "gpu/vk/vk_main.cpp")
        cls.draw_add = "\n".join(added(cls.draw or []))

    def test_only_these_files(self):
        self.assertEqual(sorted(re.findall(r"^diff --git a/(\S+)", self.text, re.M)),
                         ["gpu/vk/settings/caps.cpp", "gpu/vk/vk_draw.cpp", "gpu/vk/vk_internal.h", "gpu/vk/vk_main.cpp"])
        self.assertIn("patches-v4 0001-0054", self.text.split("diff --git", 1)[0])

    def test_rule_needs_integrated_and_fixed_share(self):
        m = re.search(r"static bool integrated_network_stub\(uint64_t key, bool cooperative_matrix\) \{\n\s*if \((.*?)\) return false;",
                      self.draw_add, re.S)
        self.assertIsNotNone(m, "integrated_network_stub not added")
        cond = m.group(1)
        # (every part is a reason to return false: the rule holds only with all of them)
        for part in ("!cooperative_matrix", "!fixed_share_network(key)", "!network_stub_card()", "movie_keep_all_networks()"):
            self.assertIn(part, cond)
        self.assertEqual(cond.count("||"), 3, "the rule reads exactly these four facts")
        self.assertNotIn("gameplay_network", cond)
        self.assertNotRegex(cond, r"\bcoop[_:]|session|online|solo", "the rule reads only the card")

    def test_cards_integrated_or_amd_rdna3_only(self):
        m = re.search(r"static bool network_stub_card\(\) \{ return (.*?); \}", self.draw_add)
        self.assertIsNotNone(m)
        self.assertEqual(m.group(1), "dev.facts.integrated() || (dev.facts.amd() && dev.facts.rdna3())")
        self.assertNotRegex(self.draw_add, r"rdna4\(\)|nvidia\(\)", "RDNA 4 and NVIDIA are not named: they keep the networks")

    def test_dispatch_takes_it(self):
        add = added(self.draw)
        self.assertTrue(any("integrated_network_stub(cp->key, cp->stages[0].info.uses_cooperative_matrix)" in l for l in add))
        # (the stub path below the rule stays as it was)
        self.assertFalse(any("upscale_stub(cmd, s, stub_key)" in l or "SKIP_HERE" in l for l in removed(self.draw)))
        self.assertFalse(any("use_linear" in l for l in removed(self.draw) + add), "the movie networks' rule untouched")

    def test_log_line_once(self):
        self.assertIn('"vk: integrated GPU or AMD RDNA 3: the Render resolution networks take the plain upscale (RX_VK_NETWORK_KEEP=all keeps them)"',
                      self.draw_add)
        self.assertIn("said.exchange(true)", self.draw_add)

    def test_warmups_owe_no_compile(self):
        add = added(self.draw)
        warm = [l for l in add if "integrated_network_stub(p.key, p.stages[0].info.uses_cooperative_matrix)) return;" in l]
        self.assertEqual(len(warm), 2, "both compute warm-ups skip the left-out networks")

    def test_taau_stand_in_on_integrated_wmma(self):
        self.assertRegex(self.draw_add, r"network_stub_card\(\) && Shader::Backend::SPIRV::mma_wmma16 && !movie_keep_all_networks\(\)")
        self.assertTrue(any("mma_software || env_on(\"RX_VK_NO_F16\") || integrated_wmma_taau()" in l for l in added(self.draw)))
        self.assertIn('"vk: integrated GPU or AMD RDNA 3: the 75%% gameplay network takes its stand-in', self.draw_add)

    def test_amd_markers_on_integrated_amd(self):
        add = "\n".join(added(self.main))
        self.assertIn("dev.props.vendorID == 0x1002 && (dev.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ||", add)
        self.assertIn("mkwvk::is_rdna3(dev.props.vendorID, dev.props.deviceID, dev.props.deviceName)", add)
        self.assertIn('c ? strcmp(c, "0") != 0 && strcmp(c, "ext") != 0', add)
        self.assertIn("optional(VK_AMD_BUFFER_MARKER_EXTENSION_NAME, dev.buffer_marker);", "\n".join(l[1:] for l in self.main))
        changed = added(self.main) + removed(self.main)
        self.assertFalse(any("VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS" in l or "NVIDIA draw markers" in l for l in changed), "0046's rule untouched")

    def test_row_hint_says_fallback(self):
        """4.2.0's Render resolution row hint (caps.cpp game_upscale_path) asks the same two rules, after coopmat_ready"""
        m = re.search(r"\nbool coop_network_stubbed\(uint64_t key\) \{\n(.*?)\n\}", self.draw_add, re.S)
        self.assertIsNotNone(m, "coop_network_stubbed not added")
        body = m.group(1)
        self.assertIn("if (!network_stub_card() || movie_keep_all_networks()) return false;", body)
        self.assertIn("if (fixed_share_network(key)) return true;", body)
        self.assertIn('return key == 0xfd029a317a9a4b94ull && !getenv("RX_VK_TAAU_KEYS") && Shader::Backend::SPIRV::mma_wmma16;', body)
        self.assertNotIn("logf", body, "a menu row asks it: no log line")
        self.assertIn("bool coop_network_stubbed(uint64_t key);", "\n".join(added(file_hunks(self.text, "gpu/vk/vk_internal.h"))))
        caps = file_hunks(self.text, "gpu/vk/settings/caps.cpp")
        self.assertEqual(len(added(caps)), 1)
        self.assertIn("if (coop_network_stubbed(key)) return game_upscale_policy::Path::Fallback;", added(caps)[0])
        # (after the coopmat_ready test and the key, before the classify inputs)
        self.assertRegex("\n".join(caps), r"gameplay_key_for_resolution\(effective_resolution_id\(\)\);\n\+    if \(coop_network_stubbed\(key\)\)")

    def test_left_out_lines_say_so(self):
        add = added(self.draw)
        self.assertEqual(sum("or is left out on this card" in l for l in add), 2)


if __name__ == "__main__":
    unittest.main()
