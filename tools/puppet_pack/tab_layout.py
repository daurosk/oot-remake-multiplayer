"""The native tabs' frame (design-native-tabs-redesign, phase 1): every rect of our - menu page in ONE table, in the
layout's units (3840 x 2160, y up, each rect by its centre). pause_menu.frame_layout puts the panes at these places
under one parent pane (PANEL_PANE, a null pane at the root's (0, 0), scale 1, stored shown); the co-op module reads the
same numbers from hookshot/src/coop_tab_layout_table.h, which this file writes (python -m puppet_pack.tab_layout
--write; test_tab_layout compares it). Nothing inside the panel is placed at run time.

    PANEL  the card (the System page's paper picture P_BG_00 at its native 2560 x 1360)
    SLOTS  7 rows (Pa_List_00..06), 1920 x 126, 172 apart: 0.14.0's row places
    FOOT   slot 7's rect, used instead of a 7th row when a page is paged (ZL / ZR + count) or typed (the typed text)
    NOTE   the note box over slots 1-2 (rows then start at slot 3)
    LIST7  Pa_List_07: Longshot Settings' eighth row only, below PANEL (0.14.0's place)
"""
import os
import sys
from typing import NamedTuple


class Rect(NamedTuple):
    x: float
    y: float
    w: float
    h: float

    @property
    def top(self):
        return self.y + self.h / 2.0

    @property
    def bottom(self):
        return self.y - self.h / 2.0

    @property
    def left(self):
        return self.x - self.w / 2.0

    @property
    def right(self):
        return self.x + self.w / 2.0

    def inside(self, other):
        return (self.left >= other.left and self.right <= other.right and self.bottom >= other.bottom
                and self.top <= other.top)


PANEL_PANE = "N_CoopPanel_00"
CARD_PANE = "P_CoopCard_00"
NOTE_PANE = "Pa_CoopNote_00"
FOOT_LINE_PANE = "Pa_CoopDeco_00"
KEY_PANES = ("Pa_CoopPageL_00", "Pa_CoopPageR_00")
ROW_PANE = "Pa_List_%02d"

ROW_X = 540.0                      # (the centre of the System page's controller picture's half)
ROW_TOP = 420.0                    # (the first row's centre: the Options screen's)
ROW_STEP = -172.0                  # (the game's Options step)
ROW_SIZE = (1920.0, 126.0)         # (PaOptionBtnLevel_00's N_BtnWidth_00)
SLOTS_N = 7                        # (the rows a page shows; the 7th is FOOT on a paged or typed page)
ROWS = 8                           # (rows made: SLOTS_N + Longshot Settings' eighth)

PANEL = Rect(ROW_X, -96.0, 2560.0, 1360.0)   # (P_BG_00 / P_Base_00: 2560 x 1360, PaSystemController_00)
SLOTS = tuple(Rect(ROW_X, ROW_TOP + ROW_STEP * i, *ROW_SIZE) for i in range(SLOTS_N))
FOOT = SLOTS[-1]
LIST7 = Rect(ROW_X, ROW_TOP + ROW_STEP * SLOTS_N, *ROW_SIZE)
NOTE = Rect(ROW_X, (SLOTS[0].top + SLOTS[1].bottom) / 2.0, ROW_SIZE[0], SLOTS[0].top - SLOTS[1].bottom)
NOTE_SIZE = (2200.0, 360.0)        # (PaMenuMessage_00's P_MessageBase_00: the part scaled to fit NOTE)
NOTE_SCALE = min(NOTE.w / NOTE_SIZE[0], NOTE.h / NOTE_SIZE[1])

# The foot line: the game's list separator (PaSlideListSeparator_00) between SLOT 6 and FOOT.
FOOT_LINE_Y = (SLOTS[5].y + FOOT.y) / 2.0
FOOT_LINE_SIZE = (1920.0, 118.0)   # (SystemOption_00's Pa_Separator_00)
FOOT_LINE_MARK = (342.0, 120.0)    # (its tallest pane, P_DecoMark_00)
FOOT_LINE_SCALE = 0.36             # (the mark 43 high in the 46 between two rows)
FOOT_LINE = Rect(ROW_X, FOOT_LINE_Y, FOOT_LINE_SIZE[0], FOOT_LINE_MARK[1] * FOOT_LINE_SCALE)

# The paging keys: own parts of the game's PaControllerKeyL_00 / R_00 (their icon T_IconL_00 / T_IconR_00 213.28 inward
# of the part's origin and 8 up; their label T_GuideL_00 / T_GuideR_00 the module hides). Each icon (108 x 80) inside
# FOOT's end.
KEY_ICON_SIZE = (108.0, 80.0)
KEY_ICON_OFF = (213.28, 8.0)       # (PaControllerKeyL_00's T_IconL_00; R's mirrored: test_coop_menu reads the real one)
KEY_ICONS = (Rect(FOOT.left + KEY_ICON_SIZE[0] / 2.0, FOOT.y, *KEY_ICON_SIZE),
             Rect(FOOT.right - KEY_ICON_SIZE[0] / 2.0, FOOT.y, *KEY_ICON_SIZE))
KEY_PARTS = ((KEY_ICONS[0].x - KEY_ICON_OFF[0], FOOT.y - KEY_ICON_OFF[1]),
             (KEY_ICONS[1].x + KEY_ICON_OFF[0], FOOT.y - KEY_ICON_OFF[1]))
KEY_PART_SIZE = (200.0, 200.0)     # (the System page's Pa_BtnZL_00)

# The left column: the System page's own five buttons (PaSystemMenu_00, read only), our title over them and the help
# under them (0.14.0's values, unchanged).
BUTTON_X = -1330.0
BUTTON_YS = (338.0, 150.0, -140.0, -328.0, -516.0)
BUTTON_SIZE = (720.0, 180.0)
BUTTONS = tuple(Rect(BUTTON_X, y, *BUTTON_SIZE) for y in BUTTON_YS)
COLUMN_TOP = 711.0                 # (the column panel's top: the strip's header band's bottom edge)
COLUMN = Rect(BUTTON_X, 0.0, 1080.0, 0.0)   # (only its x span is used: -1870 .. -790)
TITLE_TOP = 870.0
TITLE_Y = (TITLE_TOP + SLOTS[0].top) / 2.0   # (676.5)
HELP_BELOW = 150.0                 # (the last button's centre to the help's first line)
HELP_LINE = 85.5
HELP_LINES = 4
HELP_SIZE = (1120.0, HELP_LINES * HELP_LINE)
HELP = Rect(BUTTON_X, BUTTON_YS[-1] - HELP_BELOW - HELP_SIZE[1] / 2.0, *HELP_SIZE)
SCREEN = Rect(0.0, 0.0, 3840.0, 2160.0)
MIN_MARGIN = (200.0, 100.0)        # (x, y: the paper's burnt edge)


def check():
    """Raises AssertionError when the table breaks one of the frame's rules."""
    top, bottom = PANEL.top - SLOTS[0].top, FOOT.bottom - PANEL.bottom
    left, right = SLOTS[0].left - PANEL.left, PANEL.right - SLOTS[0].right
    assert abs(top - bottom) < 0.01 and top >= MIN_MARGIN[1], (top, bottom)
    assert abs(left - right) < 0.01 and left >= MIN_MARGIN[0], (left, right)
    for i, s in enumerate(SLOTS):
        assert (s.x, s.y) == (540.0, 420.0 - 172.0 * i), (i, s)
        assert s.inside(PANEL), (i, s)
    assert FOOT == SLOTS[-1]
    assert PANEL.top < COLUMN_TOP, PANEL
    assert PANEL.left > COLUMN.x + COLUMN.w / 2.0, "the card over the buttons' column"
    assert PANEL.inside(SCREEN)
    for r in (NOTE, FOOT_LINE) + KEY_ICONS:
        assert r.inside(PANEL), r
    assert NOTE.top <= SLOTS[0].top and NOTE.bottom >= SLOTS[1].bottom
    assert FOOT_LINE.top < SLOTS[5].bottom and FOOT_LINE.bottom > FOOT.top, FOOT_LINE
    assert KEY_ICONS[0].right < KEY_ICONS[1].left
    assert LIST7.top < PANEL.bottom + 60.0 and (LIST7.x, LIST7.y) == (540.0, -784.0), LIST7
    assert HELP.bottom > SCREEN.bottom + 40.0, HELP
    assert NOTE_SIZE[1] * NOTE_SCALE <= NOTE.h + 0.01 and NOTE_SIZE[0] * NOTE_SCALE <= NOTE.w + 0.01


check()

HEADER = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                      "hookshot", "src", "coop_tab_layout_table.h")


def _f(v):
    s = repr(float(v))
    return s + "f" if "e" not in s else s.replace("e", "e") + "f"


def _rect(r):
    return "Rect{%s, %s, %s, %s}" % tuple(_f(v) for v in r)


def header_text():
    """The C++ header with this table (coop_tab_layout_table.h)."""
    out = ["// GENERATED by tools/puppet_pack/tab_layout.py (python -m puppet_pack.tab_layout --write): do not edit.",
           "// The native tabs' frame: every rect of our - menu page, layout units (3840 x 2160, y up, centre-based).",
           "#pragma once", "", "#include <array>", "", "namespace CoopTabLayout {", "",
           "struct Rect {", "    float x, y, w, h;",
           "    constexpr float Top() const { return y + h / 2.0f; }",
           "    constexpr float Bottom() const { return y - h / 2.0f; }",
           "    constexpr float Left() const { return x - w / 2.0f; }",
           "    constexpr float Right() const { return x + w / 2.0f; }",
           "    constexpr bool Contains(float px, float py) const {",
           "        return px >= Left() && px <= Right() && py >= Bottom() && py <= Top();", "    }", "};", "",
           'inline constexpr const char* kPanelPane = "%s";' % PANEL_PANE,
           'inline constexpr const char* kCardPane = "%s";' % CARD_PANE,
           'inline constexpr const char* kNotePane = "%s";' % NOTE_PANE,
           'inline constexpr const char* kFootLinePane = "%s";' % FOOT_LINE_PANE,
           'inline constexpr std::array<const char*, 2> kKeyPanes{"%s", "%s"};' % KEY_PANES,
           "inline constexpr int kSlots = %d;" % SLOTS_N,
           "inline constexpr int kRows = %d;" % ROWS,
           "inline constexpr Rect kPanel = %s;" % _rect(PANEL),
           "inline constexpr std::array<Rect, kSlots> kSlotRects{{%s}};" % ", ".join(_rect(s) for s in SLOTS),
           "inline constexpr Rect kFoot = %s;" % _rect(FOOT),
           "inline constexpr Rect kFootLine = %s;" % _rect(FOOT_LINE),
           "inline constexpr Rect kNote = %s;" % _rect(NOTE),
           "inline constexpr Rect kList7 = %s;" % _rect(LIST7),
           "inline constexpr std::array<Rect, 2> kKeyIcons{{%s}};" % ", ".join(_rect(r) for r in KEY_ICONS),
           "inline constexpr std::array<Rect, 5> kButtons{{%s}};" % ", ".join(_rect(r) for r in BUTTONS),
           "inline constexpr Rect kHelp = %s;" % _rect(HELP),
           "inline constexpr float kTitleY = %s;" % _f(TITLE_Y),
           "inline constexpr float kColumnTop = %s;" % _f(COLUMN_TOP),
           "inline constexpr float kMinMarginX = %s, kMinMarginY = %s;" % (_f(MIN_MARGIN[0]), _f(MIN_MARGIN[1])),
           "", "}  // namespace CoopTabLayout", ""]
    return "\n".join(out)


def main(argv):
    if argv[1:] == ["--write"]:
        with open(HEADER, "w", newline="\n") as f:
            f.write(header_text())
        print("tab_layout: wrote %s" % HEADER)
        return 0
    if argv[1:] == ["--check"]:
        with open(HEADER, newline="") as f:
            same = f.read() == header_text()
        print("tab_layout: %s is %s" % (HEADER, "current" if same else "STALE (run --write)"))
        return 0 if same else 1
    print("usage: python -m puppet_pack.tab_layout --write | --check")
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
