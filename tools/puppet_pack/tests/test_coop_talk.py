"""Tests for coop_talk.py: co-op's chat window CoopTalk_00, the talk window's layout on the banner's class (row 340)."""
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import byml, coop_menu as cm, coop_talk as ct, sarc, ui_pack  # noqa: E402
from test_ui_pack import make_layout, make_msbt  # noqa: E402
from test_pause_menu import _Plain, _Table  # noqa: E402

# Shaped as the talk window's layout (MessageDialog_00): the plain window, its name plate, its text, the A prompt and
# the reply buttons.
TALK = [("RootPane", -1), ("N_Pos_00", 0), ("N_InOut_00", 1), ("N_Message_00", 2), ("P_MessageBase_00", 3),
        ("N_Name_00", 2), ("T_Name_00", 5), ("N_Text_00", 2), ("T_Message_00", 7), ("N_ABtn_00", 2),
        ("N_Btn_00", 2), ("Pa_Btn_00", 10)]
LANGS = ("EUfr", "USen")


def talk(name=ct.SOURCE, tree=TALK):
    return cm.rename(make_layout(tree, {}), name)


def rows():
    return [{"Name": ct.BANNER, "BodyLayoutFile": ct.BANNER, "Class": ct.CLASS, "SortKey": 4003},
            {"Name": ct.SOURCE, "BodyLayoutFile": ct.SOURCE, "Class": ct.SOURCE_CLASS, "SortKey": 9000,
             "IsEnableControl": True}]


class LayoutTest(unittest.TestCase):
    def test_layout(self):
        d = ct.make_layout(talk())
        self.assertEqual(cm.layout_name(d), ct.SCREEN)
        self.assertEqual([p.name for p in ui_pack.read_layout(d)[0]], [n for n, _ in TALK])
        for n in ct.HIDE:
            self.assertFalse(ct.shown(d, n), n)
        for n in ct.NEEDED:
            self.assertTrue(ct.shown(d, n), n)

    def test_refused(self):
        with self.assertRaises(ct.CoopTalkError):   # (no name plate)
            ct.make_layout(talk(tree=[t for t in TALK if t[0] != "T_Name_00"][:6]))
        with self.assertRaises(ct.CoopTalkError):   # (another layout)
            ct.make_layout(talk(name="SimpleInfo_00"))
        with self.assertRaises(ct.CoopTalkError):   # (the text stored hidden: the game's file is not as made against)
            ct.make_layout(_hidden(talk(), "T_Message_00"))


def _hidden(d, name):
    out = bytearray(d)
    p = next(p for p in ui_pack.read_layout(d)[0] if p.name == name)
    struct.pack_into("<I", out, p.record + 0x38, struct.unpack_from("<I", out, p.record + 0x38)[0] & ~1)
    return bytes(out)


class TablesTest(unittest.TestCase):
    def test_row(self):
        out = ct.add_row(rows())
        ours = next(r for r in out if r["Name"] == ct.SCREEN)
        self.assertEqual(ours["Class"], ct.CLASS)
        self.assertEqual(ours["BodyLayoutFile"], ct.SCREEN)
        self.assertNotIn("IsEnableControl", ours)   # (never reads the pad)
        self.assertNotIn("LifetimeGroup", ours)     # (made by the module when a line is due: no Resident heap at boot)
        self.assertIs(ours.get("IsHeapReverse"), True)   # (at the top of the free block: its unload leaves no hole, 0151)
        self.assertNotIn("HeapInitialSize", ours)
        self.assertLess(ours["SortKey"], 3000)      # (the subtitle line, the banner and the talk window over ours)
        self.assertEqual([r["Name"] for r in out], sorted(r["Name"] for r in out))
        self.assertEqual(len(ct.add_row(out)), len(out))   # (once)

    def test_row_refused(self):
        with self.assertRaises(ct.CoopTalkError):
            ct.add_row([r for r in rows() if r["Name"] != ct.SOURCE])
        with self.assertRaises(ct.CoopTalkError):
            ct.add_row([r for r in rows() if r["Name"] != ct.BANNER])
        low = rows()
        low[1]["SortKey"] = 2000
        with self.assertRaises(ct.CoopTalkError):
            ct.add_row(low)
        pad = rows() + [{"Name": "ShopBuy_00", "SortKey": 1000, "IsEnableControl": True}]
        with self.assertRaises(ct.CoopTalkError):   # (a screen that reads the pad under ours)
            ct.add_row(pad)
        ct.add_row(rows() + [{"Name": "Pointer_00", "SortKey": 1000, "IsEnableControl": True}])   # (the pointer)

    def test_category(self):
        cat = ct.add_category({"Common": ["BalloonMessage_00", ct.SOURCE, "Title_00"]})
        self.assertEqual(cat["Common"], ["BalloonMessage_00", ct.SCREEN, ct.SOURCE, "Title_00"])
        with self.assertRaises(ct.CoopTalkError):
            ct.add_category({"Common": ["Title_00"]})


class BuildTest(unittest.TestCase):
    def romfs(self, root, layout=None):
        files = {
            ct.COMMON_ARCHIVE: sarc.write([(ct.SOURCE + ".buil", layout or talk())] * 4, data_align=16),
            ct.CATEGORY: byml.dumps({"Common": ["ActionGuide_00", ct.SOURCE, "SimpleInfo_00"]}),
            ct.SCREENS: byml.dumps(rows()),
        }
        for lang in LANGS:
            files["Mals/%s.Product.110.sarc.zs" % lang] = sarc.write(
                {ct.MSG % ct.SOURCE: make_msbt([("T_Name_00", "Saria")]), "Other.msbt": b"x"})
        files["Mals/XXen.Product.110.sarc.zs"] = sarc.write({"Other.msbt": b"x"})
        for rel, data in files.items():
            path = os.path.join(root, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)

    def run_build(self, layout=None):
        with tempfile.TemporaryDirectory() as root:
            self.romfs(root, layout)
            table = _Table({ct.COMMON_ARCHIVE[:-3]: 100000, ct.CATEGORY[:-3]: 900, ct.SCREENS[:-3]: 900})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)
            written = {}
            try:
                ct.build(root, "out", _Plain(), table, lambda out, rel, data: written.__setitem__(rel, data),
                         lambda d, raw, data: data, log=lambda s: None)
            except (ct.CoopTalkError, ui_pack.UiPackError) as e:
                return written, e
            return written, None

    def test_build(self):
        written, err = self.run_build()
        self.assertIsNone(err)
        entries = sarc.read_entries(written[ct.COMMON_ARCHIVE])
        ours = [d for n, d in entries if n == ct.SCREEN + ".buil"]
        self.assertEqual(len(ours), ct.COPIES)
        self.assertEqual(cm.layout_name(ours[0]), ct.SCREEN)
        self.assertIn(ct.SCREEN, byml.loads(written[ct.CATEGORY])["Common"])
        self.assertIn(ct.SCREEN, [r["Name"] for r in byml.loads(written[ct.SCREENS])])
        for lang in LANGS:
            msgs = dict(sarc.read_entries(written["Mals/%s.Product.110.sarc.zs" % lang]))
            self.assertEqual(msgs[ct.MSG % ct.SCREEN], msgs[ct.MSG % ct.SOURCE])
        self.assertNotIn("Mals/XXen.Product.110.sarc.zs", written)

    def test_all_or_nothing(self):
        written, err = self.run_build(layout=talk(tree=TALK[:5]))
        self.assertIsInstance(err, ct.CoopTalkError)
        self.assertEqual(written, {})


GAME = os.environ.get("COOP_TEST_ROMFS", "")


@unittest.skipUnless(GAME and os.path.isdir(GAME), "COOP_TEST_ROMFS: the game's romfs (read only), for the real files")
class GameFilesTest(unittest.TestCase):
    def test_real_files(self):
        from puppet_pack import zs
        dicts = zs.Dicts.from_romfs(GAME)
        files, growth = ct.make(ui_pack.PackRun(GAME, _Table({})), dicts, lambda d, raw, data: data)
        out = byml.loads(files[ct.SCREENS])
        keys = {r["Name"]: r.get("SortKey") for r in out}
        ours = next(r for r in out if r["Name"] == ct.SCREEN)
        self.assertNotIn("IsEnableControl", ours)
        # every screen that reads the pad, the subtitle line, the banner and the talk window draw over ours
        for r in out:
            if r["Name"] not in (ct.SCREEN,) + ct.UNDER_OURS and (r.get("IsEnableControl") or
                                           r["Name"] in (ct.SOURCE, ct.BANNER, "MessageInGame_00")):
                self.assertGreater(r["SortKey"], keys[ct.SCREEN], r["Name"])
        lay = next(d for n, d in sarc.read_entries(files[ct.COMMON_ARCHIVE]) if n == ct.SCREEN + ".buil")
        for n in ct.NEEDED:
            self.assertTrue(ct.shown(lay, n), n)
        for n in ct.HIDE:
            self.assertFalse(ct.shown(lay, n), n)
        self.assertGreaterEqual(len([r for r in growth if r[0].startswith("Mals/")]), 1)


if __name__ == "__main__":
    unittest.main()
