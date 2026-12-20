"""Co-op's form swap screen, CoopFormSwap_00: the playable-enemies swap menu (row 342, reports/forms-design-342.md
section 4, phase P-MENU) in the look of the game's own item choice (the R hold), built from the player's own files at
pack time. Nothing of the game is in this file.

The game's item choice, read from the 1.1.1 romfs (UI/Layout2Archive/Common, Mals/<lang>):
  RSDB/UIScreen row ShortCut_00: Class UIShortCutScreen, BodyLayoutFile ShortCut_01, IsEnableControl, DrawUnitId 1,
      IsAllocTextureDataOnInitialize, SortKey 6700 (ShortCutBG_00, its backdrop screen, 6500; the HUD 6001).
  ShortCut_01.buil: P_Bg_00, C_CaptureR_00 / C_CaptureL_00 (288 wide at x +-1776: the list's edges), N_InOut_00 >
      Pa_Guide_02 ("Back", B), Pa_SlideListB_00 (a PaShortCutSlideList_00), Pa_SortWindow_00, A_Guide_00 >
      Pa_Guide_01 ("Sort"), A_Guide_01 > Pa_Guide_00 ("Select"); its animations In and Out (as SimpleInfo_00's).
  PaShortCutSlideList_00.buil: N_Cursor_00 (the fixed cursor), P_CursorLine_00 (its frame, 440 wide), N_Arrow_00/01
      (x -220 / +220: the frame's edges), T_Text_00 (the name under the cursor), S_ScissorHT_00 > N_SlideList_00 (where
      the game puts its slots at run time: the layout holds none).
  PaItemBtn_00.buil (a slot): N_ShortCut > P_ShortcutBg_01 (380 wide), N_Item_00 > ... > Pa_ReplaceIcon_00 (the
      picture), N_Num_00 > T_ItemNum_00 (the count). The one slot the game stores in a layout, PlayerStatus_00's
      Pa_SelectItem_00, has the pane size (380, 492).
  LayoutMsg/ShortCut_01.msbt: Pa_Guide_00-T_Guide_00 "Select", Pa_Guide_01-T_Guide_00 "Sort", Pa_Guide_02-T_Guide_00
      "Back", each with its button letter in Pa_Guide_NN-T_Icon_00 (Back: U+E041, the B letter, docs/game-ui.md).

What the pack makes (all or nothing; any file not as expected is a FormSwapError and the screen is left out: the
module then finds no CoopFormSwap_00 and D-pad Down keeps P1's hold toggle, coop_enemy_forms_game.h StripCanShow):
  UI/Layout2Archive/Common: CoopFormSwap_00.buil, ShortCut_01 under our name with
      - the sort window and the Sort guide (A_Guide_00) stored hidden (the swap list has no sort),
      - SLOTS slot parts Pa_FormSlot_00.. of the game's own PaItemBtn_00 in a row under the cursor (slot SLOTS // 2 under
        it), at the height of the list's own N_SlideList_00, one cursor frame (P_CursorLine_00's width) apart, the pane
        size of the game's own stored slot; each part of the screen's root (the root's subtree reaches the last pane:
        ui_pack.clone_parts), so nothing the layout had moves. Every place is read from the files (slot_places), none
        typed in here; the row must fit between the list's edges or the screen is left out.
  UI/LayoutArchiveCategory: CoopFormSwap_00 listed under Common (in name order).
  RSDB/UIScreen: its row, Class UISimpleInfoScreen (the banner's class: it reads no pad and fills nothing; co-op opens
      and closes it by vtable slots 5 and 6, as the chat window CoopTalk_00), no IsEnableControl, the item choice's
      DrawUnitId (not its IsAllocTextureDataOnInitialize, row 500: the module sets the slots' pictures through the game's
      own picture object, coop_native_icon.h, which makes its own texture holder), SortKey between the item choice's
      backdrop and the item choice itself (only one of the two is ever open: the swap opens on D-pad Down).
  Mals/*: LayoutMsg/CoopFormSwap_00.msbt, a copy of ShortCut_01.msbt in each language (the guides' words are the
      game's own; no new text), the Select guide's letter the A button's (U+E040, docs/game-ui.md: A picks, as letting
      go of D-pad Down does).
"""
import copy
import struct

from . import coop_menu, pause_menu, ui_pack

SCREEN = "CoopFormSwap_00"             # the screen's and its layout's name (hookshot/src/coop_form_swap_screen.h)
SOURCE = "ShortCut_01"                 # the item choice's layout
SOURCE_ROW = "ShortCut_00"             # its UIScreen row
SOURCE_CLASS = "UIShortCutScreen"
BACKDROP_ROW = "ShortCutBG_00"         # the item choice's backdrop screen (under ours)
CLASS = "UISimpleInfoScreen"           # the banner's class (coop_talk.CLASS)
BANNER = "SimpleInfo_00"
LIST = "PaShortCutSlideList_00"        # the list part's layout
LIST_PART = "Pa_SlideListB_00"         # the list part in ShortCut_01
SLOT = "PaItemBtn_00"                  # the slot part's layout
SLOT_HOLDER = "PlayerStatus_00"        # the layout that stores a slot (its pane size)
SLOT_NAME = "Pa_FormSlot_%02d"
SLOTS = 7                              # slots shown: the cursor's and 3 each side (coop_enemy_forms_ui.h kSwapSlots)
SLOT_SOURCE = "Pa_Guide_00"            # the part whose record the slot parts are made from (another part layout)
HIDE = ("A_Guide_00", "Pa_SortWindow_00")
# What the module looks for or writes: the list part (the screen is the one of the banner's class with it), the name
# under the cursor, the Select / Back guides.
NEEDED = (LIST_PART, "N_InOut_00", "A_Guide_01", "Pa_Guide_00", "Pa_Guide_02", "C_CaptureR_00")
LIST_NEEDED = ("N_Cursor_00", "P_CursorLine_00", "N_Arrow_00", "N_Arrow_01", "T_Text_00", "N_SlideList_00")
SLOT_NEEDED = ("P_ShortcutBg_01", "Pa_ReplaceIcon_00", "N_ReplaceIcon_00", "N_Num_00")
SELECT_ICON = "Pa_Guide_00-T_Icon_00"
A_LETTER = ""
COMMON_ARCHIVE = pause_menu.COMMON_ARCHIVE
CATEGORY = coop_menu.CATEGORY
SCREENS = "RSDB/UIScreen.Product.111.rstbl.byml.zs"
MALS_GLOB = pause_menu.MALS_GLOB
MSG = "LayoutMsg/%s.msbt"
COPIES = coop_menu.COPIES
# Not IsAllocTextureDataOnInitialize (row 500/448, fix-500c): it keeps the item choice's texture data in the UI
# parent heap all game long (the row is Resident), the room the 1.5 MB LoadingFade_00 screen needs at every load;
# the module sets the slots' pictures through the game's own picture object (coop_native_icon.h; it makes its own
# texture holder, so it needs no such key; the module logs 'form swap screen: pictures: ... load state' to confirm the
# load), as SimpleInfo_00 and CoopTalk_00 (the same class, Resident, no such key) set none.
ROW_KEYS_FROM_SOURCE = ("DrawUnitId",)
# Rows 516-518 (0.13.3 black screen at loading zones, fix-518): the game makes LoadingFade_00 (no LifetimeGroup,
# IsHeapReverse, HeapInitialSize 1.5 MB) on demand at every scene change and unloads it after, so each load needs one
# fresh 1.5 MB block from StaticScreenHeap (29244 KB, coop: memory: ui screens' heap); later in a run that block is
# not there (pool kind 0x3b not made, 0076) and the scene-change event never ends. NoUnload (the game's own group:
# SaveLoadIcon_00 and 5 more) makes it the first time it is needed (the first load, the heap still whole) and keeps
# it, so no later load asks the heap again. Merged into a mod's table as the pack's other changed rows (Title_00).
LOADING_FADE = "LoadingFade_00"
LOADING_FADE_GROUP = "NoUnload"


class FormSwapError(ValueError):
    pass


def _panes(d, what):
    try:
        panes, _ = ui_pack.read_layout(d)
    except ui_pack.UiPackError as e:
        raise FormSwapError("%s: %s" % (what, e)) from e
    return {p.name: p for p in panes}


def pane(d, name, what="the layout"):
    """(tx, ty, w, h) of a pane as stored (translate in its parent's frame, size)."""
    by = _panes(d, what)
    if name not in by:
        raise FormSwapError("%s has no %s" % (what, name))
    rec = by[name].record
    tx, ty = struct.unpack_from("<2f", d, rec + 0x1c)
    w, h = struct.unpack_from("<2f", d, rec + 0x2c)
    return tx, ty, w, h


def origin(d, name, what="the layout"):
    """(x, y): where a pane's own origin sits in its layout's root frame (ui_pack.frame_offset + its translate)."""
    tx, ty, _, _ = pane(d, name, what)
    try:
        fx, fy = ui_pack.frame_offset(d, name, "RootPane")
    except ui_pack.UiPackError as e:
        raise FormSwapError("%s: %s" % (what, e)) from e
    return fx + tx, fy + ty


def slot_size(holder):
    """The pane size (w, h) of the game's own stored slot: the part of SLOT_HOLDER showing SLOT."""
    try:
        parts = ui_pack.part_layouts(holder)
    except ui_pack.UiPackError as e:
        raise FormSwapError("%s: %s" % (SLOT_HOLDER, e)) from e
    found = [p for p, layout in parts if layout == SLOT]
    if not found:
        raise FormSwapError("%s has no part of %s" % (SLOT_HOLDER, SLOT))
    _, _, w, h = pane(holder, found[0], SLOT_HOLDER)
    if not (w > 0 and h > 0):
        raise FormSwapError("%s's %s has no size" % (SLOT_HOLDER, found[0]))
    return w, h


def slot_places(screen, slide, slot):
    """[(x, y)] of the SLOTS slots in the screen layout's root frame: a row at the height of the list's N_SlideList_00,
    slot SLOTS // 2 under the cursor (N_Cursor_00's x), one cursor frame (P_CursorLine_00's width) apart. Refused when
    the frame is not the one the arrows mark (N_Arrow_00/01 at its edges), or the row does not fit between the list's
    edges (C_CaptureR_00's inner edge, mirrored)."""
    by = _panes(screen, SOURCE)
    for n in NEEDED:
        if n not in by:
            raise FormSwapError("%s has no %s" % (SOURCE, n))
    sub = _panes(slide, LIST)
    for n in LIST_NEEDED:
        if n not in sub:
            raise FormSwapError("%s has no %s" % (LIST, n))
    item = _panes(slot, SLOT)
    for n in SLOT_NEEDED:
        if n not in item:
            raise FormSwapError("%s has no %s" % (SLOT, n))
    lx, ly = origin(screen, LIST_PART, SOURCE)
    cx, _ = origin(slide, "N_Cursor_00", LIST)
    _, ry = origin(slide, "N_SlideList_00", LIST)
    _, _, pitch, _ = pane(slide, "P_CursorLine_00", LIST)
    ax0, _ = origin(slide, "N_Arrow_00", LIST)
    ax1, _ = origin(slide, "N_Arrow_01", LIST)
    if not pitch > 0 or abs((ax1 - ax0) - pitch) > 0.5 or abs((ax0 + ax1) / 2 - cx) > 0.5:
        raise FormSwapError("%s's cursor frame (%.1f wide) is not the one its arrows mark (%.1f, %.1f)" %
                            (LIST, pitch, ax0, ax1))
    _, _, bg_w, _ = pane(slot, "P_ShortcutBg_01", SLOT)
    ex, _ = origin(screen, "C_CaptureR_00", SOURCE)
    _, _, ew, _ = pane(screen, "C_CaptureR_00", SOURCE)
    edge = ex - ew / 2 - (lx + cx)
    half = SLOTS // 2
    if half * pitch + bg_w / 2 > edge:
        raise FormSwapError("%d slots %.1f apart do not fit between the list's edges (%.1f each side)" %
                            (SLOTS, pitch, edge))
    return [(lx + cx + (i - half) * pitch, ly + ry) for i in range(SLOTS)]


def make_layout(screen, slide, slot, holder):
    """CoopFormSwap_00.buil from the item choice's layout (see the notes)."""
    if coop_menu.layout_name(screen) != SOURCE:
        raise FormSwapError("the layout is not %s" % SOURCE)
    places = slot_places(screen, slide, slot)
    size = slot_size(holder)
    tx, ty, _, _ = pane(screen, SLOT_SOURCE, SOURCE)
    # (a copy of SLOT_SOURCE under the root keeps its own translate plus the move: so move = place - its translate)
    copies = [ui_pack.Copy(SLOT_SOURCE, SLOT_NAME % i, move=(x - tx, y - ty), parent="RootPane", part_layout=SLOT,
                           size=size) for i, (x, y) in enumerate(places)]
    try:
        d = coop_menu.hide(coop_menu.rename(screen, SCREEN), HIDE)
        return ui_pack.clone_parts(d, copies)
    except (coop_menu.CoopMenuError, ui_pack.UiPackError) as e:
        raise FormSwapError(str(e)) from e


def add_category(cat):
    """The layout category table with SCREEN under Common, before the first name greater (case ignored)."""
    names = cat.get("Common") if isinstance(cat, dict) else None
    if not isinstance(names, list) or SOURCE not in names:
        raise FormSwapError("the layout category table has no Common list with %s" % SOURCE)
    if SCREEN not in names:
        at = next((i for i, n in enumerate(names) if str(n).lower() > SCREEN.lower()), len(names))
        names.insert(at, SCREEN)
    return cat


def add_row(rows):
    if not isinstance(rows, list):
        raise FormSwapError("the screens table is not a list")
    by = {r.get("Name"): r for r in rows if isinstance(r, dict)}
    src = by.get(SOURCE_ROW)
    if not src or src.get("BodyLayoutFile") != SOURCE or src.get("Class") != SOURCE_CLASS:
        raise FormSwapError("the screens table has no %s row of %s on %s" % (SOURCE_ROW, SOURCE_CLASS, SOURCE))
    banner = by.get(BANNER)
    if not banner or banner.get("Class") != CLASS:
        raise FormSwapError("the screens table has no %s row of %s" % (BANNER, CLASS))
    back = by.get(BACKDROP_ROW)
    top, low = src.get("SortKey"), back.get("SortKey") if back else None
    if not isinstance(top, int) or not isinstance(low, int) or top - low < 2:
        raise FormSwapError("no sort key between %s and %s" % (BACKDROP_ROW, SOURCE_ROW))
    row = {"ArchiveCategory": ["Common"], "BodyLayoutFile": SCREEN, "Class": CLASS, "LifetimeGroup": "Resident",
           "Name": SCREEN, "SortKey": top - 1}
    for k in ROW_KEYS_FROM_SOURCE:
        if k in src:
            row[k] = copy.deepcopy(src[k])
    rows = [r for r in rows if r.get("Name") != SCREEN] + [row]
    rows = [keep_loading_fade(r) for r in rows]
    rows.sort(key=lambda r: str(r.get("Name", "")).encode())
    return rows


def keep_loading_fade(row):
    """Rows 516-518: LoadingFade_00's row with LifetimeGroup NoUnload (LOADING_FADE_GROUP); any other row as it is.
    A row that has a LifetimeGroup already (another mod's choice) stays as it is."""
    if row.get("Name") != LOADING_FADE or "LifetimeGroup" in row:
        return row
    out = dict(row)
    out["LifetimeGroup"] = LOADING_FADE_GROUP
    return out


def make_messages(data):
    """Our copy of ShortCut_01.msbt: the Select guide's letter the A button's."""
    try:
        return ui_pack.add_labels(data, {SELECT_ICON: A_LETTER}, replace=True)
    except ui_pack.UiPackError as e:
        raise FormSwapError("%s: %s" % (MSG % SOURCE, e)) from e


def make(reader, dicts, recompress):
    """({rel: file bytes as the game reads them}, growth) for every file of the screen; raises FormSwapError (or
    UiPackError) when any one cannot be made. Reads through `reader` (the pack run's view)."""
    from . import byml, sarc
    files, growth = {}, []
    raw = reader.read(COMMON_ARCHIVE)
    plain = dicts.decompress(raw)
    entries = sarc.read_entries(plain)
    have = dict(entries)
    for n in (SOURCE, LIST, SLOT, SLOT_HOLDER):
        if n + ".buil" not in have:
            raise FormSwapError("%s has no %s" % (COMMON_ARCHIVE, n + ".buil"))
    if SCREEN + ".buil" in have:
        raise FormSwapError("%s has %s already" % (COMMON_ARCHIVE, SCREEN + ".buil"))
    ours = make_layout(have[SOURCE + ".buil"], have[LIST + ".buil"], have[SLOT + ".buil"],
                       have[SLOT_HOLDER + ".buil"])
    ui_pack.check_own_parts(entries, entries + [(SCREEN + ".buil", ours)], COMMON_ARCHIVE)
    entries = entries + [(SCREEN + ".buil", ours)] * COPIES
    archive = sarc.write(entries, data_align=16)
    growth.append((COMMON_ARCHIVE, len(plain), len(archive), True))
    files[COMMON_ARCHIVE] = recompress(dicts, raw, archive)
    raw = reader.read(CATEGORY)
    plain = dicts.decompress(raw)
    made = byml.dumps(add_category(byml.loads(plain)))
    growth.append((CATEGORY, len(plain), len(made), True))
    files[CATEGORY] = recompress(dicts, raw, made)
    rel, data, grew = ui_pack.edit_screens(reader, dicts, recompress, add_row)
    files[rel] = data
    growth.append(grew)
    langs = 0
    for rel in sorted(reader.glob(MALS_GLOB)):
        raw = reader.read(rel)
        plain = dicts.decompress(raw)
        msgs = sarc.read_entries(plain)
        names = {n for n, _ in msgs}
        if MSG % SOURCE not in names or MSG % SCREEN in names:
            continue
        msgs.append((MSG % SCREEN, make_messages(dict(msgs)[MSG % SOURCE])))
        packed = sarc.write(msgs, data_align=16)
        growth.append((rel, len(plain), len(packed), True))
        files[rel] = recompress(dicts, raw, packed)
        langs += 1
    if langs == 0:
        raise FormSwapError("no language has %s" % (MSG % SOURCE))
    return files, growth


def build(romfs, out_romfs, dicts, table, write, recompress, log=print, run=None):
    """The files into out_romfs (write(out_romfs, rel, bytes)), their size-table entries grown; all or nothing.
    Returns the files written."""
    run = run or ui_pack.PackRun(romfs, table)
    files, growth = make(run, dicts, recompress)
    run.check(growth)
    run.commit(files, growth)
    for rel, data in files.items():
        write(out_romfs, rel, data)
    log("co-op's form swap screen: %s, the item choice's layout with %d slots (%d files)" % (SCREEN, SLOTS, len(files)))
    return list(files)


def sources():
    """The game's files this is made from besides the pause menu's (build.py nup_menu_files)."""
    return [CATEGORY, SCREENS]
