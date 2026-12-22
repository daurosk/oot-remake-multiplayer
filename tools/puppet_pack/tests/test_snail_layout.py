"""Tests for the pane editor's layout reader (snail_layout.py) on a layout ui_pack edited first. Synthetic data only:
no game files.

    python tools/puppet_pack/tests/test_snail_layout.py
"""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import snail_layout as sl, snail_uiedit, ui_pack  # noqa: E402

PART_KIND, NULL_KIND = 0x02555313, 0x02555003   # (a pane's kind word +0x38: a part's, a null pane's; bit 0 shown)


def make_layout():
    """A layout made with snail_layout itself (so the pane editor reads it): RootPane and one part pane Pa_Src_00 of
    PaHeart_00 under it, the part's properties list (PartX, 16 zero bytes), one alpha table entry (0, 0, 0, 0, 1) that
    both panes name, every other dictionary empty. Its alpha entry and PartX begin with zero bytes, as the game's do:
    read as pool strings they would be cut to one byte."""
    root = sl.Node("Root", b"UIL" + bytes(0x228 - 3))
    for f in sl.SCHEMA["Root"][2]:
        if f[0] == "D":
            root.ptr[f[1]] = sl.Dict(f[2])
        elif f[0] == "A":
            root.ptr[f[1]] = sl.Arr(null=True)
    root.ptr[0x18] = sl.cstr("Menu_00")
    panes = []
    for i, (name, parent, end, kind) in enumerate((("RootPane", -1, 2, NULL_KIND | 1), ("Pa_Src_00", 0, 2, PART_KIND | 1))):
        rec = sl.Node("Pane", bytes(0x44), 4)
        rec.set("<ff", 0x10, 1.0, 1.0)
        rec.set("<ff", 0x1C, 10.0 * i, -5.0 * i)
        rec.set("<I", 0x24, 0)                       # (alpha entry 0)
        rec.set("<I", 0x28, parent & 0xFFFFFFFF)
        rec.set("<I", 0x2C, 0)
        rec.set("<ff", 0x2C, 40.0, 40.0)
        rec.set("<I", 0x34, end)
        rec.set("<I", 0x38, kind)
        rec.set("<HHHH", 0x3C, 0xFFFF, 0xFFFF, 0xFFFF, 0)
        panes.append([sl.cstr(name), rec, None])
    root.ptr[0x20].items = panes
    part = sl.Node("Part", bytes(0x48))
    part.ptr[0x0] = sl.cstr("PaHeart_00")
    part.ptr[0x8], part.ptr[0x18], part.ptr[0x28] = sl.Arr(null=True), sl.Arr(null=True), sl.Arr(null=True)
    partx = sl.Node("PartX", bytes(16))
    partx.ptr[0x0] = sl.Arr(null=True)
    part.ptr[0x38] = partx
    part.set("<Q", 0x40, 1)
    root.ptr[0xC0].items = [[sl.cstr("Pa_Src_00"), part, None]]
    entry = sl.Node("leaf", struct.pack("<5f", 0.0, 0.0, 0.0, 0.0, 1.0) + bytes(4))
    root.ptr[0x1E8] = sl.Arr([entry])
    header = bytearray(sl.ROOT_OFFSET)
    header[0:4] = b"BFFH"
    struct.pack_into("<QI", header, 0x10, 0xA8, 2)
    struct.pack_into("<Q", header, 0x20, sl.ROOT_OFFSET)
    header[0x28:0x28 + 35] = b"Nintendo.Ui.ResModels.LayoutResData"
    for i, name in enumerate((b"Default", b"StringPool")):
        o = 0xA8 + 0x28 * i
        header[o:o + 4] = b"BFSI"
        header[o + 24:o + 24 + len(name)] = name

    class Made:
        pass
    lay = Made()
    lay.root, lay.d = root, bytes(header)
    return sl.build(lay, header=bytes(header))


def hearted():
    """make_layout with a copy of Pa_Src_00 given its own alpha 0 by ui_pack (as pause_menu.add_hearts and party_hud do):
    ui_pack writes the copy's records, its PartX and the new alpha entry after the string pool."""
    return ui_pack.clone_parts(make_layout(), [ui_pack.Copy("Pa_Src_00", "Pa_New_00", (5.0, 0.0), alpha=0.0)],
                               new_id=lambda name: 0x7777)


def shared_list():
    """A layout with two parts whose override lists are one block, as a randomizer seed's PaSystemMenu_00.buil had
    (fix-seed-layout-boot-crash-0152)."""
    lay = sl.Layout(make_layout())
    items = lay.root.ptr[0xC0].items
    for name in ("Pa_Src_00", "Pa_Two_00"):
        part = sl.Node("Part", bytes(0x48))
        prop = sl.Node("PartProp", bytes(24))
        prop.ptr[0x0] = sl.Arr(null=True)
        part.ptr[0x0] = sl.cstr("PaHeart_00")
        part.ptr[0x8], part.ptr[0x28] = sl.Arr([sl.Node("leaf", b"override")]), sl.Arr(null=True)
        part.ptr[0x18] = sl.Arr([prop])
        partx = sl.Node("PartX", bytes(16))
        partx.ptr[0x0] = sl.Arr(null=True)
        part.ptr[0x38] = partx
        items[:] = [it for it in items if it[0].text != name] + [[sl.cstr(name), part, None]]
    d = bytearray(sl.build(lay))
    one, two = (p.record for p in ui_pack.read_layout(bytes(d))[1])
    d[two + 0x8:two + 0x28] = d[one + 0x8:one + 0x28]
    return bytes(d)


class OwnObjectsTest(unittest.TestCase):
    def test_every_pointer_gets_an_object_of_its_own(self):
        d = shared_list()
        with self.assertRaises(AssertionError):
            sl.Layout(d)
        out, shared = sl.own_objects(d)
        self.assertGreater(shared, 0)
        parts = ui_pack.read_layout(out)[1]
        self.assertEqual([p.name for p in parts], ["Pa_Src_00", "Pa_Two_00"])
        lists = [struct.unpack_from("<Q", out, p.record + at)[0] for p in parts for at in (0x8, 0x18)]
        self.assertEqual(len(set(lists)), 4)
        held = [struct.unpack_from("<Q", out, at)[0] for at in lists]
        self.assertEqual(len(set(held)), 4)
        self.assertEqual([out[held[i]:held[i] + 8] for i in (0, 2)], [b"override"] * 2)
        self.assertEqual(sl.build(sl.Layout(out)), out)      # (reads as a layout of the game's own does)
        self.assertEqual(sl.own_objects(out), (out, 0))

    def test_a_shared_list_before_the_object_that_has_it_too_is_repaired(self):
        # (the second part's own +0x38 object has the first part's list, which lies before it in the file)
        d = bytearray(shared_list())
        one, two = (p.record for p in ui_pack.read_layout(bytes(d))[1])
        at = struct.unpack_from("<Q", d, two + 0x38)[0]
        self.assertLess(struct.unpack_from("<Q", d, one + 0x8)[0], at)
        d[at:at + 16] = d[one + 0x8:one + 0x18]
        out, shared = sl.own_objects(bytes(d))
        self.assertGreater(shared, 0)
        self.assertEqual(sl.build(sl.Layout(out)), out)

    def test_a_whole_layout_and_other_bytes_stay_as_they_are(self):
        for d in (make_layout(), hearted(), b"no layout", b"BFFH" + bytes(64)):
            self.assertEqual(sl.own_objects(d), (d, 0))

    def test_a_shared_layout_that_cannot_be_written_says_so(self):
        from unittest import mock
        d = shared_list()
        with mock.patch.object(sl, "build", side_effect=AssertionError("x")):
            with self.assertRaises(ValueError):
                sl.own_objects(d)

    def test_a_part_at_a_4_aligned_place_is_read(self):
        d = bytearray(make_layout())
        part = ui_pack.read_layout(bytes(d))[1][0].record
        vals = struct.unpack_from("<Q", d, sl.ROOT_OFFSET + 0xC8)[0]
        pool = len(d)
        d += bytes(4 - pool % 8 if pool % 8 < 4 else 12 - pool % 8)
        at = len(d)
        self.assertEqual(at % 8, 4)
        d += d[part:part + 0x48]
        struct.pack_into("<Q", d, vals, at)
        lay = sl.Layout(make_layout())
        struct.pack_into("<I", d, 8, len(d))
        struct.pack_into("<I", d, 0xA8 + 0x28 + 8, len(d) - lay.pool_start)
        out = sl.build(sl.Layout(bytes(d)))
        self.assertEqual(ui_pack.read_layout(out)[1][0].record % 8, 0)


class ReaderTest(unittest.TestCase):
    def test_the_made_up_layout_reads_and_rebuilds_byte_for_byte(self):
        d = make_layout()
        self.assertEqual(sl.build(sl.Layout(d)), d)

    def test_objects_ui_pack_wrote_after_the_string_pool_are_objects_not_pool_strings(self):
        # fix-pack-pool-buf-0144: pause_menu._copy_picture read root +0x1e8's items' .buf and failed on the kit's pack
        # ("'Pool' object has no attribute 'buf'"): the hearts' new alpha entry and the copies' PartX sit after the pool
        d = hearted()
        lay = sl.Layout(d)
        self.assertGreater(len(lay.root.ptr[0x1E8].items), 1)
        for x in lay.root.ptr[0x1E8].items:
            self.assertIsInstance(x, sl.Node)
            self.assertNotIsInstance(x, sl.Pool)
        self.assertEqual([bytes(x.buf[:20]) for x in lay.root.ptr[0x1E8].items], ui_pack.alpha_table(d))
        parts = dict((k.text, v) for k, v, _ in lay.root.ptr[0xC0].items)
        self.assertEqual(sorted(parts), ["Pa_New_00", "Pa_Src_00"])
        for name, part in parts.items():
            self.assertIsInstance(part.ptr[0x38], sl.Node, name)
            self.assertEqual(bytes(part.ptr[0x38].buf), bytes(16), name)

    def test_a_rebuild_keeps_what_ui_pack_wrote(self):
        # (the pane editor's rebuild moves those objects into the Default section: same alpha table, same PartX, the
        # copy still at its own alpha 0; and the rebuilt file reads back as it was written)
        d = hearted()
        out = sl.build(sl.Layout(d))
        self.assertEqual(ui_pack.alpha_table(out), ui_pack.alpha_table(d))
        panes = {p.name: p for p in ui_pack.read_layout(out)[0]}
        self.assertEqual(ui_pack.pane_alpha(out, panes["Pa_New_00"].record), 0.0)
        self.assertEqual(ui_pack.pane_alpha(out, panes["Pa_Src_00"].record), 1.0)
        lay = sl.Layout(out)
        self.assertTrue(all(lay.pool_start > x.src for x in lay.root.ptr[0x1E8].items))
        self.assertEqual(sl.build(sl.Layout(out)), out)
        self.assertTrue(snail_uiedit.Editor(lay).validate())

    def test_a_string_pointer_after_the_pool_is_still_a_string(self):
        # (the copy's name and its part layout's name are pool strings ui_pack added: still read as strings)
        lay = sl.Layout(hearted())
        self.assertIn("Pa_New_00", lay.root.ptr[0x20].names())
        self.assertEqual([v.ptr[0x0].text for _, v, _ in lay.root.ptr[0xC0].items], ["PaHeart_00", "PaHeart_00"])


if __name__ == "__main__":
    unittest.main()
