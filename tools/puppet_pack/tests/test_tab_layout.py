"""Tests for the native tabs' frame (design-native-tabs-redesign P1): tab_layout.py's table, the C++ header it writes,
and pause_menu.frame_layout on the game's own files (COOP_TEST_ROMFS: the game's romfs, read only).

    COOP_TEST_ROMFS=<romfs> python tools/puppet_pack/tests/test_tab_layout.py
"""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import merge_tables as mt, pause_menu as pm, sarc, tab_layout as tl, ui_pack  # noqa: E402

GAME = os.environ.get("COOP_TEST_ROMFS", "")


class TableTest(unittest.TestCase):
    def test_the_designs_numbers(self):
        self.assertEqual(tl.PANEL, tl.Rect(540.0, -96.0, 2560.0, 1360.0))
        self.assertEqual([s.y for s in tl.SLOTS], [420.0, 248.0, 76.0, -96.0, -268.0, -440.0, -612.0])
        self.assertEqual((tl.PANEL.top, tl.PANEL.bottom, tl.PANEL.left, tl.PANEL.right), (584.0, -776.0, -740.0, 1820.0))
        self.assertEqual(tl.FOOT, tl.SLOTS[6])
        self.assertEqual(tl.NOTE, tl.Rect(540.0, 334.0, 1920.0, 298.0))
        self.assertEqual((tl.FOOT_LINE.x, tl.FOOT_LINE.y), (540.0, -526.0))
        self.assertEqual((tl.LIST7.x, tl.LIST7.y), (540.0, -784.0))
        self.assertEqual(tl.TITLE_Y, 676.5)

    def test_margins_even_and_clear_of_the_burnt_edge(self):
        top, bottom = tl.PANEL.top - tl.SLOTS[0].top, tl.FOOT.bottom - tl.PANEL.bottom
        left, right = tl.SLOTS[0].left - tl.PANEL.left, tl.PANEL.right - tl.SLOTS[0].right
        self.assertEqual((top, bottom, left, right), (101.0, 101.0, 320.0, 320.0))
        for r in tl.SLOTS + (tl.NOTE, tl.FOOT_LINE) + tl.KEY_ICONS:
            self.assertGreaterEqual(r.left - tl.PANEL.left, tl.MIN_MARGIN[0], r)
            self.assertGreaterEqual(tl.PANEL.right - r.right, tl.MIN_MARGIN[0], r)
            self.assertGreaterEqual(tl.PANEL.top - r.top, tl.MIN_MARGIN[1], r)
            self.assertGreaterEqual(r.bottom - tl.PANEL.bottom, tl.MIN_MARGIN[1], r)
        self.assertLess(tl.PANEL.top, tl.COLUMN_TOP)
        self.assertGreater(tl.PANEL.left, tl.BUTTON_X + 540.0)   # (clear of the column, -1870 .. -790)
        tl.check()

    def test_the_header_is_current(self):
        with open(tl.HEADER, newline="") as f:
            self.assertEqual(f.read(), tl.header_text(), "run: python -m puppet_pack.tab_layout --write")


@unittest.skipUnless(GAME and os.path.isdir(GAME), "COOP_TEST_ROMFS: the game's romfs (read only), for the real files")
class FrameTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from puppet_pack import zs
        dicts = zs.Dicts.from_romfs(GAME)
        with open(os.path.join(GAME, pm.COMMON_ARCHIVE), "rb") as f:
            cls.common = dict(sarc.read_entries(dicts.decompress(f.read())))
        cls.game = cls.common[pm.SYSTEM_LAYOUT]
        cls.pages = cls.common[pm.PAGES_LAYOUT]
        cls.controller = cls.common[pm.CARD_LAYOUT]

    def read(self, d):
        """{name: (parent name, (x, y), (w, h), (sx, sy), shown)} of every pane, and the part layouts."""
        panes, _ = ui_pack.read_layout(d)
        out = {}
        for p in panes:
            sx, sy, _, x, y = struct.unpack_from("<5f", d, p.record + 0x10)
            w, h = struct.unpack_from("<ff", d, p.record + 0x2c)
            par = struct.unpack_from("<I", d, p.record + 0x28)[0]
            shown = bool(struct.unpack_from("<I", d, p.record + 0x38)[0] & 1)
            out[p.name] = (panes[par].name if par < len(panes) else None, (x, y), (w, h), (sx, sy), shown)
        self.assertEqual(len(out), len(panes), "a pane name twice")
        return out, dict(ui_pack.part_layouts(d))

    def check_frame(self, before, after):
        old, _ = self.read(before)
        new, parts = self.read(after)
        panel = new[pm.PANEL]
        self.assertEqual(panel, ("RootPane", (0.0, 0.0), panel[2], (1.0, 1.0), True))
        places = list(tl.SLOTS) + [tl.LIST7]
        for i in range(pm.ROWS):
            name = pm.ROW % i
            r = places[i]
            self.assertEqual(new[name], (pm.PANEL, (r.x, r.y), (r.w, r.h), (1.0, 1.0), False), name)
            self.assertEqual(parts[name], pm.ROW_LAYOUT)
        c = tl.PANEL
        self.assertEqual(new[pm.CARD], (pm.PANEL, (c.x, c.y), (c.w, c.h), (1.0, 1.0), False))
        self.assertEqual(new[pm.DECO][:2], (pm.PANEL, (tl.FOOT_LINE.x, tl.FOOT_LINE.y)))
        self.assertEqual(new[pm.NOTE][:2], (pm.PANEL, (tl.NOTE.x, tl.NOTE.y)))
        self.assertEqual(parts[pm.NOTE], pm.NOTE_LAYOUT)
        for name, lay, place in zip(pm.PAGE_KEYS, pm.PAGE_KEY_LAYOUTS, tl.KEY_PARTS):
            self.assertEqual(new[name][0], pm.PANEL)
            self.assertAlmostEqual(new[name][1][0], place[0], places=2)
            self.assertAlmostEqual(new[name][1][1], place[1], places=2)
            self.assertEqual(parts[name], lay)
        # every pane the input had is where it was, as it was; every pane of ours is stored hidden but the panel
        for name, v in old.items():
            self.assertEqual(new[name], v, name)
        for name in set(new) - set(old):
            self.assertEqual(new[name][4], name == pm.PANEL, name)
        with self.assertRaises(pm.PauseMenuError):   # (never doubled)
            pm.frame_layout(after, self.pages, self.controller)

    def test_the_frame_on_the_games_system_layout(self):
        self.check_frame(self.game, pm.frame_layout(self.game, self.pages, self.controller))

    def test_the_frame_on_a_changed_copy_keeps_his_panes(self):
        d = ui_pack.move_panes(self.game, {"Pa_Button_02": (12.0, -8.0)})
        d = ui_pack.clone_parts(d, [ui_pack.Copy("Pa_Button_03", "Pa_Button_99", (0.0, -400.0))], new_id=pm._new_id)
        self.check_frame(d, pm.frame_layout(d, self.pages, self.controller))

    def test_the_merge_builds_the_same_frame_from_the_winners_files(self):
        theirs = {pm.SYSTEM_LAYOUT: [self.game], pm.PAGES_LAYOUT: [self.pages], pm.CARD_LAYOUT: [self.controller]}
        out = mt.pack_edit(pm.COMMON_ARCHIVE, pm.SYSTEM_LAYOUT, theirs)
        self.assertEqual(out, [pm.frame_layout(self.game, self.pages, self.controller)])
        with self.assertRaises(ui_pack.UiPackError):   # (no controller picture in the winner's archive: refused)
            mt.pack_edit(pm.COMMON_ARCHIVE, pm.SYSTEM_LAYOUT, {pm.SYSTEM_LAYOUT: [self.game],
                                                               pm.PAGES_LAYOUT: [self.pages]})

    def test_charsel_system_layout_is_the_games(self):
        # Character Select ships PaSystemMenu_00 byte-identical to the game's (review-fix-owner8-tab-align-2); a copy
        # given in COOP_TEST_CHARSEL_SYSTEM (its PaSystemMenu_00.buil) is checked, and framed if it ever differs
        path = os.environ.get("COOP_TEST_CHARSEL_SYSTEM", "")
        if not path:
            self.skipTest("COOP_TEST_CHARSEL_SYSTEM: Character Select's PaSystemMenu_00.buil")
        with open(path, "rb") as f:
            theirs = f.read()
        if theirs != self.game:
            self.check_frame(theirs, pm.frame_layout(theirs, self.pages, self.controller))

    def test_not_proven_1_the_rows_arrows_are_two_panes(self):
        new, _ = self.read(self.common[pm.ROW_LAYOUT + ".buil"])
        self.assertEqual(new["Pa_ArrowL_00"][0], "N_Content_00")
        self.assertEqual(new["Pa_ArrowR_00"][0], "N_Content_00")
        for n in ("T_Option_00", "T_Text_00", "W_Base_01", "W_Base_03"):
            self.assertIn(n, new)
        # (#363 step 7: the value's words live in the box, so CoopTabLayout::LookOf shows the box with every value)
        self.assertEqual(new["T_Text_00"][0], "W_Base_01")

    def test_not_proven_2_the_footer_is_below_the_panel(self):
        strip = self.common[pm.OVERLAY_LAYOUT]
        ox, oy = ui_pack.frame_offset(strip, pm.GUIDE_PARENT, "RootPane")
        y = self.read(strip)[0][pm.GUIDE_PARENT][1][1] + oy
        self.assertLess(y, tl.PANEL.bottom)

    def test_the_parts_sizes_are_the_games(self):
        key, _ = self.read(self.common["PaControllerKeyL_00.buil"])
        self.assertAlmostEqual(key["T_IconL_00"][1][0], tl.KEY_ICON_OFF[0], places=1)
        self.assertEqual(key["T_IconL_00"][1][1], tl.KEY_ICON_OFF[1])
        self.assertEqual(key["T_IconL_00"][2], tl.KEY_ICON_SIZE)
        key, _ = self.read(self.common["PaControllerKeyR_00.buil"])
        self.assertAlmostEqual(key["T_IconR_00"][1][0], -tl.KEY_ICON_OFF[0], places=1)
        msg, _ = self.read(self.common[pm.NOTE_LAYOUT + ".buil"])
        self.assertEqual(msg["P_MessageBase_00"][2], tl.NOTE_SIZE)
        card, _ = self.read(self.controller)
        self.assertEqual(card[pm.CARD_SOURCE][2], (tl.PANEL.w, tl.PANEL.h))


if __name__ == "__main__":
    unittest.main()
