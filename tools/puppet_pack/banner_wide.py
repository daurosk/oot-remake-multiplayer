"""The banner's drawn strip made as wide as co-op's wide line (owner-top-text-cut-short-0152: "The text should go across
the screen").

The game's banner (SimpleInfo_00) does not draw its line T_Text_00 on the screen itself: the line is a child of the
capture pane C_Capture_00 (1700 x 90), which is drawn into a texture, and the picture P_Capture_00 (1700 x 90) shows that
texture over the frame W_Bg_00. The module widens T_Text_00 and W_Bg_00 while a line of ours is up (coop_native_ui.cpp,
Banner::Widen), so all but the middle 1700 of a longer line was cut off at both ends (seen in the game 2026-12-23). Here
both panes are stored wide in the player's own copy of the layout, so the game makes the texture at that size itself.

The picture's material also has two masks (SimpleInfoMask_00, one mirrored) that fade the line's ends. They are laid
from the pane's middle at the texture's own size (MASK_TILE), not stretched over the pane: each is a ramp one tile
long, moved out by its texture matrix's x, counted in tiles. The game's 8 puts the fades 960 to 1088 from the
middle, beyond its own 1700 strip and inside our longest line, whatever the strip's width (the same fade at 2606 and
at 3480, 2026-12-24). So that x is stored bigger too, in the material and in the In animation, which sets it again at
each opening. The Out animation, which draws the masks in from 7.5 as the frame closes from its own 1880, stays the
game's.

The game's own lines look as before: both panes stay centred, T_Text_00 (2100 at 0.8) and W_Bg_00 keep their sizes, and
the masks were already outside its strip.

Only those values change. Anything missing or not as expected is a BannerWideError and the layout is left as it is; the
module then sees no room and keeps its lines at the game's own width (Banner::FindWide).
"""
import struct

from . import coop_menu, pause_menu, ui_pack

LAYOUT = "SimpleInfo_00"
COMMON_ARCHIVE = pause_menu.COMMON_ARCHIVE
PANES = ("C_Capture_00", "P_Capture_00")
GAME_WIDTH = 1700.0
# The module's wide T_Text_00 is 2100 x 4000 / 2600 (kBannerWideWidth / kBannerWidth) at scale 0.8 = 2585 on screen.
TEXT_WIDTH = 2100 * 4000 / 2600 * 0.8
# The strip, 20 wider than the line as the game's own is (2100 x 0.8 = 1680 on 1700).
WIDTH = 2606.0
MASKED = "P_Capture_00"
MASK_TILE = 128.0                      # SimpleInfoMask_00 in the layout's units
GAME_MASK_X = 8.0                      # both masks' x: the fade is MASK_TILE x (x - 0.5) to (x + 0.5) from the middle
MASK_X = 11.0                          # 1344 and out: the whole strip is clear of it
SIZE_AT = 0x2C                         # a pane record's f32 width, height
_MATERIALS, _ANIMATIONS = 0x38, 0x138  # the root's dictionaries (as ui_pack's panes)
_MATRIX_X = 0x18                       # a texture matrix's f32 x (its scale x, y at +0x10)


class BannerWideError(ValueError):
    pass


def width(d, name):
    p = next((p for p in ui_pack.read_layout(d)[0] if p.name == name), None)
    if p is None:
        raise BannerWideError("%s has no %s" % (LAYOUT, name))
    return struct.unpack_from("<f", d, p.record + SIZE_AT)[0]


def _named(d, at, name):
    """The record called `name` in the root's dictionary at `at`."""
    keys, values, _, n = ui_pack._dict(d, ui_pack._root(d) + at)
    for i in range(n):
        if ui_pack._cstr(d, ui_pack._q(d, keys + 8 * i)) == name:
            return ui_pack._q(d, values + 8 * i)
    raise BannerWideError("%s has no %s" % (LAYOUT, name))


def mask_places(d):
    """Where the masks' x is stored: ([the material's f32 offsets], [the In animation's key values' offsets])."""
    try:
        at, n = struct.unpack_from("<QI", d, _named(d, _MATERIALS, MASKED))
        rest = []
        for i in range(n):
            m = ui_pack._q(d, at + 8 * i)
            if struct.unpack_from("<f", d, m + _MATRIX_X)[0] != 0.0:   # (the line's own picture is not moved)
                rest.append(m + _MATRIX_X)
        # An animation: its tracks' offset first; the tracks: their curves at +0x18 {u64 offset, u32 count}; a curve:
        # its values at +0x08; those: {f32 change, f32, u64 offset, u32 count, u32 stride 4}, a value and a slope a key.
        at, n = struct.unpack_from("<QI", d, ui_pack._q(d, _named(d, _ANIMATIONS, "In")) + 0x18)
        keys = []
        for i in range(n):
            change, _, v, count, stride = struct.unpack_from("<ffQII", d, ui_pack._q(d, ui_pack._q(d, at + 8 * i) + 8))
            held = stride == 4 and count == 4 and change == 0.0
            if held and struct.unpack_from("<f", d, v)[0] in (GAME_MASK_X, MASK_X):
                keys += [v, v + 8]
    except (struct.error, IndexError, ValueError) as e:
        if isinstance(e, BannerWideError):
            raise
        raise BannerWideError("%s: its masks cannot be read (%s)" % (LAYOUT, e)) from e
    if len(rest) != 2 or len(keys) != 4:
        raise BannerWideError("%s has %d masks and %d keys of theirs, not 2 and 4" % (LAYOUT, len(rest), len(keys)))
    return rest, keys


def mask_x(d):
    """The masks' x at each of mask_places."""
    rest, keys = mask_places(d)
    return [struct.unpack_from("<f", d, o)[0] for o in rest + keys]


def widen(d):
    """The banner's layout (.buil bytes) with both panes WIDTH wide and the masks clear of them."""
    if coop_menu.layout_name(d) != LAYOUT:
        raise BannerWideError("the layout is not %s" % LAYOUT)
    out = bytearray(d)
    for name in PANES:
        if width(d, name) != GAME_WIDTH:
            raise BannerWideError("%s is not %d wide" % (name, GAME_WIDTH))
        p = next(p for p in ui_pack.read_layout(d)[0] if p.name == name)
        struct.pack_into("<f", out, p.record + SIZE_AT, WIDTH)
    if set(mask_x(d)) != {GAME_MASK_X}:
        raise BannerWideError("the masks are not at %g: %r" % (GAME_MASK_X, mask_x(d)))
    rest, keys = mask_places(d)
    for o in rest + keys:
        struct.pack_into("<f", out, o, MASK_X)
    return bytes(out)


def make(reader, dicts, recompress):
    """({rel: file bytes}, growth), as coop_talk.make: the Common archive with every copy of the layout widened."""
    from . import sarc
    raw = reader.read(COMMON_ARCHIVE)
    plain = dicts.decompress(raw)
    entries = sarc.read_entries(plain)
    if LAYOUT + ".buil" not in dict(entries):
        raise BannerWideError("%s has no %s" % (COMMON_ARCHIVE, LAYOUT + ".buil"))
    entries = [(n, widen(d) if n == LAYOUT + ".buil" else d) for n, d in entries]
    archive = sarc.write(entries, data_align=16)
    return ({COMMON_ARCHIVE: recompress(dicts, raw, archive)},
            [(COMMON_ARCHIVE, len(plain), len(archive), True)])


def build(romfs, out_romfs, dicts, table, write, recompress, log=print, run=None):
    """The archive into out_romfs, its size-table entry kept right. Returns the files written."""
    run = run or ui_pack.PackRun(romfs, table)
    files, growth = make(run, dicts, recompress)
    run.check(growth)
    run.commit(files, growth)
    for rel, data in files.items():
        write(out_romfs, rel, data)
    log("the banner's line: %s wide (%s)" % (int(WIDTH), ", ".join(PANES)))
    return list(files)
