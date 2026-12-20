"""Tests for coop_menu.py: co-op's own - menu screen CoopMenu_00 (tabs-overhaul-01110 step 2)."""
import hashlib
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import byml, charsel_ui, coop_menu as cm, pause_menu as pm, sarc, ui_pack  # noqa: E402
from test_ui_pack import make_layout, make_msbt  # noqa: E402
from test_pause_menu import _Plain, _Table, pages, system  # noqa: E402

# Shaped as Key Items' layout (ImportantMenu_01): the not-open group (its backdrop and message), the vignette window
# and the guide group with the ring of items, the detail box, the demo message.
KEY_ITEMS = [("RootPane", -1), ("N_All_00", 0), ("N_IsOpen_01", 1), ("P_NotOpen_00", 2), ("Pa_Message_00", 2),
             ("N_IsOpen_00", 1), ("W_Window_00", 5), ("N_GuideIn_00", 5),
             ("N_IsGuide_00", 7), ("Pa_Parts_00", 8)] + [("N_Info_%02d" % i, 8) for i in range(9)] + \
            [("N_DetailIn_00", 5), ("T_Name_00", 19), ("N_DemoMessage", 0), ("T_Message_00", 21)]
KEY_ITEMS_PARTS = {"Pa_Parts_00": ("PaImportantInfo_00", []), "Pa_Message_00": ("PaMenuMessage_00", [])}


def set_shown(d, name, on):
    out = bytearray(d)
    panes, _ = ui_pack.read_layout(d)
    rec = next(p for p in panes if p.name == name).record
    word = struct.unpack_from("<I", out, rec + 0x38)[0]
    struct.pack_into("<I", out, rec + 0x38, (word | 1) if on else (word & ~1))
    return bytes(out)


def key_items():
    # (the game stores the not-open group hidden: its IsOpen animation shows it on a page not open yet)
    return set_shown(make_layout(KEY_ITEMS, KEY_ITEMS_PARTS), "N_IsOpen_01", False)


def shown(d, name):
    panes, _ = ui_pack.read_layout(d)
    p = next(p for p in panes if p.name == name)
    return bool(struct.unpack_from("<I", d, p.record + 0x38)[0] & 1)


def root_xy(d, name):
    x, y = ui_pack.frame_offset(d, name, "RootPane")
    px, py = struct.unpack_from("<ff", d, next(p for p in ui_pack.read_layout(d)[0] if p.name == name).record + 0x1c)
    return x + px, y + py


def parent_of(d, name):
    panes, _ = ui_pack.read_layout(d)
    p = next(p for p in panes if p.name == name)
    return panes[struct.unpack_from("<I", d, p.record + 0x28)[0]].name


class LayoutTest(unittest.TestCase):
    def test_rename(self):
        d = cm.rename(key_items(), "CoopMenu_00")
        self.assertEqual(cm.layout_name(d), "CoopMenu_00")
        self.assertEqual([p.name for p in ui_pack.read_layout(d)[0]], [n for n, _ in KEY_ITEMS])
        self.assertEqual(struct.unpack_from("<I", d, 8)[0], len(d))

    def test_layout(self):
        d = cm.make_layout(key_items(), (-600.0, 40.0), (2600.0, 1400.0))
        self.assertEqual(cm.layout_name(d), cm.SCREEN)
        for n in cm.HIDE:
            self.assertFalse(shown(d, n), n)
        for n in ("W_Window_00", "N_IsGuide_00", "N_All_00"):
            self.assertTrue(shown(d, n), n)
        # row 339: the - menu pages' own backdrop shown under the vignette, its "not open" message not
        self.assertFalse(shown(key_items(), cm.BACKDROP))
        for n in (cm.BACKDROP, cm.BACKDROP_PICTURE):
            self.assertTrue(shown(d, n), n)
        for n in cm.BACKDROP_HIDE:
            self.assertFalse(shown(d, n), n)
        names = [p.name for p in ui_pack.read_layout(d)[0]]
        self.assertLess(names.index(cm.BACKDROP_PICTURE), names.index("W_Window_00"))   # (drawn first: under it)
        self.assertLess(names.index(cm.BACKDROP_PICTURE), names.index(pm.MINUS_PAGE))
        self.assertEqual(parent_of(d, pm.MINUS_PAGE), cm.PAGE_PARENT)
        self.assertFalse(shown(d, pm.MINUS_PAGE))   # (the module shows it with its words)
        x, y = ui_pack.frame_offset(d, pm.MINUS_PAGE, "RootPane")
        px, py = struct.unpack_from("<ff", d, next(p for p in ui_pack.read_layout(d)[0]
                                                   if p.name == pm.MINUS_PAGE).record + 0x1c)
        self.assertAlmostEqual(x + px, -600.0, places=3)
        self.assertAlmostEqual(y + py, 40.0, places=3)
        # P1 (the frame): Key Items' message box stays where it is, stored hidden: our note is the System layout's own
        # (pause_menu.add_note, under the panel)
        self.assertFalse(shown(d, cm.NOTE))
        self.assertEqual(parent_of(d, cm.NOTE), cm.BACKDROP)
        self.assertEqual(root_xy(d, cm.NOTE), root_xy(key_items(), cm.NOTE))

    def test_layout_refused(self):
        with self.assertRaises(cm.CoopMenuError):
            cm.make_layout(make_layout([("RootPane", -1), ("N_All_00", 0)], {}), (0, 0), (1, 1))
        # (no not-open backdrop: refused, as any other missing pane of Key Items')
        no_bg = [(n, p if p < 3 else p - 1) for n, p in KEY_ITEMS if n != "P_NotOpen_00"]
        with self.assertRaises(cm.CoopMenuError):
            cm.make_layout(make_layout(no_bg, KEY_ITEMS_PARTS), (0, 0), (1, 1))
        with self.assertRaises(cm.CoopMenuError):   # (ours already there)
            cm.make_layout(cm.make_layout(key_items(), (0, 0), (1, 1)), (0, 0), (1, 1))


class TablesTest(unittest.TestCase):
    def test_category(self):
        cat = {"Common": ["ActionGuide_00", "CookMenu_00", "DemoMenu_00", cm.SOURCE], "Title": ["Title_00"]}
        out = cm.add_category(cat)
        self.assertEqual(out["Common"], ["ActionGuide_00", "CookMenu_00", cm.SCREEN, "DemoMenu_00", cm.SOURCE])
        self.assertEqual(cm.add_category(out)["Common"].count(cm.SCREEN), 1)
        with self.assertRaises(cm.CoopMenuError):
            cm.add_category({"Common": ["Other_00"]})

    def test_row(self):
        rows = [{"Name": "ImportantMenu_00", "BodyLayoutFile": cm.SOURCE}, {"Name": "MenuBG_00"}]
        out = cm.add_row(rows)
        self.assertEqual([r["Name"] for r in out], ["CoopMenu_00", "ImportantMenu_00", "MenuBG_00"])
        self.assertEqual(out[0], cm.ROW)
        self.assertEqual(len(cm.add_row(out)), 3)
        with self.assertRaises(cm.CoopMenuError):
            cm.add_row([{"Name": "MenuBG_00"}])

    def test_row_draws_over_the_pages(self):
        """Over the menu pages' screens (the Map's stays open under ours: at the same key it drew over ours, LANE1
        2026-11-22), under the HUD's and the strip's; no IsEnableControl (the pad's screen unchanged)."""
        self.assertGreater(cm.ROW["SortKey"], 5000)
        self.assertLess(cm.ROW["SortKey"], 6000)
        self.assertNotIn("IsEnableControl", cm.ROW)


MAP_GAME = b"AIB " + bytes(range(256)) * 4
MAP_OURS = MAP_GAME[:600] + b"co-op's page" * 20 + MAP_GAME[600:]
LANGS = ("EUfr", "USen")


class BuildTest(unittest.TestCase):
    def setUp(self):
        self.saved = cm.DATA, cm.MAP_DST_SHA1
        self.data = tempfile.TemporaryDirectory()
        with open(os.path.join(self.data.name, "map.cdelta"), "wb") as f:
            f.write(charsel_ui.make_delta(MAP_GAME, MAP_OURS))
        cm.DATA, cm.MAP_DST_SHA1 = self.data.name, hashlib.sha1(MAP_OURS).hexdigest()

    def tearDown(self):
        cm.DATA, cm.MAP_DST_SHA1 = self.saved
        self.data.cleanup()

    def romfs(self, root, map_file=MAP_GAME):
        files = {
            cm.COMMON_ARCHIVE: sarc.write([(cm.SOURCE + ".buil", key_items())] * 4 +
                                          [(pm.PAGES_LAYOUT, pages()), (pm.SYSTEM_LAYOUT, system())], data_align=16),
            cm.CATEGORY: byml.dumps({"Common": ["ActionGuide_00", cm.SOURCE, "MenuBG_00"]}),
            "RSDB/UIScreen.Product.111.rstbl.byml.zs": byml.dumps([{"Name": "ImportantMenu_00",
                                                                    "BodyLayoutFile": cm.SOURCE}]),
            cm.MAP: map_file,
        }
        for lang in LANGS:
            files["Mals/%s.Product.110.sarc.zs" % lang] = sarc.write(
                {cm.MSG % cm.SOURCE: make_msbt([("T_Name_00", "Key")]), "Other.msbt": b"x"})
        files["Mals/XXen.Product.110.sarc.zs"] = sarc.write({"Other.msbt": b"x"})
        for rel, data in files.items():
            path = os.path.join(root, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)

    def run_build(self, map_file=MAP_GAME):
        with tempfile.TemporaryDirectory() as root:
            self.romfs(root, map_file)
            table = _Table({cm.COMMON_ARCHIVE[:-3]: 100000, cm.CATEGORY[:-3]: 900,
                            "RSDB/UIScreen.Product.111.rstbl.byml": 900})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)
            written = {}
            try:
                cm.build(root, "out", _Plain(), table, lambda out, rel, data: written.__setitem__(rel, data),
                         lambda d, raw, data: data, log=lambda s: None)
            except (cm.CoopMenuError, charsel_ui.CharselError, ui_pack.UiPackError) as e:
                return written, table, e
            return written, table, None

    def test_every_file(self):
        written, table, err = self.run_build()
        self.assertIsNone(err)
        self.assertEqual(written[cm.MAP], MAP_OURS)
        entries = sarc.read_entries(written[cm.COMMON_ARCHIVE])
        ours = [d for n, d in entries if n == cm.SCREEN + ".buil"]
        self.assertEqual(len(ours), cm.COPIES)
        self.assertEqual(cm.layout_name(ours[0]), cm.SCREEN)
        self.assertIn(pm.MINUS_PAGE, [p.name for p in ui_pack.read_layout(ours[0])[0]])
        self.assertIn(cm.SCREEN, byml.loads(written[cm.CATEGORY])["Common"])
        self.assertIn(cm.ROW, byml.loads(written["RSDB/UIScreen.Product.111.rstbl.byml.zs"]))
        for lang in LANGS:
            msgs = sarc.read(written["Mals/%s.Product.110.sarc.zs" % lang])
            self.assertEqual(msgs[cm.MSG % cm.SCREEN], msgs[cm.MSG % cm.SOURCE])
        self.assertNotIn("Mals/XXen.Product.110.sarc.zs", written)
        self.assertGreater(table.get(cm.COMMON_ARCHIVE[:-3]), 100000)

    def test_another_map_sequence_makes_nothing(self):
        written, _, err = self.run_build(map_file=MAP_GAME[:-1] + b"!")
        self.assertIsInstance(err, charsel_ui.CharselError)
        self.assertEqual(written, {})


class StripTest(unittest.TestCase):
    def test_strip_without_the_page(self):
        """With co-op's own screen the strip gets the - menu's tabs but not the page (it is the screen's)."""
        from unittest import mock
        from test_pause_menu import BuildTest as PauseBuild
        stub = lambda d, pages, controller: d   # (synthetic layouts: the frame is test_tab_layout's, on the game's files)
        with tempfile.TemporaryDirectory() as root, mock.patch.object(pm, "frame_layout", stub):
            PauseBuild().romfs(root)
            for page, want in ((True, True), (False, False)):
                files, _ = pm.make(ui_pack.PackRun(root, _Table({})), _Plain(), lambda d, raw, data: data,
                                   minus_page=page)
                strip = dict(sarc.read_entries(files[pm.COMMON_ARCHIVE]))[pm.OVERLAY_LAYOUT]
                names = [p.name for p in ui_pack.read_layout(strip)[0]]
                self.assertIn("Pa_Category_04", names)
                self.assertEqual(pm.MINUS_PAGE in names, want)


GAME = os.environ.get("COOP_TEST_ROMFS", "")


@unittest.skipUnless(GAME and os.path.isdir(GAME), "COOP_TEST_ROMFS: the game's romfs (read only), for the real files")
class GameFilesTest(unittest.TestCase):
    def test_the_lists_card_the_system_pages_own_controller_card_around_the_rows(self):
        # row 339b (0.14.0's card: the System page's own controller card moved 96 down behind our list; native-tabs P1
        # copies its paper P_BG_00 as the frame's card instead): the game's card still holds every row and stays on the
        # screen at that place, so the numbers the frame took from it hold
        from puppet_pack import zs
        dicts = zs.Dicts.from_romfs(GAME)
        common = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb").read())))
        def panes(name):
            d = common[name + ".buil"]
            return {p.name: (struct.unpack_from("<ff", d, p.record + 0x1c), struct.unpack_from("<ff", d, p.record + 0x2c))
                    for p in ui_pack.read_layout(d)[0]}
        system = panes("PaSystemMenu_00")
        picture_y, card_drop = -146.0, 96.0
        self.assertEqual(system["Pa_SystemController_00"][0], (pm.ROW_X, picture_y))
        self.assertIn(("Pa_SystemController_00", "PaSystemController_00"),
                      ui_pack.part_layouts(common["PaSystemMenu_00.buil"]))
        card = panes("PaSystemController_00")
        for n in ("C_Base_00", "P_BG_00", "P_Base_00"):
            self.assertIn(n, card)
        (_, base_y), (base_w, base_h) = card["P_Base_00"]
        self.assertEqual((base_w, base_h), (2560.0, 1360.0))
        top, bottom = picture_y - card_drop + base_y + base_h / 2, picture_y - card_drop + base_y - base_h / 2
        rows_top = pm.ROW_TOP + pm.ROW_SIZE[1] / 2
        rows_bottom = pm.ROW_TOP + pm.ROW_STEP * (pm.ROWS - 1) - pm.ROW_SIZE[1] / 2
        self.assertGreater(top, rows_top)            # (every row on the card)
        self.assertLess(bottom, rows_bottom)
        self.assertLess(top, pm.TITLE_TOP)          # (under the strip's tabs; clear of the buttons' column in x)
        self.assertGreater(pm.ROW_X - base_w / 2, system["Pa_Button_00"][0][0] + system["Pa_Button_00"][1][0] / 2)
        self.assertGreater(bottom, pm.SCREEN_BOTTOM)

    def test_the_lists_row_name_measured_by_the_scale_its_value_draws(self):
        # row 429: the game keeps a drawn width (+0x13c) only for centred words, so the module (coop_pause_tab_module.cpp
        # FitPut) measures a list row's name (T_Option_00, left-aligned) with the font's scale learned on the row's value
        # (T_Text_00, centred): that holds only while both are the same font at the same size and scale
        import re
        from puppet_pack import snail_layout, snail_uiedit, zs
        dicts = zs.Dicts.from_romfs(GAME)
        common = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb").read())))
        ed = snail_uiedit.Editor(snail_layout.Layout(common[pm.ROW_LAYOUT + ".buil"]))

        def text(name):
            v = ed.pane(name)
            rec = snail_uiedit.deep(ed.dict_items(snail_uiedit.TYPE_DICT[v.type])[v.type_index][1])
            return rec.ptr[0x0].text, rec.get("<2f", 0x08), v.scale, rec.get("<I", 0x70)[0]

        name, value = text("T_Option_00"), text("T_Text_00")
        self.assertEqual(name[:3], value[:3])   # (font, size, scale: "Normal", 54, 1)
        self.assertEqual((name[3], value[3]), (0, 1))   # (the name left-aligned: no width kept; the value centred)
        src = open(os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_pause_tab.h"),
                   encoding="utf-8").read()
        said = dict(re.findall(r'(kRow\w+Pane|kRowPart) = "([^"]+)"', src.replace(", k", ";\nk")))
        self.assertEqual(said, {"kRowNamePane": "/T_Option_00", "kRowValuePane": "/T_Text_00", "kRowPart": "/Pa_List_"})
        self.assertEqual(pm.ROW % 0, "Pa_List_00")

    def test_the_lists_card_the_frames_own_copy_the_system_pages_capture_untouched(self):
        # native-tabs P1 (replaces tabs-card-0121's capture check): the card is the frame's own P_CoopCard_00, a copy of
        # the controls guide's paper P_BG_00 at its native size (tab_layout.PANEL), under the frame's N_CoopPanel_00; the
        # module no longer shows or hides anything of the System page's capture (C_Base_00), so it names none of its panes
        import re
        from puppet_pack import snail_layout, snail_uiedit, tab_layout, zs
        dicts = zs.Dicts.from_romfs(GAME)
        common = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb").read())))
        guide = snail_uiedit.Editor(snail_layout.Layout(common[pm.CARD_LAYOUT]))
        page = snail_uiedit.Editor(snail_layout.Layout(
            pm.frame_layout(common[pm.SYSTEM_LAYOUT], common[pm.PAGES_LAYOUT], common[pm.CARD_LAYOUT])))
        card, panel = page.pane(tab_layout.CARD_PANE), page.pane(tab_layout.PANEL_PANE)
        self.assertEqual(card.parent, page.names().index(tab_layout.PANEL_PANE))
        self.assertEqual(tuple(card.size), tuple(guide.pane(pm.CARD_SOURCE).size))
        self.assertEqual(tuple(card.size), (tab_layout.PANEL.w, tab_layout.PANEL.h))
        self.assertEqual(tuple(card.pos[:2]), (tab_layout.PANEL.x, tab_layout.PANEL.y))
        self.assertEqual(tuple(panel.pos[:2]), (0.0, 0.0))
        src = open(os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_pause_tab_module.cpp"),
                   encoding="utf-8").read()
        for gone in ("kCardOthers", "kKeysOthers", "kCardPanes", "kPictureY", "kCardDrop"):
            self.assertIsNone(re.search(r"\b%s\b" % gone, src), gone)
        capture = [n for n in guide.names() if n != pm.CARD_SOURCE and guide.pane(n).parent == guide.names().index("C_Base_00")]
        for name in capture:
            self.assertNotIn('"%s"' % name, src)

    def test_the_buttons_column_panel_a_copy_of_the_system_pages_own_behind_the_buttons(self):
        # row 339b: pause_menu.add_column copies PlusMenu_00's P_SystemBg_00 (texture SystemMenuBg_00) into the System
        # layout, the root's first child, hidden, centred on the buttons' column; its colours and alpha the same values
        from puppet_pack import snail_layout, snail_uiedit, zs
        dicts = zs.Dicts.from_romfs(GAME)
        common = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb").read())))
        pages = common[pm.PAGES_LAYOUT]
        said = []
        before = pm.add_hearts(pm.add_title(pm.add_help(pm.add_system_buttons(common[pm.SYSTEM_LAYOUT]))))
        out = pm.add_column(before, pages)
        ed = snail_uiedit.Editor(snail_layout.Layout(out))
        self.assertTrue(ed.validate())
        self.assertEqual(ed.names()[:2], ["RootPane", pm.COLUMN])
        v = ed.pane(pm.COLUMN)
        self.assertFalse(v.visible)
        # (row 373: the title fits this width; row 374: it ends at the strip's header band, its bottom where it was)
        self.assertEqual(v.size, (pm.COLUMN_WIDTH, pm.COLUMN_TOP + 1100.0))
        self.assertAlmostEqual(v.pos[0], ed.pane("Pa_Button_00").pos[0], delta=4.0)   # (the column at -1328, buttons -1330)
        self.assertEqual(v.pos[1] - v.size[1] / 2.0, -1100.0)
        self.assertEqual(v.pos[1] + v.size[1] / 2.0, pm.COLUMN_TOP)
        # COLUMN_TOP is the strip's header band's bottom edge: P_MenuHeader_00 (y 40, 658 high) under N_Header_00
        strip = common[pm.OVERLAY_LAYOUT]
        st = snail_uiedit.Editor(snail_layout.Layout(strip))
        head = st.pane("P_MenuHeader_00")
        self.assertEqual(st.pane("N_Header_00").pos[1] + head.pos[1] - head.size[1] / 2.0, pm.COLUMN_TOP)
        # rc17b: the - page is the strip's LAST pane (add_minus_page): every pane of the strip keeps its index
        made = snail_uiedit.Editor(snail_layout.Layout(pm.add_minus_page(strip, *pm.shown_page(pages))))
        self.assertEqual(made.names()[:len(st.names())], st.names())
        self.assertEqual(made.names()[-1], pm.MINUS_PAGE)
        src = snail_uiedit.Editor(snail_layout.Layout(pages))
        w = src.pane(pm.COLUMN_SOURCE)
        texs = lambda e, p: [[t.ptr[0x8].text for t in q.ptr[0x0].items if t is not None and 0x8 in t.ptr]
                             for q in e.clone(p.name, p.name + "_t").passes]
        self.assertEqual(texs(ed, v), [["SystemMenuBg_00"]])
        colour = lambda e, p: [snail_uiedit.palette(e.lay)[i]
                               for i in e.dict_items(0x40)[p.material][1].get("<6I", 0x18)]
        self.assertEqual(colour(ed, v), colour(src, w))
        alpha = lambda e, p: bytes(e.lay.root.ptr[0x1E8].items[p.alpha_index].buf[:20])
        self.assertEqual(alpha(ed, v), alpha(src, w))
        self.assertEqual(snail_layout.build(snail_layout.Layout(out)), out)
        self.assertEqual(ui_pack.part_layouts(out), ui_pack.part_layouts(before))
        with self.assertRaises(pm.PauseMenuError):   # (once only)
            pm.add_column(out, pages)

    def test_p1_the_card_a_plain_copy_of_the_system_pages_card_picture_at_its_native_size_under_the_panel(self):
        # owner8: the card was the System page's, drawn through its capture (PaSystemController_00's C_Base_00 /
        # P_Base_00), which the menus' fit on a window narrower than 16:9 does not scale as the rows: add_card copies
        # its picture P_BG_00 (with its textures) into the System layout; P1: the panel's first child, hidden, at
        # tab_layout.PANEL (its native 2560 x 1360)
        from puppet_pack import snail_layout, snail_uiedit, zs
        dicts = zs.Dicts.from_romfs(GAME)
        common = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb").read())))
        from puppet_pack import tab_layout as tl
        base = pm.add_panel(pm.add_column(pm.add_hearts(pm.add_title(pm.add_help(pm.add_system_buttons(
            common[pm.SYSTEM_LAYOUT])))), common[pm.PAGES_LAYOUT]))
        out = pm.add_card(base, common[pm.CARD_LAYOUT])
        ed = snail_uiedit.Editor(snail_layout.Layout(out))
        self.assertTrue(ed.validate())
        self.assertEqual(ed.names()[:2], ["RootPane", pm.COLUMN])
        self.assertEqual(ed.names()[-2:], [pm.PANEL, pm.CARD])
        v = ed.pane(pm.CARD)
        self.assertFalse(v.visible)
        self.assertEqual(ed.names()[v.parent], pm.PANEL)
        r = tl.PANEL
        self.assertEqual((v.pos, v.size, v.scale), ((r.x, r.y), (r.w, r.h), (1.0, 1.0)))
        src = snail_uiedit.Editor(snail_layout.Layout(common[pm.CARD_LAYOUT]))
        texs = lambda e, name: sorted(t.ptr[0x8].text for q in e.clone(name, name + "_t").passes
                                      for t in q.ptr[0x0].items if t is not None and 0x8 in t.ptr)
        self.assertEqual(texs(ed, pm.CARD), texs(src, pm.CARD_SOURCE))
        self.assertNotIn("_CapturePane_2", texs(ed, pm.CARD))
        colour = lambda e, name: [snail_uiedit.palette(e.lay)[i]
                                  for i in e.dict_items(0x40)[e.pane(name).material][1].get("<6I", 0x18)]
        self.assertEqual(colour(ed, pm.CARD), colour(src, pm.CARD_SOURCE))
        alpha = lambda e, name: bytes(e.lay.root.ptr[0x1E8].items[e.pane(name).alpha_index].buf[:20])
        self.assertEqual(alpha(ed, pm.CARD), alpha(src, pm.CARD_SOURCE))
        # (every pane the base had keeps its colours: the palette only grew at its end)
        old = snail_uiedit.Editor(snail_layout.Layout(base))
        for name in old.names():
            if old.pane(name).material != 0xFFFF:
                self.assertEqual(colour(ed, name), colour(old, name), name)
        self.assertEqual(snail_layout.build(snail_layout.Layout(out)), out)
        self.assertEqual(ui_pack.part_layouts(out), ui_pack.part_layouts(base))
        with self.assertRaises(pm.PauseMenuError):   # (once only)
            pm.add_card(out, common[pm.CARD_LAYOUT])
        # the module shows this pane and, with it found, never the captured card
        src_cpp = open(os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src",
                                    "coop_pause_tab_module.cpp"), encoding="utf-8").read()
        self.assertIn('PaneIn(ctx, part, "%s")' % pm.CARD, src_cpp)

    def test_real_files(self):
        from puppet_pack import zs
        dicts = zs.Dicts.from_romfs(GAME)
        files, growth = cm.make(ui_pack.PackRun(GAME, _Table({})), dicts, lambda d, raw, data: data)
        self.assertEqual(hashlib.sha1(files[cm.MAP]).hexdigest(), cm.MAP_DST_SHA1)
        # (L back to the Map goes through a two-frame gate: the game's file has no wait node)
        self.assertIn(b"SeqExecuteGenericWaitFrame", files[cm.MAP])
        rows = byml.loads(files["RSDB/UIScreen.Product.111.rstbl.byml.zs"])
        keys = {r["Name"]: r.get("SortKey") for r in rows}
        # every screen at the pages' 5000 is a page of the pause menu (the - menu's three, the + menu's and its Action
        # Guide list), none a popup that ours (5001) would now hide: those are all far above (windows 8751, the
        # message dialog 9000)
        self.assertEqual(sorted(n for n, k in keys.items() if k == 5000),
                         ["ChallengeMenu_00", "ImportantMenu_00", "MapMenu_00", "PlusMenu_00", "SystemActionGuide_00"])
        self.assertGreater(keys[cm.SCREEN], 5000)
        self.assertEqual([n for n, k in keys.items() if k is not None and 5000 < k < 6000], [cm.SCREEN])
        for over in ("MenuOverlay_00", "SystemWindow_00", "AmiiboWindow_00", "MessageDialog_00"):
            self.assertGreater(keys[over], keys[cm.SCREEN], over)
        windows = [n for n in keys if "Window" in n or "Dialog" in n]
        self.assertTrue(windows)
        for n in windows:
            self.assertGreater(keys[n], keys[cm.SCREEN], n)
        lay = next(d for n, d in sarc.read_entries(files[cm.COMMON_ARCHIVE]) if n == cm.SCREEN + ".buil")
        names = [p.name for p in ui_pack.read_layout(lay)[0]]
        self.assertIn(pm.MINUS_PAGE, names)
        self.assertEqual(cm.layout_name(lay), cm.SCREEN)
        for n in (cm.BACKDROP, cm.BACKDROP_PICTURE):   # (row 339: the game's own not-open backdrop shown)
            self.assertTrue(shown(lay, n), n)
        self.assertIn(b"MenuOpenBg_00", lay)
        # row 339b: the game's message box over the list, hidden until the module gives it a note; its part layout has
        # the T_Message_00 the module writes (MinusWords' kMinusNotePath) and the box frame
        self.assertFalse(shown(lay, cm.NOTE))
        self.assertIn((cm.NOTE, "PaMenuMessage_00"), ui_pack.part_layouts(lay))
        msg = next(d for n, d in sarc.read_entries(files[cm.COMMON_ARCHIVE]) if n == "PaMenuMessage_00.buil")
        self.assertIn("T_Message_00", [p.name for p in ui_pack.read_layout(msg)[0]])
        self.assertIn(b"MenuMessageBase_00", msg)
        self.assertGreaterEqual(len([r for r in growth if r[0].startswith("Mals/")]), 1)
        # row 339b: the footer's A key (pause_menu.GUIDE_KEY) under the real strip's alignment, hidden; its letter is
        # the game's own A (the System page's label, every language) and its words' label Guide_Select is the game's
        pfiles, _ = pm.make(ui_pack.PackRun(GAME, _Table({})), dicts, lambda d, raw, data: data, minus_page=False)
        strip = dict(sarc.read_entries(pfiles[pm.COMMON_ARCHIVE]))[pm.OVERLAY_LAYOUT]
        spanes = ui_pack.read_layout(strip)[0]
        key = next(p for p in spanes if p.name == pm.GUIDE_KEY)
        self.assertEqual(spanes[struct.unpack_from("<I", strip, key.record + 0x28)[0]].name, pm.GUIDE_PARENT)
        self.assertEqual(struct.unpack_from("<I", strip, key.record + 0x38)[0] & 1, 0)
        self.assertIn((pm.GUIDE_KEY, "PaGuideKey_00"), ui_pack.part_layouts(strip))
        # row 339b: the list heading's ornament, a hidden part of the game's own list separator in the System layout;
        # that layout's ornament (the mark its tallest pane, DECO_MARK) and no button pane (B_*: the System page's code
        # makes buttons of its parts that have one)
        common = dict(sarc.read_entries(pfiles[pm.COMMON_ARCHIVE]))
        system = common[pm.SYSTEM_LAYOUT]
        deco = next(p for p in ui_pack.read_layout(system)[0] if p.name == pm.DECO)
        self.assertEqual(struct.unpack_from("<I", system, deco.record + 0x38)[0] & 1, 0)
        self.assertIn((pm.DECO, pm.DECO_LAYOUT), ui_pack.part_layouts(system))
        sep = common[pm.DECO_LAYOUT + ".buil"]
        sizes = {p.name: struct.unpack_from("<ff", sep, p.record + 0x2c) for p in ui_pack.read_layout(sep)[0]}
        self.assertEqual(sizes["P_DecoMark_00"], pm.DECO_MARK)
        for n in ("P_DecoLine_01", "P_DecoLine_02"):
            self.assertLessEqual(sizes[n][1], pm.DECO_MARK[1], n)
        self.assertFalse([n for n in sizes if n.startswith("B_")])
        option = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb").read())))
        self.assertIn(("Pa_Separator_00", pm.DECO_LAYOUT), ui_pack.part_layouts(option["SystemOption_00.buil"]))
        # row 339b: the page's title, a hidden part of the game's item-name heading (the Items page's Pa_Info_00) in
        # the System layout; its underline TITLE_LINE wide, its heights as TITLE_STACK counts them, no button pane
        title = next(p for p in ui_pack.read_layout(system)[0] if p.name == pm.TITLE)
        self.assertEqual(struct.unpack_from("<I", system, title.record + 0x38)[0] & 1, 0)
        self.assertIn((pm.TITLE, pm.TITLE_LAYOUT), ui_pack.part_layouts(system))
        info = common[pm.TITLE_LAYOUT + ".buil"]
        sizes = {p.name: struct.unpack_from("<ff", info, p.record + 0x2c) for p in ui_pack.read_layout(info)[0]}
        self.assertEqual(sizes["P_Element_00"][0], pm.TITLE_LINE)
        self.assertEqual(sizes["N_Title_00"][1] + sizes["P_Element_00"][1] + sizes["Pa_Caption_00"][1],
                         pm.TITLE_STACK)
        name = common["PaActorName_00.buil"]   # (the name's text box, at its scale, no wider than the underline)
        t = next(p for p in ui_pack.read_layout(name)[0] if p.name == "T_Name_00")
        self.assertLessEqual(struct.unpack_from("<f", name, t.record + 0x2c)[0] *
                             struct.unpack_from("<f", name, t.record + 0x10)[0], pm.TITLE_LINE)
        self.assertFalse([n for n in sizes if n.startswith("B_")])
        self.assertIn(("Pa_Info_00", pm.TITLE_LAYOUT), ui_pack.part_layouts(option["PaItemMenu_00.buil"]))
        # row 373: the title's scale is the panel's share of the Items page's info box, both as pause_menu counts them
        items = option["PaItemMenu_00.buil"]
        box = next(p for p in ui_pack.read_layout(items)[0] if p.name == "P_InfoDeco_00")
        self.assertEqual(struct.unpack_from("<f", items, box.record + 0x2c)[0], pm.INFO_BOX)
        self.assertEqual(struct.unpack_from("<f", name, t.record + 0x2c)[0], 2036.0)
        self.assertAlmostEqual(struct.unpack_from("<f", name, t.record + 0x10)[0], 0.6, places=5)
        x = struct.unpack_from("<f", system, title.record + 0x1c)[0]   # (the game's buttons' column, on screen and
        line = pm.TITLE_LINE * pm.TITLE_SCALE                          # left of the list's column)
        self.assertGreaterEqual(x - line / 2, pm.SCREEN_LEFT)
        self.assertLessEqual(x + line / 2, pm.ROW_X - pm.ROW_SIZE[0] / 2)
        self.assertEqual(x, -1330.0)
        self.assertEqual(sorted(n for n, _ in ui_pack.part_layouts(info)), ["Pa_Caption_00", "Pa_Name_00"])
        text = lambda m, label: m[3][m[2][label]].decode("utf-8").rstrip("\0")
        # row 339b (2b): the Players rows' hearts, parts of the game's file-select heart (PaDataFileBtn_00's) in the
        # System layout, left of the buttons, stored hidden at their own alpha 0 (fix-charsel-tab-crash-0144: visible they
        # grew MenuOverlay_00's screen heap 1.4 MB; the module primes them when first lit); that layout's sizes as pause_menu counts them, the whole heart and the node over it as the game stores
        # them, hidden (the module shows them at the page's set-up), no button pane
        for i in range(pm.HEARTS):
            heart = next(p for p in ui_pack.read_layout(system)[0] if p.name == pm.HEART % i)
            self.assertEqual(struct.unpack_from("<I", system, heart.record + 0x38)[0] & 1, 0)   # (hidden: MenuOverlay_00's heap)
            self.assertEqual(ui_pack.pane_alpha(system, heart.record), 0.0)
            self.assertIn((pm.HEART % i, pm.HEART_LAYOUT), ui_pack.part_layouts(system))
        hl = common[pm.HEART_LAYOUT + ".buil"]
        hpanes = {p.name: p for p in ui_pack.read_layout(hl)[0]}
        self.assertEqual(struct.unpack_from("<ff", hl, hpanes["N_InOut_00"].record + 0x2c), pm.HEART_SIZE)
        glow = hpanes["P_BaseGlow_00"]
        self.assertAlmostEqual(struct.unpack_from("<f", hl, glow.record + 0x2c)[0] *
                               struct.unpack_from("<f", hl, glow.record + 0x10)[0], pm.HEART_GLOW, places=3)
        for n in ("N_InOut_00", "P_HeartNormal_00"):
            self.assertEqual(struct.unpack_from("<I", hl, hpanes[n].record + 0x38)[0] & 1, 0, n)
        self.assertIn(b"HeartW_00_ASTC4x4", hl)
        self.assertFalse([n for n in hpanes if n.startswith("B_")])
        self.assertIn(("Pa_Heart_00", pm.HEART_LAYOUT), ui_pack.part_layouts(option["PaDataFileBtn_00.buil"]))
        langs = 0
        for rel in sorted(r for r in pfiles if r.startswith("Mals/")):
            game = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, rel), "rb").read())))
            ours = dict(sarc.read_entries(pfiles[rel]))
            want = text(ui_pack.read_msbt(game[pm.GUIDE_ICON_SOURCE[0]]), pm.GUIDE_ICON_SOURCE[1])
            self.assertEqual(want, "", rel)
            self.assertEqual(text(ui_pack.read_msbt(ours[pm.OVERLAY_MSG]), pm.GUIDE_ICON_LABEL), want, rel)
            self.assertIn("Guide_Select", ui_pack.read_msbt(game[pm.OVERLAY_MSG])[2], rel)
            langs += 1
        self.assertGreaterEqual(langs, 10)


if __name__ == "__main__":
    unittest.main()
