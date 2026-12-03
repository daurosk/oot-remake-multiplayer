"""Row 341: which typing / talking / muted marks the player's own game font can draw.

The marks after a player's name (name tag over the head, party HUD line, co-op Players page) are letters of the game's
own font, not pictures we draw (hookshot/src/coop_talk_marks.h):

    typing   U+2026  (the game's texts use it: LayoutMsg/ActionGuide_00, ActorMsg/Npc, EventFlowMsg/SignboardWood)
    talking  U+266A  (in Font2/Scalable Symbol, the game's symbol font, with its four arrows)
    muted    U+00D7  (the game's texts use it: StaticMsg/Reference, EventFlowMsg/NaviHint_Enemy)

Both text parts the marks go into use the font `Normal` (Common: PaBalloonMessage_00.buil, the name tags' balloon,
and PaEnemyLocation_00.buil, the party HUD's line), and Normal.buif is a list of fonts tried in turn (1.1.x: Symbol,
CetraDisplayPro-Regular, RoNOWStd-MM_subset, OT-UDTypos510Std-Regular). A mark is made only when a font of that list
has its letter, in EVERY font archive of the game (Font2/Font*.bfarc.zs: each language's own Normal.buif); one that
is missing anywhere is left out of the manifest and the module shows the words of before (never an empty box).

Nothing of the game is in this file: the fonts are read from the player's own dump at pack time.

    marks(romfs, dicts) -> ["typing", "talking", "muted"] (those the font has, in that order)
"""
import glob
import os
import re
import struct

from . import hud, sarc

MARKS = (("typing", 0x2026), ("talking", 0x266A), ("muted", 0x00D7))
FONT_LIST = "Normal.buif"
SCALABLE = os.path.join("Font2", "Scalable")
ARCHIVES = "Font2/Font*.bfarc.zs"


def scalable_pattern(name):
    """The RomFS pattern of a font a .buif names (Font2/Scalable/<name>.<n>.bfttf.zs or .bfotf.zs)."""
    return f"Font2/Scalable/{glob.escape(name)}.*.bf?tf.zs"


def font_list(buif):
    """The font names a .buif tries in turn: the strings after its "BUIF" block name (see the module docstring)."""
    words = [w.decode("ascii") for w in re.findall(rb"[ -~]{4,}", bytes(buif))]
    if "BUIF" not in words:
        return []
    return words[words.index("BUIF") + 1:]


def code_points(font):
    """The code points of a plain OpenType/TrueType font's cmap (formats 4 and 12)."""
    font = bytes(font)
    count = struct.unpack_from(">H", font, 4)[0]
    tables = {font[12 + 16 * i:16 + 16 * i]: struct.unpack_from(">II", font, 20 + 16 * i) for i in range(count)}
    if b"cmap" not in tables:
        return set()
    at = tables[b"cmap"][0]
    out = set()
    for i in range(struct.unpack_from(">H", font, at + 2)[0]):
        _pid, _eid, sub = struct.unpack_from(">HHI", font, at + 4 + 8 * i)
        t = at + sub
        fmt = struct.unpack_from(">H", font, t)[0]
        if fmt == 4:
            segs2 = struct.unpack_from(">H", font, t + 6)[0]
            ends = struct.unpack_from(">%dH" % (segs2 // 2), font, t + 14)
            starts = struct.unpack_from(">%dH" % (segs2 // 2), font, t + 16 + segs2)
            for a, b in zip(starts, ends):
                if a != 0xFFFF:
                    out.update(range(a, b + 1))
        elif fmt == 12:
            for g in range(struct.unpack_from(">I", font, t + 12)[0]):
                a, b, _ = struct.unpack_from(">III", font, t + 16 + 12 * g)
                out.update(range(a, b + 1))
    return out


def marks(romfs, dicts):
    """The marks every font archive's Normal list can draw (see the module docstring); [] without a font archive."""
    archives = sorted(glob.glob(os.path.join(romfs, *ARCHIVES.split("/"))))
    if not archives:
        return []
    cache = {}

    def points(name):
        if name not in cache:
            found = glob.glob(os.path.join(romfs, *scalable_pattern(name).split("/")))
            cache[name] = (code_points(hud.deobfuscate_font(dicts.decompress(open(found[0], "rb").read())))
                           if len(found) == 1 else set())
        return cache[name]

    have = {m for m, _cp in MARKS}
    for path in archives:
        files = sarc.read(dicts.decompress(open(path, "rb").read()))
        names = font_list(files[FONT_LIST]) if FONT_LIST in files else []
        drawn = set().union(*(points(n) for n in names)) if names else set()
        have &= {m for m, cp in MARKS if cp in drawn}
    return [m for m, _cp in MARKS if m in have]


def nup_files(n, dicts):
    """RomFS paths of what marks() reads, in an open Nup: every font archive and the Scalable fonts their Normal lists
    name (only those: the others are megabytes of fonts no mark needs). A .nup build extracted no Font2 file, so a kit
    pack's talk_marks was always [] and players saw the words, never the marks (nup-parity-0140)."""
    archives = n.glob(ARCHIVES)
    out, names = list(archives), []
    for rel in archives:
        try:
            files = sarc.read(dicts.decompress(n.read(rel)))
        except (ValueError, KeyError, IndexError, struct.error, sarc.SarcError):
            continue   # (marks() then logs the font not read)
        for name in font_list(files[FONT_LIST]) if FONT_LIST in files else []:
            if name not in names:
                names.append(name)
    for name in names:
        out += n.glob(scalable_pattern(name))
    return out
