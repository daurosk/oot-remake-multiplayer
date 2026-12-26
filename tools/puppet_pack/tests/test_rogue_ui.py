"""Tests for rogue_ui.py: Trial of Courage's pick screen CoopRoguePick_00 (design-rogue-levelup P0), the item choice's
layout with 3 slots and 2 lines on the banner's class, a row with no LifetimeGroup."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import byml, coop_menu as cm, form_swap_ui as fs, msbt, rogue_ui as ru, sarc, snail_layout, snail_uiedit, ui_pack  # noqa: E402
from test_ui_pack import make_msbt  # noqa: E402
from test_pause_menu import _Plain, _Table  # noqa: E402
from test_form_swap_ui import HOLDER, LANGS, build, files, hidden, rows  # noqa: E402

LINE = [("RootPane", -1, 0, 0, 0, 0), ("T_Text_00", 0, 0, 0, 1000, 76), ("T_Text_01", 0, 0, 0, 1000, 76)]


TIMER = [("RootPane", -1, 0, 0, 0, 0), ("N_All_00", 0, 0, 904, 90, 120), ("W_Base_01", 1, 0, 0, 990, 130),
         ("T_NumLoop_00", 1, 0, 0, 450, 96), ("P_Flash_00", 1, 0, 0, 2700, 130), ("P_Eff_00", 1, 0, 0, 2700, 130),
         ("N_IsNewRecords_00", 1, 0, 94, 60, 80), ("T_Good_00", 6, 8, 2, 612, 120)]
CARD = [("RootPane", -1, 0, 0, 0, 0), ("C_CaptureBG_00", 0, 0, 0, 3840, 2160), ("C_Capture_00", 0, 0, 0, 2940, 414),
        ("T_GameOver_00", 2, 0, 0, 2940, 414), ("C_CaptureBlur_00", 0, 0, 0, 3140, 614),
        ("C_CaptureBlur_01", 0, 0, 0, 3140, 614), ("P_CaptureBG_00", 0, 0, 0, 3840, 2160),
        ("N_InOut_00", 0, 0, 0, 200, 200), ("N_Pos_00", 7, 0, 286, 60, 80), ("Pa_Button_00", 8, 0, -410, 720, 180),
        ("Pa_Button_01", 8, 0, -598, 720, 180), ("T_Text_00", 8, 0, -828, 1500, 84), ("N_Text_00", 7, 0, 226, 60, 80),
        ("N_TextBack_00", 12, 0, 0, 100, 100), ("N_TextFront_00", 12, 0, 0, 100, 100),
        ("P_CaptureBlur_01", 14, 0, 10, 3140, 614), ("P_Capture_00", 14, 0, 0, 2940, 414),
        ("P_CaptureBlur_Effect_01", 14, 0, 20, 3140, 614)]


def timer(change=None):
    return build(TIMER, {}, ru.HUD_SOURCE, change)


def card(change=None):
    return build(CARD, {}, ru.RESULT_SOURCE, change)


def p2_rows():
    return rows() + [{"Name": ru.HUD_ROW, "BodyLayoutFile": ru.HUD_SOURCE, "Class": ru.HUD_ROW_CLASS, "SortKey": 2000,
                      "LifetimeGroup": "Resident"},
                     {"Name": "GameOver_00", "BodyLayoutFile": ru.RESULT_SOURCE, "Class": ru.RESULT_ROW_CLASS,
                      "SortKey": 8000, "IsEnableControl": True, "IsHeapReverse": True}]


def line(change=None):
    return build(LINE, {}, ru.LINE, change)


def layouts(screen_change=None, line_change=None):
    return files(screen_change) + (line(line_change),)


class LayoutTest(unittest.TestCase):
    def test_places(self):
        screen, slide, slot, _, ln = layouts()
        self.assertEqual(ru.slot_places(screen, slide, slot), [(-440.0, 66.0), (0.0, 66.0), (440.0, 66.0)])
        # the heading in the hidden Sort guide's place; the timer between the name (-436) and the Select guide (-562)
        self.assertEqual(ru.line_places(screen, slide, ln), [(0.0, 474.0), (0.0, -499.0)])

    def test_layout(self):
        d = ru.make_layout(*layouts())
        self.assertEqual(cm.layout_name(d), ru.SCREEN)
        panes, _ = ui_pack.read_layout(d)
        names = [p.name for p in panes]
        before = [p.name for p in ui_pack.read_layout(files()[0])[0]]
        self.assertEqual(names[:len(before)], before)   # (nothing moved)
        slots = [ru.SLOT_NAME % i for i in range(ru.SLOTS)]
        lines = [ru.LINE_NAME % i for i in range(2)]
        self.assertEqual(names[len(before):], slots + lines)
        parts = dict(ui_pack.part_layouts(d))
        self.assertEqual(parts[slots[0]], fs.SLOT)
        self.assertEqual(parts[lines[0]], ru.LINE)
        for i, n in enumerate(slots):
            self.assertEqual(fs.origin(d, n), ((i - 1) * 440.0, 66.0))
            self.assertEqual(fs.pane(d, n)[2:], (380.0, 492.0))
            self.assertFalse(hidden(d, n), n)
        self.assertEqual(fs.origin(d, lines[0]), (0.0, 474.0))
        self.assertEqual(fs.origin(d, lines[1]), (0.0, -499.0))
        self.assertEqual(fs.pane(d, lines[1])[2:], (1000.0, 76.0))
        for n in fs.HIDE:
            self.assertTrue(hidden(d, n), n)
        for n in ("Pa_SlideListB_00", "A_Guide_01", "Pa_Guide_00", "Pa_Guide_02"):
            self.assertFalse(hidden(d, n), n)

    def test_refused(self):
        with self.assertRaises(ru.RogueUiError):   # (another layout)
            ru.make_layout(cm.rename(files()[0], "SimpleInfo_00"), *layouts()[1:])
        with self.assertRaises(ru.RogueUiError):   # (a line taller than the gap under the name)
            ru.make_layout(*layouts(line_change={"T_Text_00": (0, 0, 1000, 130)}))
        with self.assertRaises(ru.RogueUiError):   # (the Select guide right under the name)
            ru.make_layout(*layouts(screen_change={"A_Guide_01": (0, -460, 1372, 80)}))
        screen, slide, slot, _, ln = layouts()
        with self.assertRaises(ru.RogueUiError):   # (no stored slot to take the size from)
            ru.make_layout(screen, slide, slot, build(HOLDER, {}, fs.SLOT_HOLDER), ln)
        with self.assertRaises(ru.RogueUiError):   # (a line layout without its text)
            ru.make_layout(screen, slide, slot, files()[3], build(LINE[:1], {}, ru.LINE))


class P2LayoutTest(unittest.TestCase):
    """The HUD's and the result card's places, from the files' own sizes (the 1.1.1 numbers). The copies themselves are
    made by the pane editor, which reads only real layouts: GameFilesTest checks them on the game's files."""

    def test_hud_places(self):
        # under the frame (904, 130 high: lower edge 839), 60-high lines 4 apart
        self.assertEqual(ru.hud_places(timer()), [(0.0, 805.0), (0.0, 741.0), (0.0, 677.0)])

    def test_result_places(self):
        # between the title's lower edge (226 - 207 = 19) and T_Text_00's upper edge (-542 + 42 = -500): 6 of 86.5
        got = ru.result_places(card())
        self.assertEqual(len(got), ru.RESULT_LINES)
        self.assertEqual(sorted(ru.RESULT_ORDER), list(range(ru.RESULT_LINES)))   # (a place for every line, one each)
        for (x, y), want in zip(got, (-24.25, -110.75, -197.25, -283.75, -370.25, -456.75)):
            self.assertEqual(x, 0.0)
            self.assertAlmostEqual(y, want, places=3)

    def test_result_refused_when_tight(self):
        with self.assertRaises(ru.RogueUiError):   # (T_Text_00 right under the title: no room for 6 lines)
            ru.result_places(card({"T_Text_00": (0, -600, 1500, 84)}))

    def test_bar_place(self):
        # (P5) centred on the frame, halfway between the first line's letters (805 - 22) and the picks line's (677 + 22):
        # the second line's place (fix-trial-level-bar-0152).
        self.assertEqual(ru.bar_place(timer()), (0.0, 741.0))
        self.assertEqual(ru.bar_place(timer(), below=713.0), (0.0, 748.0))
        # the gauge's body 198 right of the part's origin (1.1.1 PaMpGauge_00): the part goes 198 left of centre; the
        # bar as seen 4 under the origin: the part goes 4 higher.
        self.assertEqual(ru.bar_place(timer(), 198.0, -4.0), (-198.0, 745.0))

    def test_icon_row(self):
        # 1.1.1's Pa_SelectItem_00 (380 x 492 at 0.85) over 1.1.1's level bar (768 wide as seen): exactly as wide as
        # the bar, no button higher than the timer's frame, its top HUD_ICON_RISE over the picks line's top
        _, _, fw, fh = fs.pane(timer(), ru.HUD_FRAME, ru.HUD_SOURCE)
        for width in (768.0, None):   # (None: no bar: the frame's width)
            n, scale, places, more, bottom = ru.icon_row(timer(), (380.0, 492.0), 0.85, width)
            across, side = width or fw, 380.0 * scale
            self.assertLessEqual(side, fh + 1e-6)
            self.assertAlmostEqual(places[0][0] - side / 2, -across / 2)
            self.assertAlmostEqual(places[-1][0] + side / 2, across / 2)
            for i, (x, y) in enumerate(places):
                self.assertAlmostEqual(x, places[0][0] + i * (side + ru.HUD_ICON_GAP))
                self.assertAlmostEqual(y, 677.0 + 30.0 + ru.HUD_ICON_RISE - side / 2)
            self.assertAlmostEqual(more[0] - more[2] / 2, across / 2 + ru.HUD_ICON_GAP)
            self.assertEqual(more[1:], (places[0][1], ru.HUD_MORE_WIDTH))
            self.assertAlmostEqual(bottom, 677.0 + 30.0 + ru.HUD_ICON_RISE - side)
        # a button smaller than the frame: at the game's own scale, at most HUD_ICON_MAX
        n, scale, places, more, bottom = ru.icon_row(timer(), (40.0, 40.0), 1.0)
        self.assertEqual((n, scale, len(places)), (ru.HUD_ICON_MAX, 1.0, ru.HUD_ICON_MAX))
        self.assertAlmostEqual(bottom, 677.0 + 30.0 + ru.HUD_ICON_RISE - 40.0)
        with self.assertRaises(ru.RogueUiError):
            ru.icon_row(timer(), (0.0, 492.0), 0.85)

    def test_icons_refused(self):
        with self.assertRaises(ru.RogueUiError):   # (a host with no Pa_SelectItem_00)
            ru.icon_panes(build(LINE, {}, ru.HUD_BAR_HOST), timer())
        with self.assertRaises(ru.RogueUiError):   # (not PlayerStatus_00)
            ru.icon_panes(build(LINE, {}, "SimpleInfo_00"), timer())

    def test_hud_parts_missing(self):
        # an older archive without PlayerStatus_00: neither; without PaItemBtn_00: no buttons, the bar still
        have = {n + ".buil": b"" for n in (ru.HUD_BAR_LAYOUT, ru.HUD_BAR_HOST, ru.HUD_ICON_LAYOUT)}
        self.assertEqual(ru.hud_parts_missing(have), (None, None))
        bar, icons = ru.hud_parts_missing({k: v for k, v in have.items() if k != ru.HUD_BAR_HOST + ".buil"})
        self.assertIn(ru.HUD_BAR_HOST, bar)
        self.assertIn(ru.HUD_BAR_HOST, icons)
        bar, icons = ru.hud_parts_missing({k: v for k, v in have.items() if k != ru.HUD_ICON_LAYOUT + ".buil"})
        self.assertIsNone(bar)
        self.assertIn(ru.HUD_ICON_LAYOUT, icons)

    def test_bar_refused(self):
        with self.assertRaises(ru.RogueUiError):   # (a host with no Pa_MpGauge_00)
            ru.bar_pane(build(LINE, {}, ru.HUD_BAR_HOST), timer(), b"")
        with self.assertRaises(ru.RogueUiError):   # (not PlayerStatus_00)
            ru.bar_pane(build(LINE, {}, "SimpleInfo_00"), timer(), b"")

    def test_refused_before_editing(self):
        with self.assertRaises(ru.RogueUiError):   # (another layout)
            ru.make_hud_layout(cm.rename(timer(), "SimpleInfo_00"))
        with self.assertRaises(ru.RogueUiError):   # (no time pane)
            ru.make_hud_layout(build([r for r in TIMER if r[0] != "T_NumLoop_00"], {}, ru.HUD_SOURCE))
        with self.assertRaises(ru.RogueUiError):   # (no title capture)
            ru.make_result_layout(build([r for r in CARD if r[0] != "C_Capture_00" and r[1] != 2], {},
                                        ru.RESULT_SOURCE))
        with self.assertRaises(ru.RogueUiError):   # (a layout the pane editor cannot read: left out, not a crash)
            ru.make_hud_layout(timer())

    def test_hud_messages(self):
        out = msbt.read(ru.hud_messages(make_msbt([("0000", "0:00"), (ru.HUD_LINE_SOURCE, "New Record!")])))
        for i in range(ru.HUD_LINES):
            self.assertEqual(out.text(ru.HUD_LINE % i), ["New Record!"])   # (the game's own words, no new text)
        self.assertEqual(out.text("0000"), ["0:00"])
        with self.assertRaises(ru.RogueUiError):
            ru.hud_messages(make_msbt([("0000", "0:00")]))


class TablesTest(unittest.TestCase):
    def test_row_keys(self):
        out = ru.add_row(rows())
        ours = next(r for r in out if r["Name"] == ru.SCREEN)
        self.assertEqual(ours, {"ArchiveCategory": ["Common"], "BodyLayoutFile": ru.SCREEN, "Class": fs.CLASS,
                                "Name": ru.SCREEN, "SortKey": 6698, "DrawUnitId": 1})
        for k in ru.NEVER_KEYS:
            self.assertNotIn(k, ours)   # (no LifetimeGroup: the game never makes it; the module does, per pick)
        self.assertEqual([r["Name"] for r in out], sorted(r["Name"] for r in out))
        self.assertEqual(len(ru.add_row(out)), len(out))   # (once)

    def test_with_form_swap(self):
        out = ru.add_row(fs.add_row(rows()))
        keys = {r["Name"]: r["SortKey"] for r in out}
        self.assertEqual((keys[fs.BACKDROP_ROW], keys[ru.SCREEN], keys[fs.SCREEN], keys[fs.SOURCE_ROW]),
                         (6500, 6698, 6699, 6700))

    def test_row_refused(self):
        for gone in (fs.SOURCE_ROW, fs.BANNER, fs.BACKDROP_ROW):
            with self.assertRaises(ru.RogueUiError):
                ru.add_row([r for r in rows() if r["Name"] != gone])
        tight = rows()
        tight[1]["SortKey"] = 6698
        with self.assertRaises(ru.RogueUiError):
            ru.add_row(tight)

    def test_p2_rows(self):
        out = ru.add_result_row(ru.add_hud_row(ru.add_row(p2_rows())))
        by = {r["Name"]: r for r in out}
        self.assertEqual(by[ru.HUD], {"ArchiveCategory": ["Common"], "BodyLayoutFile": ru.HUD, "Class": fs.CLASS,
                                      "Name": ru.HUD, "SortKey": 2000})
        self.assertEqual(by[ru.RESULT], {"ArchiveCategory": ["Common"], "BodyLayoutFile": ru.RESULT,
                                         "Class": fs.CLASS, "Name": ru.RESULT, "SortKey": 8000})
        for n in (ru.HUD, ru.RESULT):
            for k in ru.NEVER_KEYS:
                self.assertNotIn(k, by[n])   # (no LifetimeGroup: made by the module for a run only)
        self.assertEqual([r["Name"] for r in out], sorted(r["Name"] for r in out))
        self.assertEqual(len(ru.add_hud_row(out)), len(out))   # (once)
        with self.assertRaises(ru.RogueUiError):
            ru.add_hud_row(rows())
        with self.assertRaises(ru.RogueUiError):
            ru.add_result_row(rows())

    def test_category(self):
        cat = ru.add_category({"Common": ["ActionGuide_00", fs.SCREEN, fs.SOURCE, "Title_00"]})
        self.assertEqual(cat["Common"], ["ActionGuide_00", fs.SCREEN, ru.SCREEN, fs.SOURCE, "Title_00"])
        with self.assertRaises(ru.RogueUiError):
            ru.add_category({"Common": ["Title_00"]})
        cat = ru.add_category({"Common": ["ActionGuide_00", fs.SOURCE, "Title_00"]}, [ru.SCREEN, ru.HUD, ru.RESULT])
        self.assertEqual(cat["Common"], ["ActionGuide_00", ru.HUD, ru.SCREEN, ru.RESULT, fs.SOURCE, "Title_00"])


class BuildTest(unittest.TestCase):
    """The boot proof the layout-insert rule asks for, on files shaped as the game's: the built Common archive passes
    ui_pack.check_own_parts and every file it had (ShortCut_01, PlayerStatus_00, every strip layout) is byte for byte
    what it was: we add files, edit none."""

    def romfs(self, root, lays):
        screen, slide, slot, holder, ln = lays
        self.common = [(fs.SOURCE + ".buil", screen), (fs.LIST + ".buil", slide), (fs.SLOT + ".buil", slot),
                       (fs.SLOT_HOLDER + ".buil", holder), (ru.LINE + ".buil", ln)] + getattr(self, "extra", [])
        files_ = {
            fs.COMMON_ARCHIVE: sarc.write(self.common * 4, data_align=16),
            fs.CATEGORY: byml.dumps({"Common": ["ActionGuide_00", fs.SOURCE, "SimpleInfo_00"]}),
            fs.SCREENS: byml.dumps(p2_rows()),
        }
        for lang in LANGS:
            files_["Mals/%s.Product.110.sarc.zs" % lang] = sarc.write(
                {fs.MSG % fs.SOURCE: make_msbt([(fs.SELECT_ICON, "")]), "Other.msbt": b"x"})
        for rel, data in files_.items():
            path = os.path.join(root, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)

    def run_build(self, lays, with_form_swap=False):
        logs = []
        with tempfile.TemporaryDirectory() as root:
            self.romfs(root, lays)
            table = _Table({fs.COMMON_ARCHIVE[:-3]: 200000, fs.CATEGORY[:-3]: 900, fs.SCREENS[:-3]: 900})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)
            written = {}
            put = lambda out, rel, data: written.__setitem__(rel, data)   # noqa: E731
            run = ui_pack.PackRun(root, table)
            try:
                if with_form_swap:
                    fs.build(root, "out", _Plain(), table, put, lambda d, raw, data: data, log=logs.append, run=run)
                ru.build(root, "out", _Plain(), table, put, lambda d, raw, data: data, log=logs.append, run=run)
            except (ru.RogueUiError, ui_pack.UiPackError) as e:
                return written, e, logs
            return written, None, logs

    def test_build_adds_and_edits_nothing(self):
        written, err, logs = self.run_build(layouts())
        self.assertIsNone(err)
        entries = sarc.read_entries(written[fs.COMMON_ARCHIVE])
        ours = [d for n, d in entries if n == ru.SCREEN + ".buil"]
        self.assertEqual(len(ours), fs.COPIES)
        self.assertEqual(cm.layout_name(ours[0]), ru.SCREEN)
        ui_pack.check_own_parts(self.common, entries, fs.COMMON_ARCHIVE)
        before = {}
        for n, d in self.common:
            before.setdefault(n, d)
        for n, d in entries:
            if n != ru.SCREEN + ".buil":
                self.assertEqual(d, before[n], n)   # (byte for byte)
        self.assertEqual(len(entries), len(self.common) * 4 + fs.COPIES)
        self.assertIn(ru.SCREEN, byml.loads(written[fs.CATEGORY])["Common"])
        row = next(r for r in byml.loads(written[fs.SCREENS]) if r["Name"] == ru.SCREEN)
        self.assertNotIn("LifetimeGroup", row)
        for lang in LANGS:
            msgs = dict(sarc.read_entries(written["Mals/%s.Product.110.sarc.zs" % lang]))
            self.assertEqual(msbt.read(msgs[fs.MSG % ru.SCREEN]).text(fs.SELECT_ICON), [fs.A_LETTER])
        self.assertIn("Common archive", logs[-1])   # (its plain size before and after, for the report)

    def test_p2_left_out_on_its_own(self):
        """The HUD's and the result's sources are here but not readable by the pane editor (synthetic): both are left
        out with a line each; the pick screen is still made, and no row or file of the two is written."""
        lays = layouts()
        self.extra = [(ru.HUD_SOURCE + ".buil", timer()), (ru.RESULT_SOURCE + ".buil", card())]
        written, err, logs = self.run_build(lays)
        self.assertIsNone(err)
        names = [n for n, _ in sarc.read_entries(written[fs.COMMON_ARCHIVE])]
        self.assertEqual(names.count(ru.SCREEN + ".buil"), fs.COPIES)
        self.assertNotIn(ru.HUD + ".buil", names)
        self.assertNotIn(ru.RESULT + ".buil", names)
        self.assertEqual([r for r in byml.loads(written[fs.SCREENS]) if r["Name"] in (ru.HUD, ru.RESULT)], [])
        self.assertEqual(sum("left out" in s for s in logs), 2)

    def test_after_form_swap_in_one_run(self):
        written, err, _ = self.run_build(layouts(), with_form_swap=True)
        self.assertIsNone(err)
        names = [n for n, _ in sarc.read_entries(written[fs.COMMON_ARCHIVE])]
        self.assertEqual(names.count(fs.SCREEN + ".buil"), fs.COPIES)
        self.assertEqual(names.count(ru.SCREEN + ".buil"), fs.COPIES)
        got = {r["Name"] for r in byml.loads(written[fs.SCREENS])}
        self.assertTrue({fs.SCREEN, ru.SCREEN} <= got)

    def test_all_or_nothing(self):
        screen, slide, slot, holder, _ = layouts()
        written, err, _ = self.run_build((screen, slide, slot, holder, build(LINE[:1], {}, ru.LINE)))
        self.assertIsInstance(err, ru.RogueUiError)
        self.assertEqual(written, {})


@unittest.skipUnless(os.environ.get("COOP_GAME_ROMFS"), "COOP_GAME_ROMFS not set (the game's own romfs folder)")
class GameFilesTest(unittest.TestCase):
    """On the game's own files (read only): the screen is made, its places, and Common's size before/after."""

    def test_game_files(self):
        from puppet_pack import zs
        romfs = os.environ["COOP_GAME_ROMFS"]
        dicts = zs.Dicts.from_romfs(romfs)
        info = {}
        files_, _, (before, after), left = ru.make(ui_pack.PackRun(romfs, None), dicts, lambda d, raw, data: data,
                                                   info)
        self.assertEqual(left, {ru.HUD: None, ru.RESULT: None, ru.HUD_BAR: None, ru.HUD_ICONS_LEFT: None})
        entries = sarc.read_entries(files_[fs.COMMON_ARCHIVE])
        d = next(x for n, x in entries if n == ru.SCREEN + ".buil")
        print("\nCoopRoguePick_00: Common archive %d -> %d bytes plain (+%d); slots %s; lines %s" % (
            before, after, after - before, [fs.origin(d, ru.SLOT_NAME % i) for i in range(ru.SLOTS)],
            [fs.origin(d, ru.LINE_NAME % i) for i in range(2)]))
        ours = (ru.SCREEN + ".buil", ru.HUD + ".buil", ru.RESULT + ".buil")
        self.assertEqual([n for n, _ in entries if n in ours].count(ru.HUD + ".buil"), fs.COPIES)
        hud = next(x for n, x in entries if n == ru.HUD + ".buil")
        card_ = next(x for n, x in entries if n == ru.RESULT + ".buil")
        self.assertEqual(cm.layout_name(hud), ru.HUD)
        self.assertEqual(cm.layout_name(card_), ru.RESULT)
        # (the last line, the picks line, sits at the icon row's right end: checked below)
        self.assertEqual([fs.origin(hud, ru.HUD_LINE % i) for i in range(ru.HUD_LINES - 1)], ru.hud_places(hud)[:-1])
        self.assertEqual([fs.pane(hud, ru.HUD_LINE % i)[2:] for i in range(ru.HUD_LINES - 1)], [ru.HUD_LINE_SIZE] * 2)
        for n in ru.HUD_HIDE:
            self.assertTrue(hidden(hud, n), n)
        # the lines in the game's light text, not T_Good_00's near black (fix-trial-images-0152)
        hud_ed = snail_uiedit.Editor(snail_layout.Layout(bytes(hud)))
        colours = snail_uiedit.palette(hud_ed.lay)
        text = {k.text: colours[m.get("<I", 0x28)[0]] for k, m, *_ in hud_ed.dict_items(0x40)}
        for i in range(ru.HUD_LINES):
            for got, want in zip(text[ru.HUD_LINE % i], ru.HUD_LINE_LIGHT):
                self.assertAlmostEqual(got, want, places=5)
        self.assertLess(max(text[ru.HUD_LINE_SOURCE][:3]), 0.05)
        # Phase 1 icons: the HUD's own item button copied info["hud_icons"] times, stored hidden, in a row where the
        # picks line was; the picks line at its right end; the bar under the row.
        n = info["hud_icons"]
        self.assertGreaterEqual(n, 6)
        icons = [ru.HUD_ICON % i for i in range(n)]
        self.assertEqual([p.name for p in ui_pack.read_layout(hud)[1]], [ru.HUD_BAR] + icons)
        status = next(x for nm, x in entries if nm == ru.HUD_BAR_HOST + ".buil")
        record = fs.pane(status, ru.HUD_ICON_TEMPLATE)[2:]
        n_want, _, places, more, bottom = ru.icon_row(hud, record, 0.85, ru.bar_seen(
            next(x for nm, x in entries if nm == ru.HUD_BAR_LAYOUT + ".buil"))[0])
        self.assertEqual(n, n_want)
        info_size = info["hud_icon_size"]
        for name, want in zip(icons, places):
            self.assertTrue(hidden(hud, name), name)
            self.assertEqual(fs.pane(hud, name)[2:], record)
            for got, w in zip(fs.origin(hud, name), want):
                self.assertAlmostEqual(got, w, places=2)
        for got, w in zip(fs.origin(hud, ru.HUD_LINE % (ru.HUD_LINES - 1)), more[:2]):
            self.assertAlmostEqual(got, w, places=2)
        self.assertAlmostEqual(fs.pane(hud, ru.HUD_LINE % (ru.HUD_LINES - 1))[2], more[2], places=2)
        print("\nCoopRogueHud_00 hud icons: %d slots of %.0fx%.0f, first at %s" % (
            n, info["hud_icon_size"][0], info["hud_icon_size"][1], fs.origin(hud, icons[0])))
        # P5: the level bar, a PaMpGauge_00 part under the lines, stored hidden (the module shows it).
        self.assertTrue(hidden(hud, ru.HUD_BAR))
        bar_size = fs.pane(hud, ru.HUD_BAR)[2:]
        gauge = next(x for n, x in entries if n == ru.HUD_BAR_LAYOUT + ".buil")
        body_x = ru.bar_body_x(gauge)
        self.assertAlmostEqual(body_x, 198.0, places=3)   # (1.1.1: W_GaugeSh_00 -218 .. 614 from the part's origin)
        for got, want in zip(fs.origin(hud, ru.HUD_BAR), ru.bar_place(
                hud, body_x, ru.bar_seen(gauge)[1], places[0][1] + ru.HUD_ICON_TILE * info_size[0] / record[0] / 2)):
            self.assertAlmostEqual(got, want, places=3)   # (float32 in the file)
        # the bar as seen right under the first line, over the icon row, the game's banner and the pick screen's heading,
        # in the upper fifth of the picture (fix-trial-level-bar-0152: it stood a third down, between heading and cards)
        pick = next(x for nm, x in entries if nm == ru.SCREEN + ".buil")
        heading = fs.origin(pick, ru.LINE_NAME % 0)[1] - fs.pane(pick, ru.LINE_NAME % 0)[3] / 2
        info = next(x for nm, x in entries if nm == "SimpleInfo_00.buil")
        banner = snail_uiedit.pane_rects(snail_layout.Layout(bytes(info)), hidden=True)["W_Bg_00"]
        self.assertLess(heading, banner[1])   # (the heading is the nearer of the two)
        # the icon row's tiles clear of the banner's dark strip under them and of the level line's letters over them
        strip = snail_uiedit.pane_rects(snail_layout.Layout(bytes(info)), hidden=True)["P_Capture_00"]
        half = ru.HUD_ICON_TILE * info_size[0] / record[0] / 2
        self.assertGreater(places[0][1] - half, strip[3])
        self.assertLess(places[0][1] + half, fs.origin(hud, ru.HUD_LINE % 1)[1] - 44 / 2)   # (the font is 44 high)
        r = snail_uiedit.pane_rects(snail_layout.Layout(bytes(gauge)), hidden=True)[ru.HUD_BAR_SEEN]
        y = fs.origin(hud, ru.HUD_BAR)[1]
        self.assertLess(y + r[3], fs.origin(hud, ru.HUD_LINE % 0)[1] - ru.HUD_LINE_FONT / 2 - 10)
        self.assertGreater(y + r[1], places[0][1] + half + 10)
        self.assertGreater(y + r[1], banner[3])
        self.assertLess(1080 - (y + r[1]), 2160 / 5)
        # the module's own numbers (coop_rogue_hud.h kHudTop, kRootPane at the canvas's middle; coop_map_page.h's hearts)
        self.assertEqual(snail_uiedit.pane_rects(hud_ed.lay)[ru.HUD_FRAME][3], 969.0)
        self.assertEqual(tuple(hud_ed.pane("RootPane").pos), (0.0, 0.0))
        _, hy = fs.origin(status, "Pa_HeartGauge_00")
        self.assertAlmostEqual(hy - fs.pane(status, "Pa_HeartGauge_00")[3] / 2, 790.0, delta=1)
        self.assertGreater(790.0, y + r[3])   # (the hearts reach in over the middle on a picture narrower than 16:9)
        # the gauge's body exactly centred on the HUD frame (x 0) in the built layout
        self.assertAlmostEqual(fs.origin(hud, ru.HUD_BAR)[0] + body_x, ru.hud_places(hud)[-1][0], places=3)
        ui_pack.check_own_parts(entries, entries, fs.COMMON_ARCHIVE)
        print("CoopRogueHud_00 level bar %s at %s" % (bar_size, fs.origin(hud, ru.HUD_BAR)))
        for n in ru.RESULT_HIDE:
            self.assertTrue(hidden(card_, n), n)
        for n in ("T_GameOver_00", "C_Capture_00", "P_Capture_00", "T_Text_00", ru.RESULT_LINE % 0):
            self.assertFalse(hidden(card_, n), n)
        self.assertEqual(fs.pane(card_, ru.RESULT_TEXT)[2], ru.RESULT_TEXT_WIDTH)
        print("CoopRogueHud_00 lines %s; CoopRogueResult_00 lines %s" % (
            [fs.origin(hud, ru.HUD_LINE % i) for i in range(ru.HUD_LINES)],
            [tuple(round(v, 1) for v in fs.origin(card_, ru.RESULT_LINE % i)) for i in range(ru.RESULT_LINES)]))
        rows_ = {r["Name"]: r for r in byml.loads(files_[fs.SCREENS])}
        self.assertEqual((rows_[ru.HUD]["SortKey"], rows_[ru.RESULT]["SortKey"]), (2000, 8000))
        with open(os.path.join(romfs, *fs.COMMON_ARCHIVE.split("/")), "rb") as f:
            old = dict(sarc.read_entries(dicts.decompress(f.read())))
        for n, x in entries:
            if n not in ours:
                self.assertEqual(x, old[n], n)


if __name__ == "__main__":
    unittest.main()
