"""Tests for talk_marks.py (row 341: the typing / talking / muted marks from the game's own font). Synthetic data only.

    python tools/puppet_pack/tests/test_talk_marks.py
"""
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import hud, nup, sarc, talk_marks  # noqa: E402


def font(points):
    """A plain OpenType font with only a cmap (format 4, one segment per code point)."""
    segs = sorted(points) + [0xFFFF]
    n = len(segs)
    sub = struct.pack(">HHHHHHH", 4, 0, 0, 2 * n, 0, 0, 0)
    sub += struct.pack(">%dH" % n, *segs) + b"\0\0" + struct.pack(">%dH" % n, *segs)
    sub += struct.pack(">%dh" % n, *([0] * n)) + struct.pack(">%dH" % n, *([0] * n))
    cmap = struct.pack(">HHHHI", 0, 1, 3, 1, 12) + sub
    head = b"OTTO" + struct.pack(">HHHH", 1, 16, 0, 0)
    return head + b"cmap" + struct.pack(">III", 0, 12 + 16, len(cmap)) + cmap


def obfuscate(plain):
    """hud.deobfuscate_font's input for a plain font (8 header bytes, then the font XORed with the key)."""
    key = hud.FONT_KEY * ((len(plain) + 3) // 4)
    size = bytes(x ^ k for x, k in zip(len(plain).to_bytes(4, "big"), hud.FONT_KEY))
    return b"\0\0\0\0" + size + bytes(x ^ k for x, k in zip(plain, key))


def buif(*fonts):
    """A .buif's strings as the game's has them (Font2 Normal.buif: the block names, then the fonts in turn)."""
    words = ["BFFH", "Nintendo.Ui.ResModels.UiFontResData", "BFSI", "Default", "StringPool", "BUIF"] + list(fonts)
    return b"\0\0".join(w.encode() for w in words) + b"\0"


class Plain:
    """Dicts stand-in: the test files are not compressed."""

    def decompress(self, raw):
        return raw


class TalkMarksTest(unittest.TestCase):
    def romfs(self, archives, fonts):
        root = tempfile.mkdtemp()
        os.makedirs(os.path.join(root, "Font2", "Scalable"))
        for name, data in archives.items():
            with open(os.path.join(root, "Font2", name), "wb") as f:
                f.write(sarc.write(data))
        for name, points in fonts.items():
            with open(os.path.join(root, "Font2", "Scalable", name + ".Nin_Ounce_NVN2.bfotf.zs"), "wb") as f:
                f.write(obfuscate(font(points)))
        return root

    def test_code_points_the_game_uses(self):
        # The code points cited in talk_marks.py / coop_talk_marks.h.
        self.assertEqual(dict(talk_marks.MARKS), {"typing": 0x2026, "talking": 0x266A, "muted": 0x00D7})

    def test_font_list_in_order(self):
        self.assertEqual(talk_marks.font_list(buif("Symbol", "CetraDisplayPro-Regular")),
                         ["Symbol", "CetraDisplayPro-Regular"])
        self.assertEqual(talk_marks.font_list(b"no fonts here"), [])

    def test_cmap(self):
        self.assertEqual(talk_marks.code_points(font({0x41, 0x266A})), {0x41, 0x266A})

    def test_every_mark_from_the_font_list(self):
        # As 1.1.x: the note only in Symbol (first), the ellipsis and the times sign in the Latin font.
        root = self.romfs({"Font.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Normal.buif": buif("Symbol", "Cetra")}},
                          {"Symbol": {0x2026, 0x266A}, "Cetra": {0x41, 0x2026, 0x00D7}})
        self.assertEqual(talk_marks.marks(root, Plain()), ["typing", "talking", "muted"])

    def test_a_missing_letter_is_no_mark(self):
        root = self.romfs({"Font.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Normal.buif": buif("Cetra")}},
                          {"Cetra": {0x41, 0x2026, 0x00D7}})
        self.assertEqual(talk_marks.marks(root, Plain()), ["typing", "muted"])

    def test_every_language_must_have_it(self):
        root = self.romfs({"Font.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Normal.buif": buif("Symbol")},
                           "Font_KRko.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Normal.buif": buif("Korean")}},
                          {"Symbol": {0x2026, 0x266A, 0x00D7}, "Korean": {0x2026}})
        self.assertEqual(talk_marks.marks(root, Plain()), ["typing"])

    def test_no_font_list_or_font_file_is_no_mark(self):
        root = self.romfs({"Font.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Other.buif": buif("Symbol")}},
                          {"Symbol": {0x2026, 0x266A, 0x00D7}})
        self.assertEqual(talk_marks.marks(root, Plain()), [])
        root = self.romfs({"Font.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Normal.buif": buif("Gone")}}, {})
        self.assertEqual(talk_marks.marks(root, Plain()), [])
        self.assertEqual(talk_marks.marks(tempfile.mkdtemp(), Plain()), [])

    def test_nup_files_give_the_same_marks(self):
        # nup-parity-0140: a .nup build extracted no Font2 file, so a kit pack's talk_marks was always [].
        root = self.romfs({"Font.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Normal.buif": buif("Symbol", "Cetra")},
                           "Font_KRko.Product.100.Nin_Ounce_NVN2.bfarc.zs": {"Normal.buif": buif("Symbol")}},
                          {"Symbol": {0x2026, 0x266A, 0x00D7}, "Cetra": {0x41}, "Unused": {0x2026}})
        files = {}
        for base, _d, names in os.walk(root):
            for n in names:
                with open(os.path.join(base, n), "rb") as f:
                    files[os.path.relpath(os.path.join(base, n), root).replace("\\", "/")] = (f.read(), nup.CODEC_RAW)
        path = os.path.join(tempfile.mkdtemp(), "game.nup")
        nup.write_nup(path, [(0x0400486024DEC000, 0, nup.KIND_BASE, files)])
        out = tempfile.mkdtemp()
        with nup.Nup(path) as n:
            rels = talk_marks.nup_files(n, Plain())
            for rel in rels:
                nup.write_under(out, rel, n.read(rel))
        self.assertEqual(sorted(rels), ["Font2/Font.Product.100.Nin_Ounce_NVN2.bfarc.zs",
                                        "Font2/Font_KRko.Product.100.Nin_Ounce_NVN2.bfarc.zs",
                                        "Font2/Scalable/Cetra.Nin_Ounce_NVN2.bfotf.zs",
                                        "Font2/Scalable/Symbol.Nin_Ounce_NVN2.bfotf.zs"])   # (not Unused)
        self.assertEqual(talk_marks.marks(out, Plain()), talk_marks.marks(root, Plain()))
        self.assertEqual(talk_marks.marks(out, Plain()), ["typing", "talking", "muted"])


if __name__ == "__main__":
    unittest.main()
