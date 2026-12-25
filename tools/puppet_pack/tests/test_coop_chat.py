"""Tests for coop_chat.py: co-op's chat log CoopChat_00 (design-chat-global-private-0143 phase 1), the talk window's
smallest layout with one part (PlayerStatus3D_00) with N_Pos_00 hidden and 20 hidden part copies under RootPane, on the
banner's class; never the talk window's layout again (fix-crash-screen-alloc-null-0144: its hidden dialog cost 1.3 MB of
the screens' heap at boot).

LAYOUT RULE (layout-insert-every-strip): the real-files tests make the member from the game's own romfs and put it,
as the kit's start merge does (merge_members: the pack's members the winner lacks go into the winner's archive), into
each Common it can be served in: the game's (COOP_TEST_ROMFS), the Character Select mod's (COOP_TEST_CHARSEL_ROMFS: his
mod's romfs folder, with his UIScreen and layout category) and a seed's merged one (COOP_TEST_SEED_ROMFS: a kit's
randomizer-* mod romfs after the start merge), then re-read every layout of the archive.
"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import byml, coop_chat as cc, coop_menu as cm, coop_talk as ct, sarc, ui_pack  # noqa: E402
from test_ui_pack import make_layout, make_msbt  # noqa: E402
from test_pause_menu import _Plain, _Table  # noqa: E402

# Shaped as the talk window's layout (MessageDialog_00): N_Pos_00 over the whole dialog, its A prompt part Pa_ABtn_00.
TALK = [("RootPane", -1), ("N_Pos_00", 0), ("N_InOut_00", 1), ("N_Message_00", 2), ("P_MessageBase_00", 3),
        ("N_Name_00", 2), ("T_Name_00", 5), ("N_Text_00", 2), ("T_Message_00", 7), ("N_ABtn_00", 2),
        ("Pa_ABtn_00", 9), ("N_Btn_00", 2), ("Pa_Btn_00", 11)]
TALK_PARTS = {"Pa_ABtn_00": ("PaABtn_00", []), "Pa_Btn_00": ("PaMessageBtn_00", [])}
LANGS = ("EUfr", "USen")
# Shaped as BASE (PlayerStatus3D_00): N_Pos_00 over its one part, the dive gauge.
BASE = [("RootPane", -1), ("N_Pos_00", 0), ("Pa_DiveGauge_00", 1)]
BASE_PARTS = {"Pa_DiveGauge_00": ("PaDiveGauge_00", [])}
PART_FILES = ("PaABtn_00", "PaMessageBtn_00", "PaDiveGauge_00") + cc.part_layouts()


def base(name=cc.BASE, tree=BASE, parts=BASE_PARTS):
    return cm.rename(make_layout(tree, parts), name)


def talk(name=cc.SOURCE, tree=TALK, parts=TALK_PARTS):
    return cm.rename(make_layout(tree, parts), name)


def part_file(name):
    return cm.rename(make_layout([("RootPane", -1), ("N_All_00", 0)], {}), name)


def rows():
    return [{"Name": cc.BANNER, "BodyLayoutFile": cc.BANNER, "Class": cc.CLASS, "SortKey": 4003},
            {"Name": cc.SOURCE, "BodyLayoutFile": cc.SOURCE, "Class": cc.SOURCE_CLASS, "SortKey": 9000,
             "IsEnableControl": True}]


class LayoutTest(unittest.TestCase):
    def test_layout(self):
        d = cc.make_layout(base())
        self.assertEqual(cm.layout_name(d), cc.SCREEN)
        panes = [p.name for p in ui_pack.read_layout(d)[0]]
        self.assertEqual(panes, [n for n, _ in BASE] + cc.names())   # the copies last, in order (the backing first)
        self.assertEqual(len(cc.names()), 20)
        self.assertFalse(ct.shown(d, "N_Pos_00"))                    # the dive gauge hidden
        for n in cc.names():
            self.assertFalse(ct.shown(d, n), n)                      # every copy stored hidden
        got = dict(ui_pack.part_layouts(d))
        self.assertEqual(got[cc.bg()], cc.BACKING)
        self.assertEqual(got[cc.scroll()], cc.SCROLL)
        for i in range(cc.ROWS):
            self.assertEqual(got[cc.name(i)], cc.LABEL)
            self.assertEqual(got[cc.text(i)], cc.LABEL)
        self.assertEqual(got[cc.typing()], cc.LABEL)
        self.assertEqual(got["Pa_DiveGauge_00"], "PaDiveGauge_00")   # the source part as it was

    def test_no_talk_window_copy(self):   # (fix-crash-screen-alloc-null-0144: no hidden dialog built at boot)
        d = cc.make_layout(base())
        panes = {p.name for p in ui_pack.read_layout(d)[0]}
        self.assertEqual(panes, set(cc.BASE_PANES) | set(cc.names()))
        for n, _ in TALK[1:]:
            if n != "N_Pos_00":
                self.assertNotIn(n, panes)
        self.assertNotIn("PaABtn_00", dict(ui_pack.part_layouts(d)).values())
        with self.assertRaises(cc.CoopChatError):   # (the talk window's layout is refused)
            cc.make_layout(talk())

    def test_copies_under_root(self):
        d = cc.make_layout(base())
        panes = ui_pack.read_layout(d)[0]
        import struct
        parent = {p.name: struct.unpack_from("<I", d, p.record + 0x28)[0] for p in panes}
        for n in cc.names():
            self.assertEqual(parent[n], 0, n)                        # RootPane's (pane 0) children
        root_end = struct.unpack_from("<I", d, panes[0].record + 0x34)[0]
        self.assertEqual(root_end, len(panes))                       # RootPane's subtree reaches the last pane

    def test_refused(self):
        with self.assertRaises(cc.CoopChatError):   # (no part to copy)
            cc.make_layout(base(tree=BASE[:2], parts={}))
        with self.assertRaises(cc.CoopChatError):   # (another layout)
            cc.make_layout(base(name="SimpleInfo_00"))
        with self.assertRaises(cc.CoopChatError):   # (a grown copy of the base: more than its three panes)
            cc.make_layout(base(tree=BASE + [("N_More_00", 0)]))
        with self.assertRaises(cc.CoopChatError):   # (ours there already)
            cc.make_layout(cc.make_layout(base()))


class TablesTest(unittest.TestCase):
    def test_row(self):
        out = cc.add_row(ct.add_row(rows()))
        ours = next(r for r in out if r["Name"] == cc.SCREEN)
        self.assertEqual((ours["Class"], ours["BodyLayoutFile"], ours["LifetimeGroup"]), (cc.CLASS, cc.SCREEN, "Resident"))
        self.assertNotIn("IsEnableControl", ours)   # (never reads the pad)
        talk_row = next(r for r in out if r["Name"] == ct.SCREEN)
        self.assertLess(ours["SortKey"], talk_row["SortKey"])   # (co-op's chat window over ours)
        self.assertEqual([r["Name"] for r in out], sorted(r["Name"] for r in out))
        self.assertEqual(len(cc.add_row(out)), len(out))   # (once)

    def test_row_refused(self):
        with self.assertRaises(cc.CoopChatError):
            cc.add_row([r for r in rows() if r["Name"] != cc.SOURCE])
        with self.assertRaises(cc.CoopChatError):
            cc.add_row([r for r in rows() if r["Name"] != cc.BANNER])
        with self.assertRaises(cc.CoopChatError):   # (a screen that reads the pad under ours)
            cc.add_row(rows() + [{"Name": "ShopBuy_00", "SortKey": 1000, "IsEnableControl": True}])
        cc.add_row(rows() + [{"Name": "Pointer_00", "SortKey": 1000, "IsEnableControl": True}])   # (the pointer)

    def test_category(self):
        cat = cc.add_category(ct.add_category({"Common": ["BalloonMessage_00", cc.SOURCE, "Title_00"]}))
        self.assertEqual(cat["Common"], ["BalloonMessage_00", cc.SCREEN, ct.SCREEN, cc.SOURCE, "Title_00"])
        with self.assertRaises(cc.CoopChatError):
            cc.add_category({"Common": ["Title_00"]})


class BuildTest(unittest.TestCase):
    def romfs(self, root, layout=None, parts=PART_FILES):
        members = {cc.SOURCE + ".buil": talk(), cc.BASE + ".buil": layout or base()}
        members.update({p + ".buil": part_file(p) for p in parts})
        files = {
            cc.COMMON_ARCHIVE: sarc.write(members, data_align=16),
            cc.CATEGORY: byml.dumps({"Common": ["ActionGuide_00", cc.SOURCE, "SimpleInfo_00"]}),
            cc.SCREENS: byml.dumps(rows()),
        }
        for lang in LANGS:
            files["Mals/%s.Product.110.sarc.zs" % lang] = sarc.write(
                {cc.MSG % cc.SOURCE: make_msbt([("T_Name_00", "Saria")]), "Other.msbt": b"x"})
        for rel, data in files.items():
            path = os.path.join(root, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)

    def run_build(self, layout=None, parts=PART_FILES, talk_first=True):
        with tempfile.TemporaryDirectory() as root:
            self.romfs(root, layout, parts)
            table = _Table({cc.COMMON_ARCHIVE[:-3]: 100000, cc.CATEGORY[:-3]: 900, cc.SCREENS[:-3]: 900})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)
            written = {}
            put = lambda out, rel, data: written.__setitem__(rel, data)   # noqa: E731
            run = ui_pack.PackRun(root, table)
            try:
                if talk_first:   # (as build.py: the talk window first, the log after it, one pack run)
                    ct.build(root, "out", _Plain(), table, put, lambda d, raw, data: data, log=lambda s: None, run=run)
                cc.build(root, "out", _Plain(), table, put, lambda d, raw, data: data, log=lambda s: None, run=run)
            except (cc.CoopChatError, ct.CoopTalkError, ui_pack.UiPackError) as e:
                return written, e
            return written, None

    def test_build(self):
        written, err = self.run_build()
        self.assertIsNone(err)
        entries = sarc.read_entries(written[cc.COMMON_ARCHIVE])
        ours = [d for n, d in entries if n == cc.SCREEN + ".buil"]
        self.assertEqual(len(ours), cc.COPIES)
        self.assertEqual(len([d for n, d in entries if n == ct.SCREEN + ".buil"]), ct.COPIES)   # (the talk window kept)
        self.assertEqual(cm.layout_name(ours[0]), cc.SCREEN)
        for n, d in entries:   # every layout of the archive reads back
            if n.endswith(".buil"):
                ui_pack.read_layout(d)
                ui_pack.part_layouts(d)
        cat = byml.loads(written[cc.CATEGORY])["Common"]
        self.assertIn(cc.SCREEN, cat)
        self.assertIn(ct.SCREEN, cat)
        names = [r["Name"] for r in byml.loads(written[cc.SCREENS])]
        self.assertIn(cc.SCREEN, names)
        self.assertIn(ct.SCREEN, names)
        for lang in LANGS:
            msgs = dict(sarc.read_entries(written["Mals/%s.Product.110.sarc.zs" % lang]))
            self.assertEqual(msgs[cc.MSG % cc.SCREEN], msgs[cc.MSG % cc.SOURCE])

    def test_build_alone(self):   # (no talk window made: the log is made all the same)
        written, err = self.run_build(talk_first=False)
        self.assertIsNone(err)
        self.assertIn(cc.SCREEN + ".buil", dict(sarc.read_entries(written[cc.COMMON_ARCHIVE])))

    def test_all_or_nothing(self):
        written, err = self.run_build(parts=("PaABtn_00", "PaMessageBtn_00", "PaDiveGauge_00", cc.LABEL),
                                      talk_first=False)
        self.assertIsInstance(err, cc.CoopChatError)   # (no backing or scroll layout in the archive)
        self.assertEqual(written, {})
        written, err = self.run_build(layout=base(tree=BASE[:2], parts={}), talk_first=False)
        self.assertIsInstance(err, cc.CoopChatError)
        self.assertEqual(written, {})


GAME = os.environ.get("COOP_TEST_ROMFS", "")
CHARSEL = os.environ.get("COOP_TEST_CHARSEL_ROMFS", "")
SEED = os.environ.get("COOP_TEST_SEED_ROMFS", "")


def _read(path):
    with open(path, "rb") as f:
        return f.read()


def _served_with_ours(dicts, theirs_raw, ours):
    """A Common as the kit's start merge serves it: the winner's members, then each pack member it lacks (ours)."""
    entries = sarc.read_entries(dicts.decompress(theirs_raw))
    have = {n for n, _ in entries}
    add = [(n, d) for n, d in ours if n not in have]
    return entries, entries + add


@unittest.skipUnless(GAME and os.path.isdir(GAME), "COOP_TEST_ROMFS: the game's romfs (read only), for the real files")
class GameFilesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from puppet_pack import zs
        cls.dicts = zs.Dicts.from_romfs(GAME)
        run = ui_pack.PackRun(GAME, _Table({}))
        from puppet_pack import build
        fast = lambda d, raw, data: build.recompress(d, raw, data, level=1)   # noqa: E731 (as the pack: read again)
        talk_files, talk_growth = ct.make(run, cls.dicts, fast)   # (the talk window first, as build.py)
        run.commit(talk_files, talk_growth)
        cls.files, cls.growth = cc.make(run, cls.dicts, lambda d, raw, data: data)
        cls.common = sarc.read_entries(cls.files[cc.COMMON_ARCHIVE])
        cls.ours = [(n, d) for n, d in cls.common if n in (cc.SCREEN + ".buil", ct.SCREEN + ".buil")]

    def check_archive(self, before, after, where):
        ui_pack.check_own_parts(before, after, where)
        layouts = 0
        for n, d in after:
            if n.endswith(".buil"):
                ui_pack.read_layout(d)
                ui_pack.part_layouts(d)
                layouts += 1
        again = sarc.read_entries(sarc.write(after, data_align=16))
        self.assertEqual(len(again), len(after))
        return layouts

    def test_game_common(self):
        lay = dict(self.common)[cc.SCREEN + ".buil"]
        panes = [p.name for p in ui_pack.read_layout(lay)[0]]
        self.assertEqual(panes[-20:], cc.names())
        self.assertFalse(ct.shown(lay, "N_Pos_00"))
        # The budget (fix-crash-screen-alloc-null-0144): ours is BASE + the 20 parts, no talk window: the layout a
        # small part of the talk window's (0.14.3's was larger than it), and none of its panes.
        talk_lay = dict(self.common)[cc.SOURCE + ".buil"]
        self.assertLess(len(lay), len(talk_lay) // 2)
        self.assertEqual(set(panes), set(cc.BASE_PANES) | set(cc.names()))
        out = byml.loads(self.files[cc.SCREENS])
        keys = {r["Name"]: r.get("SortKey") for r in out}
        for r in out:   # every screen that reads the pad, the talk windows, the banner and the subtitle over ours
            if r["Name"] not in (cc.SCREEN,) + cc.UNDER_OURS and (r.get("IsEnableControl") or r["Name"] in (
                    cc.SOURCE, cc.BANNER, ct.SCREEN, "MessageInGame_00")):
                self.assertGreater(r["SortKey"], keys[cc.SCREEN], r["Name"])
        game_raw = _read(os.path.join(GAME, *cc.COMMON_ARCHIVE.split("/")))
        before, after = _served_with_ours(self.dicts, game_raw, self.ours)
        self.assertGreater(self.check_archive(before, after, "the game's Common"), 100)

    @unittest.skipUnless(CHARSEL and os.path.isdir(CHARSEL), "COOP_TEST_CHARSEL_ROMFS: Character Select's romfs")
    def test_character_select_common(self):
        raw = _read(os.path.join(CHARSEL, *cc.COMMON_ARCHIVE.split("/")))
        before, after = _served_with_ours(self.dicts, raw, self.ours)
        self.assertIn(cc.SCREEN + ".buil", dict(after))
        self.check_archive(before, after, "Character Select's Common")
        screens = os.path.join(CHARSEL, *cc.SCREENS.split("/"))
        if os.path.isfile(screens):   # his UIScreen: our row goes in under the same rules
            his = byml.loads(self.dicts.decompress(_read(screens)))
            out = cc.add_row(ct.add_row(his))
            self.assertIn(cc.SCREEN, [r["Name"] for r in out])
        cat = os.path.join(CHARSEL, *cc.CATEGORY.split("/"))
        if os.path.isfile(cat):
            his = byml.loads(self.dicts.decompress(_read(cat)))
            self.assertIn(cc.SCREEN, cc.add_category(ct.add_category(his))["Common"])

    @unittest.skipUnless(SEED and os.path.isdir(SEED), "COOP_TEST_SEED_ROMFS: a seed's merged romfs")
    def test_seed_common(self):
        raw = _read(os.path.join(SEED, *cc.COMMON_ARCHIVE.split("/")))
        before, after = _served_with_ours(self.dicts, raw, self.ours)
        self.assertIn(cc.SCREEN + ".buil", dict(after))
        self.check_archive(before, after, "a seed's merged Common")


if __name__ == "__main__":
    unittest.main()
