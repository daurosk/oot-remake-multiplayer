# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit test (no game): test_dropin_longshot.pin_file / pin_tag follow hookshot/PIN-v4 only (the Longshot 3 pin is gone)."""
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
INGAME = os.path.join(os.path.dirname(HERE), "ingame")
sys.path.insert(0, INGAME)
import pair as P                      # noqa: E402
import test_dropin_longshot as T      # noqa: E402


class PinRead(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.TemporaryDirectory()
        self.v4 = os.path.join(self.d.name, "PIN-v4")

    def tearDown(self):
        self.d.cleanup()

    def w(self, path, text):
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)

    def test_v4(self):
        self.w(self.v4, "runtime=Longshot\ntag=v4.1.0\n")
        self.assertEqual(T.pin_file(self.v4), self.v4)
        self.assertEqual(T.pin_tag(T.pin_file(self.v4)), "v4.1.0")

    def test_missing(self):
        with self.assertRaises(P.SetupFail):
            T.pin_file(self.v4)

    def test_malformed_no_tag(self):
        self.w(self.v4, "runtime=Longshot\n# tag=v9\ntag=\n")
        with self.assertRaises(P.SetupFail):
            T.pin_tag(self.v4)

    def test_real_pin_v4(self):
        self.assertEqual(T.pin_tag(T.PIN_V4), "v4.2.0")

    def test_no_old_pin_name(self):
        self.assertFalse(hasattr(T, "PIN_OLD"))


if __name__ == "__main__":
    unittest.main()
