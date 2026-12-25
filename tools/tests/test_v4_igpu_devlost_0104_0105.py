"""hookshot/patches-v4/0104 and 0105 (fix-devlost-amd-760m-0152: Radeon 760M/780M PCs that lose their device within minutes).
0104: the device-lost report says which markers really finished and gives the uploads' work markers; log lines only.
0105: the Radeon 760M/780M draw task + mesh programs through the compute path on Windows, as Longshot has Navi 21 to 23 do.
Checked on the patches' text; Longshot's own checks (gpu/vk/tests/rt, texture and mesh, changed with them) run the code.

    python tools/tests/test_v4_igpu_devlost_0104_0105.py
"""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
MARKERS = "0104-coop-v4-devlost-upload-markers.patch"
FALLBACK = "0105-coop-v4-igpu-task-mesh-fallback.patch"


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


def split(name):
    text = read("hookshot", "patches-v4", name)
    at = text.index("diff --git")
    return text[:at], text[at:]


def lines(diff, sign):
    return "\n".join(l[1:] for l in diff.split("\n") if l.startswith(sign) and not l.startswith(sign * 3))


class UploadMarkers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.head, cls.diff = split(MARKERS)
        cls.added, cls.removed = lines(cls.diff, "+"), lines(cls.diff, "-")

    def test_files_and_base(self):
        self.assertEqual(re.findall(r"^diff --git a/(\S+)", self.diff, re.M),
                         ["gpu/vk/tests/rt/cuts.toml", "gpu/vk/tests/rt/rt_checkpoints.cpp",
                          "gpu/vk/tests/texture/astc_upload_chunking.cpp",
                          "gpu/vk/tests/texture/texture_staging_publication.cpp", "gpu/vk/tests/texture/upload_all_zero.cpp",
                          "gpu/vk/vk_draw.cpp", "gpu/vk/vk_internal.h",
                          "gpu/vk/vk_texture.cpp"])
        self.assertIn("patches-v4 0001-0102", self.head)
        self.assertIn("Renderer only: rebuilds the exe, no game site.", self.head)

    def test_a_lower_number_is_not_called_finished_unread(self):
        self.assertIn('marker_words[2 * ((s - 1) & 0xFFFF) + 1] == s ? "finished before" : "NOT finished, a lower number"', self.added)
        self.assertIn("buffer_markers_order();", self.added)

    def test_the_uploads_work_has_markers(self):
        # (the decode, and again in each submission it is split over; a group's encodes and copies; the uploads' end)
        self.assertEqual(self.added.count("upload_checkpoint(cmd, tex, 'a');"), 3)
        self.assertIn("checkpoint_mark(cmd, g.copies.size(), 'q');", self.added)
        self.assertIn("if (up_used) checkpoint_mark(up_cmd, 1, 'z');", self.added)
        self.assertIn("checkpoint_mark(up_cmd, 2, 'z');", self.added)
        for kind in "aqz":
            self.assertIn("c == '%s' ?" % kind, self.added)

    def test_the_new_kinds_are_its_own(self):
        # (checkpoint_kind takes the first name of a kind: Longshot's kinds, and those the other patches add, as 0101's U and W)
        used = set("dcimbwugspenoLTOMXAR")
        folder = os.path.join(ROOT, "hookshot", "patches-v4")
        for name in sorted(os.listdir(folder)):
            if name.endswith(".patch") and name != MARKERS:
                used.update(re.findall(r"\bc == '(\w)' \? \"", lines(split(name)[1], "+")))
        self.assertLessEqual(set("UWP"), used)
        self.assertEqual(set(re.findall(r"\bc == '(\w)' \? \"", self.added)) & used, set())

    def test_records_only(self):
        # (no GPU work, wait or lock of its own: markers through checkpoint_mark and checkpoint_upload_mark alone)
        for bad in ("vkCmd", "vkQueue", "vkWait", "lock_guard", "full_barrier(", "device_lost("):
            self.assertNotIn(bad, self.added, bad)
        # (every line taken out is a marker's call or a line put back with more on it)
        for l in filter(str.strip, self.removed.split("\n")):
            self.assertRegex(l, r"checkpoint_mark\(|finished before|struct Checkpoint|buffer_markers_report")


class TaskMeshFallback(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.head, cls.diff = split(FALLBACK)
        cls.added, cls.removed = lines(cls.diff, "+"), lines(cls.diff, "-")

    def test_two_ids_only(self):
        self.assertEqual(re.findall(r"^diff --git a/(\S+)", self.diff, re.M),
                         ["gpu/vk/mesh_mode.h", "gpu/vk/tests/mesh/task_mesh_fallback_devices.cpp"])
        self.assertEqual(re.findall(r"^\s*case (0x\w+):", self.added, re.M), ["0x15bf", "0x1900"])
        header = self.diff[:self.diff.index("diff --git a/gpu/vk/tests")]
        self.assertEqual(lines(header, "-").strip(), "", "no card leaves the list")

    def test_says_what_is_not_known(self):
        self.assertIn("NOT proven on such a PC", self.head)
        self.assertIn("RX_VK_TASK_MESH_FALLBACK=0", self.head)
        self.assertIn("and 0104", self.head)


class Listed(unittest.TestCase):
    def test_readme_rows(self):
        readme = read("hookshot", "README.md")
        for name in (MARKERS, FALLBACK):
            self.assertIn("patches-v4/" + name, readme)


if __name__ == "__main__":
    unittest.main()
