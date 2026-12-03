"""Player row 437: the puppet pack is written at any folder depth (longpath.py), and says plainly when the folder is
too deep for the game to read it (Longshot reads no mod file past longpath.GAME_MAX characters on Windows)."""

import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))

from puppet_pack import build, byml, longpath, native_copy  # noqa: E402

PART = "x" * 50


def deep_dir(length):
    """A new temporary folder (not made yet) whose absolute path is at least `length` characters."""
    base = os.path.abspath(tempfile.mkdtemp(prefix="coop-longpath-"))
    path = base
    while len(path) < length:
        path = os.path.join(path, PART[:max(1, min(len(PART), length - len(path) - 1))])
    return base, path


def remove(base):
    shutil.rmtree(longpath.os_path(base, always=True), ignore_errors=True)


class WriteAnyDepthTest(unittest.TestCase):
    def test_write_and_read_past_260(self):
        # The player's case: <kit>\hookshot\game\mods\contents\...\CoopNative_Player_game__death__... .bgyml.tmp at
        # 261 characters was FileNotFoundError. Here the folder alone is past 260.
        base, deep = deep_dir(300)
        self.addCleanup(remove, base)
        path = os.path.join(deep, *native_copy.NATIVE_DEATH_TABLE.split("/"))
        self.assertGreater(len(path), 360)
        build.write(path, b"table")
        self.assertEqual(build.read(path), b"table")
        build.write(path, b"again")   # (over the one there: os.replace)
        self.assertEqual(build.read(path), b"again")
        self.assertFalse(os.path.exists(longpath.os_path(path + ".tmp")))

    def test_short_paths_unchanged(self):
        self.assertEqual(longpath.os_path("romfs/Pack/Actor/x.pack.zs"), "romfs/Pack/Actor/x.pack.zs")
        self.assertEqual(longpath.os_path(None), None)
        self.assertEqual(longpath.os_path("/" + PART * 6, windows=False), "/" + PART * 6)

    @unittest.skipUnless(os.name == "nt", "the extended form is Windows'")
    def test_extended_form(self):
        long = "C:\\" + "\\".join([PART] * 6) + "\\Pack/Actor/../Actor/x.bin"
        self.assertEqual(longpath.os_path(long), "\\\\?\\C:\\" + "\\".join([PART] * 6) + "\\Pack\\Actor\\x.bin")
        unc = "\\\\server\\share\\" + "\\".join([PART] * 6)
        self.assertEqual(longpath.os_path(unc), "\\\\?\\UNC\\server\\share\\" + "\\".join([PART] * 6))
        self.assertEqual(longpath.os_path(longpath.os_path(long)), longpath.os_path(long))   # (once only)
        self.assertEqual(longpath.plain(longpath.os_path(unc)), unc)
        self.assertEqual(longpath.os_path("C:\\a", always=True), "\\\\?\\C:\\a")

    @unittest.skipUnless(os.name == "nt", "the game's limit is Windows'")
    def test_long_files(self):
        base, deep = deep_dir(longpath.GAME_MAX - 20)
        self.addCleanup(remove, base)
        self.assertEqual(len(deep), longpath.GAME_MAX - 20)
        build.write(os.path.join(deep, "short.bin"), b"1")
        build.write(os.path.join(deep, "Pack", "Actor", "a_name_that_takes_it_past_the_games_limit.pack.zs"), b"2")
        found = longpath.long_files(base)
        self.assertEqual(len(found), 1)
        self.assertTrue(found[0].endswith("a_name_that_takes_it_past_the_games_limit.pack.zs"))
        self.assertFalse(found[0].startswith("\\\\?\\"))


@unittest.skipUnless(os.name == "nt", "the game's and PowerShell's limits are Windows'")
class FailedPackLeavesNothingLongTest(unittest.TestCase):
    # review-fix-longpath-437: a pack that failed must leave no file past GAME_MAX (nor folder past DIR_MAX): the kit's
    # PowerShell 5.1 Remove-Item cannot remove them, the partial pack stayed and the kept pack was moved inside it.
    def _run(self, result):
        import types
        base, deep = deep_dir(longpath.GAME_MAX - 60)
        self.addCleanup(remove, base)
        short = os.path.join(deep, "romfs", "a.bin")
        long_file = os.path.join(deep, "romfs", "Model", "x" * 40, "a_name_past_the_games_limit.bfres.zs")

        def run(*_args):
            build.write(short, b"1")
            build.write(long_file, b"2")
            if isinstance(result, Exception):
                raise result
            return result
        a = types.SimpleNamespace(mod_dir=deep, heap=[], skin=[])
        with mock.patch.object(build, "_main_build_run", run):
            if isinstance(result, Exception):
                with self.assertRaises(type(result)):
                    build._main_build(a, "romfs")
                code = None
            else:
                code = build._main_build(a, "romfs")
        return deep, short, long_file, code

    def _left_long(self, deep):
        left = []
        for d, _dirs, names in os.walk(longpath.os_path(deep, always=True)):
            if longpath.full_length(d) > longpath.DIR_MAX:
                left.append(d)
            left += [os.path.join(d, n) for n in names if longpath.too_long(os.path.join(d, n))]
        return left

    def test_error_exit_removes_long_files(self):
        deep, short, long_file, code = self._run(1)
        self.assertEqual(code, 1)
        self.assertEqual(self._left_long(deep), [])
        self.assertTrue(os.path.isfile(short))   # (short ones: the kit's Remove-Item takes them)

    def test_exception_removes_long_files(self):
        deep, _short, _long, _code = self._run(RuntimeError("boom"))
        self.assertEqual(self._left_long(deep), [])

    def test_success_keeps_everything(self):
        deep, short, long_file, code = self._run(0)
        self.assertEqual(code, 0)
        self.assertTrue(os.path.isfile(longpath.os_path(long_file)))


class TooDeepTest(unittest.TestCase):
    def test_hint(self):
        fits = os.path.abspath(os.sep + "a" * 100)
        self.assertEqual(longpath.move_hint(fits, windows=True), "")
        deep = os.path.abspath(os.sep + "a" * 300)
        hint = longpath.move_hint(deep, windows=True)
        self.assertIn("too deep", hint)
        self.assertIn(f"at least {len(deep) - longpath.GAME_MAX} characters shorter", hint)
        self.assertIn("C:\\Squadala", hint)
        self.assertEqual(longpath.move_hint(deep, windows=False), "")   # (Linux: the host's MAX_PATH is 4096)

    def test_error_text(self):
        deep = os.path.abspath(os.sep + "a" * 300)
        e = FileNotFoundError(2, "No such file or directory", deep)
        with mock.patch.object(longpath, "WINDOWS", True):
            text = build._os_error_text(e)
        self.assertIn("could not be written: No such file or directory", text)
        self.assertIn("Move the Squadala folder", text)
        self.assertNotIn("Traceback", text)
        e = OSError(28, "No space left on device", os.path.abspath(os.sep + "short"))
        self.assertNotIn("Move", build._os_error_text(e))

    def test_native_copies_left_out_when_the_game_cannot_read_the_table(self):
        # The copies' DeathParam names NATIVE_DEATH_TABLE; past GAME_MAX the game never finds it: no copies (the module
        # keeps those players on the puppet), with the plain line, and nothing written.
        romfs = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, romfs, True)
        death = os.path.join(romfs, *native_copy.PLAYER_DEATH_TABLE.split("/"))
        os.makedirs(os.path.dirname(death))
        with open(death, "wb") as f:
            f.write(byml.dumps({"CellList": {}, "TableType": "x"}))
        out = os.path.abspath(os.sep + "\\".join([PART] * 3))   # (+ the table's 87: past 259, never made)
        logs = []
        with mock.patch.object(longpath, "WINDOWS", True):
            made = native_copy.add_native_copies(romfs, out, None, None, {}, [], [], log=logs.append)
        self.assertEqual(made, [])
        self.assertTrue(any("native copies left out" in line and "too deep" in line for line in logs), logs)
        self.assertFalse(os.path.exists(out))


if __name__ == "__main__":
    unittest.main()
