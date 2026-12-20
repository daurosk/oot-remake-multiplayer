"""Tests for tools/game_scan/save_place_diff.py on two small made-up saves. No game files.

    python -I tools/game_scan/tests/test_save_place_diff.py
"""
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import save_place_diff as spd  # noqa: E402

SAVE_POS = spd.murmur3("PlayerStatus.SavePos")
BANC = spd.murmur3("Sequence_CurrentBanc")


def make_save(bools, vec, banc, keys=()):
    """A save with Bool entries, one Vector3 (SavePos) and one String64 (the banc) in the pool, and a key set."""
    pooled = [(10, SAVE_POS, struct.pack("<3f", *vec)), (16, BANC, banc.encode().ljust(64, b"\0"))]
    n_records = 0x20 + 2 + len(bools) + len(pooled)  # openers, end record + its pair, entries
    pool = 0x20 + 8 * n_records
    table, blob, at = b"", b"", pool
    offsets = {}
    for _, h, raw in pooled:
        offsets[h] = at
        blob += raw
        at += len(raw)
    keys_at = at if keys else 0
    for t in range(0x20):
        table += struct.pack("<II", 0, t)
        if t == 0:
            table += b"".join(struct.pack("<II", h, v) for h, v in bools)
        for pt, h, _ in pooled:
            if pt == t:
                table += struct.pack("<II", h, offsets[h])
    table += struct.pack("<II", 0, 0x20) + struct.pack("<II", 0x1234, keys_at)
    head = struct.pack("<III", spd.sf.MAGIC, 7, pool) + b"\0" * 20
    data = head + table + blob
    if keys:
        data += b"".join(struct.pack("<Q", k) for k in sorted(keys)) + b"\0" * 8
    return data


class DiffTest(unittest.TestCase):
    def setUp(self):
        self.base = make_save([(0x11111111, 1), (0x22222222, 0)], (53.2, 151.7, 121.7), "HyruleField_Adult")
        self.arena = make_save([(0x11111111, 1), (0x22222222, 1)], (0.0, 171.0, -11.3), "GanondorfStage",
                               keys=(0x5dccb6fe0824925a,))

    def test_values_read_pool_types(self):
        v = spd.values(self.base)
        self.assertEqual(v[(16, BANC)], "HyruleField_Adult")
        self.assertEqual(v[(10, SAVE_POS)], (53.2, 151.7, 121.7))
        self.assertEqual(v[(0, 0x22222222)], 0)

    def test_diff_finds_the_place(self):
        changed, only_a, only_b, added, gone = spd.diff(self.base, self.arena)
        got = {(t, h) for t, h, _, _ in changed}
        self.assertEqual(got, {(0, 0x22222222), (10, SAVE_POS), (16, BANC)})
        self.assertEqual((only_a, only_b, gone), ([], [], []))
        self.assertEqual(added, [0x5dccb6fe0824925a])

    def test_same_save_no_diff(self):
        self.assertEqual(spd.diff(self.base, self.base), ([], [], [], [], []))

    def test_report_names_place_flags(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = os.path.join(d, "a.sav"), os.path.join(d, "b.sav")
            with open(a, "wb") as f:
                f.write(self.base)
            with open(b, "wb") as f:
                f.write(self.arena)
            before = (os.path.getmtime(a), os.path.getmtime(b))
            text = spd.report(a, b, extra_names=[d])
            self.assertEqual(before, (os.path.getmtime(a), os.path.getmtime(b)))  # read only
        self.assertIn("3 changed, 0 only in base, 0 only in other, keys +1 -0", text)
        self.assertIn("Sequence_CurrentBanc", text)
        self.assertIn("'HyruleField_Adult' -> 'GanondorfStage'", text)
        self.assertIn("PlayerStatus.SavePos", text)

    def test_bad_save_is_an_error(self):
        with tempfile.TemporaryDirectory() as d:
            a = os.path.join(d, "a.sav")
            with open(a, "wb") as f:
                f.write(b"\0" * 64)
            self.assertEqual(spd.main([a, a]), 2)


if __name__ == "__main__":
    unittest.main()
