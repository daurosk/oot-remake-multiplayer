"""Tests for form_swap_ui.py: co-op's form swap screen CoopFormSwap_00 (row 342 P-MENU), the item choice's layout with
its slots on the banner's class."""
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import byml, coop_menu as cm, form_swap_ui as fs, msbt, sarc, ui_pack  # noqa: E402
from test_ui_pack import make_layout, make_msbt  # noqa: E402
from test_pause_menu import _Plain, _Table  # noqa: E402

LANGS = ("EUfr", "USen")

# Shaped as the game's files (1.1.1, read: form_swap_ui notes), with their places and sizes: (name, parent, tx, ty, w, h).
SCREEN = [("RootPane", -1, 0, 0, 0, 0), ("P_Bg_00", 0, 0, -1080, 3840, 1362), ("C_CaptureR_00", 0, 1776, 60, 288, 890),
          ("C_CaptureL_00", 0, -1776, 60, 288, 890), ("N_InOut_00", 0, 0, 0, 80, 80),
          ("Pa_Guide_02", 4, 1795, -1017, 200, 200), ("Pa_SlideListB_00", 4, 0, 0, 3840, 2112),
          ("Pa_SortWindow_00", 4, 0, 600, 3840, 1032), ("A_Guide_00", 4, 0, 474, 1372, 80),
          ("Pa_Guide_01", 8, 0, 0, 200, 200), ("A_Guide_01", 4, 0, -602, 1372, 80),
          ("Pa_Guide_00", 10, 0, 0, 200, 200), ("P_MaskR_00", 0, 1776, 60, 288, 890),
          ("P_MaskL_00", 0, -1776, 60, 288, 890)]
SCREEN_PARTS = {"Pa_Guide_02": ("PaGuideKey_00", []), "Pa_SlideListB_00": (fs.LIST, []),
                "Pa_SortWindow_00": ("PaShortCutSortWindow_00", []), "Pa_Guide_01": ("PaGuideKey_00", []),
                "Pa_Guide_00": ("PaGuideKey_00", [])}
LIST = [("RootPane", -1, 0, 0, 0, 0), ("N_Cursor_00", 0, 0, 64, 60, 80), ("P_CursorLine_00", 1, 0, 0, 440, 440),
        ("N_Arrow_00", 0, -220, 64, 60, 80), ("N_Arrow_01", 0, 220, 64, 60, 80), ("N_All_00", 0, 0, 0, 60, 80),
        ("N_SlideListAll_00", 5, 0, 0, 90, 120), ("T_Text_00", 6, 0, -376, 1700, 120),
        ("S_ScissorHT_00", 6, 0, 256, 3840, 1600), ("N_SlideList_00", 8, 0, -190, 3840, 890)]
SLOT = [("RootPane", -1, 0, 0, 0, 0), ("N_All_00", 0, 0, 0, 60, 80), ("N_ShortCut", 1, 0, 0, 200, 200),
        ("P_ShortcutBg_01", 2, 0, 0, 380, 380), ("N_Item_00", 1, 0, 0, 60, 80), ("N_ReplaceIcon_00", 4, 0, 0, 60, 80),
        ("Pa_ReplaceIcon_00", 5, 0, 0, 540, 540), ("N_Num_00", 4, 126, -104, 60, 80)]
SLOT_PARTS = {"Pa_ReplaceIcon_00": ("PaReplaceIcon_00", [])}
HOLDER = [("RootPane", -1, 0, 0, 0, 0), ("N_ScaleR_00", 0, 0, 0, 10, 10), ("Pa_SelectItem_00", 1, -294, -258, 380, 492)]
HOLDER_PARTS = {"Pa_SelectItem_00": (fs.SLOT, [])}


def build(tree, parts, name, change=None):
    d = bytearray(make_layout([(n, p) for n, p, *_ in tree], parts))
    by = {p.name: p for p in ui_pack.read_layout(bytes(d))[0]}
    for n, _, tx, ty, w, h in tree:
        if change and n in change:
            tx, ty, w, h = change[n]
        struct.pack_into("<2f", d, by[n].record + 0x1c, tx, ty)
        struct.pack_into("<2f", d, by[n].record + 0x2c, w, h)
    return cm.rename(bytes(d), name)


def files(screen_change=None, list_change=None):
    return (build(SCREEN, SCREEN_PARTS, fs.SOURCE, screen_change), build(LIST, {}, fs.LIST, list_change),
            build(SLOT, SLOT_PARTS, fs.SLOT), build(HOLDER, HOLDER_PARTS, fs.SLOT_HOLDER))


def rows():
    return [{"Name": fs.BANNER, "BodyLayoutFile": fs.BANNER, "Class": fs.CLASS, "SortKey": 4003},
            {"Name": fs.BACKDROP_ROW, "BodyLayoutFile": fs.BACKDROP_ROW, "Class": "UIShortCutBGScreen",
             "SortKey": 6500, "DrawUnitId": 1},
            {"Name": fs.SOURCE_ROW, "BodyLayoutFile": fs.SOURCE, "Class": fs.SOURCE_CLASS, "SortKey": 6700,
             "IsEnableControl": True, "DrawUnitId": 1, "IsAllocTextureDataOnInitialize": True}]


def hidden(d, name):
    p = next(p for p in ui_pack.read_layout(d)[0] if p.name == name)
    return not struct.unpack_from("<I", d, p.record + 0x38)[0] & 1


class LayoutTest(unittest.TestCase):
    def test_places(self):
        screen, slide, slot, _ = files()
        self.assertEqual(fs.slot_places(screen, slide, slot),
                         [(-1320.0, 66.0), (-880.0, 66.0), (-440.0, 66.0), (0.0, 66.0), (440.0, 66.0), (880.0, 66.0),
                          (1320.0, 66.0)])

    def test_layout(self):
        d = fs.make_layout(*files())
        self.assertEqual(cm.layout_name(d), fs.SCREEN)
        panes, _ = ui_pack.read_layout(d)
        self.assertEqual([p.name for p in panes][:len(SCREEN)], [t[0] for t in SCREEN])   # (nothing moved)
        slots = [fs.SLOT_NAME % i for i in range(fs.SLOTS)]
        self.assertEqual([p.name for p in panes][len(SCREEN):], slots)
        self.assertEqual(dict(ui_pack.part_layouts(d))[slots[0]], fs.SLOT)
        for i, n in enumerate(slots):
            self.assertEqual(fs.origin(d, n), ((i - 3) * 440.0, 66.0))
            self.assertEqual(fs.pane(d, n)[2:], (380.0, 492.0))
            self.assertFalse(hidden(d, n), n)
        for n in fs.HIDE:
            self.assertTrue(hidden(d, n), n)
        for n in ("Pa_SlideListB_00", "A_Guide_01", "Pa_Guide_00", "Pa_Guide_02"):
            self.assertFalse(hidden(d, n), n)

    def test_refused(self):
        with self.assertRaises(fs.FormSwapError):   # (another layout)
            fs.make_layout(cm.rename(files()[0], "SimpleInfo_00"), *files()[1:])
        with self.assertRaises(fs.FormSwapError):   # (the arrows do not mark the cursor frame)
            fs.make_layout(*files(list_change={"N_Arrow_01": (300, 64, 60, 80)}))
        with self.assertRaises(fs.FormSwapError):   # (the row does not fit between the list's edges)
            fs.make_layout(*files(screen_change={"C_CaptureR_00": (1300, 60, 288, 890)}))
        screen, slide, slot, _ = files()
        with self.assertRaises(fs.FormSwapError):   # (no stored slot to take the size from)
            fs.make_layout(screen, slide, slot, build(HOLDER, {}, fs.SLOT_HOLDER))
        with self.assertRaises(fs.FormSwapError):   # (the list without its cursor)
            fs.make_layout(screen, build([t for t in LIST if t[0] != "T_Text_00"], {}, fs.LIST), slot, files()[3])


class TablesTest(unittest.TestCase):
    def test_row(self):
        out = fs.add_row(rows())
        ours = next(r for r in out if r["Name"] == fs.SCREEN)
        self.assertEqual(ours["Class"], fs.CLASS)
        self.assertEqual(ours["BodyLayoutFile"], fs.SCREEN)
        self.assertNotIn("IsEnableControl", ours)   # (never reads the pad)
        self.assertEqual(ours["SortKey"], 6699)     # (over the backdrop, under the item choice)
        self.assertEqual((ours["DrawUnitId"], ours["IsAllocTextureDataOnInitialize"]), (1, True))
        self.assertEqual([r["Name"] for r in out], sorted(r["Name"] for r in out))
        self.assertEqual(len(fs.add_row(out)), len(out))   # (once)

    def test_row_refused(self):
        for gone in (fs.SOURCE_ROW, fs.BANNER, fs.BACKDROP_ROW):
            with self.assertRaises(fs.FormSwapError):
                fs.add_row([r for r in rows() if r["Name"] != gone])
        tight = rows()
        tight[1]["SortKey"] = 6699
        with self.assertRaises(fs.FormSwapError):
            fs.add_row(tight)

    def test_category(self):
        cat = fs.add_category({"Common": ["ActionGuide_00", fs.SOURCE, "Title_00"]})
        self.assertEqual(cat["Common"], ["ActionGuide_00", fs.SCREEN, fs.SOURCE, "Title_00"])
        with self.assertRaises(fs.FormSwapError):
            fs.add_category({"Common": ["Title_00"]})

    def test_messages(self):
        src = make_msbt([("Pa_Guide_00-T_Guide_00", "Select"), (fs.SELECT_ICON, ""),
                         ("Pa_Guide_02-T_Guide_00", "Back"), ("Pa_Guide_02-T_Icon_00", "")])
        m = msbt.read(fs.make_messages(src))
        self.assertEqual(m.text(fs.SELECT_ICON), [""])
        self.assertEqual(m.text("Pa_Guide_00-T_Guide_00"), ["Select"])   # (the game's own words)
        self.assertEqual(m.text("Pa_Guide_02-T_Icon_00"), [""])


class BuildTest(unittest.TestCase):
    def romfs(self, root, layouts):
        screen, slide, slot, holder = layouts
        common = [(fs.SOURCE + ".buil", screen), (fs.LIST + ".buil", slide), (fs.SLOT + ".buil", slot),
                  (fs.SLOT_HOLDER + ".buil", holder)]
        files_ = {
            fs.COMMON_ARCHIVE: sarc.write(common * 4, data_align=16),
            fs.CATEGORY: byml.dumps({"Common": ["ActionGuide_00", fs.SOURCE, "SimpleInfo_00"]}),
            fs.SCREENS: byml.dumps(rows()),
        }
        for lang in LANGS:
            files_["Mals/%s.Product.110.sarc.zs" % lang] = sarc.write(
                {fs.MSG % fs.SOURCE: make_msbt([(fs.SELECT_ICON, "")]), "Other.msbt": b"x"})
        files_["Mals/XXen.Product.110.sarc.zs"] = sarc.write({"Other.msbt": b"x"})
        for rel, data in files_.items():
            path = os.path.join(root, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)

    def run_build(self, layouts):
        with tempfile.TemporaryDirectory() as root:
            self.romfs(root, layouts)
            table = _Table({fs.COMMON_ARCHIVE[:-3]: 200000, fs.CATEGORY[:-3]: 900, fs.SCREENS[:-3]: 900})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)
            written = {}
            try:
                fs.build(root, "out", _Plain(), table, lambda out, rel, data: written.__setitem__(rel, data),
                         lambda d, raw, data: data, log=lambda s: None)
            except (fs.FormSwapError, ui_pack.UiPackError) as e:
                return written, e
            return written, None

    def test_build(self):
        written, err = self.run_build(files())
        self.assertIsNone(err)
        entries = sarc.read_entries(written[fs.COMMON_ARCHIVE])
        ours = [d for n, d in entries if n == fs.SCREEN + ".buil"]
        self.assertEqual(len(ours), fs.COPIES)
        self.assertEqual(cm.layout_name(ours[0]), fs.SCREEN)
        self.assertIn(fs.SCREEN, byml.loads(written[fs.CATEGORY])["Common"])
        self.assertIn(fs.SCREEN, [r["Name"] for r in byml.loads(written[fs.SCREENS])])
        for lang in LANGS:
            msgs = dict(sarc.read_entries(written["Mals/%s.Product.110.sarc.zs" % lang]))
            self.assertEqual(msbt.read(msgs[fs.MSG % fs.SCREEN]).text(fs.SELECT_ICON), [""])
        self.assertNotIn("Mals/XXen.Product.110.sarc.zs", written)

    def test_all_or_nothing(self):
        screen, slide, slot, _ = files()
        written, err = self.run_build((screen, slide, slot, build(HOLDER, {}, fs.SLOT_HOLDER)))
        self.assertIsInstance(err, fs.FormSwapError)
        self.assertEqual(written, {})


if __name__ == "__main__":
    unittest.main()
