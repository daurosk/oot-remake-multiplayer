"""Tests for the other players' hearts on the game's HUD (party_hud.py). Synthetic data only: no game files.

    python tools/puppet_pack/tests/test_party_hud.py
"""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from puppet_pack import snail_layout as sl, snail_uiedit, ui_pack, party_hud as ph  # noqa: E402
from test_snail_layout import make_layout as make_editable  # noqa: E402
from test_ui_pack import make_layout  # noqa: E402

# Shaped as the game's PlayerStatus_00: the heart part under the top left corner's pane, whose subtree ends before
# the last pane.
STATUS = [("RootPane", -1), ("N_VRS_00", 0), ("N_All_00", 0), ("N_ScaleL_00", 2), ("Pa_HeartGauge_00", 3),
          ("N_ScaleL_01", 3), ("Pa_MpGauge_00", 5), ("N_ScaleR_00", 2), ("Pa_SelectItem_00", 7)]
STATUS_PARTS = {"Pa_HeartGauge_00": ("PaHeartGauge_00", []), "Pa_MpGauge_00": ("PaMpGauge_00", []),
                "Pa_SelectItem_00": ("PaItemBtn_00", [])}


def status():
    return make_layout(STATUS, STATUS_PARTS)


def gauge(names=(ph.FILL, "P_Particle_00", "P_GaugeBase_00", "P_GaugeBase_01", "P_Flash_00"), name=ph.BAR):
    """Shaped as the game's PaMpGauge_00: one picture pane with a material for each name, a palette of 3 colours."""
    lay = sl.Layout(make_editable())
    lay.root.ptr[0x18] = sl.cstr(name)
    panes = lay.root.ptr[0x20].items
    for i, n in enumerate(names):
        rec = snail_uiedit.deep(panes[1][1])
        rec.set("<I", 0x38, 1)
        rec.set("<HHHH", 0x3C, i, 0xFFFF, 0xFFFF, 0)
        panes.append([sl.cstr(n), rec, None])
        mat = sl.Node("Material", bytes(0x40))
        mat.ptr[0x0] = sl.Arr(null=True)
        mat.set("<I", 0x14, i)
        mat.set("<6I", 0x18, 1, 1, 1, 1, 2 if "Particle" in n else 1, 0)
        lay.root.ptr[0x40].items.append([sl.cstr(n), mat, None])
        one = sl.Node("Pass", bytes(0x88))
        for f in sl.SCHEMA["Pass"][2]:
            if f[0] == "A":
                one.ptr[f[1]] = sl.Arr(null=True)
        lay.root.ptr[0x130].items.append(one)
    lay.root.ptr[0x130].null = False
    ed = snail_uiedit.Editor(lay)
    for i, it in enumerate(panes):
        kind = it[1].get("<I", 0x38)[0]
        if i >= 2:
            it[1].set("<i", 0x28, 0)
            it[1].set("<I", 0x34, i + 1)
            it[1].set("<I", 0x38, (panes[0][1].get("<I", 0x38)[0] & ~1) | (kind & 1))
    panes[0][1].set("<I", 0x34, len(panes))
    lay.root.set("<II", 0x130 + 8, len(names), 8)
    lay.root.ptr[0x208] = sl.Node("leaf", bytes(4 * len(names)))
    lay.root.set("<II", 0x208 + 8, len(names), 4)
    lay.root.ptr[0x1C8] = sl.Node("leaf", struct.pack("<12f", 0, 0, 0, 0, 1, 1, 1, 1, 0, 0.5, 0.25, 1))
    lay.root.set("<II", 0x1C8 + 8, 3, 16)
    ed.validate()
    return sl.build(lay)


class PartyHudTest(unittest.TestCase):
    def test_the_red_bar(self):
        d = gauge()
        lay, was = sl.Layout(ph.red_bar(d)), sl.Layout(d)
        self.assertEqual(lay.root.ptr[0x18].text, ph.RED_BAR)
        colours = snail_uiedit.palette(lay)
        self.assertEqual(colours[:3], snail_uiedit.palette(was))   # (no other colour moves)
        for got, want in zip(colours[3:], (ph.RED_WHITE, ph.RED_BLACK, ph.EMPTY_WHITE, ph.EMPTY_BLACK)):
            self.assertEqual(got, struct.unpack("<4f", struct.pack("<4f", *want)))
        self.assertEqual(len(colours), 7)
        mats = {n.text: m.get("<6I", 0x18) for n, m, _ in lay.root.ptr[0x40].items}
        self.assertEqual(mats, {ph.FILL: (1, 1, 1, 1, 3, 4), "P_Particle_00": (1, 1, 1, 1, 3, 0),
                                "P_GaugeBase_00": (1, 1, 1, 1, 5, 6), "P_GaugeBase_01": (1, 1, 1, 1, 5, 0),
                                "P_Flash_00": (1, 1, 1, 1, 3, 4)})
        self.assertEqual(snail_uiedit.Editor(lay).names(), snail_uiedit.Editor(was).names())
        # a green, a dark and a light picture colour all come out red
        for texel in ((0.1, 0.7, 0.3), (0.0, 0.0, 0.0), (1.0, 1.0, 1.0)):
            r, g, b = (k + t * (w - k) for t, w, k in zip(texel, ph.RED_WHITE, ph.RED_BLACK))
            self.assertGreater(r, 0.7)
            self.assertLess(max(g, b), 0.25)

    def test_the_red_bar_is_one_bar_of_one_height(self):
        d = gauge()
        ed, was = (snail_uiedit.Editor(sl.Layout(x)) for x in (ph.red_bar(d), d))
        for n in ph.BODY_PANES:   # (the fill and the empty body: the same middle and height, the width as it was)
            self.assertEqual(ed.pane(n).size, (was.pane(n).size[0], ph.BODY_HEIGHT))
            self.assertEqual(ed.pane(n).pos, was.pane(n).pos)
            self.assertTrue(ed.pane(n).visible)
        self.assertTrue(was.pane("P_Flash_00").visible)
        self.assertFalse(ed.pane("P_Flash_00").visible)   # (the halo behind the fill)
        self.assertEqual(ed.pane("P_Particle_00").size, was.pane("P_Particle_00").size)

    def test_the_empty_part_is_seen_on_dark_and_bright(self):
        def light(c):
            return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]

        def contrast(a, b):
            return (max(a, b) + 0.05) / (min(a, b) + 0.05)
        for empty in (ph.EMPTY_WHITE, ph.EMPTY_BLACK):   # (the picture's lightest and darkest)
            self.assertGreater(contrast(light(empty), 0.005), 2.2)   # a dark scene
            self.assertGreater(contrast(light(empty), 0.7), 3.0)     # a bright one
            self.assertEqual(empty[3], 1.0)                          # nothing of the scene through it

    def test_the_red_bar_refusals(self):
        for d in (b"not a layout", gauge(names=("P_GaugeBase_00",)), gauge(name="PaOther_00")):
            with self.assertRaises(ui_pack.UiPackError):
                ph.red_bar(d)
        panes, _ = ui_pack.read_layout(ph.add_party(status(), bars=False))   # (then the hearts alone)
        self.assertEqual([p.name for p in panes[len(STATUS):]], [ph.PARTY_BACK] + ph.party_names() + [ph.FOE_BACK] + ph.foe_names())

    def test_names(self):
        names = ph.names()
        self.assertEqual(len(names), ph.SLOTS * (ph.HEARTS + 2) + 2 + ph.HEARTS + 2 + ph.SLOTS + 2)
        self.assertEqual(len(set(names)), len(names))
        for s in range(ph.SLOTS):   # (a slot's part heart after its whole hearts: drawn over them)
            self.assertGreater(names.index(ph.gauge(s)), names.index(ph.heart(s, ph.HEARTS - 1)))
        self.assertEqual(names[0], ph.PARTY_BACK)   # (each dark band just before its set: drawn under it)
        self.assertEqual(names.index(ph.FOE_BACK) + 1, names.index(ph.FOE_NAME))
        self.assertEqual(names[-ph.SLOTS:], ph.bar_names())   # (the health bars last)
        # the enemy hearts' set before them: its line, its 20 hearts, its part heart over them (design-enemy-health-display P3)
        self.assertEqual(names[-(ph.HEARTS + 2) - ph.SLOTS:-ph.SLOTS], ph.foe_names())
        self.assertEqual(ph.foe_names()[0], "Pa_CoopFoeName_0")
        self.assertEqual(ph.foe_names()[1], "Pa_CoopFoeHeart_00")
        self.assertEqual(ph.foe_names()[-1], "Pa_CoopFoeGauge_0")

    def test_an_older_packs_layout_gets_the_other_sets_alone(self):
        older = ui_pack.clone_parts(status(), [ph._copy(n) for n in ph.party_names()], out_of_order=True)
        n = ph.add_party(older)
        before, _ = ui_pack.read_layout(older)
        panes, _ = ui_pack.read_layout(n)
        self.assertEqual([p.name for p in panes], [p.name for p in before] + [ph.FOE_BACK] + ph.foe_names() + ph.bar_names())
        self.assertEqual(ph.add_party(n), n)
        shows = dict(ui_pack.part_layouts(n))
        self.assertEqual(shows["Pa_CoopFoeHeart_07"], ph.WHOLE)
        self.assertEqual(shows["Pa_CoopFoeGauge_0"], ph.PART)
        self.assertEqual(shows["Pa_CoopFoeName_0"], ph.LABEL)
        self.assertEqual(shows["Pa_CoopBar_1"], ph.RED_BAR)

    def test_a_pack_before_the_bars_gets_them_alone(self):
        older = ui_pack.clone_parts(status(), [ph._copy(n) for n in ph.party_names() + ph.foe_names()], out_of_order=True)
        before, _ = ui_pack.read_layout(older)
        panes, _ = ui_pack.read_layout(ph.add_party(older))
        self.assertEqual([p.name for p in panes], [p.name for p in before] + ph.bar_names())

    def test_the_copies(self):
        d = status()
        n = ph.add_party(d)
        before, _ = ui_pack.read_layout(d)
        panes, parts = ui_pack.read_layout(n)
        self.assertEqual([p.name for p in panes], [p.name for p in before] + ph.names())
        self.assertEqual([(p.name, p.record) for p in panes[:len(before)]], [(p.name, p.record) for p in before])
        shows = dict(ui_pack.part_layouts(n))
        src = before[4].record
        bar_size = struct.unpack("<2f", struct.pack("<2f", *ph.BAR_SIZE))
        for p in panes[len(before):]:
            want = (ph.BACK if p.name in ph.back_names() else ph.RED_BAR if p.name in ph.bar_names() else ph.WHOLE if "Heart" in p.name else
                    ph.PART if "Gauge" in p.name else ph.LABEL)
            self.assertEqual(shows[p.name], want)
            kind = struct.unpack_from("<I", n, p.record + 0x38)[0]
            self.assertEqual(kind & 1, 1, p.name)                                         # stored visible
            self.assertEqual(ui_pack.pane_alpha(n, p.record), 0.0, p.name)               # at its own alpha 0 (row 434)
            self.assertEqual(struct.unpack_from("<I", n, p.record + 0x28)[0], 3)          # under N_ScaleL_00
            self.assertEqual(n[p.record + 0x1c:p.record + 0x24], d[src + 0x1c:src + 0x24])   # at the source's place
            size = struct.unpack_from("<2f", n, p.record + 0x2c)
            scale = struct.unpack_from("<2f", n, p.record + 0x10)
            self.assertEqual(size, {ph.LABEL: ph.LABEL_SIZE, ph.BACK: ph.BACK_SIZE, ph.RED_BAR: bar_size}.get(want, ph.HEART_SIZE))
            self.assertEqual(scale, {ph.LABEL: ph.LABEL_SCALE, ph.BACK: (1.0, 1.0), ph.RED_BAR: ph.BAR_SCALE}.get(want, ph.HEART_SCALE))
            self.assertEqual(p.id, ui_pack.part_id(p.name))
        self.assertEqual(shows["Pa_HeartGauge_00"], "PaHeartGauge_00")                    # the game's own as it was
        for p in before:
            self.assertEqual(ui_pack.pane_alpha(n, p.record), 1.0, p.name)                # (the game's own panes: as they were)
        self.assertEqual(len(ui_pack.alpha_table(n)), len(ui_pack.alpha_table(d)) + 1)   # (one alpha-0 entry for them all)
        self.assertEqual(n[:8], d[:8])

    def test_twice_is_once(self):
        n = ph.add_party(status())
        self.assertEqual(ph.add_party(n), n)

    def test_refusals(self):
        with self.assertRaises(ui_pack.UiPackError):
            ph.add_party(make_layout())                       # no heart part
        with self.assertRaises(ui_pack.UiPackError):
            ph.add_party(b"not a layout")
        some = ui_pack.clone_parts(status(), [ui_pack.Copy("Pa_HeartGauge_00", ph.MORE)], out_of_order=True)
        with self.assertRaises(ui_pack.UiPackError):
            ph.add_party(some)
        some_foe = ui_pack.clone_parts(status(), [ph._copy(ph.FOE_NAME)], out_of_order=True)
        with self.assertRaises(ui_pack.UiPackError):   # (the enemy's set there in part)
            ph.add_party(some_foe)
        some_bars = ui_pack.clone_parts(status(), [ph._copy(ph.bar(0))], out_of_order=True)
        with self.assertRaises(ui_pack.UiPackError):   # (the bars there in part)
            ph.add_party(some_bars)

    def test_the_archive_must_hold_the_part_layouts(self):
        d = status()
        n = ph.add_party(d)
        read = [(ph.LAYOUT, d), ("PaHeartGauge_00.buil", b"x")]
        own = [(l + ".buil", b"x") for l in (ph.WHOLE, ph.PART, ph.LABEL, ph.BACK, ph.RED_BAR)]
        ui_pack.check_own_parts(read + own, [(ph.LAYOUT, n)] + read[1:] + own, "Common")
        with self.assertRaises(ui_pack.UiPackError):
            ui_pack.check_own_parts(read + own[:2], [(ph.LAYOUT, n)] + read[1:] + own[:2], "Common")


if __name__ == "__main__":
    unittest.main()
