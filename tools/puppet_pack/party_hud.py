"""The other players' hearts on the game's own HUD (PlayerStatus_00), as the game's own heart parts.

The game's HUD holds one heart part, Pa_HeartGauge_00 (PaHeartGauge_00), and its code makes the 20 hearts inside it
at run time: 20 whole hearts (PaHeartGaugeChildNoGauge_00) and one part heart (PaHeartGaugeChildGauge_00) that it moves
onto the heart that is partly filled. The game's gauge object sets those from Link's own life every time it changes, so
they cannot show another player. This step adds our own copies of the same two part layouts to PlayerStatus_00, for
SLOTS other players: HEARTS whole hearts and one part heart each, and one line of the game's text (PaEnemyLocation_00)
for the player's name; and one more line for "+N" when more players are there than slots, and one for our own "You" and voice state.
One more set of the same parts is the enemy hearts' own (design-enemy-health-display phase 3): HEARTS whole hearts, one
part heart and one line (its "xN"), Pa_CoopFoe*, for the enemy the player Z-targets (the module shows it at the top
middle). The last set is SLOTS copies of the game's magic gauge part, Pa_CoopBar_*: a player's health as one bar in place
of the hearts (Settings > Map > Party health). They show RED_BAR, our copy of the gauge's layout PaMpGauge_00 with its
green parts red (red_bar), so Link's own magic gauge keeps its colour. A layout that already has some of the sets (an older
pack's) gets the others alone. Behind the other players' set is one dark band
of the game's own (BACK, its PaMenuMessage_00 with the picture P_MessageBase_00), and one behind the enemy's line: bright snow and
grass took the light text (the module sizes each to what shows, and hides the band's own texts). Every copy is stored
VISIBLE at its own alpha 0 (row 434, design-heart-ring-434 P2: the game calculates it from the layout's first frame, so
the module lights it in place by its alpha alone; a never-calculated part draws at the canvas centre) and at the
source's place: the co-op module (hookshot/src/coop_party_hud.h) places, shows and sets them with the
game's own calls, as the game sets its own. A game without the module looks as it always did.

Nothing of the game is in this file: the copies are made from the player's own layout at pack time.

    add_party(layout) -> the layout with the copies (raises ui_pack.UiPackError when it cannot be made)
    red_bar(gauge)    -> RED_BAR, from PaMpGauge_00 (raises ui_pack.UiPackError when it cannot be made)
"""
import struct

from . import ui_pack

LAYOUT = "PlayerStatus_00.buil"
SOURCE = "Pa_HeartGauge_00"                  # the part copied: its place and parent (N_ScaleL_00, the top left corner)
WHOLE = "PaHeartGaugeChildNoGauge_00"        # a whole or empty heart
PART = "PaHeartGaugeChildGauge_00"           # the part heart (quarters)
LABEL = "PaEnemyLocation_00"                 # a line of the game's text (T_Text_00, T_Text_01)
SLOTS = 3
HEARTS = 20
HEART_SIZE = (144.0, 144.0)                  # the two heart layouts' own size (their N_Front_00)
LABEL_SIZE = (1000.0, 76.0)                  # PaEnemyLocation_00's text panes
HEART_SCALE = (0.75, 0.75)                   # smaller than Link's own
LABEL_SCALE = (0.75, 0.75)
BACK = "PaMenuMessage_00"                    # the game's black band behind a menu's message (P_MessageBase_00, one picture
                                             # that stretches; its text T_Message_00 is hidden by the module)
BACK_SIZE = (2200.0, 360.0)                  # its P_MessageBase_00's own size
BAR = "PaMpGauge_00"      # the game's magic gauge: a player's health as a bar (Settings > Map > Party health)
RED_BAR = "PaCoopBar_00"  # our red copy of it, what the bars show
BAR_SIZE = (1256.0, 155.2)   # Pa_MpGauge_00's own size
BAR_SCALE = (0.5, 0.5)
# The gauge's pictures are green themselves, so a tint (a multiply) only darkens them: a material's black and white colours
# (the picture's 0 and 1 are drawn as these) make them red. The black's alpha 0 keeps the picture's own shape.
RED_WHITE = (1.0, 0.2, 0.15, 1.0)
RED_BLACK = (0.75, 0.02, 0.02, 0.0)
FILL = "P_Gauge_01"                          # the gauge's fill: a copy without it is refused
RED_PANES = (FILL, "P_Flash_00", "P_Flash_01", "W_GaugeIncrease_00", "W_GaugeIncrease_01", "W_GlassTruthGlow_00",
             "W_BeforeMpUseGlow_00")         # the fill, its flashes and glows: green pictures, both colours
# One bar of one height: the gauge's flash (a soft light three times as high, at the fill's length) stays lit behind the
# fill, so in red the full part looked thicker than the empty one. It is hidden, and the fill and the empty body get one
# height (the game's 32 is 5.3 px at 1280 x 720 at BAR_SCALE; this is 8).
HALO_PANES = ("P_Flash_00", "P_Flash_01")
BODY_PANES = (FILL, "P_GaugeBase_00", "P_GaugeBase_01")
BODY_HEIGHT = 48.0
# The empty body: near black in the game, not seen on a dark picture. A warm grey (linear light): lighter than a dark
# scene, darker than a bright one and than the fill; the game's own dark shadow stays round it.
EMPTY_WHITE = (0.17, 0.15, 0.13, 1.0)
EMPTY_BLACK = (0.09, 0.08, 0.07, 1.0)
RED_TINTED = ("P_Particle_00", "P_Particle_01", "P_Particle_02", "P_Particle_03")   # (green by their white alone)


def heart(slot, i):
    return "Pa_CoopHeart_%d_%02d" % (slot, i)


def gauge(slot):
    return "Pa_CoopGauge_%d" % slot


def label(slot):
    return "Pa_CoopName_%d" % slot


MORE = "Pa_CoopMore_0"
SELF = "Pa_CoopSelf_0"                           # our own line: "You" and our voice state
PARTY_BACK = "Pa_CoopBack_0"                     # the band behind the other players' set (the module never shows it)
FOE_BACK = "Pa_CoopFoeBack_0"                    # the band behind the enemy hearts' line
FOE_NAME = "Pa_CoopFoeName_0"                    # the enemy hearts' line ("xN")
FOE_GAUGE = "Pa_CoopFoeGauge_0"                  # the enemy hearts' part heart


def foe_heart(i):
    return "Pa_CoopFoeHeart_%02d" % i


def party_names():
    """The other players' copies, in the order they are added."""
    out = []
    for s in range(SLOTS):
        out.append(label(s))
        out.extend(heart(s, i) for i in range(HEARTS))
        out.append(gauge(s))    # (after its slot's whole hearts: drawn over them)
    out.append(MORE)
    out.append(SELF)
    return out


def foe_names():
    """The enemy hearts' copies (design-enemy-health-display phase 3), in the order they are added."""
    return [FOE_NAME] + [foe_heart(i) for i in range(HEARTS)] + [FOE_GAUGE]


def back_names():
    """The dark bands. Each goes in just before its set (under it), so only together with it: a layout with the set
    already (an older pack's) stays without."""
    return [PARTY_BACK, FOE_BACK]


def bar(slot):
    return "Pa_CoopBar_%d" % slot


def bar_names():
    """The other players' health bars, in the order they are added."""
    return [bar(s) for s in range(SLOTS)]


def names():
    """Every copy's name, in the order they are added."""
    return [PARTY_BACK] + party_names() + [FOE_BACK] + foe_names() + bar_names()


def _copy(name):
    if name in back_names():
        return ui_pack.Copy(SOURCE, name, alpha=0.0, part_layout=BACK, size=BACK_SIZE, scale=(1.0, 1.0))
    if name.startswith("Pa_CoopHeart_") or name.startswith("Pa_CoopFoeHeart_"):
        return ui_pack.Copy(SOURCE, name, alpha=0.0, part_layout=WHOLE, size=HEART_SIZE, scale=HEART_SCALE)
    if name.startswith("Pa_CoopGauge_") or name == FOE_GAUGE:
        return ui_pack.Copy(SOURCE, name, alpha=0.0, part_layout=PART, size=HEART_SIZE, scale=HEART_SCALE)
    if name.startswith("Pa_CoopBar_"):
        return ui_pack.Copy(SOURCE, name, alpha=0.0, part_layout=RED_BAR, size=BAR_SIZE, scale=BAR_SCALE)
    return ui_pack.Copy(SOURCE, name, alpha=0.0, part_layout=LABEL, size=LABEL_SIZE, scale=LABEL_SCALE)


def red_bar(gauge):
    """RED_BAR: the game's magic gauge layout PaMpGauge_00 under our name, its fill, flashes, glows and particles red,
    its empty body a grey seen on dark and bright, the halo behind the fill hidden, and the fill and the body one height
    (four colours added to its palette; the pictures and animations are the game's, which move the panes' width only)."""
    from . import snail_layout, snail_uiedit
    try:
        lay = snail_layout.Layout(bytes(gauge))
        if lay.root.ptr[0x18].text != BAR:
            raise ui_pack.UiPackError("the layout is not %s" % BAR)
        ed = snail_uiedit.Editor(lay)
        if FILL not in ed.names():
            raise ui_pack.UiPackError("%s has no %s" % (BAR, FILL))
        white = snail_uiedit.add_palette(lay, RED_WHITE)
        black = snail_uiedit.add_palette(lay, RED_BLACK)
        empty_white = snail_uiedit.add_palette(lay, EMPTY_WHITE)
        empty_black = snail_uiedit.add_palette(lay, EMPTY_BLACK)
        for name, material, _ in ed.dict_items(0x40):   # (each named as its pane)
            if name.text in RED_PANES:
                material.set("<2I", 0x28, white, black)
            elif name.text in RED_TINTED:
                material.set("<I", 0x28, white)
            elif name.text == "P_GaugeBase_00":
                material.set("<2I", 0x28, empty_white, empty_black)
            elif name.text == "P_GaugeBase_01":   # (the body's thin frame: its shape is its alpha, so the white alone)
                material.set("<I", 0x28, empty_white)
        for i, name in enumerate(ed.names()):
            pane = ed.pane(i)
            if name in HALO_PANES:
                pane.visible = False
            elif name in BODY_PANES:
                pane.size = (pane.size[0], BODY_HEIGHT)
        snail_uiedit.rename(lay, RED_BAR)
        ed.validate()
        return snail_layout.build(lay)
    except (KeyError, IndexError, ValueError, AssertionError, TypeError, AttributeError, struct.error) as e:
        if isinstance(e, ui_pack.UiPackError):
            raise
        raise ui_pack.UiPackError("%s: a layout the pane editor cannot read (%s: %s)" % (BAR, type(e).__name__, e)) from e


def add_party(layout, bars=True):
    """PlayerStatus_00 with the other players' hearts and name lines, the enemy hearts' set and the health bars (see the
    module's notes; bars False: without them, for an archive with no RED_BAR). A layout that has them all already is returned as it is; one with some of the sets (an older pack's)
    gets the others; a set there in part is refused."""
    panes, _ = ui_pack.read_layout(layout)
    have = {p.name for p in panes}
    if SOURCE not in have:
        raise ui_pack.UiPackError("%s has no %s" % (LAYOUT, SOURCE))
    want = []
    for back, group, what in ((PARTY_BACK, party_names(), "co-op hearts"), (FOE_BACK, foe_names(), "enemy hearts"),
                              (None, bar_names() if bars else [], "health bars")):
        if all(n in have for n in group):
            continue
        if any(n in have for n in group):
            raise ui_pack.UiPackError("%s has some of the %s but not all" % (LAYOUT, what))
        if back is not None and back not in have:
            want.append(back)
        want.extend(group)
    if not want:
        return bytes(layout)
    # (the source's parent ends before the last pane: the copies are its children by their parent index, as the
    # - menu's tabs)
    return ui_pack.clone_parts(layout, [_copy(n) for n in want], out_of_order=True)
