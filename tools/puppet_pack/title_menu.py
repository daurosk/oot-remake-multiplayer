"""The title screen's own menu (docs/hookshot.md "The title menu"): Start, Multiplayer and Options on
the game's own title buttons, and Multiplayer's Host, Join, Co-op Settings and Back, in the game's
own look. Made from the player's own game files, as the puppets are.

Writes into the puppet mod's romfs:
  UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.blarc.zs   Title_00.buil with one more part,
      Pa_CoopMenu_00: a copy of the last title button, stored hidden. It is never shown; the co-op
      module finds it by name and so knows this pack has the menu's texts; then Pa_Button_04..13 (the
      rows of co-op's pages on the title, stored hidden) and Pa_CoopHint_00 (a page's hint line)
  Mals/<language>.Product.110.sarc.zs   LayoutMsg/Title_00.msbt with the menu's texts (labels
      0100..0106), for every language the game has
and grows those files' entries in the resource size table.

The rows are the game's own four buttons (Pa_Button_00..03): its BtnNum animation shows three or
four of them, and the co-op module (hookshot/src/coop_title.cpp, CoopTitleMenu::MenuFor) sets their
texts from these labels and answers the presses that are not the game's. Older packs made three more
buttons (Pa_Button_04..06, Host, Join and Co-op Settings) under the game's three; the module still
knows that look (no marker, seven buttons).

The edits are ui_pack.py's (the Layout2 notes are there): the marker is a copy of the last button,
Pa_Button_03 (clone_parts), and the texts are new labels (add_labels). The title's last pane is that
button, so the copy is the last pane of the alignment pane's subtree, in pre-order, and no existing
offset or index moves.
"""

import struct

from . import ui_pack
from .ui_pack import read_layout, read_msbt, write_msbt  # noqa: F401  (the title's tests use them here)

TITLE_ARCHIVE = "UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.blarc.zs"
TITLE_LAYOUT = "Title_00.buil"
MSG_FILE = "LayoutMsg/Title_00.msbt"
MALS_GLOB = "Mals/*.Product.*.sarc.zs"
SCREEN_GLOB = ui_pack.SCREEN_GLOB
SCREEN = "Title_00"                                     # its row: the title screen
SCREEN_ARCHIVES = ["Title", "Common"]                   # its layouts' archives: the toggle's part is in Common
BUTTON = "Pa_Button_%02d"
FIRST_NEW = 4                 # Pa_Button_04: after the game's 00..03 (the older packs' first row)
MARKER = "Pa_CoopMenu_00"     # the hidden part that says this pack has the menu (CoopTitleMenu::kMenuMarker)
# The menu's texts (CoopTitleMenu::kMenuLabels): 0100..0102 are the older packs' rows too.
ROWS = (("0100", "Host a game"), ("0101", "Join a game"), ("0102", "Co-op Settings"), ("0103", "Start"),
        ("0104", "Multiplayer"), ("0105", "Options"), ("0106", "Back"))
# Co-op's pages on the title (Join's list of games, Host, Enter a code) show more rows than the game's four buttons:
# ten more buttons, Pa_Button_04..13, copies of Pa_Button_03 continuing its column (ROW_STEP_Y apart, as the older
# packs' Pa_Button_04..06 were: the game makes a button of every Pa_Button_NN, so their focus bar, move and press
# sounds and mouse are the game's own), stored hidden: the module shows the ones a page uses and keeps the title's
# cursor off the hidden ones (CoopTitleNative). Then HINT, a hidden copy that is no button (not a Pa_Button_NN name):
# the page's one line under its rows (what the focused row does, the page "2 of 3").
LIST_BUTTONS = 10              # Pa_Button_04..13 (CoopTitleNative::kMaxButtons 14 with the game's four)
ROW_STEP_Y = -110.0            # the game's buttons are 110 apart (Title_00: Pa_Button_00..03 at y -65 .. -395)
HINT = "Pa_CoopHint_00"
# The rows' live texts (CoopTitle's native pages on the title's own buttons): a placeholder each, written over in the
# game's memory by the co-op module (as the pause menu's Coop_Live_NN): one per button, then the hint line's (longer).
# The Host page's "Who can join" row is the game's own Options toggle (owner, 2026-11-21: "a slider for either public or
# private"): TOGGLE, a part of the Options screen's two-cell layout TOGGLE_LAYOUT (SystemOption_00's Pa_ToggleBtn_00: its
# name T_Option_00 on the left, two cells W_CheckL_00 / T_BtnON_00 and W_CheckR_00 / T_BtnOFF_00, its own Select,
# UnSelect and Check animations), in Pa_Button_00's place, stored hidden. That layout and its textures are the Common
# archive's (the title's own archive has neither): the part names it, and the game finds it there (a probe run settles
# it; docs/hookshot.md). Drawn at TOGGLE_SCALE so it keeps to a title row's height (110), moved by TOGGLE_MOVE so its
# name and cells sit centred under the column. Its three texts are live texts of their own (TOGGLE_LIVE): the module
# shows the part over the row's title button (which stays the cursor's) and gives it its words.
TOGGLE = "Pa_CoopToggle_00"
TOGGLE_LAYOUT = "PaOptionBtnL_00"
TOGGLE_SIZE = (1920.0, 126.0)     # its N_BtnWidth_00, as SystemOption_00 sizes it
TOGGLE_SCALE = (0.8, 0.8)         # 126 high at 1.0: about 100 here, inside a row's 110
TOGGLE_MOVE = (150.0, 0.0)        # its name (x -840) and cells (to x +920) about the column's middle
TOGGLE_LIVE = tuple(("Coop_Live_Toggle%d" % i, "." * 64) for i in range(3))   # its name, the left cell, the right
LIVE = (tuple(("Coop_Live_T%d" % i, "." * 64) for i in range(FIRST_NEW + LIST_BUTTONS)) + (("Coop_Live_Hint", "." * 160),)
        + TOGGLE_LIVE)
# The same rows for the languages whose game text is Chinese (the kit's Chinese layer keeps the
# game's own tables, as its menus and messages do): the pack carries these words in that
# language's Title_00.msbt, since the module only names the label (CoopTitleMenu::kMenuLabels)
# and the game reads the text from the message file of the language the game runs in.
ROWS_BY_LANGUAGE = {
    "CNzh": (("0100", "创建房间"), ("0101", "加入房间"), ("0102", "联机设置"), ("0103", "开始"),
             ("0104", "联机"), ("0105", "选项"), ("0106", "返回")),
    "TWzh": (("0100", "建立房間"), ("0101", "加入房間"), ("0102", "連線設定"), ("0103", "開始"),
             ("0104", "連線"), ("0105", "選項"), ("0106", "返回")),
}


# The pages' footer keys (native-tabs P6): the game's own guide-key part (Common's PaGuideKey_00, text only: T_Guide_00
# the words, T_Icon_00 the button letter in the icon font External_00, which sits in the same font archive as the
# title's Normal) on the footer's line (MenuOverlay_00's A_FirstGuide_00 y), as the pause menu's Pa_Guide_NN. A part's
# layout must be in its own archive (check_own_parts; title-toggle-0119-2 crashed with Common's), so KEY_LAYOUT is copied
# INTO the Title archive (COPIES times, as the game stores its layouts) when the Common archive has it; with no Common
# (a pack made without it) there are no keys and the module keeps its words. Copies of the last title button made
# parts of KEY_LAYOUT under RootPane, stored hidden: the module shows the keys a page uses (CoopTitleNative::KeysFor).
# (name, icon centre x, button letter, words key: KEY_WORDS / the game's ShortCut_01, None: no words)
KEY_LAYOUT = "PaGuideKey_00"
KEY_SIZE = (200.0, 200.0)       # (MenuOverlay_00's Pa_Guide_NN)
KEY_Y = -1018.0                 # (the footer's guide line)
KEY_PARENT = "RootPane"
KEYS = (("Pa_CoopKeyB_00", 1794.0, "\ue041", "back"),
        ("Pa_CoopKeyA_00", 1334.0, "\ue040", "select"),
        ("Pa_CoopKeyY_00", 874.0, "\ue043", "refresh"),
        ("Pa_CoopKeyZR_00", 414.0, "\ue047", "page"),
        ("Pa_CoopKeyZL_00", -46.0, "\ue046", None))
COPIES = 4                      # (every layout is stored four times in its archive)
COMMON_ARCHIVE = "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.blarc.zs"   # (pause_menu.COMMON_ARCHIVE)
GUIDE_MSG = "LayoutMsg/ShortCut_01.msbt"   # the game's own footer words: Select and Back
GUIDE_LABELS = {"select": "Pa_Guide_00-T_Guide_00", "back": "Pa_Guide_02-T_Guide_00"}
KEY_WORDS = {"select": "Select", "back": "Back", "refresh": "Refresh", "page": "Page"}
KEY_WORDS_BY_LANGUAGE = {"CNzh": {"refresh": "刷新", "page": "页"}, "TWzh": {"refresh": "重新整理", "page": "頁"}}


def _language(rel):
    return rel.replace("\\", "/").rsplit("/", 1)[-1].split(".", 1)[0]


def _game_words(guide):
    """{key: words} of the game's own footer (ShortCut_01.msbt bytes, or None): a text with a tag (JPja's ruby) or one
    that cannot be read is left out (English then)."""
    out = {}
    if not guide:
        return out
    try:
        _, _, labels, texts = ui_pack.read_msbt(guide)
    except (ui_pack.UiPackError, struct.error, IndexError):
        return out
    utf16 = guide[0x0c:0x0d] == b"\x01"
    for key, label in GUIDE_LABELS.items():
        i = labels.get(label)
        if i is None or i >= len(texts):
            continue
        raw = texts[i]
        try:
            text = raw.decode("utf-16-le" if utf16 else "utf-8").split("\0", 1)[0]
        except UnicodeDecodeError:
            continue
        if text and not any(ord(c) < 0x20 for c in text):
            out[key] = text
    return out


def key_rows(rel, guide=None):
    """The footer keys' labels ("<part>-T_Icon_00" the button letter, "<part>-T_Guide_00" the words) for a language's
    message file: Select and Back the game's own words of that language (guide: its ShortCut_01.msbt), Refresh and Page
    ours (English, or the Chinese tables' words)."""
    words = dict(KEY_WORDS)
    words.update(KEY_WORDS_BY_LANGUAGE.get(_language(rel), {}))
    words.update(_game_words(guide))
    rows = []
    for name, _, icon, key in KEYS:
        rows.append((name + "-T_Icon_00", icon))
        rows.append((name + "-T_Guide_00", words[key] if key else " "))   # (a message is never empty)
    return tuple(rows)


def rows_for(rel, guide=None, keys=True):
    """The menu's rows for a language's message file ("Mals/CNzh.Product.110.sarc.zs"): that
    language's words when it has them, the English above otherwise, the live texts' placeholders, and the footer
    keys' labels (key_rows) when keys."""
    return ROWS_BY_LANGUAGE.get(_language(rel), ROWS) + LIVE + (key_rows(rel, guide) if keys else ())


TitleMenuError = ui_pack.UiPackError   # one error for the rows and the library they use
_sections = ui_pack.sections
_label_hash = ui_pack.label_hash


def _new_id(name):
    """The game's own id for a pane of that name (ui_pack.part_id: CityHash64), so it finds the row by name."""
    return ui_pack.part_id(name)


def add_marker(d):
    """Title_00.buil with the marker part after the last button (Pa_Button_03): a copy of it, stored
    hidden, under the same alignment pane. No new title button: the game makes buttons only for the
    Pa_Button_NN parts."""
    panes, _ = read_layout(d)
    names = [p[0] for p in panes]
    last = BUTTON % (FIRST_NEW - 1)
    if last not in names or names[-1] != last:
        raise TitleMenuError("%s is not the layout's last pane" % last)
    if MARKER in names or BUTTON % FIRST_NEW in names:
        raise TitleMenuError("the layout has the menu already")
    return ui_pack.clone_parts(d, [ui_pack.Copy(last, MARKER, (0.0, 0.0), hidden=True)], new_id=_new_id)


def add_list(d):
    """Title_00.buil (with the marker) with the list's buttons Pa_Button_04..13 and the hint line HINT after it:
    copies of Pa_Button_03 under the same alignment pane, each ROW_STEP_Y under the one before, stored hidden."""
    panes, _ = read_layout(d)
    names = [p[0] for p in panes]
    if MARKER not in names:
        raise TitleMenuError("the layout has no %s (add_marker first)" % MARKER)
    if HINT in names or BUTTON % FIRST_NEW in names:
        raise TitleMenuError("the layout has the list already")
    last = BUTTON % (FIRST_NEW - 1)
    copies = [ui_pack.Copy(last, BUTTON % (FIRST_NEW + i), (0.0, ROW_STEP_Y * (i + 1)), hidden=True)
              for i in range(LIST_BUTTONS)]
    copies.append(ui_pack.Copy(last, HINT, (0.0, ROW_STEP_Y * (LIST_BUTTONS + 1)), hidden=True))
    return ui_pack.clone_parts(d, copies, new_id=_new_id)


def add_toggle(d):
    """Title_00.buil (with the list) with TOGGLE after it: a part of TOGGLE_LAYOUT in Pa_Button_00's place (moved by
    TOGGLE_MOVE, at TOGGLE_SCALE), under the same alignment pane, stored hidden. No title button (not a Pa_Button_NN)."""
    panes, _ = read_layout(d)
    names = [p[0] for p in panes]
    if HINT not in names:
        raise TitleMenuError("the layout has no %s (add_list first)" % HINT)
    if TOGGLE in names:
        raise TitleMenuError("the layout has the toggle already")
    return ui_pack.clone_parts(d, [ui_pack.Copy(BUTTON % 0, TOGGLE, TOGGLE_MOVE, hidden=True, part_layout=TOGGLE_LAYOUT,
                                                size=TOGGLE_SIZE, scale=TOGGLE_SCALE)], new_id=_new_id)


def add_menu(d):
    """The marker, then the list's buttons and the hint line. Not the Host page's toggle (add_toggle): its part's
    layout is Common's and the title's archive is Title, so every boot crashed as the archive loaded (LANE1
    2026-11-22, also with Common in Title_00's archives: add_common_archive); ui_pack.check_own_parts refuses it now.
    Without the part the module keeps the row's own text (coop_title.cpp's toggle notes)."""
    return add_list(add_marker(d))


def add_keys(d):
    """Title_00.buil (with the list) with the footer keys KEYS after it: copies of the last title button made parts of
    KEY_LAYOUT (KEY_SIZE, scale 1) under KEY_PARENT on the footer's line, stored hidden. No title button (not
    Pa_Button_NN). The archive must hold KEY_LAYOUT (make copies it in; check_own_parts refuses it otherwise)."""
    panes, _ = read_layout(d)
    names = [p[0] for p in panes]
    if HINT not in names:
        raise TitleMenuError("the layout has no %s (add_menu first)" % HINT)
    if KEYS[0][0] in names:
        raise TitleMenuError("the layout has the keys already")
    if KEY_PARENT not in names:
        raise TitleMenuError("the layout has no %s" % KEY_PARENT)
    last = BUTTON % (FIRST_NEW - 1)
    sx, sy = _xy(d, last)
    return ui_pack.clone_parts(d, [ui_pack.Copy(last, name, (x - sx, KEY_Y - sy), parent=KEY_PARENT, hidden=True,
                                                part_layout=KEY_LAYOUT, size=KEY_SIZE, scale=(1.0, 1.0))
                                   for name, x, _, _ in KEYS], new_id=_new_id)


def has_keys(d):
    """Whether a Title_00.buil has the footer keys (a pack made with them)."""
    try:
        return d is not None and KEYS[0][0] in [p[0] for p in read_layout(d)[0]]
    except (ui_pack.UiPackError, struct.error, IndexError):
        return False   # (not a layout of the game's shape: no keys known)


def _xy(d, name):
    for p in read_layout(d)[0]:
        if p.name == name:
            return struct.unpack_from("<ff", d, p.record + 0x1c)
    raise TitleMenuError("the layout has no %s" % name)


def key_layout(reader, dicts):
    """KEY_LAYOUT's bytes from the Common archive, or None when the romfs has no such archive or layout."""
    from . import sarc
    try:
        raw = reader.read(COMMON_ARCHIVE)
    except (OSError, KeyError):
        return None
    if raw is None:
        return None
    return dict(sarc.read_entries(dicts.decompress(raw))).get(KEY_LAYOUT + ".buil")


# ---------------------------------------------------------------------------------------- MSBT

def add_rows(msbt, rows=ROWS + LIVE):
    """Title_00.msbt with the rows' texts (label, text) added, and the live texts' placeholders, in
    the file's encoding; a label the file has already gets the row's text."""
    return ui_pack.add_labels(msbt, dict(rows), replace=True)


# ---------------------------------------------------------------------------------------- build

def build(romfs, out_romfs, dicts, table, write, recompress, log=print, run=None):
    """The title archive and every language's messages from the romfs folder, into out_romfs
    (write(out_romfs, rel, bytes)); their size table entries grown (`table`: rstb.Rstb). Returns
    the files written. `run`: the pack run's shared view (ui_pack.PackRun) when other UI builders
    edit the same files (the language archives); a view of its own when None.

    All or nothing: every file and size is made in memory first; only when all of them were made
    (the layout and every language that has Title_00.msbt) is anything written or the table
    changed. A failure raises before that, so the pack never holds rows without their texts."""
    run = run or ui_pack.PackRun(romfs, table)
    files, growth = make(run, dicts, recompress)
    run.check(growth)
    run.commit(files, growth)
    for rel, data in files.items():
        write(out_romfs, rel, data)
    log("title menu: Start, Multiplayer and Options on the title (%s, %d languages)" % (TITLE_LAYOUT, len(files) - 1))
    return list(files)


def add_common_archive(rows):
    """Title_00's row of the screens table (ui_pack.edit_screens) with its ArchiveCategory holding Common after
    Title: the game's layout loader finds a part's layout only in the screen's own archives, and the Host page's
    toggle (PaOptionBtnL_00, Options' two-cell button) is Common's (the LANE1 probe of 2026-11-22: a part from
    another archive made the title crash on a null read)."""
    row = next((r for r in rows if isinstance(r, dict) and r.get("Name") == SCREEN), None)
    if row is None:
        raise TitleMenuError("the screens table has no %s" % SCREEN)
    have = list(row.get("ArchiveCategory", []))
    if not have or have[0] != SCREEN_ARCHIVES[0]:
        raise TitleMenuError("%s's archives are %r, not Title first" % (SCREEN, have))
    row["ArchiveCategory"] = have + [a for a in SCREEN_ARCHIVES if a not in have]


def make(reader, dicts, recompress):
    """({rel: compressed bytes}, [(rel, plain length read, plain length made, required)]) for the
    title archive and every language's messages (ui_pack.PackRun's growth); raises TitleMenuError (or
    the reader's error) when any one cannot be made."""
    from . import sarc
    files, growth = {}, []
    raw = reader.read(TITLE_ARCHIVE)
    entries = sarc.read_entries(dicts.decompress(raw))
    olds = [data for name, data in entries if name == TITLE_LAYOUT]
    if not olds:
        raise TitleMenuError("%s has no %s" % (TITLE_ARCHIVE, TITLE_LAYOUT))
    key = key_layout(reader, dicts)   # (None: no keys, the module's words)
    if key is not None and not any(name == KEY_LAYOUT + ".buil" for name, _ in entries):
        entries = entries + [(KEY_LAYOUT + ".buil", key)] * COPIES
    edit = (lambda d: add_keys(add_menu(d))) if key is not None else add_menu
    read, (entries, new) = entries, ui_pack.edit_entries(entries, TITLE_LAYOUT, edit)   # (every copy of the layout)
    ui_pack.check_own_parts(read, entries, TITLE_ARCHIVE)
    archive = sarc.write(entries, data_align=16)   # (as the game's own: 16)
    growth.append((TITLE_ARCHIVE, len(dicts.decompress(raw)), len(archive), True))
    growth.append((TITLE_LAYOUT, len(olds[0]), len(new[olds[0]]), False))
    files[TITLE_ARCHIVE] = recompress(dicts, raw, archive)
    for rel in sorted(reader.glob(MALS_GLOB)):
        raw = reader.read(rel)
        plain = dicts.decompress(raw)
        msgs = sarc.read_entries(plain)
        if not any(name == MSG_FILE for name, _ in msgs):
            continue
        rows = rows_for(rel, dict(msgs).get(GUIDE_MSG), keys=key is not None)
        packed = sarc.write([(name, add_rows(data, rows) if name == MSG_FILE else data) for name, data in msgs],
                            data_align=16)
        growth.append((rel, len(plain), len(packed), True))
        files[rel] = recompress(dicts, raw, packed)
    if len(files) < 2:
        raise TitleMenuError("no language has %s" % MSG_FILE)
    return files, growth


