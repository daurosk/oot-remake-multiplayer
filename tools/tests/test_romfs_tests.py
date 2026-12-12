"""tools/romfs_tests.py: the line `romfs tests: ran <n>, skipped <n>`, and a red exit when a set variable's tests skip."""
import os
import subprocess
import sys
import tempfile
import unittest

TOOL = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "romfs_tests.py")

FAKE = '''
import os, unittest
GAME = os.environ.get("COOP_TEST_ROMFS", "")

@unittest.skipUnless(GAME and os.path.isdir(GAME), "COOP_TEST_ROMFS: the game's romfs")
class RealFiles(unittest.TestCase):
    def test_a(self):
        self.assertTrue(os.path.isdir(GAME))
    def test_b(self):
        self.assertTrue(True)

class Plain(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("COOP_GAME_MAIN"), "COOP_GAME_MAIN not set")
    def test_main(self):
        self.assertTrue(os.path.isfile(os.environ["COOP_GAME_MAIN"]))
    @unittest.skip("numpy is not installed")
    def test_other_skip(self):
        pass
'''


class RomfsTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.tests = os.path.join(self.tmp.name, "tests")
        os.mkdir(self.tests)
        with open(os.path.join(self.tests, "test_fake.py"), "w") as f:
            f.write(FAKE)

    def run_tool(self, **env):
        e = {k: v for k, v in os.environ.items() if k not in ("COOP_TEST_ROMFS", "COOP_GAME_MAIN")}
        e.update(env)
        p = subprocess.run([sys.executable, "-I", TOOL, "--dirs", self.tests], env=e, capture_output=True, text=True)
        return p.returncode, p.stdout

    def test_without_the_files_it_says_ran_0_and_passes(self):
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        self.assertIn("romfs tests: ran 0, skipped 3\n", out)       # not the unrelated numpy skip

    def test_with_the_files_it_runs_them(self):
        main = os.path.join(self.tmp.name, "main")
        open(main, "w").close()
        code, out = self.run_tool(COOP_TEST_ROMFS=self.tmp.name, COOP_GAME_MAIN=main)
        self.assertEqual(code, 0, out)
        self.assertIn("romfs tests: ran 3, skipped 0\n", out)

    def test_a_set_variable_whose_tests_skip_is_red(self):
        code, out = self.run_tool(COOP_TEST_ROMFS=os.path.join(self.tmp.name, "no-such-folder"))
        self.assertEqual(code, 1, out)
        self.assertIn("romfs tests: ran 0, skipped 3\n", out)
        self.assertIn("FAIL: COOP_TEST_ROMFS is set but 2 of its 2 tests skipped", out)

    def test_a_failing_romfs_test_is_red(self):
        with open(os.path.join(self.tests, "test_fake.py"), "a") as f:
            f.write("\nclass Broken(unittest.TestCase):\n    @unittest.skipUnless(os.environ.get('COOP_TEST_ROMFS'), 'COOP_TEST_ROMFS')\n"
                    "    def test_x(self):\n        self.fail('x')\n")
        code, out = self.run_tool(COOP_TEST_ROMFS=self.tmp.name)
        self.assertEqual(code, 1, out)
        self.assertIn("1 romfs test(s) failed", out)


if __name__ == "__main__":
    unittest.main()
