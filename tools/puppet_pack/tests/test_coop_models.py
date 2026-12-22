"""design-custom-models-0145 phase 1: installed models (coop_models.py, skin.py's model-only form, write_skins).
Synthetic data only: tiny made-up model, texture and pack files made here; no game or mod files.

    python -m pytest tools/puppet_pack/tests/test_coop_models.py
"""
import hashlib
import os
import shutil
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import build, byml, coop_models, rstb, sarc, skin, zs  # noqa: E402

try:
    import zstandard
except ImportError:  # pragma: no cover
    zstandard = None

BONES = [("Root", -1), ("Spine", 0), ("Head", 1), ("Hand_L", 1), ("Hand_R", 1)]
MATERIALS = [("Mt_Body", ["Mt_Body_Game_Alb"]), ("Mt_Hair", ["Mt_Hair_Game_Alb"])]
SHAPES = [("Body", 0, 4), ("Hair", 1, 1)]
# A tunic: a cloth bone of its own and Link's spine (it binds to Link's bones by name), its vest texture.
TUNIC = {"bones": [("Root", -1), ("Spine", 0), ("Ph_Cloth", 1)], "materials": [("Mt_Vest", ["Mt_Vest_TagA_Alb"])],
         "shapes": [("Vest", 0, 4)], "matrix": (0, 1, 2)}


def fake_model(name="Player_Adult", bones=BONES, materials=MATERIALS, shapes=SHAPES, matrix=(0, 1, 2), pad=0):
    """A model file bfres.Bfres reads: header, one FMDL with its FSKL (bones, skin table), FMATs (texture names) and
    FSHPs (each with an FVTX, no meshes), strings at the end. 'pad' grows it (a bigger model)."""
    raw = bytearray(0x100)
    raw[:8] = b"FRES    "
    struct.pack_into("<I", raw, 8, 0x000A0400)
    strings = {}

    def string(text):
        if text not in strings:
            strings[text] = None
        return text

    def put(data, align=8):
        while len(raw) % align:
            raw.append(0)
        at = len(raw)
        raw.extend(data)
        return at
    fixups = []   # (at, string): u64 string offsets filled once the strings are placed

    def ref(at, text):
        fixups.append((at, string(text)))
    model_dict = put(struct.pack("<iI", 0, 1) + bytes(16))
    blank = put(bytes(16))
    fmdl = put(bytes(0x70))
    raw[fmdl:fmdl + 4] = b"FMDL"
    ref(fmdl + 8, name)
    fskl = put(bytes(0x40))
    raw[fskl:fskl + 4] = b"FSKL"
    bones_at = put(bytes(0x58 * len(bones)))
    for k, (bone, parent) in enumerate(bones):
        b = bones_at + 0x58 * k
        ref(b, bone)
        struct.pack_into("<HH", raw, b + 0x20, k, 0xFFFF if parent < 0 else parent)
        struct.pack_into("<10f", raw, b + 0x30, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0)
    table = put(struct.pack(f"<{len(matrix)}H", *matrix)) if matrix else 0
    struct.pack_into("<QQ", raw, fskl + 0x10, bones_at, table)
    struct.pack_into("<HHH", raw, fskl + 0x38, len(bones), len(matrix), 0)
    mats = put(bytes(0xB0 * len(materials)))
    for k, (mat, texs) in enumerate(materials):
        m = mats + 0xB0 * k
        raw[m:m + 4] = b"FMAT"
        ref(m + 8, mat)
        names = put(bytes(8 * len(texs)))
        for t, tex in enumerate(texs):
            ref(names + 8 * t, tex)
        struct.pack_into("<Q", raw, m + 0x20, names)
        raw[m + 0xA3] = len(texs)
    shp = put(bytes(0x60 * len(shapes)))
    for k, (shape, mat, skin_count) in enumerate(shapes):
        s = shp + 0x60 * k
        raw[s:s + 4] = b"FSHP"
        ref(s + 8, shape)
        fvtx = put(b"FVTX" + bytes(0x20))
        struct.pack_into("<QQ", raw, s + 0x10, fvtx, 0)
        struct.pack_into("<HH", raw, s + 0x52, mat, 0)
        raw[s + 0x5A] = skin_count
    struct.pack_into("<QQQ", raw, fmdl + 0x18, fskl, 0, shp)
    struct.pack_into("<Q", raw, fmdl + 0x38, mats)
    struct.pack_into("<HH", raw, fmdl + 0x6A, len(shapes), len(materials))
    placed = {}
    for text in strings:
        placed[text] = put(struct.pack("<H", len(text)) + text.encode() + b"\0", 2)
    for at, text in fixups:
        struct.pack_into("<Q", raw, at, placed[text])
    struct.pack_into("<QQ", raw, 0x28, fmdl, model_dict)
    struct.pack_into("<Q", raw, 0xB0, blank)
    raw.extend(bytes(pad))
    return bytes(raw)


def fake_tex(tag=b"\x01"):
    return b"BNTX" + bytes(28) + tag * 64


def player_pack(variant):
    """A player pack with the shape skin.py and coop_models read: its ActorParam (a $parent) and ModelInfo."""
    base = {"Components": {"ModelInfoRef": "?Component/ModelInfo/Base.engine__component__ModelInfo.bgyml",
                           "ASRef": f"?AS/Player_{variant}.root.asb"}}
    child = {"$parent": "Work/Actor/Player_Base.engine__actor__ActorParam.gyml",
             "Components": {"ModelInfoRef": f"?Component/ModelInfo/{variant}.engine__component__ModelInfo.bgyml"}}
    return {
        "Actor/Player_Base.engine__actor__ActorParam.bgyml": byml.dumps(base),
        f"Actor/Player_{variant}.engine__actor__ActorParam.bgyml": byml.dumps(child),
        "Component/ModelInfo/Base.engine__component__ModelInfo.bgyml": byml.dumps({"FmdbName": "Base"}),
        f"Component/ModelInfo/{variant}.engine__component__ModelInfo.bgyml": byml.dumps(
            {"FmdbName": f"Player_{variant}", "ModelProjectName": f"Player_{variant}"}),
    }


@unittest.skipIf(zstandard is None, "needs zstandard")
class CoopModelsTest(unittest.TestCase):
    """A made-up game (dictionaries, player packs, player models, a size table) and model folders beside it."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="coop_models_test_")
        self.romfs = os.path.join(self.dir, "game")
        samples = [(f"Model/Player_Adult Mt_Body {i} " * 20).encode() for i in range(300)]
        self.zsdic = {"zs.zsdic": zstandard.train_dictionary(2048, samples, dict_id=1).as_bytes(),
                      "pack.zsdic": zstandard.train_dictionary(2048, samples, dict_id=4).as_bytes()}
        self.put(self.romfs, "Pack/ZsDic.pack.zs", zstandard.ZstdCompressor().compress(sarc.write(self.zsdic)))
        self.dicts = zs.Dicts.from_romfs(self.romfs)
        t = rstb.Rstb()
        for v in ("Child", "Adult"):
            self.put(self.romfs, f"Pack/Actor/Player_{v}.pack.zs", self.dicts.compress(sarc.write(player_pack(v)),
                                                                                    "pack.zsdic"))
            self.put(self.romfs, coop_models.player_model(v), self.plain(fake_model(f"Player_{v}")))
            t.set(f"Model/Player_{v}.Player_{v}.bfres", 300000)
            t.set(f"Actor/Player_{v}.engine__actor__ActorParam.bgyml", 8000)
            t.set(f"Pack/Actor/Player_{v}.pack", 40000)
        self.put(self.romfs, "Tex/Mt_Body_Game_Alb.bntx.zs", self.plain(fake_tex()))
        self.put(self.romfs, "Tex/Mt_Hair_Game_Alb.bntx.zs", self.plain(fake_tex()))
        t.set("Tex/Mt_Body_Game_Alb.bntx", 1000)
        self.table = t

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    @staticmethod
    def plain(data):
        return zstandard.ZstdCompressor(write_content_size=True).compress(data)

    @staticmethod
    def put(root, rel, data):
        p = os.path.join(root, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def model(self, name="ss", materials=None, texes=None, pad=1000, child=False, **kw):
        """A model-only folder: romfs/Model/Player_Adult.Player_Adult.bfres.zs (+ the child's) naming textures of its
        own (Mt_Body_SSOld_Alb), the game's hair; romfs/Tex with its own; a notes file and coop-model.json on top."""
        root = os.path.join(self.dir, name)
        mats = materials or [("Mt_Body", ["Mt_Body_SSOld_Alb"]), ("Mt_Hair", ["Mt_Hair_Game_Alb"])]
        self.put(root, "romfs/" + coop_models.player_model("Adult"), self.plain(fake_model(materials=mats, pad=pad,
                                                                                          **kw)))
        if child:
            self.put(root, "romfs/" + coop_models.player_model("Child"),
                     self.plain(fake_model("Player_Child", materials=mats, pad=pad)))
        for tex, data in (texes if texes is not None else {"Mt_Body_SSOld_Alb": fake_tex()}).items():
            self.put(root, f"romfs/Tex/{tex}.bntx.zs", self.plain(data))
        self.put(root, "notes for the player.md", b"# my model\n")
        self.put(root, "coop-model.json", b'{"id": "SSLink", "name": "SS Link", "version": "1"}')
        return root

    def skins(self, skins, self_dir=None):
        said = []
        out_romfs = os.path.join(self.dir, "out", "romfs")
        made = build.write_skins(self.romfs, out_romfs, self.dicts, self.table, skins, log=said.append,
                                 self_dir=self_dir)
        return made, said, out_romfs

    def left_out(self, folder, words, skin_id="SS"):
        made, said, _ = self.skins([(skin_id, folder)])
        self.assertEqual(made, [], said)
        self.assertTrue(any(f"skin {skin_id}: left out" in s and words in s for s in said), said)

    # ---- the model-only form, built ----

    def test_model_only_builds(self):
        folder = self.model()
        made, said, out = self.skins([("SS", folder)], self_dir=os.path.join(self.dir, "out", "self"))
        [(sk, _, entry)] = made
        self.assertEqual(entry["form"], "model")
        self.assertEqual(entry["variants"], ["Adult"])
        self.assertEqual(entry["models"], {"Adult": "CoopSkin_SS_Adult"})
        self.assertEqual(entry["actors"], {"Adult": "CoopPuppet_Adult_Skin_SS"})
        self.assertEqual(sorted(entry["files"]), ["Model/CoopSkin_SS_Adult.Player_Adult.bfres.zs",
                                                  "Tex/Mt_Body_SSOld_Alb.bntx.zs"])
        # The mod's model under the skin's project name, byte for byte; the drop-in path is never written.
        with open(os.path.join(folder, "romfs", *coop_models.player_model("Adult").split("/")), "rb") as f:
            mine = f.read()
        with open(os.path.join(out, "Model", "CoopSkin_SS_Adult.Player_Adult.bfres.zs"), "rb") as f:
            self.assertEqual(f.read(), mine)
        self.assertFalse(os.path.exists(os.path.join(out, "Model", "Player_Adult.Player_Adult.bfres.zs")))
        # K10: the game's entry + what the model grew, rounded up to 0x1000 (not raw + 0x1000).
        game_raw = len(fake_model("Player_Adult"))
        mod_raw = len(self.dicts.decompress(mine))
        want = coop_models.round_up(300000 + mod_raw - game_raw)
        self.assertEqual(self.table.get("Model/CoopSkin_SS_Adult.Player_Adult.bfres"), want)
        self.assertEqual(want % 0x1000, 0)
        self.assertEqual(self.table.get("Tex/Mt_Body_SSOld_Alb.bntx"), len(fake_tex()) + coop_models.TEX_MARGIN)
        # The skin's player pack: the game's, its ActorParam on a ModelInfo of its own; the game's ModelInfo unchanged.
        ap = byml.loads(sk.members["Adult"]["Actor/Player_Adult.engine__actor__ActorParam.bgyml"])
        self.assertEqual(ap["Components"]["ModelInfoRef"], "?" + coop_models.model_info_path("SS", "Adult"))
        self.assertEqual(byml.loads(sk.members["Adult"][coop_models.model_info_path("SS", "Adult")]),
                         {"FmdbName": "Player_Adult", "ModelProjectName": "CoopSkin_SS_Adult"})
        self.assertEqual(sk.members["Adult"]["Component/ModelInfo/Adult.engine__component__ModelInfo.bgyml"],
                         player_pack("Adult")["Component/ModelInfo/Adult.engine__component__ModelInfo.bgyml"])
        # The hash is the folder's (r2.5), and the self pack is written for the wearer.
        files = coop_models.romfs_files(os.path.join(folder, "romfs"))
        self.assertEqual(entry["sha256"], coop_models.folder_hash(os.path.join(folder, "romfs"), files, build.read))
        self.assertEqual(entry["self_files"], {"Pack/Actor/Player_Adult.pack.zs": "coop_skin_self/SS/Player_Adult.pack.zs"})
        self.assertIsNotNone(self.table.get(coop_models.model_info_path("SS", "Adult")))

    def test_both_ages(self):
        made, said, _ = self.skins([("SS", self.model(child=True))])
        self.assertEqual(made[0][2]["variants"], ["Child", "Adult"], said)
        self.assertEqual(made[0][2]["models"], {"Child": "CoopSkin_SS_Child", "Adult": "CoopSkin_SS_Adult"})

    # ---- N1 / r2.5: the hash ----

    # ---- fix-custom-model-pause-preview-0152: the pause menu's own Link (PouchPlayer_<Age>) ----

    def game_pouch(self, v):
        actor = f"PouchPlayer_{v}"
        ap = f"Actor/{actor}.engine__actor__ActorParam.bgyml"
        info = f"Component/ModelInfo/{v}.engine__component__ModelInfo.bgyml"
        members = {ap: byml.dumps({"Components": {"ModelInfoRef": "?" + info, "ASRef": "?AS/Player_Pouch.root.asb"}}),
                   info: byml.dumps({"FmdbName": f"Player_{v}", "ModelProjectName": f"Player_{v}"}),
                   "Phive/Cloth.bgyml": b"cloth"}
        self.put(self.romfs, f"Pack/Actor/{actor}.pack.zs", self.dicts.compress(sarc.write(members), "pack.zsdic"))
        self.table.set(ap, 7000)
        self.table.set(f"Pack/Actor/{actor}.pack", 30000)
        return members

    def test_pause_menu_link_wears_the_model(self):
        games = {v: self.game_pouch(v) for v in ("Child", "Adult")}
        self_dir = os.path.join(self.dir, "out", "coop_skin_self")
        [(_, _, entry)], said, out = self.skins([("SS", self.model(child=True))], self_dir)
        for v, game in games.items():
            rel = f"Pack/Actor/PouchPlayer_{v}.pack.zs"
            self.assertEqual(entry["self_files"][rel], f"coop_skin_self/SS/PouchPlayer_{v}.pack.zs", said)
            self.assertFalse(os.path.exists(os.path.join(out, *rel.split("/"))))   # (the wearer's only: the kit's)
            menu, world = (sarc.read(self.dicts.decompress(build.read(os.path.join(self_dir, "SS", f"{a}_{v}.pack.zs"))))
                           for a in ("PouchPlayer", "Player"))
            ap = f"Actor/PouchPlayer_{v}.engine__actor__ActorParam.bgyml"
            comps = byml.loads(menu[ap])["Components"]
            info = coop_models.model_info_path("SS", v)
            self.assertEqual(comps, {"ModelInfoRef": "?" + info, "ASRef": "?AS/Player_Pouch.root.asb"})
            self.assertEqual(menu[info], world[info])   # the model the Link in the world is
            self.assertEqual({k: d for k, d in menu.items() if k not in (ap, info)},
                             {k: d for k, d in game.items() if k != ap})
            self.assertGreater(self.table.get(ap), 7000)
            self.assertGreaterEqual(self.table.get(rel[:-3]), 30000)

    def test_pause_menu_link_of_the_models_age_only(self):
        for v in ("Child", "Adult"):
            self.game_pouch(v)
        [(_, _, entry)], _, _ = self.skins([("SS", self.model())], os.path.join(self.dir, "self"))
        self.assertIn("Pack/Actor/PouchPlayer_Adult.pack.zs", entry["self_files"])
        self.assertNotIn("Pack/Actor/PouchPlayer_Child.pack.zs", entry["self_files"])

    def test_no_pause_menu_pack_keeps_the_model(self):
        # (a dump without it: the world's Link still wears the model, the menu keeps Link, said)
        [(_, _, entry)], said, _ = self.skins([("SS", self.model())], os.path.join(self.dir, "self"))
        self.assertEqual(list(entry["self_files"]), ["Pack/Actor/Player_Adult.pack.zs"])
        self.assertTrue(any("pause menu shows Link's own Adult model" in s for s in said), said)

    def pack_form(self, own_pouch=False, **kw):
        """A pack-form mod: its own Player_Adult pack naming its own project, that model, maybe its PouchPlayer pack."""
        root = os.path.join(self.dir, "packform")
        info = "Component/ModelInfo/Adult.engine__component__ModelInfo.bgyml"
        named = byml.dumps({"FmdbName": "Player_Adult", "ModelProjectName": "Npc_Mod"})
        self.put(root, "romfs/Pack/Actor/Player_Adult.pack.zs",
                 self.dicts.compress(sarc.write(dict(player_pack("Adult"), **{info: named})), "pack.zsdic"))
        self.put(root, "romfs/Model/Npc_Mod.Player_Adult.bfres.zs", self.plain(fake_model(**kw)))
        if own_pouch:
            members = dict(self.game_pouch("Adult"), **{info: named, "Phive/Cloth.bgyml": b"the maker's cloth"})
            self.put(root, "romfs/Pack/Actor/PouchPlayer_Adult.pack.zs",
                     self.dicts.compress(sarc.write(members), "pack.zsdic"))
        return root

    def pack_form_menu(self, **kw):
        self.game_pouch("Adult")
        self_dir = os.path.join(self.dir, "self")
        [(_, _, entry)], said, _ = self.skins([("Mod", self.pack_form(**kw))], self_dir)
        if "Pack/Actor/PouchPlayer_Adult.pack.zs" not in entry["self_files"]:
            return None, said
        return sarc.read(self.dicts.decompress(build.read(os.path.join(self_dir, "Mod", "PouchPlayer_Adult.pack.zs")))), said

    def test_pack_form_pause_menu(self):
        info = "Component/ModelInfo/Adult.engine__component__ModelInfo.bgyml"
        menu, said = self.pack_form_menu()
        self.assertEqual(byml.loads(menu[info])["ModelProjectName"], "Npc_Mod", said)
        self.assertEqual(menu["Phive/Cloth.bgyml"], b"cloth")
        self.setUp_table_again()
        menu, said = self.pack_form_menu(own_pouch=True)
        self.assertEqual(byml.loads(menu[info])["ModelProjectName"], "Npc_Mod", said)
        self.assertEqual(menu["Phive/Cloth.bgyml"], b"the maker's cloth")

    def test_hash_same_on_every_pc(self):
        """The same folder copied elsewhere, built with other models beside it, in another order: the same hash."""
        a = self.model("pc1")
        b = shutil.copytree(a, os.path.join(self.dir, "pc2"))
        other = self.model("other", texes={"Mt_Body_SSOther_Alb": fake_tex(b"\x02")},
                           materials=[("Mt_Body", ["Mt_Body_SSOther_Alb"]), ("Mt_Hair", ["Mt_Hair_Game_Alb"])])
        h1 = self.skins([("SS", a)])[0][0][2]["sha256"]
        self.setUp_table_again()
        h2 = {e["id"]: e["sha256"] for _, _, e in self.skins([("Other", other), ("SS", b)])[0]}["SS"]
        self.assertEqual(h1, h2)
        # One changed byte in any file: another hash.
        self.put(b, "romfs/Tex/Mt_Body_SSOld_Alb.bntx.zs", self.plain(fake_tex(b"\x09")))
        self.setUp_table_again()
        self.assertNotEqual(self.skins([("SS", b)])[0][0][2]["sha256"], h1)

    def setUp_table_again(self):
        t = rstb.Rstb()
        for v in ("Child", "Adult"):
            t.set(f"Model/Player_{v}.Player_{v}.bfres", 300000)
            t.set(f"Actor/Player_{v}.engine__actor__ActorParam.bgyml", 8000)
        t.set("Tex/Mt_Body_Game_Alb.bntx", 1000)
        self.table = t

    def test_hash_rule(self):
        root = os.path.join(self.dir, "h")
        self.put(root, "Tex/b.bntx.zs", b"two")
        self.put(root, "Model/A.bfres.zs", b"one")
        files = ["Tex/b.bntx.zs", "Model/A.bfres.zs"]
        h = hashlib.sha256(b"coop-model/1\0")
        for rel, data in (("Model/A.bfres.zs", b"one"), ("Tex/b.bntx.zs", b"two")):
            h.update(rel.encode() + b"\0" + hashlib.sha256(data).digest())
        self.assertEqual(coop_models.folder_hash(root, files, build.read), h.hexdigest())

    # ---- the checks: a refused folder is left out alone, with a plain line ----

    def test_k1_layout_and_code(self):
        folder = self.model("k1a")
        self.put(folder, "romfs/Model/Extra.bfres.zs", self.plain(b"FRES"))
        self.left_out(folder, "not a model's file")
        folder = self.model("k1b")
        self.put(folder, "tools/run.dll", b"MZ")
        self.left_out(folder, "code or a script")
        folder = self.model("k1c")
        os.makedirs(os.path.join(folder, "exefs"))
        self.left_out(folder, "exefs")

    def test_k2_caps(self):
        with mock.patch.object(coop_models, "MAX_MODEL_RAW", 100):
            self.left_out(self.model("k2a"), "more than 100")
        with mock.patch.object(coop_models, "MAX_FILES", 2):
            self.left_out(self.model("k2b"), "more than 2 files")

    def test_k3_dictionary_and_size(self):
        folder = self.model("k3")
        samples = [(f"BNTX texture {i} " * 20).encode() for i in range(300)]
        unknown = zstandard.train_dictionary(2048, samples, dict_id=99)
        raw = zstandard.ZstdCompressor(dict_data=unknown, write_dict_id=True).compress(fake_tex())
        self.assertEqual(zs.frame_dict_id(raw), 99)
        self.put(folder, "romfs/Tex/Mt_Body_SSOld_Alb.bntx.zs", raw)
        self.left_out(folder, "dictionary the game does not have")
        folder = self.model("k3b")
        self.put(folder, "romfs/Tex/Mt_Body_SSOld_Alb.bntx.zs",
                 zstandard.ZstdCompressor(write_content_size=False).compressobj().compress(fake_tex())
                 + zstandard.ZstdCompressor(write_content_size=False).compressobj().flush())
        self.left_out(folder, "gives no size")

    def test_frame_content_size(self):
        for n in (0, 1, 255, 256, 300, 65791, 70000):
            raw = zstandard.ZstdCompressor(write_content_size=True).compress(bytes(n))
            self.assertEqual(coop_models.frame_content_size(raw), n)

    def test_k4_k5_model(self):
        self.left_out(self.model_named("k4", "Npc_Other"), "is named")
        self.left_out(self.model("k5a", bones=BONES[:3] + [("Toe_L", 1)] + BONES[4:]), "skeleton is not Link's")
        self.left_out(self.model("k5b", bones=[BONES[0], ("Spine", 0), ("Head", 0)] + BONES[3:]), "skeleton")
        self.left_out(self.model("k5c", matrix=(0, 9)), "skin index")
        self.left_out(self.model("k5d", shapes=SHAPES[:1]), "shapes")
        self.left_out(self.model("k5e", shapes=[("Body", 0, 9), ("Hair", 1, 1)]), "skin indices per vertex")
        self.left_out(self.model("k5f", materials=[("Mt_Skin", ["Mt_Body_SSOld_Alb"]), ("Mt_Hair", [])]),
                      "material names")
        folder = self.model("k4b")
        self.put(folder, "romfs/" + coop_models.player_model("Adult"), self.plain(b"FRES    broken"))
        self.left_out(folder, "not a model the game reads")

    def model_named(self, name, model_name):
        root = self.model(name)
        mats = [("Mt_Body", ["Mt_Body_SSOld_Alb"]), ("Mt_Hair", ["Mt_Hair_Game_Alb"])]
        self.put(root, "romfs/" + coop_models.player_model("Adult"), self.plain(fake_model(model_name, materials=mats)))
        return root

    def test_k6_no_vanilla_texture(self):
        folder = self.model("k6", texes={"Mt_Body_SSOld_Alb": fake_tex(), "Mt_Hair_Game_Alb": fake_tex(b"\x05")})
        self.left_out(folder, "the game has a texture of that name")
        self.assertFalse(os.path.exists(os.path.join(self.dir, "out", "romfs", "Tex", "Mt_Hair_Game_Alb.bntx.zs")))

    def test_k7_texture_refs(self):
        mats = [("Mt_Body", ["Mt_Body_SSOld_Alb", "Mt_Vest_OtherMod_Ac1_Alb"]), ("Mt_Hair", ["Mt_Hair_Game_Alb"])]
        self.left_out(self.model("k7", materials=mats), "1 textures are in neither the model nor the game")

    def test_k8_bntx(self):
        self.left_out(self.model("k8", texes={"Mt_Body_SSOld_Alb": b"PNG not a texture"}), "not a texture (BNTX)")

    def test_k9_two_models_one_texture_name(self):
        a = self.model("k9a")
        b = self.model("k9b", texes={"Mt_Body_SSOld_Alb": fake_tex(b"\x07")})
        made, said, _ = self.skins([("A", a), ("B", b)])
        self.assertEqual([e["id"] for _, _, e in made], ["A"])
        self.assertTrue(any("skin B: left out" in s and "also in skin A" in s for s in said), said)
        # The same bytes under one name: shared, both built.
        self.setUp_table_again()
        c = self.model("k9c")
        made, said, _ = self.skins([("A", a), ("C", c)])
        self.assertEqual([e["id"] for _, _, e in made], ["A", "C"], said)

    def test_refused_costs_only_itself(self):
        good = self.model("good")
        bad = self.model("bad", texes={"Mt_Body_SSOld_Alb": b"nope"})
        made, said, out = self.skins([("Bad", bad), ("Good", good)])
        self.assertEqual([e["id"] for _, _, e in made], ["Good"])
        self.assertFalse(os.path.exists(os.path.join(out, "Model", "CoopSkin_Bad_Adult.Player_Adult.bfres.zs")))
        self.assertIsNone(self.table.get("Model/CoopSkin_Bad_Adult.Player_Adult.bfres"))

    def test_link_is_refused(self):
        root = os.path.join(self.dir, "linky")
        self.model("linky")
        try:
            os.symlink(os.path.join(root, "romfs", "Tex"), os.path.join(root, "romfs", "Tex2"))
        except (OSError, NotImplementedError):
            self.skipTest("this system makes no symlinks")
        self.left_out(root, "is a link")

    def test_tunic_only_said_as_later(self):
        root = os.path.join(self.dir, "tunic")
        self.put(root, "romfs/Model/Armor_Adult_Zora.Armor_Adult_Zora.bfres.zs", self.plain(fake_model("Armor_Adult_Zora")))
        self.put(root, "romfs/Tex/Mt_Armor_SSKai_Alb.bntx.zs", self.plain(fake_tex()))
        self.left_out(root, "goes into the folder of the model it is made for")

    # ---- phase 3 (r2.3): a tunic made for the model, beside its body ----

    def game_tunic(self, item="Armor_Adult_Zora"):
        """The game's tunic: its pack (ActorParam, ModelInfo), its model (a cloth bone Link has not) and its texture."""
        ap = f"Actor/{item}.engine__actor__ActorParam.bgyml"
        info = f"Component/ModelInfo/{item}.engine__component__ModelInfo.bgyml"
        members = {ap: byml.dumps({"Components": {"ModelInfoRef": "?" + info}}),
                   info: byml.dumps({"FmdbName": item, "ModelProjectName": item})}
        self.put(self.romfs, f"Pack/Actor/{item}.pack.zs", self.dicts.compress(sarc.write(members), "pack.zsdic"))
        self.put(self.romfs, f"Model/{item}.{item}.bfres.zs", self.plain(fake_model(item, **TUNIC)))
        self.put(self.romfs, "Tex/Mt_Vest_Armor_Adult_Zora_Alb.bntx.zs", self.plain(fake_tex()))
        self.table.set(f"Model/{item}.{item}.bfres", 200000)
        self.table.set(ap, 3000)
        self.table.set(info, 900)
        self.table.set(f"Pack/Actor/{item}.pack", 20000)
        return members

    def tunic(self, root, item="Armor_Adult_Zora", texes=None, **kw):
        """A tunic in a model folder: its model naming its own texture (Mt_Vest_TagA_Alb) and the game's other one."""
        tunic = dict(TUNIC, **kw)
        self.put(root, f"romfs/Model/{item}.{item}.bfres.zs", self.plain(fake_model(item, pad=500, **tunic)))
        for tex, data in (texes if texes is not None else {"Mt_Vest_TagA_Alb": fake_tex(b"\x02")}).items():
            self.put(root, f"romfs/Tex/{tex}.bntx.zs", self.plain(data))

    def tunic_skins(self, folder, self_dir=None):
        said = []
        out_romfs = os.path.join(self.dir, "out", "romfs")
        rows = {"Armor_Adult_Zora": {"__RowId": "Armor_Adult_Zora", "ModelProjectName": "Armor_Adult_Zora"}}
        new_ai = []
        made = build.write_skins(self.romfs, out_romfs, self.dicts, self.table, [("SS", folder)], ai_rows=rows,
                                 new_ai=new_ai, log=said.append, self_dir=self_dir)
        return made, said, out_romfs, new_ai

    def test_tunic_builds(self):
        game = self.game_tunic()
        body_only = self.model("bodyonly")
        folder = self.model()
        self.tunic(folder)
        self_dir = os.path.join(self.dir, "out", "self")
        made, said, out, new_ai = self.tunic_skins(folder, self_dir)
        [(sk, _, entry)] = made
        self.assertEqual(entry["gear"], {"Armor_Adult_Zora": "Armor_Adult_Zora_Skin_SS"}, said)
        model = "Model/CoopSkin_SS_Armor_Adult_Zora.Armor_Adult_Zora.bfres.zs"
        self.assertIn(model, entry["files"])
        # The tunic under the skin's own project, byte for byte; the game's tunic path is never written.
        with open(os.path.join(folder, "romfs", "Model", "Armor_Adult_Zora.Armor_Adult_Zora.bfres.zs"), "rb") as f:
            mine = f.read()
        with open(os.path.join(out, *model.split("/")), "rb") as f:
            self.assertEqual(f.read(), mine)
        self.assertFalse(os.path.exists(os.path.join(out, "Model", "Armor_Adult_Zora.Armor_Adult_Zora.bfres.zs")))
        self.assertFalse(os.path.exists(os.path.join(out, "Pack", "Actor", "Armor_Adult_Zora.pack.zs")))
        # K10: the game's entry and what it grew, rounded up.
        grown = len(self.dicts.decompress(mine)) - len(fake_model("Armor_Adult_Zora", **TUNIC))
        self.assertEqual(self.table.get(model[:-3]), coop_models.round_up(200000 + grown))
        # The copy the puppet wears: the game's pack, its ActorParam under its own name, a ModelInfo naming the tunic.
        with open(os.path.join(out, "Pack", "Actor", "Armor_Adult_Zora_Skin_SS.pack.zs"), "rb") as f:
            copy = sarc.read(self.dicts.decompress(f.read()))
        ap = byml.loads(copy["Actor/Armor_Adult_Zora_Skin_SS.engine__actor__ActorParam.bgyml"])
        info = byml.loads(copy[ap["Components"]["ModelInfoRef"][1:]])
        self.assertEqual(info, {"FmdbName": "Armor_Adult_Zora", "ModelProjectName": "CoopSkin_SS_Armor_Adult_Zora"})
        self.assertEqual([r["__RowId"] for r in new_ai], ["Armor_Adult_Zora_Skin_SS", "Armor_Adult_Zora_Game"])
        self.assertEqual(new_ai[0]["ModelProjectName"], "CoopSkin_SS_Armor_Adult_Zora")
        # Your own Link's tunic: the game's pack naming the tunic, beside the pack (the kit puts it in for the wearer).
        self.assertEqual(entry["self_files"]["Pack/Actor/Armor_Adult_Zora.pack.zs"],
                         "coop_skin_self/SS/Armor_Adult_Zora.pack.zs")
        with open(os.path.join(self_dir, "SS", "Armor_Adult_Zora.pack.zs"), "rb") as f:
            own = sarc.read(self.dicts.decompress(f.read()))
        ap = byml.loads(own["Actor/Armor_Adult_Zora.engine__actor__ActorParam.bgyml"])
        self.assertEqual(ap["Components"]["ModelInfoRef"], "?" + coop_models.gear_info_path("SS", "Armor_Adult_Zora"))
        self.assertEqual(own["Component/ModelInfo/Armor_Adult_Zora.engine__component__ModelInfo.bgyml"],
                         game["Component/ModelInfo/Armor_Adult_Zora.engine__component__ModelInfo.bgyml"])
        self.assertIsNotNone(self.table.get(coop_models.gear_info_path("SS", "Armor_Adult_Zora")))
        # One folder, one hash: the tunic counts (a player with the body alone has another model).
        self.setUp_table_again()
        self.game_tunic()
        [(_, _, alone)] = self.skins([("SS", body_only)])[0]
        self.assertNotEqual(alone["sha256"], entry["sha256"])

    def test_tunic_refused(self):
        self.game_tunic()
        cases = [
            ({"bones": TUNIC["bones"] + [("Tail", 0)]}, None, "bone Tail is neither"),
            ({"materials": [("Mt_Vest", ["Mt_Vest_Other_Alb"])]}, None, "textures are in neither"),
            ({}, {"Mt_Vest_TagA_Alb": fake_tex(), "Mt_Vest_Armor_Adult_Zora_Alb": fake_tex()},
             "the game has a texture of that name"),
            ({"matrix": (0, 9)}, None, "a skin index names a bone"),
        ]
        for i, (kw, texes, words) in enumerate(cases):
            with self.subTest(words=words):
                folder = self.model(f"t{i}")
                self.tunic(folder, texes=texes, **kw)
                self.left_out(folder, words)
        folder = self.model("named")
        self.put(folder, "romfs/Model/Armor_Adult_Zora.Armor_Adult_Zora.bfres.zs",
                 self.plain(fake_model("Armor_Adult_Goron", **TUNIC)))
        self.put(folder, "romfs/Tex/Mt_Vest_TagA_Alb.bntx.zs", self.plain(fake_tex()))
        self.left_out(folder, "its model is named Armor_Adult_Goron")
        folder = self.model("unknown")
        self.tunic(folder, item="Armor_Adult_Kaiju")
        self.left_out(folder, "the game has no such tunic model")

    # ---- design-model-folder-weapons-0152 phase 1: swords and sheaths ----

    BLADE = {"bones": [("Root", -1), ("Skl_Root", 0)], "materials": [("Mt_Blade", ["Mt_Blade_Game_Alb"])],
             "shapes": [("Blade", 0, 1)], "matrix": (1,)}

    def game_piece(self, actor, model=None, sheath=None, clips=None, subs=(), variation=()):
        """The game's sword or sheath: its pack (ActorParam, ModelInfo, a sword's WeaponParam, a sheath's clips)."""
        project, fmdb = model or (actor, actor)
        paths = {k: f"Component/{d}/{actor}.{s}.bgyml" for k, d, s in (
            ("ModelInfoRef", "ModelInfo", "engine__component__ModelInfo"),
            ("WeaponRef", "WeaponParam", "game__component__WeaponParam"),
            ("AnimationRef", "AnimationParam", "engine__component__AnimationParam"))}
        info = {"FmdbName": fmdb, "ModelProjectName": project, "DebugModelScale": 1.0}
        if subs:
            info["SubModels"] = [{"FmdbName": f, "ModelProjectName": project} for f in subs]
        if variation:
            info["ModelVariationAnims"] = [{"Fmab": f"Work/Model/x/{f}_Color.fmab"} for f in variation]
        docs = {"ModelInfoRef": info, "AnimationRef": {"AnimationResources": [{"ModelProjectName": c} for c in clips]}
                if clips else {}}
        if sheath:
            docs["WeaponRef"] = {"$parent": "Work/x.gyml", "Range": 0.9,
                                 "SheathName": f"Work/Actor/{sheath}.engine__actor__ActorParam.gyml"}
        ap = f"Actor/{actor}.engine__actor__ActorParam.bgyml"
        members = {ap: byml.dumps({"Components": {k: "?" + paths[k] for k in docs}})}
        members.update({paths[k]: byml.dumps(d) for k, d in docs.items()})
        self.put(self.romfs, f"Pack/Actor/{actor}.pack.zs", self.dicts.compress(sarc.write(members), "pack.zsdic"))
        for f in (fmdb, *subs):
            self.put(self.romfs, f"Model/{project}.{f}.bfres.zs", self.plain(fake_model(f, **self.BLADE)))
            self.table.set(f"Model/{project}.{f}.bfres", 200000)
        for path in members:
            self.table.set(path, 6000)
        self.table.set(f"Pack/Actor/{actor}.pack", 20000)
        return members

    def game_swords(self):
        self.put(self.romfs, "Tex/Mt_Blade_Game_Alb.bntx.zs", self.plain(fake_tex()))
        big, broken = "Weapon_Sword_Biggoron", "Weapon_Sword_BrokenBiggoron"
        out = {"Weapon_Sword_Kokiri": self.game_piece("Weapon_Sword_Kokiri", sheath="Weapon_Sheath_Kokiri"),
               "Weapon_Sword_Giant": self.game_piece("Weapon_Sword_Giant", (big, big), "Weapon_Lsheath_059",
                                                     subs=(broken,), variation=(big, broken))}
        self.game_piece("Weapon_Sheath_Kokiri")
        self.game_piece("Weapon_Lsheath_059", ("Weapon_Sheath_Biggoron", "Weapon_Sheath_Biggoron"),
                        clips=["Weapon_Sheath_Biggoron_Animation"])
        return out

    def weapon(self, root, project, fmdb=None, name=None, raw=None, tex="Mt_Blade_SS_Alb", **kw):
        fmdb = fmdb or project
        piece = dict(self.BLADE, **{"materials": [("Mt_Blade", [tex])], **kw})
        self.put(root, f"romfs/Model/{project}.{fmdb}.bfres.zs",
                 raw if raw is not None else self.plain(fake_model(name or fmdb, pad=300, **piece)))
        self.put(root, f"romfs/Tex/{tex}.bntx.zs", self.plain(fake_tex(b"\x05")))

    def weapon_skins(self, *folders):
        said, ai, gai = [], [], []
        out = os.path.join(self.dir, "out")
        names = ("Weapon_Sword_Kokiri", "Weapon_Sword_Giant", "Weapon_Sheath_Kokiri", "Weapon_Lsheath_059",
                 "Weapon_Shield_Deku", "Weapon_Shield_Hylian")
        rows = {n: {"__RowId": n, "ActorName": n, "ModelProjectName": n, "FmdbName": n, "InstanceHeapSize": 100000}
                for n in names}
        rows["Weapon_Sword_Giant"]["ModelVariationFmabName"] = "Weapon_Sword_Biggoron_Color"
        gai_rows = {"Weapon_Sword_Kokiri": {"__RowId": "Weapon_Sword_Kokiri", "HoldAnimationType": "SmallSword"}}
        made = build.write_skins(self.romfs, os.path.join(out, "romfs"), self.dicts, self.table, list(folders),
                                 ai_rows=rows, gai_rows=gai_rows, new_ai=ai, new_gai=gai, log=said.append,
                                 self_dir=os.path.join(out, "self"), blade_copies=16)
        return made, said, out, {r["__RowId"]: r for r in ai}, {r["__RowId"]: r for r in gai}

    def pack(self, *path):
        with open(os.path.join(self.dir, "out", *path), "rb") as f:
            return sarc.read(self.dicts.decompress(f.read()))

    def params(self, members, actor):
        comps = byml.loads(members[f"Actor/{actor}.engine__actor__ActorParam.bgyml"])["Components"]
        return {k: byml.loads(members[v[1:]]) for k, v in comps.items()}

    def test_sword_and_sheath_build(self):
        game = self.game_swords()["Weapon_Sword_Kokiri"]
        folder = self.model()
        self.weapon(folder, "Weapon_Sword_Kokiri")
        self.weapon(folder, "Weapon_Sheath_Kokiri")
        with open(os.path.join(folder, "romfs", "Model", "Weapon_Sword_Kokiri.Weapon_Sword_Kokiri.bfres.zs"), "rb") as f:
            mine = f.read()
        made, said, out, ai, gai = self.weapon_skins(("SS", folder))
        [(_, _, entry)] = made
        copies = [f"Weapon_Sword_Kokiri_Skin_SS_W{k}" for k in (1, 2, 3, 4)]
        self.assertEqual(entry["gear"], {"Weapon_Sword_Kokiri": copies}, said)
        self.assertIn("skin SS: weapons Weapon_Sword_Kokiri (4 copies), Weapon_Sheath_Kokiri_Skin_SS", said)
        # Each copy: a model project of its own with the mod's bytes, the model's sheath, the sword's own rows.
        for k, actor in enumerate(copies, 1):
            got = self.params(self.pack("romfs", "Pack", "Actor", f"{actor}.pack.zs"), actor)
            project = f"CoopSkin_SS_Weapon_Sword_Kokiri_W{k}"
            self.assertEqual(got["ModelInfoRef"]["ModelProjectName"], project)
            self.assertEqual(got["WeaponRef"]["SheathName"],
                             "Work/Actor/Weapon_Sheath_Kokiri_Skin_SS.engine__actor__ActorParam.gyml")
            self.assertEqual(got["WeaponRef"]["Range"], byml.loads(
                game["Component/WeaponParam/Weapon_Sword_Kokiri.game__component__WeaponParam.bgyml"])["Range"])
            with open(os.path.join(out, "romfs", "Model", f"{project}.Weapon_Sword_Kokiri.bfres.zs"), "rb") as f:
                self.assertEqual(f.read(), mine)
            self.assertEqual(ai[actor]["ModelProjectName"], project)
            self.assertEqual(gai[actor]["HoldAnimationType"], "SmallSword")
        # Your own Link: the game's pack; the game's WeaponParam member stays as it is (the other copies share its path).
        self.assertEqual(entry["self_files"]["Pack/Actor/Weapon_Sword_Kokiri.pack.zs"],
                         "coop_skin_self/SS/Weapon_Sword_Kokiri.pack.zs")
        own = self.pack("self", "SS", "Weapon_Sword_Kokiri.pack.zs")
        got = self.params(own, "Weapon_Sword_Kokiri")
        self.assertEqual(got["ModelInfoRef"]["ModelProjectName"], "CoopSkin_SS_Weapon_Sword_Kokiri")
        self.assertIn("Weapon_Sheath_Kokiri_Skin_SS", got["WeaponRef"]["SheathName"])
        for path in game:
            if not path.startswith("Actor/"):
                self.assertEqual(own[path], game[path])
        # The sheath: an actor of its own; never a self file, nor the game's own names written.
        got = self.params(self.pack("romfs", "Pack", "Actor", "Weapon_Sheath_Kokiri_Skin_SS.pack.zs"),
                          "Weapon_Sheath_Kokiri_Skin_SS")
        self.assertEqual(got["ModelInfoRef"]["ModelProjectName"], "CoopSkin_SS_Weapon_Sheath_Kokiri")
        self.assertFalse([p for p in entry["self_files"] if "Sheath" in p])
        for rel in entry["files"]:
            self.assertFalse(os.path.exists(os.path.join(self.romfs, *rel.split("/"))), rel)
            self.assertIsNotNone(self.table.get(skin.strip_zs(rel)), rel)
        self.assertGreater(self.table.get(coop_models.weapon_info_path("SS", "Weapon_Sword_Kokiri")), 6000)
        self.assertNotIn("Weapon_Sword_Kokiri", ai)   # (no more shapes than the game's: its row stays)

    def test_game_gear(self):
        """Phase 3: each item a self file changes is kept as <item>_Game, the game's own, once for every model."""
        game = self.game_swords()["Weapon_Sword_Kokiri"]
        shield = self.game_shield()
        one, two = self.model("one"), self.model("two")
        self.weapon(one, "Weapon_Sword_Kokiri", shapes=[("Blade", 0, 1), ("Gem", 0, 1)])
        self.weapon(one, "Weapon_Shield_Hylian")
        self.weapon(two, "Weapon_Sword_Kokiri")
        made, said, out, ai, gai = self.weapon_skins(("AA", one), ("BB", two))
        self.assertEqual(len(made), 2, said)
        sword, hylian = "Weapon_Sword_Kokiri", "Weapon_Shield_Hylian"
        self.assertEqual([entry["game_gear"] for _, _, entry in made],
                         [{sword: sword + "_Game", hylian: hylian + "_Game"}, {sword: sword + "_Game"}])
        for item, members in ((sword, game), (hylian, shield)):
            name = item + "_Game"
            kept = self.pack("romfs", "Pack", "Actor", f"{name}.pack.zs")
            path = "Actor/{}.engine__actor__ActorParam.bgyml"
            self.assertEqual(kept[path.format(name)], members[path.format(item)])   # every param the game's own
            self.assertEqual({p: d for p, d in kept.items() if p != path.format(name)},
                             {p: d for p, d in members.items() if p != path.format(item)})
            self.assertEqual((ai[name]["ActorName"], ai[name]["ModelProjectName"]), (name, item))
            self.assertEqual(int(ai[name]["InstanceHeapSize"]), 100000)   # (not the bigger one of the model's piece)
            self.assertIsNotNone(self.table.get(f"Pack/Actor/{name}.pack"))
            self.assertGreaterEqual(self.table.get(path.format(name)), 6000)
        self.assertEqual(gai[sword + "_Game"]["HoldAnimationType"], "SmallSword")
        self.assertEqual(len([line for line in said if "the game's own pieces" in line]), 1)

    def test_sheath_alone_and_clips(self):
        """A sheath without its sword: the game's sword names it. One with clips keeps the game's model project."""
        self.game_swords()
        folder = self.model()
        self.weapon(folder, "Weapon_Sheath_Biggoron")
        made, said, out, ai, _ = self.weapon_skins(("Left", self.dir + "/none"), ("SS", folder))
        [(_, _, entry)] = made
        self.assertEqual(list(entry["gear"]), ["Weapon_Sword_Giant"], said)
        got = self.params(self.pack("romfs", "Pack", "Actor", "Weapon_Lsheath_059_Skin_SS.pack.zs"),
                          "Weapon_Lsheath_059_Skin_SS")
        self.assertEqual((got["ModelInfoRef"]["ModelProjectName"], got["ModelInfoRef"]["FmdbName"]),
                         ("Weapon_Sheath_Biggoron", "S2_pon_Sheath_Biggoron"))
        self.assertEqual(ai["Weapon_Lsheath_059_Skin_SS"]["FmdbName"], "S2_pon_Sheath_Biggoron")
        with open(os.path.join(out, "romfs", "Model", "Weapon_Sheath_Biggoron.S2_pon_Sheath_Biggoron.bfres.zs"), "rb") as f:
            self.assertEqual(coop_models.bfres.Bfres(self.dicts.decompress(f.read())).model.name,
                             "S2_pon_Sheath_Biggoron")
        # The copy's sword is the game's, in a project of its own; your own keeps the game's model and its ModelInfo.
        got = self.params(self.pack("romfs", "Pack", "Actor", "Weapon_Sword_Giant_Skin_SS_W1.pack.zs"),
                          "Weapon_Sword_Giant_Skin_SS_W1")
        self.assertEqual(got["ModelInfoRef"]["ModelProjectName"], "CoopSkin_SS_Weapon_Sword_Giant_W1")
        self.assertEqual(len(got["ModelInfoRef"]["ModelVariationAnims"]), 2)
        own = self.params(self.pack("self", "SS", "Weapon_Sword_Giant.pack.zs"), "Weapon_Sword_Giant")
        self.assertEqual(own["ModelInfoRef"]["ModelProjectName"], "Weapon_Sword_Biggoron")
        self.assertIn("Weapon_Lsheath_059_Skin_SS", own["WeaponRef"]["SheathName"])

    def test_sub_model_and_heap(self):
        """The Biggoron model alone on the Giant's Knife: its broken sub model stays the game's; the clip that puts the
        game's textures on the brought model goes; more shapes, a bigger heap (the item's own row too)."""
        self.game_swords()
        folder = self.model()
        self.weapon(folder, "Weapon_Sword_Biggoron", shapes=[("Blade", 0, 1), ("Hilt", 0, 1)])
        made, said, _, ai, _ = self.weapon_skins(("SS", folder))
        self.assertEqual(list(made[0][2]["gear"]), ["Weapon_Sword_Giant"], said)
        big, broken = "Weapon_Sword_Biggoron", "Weapon_Sword_BrokenBiggoron"
        for path, actor, sub in ((("self", "SS"), "Weapon_Sword_Giant", big),
                                 (("romfs", "Pack", "Actor"), "Weapon_Sword_Giant_Skin_SS_W2",
                                  "CoopSkin_SS_Weapon_Sword_Giant_W2")):
            got = self.params(self.pack(*path, f"{actor}.pack.zs"), actor)["ModelInfoRef"]
            self.assertTrue(got["ModelProjectName"].startswith("CoopSkin_SS_Weapon_Sword_Giant"))
            self.assertEqual(got["SubModels"], [{"FmdbName": broken, "ModelProjectName": sub}])
            self.assertEqual(got["ModelVariationAnims"], [{"Fmab": f"Work/Model/x/{broken}_Color.fmab"}])
            self.assertEqual(int(ai[actor]["InstanceHeapSize"]), 100000 + coop_models.SHAPE_HEAP)
        self.assertNotIn("ModelVariationFmabName", ai["Weapon_Sword_Giant_Skin_SS_W2"])

    def game_shield(self, name="Weapon_Shield_Hylian", clips=True):
        self.put(self.romfs, "Tex/Mt_Blade_Game_Alb.bntx.zs", self.plain(fake_tex()))
        return self.game_piece(name, clips=[f"{name}_Animation"] if clips else None)

    def test_shield_build(self):
        """A shield keeps the game's model project (its clips are bound to it) under a FmdbName of the model's own: one
        copy for the puppets, a self file for its wearer; the game's own files are not written."""
        game = self.game_shield()
        folder = self.model()
        self.weapon(folder, "Weapon_Shield_Hylian", shapes=[("Face", 0, 1), ("Rim", 0, 1)])
        made, said, out, ai, _ = self.weapon_skins(("Left", self.dir + "/none"), ("SS", folder))
        [(_, _, entry)] = made
        item, fmdb = "Weapon_Shield_Hylian", "S2_pon_Shield_Hylian"
        actor = item + "_Skin_SS"
        self.assertEqual(entry["gear"], {item: actor}, said)
        self.assertIn(f"skin SS: weapons {actor}", said)
        copy, own = self.pack("romfs", "Pack", "Actor", f"{actor}.pack.zs"), self.pack("self", "SS", f"{item}.pack.zs")
        for members, name in ((copy, actor), (own, item)):
            got = self.params(members, name)
            self.assertEqual((got["ModelInfoRef"]["ModelProjectName"], got["ModelInfoRef"]["FmdbName"]), (item, fmdb))
            self.assertEqual(got["AnimationRef"]["AnimationResources"], [{"ModelProjectName": f"{item}_Animation"}])
            for path in game:   # (the game keeps a param by its path: the shared ones stay the game's)
                if not path.startswith("Actor/"):
                    self.assertEqual(members[path], game[path])
        self.assertEqual((ai[actor]["ModelProjectName"], ai[actor]["FmdbName"]), (item, fmdb))
        self.assertEqual({p: f for p, f in entry["self_files"].items() if "Weapon" in p},
                         {f"Pack/Actor/{item}.pack.zs": f"coop_skin_self/SS/{item}.pack.zs"})
        with open(os.path.join(out, "romfs", "Model", f"{item}.{fmdb}.bfres.zs"), "rb") as f:
            mine = self.dicts.decompress(f.read())
        with open(os.path.join(folder, "romfs", "Model", f"{item}.{item}.bfres.zs"), "rb") as f:
            theirs = self.dicts.decompress(f.read())
        self.assertEqual(coop_models.bfres.Bfres(mine).model.name, fmdb)
        self.assertEqual(mine, theirs.replace(item.encode(), fmdb.encode()))   # (its name only)
        self.assertFalse(os.path.exists(os.path.join(out, "romfs", "Model", f"{item}.{item}.bfres.zs")))
        for rel in entry["files"]:
            self.assertIsNotNone(self.table.get(skin.strip_zs(rel)), rel)
        # The self file's ActorParam grew (a longer ModelInfo path): so did its entry. More shapes: a bigger heap.
        ap = f"Actor/{item}.engine__actor__ActorParam.bgyml"
        self.assertGreater(len(own[ap]), len(game[ap]))
        self.assertGreater(self.table.get(ap), 6000)
        self.assertIsNotNone(self.table.get(coop_models.gear_info_path("SS", item)))
        self.assertGreaterEqual(int(ai[item]["InstanceHeapSize"]), 100000 + coop_models.SHAPE_HEAP)

    def test_shield_two_models_and_sword(self):
        """Two models' shields: a FmdbName each. A shield beside a sword: both are the model's gear."""
        self.game_swords()
        self.game_shield()
        folders = []
        for tag in ("AA", "BB"):
            body = f"Mt_Body_{tag}_Alb"
            folders.append(self.model(tag, materials=[("Mt_Body", [body]), ("Mt_Hair", ["Mt_Hair_Game_Alb"])], texes={body: fake_tex()}))
            self.weapon(folders[-1], "Weapon_Shield_Hylian", tex=f"Mt_Blade_{tag}_Alb")
        self.weapon(folders[1], "Weapon_Sword_Kokiri", tex="Mt_Blade_BB_Alb")
        made, said, _, ai, _ = self.weapon_skins(("A", folders[0]), ("B", folders[1]))
        self.assertEqual(len(made), 2, said)
        self.assertEqual(ai["Weapon_Shield_Hylian_Skin_A"]["FmdbName"], "S1_pon_Shield_Hylian")
        self.assertEqual(ai["Weapon_Shield_Hylian_Skin_B"]["FmdbName"], "S2_pon_Shield_Hylian")
        gear = made[1][2]["gear"]
        self.assertEqual(gear["Weapon_Shield_Hylian"], "Weapon_Shield_Hylian_Skin_B")
        self.assertEqual(len(gear["Weapon_Sword_Kokiri"]), coop_models.SWORD_COPIES)

    def test_shield_left_out_alone(self):
        """A game pack without clips of its project, or shields switched off: the game's shield, the body stays."""
        self.game_shield(clips=False)
        folder = self.model()
        self.weapon(folder, "Weapon_Shield_Hylian")
        made, said, _, _, _ = self.weapon_skins(("SS", folder))
        self.assertNotIn("Weapon_Shield_Hylian", made[0][2]["gear"])
        self.assertTrue([s for s in said if "pack is not one this piece fits" in s], said)
        table = {"files": {"Model/Weapon_Shield_Hylian.Weapon_Shield_Hylian.bfres.zs": ("shield", "x", "y")}}
        coop_models.SHIELDS = False
        try:
            self.assertIn("the game's shield stays", coop_models.weapon_file(next(iter(table["files"])), table))
        finally:
            coop_models.SHIELDS = True

    def test_weapon_files_left_out_or_refused(self):
        self.game_swords()
        self.game_shield()
        cases = [
            (("Weapon_Sword_Master_Dark",), {}, "an enemy's, not Link's"),
            (("Weapon_Sword_Master", "Land_HrlCity_MasterSword"), {}, "pedestal"),
            (("Weapon_Hammer",), {}, "only swords, shields and sheaths so far"),
            (("Weapon_Shield_Hylian_Dark",), {}, "an enemy's, not Link's"),
            (("Weapon_Shield_Hylian",), {"bones": [("Root", -1), ("Blade", 0)]}, "its bones are not the game's shield's"),
            (("Weapon_Shield_Hylian",), {"name": "Weapon_Shield_Deku"}, "its model is named Weapon_Shield_Deku"),
            (("Weapon_Sword_Kokiri",), {"bones": [("Root", -1), ("Blade", 0)]}, "its bones are not the game's sword's"),
            (("Weapon_Sword_Kokiri",), {"bones": [("Root", -1)], "matrix": (0,)}, "its bones are not the game's sword's"),
            (("Weapon_Sword_Kokiri",), {"matrix": (7,)}, "a skin index names a bone"),
            (("Weapon_Sword_Kokiri",), {"materials": [("Mt_Blade", ["Mt_Blade_No_Alb"])]}, "textures are in neither"),
            (("Weapon_Sword_Kokiri",), {"name": "Weapon_Sword_Master"}, "its model is named Weapon_Sword_Master"),
            (("Weapon_Sword_Kokiri",), {"raw": b"nothing packed"}, "Weapon_Sword_Kokiri"),
        ]
        for i, (file, kw, words) in enumerate(cases):
            with self.subTest(words=words):
                folder = self.model(f"w{i}")
                self.weapon(folder, *file, **kw)
                self.left_out(folder, words)
        root = os.path.join(self.dir, "alone")
        self.weapon(root, "Weapon_Sword_Kokiri")
        self.left_out(root, "goes into the folder of the model it is made for")
        # (last: a built model's textures are the pack's from then on)
        folder = self.model()
        self.weapon(folder, "Weapon_Sword_Kokiri")
        self.weapon(folder, "Weapon_Sword_Biggoron", "Weapon_Sword_Biggoron_fracture")
        self.weapon(folder, "Weapon_Shield_Hylian")
        made, said, _, _, _ = self.weapon_skins(("SS", folder))
        self.assertEqual(list(made[0][2]["gear"]), ["Weapon_Sword_Kokiri", "Weapon_Shield_Hylian"], said)
        self.assertEqual(len([s for s in said if "_fracture" in s and "broken pieces stay the game's" in s]), 1, said)

    def test_heaps_from_bones(self):
        row = {"InstanceHeapSize": 100000, "PreActorRenderInfoHeapSize": 30000, "Other": 5}
        self.assertEqual(build.skin_heaps(dict(row), 327, 327), {})
        self.assertEqual(build.skin_heaps(dict(row), 200, 327), {})
        grown = dict(row)
        got = build.skin_heaps(grown, 654, 327)
        self.assertEqual(got, {"InstanceHeapSize": 200704, "PreActorRenderInfoHeapSize": 61440})
        self.assertEqual(int(grown["InstanceHeapSize"]), 200704)
        self.assertEqual(grown["Other"], 5)

    def test_native_copy_names(self):
        from puppet_pack import native_copy
        self.assertEqual(native_copy.native_name("Adult", skin="SS"), "CoopNative_Adult_Skin_SS")
        self.assertEqual(native_copy.native_name("Child", skin="SS", pvp=True), "CoopNative_Child_Skin_SS_Pvp")
        row = native_copy.native_info_row({"__RowId": "Player_Adult", "ActorName": "x", "InstanceHeapSize": 9}, "Adult",
                                          project="CoopSkin_SS_Adult", skin="SS")
        self.assertEqual(row["__RowId"], "CoopNative_Adult_Skin_SS")
        self.assertEqual(row["ModelProjectName"], "CoopSkin_SS_Adult")
        self.assertEqual(row["InstanceHeapSize"], 9)   # (Link's skeleton: the player's heaps)

    def test_meta(self):
        self.assertEqual(coop_models.read_meta(self.model())["id"], "SSLink")
        self.assertEqual(coop_models.read_meta(self.dir), {})


if __name__ == "__main__":
    unittest.main()
