"""hookshot/patches-v4/0099: Longshot's pass split before the title's Deku Tree web draw (program dc5db6b9f2ab0da3) applies to every
first-generation Maxwell card on NVIDIA's own driver, Windows too, not to one device ID on Linux alone (fix-devlost-gtx750-boot-0152:
rows 2323 to 2326, a GTX 750 Ti that lost its device at the title); and a loss with no checkpoint names the programs new this run.
Checked on the patch's text; Longshot's own checks (gpu/vk/tests/device, changed with it) run the rule and the draw hook.

    python tools/tests/test_v4_maxwell_title_draw.py
"""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
NAME = "0099-coop-v4-maxwell-title-draw.patch"
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", NAME)
README = os.path.join(ROOT, "hookshot", "README.md")

# (pci.ids, 2026-12) GM107 and GM108, then the cards beside them that are not
GM10X = [0x1340, 0x1341, 0x1344, 0x1346, 0x1347, 0x1348, 0x1349, 0x134B, 0x134D, 0x134E, 0x134F, 0x137A, 0x137B, 0x137D,
         0x1380, 0x1381, 0x1382, 0x1389, 0x1390, 0x1391, 0x1392, 0x1393, 0x1398, 0x1399, 0x139A, 0x139B, 0x139C, 0x139D,
         0x13B0, 0x13B1, 0x13B2, 0x13B3, 0x13B4, 0x13B6, 0x13B9, 0x13BA, 0x13BB, 0x13BC, 0x13BD, 0x174D, 0x174E, 0x1789, 0x179C]
OTHERS = [0x0000, 0x1187, 0x128B, 0x13AD, 0x13AE, 0x13BE, 0x13BF, 0x13C0, 0x13C2, 0x13D8, 0x1401, 0x1402, 0x1430, 0x1618, 0x17C2,
          0x17C8, 0x1B80, 0x1C82, 0x1D01, 0x1F82, 0x2204, 0x2684]


class MaxwellTitleDraw(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            text = f.read().replace("\r\n", "\n")
        cls.head, cls.text = text[:text.index("diff --git")], text[text.index("diff --git"):]
        lines = cls.text.split("\n")
        cls.added = "\n".join(l[1:] for l in lines if l.startswith("+") and not l.startswith("+++"))
        cls.removed = "\n".join(l[1:] for l in lines if l.startswith("-") and not l.startswith("---"))

    def test_files_and_base(self):
        self.assertEqual(re.findall(r"^diff --git a/(\S+)", self.text, re.M),
                         ["gpu/vk/device_policy.h", "gpu/vk/gpu_arch.h", "gpu/vk/tests/device/device_policy.cpp",
                          "gpu/vk/tests/device/gpu_arch.cpp", "gpu/vk/vk_draw.cpp"])
        self.assertIn("patches-v4 0001-0098", self.head)
        self.assertIn("Renderer only: rebuilds the exe, no game site.", self.head)

    def test_rule_is_the_family_on_nvidias_driver(self):
        rule = re.search(r"p\.maxwell_bc4_pass_split = (.*);", self.added).group(1)
        self.assertEqual(rule, "f.driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY && is_maxwell_gm10x(f.device_id)")
        self.assertIn("!f.windows", self.removed)

    def test_device_ids(self):
        body = re.search(r"inline bool is_maxwell_gm10x\(uint32_t device_id\) \{\s*return (.*?);\s*\}", self.added, re.S).group(1)
        expr = re.sub(r"0x([0-9A-F]+)u", r"0x\1", body).replace("&&", "and").replace("||", "or").replace("\n", " ")
        self.assertRegex(expr, r"^[\sa-z_0-9A-Fx()<>=!]+$")
        for i in GM10X:
            self.assertTrue(eval(expr, {"device_id": i}), hex(i))
        for i in OTHERS:
            self.assertFalse(eval(expr, {"device_id": i}), hex(i))

    def test_the_draw_is_kept(self):
        # (nothing skipped: the hook's own lines but its log text are Longshot's)
        for bad in ("SKIP_HERE", "return;\n", "vkCmd", "RX_VK_SKIP"):
            self.assertNotIn(bad, self.added, bad)

    def test_no_checkpoint_names_the_new_programs(self):
        self.assertIn("if (!n && checkpoints_on()) checkpoint_new_programs();", self.added)
        self.assertIn("if (k.seq != seq || !k.first) continue;", self.added)
        self.assertIn("vk: device lost: no checkpoint came back; the programs new this run, the newest first", self.added)

    def test_readme_row(self):
        with open(README, encoding="utf-8") as f:
            self.assertIn("patches-v4/" + NAME, f.read())


if __name__ == "__main__":
    unittest.main()
