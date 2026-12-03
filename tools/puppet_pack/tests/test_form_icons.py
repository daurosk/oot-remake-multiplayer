"""form_icons (row 342 P-ICONS) and the bfres reads it adds: synthetic data only (nothing from the game)."""
import math
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", ".."))

from puppet_pack import bfres, byml, form_icons, texture, tunic  # noqa: E402

try:
    import numpy  # noqa: F401
    HAVE_NUMPY = True
except ImportError:
    HAVE_NUMPY = False


def _str(s):
    return struct.pack("<H", len(s)) + s.encode() + b"\0"


def anim_file(bones):
    """A version-10 BFRES with one FSKA 'Pose' whose bone animations hold base values: bones [(name, flags, floats)]."""
    out = bytearray(0x100)
    out[0:8] = bfres.MAGIC
    struct.pack_into("<I", out, 8, 0x000A0000)
    arr = len(out)
    out += bytes(0x50)
    dic = len(out)
    out += struct.pack("<Ii", 0, 1) + bytes(8)
    struct.pack_into("<QQ", out, 0x58, arr, dic)
    banims = len(out)
    out += bytes(0x38 * len(bones))
    name_at = len(out)
    out += _str("Pose") + b"\0"
    out[arr:arr + 4] = b"FSKA"
    struct.pack_into("<Q", out, arr + 8, name_at)
    struct.pack_into("<Q", out, arr + 0x28, banims)
    struct.pack_into("<iiH", out, arr + 0x44, 0, 0, len(bones))
    for j, (name, flags, floats) in enumerate(bones):
        n = len(out)
        out += _str(name) + b"\0"
        base = len(out)
        out += struct.pack(f"<{len(floats)}f", *floats)
        b = banims + 0x38 * j
        struct.pack_into("<Q", out, b, n)
        struct.pack_into("<Q", out, b + 0x10, base)
        struct.pack_into("<I", out, b + 0x28, flags)
    return bytes(out)


def one_texture_bntx(name, room=8):
    """Just the parts _renamed touches: BNTX magic, _STR (16-byte header, count, the empty name, the texture's name,
    `room` spare bytes) then _DIC with one name."""
    head = b"BNTX" + bytes(12)
    strs = b"_STR" + bytes(12) + struct.pack("<I", 1) + b"\0\0\0\0" + _str(name)
    strs += bytes(room + (-len(strs) - room) % 8)
    dic = b"_DIC" + struct.pack("<i", 1) + struct.pack("<iHHQ", -1, 1, 0, 0) \
        + struct.pack("<IHHQ", tunic._dict_bit(name), 0, 1, 0)
    return head + strs + dic


class SkeletalAnims(unittest.TestCase):
    def test_base_values(self):
        data = anim_file([("Root", bfres.ANIM_BASE_SCALE | bfres.ANIM_BASE_ROTATE | bfres.ANIM_BASE_TRANSLATE,
                           (1, 1, 1, 0.5, 0, 0, 1, 0, 2, 0)),
                          ("Arm", bfres.ANIM_BASE_ROTATE, (0, 0.25, 0, 1))])
        a = bfres.skeletal_anims(data)["Pose"]
        self.assertEqual((a.frame_count, a.curve_count), (0, 0))
        self.assertEqual(a.bones["Root"][2], (0.0, 2.0, 0.0))
        self.assertEqual(a.bones["Arm"], (None, (0.0, 0.25, 0.0, 1.0), None))

    def test_not_a_model_file(self):
        with self.assertRaises(bfres.BfresError):
            bfres.skeletal_anims(b"BNTX" + bytes(0x100))


def material_anim_file(textures, patterns, name="Color", magic=b"FMAA"):
    """A version-10 BFRES with one material animation (bfres module notes, "FMAA"): `patterns` [(material, sampler,
    curve)] where curve is (frames, u8 keys, scale, offset) for a 0x404A curve (u8 frames, u8 keys, step of whole
    numbers, as every texture pattern curve of the dump romfs) or an int for a constant texture number."""
    out = bytearray(0x100)
    out[0:8] = bfres.MAGIC
    struct.pack_into("<I", out, 8, 0x000A0000)
    arr = len(out)
    out += bytes(0x70)
    dic = len(out)
    out += struct.pack("<Ii", 0, 1) + bytes(8)
    struct.pack_into("<QQ", out, 0x68, arr, dic)

    def put(blob):
        at = len(out)
        out.extend(blob)
        out.extend(bytes(-len(out) % 8))
        return at

    names = [put(_str(t)) for t in textures]
    names_at = put(struct.pack(f"<{len(names)}Q", *names))
    entries = put(bytes(0x40 * len(patterns)))
    for j, (mat, sampler, curve) in enumerate(patterns):
        e = entries + 0x40 * j
        info = put(struct.pack("<QHHI", put(_str(sampler)), 0 if not isinstance(curve, int) else 0xFFFF,
                               0xFFFF if not isinstance(curve, int) else 0, 0))
        curves = consts = 0
        if isinstance(curve, int):
            consts = put(struct.pack("<Ii", 0, curve))
        else:
            frames, keys, scale, offset = curve
            c = bytearray(0x30)
            struct.pack_into("<QQHH", c, 0, put(bytes(frames)), put(bytes(keys)), 0x404A, len(keys))
            struct.pack_into("<ff", c, 0x24, scale, offset)
            curves = put(bytes(c))
        struct.pack_into("<QQQQ", out, e, put(_str(mat)), 0, info, curves)
        struct.pack_into("<Q", out, e + 0x20, consts)
        struct.pack_into("<H", out, e + 0x34, 1)
    out[arr:arr + 4] = magic
    struct.pack_into("<Q", out, arr + 8, put(_str(name)))
    struct.pack_into("<Q", out, arr + 0x28, entries)
    struct.pack_into("<Q", out, arr + 0x38, names_at)
    struct.pack_into("<H", out, arr + 0x62, len(patterns))
    struct.pack_into("<H", out, arr + 0x6C, len(textures))
    return bytes(out)


class MaterialAnims(unittest.TestCase):
    # Enemy_IronKnuckle_Silver_Color Mt_Armor _a0 (bfres module notes): u8 frames 0 1 2, keys 0x00 0x40 0x80, scale 1/64.
    ARMOR = [f"Mt_Armor_Enemy_IronKnuckle_Silver_Alb.{k}" for k in range(3)]

    def test_texture_pattern_curve(self):
        data = material_anim_file(self.ARMOR, [("Mt_Armor", "_a0", ((0, 1, 2), (0x00, 0x40, 0x80), 1 / 64, 0.0))])
        a = bfres.material_anims(data)["Color"]
        self.assertEqual(a.patterns["Mt_Armor"]["_a0"], [(0.0, self.ARMOR[0]), (1.0, self.ARMOR[1]),
                                                          (2.0, self.ARMOR[2])])
        # The compendium's Frame picks the key at or before it (IK Black 2, White 1, Silver 0).
        self.assertEqual([a.textures_at(f)["Mt_Armor"]["_a0"] for f in (0, 1, 2, 5)], self.ARMOR + self.ARMOR[2:])

    def test_constant_pattern(self):
        data = material_anim_file(["A.0", "A.1"], [("Mt_Hair", "_a0", 1)])
        self.assertEqual(bfres.material_anims(data)["Color"].textures_at(0), {"Mt_Hair": {"_a0": "A.1"}})

    def test_key_out_of_range(self):
        data = material_anim_file(["A.0"], [("Mt_Hair", "_a0", ((0, 1), (0, 1), 1.0, 0.0))])
        with self.assertRaises(bfres.BfresError):
            bfres.material_anims(data)

    def test_not_an_fmaa(self):
        with self.assertRaises(bfres.BfresError):
            bfres.material_anims(material_anim_file(["A.0"], [("M", "_a0", 0)], magic=b"FSKA"))
        with self.assertRaises(bfres.BfresError):
            bfres.material_anims(b"BNTX" + bytes(0x100))


class RenderState(unittest.TestCase):
    def state(self, values):
        """Bfres._render_state of one material whose render info values are `values` (strings or None for a number)."""
        out = bytearray(0x50)
        offs = []
        for v in values:
            if v is None:
                offs.append(0x3F800000)
                continue
            offs.append(len(out))
            out += _str(v) + bytes(-(len(out) + len(v) + 3) % 8)
        start = len(out)
        out += struct.pack(f"<{len(offs)}Q", *offs)
        struct.pack_into("<QQ", out, 0x40, start, len(out))
        b = bfres.Bfres.__new__(bfres.Bfres)
        b.data = bytes(out)
        return b._render_state(0)

    def test_states(self):
        # dump romfs: Enemy_TorchSlug Mt_Body_Alp translucent src_alpha one_minus_src_alpha; Enemy_Wolfos Mt_Hair mask.
        self.assertEqual(self.state(["translucent", None, "add", "src_alpha", "one_minus_src_alpha"]),
                         ("translucent", ("src_alpha", "one_minus_src_alpha")))
        self.assertEqual(self.state(["mask", None]), ("mask", ()))

    def test_none_or_two_states(self):
        self.assertEqual(self.state(["add", "one", "one"]), ("", ()))
        self.assertEqual(self.state(["opaque", "mask"]), ("", ()))


class CompendiumEntry(unittest.TestCase):
    def members(self, anims):
        d = "Enemy_Foo_Dictionary"
        mi = f"Component/ModelInfo/{d}.engine__component__ModelInfo.bgyml"
        base = "Component/ModelInfo/Enemy_Foo.engine__component__ModelInfo.bgyml"
        table = f"GameParameter/GameParameterTable/{d}.engine__actor__GameParameterTable.bgyml"
        param = f"GameParameter/EnemyDictionaryParam/{d}.game__enemy__EnemyDictionaryParam.bgyml"
        return {
            f"Actor/{d}.engine__actor__ActorParam.bgyml": byml.dumps(
                {"Components": {"ModelInfoRef": "?" + mi, "GameParameterTableRef": "?" + table}}),
            mi: byml.dumps({"$parent": "Work/" + base[:-len(".bgyml")] + ".gyml", "ModelVariationAnims": anims}),
            base: byml.dumps({"FmdbName": "Enemy_Foo", "ModelProjectName": "Enemy_Foo"}),
            table: byml.dumps({"Components": {"EnemyDictionaryParam": "?" + param}}),
            param: byml.dumps({"CameraResetLatOfs": 10.0, "CameraResetFrontLngOfs": 0.0,
                               "CharacterBoundingRadius": 2.0, "EventCameraAnimeName": "View05",
                               "CharacterBoundingSphereOfs": {"X": 0.5, "Y": 0.0, "Z": -0.5}}),
        }

    def test_follows_the_actor(self):
        e = form_icons.compendium_entry("Enemy_Foo", self.members(
            [{"Fmab": "Work/Model/Enemy/Enemy_Foo/output/Enemy_Foo_Color.fmab"},
             {"Fmab": "Work/Model/Enemy/EnemyDictionary/output/Enemy_Foo_EnemyDictionary.fskb"}]))
        self.assertEqual(e.model_path, "Model/Enemy_Foo.Enemy_Foo.bfres.zs")
        self.assertEqual(e.pose, "Enemy_Foo_EnemyDictionary")   # the .fskb, never the .fmab
        self.assertEqual((e.lat, e.lng, e.radius, e.camera_anim), (10.0, 0.0, 2.0, "View05"))

    def test_no_actor(self):
        with self.assertRaises(form_icons.IconError):
            form_icons.compendium_entry("Enemy_Bar", self.members([]))


class IconFile(unittest.TestCase):
    def test_swizzle_round_trip(self):
        width_bytes, rows = 96 * 16 // 4, 40
        lin = bytes((i * 7 + i // 13) & 0xFF for i in range(width_bytes * rows))
        size = 6 * 512 * 16   # 384 bytes = 6 GOBs wide, 40 rows in one 16-GOB-tall block
        sw = form_icons.swizzle(lin, width_bytes, rows, 4, size)
        self.assertEqual(texture.deswizzle(sw, width_bytes, rows, 4), lin)

    def test_renamed(self):
        data = one_texture_bntx("Land_Gerudo_HorsebackArcheryTarget_A_01")
        out = form_icons._renamed(data, "Land_Gerudo_HorsebackArcheryTarget_A_01", "CoopForm_Stalchild")
        self.assertEqual(len(out), len(data))
        self.assertIn(_str("CoopForm_Stalchild"), out)
        e = out.find(b"_DIC")
        self.assertEqual(struct.unpack_from("<I", out, e + 0x18)[0], tunic._dict_bit("CoopForm_Stalchild"))

    def test_name_too_long(self):
        data = one_texture_bntx("Short", room=0)
        with self.assertRaises(form_icons.IconError):
            form_icons._renamed(data, "Short", "CoopForm_A_Much_Longer_Name_Than_Fits")

    def test_icon_path(self):
        self.assertEqual(form_icons.icon_path("CoopForm_Stalchild"), "UI/Tex/Icon/CoopForm_Stalchild.bntx.zs")

    def test_no_tools_no_icons(self):
        said = []
        orig = form_icons.have_tools
        form_icons.have_tools = lambda: "astc_encoder"
        try:
            self.assertEqual(form_icons.make_icons([("Enemy_Foo", "CoopForm_Foo")], lambda p: None, said.append), {})
        finally:
            form_icons.have_tools = orig
        self.assertIn("names only", said[0])


@unittest.skipUnless(HAVE_NUMPY, "numpy")
class Posing(unittest.TestCase):
    def test_world_matrices_pose_over_rest(self):
        import numpy as np
        root = bfres.Bone("Root", -1, bfres.BONE_VISIBLE | bfres.ROTATION_EULER_XYZ, (1, 1, 1), (0, 0, 0, 1), (0, 1, 0))
        arm = bfres.Bone("Arm", 0, bfres.BONE_VISIBLE | bfres.ROTATION_EULER_XYZ, (1, 1, 1), (0, 0, 0, 1), (1, 0, 0))
        rest = form_icons.world_matrices([root, arm])
        self.assertTrue(np.allclose(rest[1][:3, 3], (1, 1, 0)))
        posed = form_icons.world_matrices([root, arm], {"Root": (None, (0, 0, math.pi / 2, 1), None)})
        self.assertTrue(np.allclose(posed[1][:3, 3], (0, 2, 0)))   # the arm turned 90 degrees about Z with its root

    def test_quaternion_and_euler_agree(self):
        import numpy as np
        a = form_icons._rotation((0, 0, math.pi / 2, 1), True)
        s = math.sin(math.pi / 4)
        b = form_icons._rotation((0, 0, s, s), False)
        self.assertTrue(np.allclose(a, b))

    def test_render_fits_and_is_clear_around(self):
        import numpy as np
        p = np.array([[-1.0, -1.0, 0.0], [1.0, -1.0, 0.0], [0.0, 1.0, 0.0]])
        n = np.tile([0.0, 0.0, 1.0], (3, 1))
        out = form_icons.render([(p, n, None, [(0, 1, 2)], None)], 0.0, 0.0, size=32)
        self.assertEqual(out.shape, (32, 32, 4))
        self.assertEqual(out[0, 0, 3], 0)        # the corner stays clear
        self.assertEqual(out[20, 16, 3], 255)    # the middle is drawn



class BuildWiring(unittest.TestCase):
    """build.write_form_icons: the icons land in the pack, each with a size-table entry; any trouble leaves them out."""

    def setUp(self):
        import tempfile
        from puppet_pack import build, rstb
        self.build, self.rstb = build, rstb
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.romfs = os.path.join(self.tmp.name, "romfs")
        self.out = os.path.join(self.tmp.name, "out")
        self.template = form_icons.icon_path(form_icons.TEMPLATE_ICON)
        self.made = [("Enemy_Stalchild", "CoopForm_Stalchild"), ("Enemy_Moblin", "CoopForm_Moblin")]
        # write_enemy_forms's answer: a dict per actor made, the other games' copies with copy_of (left out).
        self.forms = [{"actor": "CoopForm_Stalchild", "from": "Enemy_Stalchild", "pack": "p"},
                      {"actor": "CoopFormCopy_Stalchild", "from": "Enemy_Stalchild", "copy_of": "CoopForm_Stalchild"},
                      {"actor": "CoopForm_Moblin", "from": "Enemy_Moblin", "pack": "p"}]

        class Dicts:
            def decompress(self, raw):
                return raw
        self.dicts = Dicts()
        for name, fake in (("recompress", lambda dicts, raw, data: b"Z" + data),):
            old = getattr(build, name)
            setattr(build, name, fake)
            self.addCleanup(setattr, build, name, old)

    def put_template(self):
        f = os.path.join(self.romfs, *self.template.split("/"))
        os.makedirs(os.path.dirname(f))
        with open(f, "wb") as h:
            h.write(b"template")

    def run_with(self, make):
        old = form_icons.make_icons
        form_icons.make_icons = make
        try:
            table = self.rstb.Rstb()
            table.set(self.template[:-3], 0x30000)
            logs = []
            got = self.build.write_form_icons(self.romfs, self.out, self.dicts, table, self.forms, logs.append)
            return got, table, logs
        finally:
            form_icons.make_icons = old

    def test_icons_written_with_sizes(self):
        self.put_template()
        seen = []

        def make(kinds, read, log=print):
            seen.append((kinds, read(self.template)))
            return {form_icons.icon_path("CoopForm_Stalchild"): b"x" * 0x31000}
        got, table, logs = self.run_with(make)
        self.assertEqual(seen, [(self.made, b"template")])
        self.assertEqual(got, ["UI/Tex/Icon/CoopForm_Stalchild.bntx.zs"])
        with open(os.path.join(self.out, "UI", "Tex", "Icon", "CoopForm_Stalchild.bntx.zs"), "rb") as h:
            self.assertEqual(h.read(), b"Z" + b"x" * 0x31000)
        self.assertEqual(table.get("UI/Tex/Icon/CoopForm_Stalchild.bntx"), 0x31000 + self.build.PACK_SIZE_MARGIN)
        self.assertIsNone(table.get("UI/Tex/Icon/CoopForm_Moblin.bntx"))
        self.assertIn("1 of 2", logs[-1])

    def test_template_size_when_bigger(self):
        self.put_template()
        _, table, _ = self.run_with(lambda kinds, read, log=print: {form_icons.icon_path("CoopForm_Moblin"): b"x"})
        self.assertEqual(table.get("UI/Tex/Icon/CoopForm_Moblin.bntx"), 0x30000)

    def test_no_template_or_trouble(self):
        got, _, logs = self.run_with(lambda *a, **k: self.fail("drawn without a template"))
        self.assertEqual(got, [])
        self.assertIn("not made", logs[-1])
        self.put_template()

        def broken(kinds, read, log=print):
            raise bfres.BfresError("cut short")
        got, _, logs = self.run_with(broken)
        self.assertEqual((got, os.path.isdir(self.out)), ([], False))
        self.assertIn("cut short", logs[-1])


class HairColour(unittest.TestCase):
    """form_icons.tint_texture: only a hair colour map (Enemy_Wolfos Mt_Hair _a1) tints; another _a1 is a layer."""

    def test_which_a1_tints(self):
        hair = bfres.Material("Mt_Hair", ["Mt_Hair_Enemy_Wolfos_Alb", "Mt_HairColor_Enemy_Wolfos_Alb"], ["_a0", "_a1"])
        fur = bfres.Material("Mt_Fur", ["Mt_Fur_Enemy_Moblin_Alb", "Mt_Fur_Enemy_Moblin_2_Alb"], ["_a0", "_a1"])
        self.assertEqual(form_icons.tint_texture(hair), "Mt_HairColor_Enemy_Wolfos_Alb")
        self.assertEqual(form_icons.tint_texture(fur), "")
        white = {"Mt_Hair": {"_a0": "Mt_Hair_Enemy_Wolfos_White_Alb", "_a1": "Mt_HairColor_Enemy_Wolfos_White_Alb"}}
        self.assertEqual(form_icons.tint_texture(hair, white), "Mt_HairColor_Enemy_Wolfos_White_Alb")
        self.assertEqual(form_icons.colour_texture(hair, white), "Mt_Hair_Enemy_Wolfos_White_Alb")

    @unittest.skipUnless(HAVE_NUMPY, "numpy")
    def test_tint_multiplies_at_its_own_uvs(self):
        import numpy as np
        p = np.array([[-1.0, -1.0, 0.0], [1.0, -1.0, 0.0], [0.0, 1.0, 0.0]])
        n = np.tile([0.0, 0.0, 1.0], (3, 1))
        white = np.full((2, 2, 4), 255, dtype=np.uint8)
        tint = np.zeros((2, 2, 4), dtype=np.uint8)
        tint[:, 0] = (0, 0, 200, 255)   # left half blue, right half black
        uv0 = np.full((3, 2), 0.25)
        plain = form_icons.render([(p, n, uv0, [(0, 1, 2)], white, "opaque", ())], 0.0, 0.0, size=32)
        tinted = form_icons.render([(p, n, uv0, [(0, 1, 2)], white, "opaque", (), (tint, np.full((3, 2), 0.25)))],
                                   0.0, 0.0, size=32)
        self.assertGreater(plain[20, 16, 0], 100)
        self.assertEqual((tinted[20, 16, 0], tinted[20, 16, 1]), (0, 0))
        self.assertGreater(tinted[20, 16, 2], 100)
        black = form_icons.render([(p, n, uv0, [(0, 1, 2)], white, "opaque", (), (tint, np.full((3, 2), 0.75)))],
                                  0.0, 0.0, size=32)
        self.assertEqual(int(black[20, 16, :3].max()), 0)


if __name__ == "__main__":
    unittest.main()
