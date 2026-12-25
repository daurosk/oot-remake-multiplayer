"""Tests for banner_wide.py: the banner's strip stored wide."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import banner_wide as bw, coop_menu as cm, sarc, ui_pack  # noqa: E402
from test_ui_pack import make_layout  # noqa: E402

TREE = [("RootPane", -1), ("C_Capture_00", 0), ("T_Text_00", 1), ("N_Pos_00", 0), ("N_In_00", 3), ("W_Bg_00", 4),
        ("P_Capture_00", 4)]
SIZES = {"C_Capture_00": 1700.0, "T_Text_00": 2100.0, "W_Bg_00": 1880.0, "P_Capture_00": 1700.0}


def with_masks(d, x):
    """The layout with P_Capture_00's material (the line's picture and two masks, one mirrored, at x) and an In
    animation: one other curve, then each mask's x held at x."""
    out = bytearray(d)

    def add(data):
        out.extend(b"\0" * (-len(out) % 8))
        out.extend(data)
        return len(out) - len(data)

    def table(records):
        return add(struct.pack("<%dQ" % len(records), *records))

    def dictionary(at, name, record):
        struct.pack_into("<QQQII", out, ui_pack._root(d) + at, table([add(name)]), table([record]), table([1]), 1, 8)

    def curve(change, *values):
        v = add(struct.pack("<%df" % len(values), *values))
        return table([0, add(struct.pack("<ffQII", change, 0.0, v, len(values), 4))])

    matrices = [add(struct.pack("<12f", 0, 0, 0, 0, sx, 1, tx, 0, 0, 0, 0, 0)) for sx, tx in ((1, 0), (1, x), (-1, x))]
    dictionary(0x38, b"P_Capture_00\0", add(struct.pack("<QII", table(matrices), 3, 8)))
    curves = table([curve(1.0, 0, 0, 1, 0), curve(0.0, x, 0, x, 0), curve(0.0, x, 0, x, 0)])
    dictionary(0x138, b"In\0", table([add(struct.pack("<3QQII", 0, 0, 0, curves, 3, 8))]))
    return bytes(out)


def banner(sizes=SIZES, tree=TREE, mask=8.0):
    out = bytearray(with_masks(cm.rename(make_layout(tree, {}), bw.LAYOUT), mask))
    for p in ui_pack.read_layout(bytes(out))[0]:
        if p.name in sizes:
            struct.pack_into("<f", out, p.record + bw.SIZE_AT, sizes[p.name])
    return bytes(out)


class _Reader:
    def __init__(self, data):
        self.data = data

    def read(self, rel):
        assert rel == bw.COMMON_ARCHIVE
        return self.data


class _Dicts:
    def decompress(self, raw):
        return raw


class BannerWideTest(unittest.TestCase):
    def test_only_the_widths_and_the_masks(self):
        d = banner()
        out = bw.widen(d)
        self.assertEqual({n: bw.width(out, n) for n in SIZES},
                         dict(SIZES, C_Capture_00=bw.WIDTH, P_Capture_00=bw.WIDTH))
        self.assertEqual(len(out), len(d))
        self.assertLessEqual(sum(a != b for a, b in zip(d, out)), 8 + 6 * 4)
        self.assertGreaterEqual(bw.WIDTH, bw.TEXT_WIDTH)   # (the module's wide line fits: FindWide)
        self.assertLess(bw.WIDTH, 3840)

    def test_no_mask_on_the_strip(self):
        def fade_starts(d):   # (from the middle, at rest and through the In animation)
            return min(bw.mask_x(d)) * bw.MASK_TILE - bw.MASK_TILE / 2

        d = banner()
        self.assertGreaterEqual(fade_starts(d), bw.GAME_WIDTH / 2)         # the game's own strip is clear of it
        self.assertLess(fade_starts(d), bw.TEXT_WIDTH / 2)                 # our wide line is not (the faint ends)
        self.assertGreaterEqual(fade_starts(bw.widen(d)), bw.WIDTH / 2)

    def test_refused(self):
        other = with_masks(cm.rename(make_layout(TREE, {}), "Other_00"), 8.0)
        for d in (banner(dict(SIZES, P_Capture_00=1600.0)), banner(tree=TREE[:-1]), other,
                  banner(mask=7.0), cm.rename(make_layout(TREE, {}), bw.LAYOUT)):
            with self.assertRaises(bw.BannerWideError):
                bw.widen(d)

    def test_every_copy_in_the_archive(self):
        name = bw.LAYOUT + ".buil"
        plain = sarc.write([("Other_00.buil", b"x" * 16)] + [(name, banner())] * 4, data_align=16)
        files, growth = bw.make(_Reader(plain), _Dicts(), lambda dicts, raw, made: made)
        entries = sarc.read_entries(files[bw.COMMON_ARCHIVE])
        self.assertEqual([bw.width(d, "C_Capture_00") for n, d in entries if n == name], [bw.WIDTH] * 4)
        self.assertEqual([d for n, d in entries if n != name], [b"x" * 16])
        self.assertEqual(growth[0][1], growth[0][2])


if __name__ == "__main__":
    unittest.main()
