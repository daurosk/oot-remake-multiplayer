"""Pack stages kept between packs (stage_cache.py, option B): a kept stage is used only while every one of its inputs
is the same. One test per input proves that a change to it makes the stage again (a wrong key = a stale pack)."""

import ast
import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import build, stage_cache, voices  # noqa: E402

TOOL = os.path.dirname(os.path.abspath(stage_cache.__file__))
ARCHIVE = f"{voices.RESOURCE}/Player_Child.bars"      # read through .bars (the game file is <rel>.zs)
STREAM = f"{voices.STREAM}/Saria_00.bwav"              # read through .stream
ABSENT = f"{voices.STREAM}/Missing_00.bwav"            # read, not there
NAMES = {0: "Link", 7: "Saria"}


class Plain:
    """zs.Dicts stand-in: the game files here are not compressed."""

    def decompress(self, data):
        return data


def fake_build(files, names, log=print):
    """voices.build stand-in that reads the way it does (through the reader) and makes files from what it read."""
    a, s, x = files.bars(ARCHIVE), files.stream(STREAM), files.stream(ABSENT)
    return {"files": {f"{voices.RESOURCE}/CoopVoice_Child_{n}.bars": (a or b"") + (s or b"") + (x or b"") + name.encode()
                      for n, name in names.items()},
            "lists": {"Child": {n: f"CoopVoice_Child_{n}.bars" for n in names}, "Adult": {}},
            "clips": []}


class VoicesStageTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="stage-cache-test-")
        self.romfs = os.path.join(self.dir, "romfs")
        self.put(ARCHIVE + ".zs", b"archive")
        self.put(STREAM, b"stream")
        self.put("Pack/ZsDic.pack.zs", b"dictionaries")
        self.code = os.path.join(self.dir, "code")     # a copy of the stage's code, so a test can change it
        os.makedirs(self.code)
        for n in stage_cache.STAGES["voices"]:
            shutil.copy(os.path.join(TOOL, n), self.code)
        self.said = []
        self.cache = stage_cache.StageCache(os.path.join(self.dir, "stages"), log=self.said.append)
        patcher = mock.patch.object(stage_cache, "HERE", self.code)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.addCleanup(shutil.rmtree, self.dir, True)

    def put(self, rel, data):
        p = os.path.join(self.romfs, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def make(self, names=NAMES):
        """The stage through build.make_voices; returns (its result, whether voices.build ran)."""
        with mock.patch.object(voices, "build", side_effect=fake_build) as b:
            got = build.make_voices(self.romfs, Plain(), names, self.cache, log=lambda *_: None)
        return got, b.called

    def assert_made_again(self, names=NAMES):
        got, ran = self.make(names)
        self.assertTrue(ran, self.said)
        again, ran = self.make(names)
        self.assertFalse(ran, self.said)    # and the new inputs' result is kept in turn
        self.assertEqual(got["files"], again["files"])

    def test_same_inputs_kept_with_the_same_result(self):
        first, ran = self.make()
        self.assertTrue(ran)
        second, ran = self.make()
        self.assertFalse(ran, self.said)
        self.assertEqual(second["files"], first["files"])
        self.assertEqual(second["lists"], first["lists"])     # (numbers stay ints through the JSON index)
        self.assertIn(7, second["lists"]["Child"])
        self.assertIn("stage voices: kept from an earlier pack (its inputs did not change)", self.said)

    def test_no_cache_always_makes(self):
        with mock.patch.object(voices, "build", side_effect=fake_build) as b:
            build.make_voices(self.romfs, Plain(), NAMES, None, log=lambda *_: None)
            build.make_voices(self.romfs, Plain(), NAMES, None, log=lambda *_: None)
        self.assertEqual(b.call_count, 2)

    # --- each input, changed, makes the stage again ---

    def test_each_code_file_changed(self):
        for n in stage_cache.STAGES["voices"]:
            with self.subTest(n):
                self.make()
                with open(os.path.join(self.code, n), "ab") as f:
                    f.write(b"\n")
                self.assert_made_again()

    def test_names_changed(self):
        self.make()
        self.assert_made_again({0: "Link", 7: "Saria", 8: "Fado"})
        self.assert_made_again({0: "Link", 7: "Fado"})

    def test_archive_read_changed(self):
        self.make()
        self.put(ARCHIVE + ".zs", b"archive 2")
        self.assert_made_again()
        self.assertTrue(any("changed since it was kept" in x for x in self.said), self.said)

    def test_stream_read_changed(self):
        self.make()
        self.put(STREAM, b"stream 2")
        self.assert_made_again()

    def test_read_file_removed(self):
        self.make()
        os.remove(os.path.join(self.romfs, *STREAM.split("/")))
        self.assert_made_again()

    def test_missing_read_file_added(self):
        self.make()
        self.put(ABSENT, b"now there")
        self.assert_made_again()

    def test_dictionaries_changed(self):
        self.make()
        self.put("Pack/ZsDic.pack.zs", b"dictionaries 2")
        self.assert_made_again()

    def test_numpy_version_changed(self):
        self.make()
        with mock.patch.object(voices, "np", mock.Mock(__version__="0.0-other")):
            self.assert_made_again()

    def test_python_version_changed(self):
        self.make()
        other = mock.Mock(wraps=sys)
        other.version_info = (sys.version_info[0], sys.version_info[1] + 1, 0)
        with mock.patch.object(build, "sys", other):
            self.assert_made_again()

    def test_format_changed(self):
        self.make()
        with mock.patch.object(stage_cache, "FORMAT", stage_cache.FORMAT + 1):
            self.assert_made_again()

    def test_damaged_entry_made_again(self):
        self.make()
        folder = os.path.join(self.dir, "stages", "voices")
        for n in os.listdir(folder):
            with open(os.path.join(folder, n), "wb") as f:
                f.write(b"not a zip")
        self.assert_made_again()
        self.assertTrue(any("could not be read" in x for x in self.said), self.said)

    def test_keeps_the_newest_two(self):
        for k in range(4):
            self.make({0: "Link", 7: f"Saria {k}"})
        self.assertEqual(len(os.listdir(os.path.join(self.dir, "stages", "voices"))), stage_cache.KEEP)


class StageListsTest(unittest.TestCase):
    """The explicit lists are complete: each stage's code list holds every tool module its files import, and the
    voices stage reads game files only through its reader (the recorded reads), its table being in its code list."""

    def test_code_lists_hold_their_imports(self):
        mods = {n[:-3] for n in os.listdir(TOOL) if n.endswith(".py")}
        for stage, names in stage_cache.STAGES.items():
            for n in (n for n in names if n.endswith(".py")):
                tree = ast.parse(open(os.path.join(TOOL, n), encoding="utf-8").read())
                for node in ast.walk(tree):
                    if isinstance(node, ast.ImportFrom) and node.level == 1:
                        for a in node.names:
                            want = (node.module or a.name).split(".")[0] if node.module else a.name
                            if want in mods:
                                self.assertIn(want + ".py", names, f"{stage}: {n} imports {want}")
                    elif isinstance(node, ast.Import):
                        for a in node.names:
                            self.assertNotIn(a.name.split(".")[0], mods, f"{stage}: {n} imports {a.name}")

    def test_voices_reads_only_through_its_reader(self):
        src = open(os.path.join(TOOL, "voices.py"), encoding="utf-8").read()
        tree = ast.parse(src)
        allowed = {"RomfsFiles.bars", "RomfsFiles.stream", "load_table"}
        for node in tree.body:   # (module level: a class's methods are looked at under the class)
            if isinstance(node, (ast.FunctionDef, ast.ClassDef)):
                for fn in ([node] if isinstance(node, ast.FunctionDef) else
                           [f for f in node.body if isinstance(f, ast.FunctionDef)]):
                    where = f"{node.name}.{fn.name}" if isinstance(node, ast.ClassDef) else fn.name
                    for call in ast.walk(fn):
                        if isinstance(call, ast.Call) and isinstance(call.func, ast.Name) and call.func.id == "open":
                            self.assertIn(where, allowed, f"voices.py {where} opens a file the stage does not record")
        self.assertEqual(os.path.basename(voices.TABLE), "voice_table.json")
        self.assertIn("voice_table.json", stage_cache.STAGES["voices"])


if __name__ == "__main__":
    unittest.main()
