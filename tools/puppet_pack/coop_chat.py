"""Co-op's chat log, CoopChat_00 (design-chat-global-private-0143, phase 1): the room's chat as short lines stacked in the
bottom left corner, in the game's own HUD text, fading after 10 s (the owner, 2026-12-12: "a global chat ... easy to
read and works like other multiplayer games ... in the bottom left ... uses native textures").

A screen of the banner's class UISimpleInfoScreen (reads no pad; opened and closed by co-op with slots 5 and 6), built
from the player's own files at pack time, under its own name, on the game's smallest layout with one part, BASE
PlayerStatus3D_00 (RootPane, N_Pos_00, its part Pa_DiveGauge_00: 1.8 KB, a 20 KB screen heap), with:

  - N_Pos_00 (the dive gauge) stored hidden: nothing of that layout shows;
  - PARTS copies of the layout's part Pa_DiveGauge_00 appended under RootPane, each stored hidden and each another of
    Common's own part layouts (ui_pack.Copy part_layout, its overrides left off):
      Pa_CoopChatBack_0    PaMenuMessage_00, the game's black band behind a menu's message (party_hud.BACK): behind the rows,
                           sized to them by the module (light text alone is lost on bright snow and grass)
      Pa_CoopChatBg_0      PaMessageLogSplitBg_00, the dialogue log's own row backing (the open box's panel; phase 4)
      Pa_CoopChatScroll_0  PaScrollBar_00, the dialogue log's scroll mark (phase 4)
      Pa_CoopChatName_0..7 PaEnemyLocation_00, a line of the game's HUD text (the party HUD's line, party_hud.LABEL)
      Pa_CoopChatText_0..7 the same: the rows (phase 1 writes the whole row "Name: text" here)
      Pa_CoopChatInput_0   the same: the line being typed (phase 3)
    in that order, so the band and the backing are drawn first, under everything. The co-op module (hookshot/src/coop_chat_log.h)
    places, fills, tints and fades them with the party HUD's pane calls.

  NOT the talk window's layout (fix-crash-screen-alloc-null-0144): 0.14.3 built this on MessageDialog_00 with the whole
  dialog stored hidden, and a hidden pane is built all the same: a Resident 1624 KB screen heap (the talk window's
  1295 KB + the parts) at the bottom of the fixed 29244 KB StaticScreenHeap, which left Character Select's
  CharacterMenu_00 (2991 KB, made on demand in the heap's top free block) too little room: its layout build wrote
  through a NULL alloc (reports/rca-crash-screen-alloc-null-0144.md). On BASE the screen is the parts and ~20 KB.

  UI/Layout2Archive/Common: CoopChat_00.buil, COPIES copies as the game's layouts.
  UI/LayoutArchiveCategory: CoopChat_00 listed under Common (in name order).
  RSDB/UIScreen: the screen's row, Class UISimpleInfoScreen, Resident, SORT_KEY 2998: one under the talk window's
      (CoopTalk_00, 2999), so every screen of the game's and co-op's chat window draw over it.
  Mals/*: LayoutMsg/CoopChat_00.msbt, a copy of MessageDialog_00's messages (a layout's text panes read their layout's
      file; as 0.14.3, BASE has no messages file); co-op sets the texts itself.

All or nothing: any file not as expected is a CoopChatError (or the reader's UiPackError) and the pack leaves the
screen out; the module then keeps chat as 0.14.2 (its FLAG RULE: no CoopChat_00 found = the talk window path).
"""
from . import coop_menu, coop_talk, party_hud, pause_menu, ui_pack

SCREEN = "CoopChat_00"                 # the screen's and its layout's name (coop_chat_log.h kChatLayoutName)
SOURCE = coop_talk.SOURCE              # MessageDialog_00, the game's talk window (its row, its messages)
BASE = "PlayerStatus3D_00"             # the layout the screen is built on (RootPane, N_Pos_00, Pa_DiveGauge_00)
BASE_PANES = ("RootPane", "N_Pos_00", "Pa_DiveGauge_00")
SOURCE_CLASS = coop_talk.SOURCE_CLASS
CLASS = coop_talk.CLASS                # UISimpleInfoScreen: no pad, nothing in its step
BANNER = coop_talk.BANNER
COMMON_ARCHIVE = pause_menu.COMMON_ARCHIVE
CATEGORY = coop_menu.CATEGORY
SCREENS = coop_talk.SCREENS
MALS_GLOB = pause_menu.MALS_GLOB
MSG = coop_talk.MSG
COPIES = coop_menu.COPIES
SORT_KEY = 2998                        # under CoopTalk_00's 2999 (coop_talk.SORT_KEY)
UNDER_OURS = coop_talk.UNDER_OURS
ROW = {"ArchiveCategory": ["Common"], "BodyLayoutFile": SCREEN, "Class": CLASS, "LifetimeGroup": "Resident",
       "Name": SCREEN, "SortKey": SORT_KEY}
HIDE = ("N_Pos_00",)                   # the dive gauge (BASE pane 1; the module hides N_Pos_00 again after each open)
PART_SOURCE = "Pa_DiveGauge_00"        # the part copied: BASE's own, without child panes
ROWS = 8                               # rows of the open box (the passive log shows up to 5 of them)
LABEL = "PaEnemyLocation_00"           # a line of the game's text (T_Text_00, T_Text_01): party_hud.LABEL
LABEL_SIZE = (1000.0, 76.0)            # party_hud.LABEL_SIZE
LABEL_SCALE = (0.75, 0.75)             # party_hud.LABEL_SCALE: 45 units an em
BACKING = "PaMessageLogSplitBg_00"     # the dialogue log's row backing (MessageLog_01's Pa_SplitBg_00)
BACKING_SIZE = (2552.0, 640.0)
BACKING_SCALE = (0.493, 0.872)         # 1258 x 558 (design 4.2, the open box; N4 checked in phase 4)
SCROLL = "PaScrollBar_00"              # the dialogue log's scroll mark (MessageLog_01's Pa_Scroll_00)
SCROLL_SIZE = (60.0, 292.0)


class CoopChatError(ValueError):
    pass


def bg():
    return "Pa_CoopChatBg_0"


def back():
    return "Pa_CoopChatBack_0"


def scroll():
    return "Pa_CoopChatScroll_0"


def name(i):
    return "Pa_CoopChatName_%d" % i


def text(i):
    return "Pa_CoopChatText_%d" % i


def typing():
    return "Pa_CoopChatInput_0"


def names():
    """Every copy's name, in the order they are added (drawn): the band and the backing first."""
    return [back(), bg(), scroll()] + [name(i) for i in range(ROWS)] + [text(i) for i in range(ROWS)] + [typing()]


def part_layouts():
    """The part layouts the copies show (all Common's own)."""
    return (LABEL, BACKING, SCROLL, party_hud.BACK)


def _copy(n):
    if n == bg():
        layout, size, scale = BACKING, BACKING_SIZE, BACKING_SCALE
    elif n == back():
        layout, size, scale = party_hud.BACK, party_hud.BACK_SIZE, None
    elif n == scroll():
        layout, size, scale = SCROLL, SCROLL_SIZE, None
    else:
        layout, size, scale = LABEL, LABEL_SIZE, LABEL_SCALE
    return ui_pack.Copy(PART_SOURCE, n, parent="RootPane", hidden=True, drop_overrides=True, part_layout=layout,
                        size=size, scale=scale)


def make_layout(source):
    """CoopChat_00.buil from BASE's layout (see the notes). BASE must be the game's as read: its three panes only, so
    nothing else (a mod's grown copy) is built on every boot."""
    panes, _ = ui_pack.read_layout(source)
    have = [p.name for p in panes]
    if coop_menu.layout_name(source) != BASE:
        raise CoopChatError("the layout is not %s" % BASE)
    if any(n in have for n in names()):
        raise CoopChatError("%s has co-op's chat rows already" % BASE)
    if tuple(have) != BASE_PANES:
        raise CoopChatError("%s is not the game's (panes %s)" % (BASE, ", ".join(have[:8])))
    try:
        d = coop_menu.hide(coop_menu.rename(source, SCREEN), HIDE)
        return ui_pack.clone_parts(d, [_copy(n) for n in names()])
    except (coop_menu.CoopMenuError, ui_pack.UiPackError) as e:
        raise CoopChatError(str(e)) from e


def add_category(cat):
    """The layout category table with SCREEN under Common, before the first name greater (case ignored)."""
    names_ = cat.get("Common") if isinstance(cat, dict) else None
    if not isinstance(names_, list) or SOURCE not in names_:
        raise CoopChatError("the layout category table has no Common list with %s" % SOURCE)
    if SCREEN not in names_:
        at = next((i for i, n in enumerate(names_) if str(n).lower() > SCREEN.lower()), len(names_))
        names_.insert(at, SCREEN)
    return cat


def add_row(rows):
    """The screens table with our row (sorted by name, as the game's); every screen of the game's that reads the pad,
    and its talk window, must sort above ours."""
    import copy
    if not isinstance(rows, list):
        raise CoopChatError("the screens table is not a list")
    by = {r.get("Name"): r for r in rows if isinstance(r, dict)}
    talk = by.get(SOURCE)
    if not talk or talk.get("BodyLayoutFile") != SOURCE or talk.get("Class") != SOURCE_CLASS:
        raise CoopChatError("the screens table has no %s row of %s" % (SOURCE, SOURCE_CLASS))
    banner = by.get(BANNER)
    if not banner or banner.get("Class") != CLASS:
        raise CoopChatError("the screens table has no %s row of %s" % (BANNER, CLASS))
    for r in rows:
        if isinstance(r, dict) and r.get("Name") not in (SCREEN,) + UNDER_OURS and \
                (r.get("IsEnableControl") or r is talk or r.get("Name") == coop_talk.SCREEN):
            if not isinstance(r.get("SortKey"), int) or r["SortKey"] <= SORT_KEY:
                raise CoopChatError("%s's sort key is not above ours" % r.get("Name"))
    rows = [r for r in rows if r.get("Name") != SCREEN] + [copy.deepcopy(ROW)]
    rows.sort(key=lambda r: str(r.get("Name", "")).encode())
    return rows


def make(reader, dicts, recompress):
    """({rel: file bytes as the game reads them}, growth) for every file of the screen; raises CoopChatError (or
    UiPackError) when any one cannot be made. Reads through `reader` (the pack run's view), so it sees the other
    steps' edits of the same files (coop_talk's CoopTalk_00 among them)."""
    from . import byml, sarc
    files, growth = {}, []
    raw = reader.read(COMMON_ARCHIVE)
    plain = dicts.decompress(raw)
    entries = sarc.read_entries(plain)
    have = dict(entries)
    if BASE + ".buil" not in have:
        raise CoopChatError("%s has no %s" % (COMMON_ARCHIVE, BASE + ".buil"))
    if SCREEN + ".buil" in have:
        raise CoopChatError("%s has %s already" % (COMMON_ARCHIVE, SCREEN + ".buil"))
    for layout in part_layouts():
        if layout + ".buil" not in have:
            raise CoopChatError("%s has no %s" % (COMMON_ARCHIVE, layout + ".buil"))
    ours = make_layout(have[BASE + ".buil"])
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
        have_msgs = {n for n, _ in msgs}
        if MSG % SOURCE not in have_msgs or MSG % SCREEN in have_msgs:
            continue
        msgs.append((MSG % SCREEN, dict(msgs)[MSG % SOURCE]))
        packed = sarc.write(msgs, data_align=16)
        growth.append((rel, len(plain), len(packed), True))
        files[rel] = recompress(dicts, raw, packed)
        langs += 1
    if langs == 0:
        raise CoopChatError("no language has %s" % (MSG % SOURCE))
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
    log("co-op's chat log: %s, %s's layout with %d rows of the game's HUD text (%d files)"
        % (SCREEN, BASE, len(names()), len(files)))
    return list(files)


def sources():
    """The game's files this is made from besides the pause menu's (build.py nup_menu_files)."""
    return [CATEGORY, SCREENS]
