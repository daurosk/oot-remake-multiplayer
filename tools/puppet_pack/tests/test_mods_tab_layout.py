"""owner6 (2026-12-09, "the ui doesn't even fit in the background"): every element the Mods tab of the - menu shows lies
inside the background panel it stands on, with a margin, at every window size the kit uses.

The page is drawn from one layout (3840 x 2160 units, y up from the centre) at every window size: the game draws it at
its own size and the window shows that picture scaled (the local co-op windows 1920 x 2088, 1080p, 4:3). So the bounds
are computed in layout units from the pack's places (pause_menu.py) and the co-op module's (coop_pause_tab_module.cpp,
coop_pause_tab.h, read from the source), then mapped to each window both ways a picture can be shown there (fitted with
bars, or stretched). The game's own sizes used here are checked against its files in GameFilesTest (COOP_TEST_ROMFS).

The panels: the list's card (the frame's PANEL, tab_layout.py's table: the System page's paper picture P_BG_00 at its
native size; since native-tabs P1 nothing moves it at run time) and the buttons' column panel (P_CoopColumn_00, the System page's P_SystemBg_00), with the strip's header band
(P_MenuHeader_00) over it. The Mods tab shows its list on the card, and its title and help in the column (since owner6
the column panel shows behind them on the Mods tab too: CoopPauseTab::ColumnPanelShown).
"""
import os
import re
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

from puppet_pack import pause_menu as pm, sarc, tab_layout, ui_pack  # noqa: E402

SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "hookshot", "src")


def _const(file, name):
    text = open(os.path.join(SRC, file), encoding="utf-8").read()
    m = re.search(r"\b%s = (-?[0-9.]+)f?\b" % name, text)
    if m is None:
        raise AssertionError("%s: no %s" % (file, name))
    return float(m.group(1))


# The game's own sizes (GameFilesTest reads the real ones)
BUTTON_X = -1330.0              # PaSystemMenu_00's Pa_Button_00..04 x (the column's)
BUTTON_LAST_Y = -516.0          # Pa_Button_04's y (the help hangs HELP_BELOW under it)
COLUMN_X = -1328.0              # P_CoopColumn_00's x (pause_menu.add_column: P_SystemBg_00's place on the System page)
COLUMN_BOTTOM = -1100.0         # (its bottom: past the screen's, as the System page's)
HEADER_TOP = 1000.0 + 40.0 + 658.0 / 2.0   # P_MenuHeader_00 under N_Header_00: the band over the column, to its top
CARD = (2560.0, 1360.0)         # PaSystemController_00's P_Base_00 (its paper P_BG_00 the same)
CARD_Y = 60.0                   # (P_Base_00's y in the picture)
KEY_ICON = (108.0, 80.0)        # PaControllerKeyL_00's T_IconL_00 (R the same)
KEY_ICON_IN, KEY_ICON_UP = 213.28, 8.0   # (the icon inward of its key part, and up)
BASIC_Y, ZL_X, ZL_Y, KEY_PART_X = 230.0, 580.0, 210.0, 268.0   # N_Basic_00, N_ZL_00 / N_ZR_00 in the picture
SCREEN = (3840.0, 2160.0)
WINDOWS = {"local co-op 1920x2088": (1920.0, 2088.0), "1080p": (1920.0, 1080.0), "4:3": (1440.0, 1080.0)}
MARGIN = 15.0                   # (layout units kept inside a panel's edge at least: the card's 15 above and below the rows)


def rect(cx, cy, w, h):
    return (cx - w / 2.0, cy - h / 2.0, cx + w / 2.0, cy + h / 2.0)


def panels():
    # (the card: the frame's PANEL, tab_layout.py's table, which coop_tab_layout_table.h holds for the module; nothing
    # moves it at run time since native-tabs P1)
    return {
        "card": rect(*tab_layout.PANEL),
        "column": (COLUMN_X - pm.COLUMN_WIDTH / 2.0, COLUMN_BOTTOM, COLUMN_X + pm.COLUMN_WIDTH / 2.0, pm.COLUMN_TOP),
        # (the column with the header band over it: the title's band, under the strip's tabs)
        "column+header": (COLUMN_X - pm.COLUMN_WIDTH / 2.0, COLUMN_BOTTOM, COLUMN_X + pm.COLUMN_WIDTH / 2.0, HEADER_TOP),
    }


def elements():
    """name -> (rect, the panel it stands on) of everything the Mods tab shows, in layout units."""
    out = {}
    for i, slot in enumerate(tab_layout.SLOTS):   # (the page's seven slots; the 7th is FOOT on a paged page)
        out["list row %d" % i] = (rect(*slot), "card")
    out["note"] = (rect(*tab_layout.NOTE), "card")
    out["foot line"] = (rect(*tab_layout.FOOT_LINE), "card")
    # The ZL / ZR icons (the list's pages): at FOOT's two ends (the frame's own key parts, design P1)
    out["ZL icon"] = (rect(*tab_layout.KEY_ICONS[0]), "card")
    out["ZR icon"] = (rect(*tab_layout.KEY_ICONS[1]), "card")
    # The page's title over the column: its underline (the widest pane) and its stack of shown panes
    out["title"] = (rect(BUTTON_X, pm.TITLE_Y, pm.TITLE_LINE * pm.TITLE_SCALE, pm.TITLE_STACK * pm.TITLE_SCALE),
                    "column+header")
    # The help: kHelpLines lines of at most kHelpWidth (hundredths of an em, kHelpEm units an em), hanging from its y
    width = _const("coop_pause_tab.h", "kHelpPanel") / _const("coop_pause_tab.h", "kHelpInfoBox") * \
        _const("coop_pause_tab.h", "kHelpNameBox") * _const("coop_pause_tab.h", "kHelpNameScale")
    top = BUTTON_LAST_Y - pm.HELP_BELOW
    out["help"] = ((BUTTON_X - width / 2.0, top - pm.HELP_LINES * pm.HELP_LINE, BUTTON_X + width / 2.0, top), "column")
    return out


def to_window(r, window, fit):
    """A layout rect in a window's pixels (y down): the picture fitted with bars, or stretched."""
    sx, sy = window[0] / SCREEN[0], window[1] / SCREEN[1]
    if fit:
        sx = sy = min(sx, sy)
    ox, oy = window[0] / 2.0, window[1] / 2.0
    return (ox + r[0] * sx, oy - r[3] * sy, ox + r[2] * sx, oy - r[1] * sy)


def inside(r, p, margin):
    return r[0] >= p[0] + margin and r[1] >= p[1] + margin and r[2] <= p[2] - margin and r[3] <= p[3] - margin


class ModsTabLayoutTest(unittest.TestCase):
    def test_every_element_inside_its_panel_at_every_window_size(self):
        ps = panels()
        screen = rect(0.0, 0.0, *SCREEN)
        for name, (r, panel) in elements().items():
            p = ps[panel]
            with self.subTest(element=name, panel=panel):
                self.assertTrue(inside(r, p, MARGIN), "%s %s outside %s %s" % (name, r, panel, p))
                self.assertTrue(inside(r, screen, 0.0), "%s %s off the screen" % (name, r))
            for wname, window in WINDOWS.items():
                for fit in (True, False):
                    rw, pw = to_window(r, window, fit), to_window(p, window, fit)
                    margin = MARGIN * min(window[0] / SCREEN[0], window[1] / SCREEN[1]) * 0.99
                    with self.subTest(element=name, window=wname, fit=fit):
                        self.assertTrue(inside(rw, pw, margin), "%s %s outside %s %s" % (name, rw, panel, pw))
                        self.assertTrue(inside(rw, (0.0, 0.0) + window, 0.0), "%s %s off %s" % (name, rw, wname))

    def test_the_card_and_the_column_do_not_overlap_and_stay_on_the_screen_sideways(self):
        ps = panels()
        self.assertLess(ps["column"][2], ps["card"][0])
        self.assertGreaterEqual(ps["column"][0], -SCREEN[0] / 2.0)
        self.assertLessEqual(ps["card"][2], SCREEN[0] / 2.0)

    def test_the_column_panel_shows_behind_the_title_and_help_without_rows(self):
        # (the module's rule, CoopPauseTab::ColumnPanelShown: the Mods tab has no rows, so the panel must not need them)
        text = open(os.path.join(SRC, "coop_pause_tab.h"), encoding="utf-8").read()
        self.assertRegex(text, r"ColumnPanelShown\(std::uint32_t rows, bool title, bool help\) \{ return rows != 0 \|\| "
                               r"title \|\| help; \}")
        module = open(os.path.join(SRC, "coop_pause_tab_module.cpp"), encoding="utf-8").read()
        self.assertIn("CoopPauseTab::ColumnPanelShown(rows, !g_minus_title_text.empty(), !g_minus_help_text.empty())",
                      module)


GAME = os.environ.get("COOP_TEST_ROMFS", "")


@unittest.skipUnless(GAME and os.path.isdir(GAME), "COOP_TEST_ROMFS: the game's romfs (read only), for the real files")
class GameFilesTest(unittest.TestCase):
    def test_the_sizes_used_are_the_games(self):
        from puppet_pack import snail_layout, snail_uiedit, zs
        dicts = zs.Dicts.from_romfs(GAME)
        common = dict(sarc.read_entries(dicts.decompress(open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb").read())))

        def editor(name):
            return snail_uiedit.Editor(snail_layout.Layout(common[name + ".buil"]))

        page = snail_uiedit.Editor(snail_layout.Layout(
            pm.frame_layout(common[pm.SYSTEM_LAYOUT], common[pm.PAGES_LAYOUT], common[pm.CARD_LAYOUT])))
        col = page.pane(pm.COLUMN)
        self.assertEqual((col.pos[0], col.pos[1] - col.size[1] / 2.0, col.size[0]),
                         (COLUMN_X, COLUMN_BOTTOM, pm.COLUMN_WIDTH))
        self.assertEqual(col.pos[1] + col.size[1] / 2.0, pm.COLUMN_TOP)
        self.assertEqual(page.pane("Pa_Button_00").pos[0], BUTTON_X)
        self.assertEqual(page.pane("Pa_Button_04").pos[1], BUTTON_LAST_Y)
        help_ = page.pane(pm.HELP)
        self.assertEqual(tuple(help_.pos[:2]), (BUTTON_X, BUTTON_LAST_Y - pm.HELP_BELOW))
        for i in range(pm.ROWS):
            self.assertEqual(tuple(page.pane(pm.ROW % i).pos[:2]), (pm.ROW_X, pm.ROW_TOP + pm.ROW_STEP * i))
            self.assertEqual(tuple(page.pane(pm.ROW % i).size), pm.ROW_SIZE)
        card = editor("PaSystemController_00")
        self.assertEqual(tuple(card.pane("P_Base_00").size), CARD)
        self.assertEqual(card.pane("P_Base_00").pos[1], CARD_Y)
        self.assertEqual(card.pane("N_Basic_00").pos[1], BASIC_Y)
        self.assertEqual(tuple(card.pane("N_ZL_00").pos[:2]), (-ZL_X, ZL_Y))
        self.assertEqual(card.pane("Pa_BtnZL_00").pos[0], -KEY_PART_X)
        key = editor("PaControllerKeyL_00").pane("T_IconL_00")
        self.assertEqual(tuple(key.size), KEY_ICON)
        self.assertAlmostEqual(key.pos[0], KEY_ICON_IN, delta=0.05)
        self.assertEqual(key.pos[1], KEY_ICON_UP)
        strip = editor(pm.OVERLAY_LAYOUT[:-len(".buil")])
        head = strip.pane("P_MenuHeader_00")
        self.assertEqual(strip.pane("N_Header_00").pos[1] + head.pos[1] + head.size[1] / 2.0, HEADER_TOP)


if __name__ == "__main__":
    unittest.main()
