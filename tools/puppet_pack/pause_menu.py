"""The pause menu's pages of ours (issue #264, piece 4; docs/hookshot.md "The pause menu's
Multiplayer page"): the - menu's tabs Multiplayer, Lobby and Mods and their page (0.11.9: co-op's
one home), and Longshot Settings, a button on the game's own System page that opens Longshot's own
menu (player report 261); all in the game's own look. Made from the player's own game files, as the puppets are.

Writes into the puppet mod's romfs:
  UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.blarc.zs
      MenuOverlay_00.buil (the tab strip): the - menu's tabs of ours (Pa_Category_04..06) and their page,
          Pa_CoopMinus_00: a part of the System page's layout where a shown + page sits (add_minus_page)
      PaSystemMenu_00.buil (the System page's own layout, which all three pages use): Pa_List_00..07,
          eight of the game's Options rows (PaOptionBtnLevel_00: a name on the left, a value
          between arrows on the right) down the right half, where the controller picture is: the
          game browser's list (a header, then six games), and the settings' list; and Pa_Button_05
          a copy of Pa_Button_03 below Pa_Button_04: System's Longshot Settings button; Pa_CoopHelp_00 the
          game's caption text (PaActorCaption_00) below the rows: the - page's help (add_help); Pa_CoopDeco_00 the game's list separator
          (PaSlideListSeparator_00) under the list's heading (add_deco); P_CoopColumn_00 a copy of PlusMenu_00's P_SystemBg_00,
          the System page's column panel, behind the buttons (add_column, optional). Pa_CoopHeart_00..03 the game's file-select
          heart (PaDataFileHeart_00) left of the buttons: the Players rows' hearts (add_hearts). Stored hidden at alpha 0 (fix-charsel-tab-crash-0144), so the System page never shows them; the module
          shows the list on ours (its copy of the controller picture is hidden) and the buttons on
          System's
  Mals/<language>.Product.110.sarc.zs
      LayoutMsg/PlusMenu_00.msbt: the buttons' names and the page's rows (strings/en.txt and its
      translations: labels named for the panes they fill, as the game's own
      Pa_System_00-Pa_Button_00-T_Btn_00)
and grows those files' entries in the resource size table.

The copies are stored hidden (ui_pack's Copy.hidden), so only the co-op module shows them (and the
buttons), and a game with an older module or none looks as it always did. The System page's own code
makes a button of every PaSystemMenu_00 button part, ours too.

PlusMenu_00.buil (the + menu's pages) is the game's own: the copy of the System page that Longshot
Settings' old page of ours used (Pa_Settings_00) is no longer made (native-tabs P5c: that button opens
Longshot's own menu). Its shown_page place is still where the - menu's page sits.
"""
import struct

from . import tab_layout, ui_pack

COMMON_ARCHIVE = "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.blarc.zs"
OVERLAY_LAYOUT = "MenuOverlay_00.buil"
PAGES_LAYOUT = "PlusMenu_00.buil"
OVERLAY_MSG = "LayoutMsg/MenuOverlay_00.msbt"
PAGES_MSG = "LayoutMsg/PlusMenu_00.msbt"
MALS_GLOB = "Mals/*.Product.*.sarc.zs"

TAB = "Pa_Category_%02d"
GAME_TABS = 4                 # Pa_Category_00..03
# The - menu's tabs of ours (0.11.9: Multiplayer, Lobby, Mods, right of Map; CoopPauseTab::kMinusTabNames):
# Pa_Category_04..06, copies of the fourth tab one game step apart after it.
MINUS_TABS = [TAB % (GAME_TABS + i) for i in range(3)]
MINUS_SOURCE = TAB % (GAME_TABS - 1)
TAB_ROOT = "RootPane"
L_LABEL, R_LABEL = "T_BtnL_00", "T_BtnR_00"
# Row 339b: the footer's "A Select" key on our - pages (the game's own page guide said only "Back" there). A copy of
# the strip's last guide key (Pa_Guide_04, a PaGuideKey_00 part: T_Icon_00 the button letter, T_Guide_00 the words)
# under the same pane, the footer's alignment pane A_FirstGuide_00, which lays out the keys it shows (the game's own
# five sit at 0, 0 under it): so the key goes on the footer's line beside "Back" without a place of ours. Stored
# hidden; the co-op module sets its letter (GUIDE_ICON_LABEL, strings/en.txt) and the game's own words (Guide_Select)
# and shows it only while our page shows.
GUIDE_KEY = "Pa_CoopGuide_00"
GUIDE_SOURCE = "Pa_Guide_04"
GUIDE_PARENT = "A_FirstGuide_00"
GUIDE_ICON_LABEL = GUIDE_KEY + "-T_Icon_00"
# (the A button's letter as the game's own System page writes it: LayoutMsg/PlusMenu_00's
# Pa_System_00-Pa_SystemController_00-Pa_BtnA_00-T_IconR_00, U+E040 in the game's External_00 font, every language;
# test_coop_menu's real-romfs test reads it)
GUIDE_ICON_SOURCE = ("LayoutMsg/PlusMenu_00.msbt", "Pa_System_00-Pa_SystemController_00-Pa_BtnA_00-T_IconR_00")
SYSTEM_PAGE = "Pa_System_00"
PAGE_PARENT = "N_InOut_00"
SYSTEM_LAYOUT = "PaSystemMenu_00.buil"
ROW = "Pa_List_%02d"           # the game browser's rows (CoopPauseTab::kListRows: a header and kCells games)
# 8: the eighth (Pa_List_07) is Longshot Settings' alone, its header and seven settings a page (a tester: "it
# fits"); the Multiplayer page uses the first seven, and a module that knows only seven leaves it hidden.
ROWS = tab_layout.ROWS
ROW_SOURCE = "Pa_Button_00"     # (a part of the page's own, in whose place each row is made)
ROW_LAYOUT = "PaOptionBtnLevel_00"   # the game's Options row: T_Option_00 on the left, T_Text_00 between arrows
# The frame (design-native-tabs-redesign P1): every place of our page is tab_layout.py's table.
ROW_SIZE = tab_layout.ROW_SIZE
ROW_X = tab_layout.ROW_X
ROW_TOP, ROW_STEP = tab_layout.ROW_TOP, tab_layout.ROW_STEP
PANEL = tab_layout.PANEL_PANE       # the frame's one parent: a null pane at the root's (0, 0), scale 1, stored shown

PauseMenuError = ui_pack.UiPackError


def _new_id(name):
    """The game's own id for a pane of that name (ui_pack.part_id, CityHash64): it finds panes by it."""
    return ui_pack.part_id(name)




def _x(d, name):
    panes, _ = ui_pack.read_layout(d)
    for p in panes:
        if p.name == name:
            return struct.unpack_from("<f", d, p.record + 0x1c)[0]
    raise PauseMenuError("the layout has no %s" % name)


def add_tab(d):
    """MenuOverlay_00.buil with the - menu's tabs of ours (0.11.9; the owner: Character Select's Characters, then
    Multiplayer, Lobby and Mods right of Map): Pa_Category_04..06, copies of the fourth tab (Pa_Category_03, the - menu's
    Map with Character Select's header) one game step apart after it, under RootPane, stored hidden. The strip counts
    its Pa_Category_%02d parts up to the first missing, so ours follow the game's four; the game's tabs, L and R stay:
    the strip's animation sets the tabs' places, so the module places and shows ours (the way 0.11.6's fifth tab
    ran)."""
    panes, _ = ui_pack.read_layout(d)
    names = {p.name for p in panes}
    for i in range(GAME_TABS):
        if TAB % i not in names:
            raise PauseMenuError("the layout has no %s" % (TAB % i))
    for name in MINUS_TABS:
        if name in names:
            raise PauseMenuError("the layout has %s already" % name)
    for name in (L_LABEL, R_LABEL, TAB_ROOT):
        if name not in names:
            raise PauseMenuError("the layout has no %s" % name)
    step = _x(d, TAB % 1) - _x(d, TAB % 0)
    if step <= 0 or any(abs(_x(d, TAB % (i + 1)) - _x(d, TAB % i) - step) > 0.5 for i in range(GAME_TABS - 1)):
        raise PauseMenuError("the game's tabs are not evenly spaced from left to right")
    src_off = ui_pack.frame_offset(d, MINUS_SOURCE, TAB_ROOT)
    return ui_pack.clone_parts(d, [ui_pack.Copy(MINUS_SOURCE, name, ((i + 1) * step + src_off[0], src_off[1]),
                                                parent=TAB_ROOT, hidden=True) for i, name in enumerate(MINUS_TABS)],
                               new_id=_new_id)


def add_guide_key(d, log=print):
    """MenuOverlay_00.buil with GUIDE_KEY, a copy of GUIDE_SOURCE under its own parent GUIDE_PARENT (whose subtree ends
    before the last pane: the copy is its child by its parent index, as party_hud's hearts), stored hidden. A strip
    without them (another mod's), or one that has the key already, is given back as it is: the page keeps the game's
    guide alone, as 0.12.0 (said once in the pack's log)."""
    try:
        panes, _ = ui_pack.read_layout(d)
    except (ui_pack.UiPackError, struct.error, IndexError, ValueError) as e:
        log("pause menu: the strip is not read as a layout (%s): our pages keep the game's own guide" % e)
        return bytes(d)
    names = {p.name for p in panes}
    if GUIDE_KEY in names:
        return bytes(d)
    up = {p.name: struct.unpack_from("<I", d, p.record + 0x28)[0] for p in panes}.get(GUIDE_SOURCE, len(panes))
    if up >= len(panes) or panes[up].name != GUIDE_PARENT:
        log("pause menu: the strip has no %s under %s: our pages keep the game's own guide" % (GUIDE_SOURCE, GUIDE_PARENT))
        return bytes(d)
    try:
        return ui_pack.clone_parts(d, [ui_pack.Copy(GUIDE_SOURCE, GUIDE_KEY, hidden=True)], new_id=_new_id,
                                   out_of_order=True)
    except ui_pack.UiPackError as e:   # (a mod's key with overrides, say: the strip as it is, never the edit lost)
        log("pause menu: no footer A key (%s): our pages keep the game's own guide" % e)
        return bytes(d)


MINUS_PAGE = "Pa_CoopMinus_00"   # the - menu's page of ours (CoopPauseTab: Multiplayer and Lobby's rows)
MINUS_PAGE_SOURCE = MINUS_SOURCE  # (a part of the strip's own, in whose place it is made)


def shown_page(pages_layout):
    """((x, y), (w, h)) of a shown + page in the frame of PlusMenu_00's root: where the System page sits once the
    strip has slid to it (x 0 under N_InOut_00, N_InOut_00's own place added), and the System page's size."""
    panes, _ = ui_pack.read_layout(pages_layout)
    p = next((p for p in panes if p.name == SYSTEM_PAGE), None)
    if p is None:
        raise PauseMenuError("the layout has no %s" % SYSTEM_PAGE)
    full = ui_pack.frame_offset(pages_layout, SYSTEM_PAGE, TAB_ROOT)
    off = ui_pack.frame_offset(pages_layout, SYSTEM_PAGE, PAGE_PARENT)
    _, y = struct.unpack_from("<ff", pages_layout, p.record + 0x1c)
    return (full[0] - off[0], full[1] + y), struct.unpack_from("<ff", pages_layout, p.record + 0x2c)


def add_minus_page(d, place, size):
    """MenuOverlay_00.buil with the - menu's page of ours: MINUS_PAGE, a part of the System page's own layout
    (PaSystemMenu_00, the same Options rows Pa_List_00..07 add_rows makes, in the game's System look) under the root,
    at `place` and `size` (shown_page: where and how big a shown + page is; both layouts fill the screen from the same
    centre), stored hidden. The - menu's pages of the game draw from other layouts (the Map page: MapMenu_00), so no
    page layout of the - menu has room for ours; the tab strip's layout shows over every - page, so the module shows
    ours there while one of our tabs is lit and hides the game's page under it. No code of the game binds it (the
    strip binds its Pa_Category parts by name): its rows are the module's alone."""
    panes, _ = ui_pack.read_layout(d)
    names = {p.name for p in panes}
    for name in (TAB_ROOT, MINUS_PAGE_SOURCE):
        if name not in names:
            raise PauseMenuError("the layout has no %s" % name)
    if MINUS_PAGE in names:
        raise PauseMenuError("the layout has %s already" % MINUS_PAGE)
    sx, sy = _xy(d, MINUS_PAGE_SOURCE)
    move = (place[0] - sx, place[1] - sy)   # (the copy's translate under the root is the source's plus the move)
    return ui_pack.clone_parts(d, [ui_pack.Copy(MINUS_PAGE_SOURCE, MINUS_PAGE, move, parent=TAB_ROOT, hidden=True,
                                                part_layout=SYSTEM_LAYOUT[:-len(".buil")], size=tuple(size))],
                               new_id=_new_id)


def add_rows(d):
    """PaSystemMenu_00.buil with the game browser's list: ROWS of the game's Options rows
    (ROW_LAYOUT) under the frame's PANEL at tab_layout's SLOTS (and LIST7, Longshot Settings' eighth), stored hidden. Each is made in
    the place of the page's first button (Copy.part_layout); the page's own code binds its five
    Pa_Button_NN by name, so the rows are no buttons of the game's, and the module gives them their
    words (live texts) and their look."""
    panes, _ = ui_pack.read_layout(d)
    names = [p.name for p in panes]
    for name in (ROW_SOURCE, PANEL):
        if name not in names:
            raise PauseMenuError("the layout has no %s" % name)
    if ROW % 0 in names:
        raise PauseMenuError("the layout has the list already")
    sx, sy = _xy(d, ROW_SOURCE)
    places = [(s.x, s.y) for s in tab_layout.SLOTS] + [(tab_layout.LIST7.x, tab_layout.LIST7.y)]
    copies = [ui_pack.Copy(ROW_SOURCE, ROW % i, (x - sx, y - sy), parent=PANEL, hidden=True,
                           part_layout=ROW_LAYOUT, size=ROW_SIZE) for i, (x, y) in enumerate(places)]
    return ui_pack.clone_parts(d, copies, new_id=_new_id)


SETTINGS_BUTTON = "Pa_Button_05"    # Longshot Settings (System's only button of ours, 0.11.9: Multiplayer and Customize
                                    # Link are the - menu's Multiplayer tab now, one home per thing)
BUTTON_SOURCE = "Pa_Button_03"   # (the one of System's buttons without overrides or properties: clone_parts copies it)
BUTTON_AFTER = "Pa_Button_04"    # (Title Screen: ours row steps below it)


def add_system_buttons(d):
    """PaSystemMenu_00.buil with System's button of ours: SETTINGS_BUTTON (Longshot Settings), a
    copy of BUTTON_SOURCE one row step (Pa_Button_03 to Pa_Button_04, 188 in the game's layout)
    below BUTTON_AFTER, stored hidden. (0.11.9: co-op's pages are the - menu's tabs, one home per
    thing, so System has no Multiplayer or Customize Link button any more.)
    Every page made of this layout has it (System's, Longshot Settings' and the - page's): the module shows
    System's and places its lower buttons around them (Title Screen last), shows Longshot
    Settings' sixth row (its Debug category), and keeps the rest hidden. The game's System code
    binds its five buttons by name, so A on ours reaches only the module (its selectors send an
    unknown name to their default branch)."""
    panes, _ = ui_pack.read_layout(d)
    names = [p.name for p in panes]
    for name in (BUTTON_SOURCE, BUTTON_AFTER):
        if name not in names:
            raise PauseMenuError("the layout has no %s" % name)
    if SETTINGS_BUTTON in names:
        raise PauseMenuError("the layout has %s already" % SETTINGS_BUTTON)
    sx, sy = _xy(d, BUTTON_SOURCE)
    ax, ay = _xy(d, BUTTON_AFTER)
    step = ay - sy   # (down: y up)
    if step >= 0:
        raise PauseMenuError("%s is not below %s" % (BUTTON_AFTER, BUTTON_SOURCE))
    return ui_pack.clone_parts(d, [ui_pack.Copy(BUTTON_SOURCE, SETTINGS_BUTTON, (ax - sx, ay + step - sy), hidden=True)],
                               new_id=_new_id)


# The selected row's help on the - menu's page (0.11.10, help-lines): the game's own description text, the Items page's
# caption (PaActorCaption_00: T_Caption_00, the words under an item's name, a few short lines), a part of
# PaSystemMenu_00 under the page's rows on the left. Stored hidden: System's page and Longshot Settings' never show it;
# the module shows it on the - page while a row has help, its words through Coop_Minus_21 (CoopPauseTab::HelpText
# wraps them in the game's way, a few short lines).
HELP = "Pa_CoopHelp_00"
HELP_LAYOUT = "PaActorCaption_00"
HELP_SOURCE = "Pa_Button_04"   # (the page's last row: the help goes below it, in the rows' column)
# Where the help's words go (row 139, ui-fit-139-2). The caption's text pane (PaActorCaption_00's T_Caption_00, 1120 x
# 180 at the part's origin) hangs DOWN from the part's y: its first line's top is at the help's y and every further line
# goes below (seen on the 0.11.12 proof shots: 28.5 px a line on a 1280 x 720 shot of the 3840 x 2160 layout). 0.11.10
# put the help 300 under the last row as if it were centred there, so on the game's page (Pa_Button_04 at y -516) the
# lines began at -816 and the 4th (and part of the 3rd in some languages) ran off the screen's bottom, -1080, on every
# page that shows a help (Multiplayer, Co-op settings, Commands, Lobby, Mods, co-op's menu). add_help refuses a layout
# where kHelpLines lines would not fit between the last row and the bottom.
HELP_BELOW = tab_layout.HELP_BELOW   # (the last button's centre to the first line's top)
HELP_LINE = tab_layout.HELP_LINE     # (a line of the caption's words, in the layout's units)
HELP_LINES = tab_layout.HELP_LINES   # (CoopPauseTab::kHelpLines)
SCREEN_BOTTOM = -1080.0        # (the layout's bottom edge: 2160 high, y up from the centre)
HELP_MARGIN = 40.0             # (kept free between the last line and the screen's bottom edge)
HELP_SIZE = (1120.0, HELP_LINES * HELP_LINE)   # (the caption's width; kHelpLines lines: the words' own box)


def help_bottom(d):
    """The bottom of HELP_LINES lines of help placed HELP_BELOW under HELP_SOURCE, in the layout's root frame."""
    _, oy = ui_pack.frame_offset(d, HELP_SOURCE, "RootPane")
    return oy + _xy(d, HELP_SOURCE)[1] - HELP_BELOW - HELP_LINES * HELP_LINE


def add_help(d):
    """PaSystemMenu_00.buil with HELP: a part of HELP_LAYOUT (the game's caption text) in the rows' column, HELP_BELOW
    under HELP_SOURCE, stored hidden."""
    panes, _ = ui_pack.read_layout(d)
    names = [p.name for p in panes]
    if HELP_SOURCE not in names:
        raise PauseMenuError("the layout has no %s" % HELP_SOURCE)
    if HELP in names:
        raise PauseMenuError("the layout has %s already" % HELP)
    try:
        bottom = help_bottom(d)
    except ui_pack.UiPackError as e:
        raise PauseMenuError("the help's place: %s" % e) from e
    if bottom < SCREEN_BOTTOM + HELP_MARGIN:
        raise PauseMenuError("%d lines of help under %s would end at %.0f, off the screen (bottom %.0f)"
                             % (HELP_LINES, HELP_SOURCE, bottom, SCREEN_BOTTOM))
    return ui_pack.clone_parts(d, [ui_pack.Copy(HELP_SOURCE, HELP, (0.0, -HELP_BELOW), hidden=True,
                                                part_layout=HELP_LAYOUT, size=HELP_SIZE)], new_id=_new_id)


# Row 339b: the ornament under a list's heading ("Session", "Key items", a settings page's title): the game's own list
# separator, PaSlideListSeparator_00 (P_DecoLine_01, P_DecoMark_00, P_DecoLine_02: the same ornament the System page
# puts between its buttons, as a part layout of Common's), which SystemOption_00 shows between its option rows
# (Pa_Separator_00, 1920 x 118). A part of it in the list's column, centred in the gap between the heading row
# (Pa_List_00) and the first line under it, small enough to fit that gap (the rows are ROW_SIZE high, ROW_STEP apart)
# and stored hidden. Row 365: the - page has no heading above its list any more, so the module keeps it hidden.
# The rows do not move. A part with no button pane (B_*), so the System page's own code makes no button of it.
DECO = "Pa_CoopDeco_00"
DECO_LAYOUT = "PaSlideListSeparator_00"
DECO_SIZE = tab_layout.FOOT_LINE_SIZE
DECO_MARK = tab_layout.FOOT_LINE_MARK   # (P_DecoMark_00; the lines 64 high: test_coop_menu reads the real one)
DECO_SCALE = tab_layout.FOOT_LINE_SCALE
DECO_Y = tab_layout.FOOT_LINE_Y        # (P1: the FOOT line, between slot 6 and FOOT)

# Row 339b: the page's title ("Multiplayer", "Multiplayer - Join"...): the game's own item-name heading, PaActorInfo_00
# (the Items / Collection / Equipment pages' Pa_Info_00: the name, PaActorName_00's T_Name_00, over its underline
# P_Element_00, then a caption PaActorCaption_00 the module hides). Its alignment panes stack the shown panes centred on
# the part's origin: the Items page puts its Pa_Info_00 (stack 150 + 64 + 160 high) 100 over its info box's centre, the
# stack's top then at the box's top (P_InfoDeco_00, 580 high). Row 373 (owner: "text and a line going over the banner
# and the multiplayer title is not centered on the banner"): the title sits ON the buttons' column panel (P_CoopColumn_00,
# the System page's own P_SystemBg_00, COLUMN_WIDTH wide, centred on the page's buttons: add_column), centred on the
# buttons' column (the copy keeps ROW_SOURCE's x), and scaled TITLE_SCALE: its underline then takes the same share of the
# panel as the game's own heading takes of the Items page's info box (TITLE_LINE in INFO_BOX), so neither the line nor
# the words (the name's text box is narrower than the line: T_Name_00 2036 wide at its scale 0.6, the module cuts
# longer words to the box) run past the panel's edges. Its stack (with the caption or without) centred in the band
# between the strip's tabs (bottom ~888) and our first rows' tops (the list's heading row's 483, the buttons' 428).
# Every place is in the page's own layout units, so it holds at every resolution and aspect the menu draws at.
# Stored hidden: the module shows it with its words (Coop_Minus_23).
TITLE = "Pa_CoopTitle_00"
TITLE_LAYOUT = "PaActorInfo_00"
TITLE_SIZE = (3184.0, 500.0)   # (PaItemMenu_00's Pa_Info_00)
TITLE_LINE = 1380.0            # (P_Element_00, the underline: test_coop_menu reads the real one)
TITLE_STACK = 150.0 + 64.0 + 160.0   # (N_Title_00, P_Element_00, Pa_Caption_00: the shown panes, the caption too)
SCREEN_LEFT = -1920.0          # (the layout's left edge: 3840 wide, x right from the centre)
TITLE_TOP = tab_layout.TITLE_TOP   # (kept clear under the strip's tabs)
COLUMN_WIDTH = 1080.0          # (P_SystemBg_00, the buttons' column panel: test_coop_menu reads the real one)
# Row 374: the top of our column panel = the bottom edge of the tab strip's header band (MenuOverlay_00's
# P_MenuHeader_00: y 40 under N_Header_00 at y 1000, 658 high: 1040 - 329 = 711; the same in the game's strip and in
# Character Select's; test_coop_menu reads the real ones). The page is centred on the screen (shown_page: place 0, 0).
COLUMN_TOP = tab_layout.COLUMN_TOP
INFO_BOX = 1600.0              # (PaItemMenu_00's P_InfoDeco_00, the box the game draws its 1380 heading line in)
TITLE_SCALE = COLUMN_WIDTH / INFO_BOX   # (0.675: the underline 931.5 of the panel's 1080, as 1380 of 1600)
TITLE_Y = tab_layout.TITLE_Y   # (centred in the band: 676.5)


def add_deco(d):
    """PaSystemMenu_00.buil with DECO: a part of DECO_LAYOUT (the game's list separator) at the list's x, between its
    heading row and the next, scaled DECO_SCALE, stored hidden. Needs the list (add_rows)."""
    panes, _ = ui_pack.read_layout(d)
    names = [p.name for p in panes]
    if ROW % 0 not in names or PANEL not in names:
        raise PauseMenuError("the layout has no list (%s) for the foot line" % (ROW % 0))
    if DECO in names:
        raise PauseMenuError("the layout has %s already" % DECO)
    if DECO_MARK[1] * DECO_SCALE > -ROW_STEP - ROW_SIZE[1]:
        raise PauseMenuError("the heading's ornament does not fit between two rows")
    sx, sy = _xy(d, ROW_SOURCE)
    return ui_pack.clone_parts(d, [ui_pack.Copy(ROW_SOURCE, DECO, (ROW_X - sx, DECO_Y - sy), parent=PANEL, hidden=True,
                                                part_layout=DECO_LAYOUT, size=DECO_SIZE,
                                                scale=(DECO_SCALE, DECO_SCALE))], new_id=_new_id)


def add_title(d):
    """PaSystemMenu_00.buil with TITLE: a part of TITLE_LAYOUT (the game's item-name heading) over the buttons' column,
    centred on its x (ROW_SOURCE's) and TITLE_Y, scaled TITLE_SCALE, stored hidden. Needs the list (add_rows): its band is over the list's first row."""
    panes, _ = ui_pack.read_layout(d)
    names = [p.name for p in panes]
    if TITLE in names:
        raise PauseMenuError("the layout has %s already" % TITLE)
    if TITLE_STACK * TITLE_SCALE > TITLE_TOP - (ROW_TOP + ROW_SIZE[1] / 2.0):
        raise PauseMenuError("the title does not fit between the strip's tabs and the first rows")
    if TITLE_LINE * TITLE_SCALE > COLUMN_WIDTH:
        raise PauseMenuError("the title's underline is wider than the buttons' column panel")
    _, sy = _xy(d, ROW_SOURCE)
    return ui_pack.clone_parts(d, [ui_pack.Copy(ROW_SOURCE, TITLE, (0.0, TITLE_Y - sy), hidden=True,
                                                part_layout=TITLE_LAYOUT, size=TITLE_SIZE,
                                                scale=(TITLE_SCALE, TITLE_SCALE))], new_id=_new_id)


# Row 339b (2b): a heart beside each player's row of the Players view: the game's own file-select heart, PaDataFileHeart_00
# (PaDataFileBtn_00's: its base, shadow and glow shown, the whole red heart P_HeartNormal_00 under N_InOut_00 both
# stored hidden: the module shows them), a part per row left of the page's buttons Pa_Button_00..HEARTS-1, outside
# their frame (BUTTON_WIDTH wide), on the buttons' column panel and inside the screen. Stored hidden: the module shows
# one beside each row that names a player (CoopPauseTab::PlayerHearts). No B_* pane: the System page makes no button of it.
HEART = "Pa_CoopHeart_%02d"
HEART_LAYOUT = "PaDataFileHeart_00"
HEARTS = 4                     # (the Players view's player rows: CoopPauseTab::kRows - 1)
HEART_SIZE = (80.0, 80.0)      # (its N_InOut_00; the glow 144 x 0.8, test_coop_menu reads the real ones)
HEART_GLOW = 144.0 * 0.8
BUTTON_WIDTH = 720.0           # (PaSystemMenu_00's Pa_Button_00..04)
HEART_GAP = 24.0               # (the glow's edge to the button's frame)
HEART_DX = -(BUTTON_WIDTH / 2.0 + HEART_GAP + HEART_GLOW / 2.0)   # (from a button's centre)


def add_hearts(d):
    """PaSystemMenu_00.buil with HEARTS parts of HEART_LAYOUT (the game's file-select heart), each HEART_DX left of the
    page's button of its number (same parent and y), stored HIDDEN at its own alpha 0. fix-charsel-tab-crash-0144: stored
    visible (row 434 P2, 24e11f482) these four parts are copied into the tab strip's Resident MenuOverlay_00 (row 374,
    Character Select) and its screen heap grew 1521 -> 2985 KB at boot (owner logs v0.14.3 vs rc-0144-4/7), which left
    StaticScreenHeap's top block 2830 KB for Character Select's CharacterMenu_00 (2991 KB): its layout build wrote through
    a NULL alloc (the Characters tab crash). Stored hidden the module primes each once, the first time it is lit
    (coop_pause_tab_module.cpp LightHeart: made visible at alpha 0, lit from the next present; never drawn
    uncalculated), as with the 0.14.3 pack. The part layout's own N_InOut_00 and P_HeartNormal_00 stay as the game
    stores them (hidden: the game's file select uses that layout too); the module shows them at the page's set-up."""
    panes, _ = ui_pack.read_layout(d)
    names = [p.name for p in panes]
    buttons = ["Pa_Button_%02d" % i for i in range(HEARTS)]
    for name in buttons:
        if name not in names:
            raise PauseMenuError("the layout has no %s for a heart" % name)
    if HEART % 0 in names:
        raise PauseMenuError("the layout has the hearts already")
    for name in buttons:
        x = _xy(d, name)[0] + ui_pack.frame_offset(d, name, TAB_ROOT)[0] + HEART_DX
        if x - HEART_GLOW / 2.0 < SCREEN_LEFT:
            raise PauseMenuError("a heart left of %s would be off the screen" % name)
    copies = [ui_pack.Copy(b, HEART % i, (HEART_DX, 0.0), alpha=0.0, hidden=True, part_layout=HEART_LAYOUT, size=HEART_SIZE)
              for i, b in enumerate(buttons)]
    return ui_pack.clone_parts(d, copies, new_id=_new_id)


COLUMN = "P_CoopColumn_00"       # row 339b: the buttons' column's panel on our - page
COLUMN_SOURCE = "P_SystemBg_00"  # (PlusMenu_00's: the System page's own column panel behind its buttons, 1080 x 2200,
                                 # texture SystemMenuBg_00; Common has no part layout with it, so the pane itself is
                                 # copied: snail_uiedit's clone of the pane with its material and passes)


def _global_xy(layout, name):
    off = ui_pack.frame_offset(layout, name, TAB_ROOT)
    x, y = _xy(layout, name)
    return off[0] + x, off[1] + y


def _copy_picture(src, dst, source, name):
    """A copy of the picture pane `source` of the editor `src` named `name`, for the editor `dst`: its material, passes
    and textures (by name) with it; its colours and alpha are indices into its layout's own tables (root +0x1c8,
    +0x1e8): each is given the index of the same value in dst's tables (none: refused)."""
    from . import snail_uiedit
    new = src.clone(source, name)
    if new.material is None or new.typed is None or new.ext is not None:
        raise PauseMenuError("%s is not a picture pane with a material" % source)
    have, want = snail_uiedit.palette(dst.lay), snail_uiedit.palette(src.lay)
    colours = []
    for i in new.material.get("<6I", 0x18):
        if i >= len(want):
            raise PauseMenuError("%s's colour %d is not in its layout's palette" % (source, i))
        if want[i] not in have:   # (a colour dst has no entry for: put at the palette's end, no other index moves)
            _palette_add(dst.lay, want[i])
            have.append(want[i])
        colours.append(have.index(want[i]))
    new.material.set("<6I", 0x18, *colours)
    alphas = [bytes(x.buf[:20]) for x in dst.lay.root.ptr[0x1E8].items]   # (5 floats; the last one padded to 8)
    view = new.view
    a = view.alpha_index
    theirs = src.lay.root.ptr[0x1E8].items
    if a >= len(theirs) or bytes(theirs[a].buf[:20]) not in alphas:
        raise PauseMenuError("%s's alpha %d is not in the layout's table" % (source, a))
    view.alpha_index = alphas.index(bytes(theirs[a].buf[:20]))
    return new


def _palette_add(lay, rgba):
    """One more colour at the end of a layout's palette (root +0x1c8: {entries, count, 16}, 4 floats each)."""
    r = lay.root
    n = r.get("<I", 0x1C8 + 8)[0]
    leaf = r.ptr[0x1C8]
    del leaf.buf[16 * n:]
    leaf.buf += struct.pack("<4f", *rgba)
    r.set("<I", 0x1C8 + 8, n + 1)


def add_column(d, pages):
    """PaSystemMenu_00.buil with COLUMN: a copy of the System page's own column panel (pages: PlusMenu_00.buil's
    COLUMN_SOURCE) where it stands on the System page (its place on the + pages' strip less the System page's), the
    RootPane's first child (drawn first: behind the buttons), stored hidden: the System page has its own behind it,
    so only the module shows ours (on our - page). The pane's colours and alpha are indices into its layout's own
    tables (root +0x1c8, +0x1e8): each is given the index of the same value in this layout's tables (none: refused)."""
    from . import snail_layout
    src, dst = _editors(pages, d)
    for name in (COLUMN_SOURCE, SYSTEM_PAGE):
        if name not in src.names():
            raise PauseMenuError("the pages' layout has no %s" % name)
    if COLUMN in dst.names():
        raise PauseMenuError("the layout has %s already" % COLUMN)
    new = _copy_picture(src, dst, COLUMN_SOURCE, COLUMN)
    view = new.view
    bx, by = _global_xy(pages, COLUMN_SOURCE)
    px, py = _global_xy(pages, SYSTEM_PAGE)
    view.pos = (bx - px, by - py)
    # Row 374 (rc17): with a Character Select mod our - page is a part of the tab strip's own MenuOverlay_00, made LAST
    # (add_minus_page: a pane put in ahead of the strip's own crashed the game at the title, rc17b), so it draws over
    # the strip. The System page's panel is 2200 high (the whole screen and the strip's header band): ours ends at the
    # header band's bottom edge, so the tab row above it stays the strip's.
    w, h = view.size
    bottom = view.pos[1] - h / 2.0
    top = min(view.pos[1] + h / 2.0, COLUMN_TOP)
    view.size = (w, top - bottom)
    view.pos = (view.pos[0], (top + bottom) / 2.0)
    view.visible = False
    dst.insert(TAB_ROOT, [new], at=1)
    return snail_layout.build(dst.lay)


# Owner 12-09 (owner8: "our native tabs are all not aligned properly"): the list's card. Row 339b showed the System page's
# own card behind our list through its capture (PaSystemController_00: P_BG_00 under the capture C_Base_00, drawn by
# P_Base_00 from _CapturePane_2), the one capture-drawn thing on our page. A capture does not follow the transform the
# menus are fitted with on a window narrower than 16:9 (Longshot's host/hos_wide_ui.c: "a capture's wider transform does
# not widen what it captures"): in local co-op's 960 x 1032 windows the card came out about 0.84 of its size against our
# rows, the first row above it. CARD is a copy of the card's own picture P_BG_00 itself (textures CmnPaperWindowBurn_00,
# CmnPaperWindowMask_00, Paper_00), a plain picture in our layout, so it is drawn and fitted as the rows are at every
# window size; and it is laid out round the rows with even margins (CARD_PAD each side, left = right, top = bottom),
# where the captured one was the System page's size with 15 to spare above and below the rows.
CARD = "P_CoopCard_00"
CARD_LAYOUT = "PaSystemController_00.buil"   # (the System page's controls guide: its card under its capture)
CARD_SOURCE = "P_BG_00"
# P1 (the frame): the card is the picture at its native size (tab_layout.PANEL), the PANEL's first child.


_EDITOR_ERRORS = (KeyError, IndexError, ValueError, AssertionError, struct.error)


def _editors(*layouts):
    """snail_uiedit Editors of the layouts; a layout it cannot read raises PauseMenuError (the pack's refusal)."""
    from . import snail_layout, snail_uiedit
    try:
        return [snail_uiedit.Editor(snail_layout.Layout(bytes(d))) for d in layouts]
    except _EDITOR_ERRORS as e:
        raise PauseMenuError("a layout the pane editor cannot read (%s: %s)" % (type(e).__name__, e)) from e


def add_card(d, controller):
    """PaSystemMenu_00.buil with CARD: a copy of the System page's card picture (controller: CARD_LAYOUT's
    CARD_SOURCE) at its native size at tab_layout.PANEL, PANEL's first child (drawn first: behind the rows), stored
    hidden: only the module shows it (on our - page). Needs the panel (add_panel)."""
    from . import snail_layout
    src, dst = _editors(controller, d)
    if CARD_SOURCE not in src.names():
        raise PauseMenuError("%s has no %s" % (CARD_LAYOUT, CARD_SOURCE))
    if PANEL not in dst.names():
        raise PauseMenuError("the layout has no %s for the card" % PANEL)
    if CARD in dst.names():
        raise PauseMenuError("the layout has %s already" % CARD)
    new = _copy_picture(src, dst, CARD_SOURCE, CARD)
    r = tab_layout.PANEL
    view = new.view
    if tuple(view.size) != (r.w, r.h):
        raise PauseMenuError("%s is %s, not the card's native %s" % (CARD_SOURCE, tuple(view.size), (r.w, r.h)))
    view.pos, view.scale = (r.x, r.y), (1.0, 1.0)
    view.visible = False
    dst.insert(PANEL, [new], at=dst.names().index(PANEL) + 1)
    return snail_layout.build(dst.lay)


PANEL_SOURCE = "N_InOut_00"   # (a null pane of the System page's own, copied without its children for the panel)


def add_panel(d):
    """PaSystemMenu_00.buil with PANEL: a null pane (a copy of PANEL_SOURCE alone) at the root's (0, 0), scale 1,
    stored SHOWN (it draws nothing; its children are stored hidden), the root's last child, so the frame's panes go
    under it (ui_pack.clone_parts: a new pane is the last). The game's System page and Longshot Settings never move it."""
    from . import snail_layout
    dst, = _editors(d)
    if PANEL in dst.names():
        raise PauseMenuError("the layout has %s already" % PANEL)
    if PANEL_SOURCE not in dst.names() or TAB_ROOT not in dst.names():
        raise PauseMenuError("the layout has no %s" % PANEL_SOURCE)
    new = dst.clone(PANEL_SOURCE, PANEL)
    if new.material is not None or new.typed is not None:
        raise PauseMenuError("%s is not a null pane" % PANEL_SOURCE)
    view = new.view
    view.pos, view.scale = (0.0, 0.0), (1.0, 1.0)
    view.visible = True
    dst.insert(TAB_ROOT, [new])
    return snail_layout.build(dst.lay)


NOTE = tab_layout.NOTE_PANE
NOTE_LAYOUT = "PaMenuMessage_00"   # (the game's message box: Key Items' "not open yet" note; our empty-state note)
PAGE_KEYS = tab_layout.KEY_PANES
PAGE_KEY_LAYOUTS = ("PaControllerKeyL_00", "PaControllerKeyR_00")   # (the System page's ZL / ZR keys' parts)


def add_note(d):
    """PaSystemMenu_00.buil with NOTE: a part of NOTE_LAYOUT under PANEL at tab_layout.NOTE, scaled to fit it, stored
    hidden."""
    names = [p.name for p in ui_pack.read_layout(d)[0]]
    if PANEL not in names:
        raise PauseMenuError("the layout has no %s for the note" % PANEL)
    if NOTE in names:
        raise PauseMenuError("the layout has %s already" % NOTE)
    sx, sy = _xy(d, ROW_SOURCE)
    r, k = tab_layout.NOTE, tab_layout.NOTE_SCALE
    return ui_pack.clone_parts(d, [ui_pack.Copy(ROW_SOURCE, NOTE, (r.x - sx, r.y - sy), parent=PANEL, hidden=True,
                                                part_layout=NOTE_LAYOUT, size=tab_layout.NOTE_SIZE, scale=(k, k))],
                               new_id=_new_id)


def add_page_keys(d):
    """PaSystemMenu_00.buil with the paging keys (PAGE_KEYS): parts of the game's ZL / ZR keys under PANEL, each icon
    inside FOOT's end (tab_layout.KEY_PARTS), stored hidden; the module hides their labels."""
    names = [p.name for p in ui_pack.read_layout(d)[0]]
    if PANEL not in names:
        raise PauseMenuError("the layout has no %s for the paging keys" % PANEL)
    if any(k in names for k in PAGE_KEYS):
        raise PauseMenuError("the layout has the paging keys already")
    sx, sy = _xy(d, ROW_SOURCE)
    return ui_pack.clone_parts(d, [ui_pack.Copy(ROW_SOURCE, name, (x - sx, y - sy), parent=PANEL, hidden=True,
                                                part_layout=lay, size=tab_layout.KEY_PART_SIZE)
                                   for name, lay, (x, y) in zip(PAGE_KEYS, PAGE_KEY_LAYOUTS, tab_layout.KEY_PARTS)],
                               new_id=_new_id)


def frame_layout(d, pages, controller):
    """THE frame (design-native-tabs-redesign P1), one build for the pack (make) and the merge (merge_tables): the
    System page's own layout with our System button, the - page's help, title and hearts in the left column, the
    column's panel (pages: PlusMenu_00.buil), then PANEL with the card (controller: PaSystemController_00.buil), the
    8 rows, the foot line, the note and the paging keys under it, every place from tab_layout. Made whole or raises
    (a layout that has any of it already raises too: never doubled)."""
    if pages is None or controller is None:
        raise PauseMenuError("the frame needs %s and %s" % (PAGES_LAYOUT, CARD_LAYOUT))
    d = add_column(add_hearts(add_title(add_help(add_system_buttons(d)))), pages)
    return add_page_keys(add_note(add_deco(add_rows(add_card(add_panel(d), controller)))))


def _xy(d, name):
    panes, _ = ui_pack.read_layout(d)
    for p in panes:
        if p.name == name:
            return struct.unpack_from("<ff", d, p.record + 0x1c)
    raise PauseMenuError("the layout has no %s" % name)


# ---------------------------------------------------------------------------------------- build

def build(romfs, out_romfs, dicts, table, write, recompress, log=print, strings=ui_pack.STRINGS, run=None,
          minus_page=True):
    """The Common archive and every language's messages from the romfs folder, into out_romfs
    (write(out_romfs, rel, bytes)); their size table entries grown (`table`: rstb.Rstb). Returns
    the files written. `run`: the pack run's shared view (ui_pack.PackRun), the one the title rows'
    step (title_menu.build) used too, so each language archive keeps both steps' labels and grows
    once; a view of its own when None. All or nothing, as title_menu.build: a failure raises before
    anything is written, so the pack never holds the tab without its page and texts."""
    run = run or ui_pack.PackRun(romfs, table)
    files, growth = make(run, dicts, recompress, strings, minus_page)
    run.check(growth)
    run.commit(files, growth)
    for rel, data in files.items():
        write(out_romfs, rel, data)
    log("pause menu: the - menu's tabs and their page, System's Longshot Settings button (%s, %s; %d languages)"
        % (OVERLAY_LAYOUT, SYSTEM_LAYOUT, len(files) - 1))
    return list(files)


def make(reader, dicts, recompress, strings=ui_pack.STRINGS, minus_page=True):
    """({rel: compressed bytes}, [(rel, plain length read, plain length made, required)]) for the
    Common archive and every language's messages (ui_pack.PackRun's growth); raises PauseMenuError
    (or the reader's error) when any one cannot be made. minus_page False: the strip gets the - menu's tabs without
    MINUS_PAGE (co-op's own screen has it: coop_menu.py)."""
    from . import sarc
    files, growth = {}, []
    raw = reader.read(COMMON_ARCHIVE)
    plain = dicts.decompress(raw)
    entries = sarc.read_entries(plain)
    # (the tab strip, MenuOverlay_00, gets the - menu's tabs and their page, placed where a shown + page sits)
    pages = [data for name, data in entries if name == PAGES_LAYOUT]
    if not pages:
        raise PauseMenuError("%s has no %s" % (COMMON_ARCHIVE, PAGES_LAYOUT))
    read = entries
    place, size = shown_page(pages[0])
    overlay = (lambda d: add_guide_key(add_minus_page(add_tab(d), place, size))) if minus_page \
        else (lambda d: add_guide_key(add_tab(d)))   # (row 339b: the footer's A key last, found by name)
    controllers = [data for name, data in entries if name == CARD_LAYOUT]
    system = lambda d: frame_layout(d, pages[0], controllers[0] if controllers else None)
    for layout, edit in ((OVERLAY_LAYOUT, overlay), (SYSTEM_LAYOUT, system)):
        olds = [data for name, data in entries if name == layout]
        if not olds:
            raise PauseMenuError("%s has no %s" % (COMMON_ARCHIVE, layout))
        entries, new = ui_pack.edit_entries(entries, layout, edit)   # (every copy of the layout)
        growth.append((layout, len(olds[0]), len(new[olds[0]]), False))
    # The other players' hearts on the game's HUD (party_hud.py): one more layout of the same archive, which has one
    # writer. Not required: a game whose HUD is not as read keeps its own, and the module draws its blocks as before.
    from . import party_hud
    olds = [data for name, data in entries if name == party_hud.LAYOUT]
    if olds:
        try:
            with_party, new = ui_pack.edit_entries(entries, party_hud.LAYOUT, party_hud.add_party)
            ui_pack.check_own_parts(read, with_party, COMMON_ARCHIVE)
        except ui_pack.UiPackError as e:
            print("pause menu: the HUD keeps the game's own layout, no hearts of the other players on it (%s)" % e)
        else:
            entries = with_party
            growth.append((party_hud.LAYOUT, len(olds[0]), len(new[olds[0]]), False))
    ui_pack.check_own_parts(read, entries, COMMON_ARCHIVE)   # (every part's layout in Common: the game's own rule)
    archive = sarc.write(entries, data_align=16)   # (as the game's own: 16)
    growth.append((COMMON_ARCHIVE, len(plain), len(archive), True))
    files[COMMON_ARCHIVE] = recompress(dicts, raw, archive)
    for rel in sorted(reader.glob(MALS_GLOB)):
        ours = ui_pack.load_strings(ui_pack.language_of(rel), strings)
        raw = reader.read(rel)
        plain = dicts.decompress(raw)
        msgs = sarc.read_entries(plain)
        have = {name for name, _ in msgs}
        if OVERLAY_MSG not in have or PAGES_MSG not in have:
            continue
        for f in (OVERLAY_MSG, PAGES_MSG):
            if not ours.get(f):
                raise PauseMenuError("the strings have no [%s]" % f)
        packed = sarc.write([(name, ui_pack.add_labels(data, ours[name], replace=True)
                              if name in (OVERLAY_MSG, PAGES_MSG) else data) for name, data in msgs], data_align=16)
        growth.append((rel, len(plain), len(packed), True))
        files[rel] = recompress(dicts, raw, packed)
    if len(files) < 2:
        raise PauseMenuError("no language has %s and %s" % (OVERLAY_MSG, PAGES_MSG))
    return files, growth
