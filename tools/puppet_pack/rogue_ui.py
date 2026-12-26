"""Trial of Courage's pick screen, CoopRoguePick_00 (reports/design-rogue-levelup.md section 2, phase P0): the pick of
3 offers in the look of the game's own item choice, built from the player's own files at pack time. Nothing of the game
is in this file. It takes form_swap_ui's helpers (the same layout, list and slot reads) and never changes them.

What the pack makes (all or nothing: any file not as expected is a RogueUiError and the screen is left out; the module
then finds no CoopRoguePick_00 and the dev trigger says so):
  UI/Layout2Archive/Common: CoopRoguePick_00.buil, ShortCut_01 under our name with
      - the sort window and the Sort guide (A_Guide_00) stored hidden, as CoopFormSwap_00;
      - SLOTS slot parts Pa_RogueSlot_00.. of the game's PaItemBtn_00 in a row, the middle one under the list's fixed
        cursor (form_swap_ui.slot_places' rule for SLOTS slots: one cursor frame apart, at N_SlideList_00's height);
      - two lines of the game's text PaEnemyLocation_00 (T_Text_00, T_Text_01), placed from the files' own sizes:
        Pa_RogueLine_0 (the heading) in the hidden Sort guide's place above the slots, Pa_RogueLine_1 (the timer)
        under the list, centred in the gap between the name under the cursor (the list's T_Text_00) and the Select
        guide (A_Guide_01); refused when a line does not fit that gap. Each line's size is PaEnemyLocation_00's own
        T_Text_00 size. (The design asked for both lines under the list; in the 1.1.1 files that gap is 126 high, one
        76-high line: the second goes where the hidden Sort guide was.)
      Every copy is a part of the screen's root (ui_pack.clone_parts), so nothing the layout had moves.
  UI/LayoutArchiveCategory: CoopRoguePick_00 under Common (name order).
  RSDB/UIScreen: its row (section 2 row keys): ArchiveCategory [Common], Class UISimpleInfoScreen, Name =
      BodyLayoutFile, DrawUnitId from ShortCut_00, SortKey ShortCut_00's - 2 (CoopFormSwap_00 holds - 1; refused when
      the gap to ShortCutBG_00 is under 3), and NO LifetimeGroup, HeapInitialSize, IsEnableControl, IsPauseLower or
      IsAllocTextureDataOnInitialize: the game never makes it by itself (25 of its 62 rows have no LifetimeGroup); the
      module makes it for a pick through the game's own make and unloads it after (hookshot/src/coop_rogue_screens.h),
      so with the mode off it takes no byte of the screens' heap.
  Mals/*: LayoutMsg/CoopRoguePick_00.msbt, a copy of ShortCut_01.msbt in each language with the Select guide's letter
      the A button's (form_swap_ui.make_messages: A picks); the game's own words, no new text.
Every file already in the Common archive stays byte for byte (we add files, edit none: the layout-insert rule).

Phase P2 adds two more screens the same way (each all or nothing: one that cannot be made is left out and logged, the
others are still made; the module then finds none of it and says so):
  CoopRogueHud_00: the mini-game timer's layout MiniGameTimer_00 (frame W_Base_01 and the time T_NumLoop_00 in the
      game's Number font) with HUD_LINES copies of its own "New Record!" text pane T_Good_00 (font NormalBgWhite) under
      the frame, one under the other (wave, level, my picks); the record badge N_IsNewRecords_00 and the frame's flash
      and effect pictures (P_Flash_00, P_Eff_00, drawn only by its animations) stored hidden. The layout has no part to
      copy a line part from, so the lines are copies of the layout's own text pane (snail_uiedit's clone, the one
      pause_menu.add_column ships). Row: SortKey (and DrawUnitId when it has one) from the game's Timer_00 row.
      LayoutMsg/CoopRogueHud_00.msbt = MiniGameTimer_00.msbt with a label per line, each with that language's own
      T_Good_00 text (shown only until the module's first write; no new words).
  CoopRogueResult_00: the Game Over card GameOver_00: the title T_GameOver_00 ("Game Over", drawn through its capture
      C_Capture_00 -> P_Capture_00, both kept), the line T_Text_00 widened to RESULT_TEXT_WIDTH, RESULT_LINES copies of
      T_Text_00 in the room the two buttons leave between the title and T_Text_00 (RESULT_ORDER); both buttons, the
      screenshot capture behind (C_CaptureBG_00 / P_CaptureBG_00) and the blur layers stored hidden. Row: SortKey from
      the game's UIGameOverScreen row. LayoutMsg/CoopRogueResult_00.msbt = GameOver_00.msbt as it is.
  P5 (the party level bar): CoopRogueHud_00 also gets HUD_BAR, a part of the game's magic gauge PaMpGauge_00, at
      the second line's place (bar_place: between the first line and the icon row), its gauge body (HUD_BAR_BODY, drawn right of the part's origin) centred on the frame, of the HUD's own
      magic gauge's size; its pane record is PlayerStatus_00's
      Pa_MpGauge_00 (a part with no override or property lists) under our name, STORED HIDDEN: the module shows it only
      once it found the gauge's fill animation FunctionalAnimGaugeRatio in it (coop_rogue_hud.h Bar), so without that
      the HUD looks as P2 made it (the design's fallback: the numbers only). No PlayerStatus_00 / PaMpGauge_00 or a
      template not as expected: the HUD is made without the bar (logged), never left out for it.
  design-trial-hud-icons-0152 Phase 1 (my picks as the game's HUD item buttons): CoopRogueHud_00 also gets up to
      HUD_ICON_MAX copies of PlayerStatus_00's Pa_SelectItem_00 (the game's HUD item button, a PaItemBtn_00 part with
      its picture Pa_ReplaceIcon_00 and count digits T_ItemNum_00) under our names HUD_ICON, STORED HIDDEN (the module
      shows the used ones, coop_rogue_hud.h Icons), in one row as wide as the level bar, each no
      higher than the timer's frame (icon_row; the pack log says "hud icons: N slots of WxH"); the picks line T_RogueHud_02 moves
      to the row's right end (HUD_MORE_WIDTH wide) and shows only "+k". All or nothing for
      the buttons: any trouble and the HUD is made as before (the names line), logged.
      The manifest's "hud_icons" says how many (0: none).
  Both rows have the pick row's keys: Common, UISimpleInfoScreen, Name = BodyLayoutFile, NO LifetimeGroup (made by the
  module for a run, coop_rogue_screens.h).
"""
import copy
import math
import struct

from . import form_swap_ui as fs
from . import ui_pack

SCREEN = "CoopRoguePick_00"            # hookshot/src/coop_rogue_pick_ui.h kScreen
SLOT_NAME = "Pa_RogueSlot_%02d"        # hookshot/src/coop_rogue_pick_ui.h SlotPath
SLOTS = 3                              # CoopRoguePick::kSlots
LINE_NAME = "Pa_RogueLine_%d"          # hookshot/src/coop_rogue_pick_ui.h LinePath
LINE = "PaEnemyLocation_00"            # a line of the game's text (party_hud.LABEL)
LINE_TEXT = "T_Text_00"                # its text pane, whose size a line takes
NAME = "T_Text_00"                     # the list's name under the cursor (PaShortCutSlideList_00)
SELECT_GUIDE = "A_Guide_01"            # the Select guide under the list
SORT_GUIDE = "A_Guide_00"              # the Sort guide, stored hidden: its place takes the heading
SORT_BELOW_FORM_SWAP = 2               # SortKey = ShortCut_00's - 2 (CoopFormSwap_00 holds - 1)
MIN_GAP = 3                            # to ShortCutBG_00
ROW_KEYS_FROM_SOURCE = ("DrawUnitId",)
NEVER_KEYS = ("LifetimeGroup", "HeapInitialSize", "IsEnableControl", "IsPauseLower", "IsAllocTextureDataOnInitialize")

# ---- P2: the run HUD and the result card ----
HUD = "CoopRogueHud_00"                # hookshot/src/coop_rogue_hud.h kScreen
HUD_SOURCE = "MiniGameTimer_00"
HUD_ROW = "Timer_00"                   # its UIScreen row (UITimerScreen)
HUD_ROW_CLASS = "UITimerScreen"
HUD_TIME = "T_NumLoop_00"              # the time (coop_rogue_hud.h kTimePath)
HUD_FRAME = "W_Base_01"                # the frame the lines go under
HUD_LINE_SOURCE = "T_Good_00"          # the text pane the lines are copies of
HUD_LINE = "T_RogueHud_%02d"           # coop_rogue_hud.h LinePath
HUD_LINES = 3                          # CoopRogueHud::kLines
HUD_LINE_SIZE = (1600.0, 60.0)         # each line's box at the source's own font size (44)
HUD_LINE_GAP = 4.0
# The lines' colour: the game's light text (most of its text panes; with this same font style on PaActorInfo_00's
# T_Exclusive_00). T_Good_00's own is near black, made for the white plate behind "New Record!", which is hidden here:
# dark letters on the scene (fix-trial-images-0152).
HUD_LINE_LIGHT = (1.0, 0.99, 0.78, 1.0)
HUD_HIDE = ("N_IsNewRecords_00", "P_Flash_00", "P_Eff_00")
HUD_BAR = "Pa_RogueBar_00"             # P5: the level bar (coop_rogue_hud.h kBarPane)
HUD_BAR_LAYOUT = "PaMpGauge_00"        # the game's magic gauge part
HUD_BAR_HOST = "PlayerStatus_00"       # the HUD layout whose Pa_MpGauge_00 is the bar's pane record
HUD_BAR_TEMPLATE = "Pa_MpGauge_00"
HUD_LINE_FONT = 44.0                   # T_Good_00's own font size: the height of a line's letters
HUD_BAR_BODY = "W_GaugeSh_00"          # PaMpGauge_00's frame: the gauge's widest body piece (centred on the HUD)
HUD_BAR_SEEN = "P_GaugeBase_00"        # ... its bar as seen (768 wide in 1.1.1, the same middle): the icon row's width
HUD_ICON = "Pa_RogueIcon_%02d"          # Phase 1 icons (coop_rogue_hud.h IconPath)
HUD_ICON_TEMPLATE = "Pa_SelectItem_00"  # PlayerStatus_00's HUD item button: the record the copies are made from
HUD_ICON_LAYOUT = "PaItemBtn_00"        # the game's item button part
HUD_ICON_MAX = 10                       # CoopRogueHud::kMaxIcons
HUD_ICON_GAP = 8.0
HUD_ICON_TILE = 298.0                   # the button's tile as seen, of its 380 (the picture: 1.1.1's textures)
# How far the row's top stands over the picks line's box: the tiles then lie between the level line's letters (down to
# y 720) and the dark strip of the game's banner (SimpleInfo_00's P_Capture_00, from y 615), which comes on every wave
# and covered the row's lower edge with the level digits.
HUD_ICON_RISE = 18.0
HUD_MORE_WIDTH = 120.0                  # the "+k" line's box at the row's right end
HUD_ICONS_LEFT = "hud icons"            # make()'s left key for the buttons
PART_TYPE = 6                          # a part pane's kind (snail_uiedit.TYPE_DICT: its records in dict 0xC0)
RESULT = "CoopRogueResult_00"          # hookshot/src/coop_rogue_result.h kScreen
RESULT_SOURCE = "GameOver_00"
RESULT_ROW_CLASS = "UIGameOverScreen"
RESULT_TEXT = "T_Text_00"              # the run's numbers (coop_rogue_result.h kTextPath)
RESULT_TITLE = "P_Capture_00"          # where the title shows (its lower edge: the lines' top)
RESULT_LINE = "T_RogueResult_%02d"     # coop_rogue_result.h LinePath
RESULT_LINES = 6                       # CoopRogueResult::kLines
RESULT_ORDER = (0, 1, 2, 3, 5, 4)      # from the top (CoopRogueResult::Panes): 4 players, the feats' line, the buttons' line
RESULT_TEXT_WIDTH = 2600.0
RESULT_HIDE = ("Pa_Button_00", "Pa_Button_01", "C_CaptureBG_00", "P_CaptureBG_00", "C_CaptureBlur_00",
               "C_CaptureBlur_01", "N_TextBack_00", "P_CaptureBlur_01", "P_CaptureBlur_Effect_01")
_EDITOR_ERRORS = (KeyError, IndexError, ValueError, AssertionError, TypeError, struct.error)


class RogueUiError(ValueError):
    pass


def _err(e):
    return RogueUiError(str(e))


def slot_places(screen, slide, slot):
    """[(x, y)] of the SLOTS slots: form_swap_ui.slot_places' 7 places (its checks: the needed panes, the arrows
    marking the cursor frame, the row inside the list's edges), the SLOTS middle ones (the middle under the cursor)."""
    try:
        places = fs.slot_places(screen, slide, slot)
    except fs.FormSwapError as e:
        raise _err(e) from e
    mid = len(places) // 2
    return places[mid - SLOTS // 2:mid - SLOTS // 2 + SLOTS]


def line_size(line):
    """(w, h) of PaEnemyLocation_00's own text pane."""
    try:
        _, _, w, h = fs.pane(line, LINE_TEXT, LINE)
    except fs.FormSwapError as e:
        raise _err(e) from e
    if not (w > 0 and h > 0):
        raise RogueUiError("%s's %s has no size" % (LINE, LINE_TEXT))
    return w, h


def line_places(screen, slide, line):
    """[(x, y)] of the two lines in the screen layout's root frame (see the notes)."""
    try:
        _, h = line_size(line)
        lx, ly = fs.origin(screen, fs.LIST_PART, fs.SOURCE)
        nx, ny = fs.origin(slide, NAME, fs.LIST)
        _, _, _, nh = fs.pane(slide, NAME, fs.LIST)
        gx, gy = fs.origin(screen, SELECT_GUIDE, fs.SOURCE)
        _, _, _, gh = fs.pane(screen, SELECT_GUIDE, fs.SOURCE)
        sx, sy = fs.origin(screen, SORT_GUIDE, fs.SOURCE)
    except fs.FormSwapError as e:
        raise _err(e) from e
    top = ly + ny - nh / 2          # the name's lower edge
    bottom = gy + gh / 2            # the Select guide's upper edge
    if top - bottom < h:
        raise RogueUiError("no room for a %.0f-high line between the name (%.1f) and the Select guide (%.1f)" %
                           (h, top, bottom))
    return [(sx, sy), (lx + nx, (top + bottom) / 2)]


def make_layout(screen, slide, slot, holder, line):
    """CoopRoguePick_00.buil from the item choice's layout (see the notes)."""
    try:
        if fs.coop_menu.layout_name(screen) != fs.SOURCE:
            raise RogueUiError("the layout is not %s" % fs.SOURCE)
        places = slot_places(screen, slide, slot)
        size = fs.slot_size(holder)
        lines = line_places(screen, slide, line)
        lsize = line_size(line)
        tx, ty, _, _ = fs.pane(screen, fs.SLOT_SOURCE, fs.SOURCE)
        copies = [ui_pack.Copy(fs.SLOT_SOURCE, SLOT_NAME % i, move=(x - tx, y - ty), parent="RootPane",
                               part_layout=fs.SLOT, size=size) for i, (x, y) in enumerate(places)]
        copies += [ui_pack.Copy(fs.SLOT_SOURCE, LINE_NAME % i, move=(x - tx, y - ty), parent="RootPane",
                                part_layout=LINE, size=lsize) for i, (x, y) in enumerate(lines)]
        d = fs.coop_menu.hide(fs.coop_menu.rename(screen, SCREEN), fs.HIDE)
        return ui_pack.clone_parts(d, copies)
    except (fs.FormSwapError, fs.coop_menu.CoopMenuError, ui_pack.UiPackError) as e:
        raise _err(e) from e


def _editor(d, what):
    from . import snail_layout, snail_uiedit
    try:
        return snail_uiedit.Editor(snail_layout.Layout(bytes(d)))
    except _EDITOR_ERRORS as e:
        raise RogueUiError("%s: a layout the pane editor cannot read (%s: %s)" % (what, type(e).__name__, e)) from e


def _built(ed, name, what):
    from . import snail_layout, snail_uiedit
    try:
        snail_uiedit.rename(ed.lay, name)
        ed.validate()
        return snail_layout.build(ed.lay)
    except _EDITOR_ERRORS as e:
        raise RogueUiError("%s: the edited layout does not hold together (%s: %s)" % (what, type(e).__name__, e)) from e


def _text_copies(ed, source, names, places, size, what):
    """Copies of the text pane named source (its material, passes and text record with it), one per name, at the
    places ((x, y) in the root's frame), each a child of the root, shown, scale 1, of the given size."""
    block = []
    for name, (x, y) in zip(names, places):
        new = ed.clone(source, name)
        if new.typed is None or getattr(new.typed, "t", None) != "Text":
            raise RogueUiError("%s: %s is not a text pane" % (what, source))
        v = new.view
        v.pos, v.size, v.scale, v.visible = (x, y), size, (1.0, 1.0), True
        block.append(new)
    ed.insert("RootPane", block)


def _need(d, names, source):
    try:
        if fs.coop_menu.layout_name(d) != source:
            raise RogueUiError("the layout is not %s" % source)
        have = {p.name for p in ui_pack.read_layout(d)[0]}
    except ui_pack.UiPackError as e:
        raise _err(e) from e
    for n in names:
        if n not in have:
            raise RogueUiError("%s has no %s" % (source, n))


def hud_places(timer):
    """[(x, y)] of the HUD lines: under the frame, one under the other, centred on it."""
    try:
        fx, fy = fs.origin(timer, HUD_FRAME, HUD_SOURCE)
        _, _, _, fh = fs.pane(timer, HUD_FRAME, HUD_SOURCE)
    except fs.FormSwapError as e:
        raise _err(e) from e
    if not fh > 0:
        raise RogueUiError("%s's %s has no size" % (HUD_SOURCE, HUD_FRAME))
    _, h = HUD_LINE_SIZE
    top = fy - fh / 2 - HUD_LINE_GAP
    return [(fx, top - h / 2 - i * (h + HUD_LINE_GAP)) for i in range(HUD_LINES)]


def _bar_piece(gauge, name):
    """(left, bottom, right, top) of PaMpGauge_00's pane 'name' from the part's origin, at the gauge's full length."""
    from . import snail_layout, snail_uiedit
    try:
        rects = snail_uiedit.pane_rects(snail_layout.Layout(bytes(gauge)), hidden=True)
    except _EDITOR_ERRORS as e:
        raise RogueUiError("%s: a layout the pane editor cannot read (%s: %s)" %
                           (HUD_BAR_LAYOUT, type(e).__name__, e)) from e
    if name not in rects:
        raise RogueUiError("%s has no %s" % (HUD_BAR_LAYOUT, name))
    x0, y0, x1, y1 = rects[name][:4]
    if not x1 > x0:
        raise RogueUiError("%s's %s has no width" % (HUD_BAR_LAYOUT, name))
    return x0, y0, x1, y1


def bar_body_x(gauge):
    """x of the middle of PaMpGauge_00's body (HUD_BAR_BODY) from the part's origin, at the gauge's full length.
    The magic gauge is drawn RIGHT of its part's origin (its pieces sit on N_Gauge_01 at x 194 and grow rightwards
    from their left edge; 1.1.1: frame -218 .. 614, middle +198), so a part placed at the frame's x shows the gauge
    that far right of centre. Its stored records are GaugeMax's last frame (the full length the module stops it at)."""
    x0, _, x1, _ = _bar_piece(gauge, HUD_BAR_BODY)
    return (x0 + x1) / 2


def bar_seen(gauge):
    """(width, middle over the part's origin) of the level bar as seen (HUD_BAR_SEEN), (None, 0) when there is no bar
    to line up with."""
    try:
        x0, y0, x1, y1 = _bar_piece(gauge, HUD_BAR_SEEN)
    except RogueUiError:
        return None, 0.0
    return x1 - x0, (y0 + y1) / 2


def bar_place(timer, body_x=0.0, seen_mid=0.0, below=None):
    """(x, y) of the level bar part: the gauge's body (body_x right of the part's origin, bar_body_x) centred on the
    frame, the bar as seen (its middle seen_mid over the part's origin, bar_seen) halfway between the first line's
    letters and what is under it: below, the icon row's tiles (row_top), or None: the picks line's letters.
    That is the second line's place, free while the bar shows: the module writes the level on the first line then
    (coop_rogue_hud.cpp TextsFor). Before (fix-trial-level-bar-0152) the bar stood at y 333, a third of the picture
    down, to be clear of the pick screen's heading and the game's banner; here it is over both."""
    places = hud_places(timer)
    top = places[0][1] - HUD_LINE_FONT / 2
    if below is None:
        below = places[-1][1] + HUD_LINE_FONT / 2
    return places[-1][0] - body_x, (top + below) / 2 - seen_mid


def row_top(panes):
    """The upper edge of the icon row's tiles as seen (icon_panes' panes)."""
    v = panes[0].view
    return v.pos[1] + HUD_ICON_TILE * v.scale[1] / 2


def icon_row(timer, size, scale, width=None):
    """Phase 1: (n, scale, [(x, y)] of the n buttons, (x, y, width) of the "+k" line, the row's lower edge) for buttons
    of pane size 'size' (as wide as the button is; the height past that is its key prompt's, hidden here) at the
    record's 'scale': the row fills 'width' (the level bar's, bar_seen; None: the timer's frame) centred under
    the frame, HUD_ICON_GAP apart, with as few buttons as keep each no higher than the timer's frame HUD_FRAME and no
    larger than the game's own (at most HUD_ICON_MAX), its top HUD_ICON_RISE over the picks line's top; "+k" right after it.
    (fix-trial-images-0152: they were sized to fill the 1600 wide picks line instead, 218 wide with a 294 wide picture
    each: far too large.)"""
    w, h = size
    if not (w > 0 and h > 0 and scale > 0):
        raise RogueUiError("%s's %s has no size or scale" % (HUD_BAR_HOST, HUD_ICON_TEMPLATE))
    lx, ly = hud_places(timer)[-1]
    try:
        _, _, fw, fh = fs.pane(timer, HUD_FRAME, HUD_SOURCE)
    except fs.FormSwapError as e:
        raise _err(e) from e
    if width is None:
        width = fw
    most = min(fh, w * scale)
    n = min(HUD_ICON_MAX, max(1, math.ceil((width + HUD_ICON_GAP) / (most + HUD_ICON_GAP) - 1e-6)))
    side = min(most, (width + HUD_ICON_GAP) / n - HUD_ICON_GAP)
    if not side > 0:
        raise RogueUiError("%s's %s has no room under it" % (HUD_SOURCE, HUD_FRAME))
    step = side + HUD_ICON_GAP
    mid = ly + HUD_LINE_SIZE[1] / 2 + HUD_ICON_RISE - side / 2
    left = lx - width / 2
    places = [(left + i * step + side / 2, mid) for i in range(n)]
    return n, side / w, places, (left + n * step + HUD_MORE_WIDTH / 2, mid, HUD_MORE_WIDTH), mid - side / 2


def icon_panes(status, timer, width=None):
    """Phase 1: ([the button panes (snail_uiedit.NewPane)], (x, y, width) of the "+k" line, the row's lower edge,
    ((w, h), scale)): PlayerStatus_00's Pa_SelectItem_00 part under our names HUD_ICON, showing PaItemBtn_00, at
    icon_row's places, stored hidden (the module shows the used ones)."""
    _need(status, (HUD_ICON_TEMPLATE,), HUD_BAR_HOST)
    try:
        parts = {p.name: p for p in ui_pack.read_layout(status)[1]}
    except ui_pack.UiPackError as e:
        raise _err(e) from e
    host = _editor(status, HUD_BAR_HOST)
    try:
        v = host.pane(HUD_ICON_TEMPLATE)
        if HUD_ICON_TEMPLATE not in parts or v.type != PART_TYPE:
            raise RogueUiError("%s's %s is not a part" % (HUD_BAR_HOST, HUD_ICON_TEMPLATE))
        if v.material != 0xFFFF or v.ext != 0xFFFF:
            raise RogueUiError("%s's %s has a material or an extension (not a plain part)" %
                               (HUD_BAR_HOST, HUD_ICON_TEMPLATE))
        size = tuple(v.size)
        _, scale, places, more, bottom = icon_row(timer, size, float(v.scale[0]), width)
        panes = []
        for i, place in enumerate(places):
            new = host.new_part(HUD_ICON_TEMPLATE, HUD_ICON % i, HUD_ICON_LAYOUT, size=size)
            nv = new.view
            nv.pos, nv.scale, nv.visible = place, (scale, scale), False
            panes.append(new)
        return panes, more, bottom, (size, scale)
    except _EDITOR_ERRORS as e:
        raise RogueUiError("%s: %s: %s" % (HUD_BAR_HOST, type(e).__name__, e)) from e


def bar_pane(status, timer, gauge, below=None):
    """P5: the level bar's pane (a snail_uiedit.NewPane): PlayerStatus_00's Pa_MpGauge_00 part under our name, showing
    PaMpGauge_00 (gauge: its bytes), at bar_place (below: its) with its body centred, its own size, scale 1, stored hidden (the
    module shows it; see the notes)."""
    _need(status, (HUD_BAR_TEMPLATE,), HUD_BAR_HOST)
    body_x = bar_body_x(gauge)
    try:
        parts = {p.name: p for p in ui_pack.read_layout(status)[1]}
    except ui_pack.UiPackError as e:
        raise _err(e) from e
    host = _editor(status, HUD_BAR_HOST)
    try:
        v = host.pane(HUD_BAR_TEMPLATE)
        if HUD_BAR_TEMPLATE not in parts or v.type != PART_TYPE:
            raise RogueUiError("%s's %s is not a part" % (HUD_BAR_HOST, HUD_BAR_TEMPLATE))
        size = tuple(v.size)
        if not (size[0] > 0 and size[1] > 0):
            raise RogueUiError("%s's %s has no size" % (HUD_BAR_HOST, HUD_BAR_TEMPLATE))
        if v.material != 0xFFFF or v.ext != 0xFFFF:
            raise RogueUiError("%s's %s has a material or an extension (not a plain part)" %
                               (HUD_BAR_HOST, HUD_BAR_TEMPLATE))
        new = host.new_part(HUD_BAR_TEMPLATE, HUD_BAR, HUD_BAR_LAYOUT, size=size)
        nv = new.view
        nv.pos, nv.scale, nv.visible = bar_place(timer, body_x, bar_seen(gauge)[1], below), (1.0, 1.0), False
        return new
    except _EDITOR_ERRORS as e:
        raise RogueUiError("%s: %s: %s" % (HUD_BAR_HOST, type(e).__name__, e)) from e


def make_hud_layout(timer, status=None, gauge=None, icons=False):
    """CoopRogueHud_00.buil from the mini-game timer's layout (see the notes); with status (PlayerStatus_00's bytes)
    and gauge (PaMpGauge_00's) the P5 level bar too; with status and icons the Phase 1 buttons too."""
    from . import snail_uiedit
    _need(timer, (HUD_TIME, HUD_FRAME, HUD_LINE_SOURCE) + HUD_HIDE, HUD_SOURCE)
    places = hud_places(timer)
    width = bar_seen(gauge)[0] if gauge is not None else None
    row = icon_panes(status, timer, width) if icons and status is not None else None
    below = row_top(row[0]) if row else None
    bar = bar_pane(status, timer, gauge, below) if status is not None and gauge is not None else None
    ed = _editor(timer, HUD_SOURCE)
    try:
        names = [HUD_LINE % i for i in range(HUD_LINES)]
        _text_copies(ed, HUD_LINE_SOURCE, names, places, HUD_LINE_SIZE, HUD_SOURCE)
        light = snail_uiedit.add_palette(ed.lay, HUD_LINE_LIGHT)
        for name, material, _ in ed.dict_items(0x40):   # (each named as its pane)
            if name.text in names:
                material.set("<I", 0x28, light)
        if row:   # (the picks line: "+k" at the row's right end)
            x, y, w = row[1]
            v = ed.pane(names[-1])
            v.pos, v.size = (x, y), (w, HUD_LINE_SIZE[1])
        for n in HUD_HIDE:
            ed.pane(n).visible = False
        if bar is not None:   # (before the row: the gauge's soft shadow lies under the buttons)
            ed.insert("RootPane", [bar])
        if row:
            ed.insert("RootPane", row[0])
    except _EDITOR_ERRORS as e:
        raise RogueUiError("%s: %s: %s" % (HUD_SOURCE, type(e).__name__, e)) from e
    return _built(ed, HUD, HUD_SOURCE)


def hud_parts_missing(have):
    """(why the bar cannot be made, why the Phase 1 buttons cannot be made) from the archive's file names (None: its
    files are there)."""
    def missing(names):
        for n in names:
            if n + ".buil" not in have:
                return "%s has no %s" % (fs.COMMON_ARCHIVE, n + ".buil")
        return None
    return missing((HUD_BAR_LAYOUT, HUD_BAR_HOST)), missing((HUD_ICON_LAYOUT, HUD_BAR_HOST))


def icon_info(hud):
    """(how many Phase 1 buttons a built CoopRogueHud_00 holds, (w, h) of one as drawn: its pane size by its scale)."""
    n = sum(1 for p in ui_pack.read_layout(hud)[1] if p.name.startswith(HUD_ICON[:-4]))
    if n == 0:
        return 0, (0.0, 0.0)
    v = _editor(hud, HUD).pane(HUD_ICON % 0)
    return n, (v.size[0] * v.scale[0], v.size[1] * v.scale[1])


def make_hud_with_bar(timer, have):
    """(CoopRogueHud_00.buil, why the bar was left out or None, why the buttons were left out or None): each of the
    two when the archive has its files and it can be made, else the HUD without it (the bar's fallback: the numbers;
    the buttons': the names line), as before."""
    why_bar, why_icons = hud_parts_missing(have)
    status, gauge = have.get(HUD_BAR_HOST + ".buil"), have.get(HUD_BAR_LAYOUT + ".buil")
    if why_icons is None:
        try:
            icon_panes(status, timer)
        except (RogueUiError, ui_pack.UiPackError) as e:
            why_icons = str(e)
    if why_bar is None:
        try:
            bar_pane(status, timer, gauge)
        except (RogueUiError, ui_pack.UiPackError) as e:
            why_bar = str(e)
    last = None
    for icons, bar in ((why_icons is None, why_bar is None), (False, why_bar is None), (False, False)):
        try:
            data = make_hud_layout(timer, status if (icons or bar) else None, gauge if bar else None, icons=icons)
        except (RogueUiError, ui_pack.UiPackError) as e:
            last = e
            if icons:
                why_icons = str(e)
            elif bar:
                why_bar = str(e)
            continue
        return data, why_bar, why_icons
    raise last


def result_places(card):
    """[(x, y)] of the result's lines from the top (RESULT_ORDER): evenly in the room between the title's lower edge and T_Text_00's upper
    edge (where the two buttons were); refused when a line does not fit."""
    try:
        _, ty = fs.origin(card, RESULT_TITLE, RESULT_SOURCE)
        _, _, _, th = fs.pane(card, RESULT_TITLE, RESULT_SOURCE)
        x, y = fs.origin(card, RESULT_TEXT, RESULT_SOURCE)
        _, _, _, h = fs.pane(card, RESULT_TEXT, RESULT_SOURCE)
    except fs.FormSwapError as e:
        raise _err(e) from e
    top, bottom = ty - th / 2, y + h / 2
    step = (top - bottom) / RESULT_LINES
    if step < h:
        raise RogueUiError("no room for %d lines %.0f high between the title (%.1f) and %s (%.1f)" %
                           (RESULT_LINES, h, top, RESULT_TEXT, bottom))
    return [(x, top - step * (i + 0.5)) for i in range(RESULT_LINES)]


def make_result_layout(card):
    """CoopRogueResult_00.buil from the Game Over card's layout (see the notes)."""
    _need(card, (RESULT_TEXT, RESULT_TITLE, "T_GameOver_00", "C_Capture_00") + RESULT_HIDE, RESULT_SOURCE)
    places = result_places(card)
    try:
        _, _, _, h = fs.pane(card, RESULT_TEXT, RESULT_SOURCE)
    except fs.FormSwapError as e:
        raise _err(e) from e
    ed = _editor(card, RESULT_SOURCE)
    try:
        ed.pane(RESULT_TEXT).size = (RESULT_TEXT_WIDTH, h)
        _text_copies(ed, RESULT_TEXT, [RESULT_LINE % i for i in RESULT_ORDER], places,
                     (RESULT_TEXT_WIDTH, h), RESULT_SOURCE)
        for n in RESULT_HIDE:
            ed.pane(n).visible = False
    except _EDITOR_ERRORS as e:
        raise RogueUiError("%s: %s: %s" % (RESULT_SOURCE, type(e).__name__, e)) from e
    return _built(ed, RESULT, RESULT_SOURCE)


def hud_messages(data):
    """Our copy of MiniGameTimer_00.msbt: a label per HUD line with the language's own T_Good_00 text."""
    from . import msbt as _msbt
    try:
        parts = _msbt.read(data).text(HUD_LINE_SOURCE)
    except Exception as e:   # (msbt's own errors, a missing label)
        raise RogueUiError("%s: %s" % (fs.MSG % HUD_SOURCE, e)) from e
    text = "".join(p for p in parts if isinstance(p, str)) if parts else ""
    try:
        return ui_pack.add_labels(data, {HUD_LINE % i: text or " " for i in range(HUD_LINES)})
    except ui_pack.UiPackError as e:
        raise _err(e) from e


def add_category(cat, screens=(SCREEN,)):
    names = cat.get("Common") if isinstance(cat, dict) else None
    if not isinstance(names, list) or fs.SOURCE not in names:
        raise RogueUiError("the layout category table has no Common list with %s" % fs.SOURCE)
    for screen in screens:
        if screen not in names:
            at = next((i for i, n in enumerate(names) if str(n).lower() > screen.lower()), len(names))
            names.insert(at, screen)
    return cat


def _with_row(rows, row):
    rows = [r for r in rows if r.get("Name") != row["Name"]] + [row]
    rows.sort(key=lambda r: str(r.get("Name", "")).encode())
    return rows


def _our_row(name, sort_key, src):
    row = {"ArchiveCategory": ["Common"], "BodyLayoutFile": name, "Class": fs.CLASS, "Name": name, "SortKey": sort_key}
    for k in ROW_KEYS_FROM_SOURCE:
        if k in src:
            row[k] = copy.deepcopy(src[k])
    return row


def add_row(rows):
    """The screens table with our row (section 2 row keys; see the notes)."""
    if not isinstance(rows, list):
        raise RogueUiError("the screens table is not a list")
    by = {r.get("Name"): r for r in rows if isinstance(r, dict)}
    src = by.get(fs.SOURCE_ROW)
    if not src or src.get("BodyLayoutFile") != fs.SOURCE or src.get("Class") != fs.SOURCE_CLASS:
        raise RogueUiError("the screens table has no %s row of %s on %s" % (fs.SOURCE_ROW, fs.SOURCE_CLASS, fs.SOURCE))
    banner = by.get(fs.BANNER)
    if not banner or banner.get("Class") != fs.CLASS:
        raise RogueUiError("the screens table has no %s row of %s" % (fs.BANNER, fs.CLASS))
    back = by.get(fs.BACKDROP_ROW)
    top, low = src.get("SortKey"), back.get("SortKey") if back else None
    if not isinstance(top, int) or not isinstance(low, int) or top - low < MIN_GAP:
        raise RogueUiError("no sort key %d below %s above %s" % (SORT_BELOW_FORM_SWAP, fs.SOURCE_ROW, fs.BACKDROP_ROW))
    return _with_row(rows, _our_row(SCREEN, top - SORT_BELOW_FORM_SWAP, src))


def _source_row(rows, layout, cls, name=None):
    if not isinstance(rows, list):
        raise RogueUiError("the screens table is not a list")
    for r in rows:
        if (isinstance(r, dict) and r.get("BodyLayoutFile") == layout and r.get("Class") == cls and
                (name is None or r.get("Name") == name) and isinstance(r.get("SortKey"), int)):
            return r
    raise RogueUiError("the screens table has no %s row on %s with a sort key" % (cls, layout))


def add_hud_row(rows):
    """The screens table with the HUD's row: SortKey (and DrawUnitId) of the game's Timer_00 row."""
    src = _source_row(rows, HUD_SOURCE, HUD_ROW_CLASS, HUD_ROW)
    return _with_row(rows, _our_row(HUD, src["SortKey"], src))


def add_result_row(rows):
    """The screens table with the result card's row: SortKey (and DrawUnitId) of the game's Game Over row."""
    src = _source_row(rows, RESULT_SOURCE, RESULT_ROW_CLASS)
    return _with_row(rows, _our_row(RESULT, src["SortKey"], src))


# screen -> (its source layout, the layout maker, the row adder, the messages maker (None: the source's as they are))
def _screens():
    return {
        HUD: (HUD_SOURCE, make_hud_layout, add_hud_row, hud_messages),
        RESULT: (RESULT_SOURCE, make_result_layout, add_result_row, None),
    }


def make(reader, dicts, recompress, info=None):
    """({rel: file bytes as the game reads them}, growth, (Common's plain size before, after), {P2 screen: why it was
    left out, or None when made}); info (a dict, optional) gets "hud_icons" (the HUD's Phase 1 buttons, 0 none) and
    "hud_icon_size" (one as drawn); raises RogueUiError (or UiPackError) when the pick screen cannot be made (the HUD
    and the result card are each left out on their own)."""
    from . import byml, sarc
    files, growth = {}, []
    raw = reader.read(fs.COMMON_ARCHIVE)
    plain = dicts.decompress(raw)
    entries = sarc.read_entries(plain)
    have = dict(entries)
    for n in (fs.SOURCE, fs.LIST, fs.SLOT, fs.SLOT_HOLDER, LINE):
        if n + ".buil" not in have:
            raise RogueUiError("%s has no %s" % (fs.COMMON_ARCHIVE, n + ".buil"))
    for n in (SCREEN, HUD, RESULT):
        if n + ".buil" in have:
            raise RogueUiError("%s has %s already" % (fs.COMMON_ARCHIVE, n + ".buil"))
    ours = {SCREEN: make_layout(have[fs.SOURCE + ".buil"], have[fs.LIST + ".buil"], have[fs.SLOT + ".buil"],
                                have[fs.SLOT_HOLDER + ".buil"], have[LINE + ".buil"])}
    left = {}
    for screen, (source, maker, _, _) in _screens().items():
        try:
            if source + ".buil" not in have:
                raise RogueUiError("%s has no %s" % (fs.COMMON_ARCHIVE, source + ".buil"))
            if screen == HUD:
                ours[screen], left[HUD_BAR], left[HUD_ICONS_LEFT] = make_hud_with_bar(have[source + ".buil"], have)
            else:
                ours[screen] = maker(have[source + ".buil"])
            left[screen] = None
        except (RogueUiError, ui_pack.UiPackError) as e:
            left[screen] = str(e)

    def rows_edit(rows):
        rows = add_row(rows)
        for screen, (_, _, adder, _) in _screens().items():
            if screen in ours:
                try:
                    rows = adder(rows)
                except RogueUiError as e:
                    left[screen] = str(e)
                    del ours[screen]
        return rows

    rel, data, grew = ui_pack.edit_screens(reader, dicts, recompress, rows_edit)
    files[rel] = data
    if info is not None:
        n, size = icon_info(ours[HUD]) if HUD in ours and not left.get(HUD_ICONS_LEFT) else (0, (0.0, 0.0))
        info["hud_icons"], info["hud_icon_size"] = n, size
    made = [(n + ".buil", d) for n, d in ours.items()]
    ui_pack.check_own_parts(entries, entries + made, fs.COMMON_ARCHIVE)
    for item in made:
        entries = entries + [item] * fs.COPIES
    archive = sarc.write(entries, data_align=16)
    growth.append((fs.COMMON_ARCHIVE, len(plain), len(archive), True))
    sizes = (len(plain), len(archive))
    files[fs.COMMON_ARCHIVE] = recompress(dicts, raw, archive)
    raw = reader.read(fs.CATEGORY)
    cplain = dicts.decompress(raw)
    made_cat = byml.dumps(add_category(byml.loads(cplain), list(ours)))
    growth.append((fs.CATEGORY, len(cplain), len(made_cat), True))
    files[fs.CATEGORY] = recompress(dicts, raw, made_cat)
    growth.append(grew)
    sources = {SCREEN: (fs.SOURCE, fs.make_messages)}
    sources.update({n: (src, m) for n, (src, _, _, m) in _screens().items() if n in ours})
    langs = 0
    for rel in sorted(reader.glob(fs.MALS_GLOB)):
        raw = reader.read(rel)
        mplain = dicts.decompress(raw)
        msgs = sarc.read_entries(mplain)
        names = {n for n, _ in msgs}
        if fs.MSG % fs.SOURCE not in names or fs.MSG % SCREEN in names:
            continue
        by = dict(msgs)
        for screen, (source, maker) in sources.items():
            if fs.MSG % source not in names:
                continue
            try:
                msgs.append((fs.MSG % screen, maker(by[fs.MSG % source]) if maker else by[fs.MSG % source]))
            except fs.FormSwapError as e:
                raise _err(e) from e
        packed = sarc.write(msgs, data_align=16)
        growth.append((rel, len(mplain), len(packed), True))
        files[rel] = recompress(dicts, raw, packed)
        langs += 1
    if langs == 0:
        raise RogueUiError("no language has %s" % (fs.MSG % fs.SOURCE))
    return files, growth, sizes, left


def build(romfs, out_romfs, dicts, table, write, recompress, log=print, run=None, made=None):
    """The files into out_romfs, their size-table entries grown; all or nothing. Returns the files written. made (a
    dict, optional) gets "hud_icons": the HUD's Phase 1 buttons (0: none; the manifest's key)."""
    run = run or ui_pack.PackRun(romfs, table)
    info = {}
    files, growth, (before, after), left = make(run, dicts, recompress, info)
    run.check(growth)
    run.commit(files, growth)
    for rel, data in files.items():
        write(out_romfs, rel, data)
    for screen, why in sorted(left.items()):
        if why:
            log("Trial of Courage: %s left out: %s" % (screen, why))
    shown = [SCREEN] + [n for n, why in sorted(left.items()) if not why and n in _screens()]
    if left.get(HUD) is None and HUD in left:
        shown[shown.index(HUD)] = HUD + (" with the level bar" if not left.get(HUD_BAR) else "")
    if info.get("hud_icons"):
        log("Trial of Courage: hud icons: %d slots of %.0fx%.0f" % ((info["hud_icons"],) + tuple(info["hud_icon_size"])))
    if made is not None:
        made["hud_icons"] = info.get("hud_icons", 0)
    log("Trial of Courage's screens: %s (pick: the item choice's layout with %d slots and 2 lines; %d files; Common "
        "archive %d -> %d bytes plain, no LifetimeGroup: made only for a run)" % (", ".join(shown), SLOTS, len(files),
                                                                                 before, after))
    return list(files)
