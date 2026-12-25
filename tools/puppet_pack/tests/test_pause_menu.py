"""Tests for the pause menu's Multiplayer tab and page (pause_menu.py). Synthetic data only: no
game files.

    python tools/puppet_pack/tests/test_pause_menu.py
"""
import os
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from puppet_pack import msbt, party_hud, sarc, ui_pack, pause_menu as pm, tab_layout as tl  # noqa: E402
import test_party_hud  # noqa: E402
from test_ui_pack import make_layout, make_msbt  # noqa: E402
from test_title_menu import make_layout as title_layout  # noqa: E402
from puppet_pack import title_menu  # noqa: E402

# Shaped as the game's tab strip: four tabs under their own pane, inside the header; the L and R
# labels after them; a footer last. make_layout places pane i at (100 i, -10 i), so the tabs are
# 100 apart, and the header's panes move them (600, -60) from the root.
OVERLAY = [("RootPane", -1), ("N_All_00", 0), ("N_Header_00", 1), ("N_MenuChange_00", 2), ("Pa_Category_00", 3),
           ("Pa_Category_01", 3), ("Pa_Category_02", 3), ("Pa_Category_03", 3), ("N_InOut_01", 2),
           ("T_BtnL_00", 8), ("T_BtnR_00", 8), ("N_Footer_00", 0), ("Pa_Guide_00", 11)]
OVERLAY_PARTS = {"Pa_Category_%02d" % i: ("PaMenuCategory_00", [("State", float(i))]) for i in range(4)}
OVERLAY_PARTS["Pa_Guide_00"] = ("PaGuideKey_00", [])

# Shaped as the game's pages: four pages side by side on a strip, under the menu's In and Out pane,
# which reaches the last pane; an info pane after them.
PAGES = [("RootPane", -1), ("N_All_00", 0), ("N_InOut_00", 1), ("N_MenuChange_01", 2), ("Pa_Collect_00", 3),
         ("Pa_Equip_00", 3), ("Pa_Item_00", 3), ("Pa_System_00", 3), ("N_Info_00", 3), ("T_Text_00", 8),
         ("P_Black_00", 2)]
PAGES_PARTS = {"Pa_Collect_00": ("PaCollectMenu_00", []), "Pa_Equip_00": ("PaEquipmentMenu_00", []),
               "Pa_Item_00": ("PaItemMenu_00", []), "Pa_System_00": ("PaSystemMenu_00", [])}


# Shaped as the System page's own layout (PaSystemMenu_00): the controller picture and five buttons under the
# page's In and Out pane, the last button the last pane.
SYSTEM = [("RootPane", -1), ("N_All_00", 0), ("N_InOut_00", 1), ("Pa_SystemController_00", 2)] +          [("Pa_Button_%02d" % i, 2) for i in range(5)]
SYSTEM_PARTS = {"Pa_SystemController_00": ("PaSystemController_00", [])}
SYSTEM_PARTS.update({"Pa_Button_%02d" % i: ("PaCommonBtnThin_00", []) for i in range(5)})


def overlay():
    return make_layout(OVERLAY, OVERLAY_PARTS)


def system():
    return make_layout(SYSTEM, SYSTEM_PARTS)


def pages():
    return make_layout(PAGES, PAGES_PARTS)


def f32(v):
    return struct.unpack("<f", struct.pack("<f", v))[0]


def pane(d, name):
    """(x, y, parent's name, end) of a pane."""
    panes, _ = ui_pack.read_layout(d)
    p = next(p for p in panes if p.name == name)
    x, y = struct.unpack_from("<ff", d, p.record + 0x1c)
    parent = struct.unpack_from("<I", d, p.record + 0x28)[0]
    return x, y, panes[parent].name if parent < len(panes) else None, struct.unpack_from("<I", d, p.record + 0x34)[0]


class TabTest(unittest.TestCase):
    def test_the_minus_menus_three_tabs_after_the_fourth_the_game_tabs_left_alone(self):
        d = overlay()
        n = pm.add_tab(d)
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual(len(panes), len(OVERLAY) + 3)   # the - menu's three (0.11.9: Multiplayer, Lobby, Mods)
        self.assertEqual(pm.MINUS_TABS, ["Pa_Category_04", "Pa_Category_05", "Pa_Category_06"])   # (no gap: counted)
        self.assertEqual([p.name for p in panes][len(OVERLAY):], pm.MINUS_TABS)
        # copies of the fourth tab, one game step apart after it, under the root (the header's (600, -60) added)
        for i, name in enumerate(pm.MINUS_TABS):
            x, y, parent, _ = pane(n, name)
            self.assertEqual((x, y, parent), (700.0 + (i + 1) * 100.0 + 600.0, -70.0 - 60.0, "RootPane"), name)
        self.assertEqual([p.name for p in parts][-3:], pm.MINUS_TABS)
        # the game's four, L and R where they were (the strip's animation places them; the module places ours)
        for name in ["Pa_Category_%02d" % i for i in range(4)] + ["T_BtnL_00", "T_BtnR_00"]:
            self.assertEqual(pane(n, name), pane(d, name), name)
        # the order holds: only the root reaches the copies, every other pane ends where it did
        old = [struct.unpack_from("<I", d, p.record + 0x34)[0] for p in ui_pack.read_layout(d)[0]]
        new = [struct.unpack_from("<I", n, p.record + 0x34)[0] for p in panes[:len(OVERLAY)]]
        self.assertEqual(new, [len(OVERLAY) + 3] + old[1:])
        # each copy is a tab's part, with the game's id for its name (CityHash64), stored hidden: only the co-op
        # module shows it (bit 0 of the kind word; the source's has it)
        kind = lambda n, i: struct.unpack_from("<I", n, ui_pack.read_layout(n)[0][i].record + 0x38)[0]
        for k, name in enumerate(pm.MINUS_TABS):
            i = len(OVERLAY) + k
            self.assertEqual(ui_pack._cstr(n, struct.unpack_from("<Q", n, parts[-3 + k].record)[0]), "PaMenuCategory_00")
            self.assertEqual(panes[i].id, ui_pack.part_id(name))
            self.assertEqual(kind(n, i), kind(d, 7) & ~1)
        self.assertTrue(kind(d, 7) & 1)


    def test_refusals(self):
        with self.assertRaises(pm.PauseMenuError):
            pm.add_tab(pm.add_tab(overlay()))   # the tab is there already
        three = [p for p in OVERLAY if p[0] != "Pa_Category_03"]
        with self.assertRaises(pm.PauseMenuError):
            pm.add_tab(make_layout(three, {k: v for k, v in OVERLAY_PARTS.items() if k != "Pa_Category_03"}))
        no_r = [p for p in OVERLAY if p[0] != "T_BtnR_00"]
        no_r = [(n, p - (p > 10)) for n, p in no_r]
        with self.assertRaises(pm.PauseMenuError):
            pm.add_tab(make_layout(no_r, OVERLAY_PARTS))
        # tabs not evenly spaced: the step is not known
        uneven = [p for p in OVERLAY]
        uneven.insert(6, ("N_Gap_00", 3))
        uneven = [(n, p + (p >= 6 and n != "N_Gap_00")) for n, p in uneven]
        with self.assertRaises(pm.PauseMenuError):
            pm.add_tab(make_layout(uneven, OVERLAY_PARTS))


class GuideKeyTest(unittest.TestCase):
    """Row 339b: the footer's A key of our - pages, a copy of the strip's last guide key under the footer's alignment."""
    # (as the game's strip: the footer's alignment pane A_FirstGuide_00 with its five keys, then the header's tabs after)
    STRIP = [("RootPane", -1), ("N_Footer_00", 0), ("A_FirstGuide_00", 1)] + \
        [("Pa_Guide_%02d" % i, 2) for i in range(5)] + [("N_Header_00", 0), ("Pa_Category_00", 8)]
    PARTS = {"Pa_Guide_%02d" % i: ("PaGuideKey_00", []) for i in range(5)}
    PARTS["Pa_Category_00"] = ("PaMenuCategory_00", [])

    def test_the_key_a_hidden_guide_key_under_the_footers_alignment(self):
        d = make_layout(self.STRIP, self.PARTS)
        n = pm.add_guide_key(d, log=lambda *_: None)
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual(panes[-1].name, pm.GUIDE_KEY)
        self.assertEqual(panes[-1].id, ui_pack.part_id(pm.GUIDE_KEY))
        self.assertEqual(pane(n, pm.GUIDE_KEY)[:3], (pane(d, "Pa_Guide_04")[0], pane(d, "Pa_Guide_04")[1],
                                                      "A_FirstGuide_00"))
        self.assertEqual(struct.unpack_from("<I", n, panes[-1].record + 0x38)[0] & 1, 0)   # (stored hidden)
        self.assertEqual((parts[-1].name, ui_pack._cstr(n, struct.unpack_from("<Q", n, parts[-1].record)[0])),
                         (pm.GUIDE_KEY, "PaGuideKey_00"))
        for name in [p for p, _ in self.STRIP]:   # (the game's panes where they were)
            self.assertEqual(pane(n, name)[:3], pane(d, name)[:3], name)
        self.assertEqual(pm.add_guide_key(n), n)   # (a strip that has it: as it is)
        self.assertEqual(pm.GUIDE_ICON_LABEL, pm.GUIDE_KEY + "-T_Icon_00")
        self.assertEqual(ui_pack.load_strings("en")[pm.OVERLAY_MSG][pm.GUIDE_ICON_LABEL], "")

    def test_a_strip_without_the_footer_keeps_the_games_guide(self):
        said = []
        for strip, parts in ((OVERLAY, OVERLAY_PARTS),   # (a key, but under the footer itself: not the alignment)
                             ([p for p in self.STRIP if p[0] != "Pa_Guide_04"][:-2], self.PARTS)):
            d = make_layout(strip, {k: v for k, v in parts.items() if k in {p for p, _ in strip}})
            self.assertEqual(pm.add_guide_key(d, log=said.append), d)
        self.assertEqual(len(said), 2)
        self.assertIn("keep the game's own guide", said[0])



class CardTest(unittest.TestCase):
    def test_p1_the_card_is_the_tables_panel_native_size_round_the_slots_with_even_margins(self):
        # design-native-tabs-redesign P1: the card is the paper picture at its native size (tab_layout.PANEL), the
        # same margin left and right, the same top and bottom, round SLOT 1..FOOT; clear of the column and the header
        r = tl.PANEL
        left, right = tl.SLOTS[0].left - r.left, r.right - tl.SLOTS[0].right
        top, bottom = r.top - tl.SLOTS[0].top, tl.FOOT.bottom - r.bottom
        self.assertEqual((r.w, r.h), (2560.0, 1360.0))
        self.assertEqual((left, right), (320.0, 320.0))
        self.assertEqual((top, bottom), (101.0, 101.0))
        self.assertLess(r.top, pm.COLUMN_TOP)
        self.assertGreater(r.bottom, pm.SCREEN_BOTTOM + pm.HELP_MARGIN)
        self.assertGreater(r.left, -1330.0 + pm.COLUMN_WIDTH / 2.0)
        for k in tl.KEY_ICONS:   # (the paging keys' icons stand on the card, inside FOOT)
            self.assertTrue(k.inside(r) and k.inside(tl.FOOT), k)

    def test_no_card_layout_no_frame(self):
        d = system()
        with self.assertRaises(pm.PauseMenuError):
            pm.frame_layout(d, pages(), None)
        with self.assertRaises(pm.PauseMenuError):
            pm.add_panel(b"not a layout")   # (a layout the pane editor cannot read: refused, never a KeyError)
        with self.assertRaises(pm.PauseMenuError):
            pm.add_card(d, b"not a layout")


class MinusPageTest(unittest.TestCase):
    def test_the_minus_page_a_system_layout_part_where_a_shown_page_sits(self):
        p = pages()
        place, size = pm.shown_page(p)
        # the System page's place once the strip slid to it: N_InOut_00's own place, x 0 under it, its y
        full = ui_pack.frame_offset(p, "Pa_System_00", "RootPane")
        strip = ui_pack.frame_offset(p, "Pa_System_00", "N_InOut_00")
        self.assertEqual(place, (full[0] - strip[0], full[1] + pane(p, "Pa_System_00")[1]))
        rec = next(q for q in ui_pack.read_layout(p)[0] if q.name == "Pa_System_00").record
        self.assertEqual(size, struct.unpack_from("<ff", p, rec + 0x2c))
        d = pm.add_tab(overlay())
        n = pm.add_minus_page(d, (12.5, -40.0), (2400.0, 1100.0))
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual(panes[-1].name, pm.MINUS_PAGE)
        self.assertEqual(panes[-1].id, ui_pack.part_id(pm.MINUS_PAGE))
        self.assertEqual(pane(n, pm.MINUS_PAGE)[:3], (12.5, -40.0, "RootPane"))
        self.assertEqual(struct.unpack_from("<ff", n, panes[-1].record + 0x2c), (2400.0, 1100.0))
        self.assertEqual(struct.unpack_from("<I", n, panes[-1].record + 0x38)[0] & 1, 0)   # (stored hidden)
        self.assertEqual(parts[-1].name, pm.MINUS_PAGE)
        self.assertEqual(ui_pack._cstr(n, struct.unpack_from("<Q", n, parts[-1].record)[0]), "PaSystemMenu_00")
        self.assertEqual(struct.unpack_from("<QI", n, parts[-1].record + 0x28), (0, 0))   # (no parameters)
        for name in [q[0] for q in OVERLAY] + pm.MINUS_TABS:
            self.assertEqual(pane(n, name)[:3], pane(d, name)[:3], name)   # the strip's panes where they were
        with self.assertRaises(pm.PauseMenuError):
            pm.add_minus_page(n, place, size)   # (twice)
        with self.assertRaises(pm.PauseMenuError):
            pm.shown_page(overlay())   # (no System page)


class RowsTest(unittest.TestCase):
    def test_systems_one_button_of_ours_a_row_below_the_last_stored_hidden(self):
        d = system()
        n = pm.add_system_buttons(d)
        panes, parts = ui_pack.read_layout(n)
        # (0.11.9: Longshot Settings only; Multiplayer and Customize Link are the - menu's Multiplayer tab now)
        self.assertEqual([p.name for p in panes[-1:]], [pm.SETTINGS_BUTTON])
        self.assertEqual([p.name for p in parts[-1:]], [pm.SETTINGS_BUTTON])
        self.assertNotIn("Pa_Button_06", [p.name for p in panes])
        self.assertNotIn("Pa_Button_07", [p.name for p in panes])
        self.assertEqual(panes[-1].id, ui_pack.part_id(pm.SETTINGS_BUTTON))
        # one row step (Pa_Button_03 to Pa_Button_04) below Pa_Button_04, beside the page's other buttons
        x3, y3, parent3, _ = pane(n, "Pa_Button_03")
        x4, y4, _, _ = pane(n, "Pa_Button_04")
        self.assertEqual(pane(n, pm.SETTINGS_BUTTON)[:3], (x4, y4 + (y4 - y3), parent3))
        for part in parts[-1:]:
            self.assertEqual(ui_pack._cstr(n, struct.unpack_from("<Q", n, part.record)[0]), "PaCommonBtnThin_00")
        for p in panes[-1:]:
            self.assertEqual(struct.unpack_from("<I", n, p.record + 0x38)[0] & 1, 0)   # (stored hidden)
        for name in [p[0] for p in SYSTEM]:
            self.assertEqual(pane(n, name)[:3], pane(d, name)[:3], name)   # the page's own panes where they were
        with self.assertRaises(pm.PauseMenuError):
            pm.add_system_buttons(pm.add_help(n))   # (co-op's part made on it already: never doubled)

    def test_beside_a_seeds_own_system_button_ours_is_the_next_name_a_row_below_it(self):
        # fix-seed-system-button-0153: the randomizer's Save Warp is a Pa_Button_05 of its own under Title Screen.
        def seed(*buttons):
            y3, y4 = pane(system(), "Pa_Button_03")[1], pane(system(), "Pa_Button_04")[1]
            return ui_pack.clone_parts(system(), [ui_pack.Copy("Pa_Button_03", b, (100.0, (i + 2) * (y4 - y3)))
                                                  for i, b in enumerate(buttons)])
        d = seed("Pa_Button_05")
        n = pm.add_system_buttons(d)
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual((panes[-1].name, parts[-1].name), ("Pa_Button_06", "Pa_Button_06"))
        self.assertEqual(panes[-1].id, ui_pack.part_id("Pa_Button_06"))
        self.assertEqual(struct.unpack_from("<I", n, panes[-1].record + 0x38)[0] & 1, 0)   # (stored hidden)
        x3, y3, parent3, _ = pane(n, "Pa_Button_03")
        x4, y4, _, _ = pane(n, "Pa_Button_04")
        self.assertEqual(pane(n, "Pa_Button_06")[:3], (x4, y4 + 2 * (y4 - y3), parent3))
        for p in ui_pack.read_layout(d)[0]:
            self.assertEqual(pane(n, p.name)[:3], pane(d, p.name)[:3], p.name)   # the seed's panes where they were
        with self.assertRaises(pm.PauseMenuError):
            pm.add_system_buttons(pm.add_help(n))   # (never doubled)
        # always the last of the names (the module takes the last as ours), and refused when none is left
        self.assertEqual(ui_pack.read_layout(pm.add_system_buttons(seed("Pa_Button_06")))[0][-1].name, "Pa_Button_07")
        with self.assertRaises(pm.PauseMenuError):
            pm.add_system_buttons(seed("Pa_Button_07"))

    def test_the_buttons_words_are_there_under_every_name_it_can_have(self):
        got = pm.button_labels({"Pa_System_00-Pa_Button_05-T_Btn_00": "Longshot Settings", "Other": "x"})
        self.assertEqual(got, {"Pa_System_00-Pa_Button_%02d-T_Btn_00" % i: "Longshot Settings" for i in (5, 6, 7)}
                         | {"Other": "x"})
        self.assertEqual(pm.button_labels({"Other": "x"}), {"Other": "x"})

    def test_the_minus_pages_help_the_games_caption_text_below_the_rows_stored_hidden(self):
        d = pm.add_system_buttons(system())
        n = pm.add_help(d)
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual((panes[-1].name, parts[-1].name), (pm.HELP, pm.HELP))
        self.assertEqual(panes[-1].id, ui_pack.part_id(pm.HELP))
        x, y, parent, _ = pane(n, pm.HELP)
        sx, sy, sparent, _ = pane(n, pm.HELP_SOURCE)
        self.assertEqual((x, y, parent), (sx, sy - pm.HELP_BELOW, sparent))   # (in the rows' column, under the last)
        self.assertEqual(ui_pack._cstr(n, struct.unpack_from("<Q", n, parts[-1].record)[0]), "PaActorCaption_00")
        self.assertEqual(struct.unpack_from("<ff", n, panes[-1].record + 0x2c), pm.HELP_SIZE)
        self.assertEqual(struct.unpack_from("<I", n, panes[-1].record + 0x38)[0] & 1, 0)   # (stored hidden)
        for name in [p[0] for p in SYSTEM]:
            self.assertEqual(pane(n, name)[:3], pane(d, name)[:3], name)   # the page's own panes where they were
        with self.assertRaises(pm.PauseMenuError):
            pm.add_help(n)   # (twice)

    def test_the_players_hearts_the_games_file_select_heart_left_of_each_button(self):
        d = pm.add_title(pm.add_help(pm.add_system_buttons(system())))
        n = pm.add_hearts(d)
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual([p.name for p in panes[-pm.HEARTS:]], [pm.HEART % i for i in range(pm.HEARTS)])
        self.assertEqual([p.name for p in parts[-pm.HEARTS:]], [pm.HEART % i for i in range(pm.HEARTS)])
        for i in range(pm.HEARTS):
            name = pm.HEART % i
            rec = next(p for p in panes if p.name == name)
            self.assertEqual(rec.id, ui_pack.part_id(name))
            x, y, parent, _ = pane(n, name)
            bx, by, bparent, _ = pane(n, "Pa_Button_%02d" % i)
            self.assertEqual((y, parent), (by, bparent))   # (beside its row)
            self.assertAlmostEqual(x, bx + pm.HEART_DX, places=3)
            self.assertLessEqual(x + pm.HEART_GLOW / 2, bx - pm.BUTTON_WIDTH / 2)   # (outside the button's frame)
            self.assertGreaterEqual(x - pm.HEART_GLOW / 2, pm.SCREEN_LEFT)          # (on screen)
            self.assertLessEqual(pm.HEART_GLOW, 180.0)   # (inside the row's height)
            prec = next(p for p in parts if p.name == name)
            self.assertEqual(ui_pack._cstr(n, struct.unpack_from("<Q", n, prec.record)[0]), pm.HEART_LAYOUT)
            self.assertEqual(struct.unpack_from("<ff", n, rec.record + 0x2c), pm.HEART_SIZE)
            self.assertEqual(struct.unpack_from("<I", n, rec.record + 0x38)[0] & 1, 0)   # (stored hidden: screen heap)
            self.assertEqual(ui_pack.pane_alpha(n, rec.record), 0.0)                    # (at its own alpha 0)
        for p in ui_pack.read_layout(d)[0]:
            self.assertEqual(pane(n, p.name)[:3], pane(d, p.name)[:3], p.name)   # (nothing of the page's moved)
            self.assertEqual(ui_pack.pane_alpha(n, p.record), ui_pack.pane_alpha(d, p.record), p.name)
        with self.assertRaises(pm.PauseMenuError):
            pm.add_hearts(n)   # (twice)

    def test_the_helps_lines_no_wider_than_the_titles_words_box(self):
        # row 373: the module wraps the help (CoopPauseTab::kHelpWidth) to the title's words box on the same panel:
        # its numbers are pause_menu's (the panel, the Items page's info box) and the name box's, and the box fits the panel
        import re
        src = open(os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_pause_tab.h"),
                   encoding="utf-8").read()
        num = lambda name: float(re.search(name + r" = ([0-9.]+)", src).group(1))
        self.assertEqual(num("kHelpPanel"), pm.COLUMN_WIDTH)
        self.assertEqual(num("kHelpInfoBox"), pm.INFO_BOX)
        box = num("kHelpNameBox") * num("kHelpNameScale") * pm.TITLE_SCALE
        self.assertLessEqual(box, pm.TITLE_LINE * pm.TITLE_SCALE)   # (under the title's line)
        self.assertLessEqual(box, pm.HELP_SIZE[0])                   # (inside the caption's own pane)
        self.assertEqual(int(box / num("kHelpEm") * 100.0), 1374)

    def test_the_pages_title_the_games_item_name_heading_top_left_over_the_first_rows(self):
        d = pm.add_help(pm.add_system_buttons(system()))
        n = pm.add_title(d)
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual((panes[-1].name, parts[-1].name), (pm.TITLE, pm.TITLE))
        self.assertEqual(panes[-1].id, ui_pack.part_id(pm.TITLE))
        x, y, parent, _ = pane(n, pm.TITLE)
        _, by, rparent, _ = pane(n, pm.ROW_SOURCE)
        bx, _, _, _ = pane(n, pm.ROW_SOURCE)
        # row 373: centred on the buttons' column (the panel behind it: add_column, centred on the buttons), its
        # underline and its words' box (T_Name_00 2036 at 0.6) inside the column panel, the stack in the band
        self.assertEqual((x, y, parent), (bx, pm.TITLE_Y, rparent))
        self.assertEqual(struct.unpack_from("<ff", n, panes[-1].record + 0x10), (f32(pm.TITLE_SCALE),) * 2)
        line, words = pm.TITLE_LINE * pm.TITLE_SCALE, 2036.0 * 0.6 * pm.TITLE_SCALE
        self.assertAlmostEqual(line / pm.COLUMN_WIDTH, 1380.0 / 1600.0)   # (the game's Items page heading's share)
        for w in (line, words):
            self.assertGreaterEqual(x - w / 2, bx - pm.COLUMN_WIDTH / 2)   # (inside the panel, both sides)
            self.assertLessEqual(x + w / 2, bx + pm.COLUMN_WIDTH / 2)
        stack = pm.TITLE_STACK * pm.TITLE_SCALE
        self.assertLessEqual(y + stack / 2, pm.TITLE_TOP)   # (under the strip's tabs, the caption shown too)
        self.assertGreaterEqual(y - stack / 2, tl.SLOTS[0].top)   # (over the first slot)
        self.assertGreaterEqual(y - stack / 2, by + 180.0 / 2)   # (and the first button: 180 high)
        self.assertEqual(ui_pack._cstr(n, struct.unpack_from("<Q", n, parts[-1].record)[0]), pm.TITLE_LAYOUT)
        self.assertEqual(struct.unpack_from("<ff", n, panes[-1].record + 0x2c), pm.TITLE_SIZE)
        self.assertEqual(struct.unpack_from("<I", n, panes[-1].record + 0x38)[0] & 1, 0)   # (stored hidden)
        for p in ui_pack.read_layout(d)[0]:
            self.assertEqual(pane(n, p.name)[:3], pane(d, p.name)[:3], p.name)   # (nothing of the page's moved)
        with self.assertRaises(pm.PauseMenuError):
            pm.add_title(n)   # (twice)

    def test_the_help_fits_above_the_screens_bottom_on_the_games_page(self):
        # row 139 (ui-fit-139-2): the caption's lines hang down from the help's y; on the game's own page (Pa_Button_04
        # at y -516) four lines must end above the bottom edge, -1080, where 0.11.10's 300 put the 4th line off it
        d = pm.add_system_buttons(system())
        y4 = pane(d, pm.HELP_SOURCE)[1]
        game = ui_pack.move_panes(d, {pm.HELP_SOURCE: (0.0, -516.0 - y4)})
        self.assertGreaterEqual(pm.help_bottom(game), pm.SCREEN_BOTTOM + pm.HELP_MARGIN)
        self.assertLess(-516.0 - 300.0 - pm.HELP_LINES * pm.HELP_LINE, pm.SCREEN_BOTTOM)   # (the old place: off)
        n = pm.add_help(game)
        self.assertEqual(pane(n, pm.HELP)[1], -516.0 - pm.HELP_BELOW)
        self.assertGreater(-516.0 - 90.0, -516.0 - pm.HELP_BELOW)   # (under the last row's bottom edge, not on it)
        low = ui_pack.move_panes(d, {pm.HELP_SOURCE: (0.0, -800.0 - y4)})
        with self.assertRaises(pm.PauseMenuError):
            pm.add_help(low)   # (a page whose last row is so low the help would run off: refused, not shipped)

    def test_the_helps_lines_are_the_modules(self):
        # pause_menu's HELP_LINES and the module's kHelpLines (CoopPauseTab::HelpText's cut) are the same number, and the
        # module's line (kHelpWidth, hundredths of an em; the caption's words are 60 units an em) fits the help's width
        header = os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_pause_tab.h")
        with open(header, encoding="utf-8") as f:
            src = f.read()
        lines = re.search(r"kHelpLines = (\d+);", src)
        width = re.search(r"static_assert\(kHelpWidth == (\d+),", src)   # (row 373: kHelpWidth is worked out there)
        self.assertIsNotNone(lines)
        self.assertIsNotNone(width)
        self.assertEqual(int(lines.group(1)), pm.HELP_LINES)
        self.assertLessEqual(int(width.group(1)) * 60 / 100, pm.HELP_SIZE[0])

    def test_another_part_layout_needs_its_size_and_takes_no_parameters(self):
        d = system()
        with self.assertRaises(ui_pack.UiPackError):
            ui_pack.clone_parts(d, [ui_pack.Copy("Pa_Button_00", "Pa_X_00", part_layout="PaOther_00")])
        with self.assertRaises(ui_pack.UiPackError):
            ui_pack.clone_parts(d, [ui_pack.Copy("Pa_Button_00", "Pa_X_00", part_layout="PaOther_00", size=(1, 1),
                                                 params={"State": 1.0})])
        with self.assertRaises(ui_pack.UiPackError):
            ui_pack.clone_parts(d, [ui_pack.Copy("Pa_Button_00", "Pa_X_00", size=(1, 1))])


class _Plain:
    """Dictionaries that do nothing: the synthetic files are not compressed."""
    def decompress(self, raw):
        return raw


class _Table:
    def __init__(self, sizes):
        self.sizes = dict(sizes)

    def get(self, key):
        return self.sizes.get(key)

    def set(self, key, value):
        self.sizes[key] = value


LANGS = ("EUfr", "JPja", "USen")


class BuildTest(unittest.TestCase):
    # The synthetic layouts here cannot be read by the pane editor (snail_layout) the frame's panel and card need, so
    # these runs build the left column alone; the whole frame is tested on the game's own files (test_tab_layout.py).
    def setUp(self):
        p = mock.patch.object(pm, "frame_layout",
                              lambda d, pages, controller: pm.add_hearts(pm.add_title(pm.add_help(pm.add_system_buttons(d)))))
        p.start()
        self.addCleanup(p.stop)

    def romfs(self, root, broken=None, extra=()):
        files = {pm.COMMON_ARCHIVE: sarc.write([(pm.OVERLAY_LAYOUT, overlay()), (pm.PAGES_LAYOUT, pages()),
                                                (pm.SYSTEM_LAYOUT, system()), ("Other_00.buil", b"other"),
                                                (pm.HELP_LAYOUT + ".buil", b"caption"),   # (the parts' layouts
                                                (pm.DECO_LAYOUT + ".buil", b"deco"), (pm.TITLE_LAYOUT + ".buil", b"title"), (pm.HEART_LAYOUT + ".buil", b"heart"),
                                                (pm.ROW_LAYOUT + ".buil", b"row")] + list(extra),       # ours add: Common's)
                                               data_align=16)}
        for lang in LANGS:
            page = make_msbt([("Pa_System_00-Pa_Button_00-T_Btn_00", "Save")])
            if lang == broken:
                page = page[:0x30]   # cut short: it cannot be read
            files["Mals/%s.Product.110.sarc.zs" % lang] = sarc.write(
                {pm.OVERLAY_MSG: make_msbt([("SystemMenu", "System")]), pm.PAGES_MSG: page,
                 "Other.msbt": b"x"})
        # a language archive without the pause menu's files is left alone
        files["Mals/XXen.Product.110.sarc.zs"] = sarc.write({"Other.msbt": b"x"})
        for rel, data in files.items():
            path = os.path.join(root, *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
        return files

    def run_build(self, broken=None, strings=ui_pack.STRINGS, extra=()):
        with tempfile.TemporaryDirectory() as root:
            src = os.path.join(root, "romfs")
            self.romfs(src, broken, extra)
            table = _Table({pm.COMMON_ARCHIVE[:-3]: 100000, pm.OVERLAY_LAYOUT: 500, pm.PAGES_LAYOUT: 500,
                            pm.SYSTEM_LAYOUT: 500, **{n: 500 for n, _ in extra if n == party_hud.LAYOUT}})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)
            before = dict(table.sizes)
            written = {}

            def write(out, rel, data):
                written[rel] = data

            try:
                made = pm.build(src, "out", _Plain(), table, write, lambda d, raw, data: data, log=lambda s: None,
                                strings=strings)
            except (pm.PauseMenuError, struct.error, IndexError, ValueError) as e:
                return None, written, table.sizes, before, e
            return made, written, table.sizes, before, None

    def test_the_health_bars_red_layout_is_in_the_archive(self):
        hud = [(party_hud.LAYOUT, test_party_hud.status())] + [
            (n + ".buil", b"x") for n in (party_hud.WHOLE, party_hud.PART, party_hud.LABEL, party_hud.BACK)]
        green = test_party_hud.gauge()
        red = party_hud.RED_BAR + ".buil"
        for gauge, bars in (([(party_hud.BAR + ".buil", green)] * 4, True), ([(party_hud.BAR + ".buil", b"x")], False)):
            _, written, _, _, err = self.run_build(extra=hud + gauge)
            self.assertIsNone(err)
            entries = sarc.read_entries(written[pm.COMMON_ARCHIVE])
            common = dict(entries)
            shows = dict(ui_pack.part_layouts(common[party_hud.LAYOUT]))
            self.assertIn(party_hud.heart(0, 0), shows)
            self.assertEqual(shows.get(party_hud.bar(0)), party_hud.RED_BAR if bars else None)   # (else the hearts alone)
            self.assertEqual([n for n, _ in entries].count(red), 4 if bars else 0)
            self.assertEqual(common[party_hud.BAR + ".buil"], gauge[0][1])   # (Link's own gauge as it was)

    def test_every_file_when_all_can_be_made(self):
        made, written, sizes, before, err = self.run_build()
        self.assertIsNone(err)
        self.assertEqual(set(made), {pm.COMMON_ARCHIVE} | {"Mals/%s.Product.110.sarc.zs" % l for l in LANGS})
        self.assertEqual(set(written), set(made))
        common = dict(sarc.read_entries(written[pm.COMMON_ARCHIVE]))
        self.assertIn("Pa_Category_04", [p.name for p in ui_pack.read_layout(common[pm.OVERLAY_LAYOUT])[0]])
        self.assertNotIn("Pa_Category_07", [p.name for p in ui_pack.read_layout(common[pm.OVERLAY_LAYOUT])[0]])
        # (native-tabs P5b, P5c: the + menu's pages are the game's own, no old page of ours in them)
        self.assertNotIn("Pa_Settings_00", [p.name for p in ui_pack.read_layout(common[pm.PAGES_LAYOUT])[0]])
        self.assertNotIn("Pa_Coop_00", [p.name for p in ui_pack.read_layout(common[pm.PAGES_LAYOUT])[0]])
        self.assertEqual(common[pm.PAGES_LAYOUT], pages())
        self.assertIn(pm.TITLE, [p.name for p in ui_pack.read_layout(common[pm.SYSTEM_LAYOUT])[0]])   # (frame_layout stubbed)
        self.assertIn(pm.SETTINGS_BUTTON, [p.name for p in ui_pack.read_layout(common[pm.SYSTEM_LAYOUT])[0]])
        self.assertNotIn("Pa_Button_06", [p.name for p in ui_pack.read_layout(common[pm.SYSTEM_LAYOUT])[0]])
        self.assertEqual(common["Other_00.buil"], b"other")
        ours = ui_pack.load_strings("USen")
        msgs = sarc.read(written["Mals/USen.Product.110.sarc.zs"])
        self.assertEqual(msbt.read(msgs[pm.OVERLAY_MSG]).text("SystemMenu"), ["System"])   # (as it was)
        self.assertEqual(msbt.read(msgs[pm.OVERLAY_MSG]).text("Pa_Category_04-T_Text_00"), ["Multiplayer"])
        page = msbt.read(msgs[pm.PAGES_MSG])
        self.assertFalse([k for k in ours[pm.PAGES_MSG] if k.startswith("Pa_Settings_00")])
        self.assertEqual(page.text("Pa_System_00-Pa_Button_00-T_Btn_00"), ["Save"])
        self.assertEqual(page.text("Pa_System_00-Pa_Button_05-T_Btn_00"), ["Longshot Settings"])
        # The module's live texts (coop_pause_tab_module.cpp, kLiveSlots / kLivePlaceholder): Coop_Live_00..47 (the
        # rows' and the browser's cells'), each exactly 64 dots, in the built message file (the module refuses any
        # other text or length).
        for i in range(48):
            label = "Coop_Live_%02d" % i
            self.assertEqual(page.text(label), ["." * 64], label)
        # (and the - menu's page's, Coop_Minus_00..20: its five rows and its list's eight lines, a name and a value
        # each, in the strip's own message file: MinusWords, kMinusSlots)
        strip = msbt.read(msgs[pm.OVERLAY_MSG])
        for i in range(21):
            self.assertEqual(strip.text("Coop_Minus_%02d" % i), ["." * 64], i)
        # (and the selected row's help, Coop_Minus_21: 512 dots, MinusWords' kHelpPlaceholder)
        self.assertEqual(strip.text("Coop_Minus_21"), ["." * 512])
        # (row 339b: an empty list's note in the message box, Coop_Minus_22: a list line's 64 bytes)
        self.assertEqual(strip.text("Coop_Minus_22"), ["." * 64])
        # (row 339b: the page's title, Coop_Minus_23: 64 bytes)
        self.assertEqual(strip.text("Coop_Minus_23"), ["." * 64])
        self.assertTrue(all(sizes[k] > before[k] for k in before
                            if k not in (pm.OVERLAY_LAYOUT, pm.PAGES_LAYOUT, pm.SYSTEM_LAYOUT)))
        self.assertTrue(sizes[pm.SYSTEM_LAYOUT] > before[pm.SYSTEM_LAYOUT])

    def test_a_translation_over_english(self):
        with tempfile.TemporaryDirectory() as folder:
            with open(os.path.join(ui_pack.STRINGS, "en.txt"), encoding="utf-8") as f:
                en = f.read()
            with open(os.path.join(folder, "en.txt"), "w", encoding="utf-8") as f:
                f.write(en)
            with open(os.path.join(folder, "fr.txt"), "w", encoding="utf-8") as f:
                f.write("[LayoutMsg/PlusMenu_00.msbt]\nPa_System_00-Pa_Button_05-T_Btn_00 = Options Longshot\n")
            made, written, _, _, err = self.run_build(strings=folder)
            self.assertIsNone(err)
            fr = msbt.read(sarc.read(written["Mals/EUfr.Product.110.sarc.zs"])[pm.PAGES_MSG])
            self.assertEqual(fr.text("Pa_System_00-Pa_Button_05-T_Btn_00"), ["Options Longshot"])
            en_page = msbt.read(sarc.read(written["Mals/EUfr.Product.110.sarc.zs"])[pm.PAGES_MSG])
            self.assertEqual(en_page.text("Coop_Live_00"), ["." * 64])   # English kept

    def test_the_title_rows_then_the_tab_keep_both_label_sets_and_grow_once(self):
        """title_menu.build then pause_menu.build on one made-up romfs with one ui_pack.PackRun (as build.py
        runs them): each language archive has both steps' labels, and its size-table entry grew once from the
        game's original (its size before, plus the file's growth over both steps, plus 0x1000)."""
        with tempfile.TemporaryDirectory() as root:
            src = os.path.join(root, "romfs")
            files = {pm.COMMON_ARCHIVE: sarc.write([(pm.OVERLAY_LAYOUT, overlay()), (pm.PAGES_LAYOUT, pages()),
                                                    (pm.SYSTEM_LAYOUT, system()), (pm.HELP_LAYOUT + ".buil", b"caption"), (pm.DECO_LAYOUT + ".buil", b"deco"), (pm.TITLE_LAYOUT + ".buil", b"title"), (pm.HEART_LAYOUT + ".buil", b"heart"),
                                                    (pm.ROW_LAYOUT + ".buil", b"row")], data_align=16),
                     title_menu.TITLE_ARCHIVE: sarc.write([(title_menu.TITLE_LAYOUT, title_layout())], data_align=16),
                     "RSDB/UIScreen.Product.111.rstbl.byml.zs": __import__("puppet_pack.byml", fromlist=["x"]).dumps(
                         [{"ArchiveCategory": ["Title"], "Name": "Title_00"}])}
            for lang in LANGS:
                files["Mals/%s.Product.110.sarc.zs" % lang] = sarc.write(
                    {pm.OVERLAY_MSG: make_msbt([("SystemMenu", "System")]),
                     pm.PAGES_MSG: make_msbt([("Pa_System_00-Pa_Button_00-T_Btn_00", "Save")]),
                     title_menu.MSG_FILE: make_msbt([("0000", "New Game")])})
            for rel, data in files.items():
                path = os.path.join(src, *rel.split("/"))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "wb") as f:
                    f.write(data)
            table = _Table({pm.COMMON_ARCHIVE[:-3]: 100000, title_menu.TITLE_ARCHIVE[:-3]: 50000,
                           "RSDB/UIScreen.Product.111.rstbl.byml": 7000})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)
            before = dict(table.sizes)
            written = {}
            run = ui_pack.PackRun(src, table)
            same = lambda d, raw, data: data
            title_menu.build(src, "out", _Plain(), table, lambda o, r, data: written.__setitem__(r, data), same,
                             log=lambda s: None, run=run)
            pm.build(src, "out", _Plain(), table, lambda o, r, data: written.__setitem__(r, data), same,
                     log=lambda s: None, run=run)
            for lang in LANGS:
                rel = "Mals/%s.Product.110.sarc.zs" % lang
                msgs = sarc.read(written[rel])
                self.assertEqual(msbt.read(msgs[title_menu.MSG_FILE]).text("0100"), ["Host a game"])   # the title's rows
                for label in pm.BUTTON_LABELS:
                    self.assertEqual(msbt.read(msgs[pm.PAGES_MSG]).text(label), ["Longshot Settings"])
                grown = len(written[rel]) - len(files[rel])
                self.assertEqual(table.sizes[rel[:-3]], before[rel[:-3]] + grown + 0x1000)   # once, from the original
            self.assertEqual(table.sizes[pm.COMMON_ARCHIVE[:-3]],
                             before[pm.COMMON_ARCHIVE[:-3]] + len(written[pm.COMMON_ARCHIVE]) - len(files[pm.COMMON_ARCHIVE])
                             + 0x1000)

    def test_the_last_runs_files_are_not_read(self):
        """The mod's folder holds the last run's files: this step starts from the game's again (a second run made the
        page twice: "the layout has Pa_Settings_00 already", when that page was made)."""
        with tempfile.TemporaryDirectory() as root:
            src, out = os.path.join(root, "romfs"), os.path.join(root, "out")
            self.romfs(src)
            table = _Table({pm.COMMON_ARCHIVE[:-3]: 100000})
            for lang in LANGS:
                table.set("Mals/%s.Product.110.sarc" % lang, 2000)

            def write(o, r, data):
                path = os.path.join(o, *r.split("/"))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "wb") as f:
                    f.write(data)

            for _ in range(2):
                made = pm.build(src, out, _Plain(), table, write, lambda d, raw, data: data, log=lambda s: None)
                self.assertIn(pm.COMMON_ARCHIVE, made)

    def test_nothing_written_when_one_language_fails(self):
        made, written, sizes, before, err = self.run_build(broken="JPja")
        self.assertIsNotNone(err)
        self.assertEqual(written, {})
        self.assertEqual(sizes, before)


class NupFilesTest(unittest.TestCase):
    def test_the_menus_files_newest_language_archives(self):
        """A .nup build extracts the menus' archives too, and each language's newest message archive only."""
        import fnmatch
        from puppet_pack import build

        class FakeNup:
            files = ["UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.blarc.zs", pm.COMMON_ARCHIVE,
                     "Mals/USen.Product.100.sarc.zs", "Mals/USen.Product.110.sarc.zs", "Mals/EUfr.Product.110.sarc.zs",
                     "Mals/JPja.Product.100.sarc.zs", "Pack/ZsDic.pack.zs",
                     "RSDB/UIScreen.Product.111.rstbl.byml.zs"]

            def glob(self, pattern):
                d, _, name = pattern.rpartition("/")
                return sorted(f for f in self.files if f.rpartition("/")[0] == d and fnmatch.fnmatchcase(f.rpartition("/")[2], name))

        self.assertEqual(build.nup_menu_files(FakeNup()), [
            "UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.blarc.zs", pm.COMMON_ARCHIVE,
            "RSDB/UIScreen.Product.111.rstbl.byml.zs",
            "Mals/EUfr.Product.110.sarc.zs", "Mals/JPja.Product.100.sarc.zs", "Mals/USen.Product.110.sarc.zs"])


if __name__ == "__main__":
    unittest.main()
