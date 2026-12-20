"""pick_icons (design-trial-pictures-0145 phase 1 job A) and what it adds to bfres and form_icons: synthetic data only
(nothing from the game). Fails before the job: there is no pick_icons module."""
import hashlib
import json
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from puppet_pack import bfres, build, byml, form_icons, pick_icons, rstb, sarc, texture, tunic  # noqa: E402
from test_look_cap import model as model_file  # noqa: E402  (its synthetic BFRES writer)

try:
    import numpy  # noqa: F401
    HAVE_NUMPY = True
except ImportError:
    HAVE_NUMPY = False
HAVE_TOOLS = not form_icons.have_tools()

ICON_BYTES = 184424   # a game icon .bntx, unpacked (dump romfs Item_Bottle_RedPotion; the template's own size)
DATA_AT, DATA_SIZE = 0x210, 22 * 512 * 16   # 341 px ASTC 4x4: 86 blocks of 16 bytes a row, 22 GOBs wide, one block


def template_icon(name=form_icons.TEMPLATE_ICON):
    """A one-texture BNTX as texture.read_bntx, form_icons.icon_bntx and _renamed read it: 341 x 341 ASTC 4x4 sRGB, one
    mip, block height 16 GOBs, ICON_BYTES long."""
    out = bytearray(ICON_BYTES)
    out[0:4] = b"BNTX"
    struct.pack_into("<IQ", out, 0x24, 1, 0x40)
    struct.pack_into("<QQ", out, 0x40, 0x50, DATA_AT)
    brti, strs, dic = 0x50, 0x100, 0x180
    out[brti:brti + 4] = b"BRTI"
    struct.pack_into("<H", out, brti + 0x16, 1)
    struct.pack_into("<IIIIIII", out, brti + 0x1C, form_icons.ICON_FORMAT, 0, 341, 341, 1, 1, 4)
    struct.pack_into("<I", out, brti + 0x50, DATA_SIZE)
    out[brti + 0x58:brti + 0x5C] = bytes((2, 3, 4, 5))
    struct.pack_into("<QQ", out, brti + 0x60, strs + 24, 0)
    struct.pack_into("<Q", out, brti + 0x70, 0x48)
    entry = b"_STR" + bytes(12) + struct.pack("<I", 1) + bytes(4) + struct.pack("<H", len(name)) + name.encode() + b"\0"
    out[strs:strs + len(entry)] = entry
    out[dic:dic + 4] = b"_DIC"
    struct.pack_into("<i", out, dic + 4, 1)
    struct.pack_into("<iHHQ", out, dic + 8, -1, 1, 0, 0)
    struct.pack_into("<IHHQ", out, dic + 0x18, tunic._dict_bit(name), 0, 1, 0)
    out[0x200:0x204] = b"BRTD"
    out[DATA_AT:DATA_AT + DATA_SIZE] = bytes((i * 7 + i // 13) & 0xFF for i in range(DATA_SIZE))
    return bytes(out)


def heart_model(colours=None):
    """A model of two shapes (a quad 'Mt_Body' and a triangle 'Mt_Glass' in front of it), one visible bone, no skin:
    `colours` {material: (r, g, b, a)} as bfres.COLOUR_PARAM in its shader parameters."""
    quad = [(-1.0, -1.0, 0.0), (1.0, -1.0, 0.0), (1.0, 1.0, 0.0), (-1.0, 1.0, 0.0)]
    tri = [(-0.5, -0.5, 0.2), (0.5, -0.5, 0.2), (0.0, 0.8, 0.2)]

    def shape(name, mat, pos, idx):
        return (name, mat, {"_p0": (0x1805, pos), "_n0": (0x1805, [(0.0, 0.0, 1.0)] * len(pos)),
                            "_u0": (0x1705, [(x * 0.5 + 0.5, y * 0.5 + 0.5) for x, y, _ in pos])}, [(0, idx)])
    raw = bytearray(model_file(["Root"], [0], [("Mt_Body", []), ("Mt_Glass", [])],
                               [shape("Body", 0, quad, [0, 1, 2, 0, 2, 3]), shape("Glass", 1, tri, [0, 1, 2])]))
    b = bfres.Bfres(bytes(raw))
    fmdl = b._q(0x28)
    bone = b._q(b._q(fmdl + 0x18) + 0x10)
    struct.pack_into("<HH", raw, bone + 0x20, 0, 0xFFFF)
    struct.pack_into("<I3f4f3f", raw, bone + 0x2C, bfres.BONE_VISIBLE | bfres.ROTATION_EULER_XYZ, 1, 1, 1, 0, 0, 0, 1,
                     0, 0, 0)
    shapes = b._q(fmdl + 0x28)
    for k in range(2):
        raw[shapes + 0x60 * k + 0x5A] = 0   # (no skin: each shape follows its bone)
    mats = b._q(fmdl + 0x38)
    for k, mat in enumerate(("Mt_Body", "Mt_Glass")):
        if mat not in (colours or {}):
            continue
        def add(data):
            raw.extend(bytes(-len(raw) % 8))
            at = len(raw)
            raw.extend(data)
            return at
        values = add(bytes(16) + struct.pack("<4f", *colours[mat]))
        params = add(struct.pack("<QQHHI", 0, 0x1234, 0, 12, 0) + struct.pack("<QQHHI", 0, bfres.COLOUR_PARAM, 16,
                                                                               bfres.PARAM_FLOAT4, 0))
        dic = add(struct.pack("<Ii", 0, 2))
        assign = add(bytes(0x20) + struct.pack("<QQ", params, dic))
        info = add(struct.pack("<Q", assign))
        struct.pack_into("<Q", raw, mats + 0xB0 * k + 0x10, info)
        struct.pack_into("<Q", raw, mats + 0xB0 * k + 0x58, values)
    return bytes(raw)


def actor_pack(actor, capture=True):
    comps = {"ModelInfoRef": f"?Component/ModelInfo/{actor}.engine__component__ModelInfo.bgyml"}
    files = {f"Component/ModelInfo/{actor}.engine__component__ModelInfo.bgyml":
             byml.dumps({"ModelProjectName": actor, "FmdbName": actor})}
    if capture:
        comps["CaptureRef"] = f"?Component/CaptureParam/{actor}.game__component__CaptureParam.bgyml"
        files[f"Component/CaptureParam/{actor}.game__component__CaptureParam.bgyml"] = byml.dumps(
            {"CaptureInfo": [{"ActorInfo": {"Rot": {"X": 10.0, "Y": -8.0, "Z": -1.0}}}]})
    files[f"Actor/{actor}.engine__actor__ActorParam.bgyml"] = byml.dumps({"Components": comps})
    return sarc.write(files)


def romfs_reader(files):
    return lambda path: files.get(path)


class Table(unittest.TestCase):
    def test_the_four_picks(self):
        self.assertEqual([(p.icon, p.actor) for p in pick_icons.PICKS],
                         [("CoopPick_HeartContainer", "Obj_Heart_Container"), ("CoopPick_Heart", "Obj_Heart"),
                          ("CoopPick_MagicJar_Small", "Obj_MagicJar_Small"),
                          ("CoopPick_MagicJar_Large", "Obj_MagicJar_Large")])
        for p in pick_icons.PICKS:   # (each name fits the template icon's string room)
            self.assertLessEqual(len(p.icon), len(form_icons.TEMPLATE_ICON))
            self.assertTrue(p.stand_in.startswith("Item_"))

    def test_no_tools_no_icons(self):
        said = []
        old = form_icons.have_tools
        form_icons.have_tools = lambda: "astc_encoder"
        try:
            self.assertEqual(pick_icons.make_icons(lambda p: self.fail("read without tools"), said.append), {})
        finally:
            form_icons.have_tools = old
        self.assertEqual(said, ["Pick icons: 0 of 4 made (the Python has no astc_encoder); the cards keep their "
                                "stand-ins."])

    def test_actor_view(self):
        members = sarc.read(actor_pack("Obj_Test"))
        self.assertEqual(pick_icons.actor_view("Obj_Test", members),
                         ("Model/Obj_Test.Obj_Test.bfres.zs", (10.0, -8.0, -1.0)))
        members = sarc.read(actor_pack("Obj_Test", capture=False))
        self.assertEqual(pick_icons.actor_view("Obj_Test", members)[1], None)


class Colours(unittest.TestCase):
    """bfres.Bfres.material_colours: the colour constant by its key, a material without one left out."""

    def test_read_by_key(self):
        m = bfres.Bfres(heart_model({"Mt_Body": (0.57, 0.0, 0.0, 1.0)}))
        got = m.material_colours()
        self.assertEqual(list(got), ["Mt_Body"])
        self.assertAlmostEqual(got["Mt_Body"][0], 0.57, places=5)
        self.assertEqual(got["Mt_Body"][1:], (0.0, 0.0, 1.0))

    def test_none(self):
        self.assertEqual(bfres.Bfres(heart_model()).material_colours(), {})

    def test_own_colour_scaled(self):
        pick = pick_icons.Pick("CoopPick_T", "Obj_T", "Item_X", {"Mt_Body": pick_icons.OWN_COLOUR,
                                                                  "Mt_Glass": pick_icons.GLASS})
        looks = pick_icons.looks_for(pick, bfres.Bfres(heart_model({"Mt_Body": (0.57, 0.0, 0.0, 1.0)})))
        self.assertEqual(looks["Mt_Body"].tint, (1.0, 0.0, 0.0))
        self.assertEqual(looks["Mt_Glass"].glass, pick_icons.GLASS_ALPHA)
        with self.assertRaises(pick_icons.PickError):
            pick_icons.looks_for(pick, bfres.Bfres(heart_model()))

    def test_lift(self):
        pick = pick_icons.Pick("CoopPick_T", "Obj_T", "Item_X", {"Mt_Body": ("lift", 2.0)})
        self.assertEqual(pick_icons.looks_for(pick, bfres.Bfres(heart_model())).get("Mt_Body").tint, (2.0, 2.0, 2.0))


@unittest.skipUnless(HAVE_NUMPY, "numpy")
class Looks(unittest.TestCase):
    """form_icons.Look: off by default (the forms' pictures do not change), each field as said."""

    class Entry:
        enemy, pose = "Obj_T", ""

    def parts(self, looks=None, **kw):
        m = bfres.Bfres(heart_model())
        if looks is None and not kw:
            return form_icons.model_parts(m, self.Entry(), {}, lambda name: None)
        return form_icons.model_parts(m, self.Entry(), {}, lambda name: None, looks=looks)

    def test_forms_bytes_unchanged(self):
        # The picture of a fixed synthetic model as the forms draw it (no looks): the same bytes as before the job
        # (FORMS_RENDER_SHA256: render(model_parts(...)) with origin/dev 3b114e722's form_icons and bfres).
        out = form_icons.render(self.parts(), 10.0, 0.0, size=64)
        self.assertEqual(hashlib.sha256(out.tobytes()).hexdigest(), FORMS_RENDER_SHA256)
        same = form_icons.render(self.parts(looks={}), 10.0, 0.0, size=64)
        self.assertEqual(same.tobytes(), out.tobytes())

    def test_hidden_glass_tint(self):
        looks = {"Mt_Glass": form_icons.Look(hidden=True)}
        self.assertEqual(len(self.parts(looks)), 1)
        glass = self.parts({"Mt_Glass": form_icons.Look(glass=30)})[1]
        self.assertEqual((glass[5], glass[6], int(glass[4][0, 0, 3])), ("translucent", ("src_alpha",
                                                                                        "one_minus_src_alpha"), 30))
        body = self.parts({"Mt_Body": form_icons.Look(tint=(1.0, 0.0, 0.0))})[0]
        self.assertEqual(body[4][0, 0].tolist(), [200, 0, 0, 255])
        red = form_icons.render([body], 0.0, 0.0, size=32)
        self.assertGreater(int(red[16, 16, 0]), 0)
        self.assertEqual((int(red[16, 16, 1]), int(red[16, 16, 2])), (0, 0))
        self.assertIsNone(self.parts({"Mt_Body": form_icons.Look()})[0][4])   # (every field off: nothing changes)

    def test_colour_sampler(self):
        m = bfres.Bfres(heart_model())
        m.model.materials[0].samplers, m.model.materials[0].textures = ["_e0"], ["Mt_Body_Emc"]
        asked = []
        form_icons.model_parts(m, self.Entry(), {}, lambda n: asked.append(n),
                               looks={"Mt_Body": form_icons.Look(colour_sampler="_e0")})
        self.assertEqual(asked, ["Mt_Body_Emc"])


@unittest.skipUnless(HAVE_NUMPY and HAVE_TOOLS, "numpy, texture2ddecoder, astc_encoder")
class MakeIcons(unittest.TestCase):
    def files(self, actor="Obj_Test", model=True):
        f = {form_icons.icon_path(form_icons.TEMPLATE_ICON): template_icon(),
             f"Pack/Actor/{actor}.pack.zs": actor_pack(actor)}
        if model:
            f[f"Model/{actor}.{actor}.bfres.zs"] = heart_model({"Mt_Body": (0.57, 0.0, 0.0, 1.0)})
        return f

    def test_icon_file(self):
        said = []
        pick = pick_icons.Pick("CoopPick_Test", "Obj_Test", "Item_X", {"Mt_Body": pick_icons.OWN_COLOUR})
        got = pick_icons.make_icons(romfs_reader(self.files()), said.append, picks=(pick,))
        self.assertEqual(list(got), ["UI/Tex/Icon/CoopPick_Test.bntx.zs"])
        data = got["UI/Tex/Icon/CoopPick_Test.bntx.zs"]
        self.assertEqual(len(data), ICON_BYTES)
        tex = texture.read_bntx(data)
        self.assertEqual(list(tex), ["CoopPick_Test"])
        self.assertEqual((tex["CoopPick_Test"].format, tex["CoopPick_Test"].width), (form_icons.ICON_FORMAT, 341))
        self.assertEqual(said, ["Pick icons: 1 of 1 made (CoopPick_Test)"])
        w, h, rgba = form_icons.decode_texture(data)
        self.assertEqual((w, h, int(rgba[0, 0, 3])), (341, 341, 0))   # (a clear corner: the fit keeps its margin)

    def test_missing_model_left_out_and_said(self):
        said = []
        pick = pick_icons.Pick("CoopPick_Test", "Obj_Test", "Item_X")
        got = pick_icons.make_icons(romfs_reader(self.files(model=False)), said.append, picks=(pick,))
        self.assertEqual(got, {})
        self.assertEqual(said, ["Pick icons: CoopPick_Test not made (no model Model/Obj_Test.Obj_Test.bfres.zs); its "
                                "card keeps Item_X.", "Pick icons: 0 of 1 made"])

    def test_no_template(self):
        said = []
        files = self.files()
        del files[form_icons.icon_path(form_icons.TEMPLATE_ICON)]
        self.assertEqual(pick_icons.make_icons(romfs_reader(files), said.append), {})
        self.assertIn("0 of 4 made (no game icon", said[0])


class BuildWiring(unittest.TestCase):
    """build.write_pick_icons: the icons land in the pack with size-table entries and their names are returned (the
    manifest's "pick_icons"); none made -> []."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.romfs = os.path.join(self.tmp.name, "romfs")
        self.out = os.path.join(self.tmp.name, "out")
        self.template = form_icons.icon_path(form_icons.TEMPLATE_ICON)

        class Dicts:
            def decompress(self, raw):
                return raw
        self.dicts = Dicts()
        old = build.recompress
        build.recompress = lambda dicts, raw, data: b"Z" + data
        self.addCleanup(setattr, build, "recompress", old)

    def run_with(self, make, template=True):
        if template:
            f = os.path.join(self.romfs, *self.template.split("/"))
            os.makedirs(os.path.dirname(f))
            with open(f, "wb") as h:
                h.write(b"template")
        old = pick_icons.make_icons
        pick_icons.make_icons = make
        try:
            table = rstb.Rstb()
            table.set(self.template[:-3], 0x30000)
            logs = []
            return build.write_pick_icons(self.romfs, self.out, self.dicts, table, logs.append), table, logs
        finally:
            pick_icons.make_icons = old

    def test_written_with_sizes(self):
        def make(read, log=print):
            self.assertEqual(read(self.template), b"template")
            return {form_icons.icon_path("CoopPick_Heart"): b"x" * 0x31000,
                    form_icons.icon_path("CoopPick_MagicJar_Small"): b"y"}
        got, table, _ = self.run_with(make)
        self.assertEqual(got, ["CoopPick_Heart", "CoopPick_MagicJar_Small"])
        with open(os.path.join(self.out, "UI", "Tex", "Icon", "CoopPick_Heart.bntx.zs"), "rb") as h:
            self.assertEqual(h.read(), b"Z" + b"x" * 0x31000)
        self.assertEqual(table.get("UI/Tex/Icon/CoopPick_Heart.bntx"), 0x31000 + build.PACK_SIZE_MARGIN)
        self.assertEqual(table.get("UI/Tex/Icon/CoopPick_MagicJar_Small.bntx"), 0x30000)

    def test_none_made(self):
        got, _, logs = self.run_with(lambda *a, **k: self.fail("drawn without a template"), template=False)
        self.assertEqual(got, [])
        self.assertIn("Pick icons: 0 of 4 made (no UI/Tex/Icon/", logs[-1])

        def broken(read, log=print):
            raise bfres.BfresError("cut short")
        got, _, logs = self.run_with(broken)
        self.assertEqual((got, os.path.isdir(self.out)), ([], False))
        self.assertEqual(logs[-1], "Pick icons: 0 of 4 made (cut short); the cards keep their stand-ins.")


class Manifest(unittest.TestCase):
    """A whole make on test_puppet_pack's made-up romfs writes the "pick_icons" key ([] there: no Trial screens, no
    game icon)."""

    def setUp(self):
        import test_puppet_pack as whole
        self.whole = whole.FullBuildTest
        self.whole.setUp(self)

    def tearDown(self):
        self.whole.tearDown(self)

    def write(self, *a, **k):
        return self.whole.write(self, *a, **k)

    def test_key_written(self):
        mod = os.path.join(self.dir, "mod")
        build.build(self.romfs, mod, log=lambda s: None, tunics=("red",), look_copies=1)
        with open(os.path.join(mod, "coop_puppet.json"), encoding="utf-8") as h:
            manifest = json.load(h)
        self.assertEqual(manifest["pick_icons"], [])


FORMS_RENDER_SHA256 = "027f39389d786d63beb581ed66bc0c71b0114a702234335d6afa0ab48d421bcc"


if __name__ == "__main__":
    unittest.main()
