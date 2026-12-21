"""Co-op's chat window, CoopTalk_00: chat from other players in the game's own talk window, the speaker's name in its
name plate, as when an NPC talks (row 340; the owner, 2026-11-29: "when players type to one another it appears as like
an in game text with their name in the corner like when you talk to an npc").

Not the game's own talk screen. Its row (RSDB/UIScreen MessageDialog_00) is Class MessageDialogScreen with
IsEnableControl, and its step (slot 96, f_80795090) is the talk's state machine, fed by the message manager and reading
the pad (gated on the manager's byte the Sequence node SeqOneShotSetIsEnableMessageDialogCtrl writes): opened by co-op
it would take A and clash with every real talk (reports/chat-box-340.md). So the talk window's LAYOUT on a screen that
reads no input, built from the player's own files at pack time:

  UI/Layout2Archive/Common: CoopTalk_00.buil, four copies as the game's layouts: MessageDialog_00's layout under our
      name (its frame P_MessageBase_00 and deco, the text T_Message_00, the name plate N_Name_00 / T_Name_00, its In,
      Out and Type animations, as the game stores it: the other window kinds, the Navi plate and the reply buttons
      already stored hidden), with the A prompt (N_ABtn_00) and the reply buttons' group (N_Btn_00) stored hidden too:
      nothing on it asks for a press.
  UI/LayoutArchiveCategory: CoopTalk_00 listed under Common (in name order).
  RSDB/UIScreen: the screen's row, Class UISimpleInfoScreen (the banner's class: its slots 96 and 98 do nothing, it
      reads no pad; co-op opens and closes it with slots 5 and 6 as it does the banner), no IsEnableControl (which
      screen reads the pad does not change), NO LifetimeGroup (fix-charsel-tab-crash-2-0144: as a Resident row its
      1293 KB screen heap sat in the fixed StaticScreenHeap from boot on and left Character Select's CharacterMenu_00 too
      small a top block; the game never makes it by itself now, the module makes it when a line is due and unloads it
      when a menu, event or talk comes, coop_hookshot.cpp talk_life), its sort key SORT_KEY: under every screen of the game's that
      reads the pad (the lowest, the tutorial popup and the A prompt, 3501; the shop 4000), the voice subtitle line
      (3000), the banner (4003), the HUD (6000+), the menus, every system window (8751) and the game's own talk window
      (9000), so the game's own always draws over ours (only the pointer, 1000, is under it).
  Mals/*: LayoutMsg/CoopTalk_00.msbt, a copy of MessageDialog_00's messages (a layout's text panes read their
      layout's file); co-op sets the texts itself.

All or nothing: any file not as expected (no MessageDialog_00 layout or row, a pane missing, ours there already) is a
CoopTalkError and the pack leaves the screen out; the module then keeps chat on the banner (coop_native_ui.h).
"""
import copy
import struct

from . import coop_menu, pause_menu, ui_pack

SCREEN = "CoopTalk_00"                 # the screen's and its layout's name (CoopNativeUi: kTalkLayoutName)
SOURCE = "MessageDialog_00"            # the game's talk window
SOURCE_CLASS = "MessageDialogScreen"
CLASS = "UISimpleInfoScreen"           # the banner's class: no pad, nothing in its step (docs/game-ui.md, The banner)
BANNER = "SimpleInfo_00"
COMMON_ARCHIVE = pause_menu.COMMON_ARCHIVE
CATEGORY = coop_menu.CATEGORY
SCREENS = "RSDB/UIScreen.Product.111.rstbl.byml.zs"
MALS_GLOB = pause_menu.MALS_GLOB
MSG = "LayoutMsg/%s.msbt"
COPIES = coop_menu.COPIES
# What the module writes: the message and the speaker's name (and the panes they live in, which must be shown).
NEEDED = ("N_Message_00", "P_MessageBase_00", "N_Name_00", "T_Name_00", "N_Text_00", "T_Message_00")
# Stored hidden in our copy: the A prompt and the reply buttons (nothing asks for a press).
HIDE = ("N_ABtn_00", "N_Btn_00")
SORT_KEY = 2999
# The one screen that reads the pad and stays under ours: the game's pointer (UIPointerScreen, 1000), under nearly
# every screen of the game's too.
UNDER_OURS = ("Pointer_00",)
# fix-crash-screen-alloc-null-0151: IsHeapReverse, as the on-demand rows of the game's that share its heap (CharacterMenu_00,
# LoadingFade_00) and our page's (coop_menu.ROW). The window is made on demand (no LifetimeGroup) with no HeapInitialSize,
# so its screen heap comes from StaticScreenHeap's largest free block: forward it sat at that block's bottom and every
# forward screen made while it lived (a door within its linger: the next scene's screens) went above it, so its unload
# left a 1293 KB hole below them and the top block CharacterMenu_00 needs stayed that much smaller (row 1900). At the
# top its hole joins the free block again when it goes.
ROW = {"ArchiveCategory": ["Common"], "BodyLayoutFile": SCREEN, "Class": CLASS, "IsHeapReverse": True,
       "Name": SCREEN, "SortKey": SORT_KEY}


class CoopTalkError(ValueError):
    pass


def shown(d, name):
    """Whether the pane `name` is stored shown (bit 0 of its kind word, as coop_menu.hide clears it)."""
    panes, _ = ui_pack.read_layout(d)
    p = next(p for p in panes if p.name == name)
    return bool(struct.unpack_from("<I", d, p.record + 0x38)[0] & 1)


def make_layout(source):
    """CoopTalk_00.buil from the talk window's layout (see the notes)."""
    panes, _ = ui_pack.read_layout(source)
    names = {p.name for p in panes}
    for n in NEEDED + HIDE:
        if n not in names:
            raise CoopTalkError("%s has no %s" % (SOURCE, n))
    if coop_menu.layout_name(source) != SOURCE:
        raise CoopTalkError("the layout is not %s" % SOURCE)
    for n in NEEDED:
        if not shown(source, n):
            raise CoopTalkError("%s stores %s hidden" % (SOURCE, n))
    try:
        return coop_menu.hide(coop_menu.rename(source, SCREEN), HIDE)
    except coop_menu.CoopMenuError as e:
        raise CoopTalkError(str(e)) from e


def add_category(cat):
    """The layout category table with SCREEN under Common, before the first name greater (case ignored)."""
    names = cat.get("Common") if isinstance(cat, dict) else None
    if not isinstance(names, list) or SOURCE not in names:
        raise CoopTalkError("the layout category table has no Common list with %s" % SOURCE)
    if SCREEN not in names:
        at = next((i for i, n in enumerate(names) if str(n).lower() > SCREEN.lower()), len(names))
        names.insert(at, SCREEN)
    return cat


def add_row(rows):
    if not isinstance(rows, list):
        raise CoopTalkError("the screens table is not a list")
    by = {r.get("Name"): r for r in rows if isinstance(r, dict)}
    talk = by.get(SOURCE)
    if not talk or talk.get("BodyLayoutFile") != SOURCE or talk.get("Class") != SOURCE_CLASS:
        raise CoopTalkError("the screens table has no %s row of %s" % (SOURCE, SOURCE_CLASS))
    banner = by.get(BANNER)
    if not banner or banner.get("Class") != CLASS:
        raise CoopTalkError("the screens table has no %s row of %s" % (BANNER, CLASS))
    for r in rows:   # (the game's own screens that take the pad, and its talk window, all draw over ours)
        if isinstance(r, dict) and r.get("Name") not in (SCREEN,) + UNDER_OURS and                 (r.get("IsEnableControl") or r is talk):
            if not isinstance(r.get("SortKey"), int) or r["SortKey"] <= SORT_KEY:
                raise CoopTalkError("%s's sort key is not above ours" % r.get("Name"))
    rows = [r for r in rows if r.get("Name") != SCREEN] + [copy.deepcopy(ROW)]
    rows.sort(key=lambda r: str(r.get("Name", "")).encode())
    return rows


def make(reader, dicts, recompress):
    """({rel: file bytes as the game reads them}, growth) for every file of the screen; raises CoopTalkError (or
    UiPackError, the reader's error) when any one cannot be made. Reads through `reader` (the pack run's view), so it
    sees the other steps' edits of the same files."""
    from . import byml, sarc
    files, growth = {}, []
    raw = reader.read(COMMON_ARCHIVE)
    plain = dicts.decompress(raw)
    entries = sarc.read_entries(plain)
    have = dict(entries)
    if SOURCE + ".buil" not in have:
        raise CoopTalkError("%s has no %s" % (COMMON_ARCHIVE, SOURCE + ".buil"))
    if SCREEN + ".buil" in have:
        raise CoopTalkError("%s has %s already" % (COMMON_ARCHIVE, SCREEN + ".buil"))
    ours = make_layout(have[SOURCE + ".buil"])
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
        msgs.append((MSG % SCREEN, dict(msgs)[MSG % SOURCE]))
        packed = sarc.write(msgs, data_align=16)
        growth.append((rel, len(plain), len(packed), True))
        files[rel] = recompress(dicts, raw, packed)
        langs += 1
    if langs == 0:
        raise CoopTalkError("no language has %s" % (MSG % SOURCE))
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
    log("co-op's chat window: %s, the talk window's layout (%d files)" % (SCREEN, len(files)))
    return list(files)


def sources():
    """The game's files this is made from besides the pause menu's (build.py nup_menu_files)."""
    return [CATEGORY, SCREENS]
