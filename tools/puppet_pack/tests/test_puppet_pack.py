"""Tests for the puppet pack builder. Synthetic data only: no game files.

    python tools/puppet_pack/tests/test_puppet_pack.py
"""
import contextlib
import hashlib
import inspect
import io
import json
import os
import random
import shutil
import struct
import sys
import tempfile
import unittest
import zlib
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import voices  # noqa: E402
from puppet_pack import asb_carry, boss_doors, build, byml, dumpcheck, dungeon_rooms, map_captures, nup, place_rooms, rstb, sarc, skin, zs  # noqa: E402

# The co-op HUD's tests run with these (CI runs this file).
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_hud import *  # noqa: E402,F401,F403
from test_self_tunic import *  # noqa: E402,F401,F403
from test_merge_tables import *  # noqa: E402,F401,F403
from test_eye_switches import *  # noqa: E402,F401,F403
from test_room_graph import *  # noqa: E402,F401,F403
from test_shared_anchors import *  # noqa: E402,F401,F403
from test_look_metal import *  # noqa: E402,F401,F403
from test_look_cap import *  # noqa: E402,F401,F403
from test_coop_models import *  # noqa: E402,F401,F403

try:
    import zstandard
except ImportError:  # pragma: no cover
    zstandard = None


def sample_doc():
    return {
        "Str": "hello",
        "Int": -5,
        "Float": 1.5,
        "Bool": True,
        "Null": None,
        "UInt": byml.UInt(4000000000),
        "Int64": byml.Int64(-(1 << 40)),
        "UInt64": byml.UInt64(1 << 63),
        "Double": byml.Double(0.1),
        "Binary": byml.Binary(b"\x01\x02\x03"),
        "Array": [1, "two", [3.0], {"k": "v"}],
        "Shared": [{"same": 1}, {"same": 1}],
        "Empty": {},
        "EmptyArray": [],
        "Hash": byml.Hash32({7: "seven", 3: 3}),
        "Remap": byml.Hash32Remap({9: ("nine", 1)}),
        "Unicode": "é✓",
    }



def murmur3(text, seed=0):
    """MurmurHash3 x86 32-bit, the hash of the game's enum names in its parameter files."""
    data = text.encode()
    h, c1, c2, m = seed, 0xCC9E2D51, 0x1B873593, 0xFFFFFFFF
    n = len(data) // 4
    for i in range(n):
        k = int.from_bytes(data[4 * i:4 * i + 4], "little")
        k = (k * c1) & m
        k = ((k << 15) | (k >> 17)) & m
        h ^= (k * c2) & m
        h = ((h << 13) | (h >> 19)) & m
        h = (h * 5 + 0xE6546B64) & m
    tail = data[4 * n:]
    if tail:
        k = int.from_bytes(tail, "little")
        k = (k * c1) & m
        k = ((k << 15) | (k >> 17)) & m
        h ^= (k * c2) & m
    h ^= len(data)
    h ^= h >> 16
    h = (h * 0x85EBCA6B) & m
    h ^= h >> 13
    h = (h * 0xC2B2AE35) & m
    return h ^ (h >> 16)

def with_body(members):
    """fake_player_pack's members with a player body shaped like the game's (docs/native-puppets.md): a
    physics param, a ControllerSet with a $parent, a character controller, shapes, a ragdoll, sensors."""
    ph, cs, cc = "Component/Physics/", "Phive/ControllerSetParam/", "Phive/CharacterControllerParam/"
    out = dict(members)
    out[ph + "P.engine__component__PhysicsParam.bgyml"] = byml.dumps(
        {"ControllerSetPath": "Work/Phive/ControllerSetParam/PC.phive__ControllerSetParam.gyml"})
    out[cs + "PBase.phive__ControllerSetParam.bgyml"] = byml.dumps({
        "InitializerName": "Character",
        "ShapeNamePathAry": [{"FilePath": "Work/Phive/ShapeParam/P.phive__ShapeParam.gyml", "Name": "Player_cct"}],
        "MatterRigidBodyNamePathAry": [{"FilePath": "Work/Phive/CharacterMatterRigidBodyParam/P.phive__"
                                        "CharacterMatterRigidBodyParam.gyml", "Name": "MainMatterRigidBody"}],
        "CColEntityNamePathAry": [{"FilePath": "Work/Phive/ContactCollectionEntityParam/Block.phive__"
                                   "ContactCollectionEntityParam.gyml", "Name": "Contact_0_cct"},
                                  {"FilePath": "Work/Phive/ContactCollectionEntityParam/Ragdoll.phive__"
                                   "ContactCollectionEntityParam.gyml", "Name": "RagdollBody"}],
        "ControllerSensorNamePathAry": [{"FilePath": "Work/Phive/RigidBodyControllerSensorParam/Tgt.phive__"
                                         "RigidBodyControllerSensorParam.gyml", "Name": "Tgt"}],
        "RagdollStructure": [{"FilePath": "Work/Phive/Ragdoll/Structure/P.phive__RagdollStructureParam.gyml",
                              "Name": "Default"}],
        "PathCharacterController": "Work/Phive/CharacterControllerParam/PBase.phive__CharacterControllerParam.gyml",
        "Cloth": [{"FilePath": "", "Name": "Default"}],
        "ClothList": [{"Name": "Default", "Path": "Work/Phive/Cloth/Player_Child.phcl"}],
    })
    out[cs + "PC.phive__ControllerSetParam.bgyml"] = byml.dumps({
        "$parent": "Work/Phive/ControllerSetParam/PBase.phive__ControllerSetParam.gyml",
        "PathCharacterController": "Work/Phive/CharacterControllerParam/PC.phive__CharacterControllerParam.gyml"})
    out[cc + "PBase.phive__CharacterControllerParam.bgyml"] = byml.dumps(
        {"GravityScale": 1.0, "UserContactCollectionName": "Contact_0_cct"})
    out[cc + "PC.phive__CharacterControllerParam.bgyml"] = byml.dumps(
        {"$parent": "Work/Phive/CharacterControllerParam/PBase.phive__CharacterControllerParam.gyml",
         "UpdateComponentParam": {"Rotate": 1}})
    for path in ("Phive/ShapeParam/P.phive__ShapeParam.bgyml",
                 "Phive/CharacterMatterRigidBodyParam/P.phive__CharacterMatterRigidBodyParam.bgyml",
                 "Phive/ContactCollectionEntityParam/Block.phive__ContactCollectionEntityParam.bgyml",
                 "Phive/ContactCollectionEntityParam/Ragdoll.phive__ContactCollectionEntityParam.bgyml",
                 "Phive/RigidBodyControllerSensorParam/Tgt.phive__RigidBodyControllerSensorParam.bgyml",
                 "Phive/Ragdoll/Structure/P.phive__RagdollStructureParam.bgyml"):
        out[path] = byml.dumps({"X": 1})
    out["Phive/CharacterMatterRigidBodyParam/P.phive__CharacterMatterRigidBodyParam.bgyml"] = byml.dumps(
        {"LayerEntity": "Player", "Mass": 10.0, "MassForWater": 195.0, "WaterEffectiveHeight": 0.5,
         "Shapes": [{"HeightStep": -1.0, "ShapeName": "Player_cct"}]})
    return out


class BymlTest(unittest.TestCase):
    def test_round_trip_keeps_types(self):
        doc = sample_doc()
        out = byml.loads(byml.dumps(doc))
        self.assertEqual(out, doc)
        self.assertIsInstance(out["UInt"], byml.UInt)
        self.assertIsInstance(out["Int"], int)
        self.assertIsInstance(out["Bool"], bool)
        self.assertIsInstance(out["Hash"], byml.Hash32)

    def test_written_twice_is_identical(self):
        b = byml.dumps(sample_doc())
        self.assertEqual(byml.dumps(byml.loads(b)), b)

    def test_header_and_sorted_tables(self):
        b = byml.dumps({"b": "y", "a": "x", "B": "z"})
        self.assertEqual(b[:2], b"YB")
        self.assertEqual(struct.unpack_from("<H", b, 2)[0], 7)
        keys_off = struct.unpack_from("<I", b, 4)[0]
        n = int.from_bytes(b[keys_off + 1:keys_off + 4], "little")
        offs = struct.unpack_from(f"<{n + 1}I", b, keys_off + 4)
        keys = [b[keys_off + offs[i]:b.index(b"\0", keys_off + offs[i])] for i in range(n)]
        self.assertEqual(keys, sorted(keys))

    def test_equal_values_shared(self):
        one = byml.dumps({"a": [{"x": 1, "y": 2}]})
        two = byml.dumps({"a": [{"x": 1, "y": 2}], "b": [{"x": 1, "y": 2}]})
        # The second list is not written again, only one more dict entry and one key.
        self.assertLess(len(two) - len(one), 24)
        self.assertEqual(byml.loads(two)["b"], [{"x": 1, "y": 2}])

    def test_int_float_bool_not_merged(self):
        doc = {"a": [1], "b": [1.0], "c": [True]}
        out = byml.loads(byml.dumps(doc))
        self.assertIsInstance(out["a"][0], int)
        self.assertNotIsInstance(out["a"][0], bool)
        self.assertIsInstance(out["b"][0], float)
        self.assertIs(out["c"][0], True)

    def test_rejects_bad_magic(self):
        with self.assertRaises(byml.BymlError):
            byml.loads(b"XY\x00\x07" + b"\0" * 12)

    def test_reads_big_endian(self):
        # "BY": big-endian, as GameData/GameDataList (boss_beaten reads it). Root: an array of one int, -2.
        data = b"BY\x00\x07" + struct.pack(">III", 0, 0, 0x10) + bytes([0xC0, 0, 0, 1, 0xD1, 0, 0, 0])
        data += struct.pack(">i", -2)
        self.assertEqual(byml.loads(data), [-2])


class SarcTest(unittest.TestCase):
    def test_round_trip(self):
        files = {"Actor/A.bgyml": b"abc", "Component/B.bgyml": b"\x00" * 33, "x": b""}
        data = sarc.write(files)
        self.assertEqual(sarc.read(data), files)
        self.assertEqual(sarc.write(sarc.read(data)), data)

    def test_sorted_by_hash_and_aligned(self):
        files = {f"f{i}": bytes([i]) * (i + 1) for i in range(20)}
        data = sarc.write(files)
        cnt = struct.unpack_from("<H", data, 0x14 + 6)[0]
        hashes = [struct.unpack_from("<I", data, 0x20 + 16 * i)[0] for i in range(cnt)]
        self.assertEqual(hashes, sorted(hashes))
        data_off = struct.unpack_from("<I", data, 0x0C)[0]
        for i in range(cnt):
            b = struct.unpack_from("<I", data, 0x20 + 16 * i + 8)[0]
            self.assertEqual((data_off + b) % 8, 0)

    def test_name_hash(self):
        self.assertEqual(sarc.name_hash(""), 0)
        self.assertEqual(sarc.name_hash("a"), 0x61)
        self.assertEqual(sarc.name_hash("ab"), (0x61 * 0x65 + 0x62) & 0xFFFFFFFF)


class RstbTest(unittest.TestCase):
    def test_round_trip_and_add(self):
        t = rstb.Rstb(by_crc={rstb.Rstb.crc("a/b.pack"): 100}, by_name={"c/d.bgyml": 7})
        data = t.dumps()
        self.assertEqual(data[:6], b"RESTBL")
        u = rstb.Rstb.loads(data)
        self.assertEqual(u.get("a/b.pack"), 100)
        self.assertEqual(u.get("c/d.bgyml"), 7)
        u.add_new("new/file.pack", 55)
        self.assertEqual(rstb.Rstb.loads(u.dumps()).get("new/file.pack"), 55)

    def test_collision_goes_to_names(self):
        t = rstb.Rstb()
        t.by_crc[rstb.Rstb.crc("mine.pack")] = 1  # pretend a game file has this crc
        t.add_new("mine.pack", 2)
        self.assertEqual(t.by_name["mine.pack"], 2)
        self.assertEqual(t.get("mine.pack"), 2)

    def test_truncated(self):
        data = rstb.Rstb(by_crc={1: 2}).dumps()
        with self.assertRaises(rstb.RstbError):
            rstb.Rstb.loads(data[:-1])


def fake_asb(strings=("Root", "Eaten", "Eaten_F", "Eaten_B", "Wait"), refs=("Eaten_F", "Eaten_B"), version=0x41B):
    """An AS root shaped as the game's (asb_carry): header, a body whose u32 fields name pool strings (each of
    `refs` once, plus a command name), then the string pool as the last section (offset word 14, size word 23)."""
    pool = b""
    offs = {}
    for name in strings:
        offs[name] = len(pool)
        pool += name.encode() + b"\0"
    body = bytearray(0x40)
    struct.pack_into("<I", body, 0x00, offs["Eaten"])
    for i, r in enumerate(refs):
        struct.pack_into("<I", body, 0x10 + 4 * i, offs[r])
    head = bytearray(0x80)
    head[:4] = b"ASB "
    struct.pack_into("<I", head, 4, version)
    struct.pack_into("<I", head, asb_carry.POOL_AT, 0x80 + len(body))
    struct.pack_into("<I", head, asb_carry.POOL_SIZE_AT, len(pool))
    return bytes(head + body + pool)


def fake_fres(model="Npc_Zora_ZU_Ruto_Child", file_name="Npc_Zora_ZU_Ruto_Child.Npc_Zora_ZU_Ruto_Child", models=1,
              name_refs=2):
    """A model file shaped as the game's (asb_carry.retarget_skeleton, read from Ruto's and the Skeleton files): header
    (file name +0x20, models +0x28, their dictionary +0x30, u16 model count +0xDC), one FMDL at 0xF0 (name +0x08,
    counts +0x68), a one-key dictionary at 0x198, then the strings ("_STR", u16 length + characters + NUL)."""
    raw = bytearray(0x300)
    raw[:8] = b"FRES    "
    struct.pack_into("<I", raw, 8, 0x000A0400)
    pool = 0x200
    raw[pool:pool + 4] = b"_STR"
    at = pool + 0x10
    names = {}
    for text in ("", model, file_name):
        names[text] = at
        struct.pack_into("<H", raw, at, len(text))
        raw[at + 2:at + 2 + len(text)] = text.encode()
        at += (2 + len(text) + 1 + 1) & ~1
    struct.pack_into("<QQQ", raw, 0x20, names[file_name], 0xF0, 0x198)
    struct.pack_into("<H", raw, 0xDC, models)
    raw[0xF0:0xF4] = b"FMDL"
    struct.pack_into("<Q", raw, 0xF8, names[model])
    struct.pack_into("<HHHH", raw, 0xF0 + 0x68, 8, 8, 8, 1)
    struct.pack_into("<iiIHHQIHHQ", raw, 0x198, 0, 1, 0xFFFFFFFF, 1, 0, names[""], 2, 0, 1, names[model])
    if name_refs > 2:
        struct.pack_into("<Q", raw, 0x1C8, names[model])
    return bytes(raw)


def fake_player_pack(variant):
    """A made-up player pack shaped like the game's: a child ActorParam with a $parent."""
    base = {
        "Components": {
            "ASRef": "?AS/Player_Adult.root.asb",
            "ASInfoRef": "?Component/ASInfo/P.engine__component__ASInfo.bgyml",
            "ModelInfoRef": "?Component/ModelInfo/P.engine__component__ModelInfo.bgyml",
            "AnimationRef": "?Component/AnimationParam/P.engine__component__AnimationParam.bgyml",
            "ActorNameRef": "?ActorSystem/ActorName/Player.engine__actor__ActorName.bgyml",
            "PhysicsRef": "?Component/Physics/P.engine__component__PhysicsParam.bgyml",
            "LODRef": "?Component/LODParam/Shared.engine__component__LODParam.bgyml",
            "BlackboardRef": "?Component/Blackboard/BlackboardInfo/P.engine__component__BlackboardInfo.bgyml",
            "ELinkRef": "?Component/ELink/Player.engine__component__ELinkParam.bgyml",
            "SLinkRef": "?Component/SLink/Player.engine__component__SLinkParam.bgyml",
            "SoundFootStepRef": "?Component/SoundFootStepParam/Player.game__component__SoundFootStepParam.bgyml",
            "XLinkRef": "?Component/XLink/Player.engine__component__XLinkParam.bgyml",
            "AffiliationRef": "?Component/AffiliationParam/Player.game__component__AffiliationParam.bgyml",
            "PerceptionEmitterRef": "?Component/PerceptionEmitterParam/Player.game__component__PerceptionEmitterParam.bgyml",
        }
    }
    child = {
        "$parent": "Work/Actor/Player_Base.engine__actor__ActorParam.gyml",
        "Components": {
            "ModelInfoRef": f"?Component/ModelInfo/{variant}.engine__component__ModelInfo.bgyml",
            "EquipmentUserRef": f"?Component/EquipmentUserParam/{variant}.game__component__EquipmentUserParam.bgyml",
            "SLinkRef": f"?Component/SLink/Player_{variant}.engine__component__SLinkParam.bgyml",
            "SoundFootStepRef": f"?Component/SoundFootStepParam/Player_{variant}.game__component__SoundFootStepParam.bgyml",
        },
    }
    fs = "Component/SoundFootStepParam/"
    eu = "Component/EquipmentUserParam/"
    bb = "Component/Blackboard/BlackboardParamTable/"

    def key(k, inst=True):
        return {"BBKey": k, "InitValConverted": "", "IsInstanceParam": inst, "StringParamType": "String256"}
    asinfo_parent = {"NumSlots": 4}
    files = {
        "Actor/Player_Base.engine__actor__ActorParam.bgyml": byml.dumps(base),
        f"Actor/Player_{variant}.engine__actor__ActorParam.bgyml": byml.dumps(child),
        "Component/ASInfo/P.engine__component__ASInfo.bgyml": byml.dumps(
            {"$parent": "Work/Component/ASInfo/Base.engine__component__ASInfo.gyml", "X": 1}),
        "Component/ASInfo/Base.engine__component__ASInfo.bgyml": byml.dumps(asinfo_parent),
        "Component/ModelInfo/P.engine__component__ModelInfo.bgyml": byml.dumps({"FmdbName": "P"}),
        f"Component/ModelInfo/{variant}.engine__component__ModelInfo.bgyml": byml.dumps({"FmdbName": variant}),
        "Component/AnimationParam/P.engine__component__AnimationParam.bgyml": byml.dumps({"A": []}),
        # Shaped like the game's (Player_Child: its ControllerSet holds his body and his cloth, row 313).
        "Component/Physics/P.engine__component__PhysicsParam.bgyml": byml.dumps(
            {"ControllerSetPath": "Work/Phive/ControllerSetParam/PC.phive__ControllerSetParam.gyml"}),
        "Phive/ControllerSetParam/PC.phive__ControllerSetParam.bgyml": byml.dumps(
            {"$parent": "Work/Phive/ControllerSetParam/PBase.phive__ControllerSetParam.gyml",
             "ClothList": [{"Name": "Default", "Path": "Work/Phive/Cloth/Player_Child.phcl"}],
             "ClothReaction": [{"FilePath": "Work/Phive/ClothReaction/Linl_Hat.phive__ClothReaction.gyml",
                                "Name": "SimulationMesh_Hood"}]}),
        "Phive/ControllerSetParam/PBase.phive__ControllerSetParam.bgyml": byml.dumps(
            {"InitializerName": "Character",
             "PathCharacterController": "Work/Phive/CharacterControllerParam/PC.phive__CharacterControllerParam.gyml",
             "Cloth": [{"FilePath": "Work/Phive/ClothParam/Player_Child.phive__ClothParam.gyml", "Name": "Default"}],
             "ClothAdvandecOption": [{"FilePath": "", "Name": "SimulationMesh_Hood"}]}),
        "Phive/ClothParam/Player_Child.phive__ClothParam.bgyml": byml.dumps({"Iteration": 4}),
        "Phive/ClothReaction/Linl_Hat.phive__ClothReaction.bgyml": byml.dumps({"Wind": 1.0}),
        "Component/ELink/Player.engine__component__ELinkParam.bgyml": byml.dumps({"UserName": "Player"}),
        "Component/SLink/Player.engine__component__SLinkParam.bgyml": byml.dumps({"UserName": "Player"}),
        f"Component/SLink/Player_{variant}.engine__component__SLinkParam.bgyml": byml.dumps(
            {"UserName": f"Player_{variant}"}),
        "Component/XLink/Player.engine__component__XLinkParam.bgyml": byml.dumps({"PropertyTableListRef": "P"}),
        f"{fs}Player.game__component__SoundFootStepParam.bgyml": byml.dumps({"IsUseRayCast": True}),
        f"{fs}Player_{variant}.game__component__SoundFootStepParam.bgyml": byml.dumps(
            {"$parent": f"Work/{fs}Player.game__component__SoundFootStepParam.gyml", "LandInterval": 5.0}),
        "AI/Player.root.ainb": b"AIB " + b"\0" * 8,
        "Component/AffiliationParam/Player.game__component__AffiliationParam.bgyml": byml.dumps(
            {"DefaultAffiliation": byml.UInt(145979025), "TargetAffiliations": [byml.UInt(2194130537)]}),
        "Component/PerceptionEmitterParam/Player.game__component__PerceptionEmitterParam.bgyml": byml.dumps(
            {"AdvancedEmitters": {"AimTerror": "Work/Perception/AdvancedEmitterParam/Player_AimTerror.gyml"},
             "IsResidentEmitter": True, "SubLayerSensor": "PerceptionPlayer"}),
        f"{eu}{variant}.game__component__EquipmentUserParam.bgyml": byml.dumps(
            {"$parent": f"Work/{eu}Player.game__component__EquipmentUserParam.gyml", "AccessoryBindBoneName1": "Pod_B"}),
        f"{eu}Player.game__component__EquipmentUserParam.bgyml": byml.dumps(
            {"$parent": f"Work/{eu}Default.game__component__EquipmentUserParam.gyml",
             "BlackboardTableRef": f"Work/{bb}Player.engine__component__BlackboardParamTable.gyml"}),
        f"{eu}Default.game__component__EquipmentUserParam.bgyml": byml.dumps(
            {"BlackboardTableRef": f"Work/{bb}EquipmentUser.engine__component__BlackboardParamTable.gyml"}),
        f"{bb}Player.engine__component__BlackboardParamTable.bgyml": byml.dumps(
            {"$parent": f"Work/{bb}WeaponUser.engine__component__BlackboardParamTable.gyml",
             "BlackboardParamStringArray": [key("EquipmentUser_ArmorUpper"), key("EquipmentUser_Bow")]}),
        f"{bb}WeaponUser.engine__component__BlackboardParamTable.bgyml": byml.dumps(
            {"BlackboardParamStringArray": [key("EquipmentUser_Weapon"), key("EquipmentUser_Shield"),
                                            key("EquipmentUser_Bow", inst=False)],
             "BlackboardParamS32Array": [{"BBKey": "WeaponUser_CurrentEquipDrawnWeaponType", "InitVal": 0,
                                          "IsInstanceParam": False}]}),
        f"{bb}EquipmentUser.engine__component__BlackboardParamTable.bgyml": byml.dumps(
            {"BlackboardParamStringArray": [key("EquipmentUser_SubWeapon")]}),
        "Component/Blackboard/BlackboardInfo/P.engine__component__BlackboardInfo.bgyml": byml.dumps({"T": []}),
    }
    return files


PVP_REFS = {
    "SensorHitRef": "?Component/SensorHitParam/Player.game__component__SensorHitParam.bgyml",
    "LifeRef": "?Component/LifeParam/Player.game__component__LifeParam.bgyml",
    "ReactionRef": "?Component/Reaction/Player.engine__component__ReactionParam.bgyml",
    "TargetRef": "?Component/TargetParam/Player.game__component__TargetParam.bgyml",
}
PVP_ATTACK = "GameBalance/AttackParam/Player.game__gamebalance__AttackParam.bgyml"
# The player's position calculator (Player_Child pack: Player_Child -> Player; values from the dump romfs)
PVP_CALC = "Component/ActorPositionCalculatorParam/Player_Child.game__component__ActorPositionCalculatorParam.bgyml"
PVP_CALC_PARENT = "Component/ActorPositionCalculatorParam/Player.game__component__ActorPositionCalculatorParam.bgyml"
PVP_DAMAGE = "GameParameter/DamageParameters/Player.game__DamageParameters.bgyml"
# The player's Life params as the game's Player_Child / Player_Adult packs have them (dump romfs, row 367): the
# LifeParam (its $parent outside the pack) names three params; every calculator extension is "Player".
PVP_LIFE = {
    "DamageParameters": "Life/DamageParameters/Player.game__life__DamageParameters.bgyml",
    "HealParameters": "Life/HealParameters/Player.game__life__HealParameters.bgyml",
    "LifeParameters": "Life/LifeParameters/Player.game__life__LifeParameters.bgyml",
}
PVP_LIFE_SYNC = "Life/LifeGameDataSyncParam/Player.game__life__LifeGameDataSyncParam.bgyml"
EXT_PLAYER = 145979025  # murmur3("Player")


def pvp_life_files(actor):
    """The `_Pvp` copy's own Life files (row 367): its LifeParam and the three params it names."""
    return [build.pvp_life_path(PVP_REFS["LifeRef"][1:], actor),
            *(build.native_copy._own_path(PVP_LIFE[k], actor) for k in ("DamageParameters", "LifeParameters"))]


def pvp_calc_file(actor):
    """The `_Pvp` copy's own position calculator (pvp-aim-pos), cut from the player's PVP_CALC."""
    return build.native_copy._own_path(PVP_CALC, actor)


PVP_GPT = "GameParameter/GameParameterTable/Player_Child.engine__actor__GameParameterTable.bgyml"
PVP_GPT_PARENT = "GameParameter/GameParameterTable/Player.engine__actor__GameParameterTable.bgyml"


def pvp_navi_files(actor):
    """The `_Pvp` copy's own GameParameterTable and NaviAttentionParam (row 481 phase 2)."""
    return [f"GameParameter/GameParameterTable/{actor}.engine__actor__GameParameterTable.bgyml",
            f"GameParameter/NaviAttentionParam/{actor}.game__navi__NaviAttentionParam.bgyml"]


def pvp_ref(k, actor):
    """The `_Pvp` copy's ref for PVP_REFS key `k`: the player's, but its Life (row 367) and Reaction (row 383) are
    its own."""
    if k == "LifeRef":
        return "?" + build.pvp_life_path(PVP_REFS["LifeRef"][1:], actor)
    if k == "ReactionRef":
        return "?" + build.pvp_reaction_path(PVP_REFS["ReactionRef"][1:], actor)
    return PVP_REFS[k]


def with_pvp(members, variant="Child"):
    """with_body's members with what `--puppet-pvp` cuts, shaped like the game's (docs/native-puppets.md 5.1):
    the player's sensors (Tgt, Atk, ForArea and their bodies), SensorHit/Life/Reaction/Target params and
    AttackParam rows."""
    out = with_body(members)
    cs = "Phive/ControllerSetParam/PBase.phive__ControllerSetParam.bgyml"
    doc = byml.loads(out[cs])
    rc = "Work/Phive/ContactCollectionSensorParam/"
    rb = "Work/Phive/RigidBodySensorParam/"
    doc["CColSensorNamePathAry"] = [
        {"FilePath": rc + "PlayerReceipt.phive__ContactCollectionSensorParam.gyml", "Name": "Tgt"},
        {"FilePath": rc + "PlayerAttackReceipt.phive__ContactCollectionSensorParam.gyml", "Name": "Atk"},
        {"FilePath": rc + "PlayerReceipt.phive__ContactCollectionSensorParam.gyml", "Name": "ForArea"}]
    doc["RigidBodySensorNamePathAry"] = [
        {"FilePath": rb + "Player_Tgt_Body.phive__RigidBodySensorParam.gyml", "Name": "Body_Tgt"},
        {"FilePath": rb + "Player_Atk_AtkPlayerBody.phive__RigidBodySensorParam.gyml", "Name": "Body"}]
    doc["ControllerSensorNamePathAry"].append(
        {"FilePath": "Work/Phive/RigidBodyControllerSensorParam/Atk.phive__RigidBodyControllerSensorParam.gyml",
         "Name": "Atk"})
    doc["AliasSensorList"] = [{"AliasSensor": "Tgt", "ControllerName": "Tgt", "RigidBodyName": "Body_Tgt"}]
    out[cs] = byml.dumps(doc)
    for path in ("Phive/ContactCollectionSensorParam/PlayerReceipt.phive__ContactCollectionSensorParam.bgyml",
                 "Phive/ContactCollectionSensorParam/PlayerAttackReceipt.phive__ContactCollectionSensorParam.bgyml",
                 "Phive/RigidBodySensorParam/Player_Tgt_Body.phive__RigidBodySensorParam.bgyml",
                 "Phive/RigidBodySensorParam/Player_Atk_AtkPlayerBody.phive__RigidBodySensorParam.bgyml",
                 "Phive/RigidBodyControllerSensorParam/Atk.phive__RigidBodyControllerSensorParam.bgyml",
                 PVP_ATTACK, PVP_DAMAGE):
        out[path] = byml.dumps({"X": 1})
    ap = f"Actor/Player_{variant}.engine__actor__ActorParam.bgyml"
    actor = byml.loads(out[ap])
    actor["Components"].update(PVP_REFS)
    actor["Components"]["ActorPositionCalculatorRef"] = "?" + PVP_CALC
    actor["Components"]["GameParameterTableRef"] = "?" + PVP_GPT  # (the romfs: Player_<age> -> $parent Player)
    out[ap] = byml.dumps(actor)
    out[PVP_GPT_PARENT] = byml.dumps({"Category": "GameParameterTableDefault",
                                      "Components": {"PlayerGameParam": "?Player/PlayerGameParam/Player.bgyml"}})
    out[PVP_GPT] = byml.dumps({"$parent": build._work_ref(PVP_GPT_PARENT), "Category": "GameParameterTableDefault",
                               "Components": {"ImpactIntensityParam": "?GameParameter/I/Player.bgyml"}})
    out[PVP_CALC_PARENT] = byml.dumps({"AttackPosBone": "Root", "AttackPosOffset": {"X": 0.0, "Y": 1.2, "Z": 0.0},
                                       "CursorNoticeIconBasePosBone": "Head", "AttentionPosBone": ""})
    out[PVP_CALC] = byml.dumps({"$parent": build._work_ref(PVP_CALC_PARENT),
                                "AttackPosOffset": {"X": 0.0, "Y": 0.8, "Z": 0.0}})
    out[PVP_REFS["SensorHitRef"][1:]] = byml.dumps({"TgHitInfoBufferSize": 8, "IsThroughSameAffiliation": False})
    out[PVP_REFS["LifeRef"][1:]] = byml.dumps({
        "$parent": "Work/Component/LifeParam/Default.game__component__LifeParam.gyml",
        **{k: build._work_ref(v) for k, v in PVP_LIFE.items()}})
    out[PVP_LIFE["DamageParameters"]] = byml.dumps({
        "DamageCalculatorExtensionType": byml.UInt(EXT_PLAYER), "GuardCalculatorExtensionType": byml.UInt(EXT_PLAYER),
        "ExternalDamageParameters": {"IsForbidInstaKill": False}, "InternalDamageParameters": {"FallDamage": 2}})
    out[PVP_LIFE["HealParameters"]] = byml.dumps({"HealCalculatorExtensionType": byml.UInt(EXT_PLAYER)})
    out[PVP_LIFE["LifeParameters"]] = byml.dumps({"LifeGameDataSyncParam": build._work_ref(PVP_LIFE_SYNC),
                                                  "MaxLife": 12, "MaxLifeAlternateSettings": {}})
    out[PVP_LIFE_SYNC] = byml.dumps({"LifeGameDataHash": byml.UInt(833312128),
                                     "MaxLifeGameDataHash": byml.UInt(4225768865)})
    out[PVP_REFS["ReactionRef"][1:]] = byml.dumps({"R": 1})
    out[PVP_REFS["TargetRef"][1:]] = byml.dumps({"T": 1})
    return out


def fake_attention_pack():
    """ATTENTION_SOURCE's pack: EnemyCommon's LockOn and AutoAim client params, LockOn with an in-pack $parent."""
    d, x = "Attention/ClientParam/", ".game__attention__ClientParam.bgyml"
    return {
        f"{d}EnemyCommon_LockOn{x}": byml.dumps({"$parent": f"Work/{d}Base.game__attention__ClientParam.gyml",
                                                 "AttentionType": byml.UInt(3016662870), "ClientName": "LockOn"}),
        f"{d}Base{x}": byml.dumps({"PriorityType": 1, "ClientName": "Base"}),
        f"{d}EnemyCommon_AutoAim{x}": byml.dumps({"ClientName": "AutoAim"}),
        "Component/AttentionSenderParam/EnemyCommon.game__component__AttentionSenderParam.bgyml": byml.dumps(
            {"ClientList": [f"Work/{d}EnemyCommon_LockOn.game__attention__ClientParam.gyml"]}),
    }


def fake_ruto_pack():
    """Npc_Zora_Ruto_Child_001's ActorParam and her LiftableParam with an in-pack $parent (her values as the romfs
    has them; the game's file has no $parent, the test's base checks the merge)."""
    lift = "Component/LiftableParam/NpcZoraRutoChild.game__component__LiftableParam.bgyml"
    base = "Component/LiftableParam/LiftableBase.game__component__LiftableParam.bgyml"
    return {
        build.actor_param_path("Npc_Zora_Ruto_Child_001"): byml.dumps(
            {"Components": {"LiftableRef": "?" + lift, "ASRef": "?AS/Npc_Zora_ZU_Ruto_Child.bgyml"}}),
        lift: byml.dumps({"$parent": "Work/" + base[:-len(".bgyml")] + ".gyml", "LiftGrade": byml.UInt(3069107721),
                          "LiftableType": byml.UInt(3056776872), "WeightForCalcThrowPower": 19.0}),
        base: byml.dumps({"LiftGrade": 1, "KeepSensorHitToParent": True}),
        # Row 317 (a): her Lift attention client (ActionType murmur3 "Lift", CheckAffiliation murmur3 "Player")
        build.LIFT_CLIENT_SRC: byml.dumps({"ActionType": byml.UInt(1217591945),
                                           "CheckAffiliation": {"AffiliationType": byml.UInt(145979025)}}),
    }


def fake_perception_pack():
    """InterestSpotActor's physics as the game has it: a ProjectBase physics param with an empty controller set."""
    return {
        build.PERCEPTION_PHYSICS: byml.dumps(
            {"$parent": "Work/Component/Physics/ProjectBase.engine__component__PhysicsParam.gyml",
             "ControllerSetPath": "Work/Phive/ControllerSetParam/InterestSpotActor.phive__ControllerSetParam.gyml"}),
        build.PERCEPTION_CONTROLLERS: byml.dumps({}),
    }


def fake_emit_ainb():
    """An AI file laid out as the Business Scrub seed's PostUpdateMatrix root (version 0x408): one
    command whose root is a selector (node 0), a query, the emit node and a do-nothing node, the
    emit node's three immediate parameters, then the string pool."""
    names = ["Shootable_ScrubBusinessSees_PostUpdateMatrix.root", "Root", "", "QueryShootableGetState",
             "OneShotXLinkSearchAndEmit", "OneshotDoNothing", "ELinkCall", "SLinkCall", "XLinkKeyName",
             "ScrubBusinessSeed_HitGround"]
    pool, offs = b"", {}
    for n in names:
        offs[n] = len(pool)
        pool += n.encode() + b"\0"
    nodes = ["", "QueryShootableGetState", "OneShotXLinkSearchAndEmit", "OneshotDoNothing"]
    body = bytearray(0x74)
    body[0:4] = b"AIB "
    struct.pack_into("<IIII", body, 4, 0x408, offs[names[0]], 1, len(nodes))
    body += struct.pack("<I", offs["Root"]) + bytes(16) + struct.pack("<hh", 0, -1)
    for i, n in enumerate(nodes):
        node = bytearray(0x3C)
        struct.pack_into("<HHHBBI", node, 0, 1 if i == 0 else 0, i, 0, 4 if i == 0 else 0, 0, offs[n])
        body += node
    for name, value in (("ELinkCall", 1), ("SLinkCall", 1),
                        ("XLinkKeyName", offs["ScrubBusinessSeed_HitGround"])):
        body += struct.pack("<IIII", offs[name], 0xFFFF, 0x01800000, value)
    struct.pack_into("<I", body, 0x24, len(body))
    return bytes(body) + pool


class AinbTest(unittest.TestCase):
    def test_oneshot_root(self):
        from puppet_pack import ainb
        t = fake_emit_ainb()
        self.assertEqual(ainb.describe(t), ("", "ScrubBusinessSeed_HitGround", True, True,
                                            "Shootable_ScrubBusinessSees_PostUpdateMatrix.root"))
        n = ainb.oneshot_root(t, "CoopHit_SeedSpark.root", "Hit_AdditionalAttacker", elink=True, slink=False)
        self.assertEqual(ainb.describe(n), ("OneShotXLinkSearchAndEmit", "Hit_AdditionalAttacker", True,
                                            False, "CoopHit_SeedSpark.root"))
        # Issue 198: the root flag moves with the root (the game's root files all have it on their
        # command's root node; without it the game dropped every create), all else in the nodes stays.
        self.assertEqual(ainb.root_flags(t), ({0: True, 1: False, 2: False, 3: False}, 0))
        self.assertEqual(ainb.root_flags(n), ({0: False, 1: False, 2: True, 3: False}, 2))
        flags = [0x8C + 0x3C * i + ainb.NODE_FLAGS for i in range(4)]
        strip = lambda b: bytes(v for a, v in enumerate(b[0x8C:0x8C + 4 * 0x3C], 0x8C) if a not in flags)
        self.assertEqual(strip(n), strip(t))
        self.assertEqual(n[:len(t)][len(t) - 40:], t[len(t) - 40:])        # the old pool stays
        self.assertTrue(n.endswith(b"CoopHit_SeedSpark.root\0"))
        # A key already in the pool is not added twice.
        same = ainb.oneshot_root(t, "Shootable_ScrubBusinessSees_PostUpdateMatrix.root",
                                 "ScrubBusinessSeed_HitGround")
        self.assertEqual(len(same), len(t))

    def test_refuses_other_files(self):
        from puppet_pack import ainb
        t = fake_emit_ainb()
        with self.assertRaises(ainb.AinbError):
            ainb.oneshot_root(b"XXXX" + t[4:], "a", "b")
        with self.assertRaises(ainb.AinbError):
            ainb.oneshot_root(t[:4] + struct.pack("<I", 0x407) + t[8:], "a", "b")
        no_emit = t.replace(b"OneShotXLinkSearchAndEmit", b"OneShotXLinkSearchAndFade")
        with self.assertRaises(ainb.AinbError):
            ainb.oneshot_root(no_emit, "a", "b")


class BuildPackTest(unittest.TestCase):
    def test_pack_contents(self):
        members = fake_player_pack("Child")
        pack, ap, names, keys = build.build_pack(members, "Child")
        out = sarc.read(pack)
        doc = byml.loads(out["Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"])
        comps = doc["Components"]
        self.assertNotIn("$parent", doc)
        self.assertEqual(comps["ModelInfoRef"], "?Component/ModelInfo/Child.engine__component__ModelInfo.bgyml")
        self.assertEqual(comps["ASRef"], "?AS/Player_Adult.root.asb")
        self.assertNotIn("ActorNameRef", comps)
        # Row 313: a Physics of its own with Link's cloth only (assert_cloth_only).
        self.assertEqual(comps["PhysicsRef"], "?" + build.cloth_paths("CoopPuppet_Child")[0])
        self.assertEqual(comps["ActorLogicNodeRef"], build.FIXED_COMPONENTS["ActorLogicNodeRef"])
        # Referenced members come along, through $parent too; the rest stay out.
        self.assertIn("Component/ASInfo/Base.engine__component__ASInfo.bgyml", out)
        self.assertIn("Component/ModelInfo/Child.engine__component__ModelInfo.bgyml", out)
        self.assertNotIn("Component/ModelInfo/P.engine__component__ModelInfo.bgyml", out)
        self.assertNotIn("Component/Physics/P.engine__component__PhysicsParam.bgyml", out)
        self.assertNotIn("AI/Player.root.ainb", out)
        self.assertNotIn("Actor/Player_Base.engine__actor__ActorParam.bgyml", out)
        self.assertEqual(sorted(out), names)
        # Equipment: the EquipmentUserParam chain and the blackboard table it names come
        # along; the player's own BlackboardRef does not.
        self.assertEqual(comps["EquipmentUserRef"],
                         "?Component/EquipmentUserParam/Child.game__component__EquipmentUserParam.bgyml")
        self.assertNotIn("BlackboardRef", comps)
        for p in ("Component/EquipmentUserParam/Child.game__component__EquipmentUserParam.bgyml",
                  "Component/EquipmentUserParam/Player.game__component__EquipmentUserParam.bgyml",
                  "Component/EquipmentUserParam/Default.game__component__EquipmentUserParam.bgyml",
                  "Component/Blackboard/BlackboardParamTable/Player.engine__component__BlackboardParamTable.bgyml",
                  "Component/Blackboard/BlackboardParamTable/WeaponUser.engine__component__BlackboardParamTable.bgyml"):
            self.assertIn(p, out)
        self.assertNotIn("Component/Blackboard/BlackboardInfo/P.engine__component__BlackboardInfo.bgyml", out)
        # The first BlackboardTableRef in the chain wins (Player, not Default), child
        # entries override the $parent's (Bow is an instance key again).
        self.assertEqual(keys, ["EquipmentUser_ArmorUpper", "EquipmentUser_Bow",
                                "EquipmentUser_Shield", "EquipmentUser_Weapon"])
        # Sound (issue 131): the variant's SLink and footstep components (and the footstep
        # $parent) come along; effects (ELink) and the player's XLink property table do not.
        self.assertEqual(comps["SLinkRef"], "?Component/SLink/Player_Child.engine__component__SLinkParam.bgyml")
        # The puppet's own footstep param: Dark Link's changes over the player's variant file.
        own = "Component/SoundFootStepParam/CoopPuppet_Child.game__component__SoundFootStepParam.bgyml"
        self.assertEqual(comps["SoundFootStepRef"], "?" + own)
        fs = byml.loads(out[own])
        self.assertEqual(fs["$parent"],
                         "Work/Component/SoundFootStepParam/Player_Child.game__component__SoundFootStepParam.gyml")
        self.assertIs(fs["IsUseRayCast"], False)
        self.assertIs(fs["IsEnableGrass"], False)
        self.assertIsInstance(fs["ProcType"], byml.UInt)
        self.assertEqual(fs["ProcType"].v, 3069107721)
        self.assertEqual(sorted(fs), ["$parent", "IsEnableGrass", "IsUseRayCast", "ProcType"])
        # The player's XLink param, for the property tables Link's SLink user reads (puppet-looks).
        self.assertEqual(comps["XLinkRef"], "?Component/XLink/Player.engine__component__XLinkParam.bgyml")
        # Row 310: the player's ELink param, the puppet's own effect user.
        self.assertEqual(comps["ELinkRef"], "?Component/ELink/Player.engine__component__ELinkParam.bgyml")
        for p in ("Component/SLink/Player_Child.engine__component__SLinkParam.bgyml",
                  "Component/SoundFootStepParam/Player_Child.game__component__SoundFootStepParam.bgyml",
                  "Component/SoundFootStepParam/Player.game__component__SoundFootStepParam.bgyml",
                  "Component/XLink/Player.engine__component__XLinkParam.bgyml"):
            self.assertIn(p, out)
        self.assertNotIn("Component/SLink/Player.engine__component__SLinkParam.bgyml", out)
        self.assertIn("Component/ELink/Player.engine__component__ELinkParam.bgyml", out)  # row 310

    def test_pack_basic_xlink_and_no_sound(self):
        members = fake_player_pack("Child")
        for kwargs in ({"basic_xlink": True}, {"sound": False}):
            pack, _, names, _ = build.build_pack(members, "Child", **kwargs)
            comps = byml.loads(sarc.read(pack)["Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"])["Components"]
            self.assertEqual(comps["XLinkRef"], build.FIXED_COMPONENTS["XLinkRef"])
            self.assertNotIn("Component/XLink/Player.engine__component__XLinkParam.bgyml", names)

    def test_footstep_proc_type_is_none(self):
        # The hashes in the game's files are murmur3 of the enum names: Player and None.
        self.assertEqual(murmur3("Player"), 145979025)
        self.assertEqual(murmur3("None"), build.FOOTSTEP_PROC_NONE)

    def test_pack_player_footsteps(self):
        members = fake_player_pack("Adult")
        pack, _, names, _ = build.build_pack(members, "Adult", player_footsteps=True)
        comps = byml.loads(sarc.read(pack)["Actor/CoopPuppet_Adult.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(comps["SoundFootStepRef"],
                         "?Component/SoundFootStepParam/Player_Adult.game__component__SoundFootStepParam.bgyml")
        self.assertFalse([n for n in names if "CoopPuppet_Adult.game__" in n])

    def test_pack_perception(self):
        # Issues 150/178: the puppet is a target of the game's perception (build.PERCEPTION_SOURCE).
        members = fake_player_pack("Child")
        seen_by = build.perception_members(fake_perception_pack())
        pack, _, names, _ = build.build_pack(members, "Child", perception=seen_by)
        out = sarc.read(pack)
        comps = byml.loads(out["Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"])["Components"]
        own = "Component/PerceptionEmitterParam/CoopPuppet_Child.game__component__PerceptionEmitterParam.bgyml"
        self.assertEqual(comps["PerceptionEmitterRef"], "?" + own)
        self.assertEqual(byml.loads(out[own]), {"IsResidentEmitter": True, "SubLayerSensor": "PerceptionPlayer"})
        self.assertEqual(comps["AffiliationRef"],
                         "?Component/AffiliationParam/Player.game__component__AffiliationParam.bgyml")
        # Row 313: perception's body-less Physics carries Link's cloth, under the puppet's own names.
        phys, cs = build.cloth_paths("CoopPuppet_Child")
        self.assertEqual(comps["PhysicsRef"], "?" + phys)
        self.assertEqual(byml.loads(out[phys]), {**byml.loads(fake_perception_pack()[build.PERCEPTION_PHYSICS]),
                                                 "ControllerSetPath": build._work_ref(cs)})
        self.assertEqual(sorted(byml.loads(out[cs])), sorted(build.CLOTH_KEYS))
        for p in (build.PERCEPTION_PHYSICS, build.PERCEPTION_CONTROLLERS,
                  "Component/AffiliationParam/Player.game__component__AffiliationParam.bgyml"):
            self.assertIn(p, names)
        # Never the player's own physics or emitter.
        self.assertNotIn("Component/Physics/P.engine__component__PhysicsParam.bgyml", names)
        self.assertNotIn("Component/PerceptionEmitterParam/Player.game__component__PerceptionEmitterParam.bgyml", names)

    def test_pack_body(self):
        # Native puppets phase 1 (--puppet-body): Link's own body, character controller in Free, no sensors.
        members = with_body(fake_player_pack("Child"))
        pack, ap, names, _ = build.build_pack(members, "Child", body=True)
        out = sarc.read(pack)
        phys, cs_path, cct_path, m_path = build.body_paths("CoopPuppet_Child")
        self.assertEqual(byml.loads(ap)["Components"]["PhysicsRef"], "?" + phys)
        self.assertEqual(byml.loads(out[phys]),
                         {"ControllerSetPath": "Work/Phive/ControllerSetParam/CoopPuppet_Child.phive__ControllerSetParam.gyml"})
        cs = byml.loads(out[cs_path])
        self.assertNotIn("$parent", cs)
        self.assertEqual(sorted(cs), sorted(build.BODY_KEYS + ("Cloth", "ClothList", "PathCharacterController")))
        self.assertEqual([e["Name"] for e in cs["CColEntityNamePathAry"]], ["Contact_0_cct"])
        self.assertEqual(cs["PathCharacterController"],
                         "Work/Phive/CharacterControllerParam/CoopPuppet_Child.phive__CharacterControllerParam.gyml")
        cct = byml.loads(out[cct_path])  # the player's, $parent merged, child wins, in Free
        self.assertEqual(cct, {"GravityScale": 1.0, "UserContactCollectionName": "Contact_0_cct",
                               "UpdateComponentParam": {"Rotate": 1}, "DefaultMoveState": "Free"})
        for p in ("Phive/ShapeParam/P.phive__ShapeParam.bgyml",
                  "Phive/ContactCollectionEntityParam/Block.phive__ContactCollectionEntityParam.bgyml"):
            self.assertIn(p, names)
        # The main matter body is a character's (Npc_Default) with Link's shapes and water, not Link's own.
        self.assertEqual(byml.loads(out[m_path]),
                         {"$parent": build.MATTER_NPC_PARENT, "Shapes": [{"HeightStep": -1.0, "ShapeName": "Player_cct"}],
                          "MassForWater": 195.0, "WaterEffectiveHeight": 0.5})
        self.assertEqual(cs["MatterRigidBodyNamePathAry"],
                         [{"FilePath": "Work/" + m_path[:-len(".bgyml")] + ".gyml", "Name": "MainMatterRigidBody"}])
        self.assertNotIn("Phive/CharacterMatterRigidBodyParam/P.phive__CharacterMatterRigidBodyParam.bgyml", names)
        # Never the sensors, the ragdoll or the player's own physics files.
        for p in ("Phive/RigidBodyControllerSensorParam/Tgt.phive__RigidBodyControllerSensorParam.bgyml",
                  "Phive/Ragdoll/Structure/P.phive__RagdollStructureParam.bgyml",
                  "Phive/ContactCollectionEntityParam/Ragdoll.phive__ContactCollectionEntityParam.bgyml",
                  "Component/Physics/P.engine__component__PhysicsParam.bgyml",
                  "Phive/ControllerSetParam/PC.phive__ControllerSetParam.bgyml"):
            self.assertNotIn(p, names)

    def test_body_character_controller_default_preset(self):
        # crash-0116-b: the player's "Player" preset builds PlayerRagdoll, which needs the ragdoll the body
        # leaves out (null write at guest 0x70). The body's controller runs the default preset, as NPCs do.
        player = {"PresetTypeName": "Player", "GravityScale": 1.0, "DefaultMoveState": "OnGround",
                  "MoveStateParam": {"PlayerOnGround": {"$type": "phive__CharacterMoveStateOnGroundParam"}},
                  "UpdateComponentParam": {"InteractWithRagdoll": {"Settings": {}}, "Rotate": {"A": 1},
                                           "BounceSuppressor": {}, "FloatWaterExtension": {},
                                           "ForceFieldExtension": {}, "GroundEdgeUnstucker": {}}}
        self.assertEqual(build.body_character_controller(player),
                         {"GravityScale": 1.0, "DefaultMoveState": "Free", "UpdateComponentParam": {"Rotate": {"A": 1}}})
        self.assertEqual(player["PresetTypeName"], "Player")  # the source is not changed
        # Player_Child's own: only InteractWithRagdoll and PlayerOnGround, so both maps go.
        child = {"PresetTypeName": "Player", "UpdateComponentParam": {"InteractWithRagdoll": {}},
                 "MoveStateParam": {"PlayerOnGround": {}}, "UserContactCollectionName": "Contact_0_cct"}
        self.assertEqual(build.body_character_controller(child),
                         {"UserContactCollectionName": "Contact_0_cct", "DefaultMoveState": "Free"})
        # An NPC-like controller keeps what the default preset has.
        npc = {"MoveStateParam": {"OnGround": {"X": 1}}, "UpdateComponentParam": {"FloatWater": {}, "Rotate": {}}}
        self.assertEqual(build.body_character_controller(npc), dict(npc, DefaultMoveState="Free"))
        for name in ("PlayerRagdoll", "InteractWithRagdoll", "PlayerOnGround"):
            self.assertNotIn(name, build.BODY_UPDATE_COMPONENTS + build.BODY_MOVE_STATES)

    def test_pack_body_player_preset_dropped(self):
        # Every body (child and adult; the _Pvp copy's goes through the same puppet_body) drops the Player preset.
        for variant in ("Child", "Adult"):
            members = with_body(fake_player_pack(variant))
            cct_paths = [p for p in members if p.startswith(build.CHARACTER_DIR)]
            for p in cct_paths:
                doc = byml.loads(members[p])
                doc["PresetTypeName"] = "Player"
                doc["UpdateComponentParam"] = dict(doc.get("UpdateComponentParam") or {}, InteractWithRagdoll={})
                members[p] = byml.dumps(doc)
            pack, _, _, _ = build.build_pack(members, variant, body=True)
            cct = byml.loads(sarc.read(pack)[build.body_paths("CoopPuppet_" + variant)[2]])
            self.assertNotIn("PresetTypeName", cct)
            self.assertNotIn("InteractWithRagdoll", cct.get("UpdateComponentParam") or {})
            self.assertEqual(cct["DefaultMoveState"], "Free")

    def test_pack_body_wins_over_perception(self):
        members = with_body(fake_player_pack("Child"))
        seen_by = build.perception_members(fake_perception_pack())
        _, ap, _, _ = build.build_pack(members, "Child", perception=seen_by, body=True)
        comps = byml.loads(ap)["Components"]
        self.assertEqual(comps["PhysicsRef"], "?" + build.body_paths("CoopPuppet_Child")[0])
        self.assertIn("PerceptionEmitterRef", comps)

    def test_pack_body_off_by_default(self):
        members = with_body(fake_player_pack("Child"))
        self.assertEqual(build.build_pack(members, "Child"), build.build_pack(members, "Child", body=False))
        _, ap, names, _ = build.build_pack(members, "Child")
        # No body: the Physics is the cloth alone (row 313), no shape, character controller or ragdoll.
        self.assertEqual(byml.loads(ap)["Components"]["PhysicsRef"], "?" + build.cloth_paths("CoopPuppet_Child")[0])
        self.assertEqual([n for n in names if n.startswith("Phive/") and "Cloth" not in n],
                         [build.cloth_paths("CoopPuppet_Child")[1]])

    def test_pack_liftable(self):
        # Native puppets phase 3 (--puppet-liftable), owner rule (2026-12-14): every age is liftable, carried as Ruto.
        # Ruto's LiftableRef, $parent merged, as the child puppet's own and the adult puppet's own.
        self.assertEqual(build.LIFTABLE_SOURCE, "Npc_Zora_Ruto_Child_001")
        self.assertEqual(build.LIFTABLE_VARIANTS, ("Child", "Adult"))
        lift = build.liftable_param(fake_ruto_pack())
        self.assertEqual(lift[0], "Component/LiftableParam/NpcZoraRutoChild.game__component__LiftableParam.bgyml")
        self.assertEqual(lift[1], {"LiftGrade": byml.UInt(3069107721), "LiftableType": byml.UInt(3056776872),
                                   "WeightForCalcThrowPower": 19.0, "KeepSensorHitToParent": True})
        members = fake_player_pack("Child")
        pack, ap, names, _ = build.build_pack(members, "Child", liftable=lift)
        own = "Component/LiftableParam/CoopPuppet_Child.game__component__LiftableParam.bgyml"
        self.assertEqual(build.liftable_path("CoopPuppet_Child", lift[0]), own)
        self.assertEqual(byml.loads(ap)["Components"]["LiftableRef"], "?" + own)
        self.assertEqual(byml.loads(sarc.read(pack)[own]), lift[1])
        self.assertNotIn(lift[0], names)  # never Ruto's own file
        # Off (the default): the pack as before.
        self.assertEqual(build.build_pack(members, "Child"), build.build_pack(members, "Child", liftable=None))
        self.assertNotIn("LiftableRef", byml.loads(build.build_pack(members, "Child")[1])["Components"])
        # build-carry-any-age-0144: an adult puppet is liftable too, with the same param (the game's Lifter puts it at
        # Ruto's offset from the carrier's own hand bone, whatever either size); off: its pack as before.
        adult = fake_player_pack("Adult")
        a_pack, a_ap, a_names, _ = build.build_pack(adult, "Adult", liftable=lift)
        a_own = "Component/LiftableParam/CoopPuppet_Adult.game__component__LiftableParam.bgyml"
        self.assertEqual(byml.loads(a_ap)["Components"]["LiftableRef"], "?" + a_own)
        self.assertEqual(byml.loads(sarc.read(a_pack)[a_own]), lift[1])
        self.assertNotIn(lift[0], a_names)
        self.assertNotIn("LiftableRef", byml.loads(build.build_pack(adult, "Adult")[1])["Components"])
        # A source pack without the param: none.
        self.assertIsNone(build.liftable_param(
            {build.actor_param_path("Npc_Zora_Ruto_Child_001"): byml.dumps({"Components": {}})}))
        self.assertIsNone(build.liftable_param({}))

    def test_player_liftable(self):
        # Row 419: the REAL Player_Child gets Ruto's LiftableRef (its own copy of the param), nothing else changes,
        # and no Lift attention client (no prompt ever offers lifting a real Player).
        lift = build.liftable_param(fake_ruto_pack())
        members = fake_player_pack("Child")
        files, path = build.add_player_liftable(members, lift)
        self.assertEqual(path, "Component/LiftableParam/Player_Child.game__component__LiftableParam.bgyml")
        ap = byml.loads(files[build.actor_param_path("Player_Child")])
        self.assertEqual(ap["Components"]["LiftableRef"], "?" + path)
        self.assertEqual(byml.loads(files[path]), lift[1])
        before = byml.loads(members[build.actor_param_path("Player_Child")])
        self.assertEqual({k: v for k, v in ap["Components"].items() if k != "LiftableRef"}, before["Components"])
        self.assertEqual({k for k in files if k not in members}, {path})
        self.assertFalse(any("Attention" in k for k in files if k not in members))
        # A skin wearer's own Player_Child pack (write_skins, skin.self_pack) is liftable too: the LiftableRef stays
        # when its ASRef moves to the skin's own AS copy, and its param file is in the pack.
        ap_path = build.actor_param_path("Player_Child")
        doc = byml.loads(members[ap_path])
        doc["Components"]["ASRef"] = "?AS/Player_Child.as"
        skinned = dict(members, **{ap_path: byml.dumps(doc)})
        own, _ = build.add_player_liftable(skinned, lift)
        worn = sarc.read(skin.self_pack(own, "Child", "AS/Player_Child_Skin_x.as"))
        comps = byml.loads(worn[ap_path])["Components"]
        self.assertEqual(comps["LiftableRef"], "?" + path)
        self.assertEqual(comps["ASRef"], "?AS/Player_Child_Skin_x.as")
        self.assertEqual(byml.loads(worn[path]), lift[1])
        self.assertIn("effects=skin_effects, lift_param=lift_param,", inspect.getsource(build))
        # build-carry-any-age-0144: the real Player_Adult the same way, its own param file.
        self.assertEqual(build.PLAYER_LIFT_ACTORS, ("Player_Child", "Player_Adult"))
        adult = fake_player_pack("Adult")
        a_files, a_path = build.add_player_liftable(adult, lift, "Player_Adult")
        self.assertEqual(a_path, "Component/LiftableParam/Player_Adult.game__component__LiftableParam.bgyml")
        a_ap = byml.loads(a_files[build.actor_param_path("Player_Adult")])
        self.assertEqual(a_ap["Components"]["LiftableRef"], "?" + a_path)
        self.assertEqual(byml.loads(a_files[a_path]), lift[1])
        self.assertEqual({k for k in a_files if k not in adult}, {a_path})

    def test_player_liftable_entry_grows(self):
        # rc12 (crash-20261202T1410*): Player_Child's ActorParam grew by the LiftableRef on the game's entry, kept at
        # max(entry, bytes + 4 KB) = the game's: its parse ran out of heap at the save load and both games crashed.
        # write_player_liftable gives it the game's entry plus the room it grew by (grown_entry), and the guard for
        # the game packs we replace (size_guard.grown_entries) passes it and catches the old sizing.
        from test_size_guard import GAME_ROOM, Table
        from puppet_pack import size_guard

        class Dicts:
            def decompress(self, data):
                return data

            def compress(self, data, _name=None):
                return data

        lift = build.liftable_param(fake_ruto_pack())
        members = fake_player_pack("Child")
        ap = build.actor_param_path("Player_Child")
        game_entry = len(members[ap]) + GAME_ROOM   # (the game's are some KB over the bytes: 2,264 -> 8,376 in the dump)
        with tempfile.TemporaryDirectory() as d:
            romfs, out = os.path.join(d, "romfs"), os.path.join(d, "out")
            os.makedirs(os.path.join(romfs, "Pack", "Actor"))
            with open(os.path.join(romfs, "Pack", "Actor", "Player_Child.pack.zs"), "wb") as f:
                f.write(sarc.write(members))
            table = Table({ap: game_entry, "Pack/Actor/Player_Child.pack": 1})
            made = build.write_player_liftable(romfs, out, Dicts(), table, lift, [], log=lambda line: None)
            with open(os.path.join(out, made["pack"]), "rb") as f:
                files = sarc.read(f.read())
        grown = len(files[ap]) - len(members[ap])
        self.assertGreater(grown, 0)
        self.assertEqual(table.get(ap), game_entry + 2 * grown + build.PACK_SIZE_MARGIN)
        game_table = Table({ap: game_entry})
        self.assertEqual(size_guard.grown_entries({"Player_Child": members}, game_table, {"Player_Child": files},
                                                  table), [])
        old = Table(dict(table.rows, **{ap: max(game_entry, len(files[ap]) + build.PACK_SIZE_MARGIN)}))
        self.assertEqual([s.path for s in size_guard.grown_entries({"Player_Child": members}, game_table,
                                                                   {"Player_Child": files}, old)], [ap])
        # A member no longer than the game's (or one the game has no entry for) is left as it is.
        self.assertEqual(size_guard.grown_entries({"Player_Child": files}, game_table, {"Player_Child": members},
                                                  Table()), [])
        self.assertEqual(size_guard.grown_entries({"Player_Child": members}, Table(), {"Player_Child": files},
                                                  Table()), [])
        # grown_entry grows from any entry, never lowers one (a file no longer than before keeps it), and with none
        # to grow from it is the bytes and the margin.
        self.assertEqual(build.grown_entry(Table({ap: 10 ** 6}), ap, members, files[ap]),
                         10 ** 6 + 2 * grown + build.PACK_SIZE_MARGIN)
        self.assertEqual(build.grown_entry(Table({ap: 10 ** 6}), ap, members, members[ap]), 10 ** 6)
        self.assertEqual(build.grown_entry(Table(), ap, members, files[ap]), len(files[ap]) + build.PACK_SIZE_MARGIN)
        # The skin wearer's own Player_Child (write_skins) is sized the same way.
        src = inspect.getsource(build.write_skins)
        self.assertIn("t.set(ap, grown_entry(t, ap, before, own[ap]))", src)
        self.assertNotIn("len(own[ap]) + PACK_SIZE_MARGIN", src)
        # And a skin's gear copy (the item's ActorParam with a longer ModelInfoRef): grown room over the item's entry.
        self.assertIn("ap_size + grown_room(g_members, [actor_param_path(item)], ap)", src)

    def test_pack_lift_prompt(self):
        # Row 317 (a): the young copy's own attention sender with Ruto's Lift client (ActionType murmur3 "Lift"), so the
        # game shows its own "Lift" prompt; adult copies, `_Pvp` copies and the plain pack stay as they were.
        d, x = "Attention/ClientParam/", ".game__attention__ClientParam.bgyml"
        base = f"{d}NpcBase_Grab{x}"
        ruto = dict(fake_ruto_pack())
        ruto[build.LIFT_CLIENT_SRC] = byml.dumps({"$parent": "Work/" + base[:-len(".bgyml")] + ".gyml",
                                                  "ActionType": byml.UInt(1217591945),
                                                  "CheckAffiliation": {"AffiliationType": byml.UInt(145979025)}})
        ruto[base] = byml.dumps({"PriorityType": 2, "ActionType": 1})
        client = build.lift_client(ruto)
        self.assertEqual(client, {"PriorityType": 2, "ActionType": byml.UInt(1217591945),
                                  "CheckAffiliation": {"AffiliationType": byml.UInt(145979025)}})
        self.assertEqual(build.lift_client(fake_ruto_pack())["ActionType"], byml.UInt(1217591945))
        no_client = {k: v for k, v in fake_ruto_pack().items() if k != build.LIFT_CLIENT_SRC}
        self.assertIsNone(build.lift_client(no_client))          # no client: none
        # Row 312 (lift-child-312-3): her four checks as the romfs has them (AreaFan, EachOtherArea, Line, BlackBoard
        # "IsLiftable"): the blackboard one reads HER AI's bool, which no copy has, so the copy's client drops it and
        # keeps the other three in order (a CheckList from the $parent too).
        checks = [{"CheckType": byml.UInt(2867159376), "CheckTypeAreaFan": {"AttentionFanRadius": 0.75}},
                  {"CheckType": byml.UInt(598285146)},
                  {"CheckType": byml.UInt(136736535), "CheckLine": {"IsCheckByClientLayer": True}},
                  {"CheckType": byml.UInt(3080474370), "CheckBlackBoard": {"BlackBloardName": "IsLiftable"}}]
        ruto[build.LIFT_CLIENT_SRC] = byml.dumps({"ActionType": byml.UInt(1217591945), "CheckList": checks})
        self.assertEqual(build.lift_client(ruto)["CheckList"], checks[:3])
        ruto[build.LIFT_CLIENT_SRC] = byml.dumps({"$parent": "Work/" + base[:-len(".bgyml")] + ".gyml",
                                                  "ActionType": byml.UInt(1217591945)})
        ruto[base] = byml.dumps({"CheckList": checks})
        self.assertEqual(build.lift_client(ruto)["CheckList"], checks[:3])
        self.assertEqual(byml.loads(ruto[base])["CheckList"], checks)   # (her own file untouched)
        ruto[base] = byml.dumps({"PriorityType": 2, "ActionType": 1})
        ruto[build.LIFT_CLIENT_SRC] = byml.dumps({"ActionType": byml.UInt(1)})
        self.assertIsNone(build.lift_client(ruto))                # not a Lift client: none
        lift = build.liftable_param(fake_ruto_pack())
        members = fake_player_pack("Child")
        pack, ap, names, _ = build.build_pack(members, "Child", liftable=lift, lift_prompt=client)
        sender, path = build.lift_prompt_paths("CoopPuppet_Child")
        self.assertEqual(sender, "Component/AttentionSenderParam/CoopPuppet_Child.game__component__AttentionSenderParam.bgyml")
        self.assertEqual(path, f"{d}CoopPuppet_Child_Lift{x}")
        out = sarc.read(pack)
        self.assertEqual(byml.loads(ap)["Components"]["AttentionSenderRef"], "?" + sender)
        self.assertEqual(byml.loads(out[sender]), {"ClientList": [f"Work/{d}CoopPuppet_Child_Lift.game__attention__ClientParam.gyml"]})
        self.assertEqual(byml.loads(out[path]), client)
        self.assertNotIn(build.LIFT_CLIENT_SRC, names)          # never Ruto's own file
        # Without liftable: nothing (the prompt rides on the LiftableRef only).
        self.assertEqual(build.build_pack(members, "Child", lift_prompt=client), build.build_pack(members, "Child"))
        # Adult (build-carry-any-age-0144): offers Lift as the young copy does.
        adult = fake_player_pack("Adult")
        _, a_ap, _, _ = build.build_pack(adult, "Adult", liftable=lift, lift_prompt=client)
        self.assertEqual(byml.loads(a_ap)["Components"]["AttentionSenderRef"],
                         "?" + build.lift_prompt_paths("CoopPuppet_Adult")[0])
        # A sender that is not the copy's own (one of the game's) is left as it is.
        doc = {"Components": {"AttentionSenderRef": "?mine"}}
        self.assertIsNone(build.add_lift_prompt(doc, "CoopPuppet_Child_Pvp", {}, client))
        self.assertEqual(doc["Components"]["AttentionSenderRef"], "?mine")
        # Row 312 (lift-child-312): the young `_Pvp` copy (PvP on by default since rc17: every young copy shown) keeps
        # its LockOn and AutoAim clients and gets the Lift client after them, so the game offers Lift at it too.
        clients = build.attention_clients(fake_attention_pack())
        pvp_members = with_pvp(fake_player_pack("Child"))
        pack, ap, names, _ = build.build_pack(pvp_members, "Child", actor="CoopPuppet_Child_Pvp", pvp=clients,
                                              liftable=lift, lift_prompt=client)
        sender, path = build.lift_prompt_paths("CoopPuppet_Child_Pvp")
        self.assertEqual(sender, build.attention_paths("CoopPuppet_Child_Pvp")[0])
        out = sarc.read(pack)
        self.assertEqual(byml.loads(ap)["Components"]["AttentionSenderRef"], "?" + sender)
        pvp_clients = [build._work_ref(c) for c in build.attention_paths("CoopPuppet_Child_Pvp")[1].values()]
        self.assertEqual(byml.loads(out[sender]), {"ClientList": [*pvp_clients, build._work_ref(path)]})
        self.assertEqual(byml.loads(out[path]), client)
        for c in build.attention_paths("CoopPuppet_Child_Pvp")[1].values():
            self.assertIn(c, out)

    def test_pack_pvp(self):
        # Native puppets phase 4 (--puppet-pvp): the _Pvp copy's pieces, cut from the player's and EnemyCommon's.
        clients = build.attention_clients(fake_attention_pack())
        self.assertEqual(clients["LockOn"], {"PriorityType": 1, "ClientName": "LockOn",
                                             "AttentionType": byml.UInt(3016662870)})
        members = with_pvp(fake_player_pack("Child"))
        actor = build.pvp_name("CoopPuppet_Child")
        self.assertEqual(actor, "CoopPuppet_Child_Pvp")
        pack, ap, names, _ = build.build_pack(members, "Child", actor=actor, pvp=clients)
        out = sarc.read(pack)
        comps = byml.loads(ap)["Components"]
        for k in PVP_REFS:
            self.assertEqual(comps[k], pvp_ref(k, actor))
            self.assertIn(pvp_ref(k, actor)[1:], names)
        # pvp-aim-pos (row 382, pvp-study F2): its own position calculator, so the lock-on cursor, Navi and the
        # lock-on camera point at the body, not the feet (the player's calculator names no Navi / next-attention /
        # lock-on camera point). Child: Navi Skl_Root + 1.125, the cursor 0.125 above; camera at the player's AttackPos.
        calc_path = pvp_calc_file(actor)
        self.assertEqual(comps["ActorPositionCalculatorRef"], "?" + calc_path)
        calc = byml.loads(out[calc_path])
        self.assertNotIn("$parent", calc)   # (the player's chain merged)
        self.assertEqual((calc["NaviPosBone"], calc["NaviPosYOffset"]), ("Skl_Root", 1.125))
        self.assertEqual((calc["NextAttentionPosBone"], calc["NextAttentionPosYOffset"]), ("Skl_Root", 1.25))
        self.assertEqual(calc["NaviPosOffset"], {"X": 0.0, "Y": 0.0, "Z": 0.0})
        for cam in ("LockOnCameraLookPos", "BowLockOnCameraLookPos"):
            self.assertEqual(calc[cam + "Bone"], "Root")
            self.assertEqual(calc[cam + "Offset"]["Y"], 0.800000011920929)   # Player_Child's AttackPosOffset
        self.assertEqual(calc["CursorNoticeIconBasePosBone"], "Head")   # the player's own fields kept
        self.assertEqual(byml.loads(out[PVP_CALC] if PVP_CALC in out else members[PVP_CALC])["AttackPosOffset"]["Y"],
                         0.800000011920929)   # the player's own file untouched
        with self.assertRaises(build.BuildError):
            build.pvp_position_calculator(members, {}, actor, "Child")
        with self.assertRaises(build.BuildError):
            build.pvp_position_calculator(members, {"ActorPositionCalculatorRef": "?" + PVP_CALC}, actor, "Teen")
        # Row 481 phase 2 (design-row481 P2-A, U4 N1): Navi rests over the copy's head. The plain `_Pvp` copy had no
        # GameParameterTable: its first, own one names only its own NaviAttentionParam (no $parent: every other
        # GameParameter component stays the class default); the param holds exactly the centre lift and arrive distance (U5/U6).
        gpt_path, navi_path = pvp_navi_files(actor)
        self.assertEqual(comps["GameParameterTableRef"], "?" + gpt_path)
        self.assertEqual(byml.loads(out[gpt_path]), {"Category": "GameParameterTableDefault",
                                                     "Components": {"NaviAttentionParam": "?" + navi_path}})
        navi = byml.loads(out[navi_path])
        self.assertEqual(sorted(navi), ["AtArrivedDistance", "CenterPosOffset"])   # U5: no radius offset
        f32 = lambda v: struct.unpack("<f", struct.pack("<f", v))[0]  # noqa: E731 (byml floats are float32)
        self.assertEqual(navi["CenterPosOffset"], [{"X": 0.0, "Y": f32(0.6), "Z": 0.0}])
        self.assertEqual(navi["AtArrivedDistance"], f32(0.175))   # U5: the class default 0.5 was the 0.54 m ring
        self.assertIsInstance(navi["AtArrivedDistance"], float)
        self.assertEqual((build.PVP_NAVI_CENTER_Y, build.PVP_NAVI_ARRIVE), (0.6, 0.175))
        self.assertNotIn(PVP_GPT, names)   # the player's own table is not in the copy (it never had one)
        # Row 367: the copy's own Life, nothing in it needs a Player part (the game's Player life helper read
        # [[actor + 0x270] + 0x358] on a puppet and crashed), the damage rates the player's, no save sync.
        life = byml.loads(out[pvp_ref("LifeRef", actor)[1:]])
        self.assertEqual(life["$parent"], "Work/Component/LifeParam/Default.game__component__LifeParam.gyml")
        none = byml.UInt(build.EXTENSION_NONE)
        dmg = byml.loads(out[build.ref_to_member(life["DamageParameters"])])
        self.assertEqual(dmg["DamageCalculatorExtensionType"], none)
        self.assertEqual(dmg["GuardCalculatorExtensionType"], none)
        self.assertEqual(dmg["InternalDamageParameters"], {"FallDamage": 2})   # the player's rates, kept
        self.assertNotIn("HealParameters", life)   # (its one key was the heal extension "Player")
        params = byml.loads(out[build.ref_to_member(life["LifeParameters"])])
        self.assertNotIn("LifeGameDataSyncParam", params)
        self.assertEqual(params["MaxLife"], 12)
        for path in (*PVP_LIFE.values(), PVP_LIFE_SYNC, PVP_REFS["LifeRef"][1:]):
            self.assertNotIn(path, names)   # never the player's own Life files
        for path in out:
            if path.startswith(("Life/", "Component/LifeParam/")):
                doc = byml.loads(out[path])
                self.assertNotIn(byml.UInt(EXT_PLAYER), list(doc.values()), path)
        self.assertIn(PVP_ATTACK, names)  # option i: the player's AttackParam rows
        # Row 383: a hit on it plays an enemy's hit effect + sound (the game's HitEffect/HitSound tables pick their
        # row by HitSetting: an enemy's slash `ダメージ`, not Link's hurt `被ダメージ`); the player's params kept.
        react = byml.loads(out[pvp_ref("ReactionRef", actor)[1:]])
        self.assertEqual(react["R"], 1)
        self.assertEqual(react["ExtendedSettings"]["HitSetting"],
                         {"$type": "game__reaction__HitSettingParam", "IsFollowAffiliation": False,
                          "HitReactionUserNameEffect": "Enemy", "HitReactionUserNameSound": "Enemy"})
        self.assertNotIn(PVP_REFS["ReactionRef"][1:], names)  # never the player's own Reaction file
        sender, client_paths = build.attention_paths(actor)
        self.assertEqual(comps["AttentionSenderRef"], "?" + sender)
        self.assertEqual(byml.loads(out[sender]), {"ClientList": [
            "Work/Attention/ClientParam/CoopPuppet_Child_Pvp_LockOn.game__attention__ClientParam.gyml",
            "Work/Attention/ClientParam/CoopPuppet_Child_Pvp_AutoAim.game__attention__ClientParam.gyml"]})
        self.assertEqual(byml.loads(out[client_paths["LockOn"]]), clients["LockOn"])
        self.assertNotIn("Attention/ClientParam/EnemyCommon_LockOn.game__attention__ClientParam.bgyml", names)
        # Its body: the Tgt sensor only, never the Atk receipt, ForArea or the attack body.
        cs = byml.loads(out[build.body_paths(actor)[1]])
        self.assertEqual([e["Name"] for e in cs["CColSensorNamePathAry"]], ["Tgt"])
        self.assertEqual([e["Name"] for e in cs["ControllerSensorNamePathAry"]], ["Tgt"])
        self.assertEqual([e["Name"] for e in cs["RigidBodySensorNamePathAry"]], ["Body_Tgt"])
        self.assertEqual([e["AliasSensor"] for e in cs["AliasSensorList"]], ["Tgt"])
        # Row 383: the target sensor and its collection are its own, on an enemy's layer and mask (the game's
        # PhiveConfig never pairs PlayerAttack with the Player layer, so the player's own was never hit).
        tgt_path = "Phive/RigidBodySensorParam/CoopPuppet_Child_Pvp_Tgt_Player_Tgt_Body.phive__RigidBodySensorParam.bgyml"
        col_path = ("Phive/ContactCollectionSensorParam/CoopPuppet_Child_Pvp_Tgt_PlayerReceipt"
                    ".phive__ContactCollectionSensorParam.bgyml")
        self.assertEqual(cs["RigidBodySensorNamePathAry"][0]["FilePath"], build.native_copy._work(tgt_path))
        self.assertEqual(cs["CColSensorNamePathAry"][0]["FilePath"], build.native_copy._work(col_path))
        tgt = byml.loads(out[tgt_path])
        self.assertEqual((tgt["LayerSensor"], tgt["EnableLayerHitMask"]), ("Enemy", "EnemyReceipt"))
        self.assertEqual(byml.loads(out[col_path])["LayerHitMask"], "EnemyReceipt")
        for p in ("Phive/ContactCollectionSensorParam/PlayerAttackReceipt.phive__ContactCollectionSensorParam.bgyml",
                  "Phive/RigidBodySensorParam/Player_Atk_AtkPlayerBody.phive__RigidBodySensorParam.bgyml",
                  "Phive/RigidBodyControllerSensorParam/Atk.phive__RigidBodyControllerSensorParam.bgyml"):
            self.assertNotIn(p, names)
        # Never on the copy (5.1).
        for k in ("PlayerRef", "ActorNameRef", "PlayerCameraTargetRef", "DeathRef", "ConditionRef", "ChemicalRef"):
            self.assertNotIn(k, comps)

    def test_pack_pvp_off_is_byte_for_byte(self):
        members = with_pvp(fake_player_pack("Child"))
        plain = build.build_pack(members, "Child")
        self.assertEqual(plain, build.build_pack(members, "Child", pvp=None))
        comps = byml.loads(plain[1])["Components"]
        for k in tuple(PVP_REFS) + ("AttentionSenderRef", "GameParameterTableRef"):
            self.assertNotIn(k, comps)
        self.assertFalse([n for n in plain[2] if n.startswith("GameParameter/")])   # row 481: PvP copies only
        self.assertEqual(comps["PhysicsRef"], "?" + build.cloth_paths("CoopPuppet_Child")[0])   # the cloth (row 313)
        self.assertEqual([n for n in plain[2] if n.startswith(("Phive/", "GameBalance/", "Attention/"))
                          and "Cloth" not in n], [build.cloth_paths("CoopPuppet_Child")[1]])
        # --puppet-body alone: still no sensor.
        _, _, names, _ = build.build_pack(members, "Child", body=True)
        self.assertFalse([n for n in names if "Sensor" in n])

    def test_pack_pvp_checks(self):
        clients = build.attention_clients(fake_attention_pack())
        self.assertIsNone(build.attention_clients({}))
        no_life = with_pvp(fake_player_pack("Child"))
        del no_life[PVP_REFS["LifeRef"][1:]]
        with self.assertRaises(build.BuildError):
            build.build_pack(no_life, "Child", actor="CoopPuppet_Child_Pvp", pvp=clients)
        no_tgt = with_body(fake_player_pack("Child"))  # a ControllerSet with no Tgt receipt
        with self.assertRaises(build.BuildError):
            build.build_pack(no_tgt, "Child", actor="CoopPuppet_Child_Pvp", pvp=clients)

    def test_carry_as(self):
        # Ruto's carried pose on the young copies: the copy's own AS root names Ruto's clip for Eaten's two clips.
        raw = fake_asb()
        out = asb_carry.carry_as(raw)
        self.assertIsNotNone(out)
        changed = [i for i in range(len(raw)) if raw[i] != out[i]]
        allowed = set(range(asb_carry.POOL_SIZE_AT, asb_carry.POOL_SIZE_AT + 4)) | set(range(0x90, 0x98))
        self.assertTrue(set(changed) <= allowed)  # only the pool size and the two clip fields; nothing moves
        new = asb_carry.string_offset(out, "Act_LiftRest_Wait")
        self.assertEqual(new, struct.unpack_from("<I", raw, asb_carry.POOL_SIZE_AT)[0])  # at the old pool's end
        self.assertEqual(struct.unpack_from("<I", out, asb_carry.POOL_SIZE_AT)[0], len(out) - 0x80 - 0x40)
        self.assertEqual(struct.unpack_from("<II", out, 0x80 + 0x10), (new, new))
        # The command name and every other string are where they were.
        self.assertEqual(asb_carry.string_offset(out, "Eaten"), asb_carry.string_offset(raw, "Eaten"))
        self.assertEqual(struct.unpack_from("<I", out, 0x80)[0], asb_carry.string_offset(raw, "Eaten"))
        # Anything not as expected: None (the copy keeps the game's Eaten).
        self.assertIsNone(asb_carry.carry_as(fake_asb(version=0x417)))
        self.assertIsNone(asb_carry.carry_as(raw + b"\0"))  # the pool is not the last section
        self.assertIsNone(asb_carry.carry_as(fake_asb(strings=("Root", "Eaten", "Eaten_F", "Wait"), refs=("Eaten_F",))))
        self.assertIsNone(asb_carry.carry_as(fake_asb(refs=("Eaten_F", "Eaten_B", "Eaten_F"))))  # named twice
        self.assertIsNone(asb_carry.carry_as(b"not an AS"))
        # "Eaten_F" inside "XEaten_F" is no match: whole strings only.
        self.assertIsNone(asb_carry.string_offset(fake_asb(strings=("Root", "Eaten", "XEaten_F", "Eaten_B", "Eaten_F")),
                                                  "Eaten_Q"))
        # Ruto's clip already in the pool: reused, nothing appended.
        have = fake_asb(strings=("Root", "Eaten", "Eaten_F", "Eaten_B", "Act_LiftRest_Wait"))
        self.assertEqual(len(asb_carry.carry_as(have)), len(have))

    def test_retarget_skeleton(self):
        # puppet-carry-0121: Ruto's model as `Npc_Zora_ZU_Ruto_Child_Animation.Skeleton.bfres`, set as the game's
        # Skeleton files: model "Skeleton" (its dictionary key too, reference bit 1, children 0/1), file name
        # "<project>.Skeleton", counts 0; nothing else changes (same length, the same bytes outside the names).
        raw = fake_fres()
        out = asb_carry.retarget_skeleton(raw)
        self.assertEqual(len(out), len(raw))

        def name(r, at):
            n = struct.unpack_from("<H", r, at)[0]
            return r[at + 2:at + 2 + n].decode()
        self.assertEqual(name(out, struct.unpack_from("<Q", out, 0xF8)[0]), "Skeleton")
        self.assertEqual(name(out, struct.unpack_from("<Q", out, 0x20)[0]), "Npc_Zora_ZU_Ruto_Child_Animation.Skeleton")
        self.assertEqual(struct.unpack_from("<IHH", out, 0x198 + 0x18), (1, 0, 1))   # as Enemy_Stalchild's
        self.assertEqual(struct.unpack_from("<HHHH", out, 0xF0 + 0x68), (0, 0, 0, 1))
        changed = [i for i in range(len(raw)) if raw[i] != out[i]]
        self.assertTrue(all(i >= 0x200 or 0x1B0 <= i < 0x1B8 or 0x158 <= i < 0x15E for i in changed), changed)
        self.assertEqual(asb_carry.dict_ref_bit("Skeleton"), 1)
        self.assertEqual(asb_carry.dict_ref_bit("Npc_Zora_ZU_Ruto_Child"), 2)   # (Ruto's own file: 2)
        # Not shaped as expected: no skeleton (then no carry twins, Link's own Eaten).
        self.assertIsNone(asb_carry.retarget_skeleton(b"not a model" * 40))
        self.assertIsNone(asb_carry.retarget_skeleton(fake_fres(models=2)))
        self.assertIsNone(asb_carry.retarget_skeleton(fake_fres(name_refs=3)))   # the name is used elsewhere too
        self.assertIsNone(asb_carry.retarget_skeleton(fake_fres(model="Npc")))    # "Skeleton" does not fit
        self.assertIsNone(asb_carry.retarget_skeleton(fake_fres(file_name="Short.bfres")))

    def test_pack_liftable_carry(self):
        # With the carry AS made, the young puppet's ASRef is the carry root and its AnimationParam adds Ruto's
        # animations, retargeted (as the game's own child Epona); adult and skin puppets keep theirs.
        lift = build.liftable_param(fake_ruto_pack())
        members = fake_player_pack("Child")
        pack, ap, names, _ = build.build_pack(members, "Child", liftable=lift, carry=True)
        comps = byml.loads(ap)["Components"]
        self.assertEqual(comps["ASRef"], "?" + asb_carry.CARRY_AS)
        own = asb_carry.carry_animation_path("CoopPuppet_Child")
        self.assertEqual(comps["AnimationRef"], "?" + own)
        anim = byml.loads(sarc.read(pack)[own])
        self.assertIn({"IsRetarget": True, "ModelProjectName": asb_carry.RUTO_ANIMATION}, anim["AnimationResources"])
        self.assertEqual(anim["A"], [])  # the player's own fields kept
        # The player's own AnimationParam file is not changed.
        src = "Component/AnimationParam/P.engine__component__AnimationParam.bgyml"
        self.assertEqual(byml.loads(sarc.read(pack)[src]), {"A": []})
        # No carry (the AS could not be made): as before, Link's own Eaten.
        _, plain_ap, _, _ = build.build_pack(members, "Child", liftable=lift)
        self.assertNotEqual(byml.loads(plain_ap)["Components"]["ASRef"], "?" + asb_carry.CARRY_AS)
        # A skin's own AS wins (its clips are retargeted on its own skeleton): no carry there.
        _, skin_ap, _, _ = build.build_pack(members, "Child", liftable=lift, carry=True, as_ref="AS/CoopSkin_X_Child.root.asb")
        self.assertEqual(byml.loads(skin_ap)["Components"]["ASRef"], "?AS/CoopSkin_X_Child.root.asb")
        # Adult: lifted (build-carry-any-age-0144), never the carried pose (asb_carry.CARRY_VARIANTS).
        adult = fake_player_pack("Adult")
        self.assertEqual(build.build_pack(adult, "Adult", liftable=lift, carry=True),
                         build.build_pack(adult, "Adult", liftable=lift))
        # Carry without liftable does nothing.
        self.assertEqual(build.build_pack(members, "Child", carry=True), build.build_pack(members, "Child"))

    def test_carry_and_pvp_copies_keep_the_retargeted_clips(self):
        # Row 285: in their cutscene a puppet plays its own clips (no pose is written), and a character's puppet whose
        # clips were not retargeted stood on Link's legs under the character's hips: in the air. Every copy of the
        # young puppet keeps the retargeted sets the Character Select mod gives: the carry copy's own AnimationParam
        # (asb_carry) adds Ruto's to them, and the _Pvp copy has both.
        members = fake_player_pack("Child")
        src = "Component/AnimationParam/P.engine__component__AnimationParam.bgyml"
        sets = [{"IsRetarget": True, "ModelProjectName": f"Player_Child_{s}_Animation"} for s in ("Demo", "01", "04")]
        members = {**with_pvp(members, "Child"), src: byml.dumps({"AnimationResources": sets})}
        lift = build.liftable_param(fake_ruto_pack())
        clients = build.attention_clients(fake_attention_pack())
        name = "CoopPuppet_Child_C008"
        for actor, pvp in ((name, None), (build.quiet_name(name), None), (build.pvp_name(name), clients)):
            pack, ap, _, _ = build.build_pack(members, "Child", actor=actor, project="Player_Child_C008",
                                              liftable=lift, carry=True, pvp=pvp)
            own = asb_carry.carry_animation_path(actor)
            self.assertEqual(byml.loads(ap)["Components"]["AnimationRef"], "?" + own)
            got = byml.loads(sarc.read(pack)[own])["AnimationResources"]
            self.assertEqual(got[:len(sets)], sets, actor)
            self.assertTrue(all(r.get("IsRetarget") is True for r in got), actor)
        # No carry: the pack's AnimationParam is the mod's, unchanged.
        pack, _, _, _ = build.build_pack(members, "Child", actor="CoopPuppet_Child_C008", project="Player_Child_C008")
        self.assertEqual(byml.loads(sarc.read(pack)[src])["AnimationResources"], sets)

    def test_pack_carry_and_pvp_together(self):
        # Lift-young (carry) and PvP on real bodies on one copy: the young _Pvp copy gets Ruto's LiftableRef and
        # carried pose AND the PvP pieces; the adult _Pvp copy gets the PvP pieces and is never liftable.
        lift = build.liftable_param(fake_ruto_pack())
        clients = build.attention_clients(fake_attention_pack())
        young = with_pvp(fake_player_pack("Child"), "Child")
        actor = build.pvp_name("CoopPuppet_Child")
        pack, ap, names, _ = build.build_pack(young, "Child", actor=actor, liftable=lift, carry=True, pvp=clients)
        out = sarc.read(pack)
        comps = byml.loads(ap)["Components"]
        own = build.liftable_path(actor, lift[0])
        self.assertEqual(comps["LiftableRef"], "?" + own)
        self.assertIn(own, names)
        self.assertEqual(comps["ASRef"], "?" + asb_carry.CARRY_AS)
        self.assertEqual(comps["AnimationRef"], "?" + asb_carry.carry_animation_path(actor))
        for k in PVP_REFS:
            self.assertEqual(comps[k], pvp_ref(k, actor))
        self.assertEqual(comps["AttentionSenderRef"], "?" + build.attention_paths(actor)[0])
        self.assertIn(PVP_ATTACK, names)
        cs = byml.loads(out[build.body_paths(actor)[1]])
        self.assertEqual([e["Name"] for e in cs["CColSensorNamePathAry"]], ["Tgt"])
        # Each side's own pieces are the same as with that switch alone.
        _, pvp_only, _, _ = build.build_pack(young, "Child", actor=actor, pvp=clients)
        _, lift_only, _, _ = build.build_pack(young, "Child", actor=actor, liftable=lift, carry=True)
        pvp_only, lift_only = byml.loads(pvp_only)["Components"], byml.loads(lift_only)["Components"]
        for k in (*PVP_REFS, "AttentionSenderRef", "PhysicsRef"):
            self.assertEqual(comps[k], pvp_only[k], k)
        for k in ("LiftableRef", "ASRef", "AnimationRef"):
            self.assertEqual(comps[k], lift_only[k], k)
        # Adult (build-carry-any-age-0144): the PvP pieces and the lift (every age is lifted), never the carried pose
        # (asb_carry.CARRY_VARIANTS: Ruto's clip is retargeted on the young skeleton only).
        adult = with_pvp(fake_player_pack("Adult"), "Adult")
        a_actor = build.pvp_name("CoopPuppet_Adult")
        both = build.build_pack(adult, "Adult", actor=a_actor, liftable=lift, carry=True, pvp=clients)
        self.assertEqual(both, build.build_pack(adult, "Adult", actor=a_actor, liftable=lift, pvp=clients))
        a_comps = byml.loads(both[1])["Components"]
        self.assertEqual(a_comps["LiftableRef"],
                         "?" + build.liftable_path(a_actor, lift[0]))
        self.assertNotEqual(a_comps.get("ASRef"), "?" + asb_carry.CARRY_AS)
        a_pvp_only = byml.loads(build.build_pack(adult, "Adult", actor=a_actor, pvp=clients)[1])["Components"]
        self.assertEqual(a_comps.get("ASRef"), a_pvp_only.get("ASRef"))
        for k in PVP_REFS:
            self.assertEqual(a_comps[k], pvp_ref(k, a_actor))

    def test_puppet_body_checks(self):
        pc = {"PhysicsRef": "?Component/Physics/P.engine__component__PhysicsParam.bgyml"}
        with self.assertRaises(build.BuildError):  # the made-up pack's physics has no ControllerSet
            build.puppet_body(fake_player_pack("Child"), pc, "CoopPuppet_Child")
        with self.assertRaises(build.BuildError):
            build.puppet_body(with_body(fake_player_pack("Child")), {}, "CoopPuppet_Child")
        members = with_body(fake_player_pack("Child"))
        cc = "Phive/CharacterControllerParam/PBase.phive__CharacterControllerParam.bgyml"
        members[cc] = byml.dumps({"UserContactCollectionName": "Nothing"})
        with self.assertRaises(build.BuildError):
            build.puppet_body(members, pc, "CoopPuppet_Child")
        members = with_body(fake_player_pack("Child"))
        del members["Phive/CharacterControllerParam/PBase.phive__CharacterControllerParam.bgyml"]
        del members["Phive/CharacterControllerParam/PC.phive__CharacterControllerParam.bgyml"]
        with self.assertRaises(build.BuildError):
            build.puppet_body(members, pc, "CoopPuppet_Child")

    def test_merged_files_get_the_whole_chains_entry(self):
        # crash-0116-a: the game parses a param in a heap of its size-table entry, sized for that one file. A file
        # we merge from a `$parent` chain gets the sum of the chain's entries (with the top file's alone the child
        # body's character controller, Player_Child's merged with Player's, crashed GeneralFormatAsync_).
        members = with_body(fake_player_pack("Child"))
        cs, cc = "Phive/ControllerSetParam/", "Phive/CharacterControllerParam/"
        pc_cs, base_cs = cs + "PC.phive__ControllerSetParam.bgyml", cs + "PBase.phive__ControllerSetParam.bgyml"
        pc_cc, base_cc = cc + "PC.phive__CharacterControllerParam.bgyml", cc + "PBase.phive__CharacterControllerParam.bgyml"
        self.assertEqual(build.chain_paths(members, pc_cs), [pc_cs, base_cs])
        self.assertEqual(build.chain_paths(members, base_cs), [base_cs])
        self.assertEqual(build.chain_paths(members, "Not/In.pack.bgyml"), ["Not/In.pack.bgyml"])
        # The game's entries of the cut-down real files (romfs 1.0.x): Player_Child 6,536 + Player 9,504.
        t = rstb.Rstb(by_name={pc_cc: 6536, base_cc: 9504, pc_cs: 27008, base_cs: 34160})
        self.assertEqual(build.chain_entry(t, build.chain_paths(members, pc_cc), b"x" * 1184), 6536 + 9504)
        self.assertEqual(build.chain_entry(t, build.chain_paths(members, pc_cs), b"x" * 5764), 27008 + 34160)
        # A file without entries, or longer than its chain's room, gets its own bytes and the margin.
        self.assertEqual(build.chain_entry(t, ["Not/In.pack.bgyml"], b"x" * 10), 10 + build.PACK_SIZE_MARGIN)
        self.assertEqual(build.chain_entry(rstb.Rstb(by_name={base_cs: 5}), [base_cs], b"x" * 10),
                         10 + build.PACK_SIZE_MARGIN)
        # Every body file of the puppet merges the chain chain_paths names (its source in puppet_body).
        pc = {"PhysicsRef": "?Component/Physics/P.engine__component__PhysicsParam.bgyml"}
        srcs = {path: src for path, (_, src) in build.puppet_body(members, pc, "CoopPuppet_Child").items()}
        self.assertEqual(srcs[build.body_paths("CoopPuppet_Child")[1]], pc_cs)
        self.assertEqual(srcs[build.body_paths("CoopPuppet_Child")[2]], pc_cc)
        # Ruto's liftable param and EnemyCommon's LockOn client merge an in-pack $parent too.
        ruto = fake_ruto_pack()
        lift = build.liftable_param(ruto)[0]
        self.assertEqual(len(build.chain_paths(ruto, lift)), 2)
        amos = fake_attention_pack()
        self.assertEqual(len(build.chain_paths(amos, build._client_src("LockOn"))), 2)
        self.assertEqual(len(build.chain_paths(amos, build._client_src("AutoAim"))), 1)

    def test_grown_file_gets_room_for_what_it_grew(self):
        # rc17 (crash-age-0130): CoopNative_Adult's ControllerSet is the game's Player one (15,256 bytes, entry
        # 34,160) with longer paths, 15,560 bytes: on 34,160 alone the first adult copy ran out of its parse heap.
        cs = "Phive/ControllerSetParam/Player.phive__ControllerSetParam.bgyml"
        t = rstb.Rstb(by_name={cs: 34160})
        members = {cs: b"x" * 15256}
        grown = 15560 - 15256
        self.assertEqual(build.chain_entry(t, [cs], b"x" * 15560, members),
                         34160 + 2 * grown + build.PACK_SIZE_MARGIN)
        # No longer than the game's files (a merge that dropped keys): their entries, as before.
        self.assertEqual(build.chain_entry(t, [cs], b"x" * 15000, members), 34160)
        self.assertEqual(build.chain_entry(t, [cs], b"x" * 15256, members), 34160)
        # Without the pack the growth is unknown: the old rule.
        self.assertEqual(build.chain_entry(t, [cs], b"x" * 15560), 34160)
        # A merged chain counts every file it holds: 11,188 + 15,256 bytes held, a 15,004-byte merge has not grown.
        pc = "Phive/ControllerSetParam/Player_Child.phive__ControllerSetParam.bgyml"
        t2 = rstb.Rstb(by_name={cs: 34160, pc: 27008})
        both = {cs: b"x" * 15256, pc: b"x" * 11188}
        self.assertEqual(build.chain_entry(t2, [pc, cs], b"x" * 15004, both), 27008 + 34160)
        # Paths outside the pack add no bytes held; with none held nothing is counted as grown.
        self.assertEqual(build.grown_room(members, ["Not/In.pack.bgyml"], b"x" * 99999), 0)
        self.assertEqual(build.grown_room(None, [cs], b"x" * 99999), 0)

    def test_pack_cloth_only(self):
        # Row 313: the puppet's own Physics holds Link's four cloth keys ($parent chain merged) and nothing of his body.
        members = fake_player_pack("Child")
        pack, ap, names, _ = build.build_pack(members, "Child")
        out = sarc.read(pack)
        phys, cs = build.cloth_paths("CoopPuppet_Child")
        self.assertEqual(byml.loads(out[phys]), {"ControllerSetPath": build._work_ref(cs)})
        own = byml.loads(out[cs])
        self.assertEqual(sorted(own), sorted(build.CLOTH_KEYS))   # no InitializerName, character controller, ...
        self.assertEqual(own["Cloth"], [{"FilePath": "Work/Phive/ClothParam/Player_Child.phive__ClothParam.gyml",
                                         "Name": "Default"}])   # from the $parent
        for p in ("Phive/ClothParam/Player_Child.phive__ClothParam.bgyml",
                  "Phive/ClothReaction/Linl_Hat.phive__ClothReaction.bgyml"):
            self.assertIn(p, names)
        self.assertNotIn("Component/Physics/P.engine__component__PhysicsParam.bgyml", names)   # never the player's
        # A character's own cloth file goes into its ClothList.
        out = sarc.read(build.build_pack(members, "Child", cloth_path="Work/Phive/Cloth/Player_Child_CAF.phcl")[0])
        self.assertEqual(byml.loads(out[cs])["ClothList"], [{"Name": "Default",
                                                             "Path": "Work/Phive/Cloth/Player_Child_CAF.phcl"}])
        # A body takes the character's cloth too.
        out = sarc.read(build.build_pack(with_body(members), "Child", body=True,
                                         cloth_path="Work/Phive/Cloth/Player_Child_CAF.phcl")[0])
        self.assertEqual(byml.loads(out[build.body_paths("CoopPuppet_Child")[1]])["ClothList"][0]["Path"],
                         "Work/Phive/Cloth/Player_Child_CAF.phcl")
        # A player without cloth is an error, not a puppet silently without it.
        bad = dict(members)
        bad["Phive/ControllerSetParam/PC.phive__ControllerSetParam.bgyml"] = byml.dumps({"InitializerName": "X"})
        bad["Phive/ControllerSetParam/PBase.phive__ControllerSetParam.bgyml"] = byml.dumps({})
        with self.assertRaises(build.BuildError):
            build.build_pack(bad, "Child")
        self.assertEqual(build.build_pack(bad, "Child", cloth=False)[1],
                         build.build_pack(members, "Child", cloth=False)[1])

    def test_character_cloth_name(self):
        # The mod's names (v0.2.2 romfs): C002 -> CAC, C115 -> CHD; letters A-P are base 16.
        self.assertEqual(build.character_cloth_name("Adult", 2), "Player_Adult_CAC")
        self.assertEqual(build.character_cloth_name("Child", 115), "Player_Child_CHD")
        self.assertEqual(build.character_cloth_name("Child", 255), "Player_Child_CPP")
        with self.assertRaises(build.BuildError):
            build.character_cloth_name("Child", 256)
        seen = []
        self.assertEqual(build.character_cloth("Child", 5, lambda rel: seen.append(rel) or True),
                         "Work/Phive/Cloth/Player_Child_CAF.phcl")
        self.assertEqual(seen, ["Phive/Cloth/Player_Child_CAF.Nin_Ounce_NVN2.bphcl"])
        self.assertIsNone(build.character_cloth("Child", 5, lambda rel: False))

    def test_pack_no_perception(self):
        _, ap, _, _ = build.build_pack(fake_player_pack("Child"), "Child")
        comps = byml.loads(ap)["Components"]
        for k in ("AffiliationRef", "PerceptionEmitterRef"):
            self.assertNotIn(k, comps)
        self.assertEqual(comps["PhysicsRef"], "?" + build.cloth_paths("CoopPuppet_Child")[0])   # the cloth (row 313)
        _, ap, _, _ = build.build_pack(fake_player_pack("Child"), "Child", cloth=False)
        self.assertNotIn("PhysicsRef", byml.loads(ap)["Components"])   # --no-cloth: the pack before row 313

    def test_perception_members_checks(self):
        self.assertIsNone(build.perception_members({}))
        bad = fake_perception_pack()
        bad[build.PERCEPTION_CONTROLLERS] = byml.dumps({"RigidBodies": [1]})
        with self.assertRaises(build.BuildError):
            build.perception_members(bad)
        bad = fake_perception_pack()
        bad[build.PERCEPTION_PHYSICS] = byml.dumps({"ControllerSetPath": "Work/Phive/Other.gyml"})
        with self.assertRaises(build.BuildError):
            build.perception_members(bad)

    def test_pack_sound_user(self):
        members = fake_player_pack("Child")
        pack, _, names, _ = build.build_pack(members, "Child", sound_user="Enemy_X")
        out = sarc.read(pack)
        comps = byml.loads(out["Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"])["Components"]
        own = "Component/SLink/CoopPuppet_Child.engine__component__SLinkParam.bgyml"
        self.assertEqual(comps["SLinkRef"], "?" + own)
        self.assertEqual(byml.loads(out[own]), {"UserName": "Enemy_X"})
        row = build.info_row({"__RowId": "Player_Child", "SLinkUserName": "Player_Child"}, "C", sound_user="Enemy_X")
        self.assertEqual(row["SLinkUserName"], "Enemy_X")
        # Without sound the switch does nothing.
        _, _, names, _ = build.build_pack(members, "Child", sound=False, sound_user="Enemy_X")
        self.assertFalse([n for n in names if "SLink" in n])
        self.assertNotIn("SLinkUserName", build.info_row({"SLinkUserName": "P"}, "C", sound=False, sound_user="E"))

    def test_pack_without_sound(self):
        members = fake_player_pack("Child")
        pack, _, names, _ = build.build_pack(members, "Child", sound=False, effects=False)
        comps = byml.loads(sarc.read(pack)["Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"])["Components"]
        for k in ("SLinkRef", "SoundFootStepRef", "ELinkRef"):
            self.assertNotIn(k, comps)
        # Without sound the effects stay (row 310), and --no-effects leaves them out on their own.
        pack, _, _, _ = build.build_pack(members, "Child", sound=False)
        comps = byml.loads(sarc.read(pack)["Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertIn("ELinkRef", comps)
        self.assertNotIn("SLinkRef", comps)
        self.assertFalse([n for n in names if "SLink" in n or "SoundFootStep" in n])

    def test_no_equipment_fails(self):
        members = fake_player_pack("Child")
        ap = "Actor/Player_Child.engine__actor__ActorParam.bgyml"
        doc = byml.loads(members[ap])
        del doc["Components"]["EquipmentUserRef"]
        members[ap] = byml.dumps(doc)
        with self.assertRaises(build.BuildError):
            build.build_pack(members, "Child")

    def test_equipment_without_table_fails(self):
        members = fake_player_pack("Child")
        for name in ("Player", "Default"):
            p = f"Component/EquipmentUserParam/{name}.game__component__EquipmentUserParam.bgyml"
            doc = byml.loads(members[p])
            doc.pop("BlackboardTableRef")
            members[p] = byml.dumps(doc)
        with self.assertRaises(build.BuildError):
            build.build_pack(members, "Child")

    def test_missing_parent_fails(self):
        members = fake_player_pack("Child")
        del members["Actor/Player_Base.engine__actor__ActorParam.bgyml"]
        with self.assertRaises(build.BuildError):
            build.build_pack(members, "Child")

    def test_tool_hash(self):
        # The same files and hash as launch_test.ps1 (Get-PuppetToolHash): both sides agree.
        d = tempfile.mkdtemp(prefix="puppet_pack_hash_")
        try:
            # (v.json: the data files beside the modules, voice_table.json, are hashed too: row 489)
            for name, data in (("b_c.py", b"print(1)\n"), ("Zeta.py", b"x\r\n"), ("__init__.py", b""), ("a.pyc", b"no"),
                               ("v.json", b"{}\n"), ("n.txt", b"no")):
                with open(os.path.join(d, name), "wb") as f:
                    f.write(data)
            os.mkdir(os.path.join(d, "tests"))
            self.assertEqual(build.tool_hash(d), "9c54e1f73bc80c39d222138a26ef6cb37eb8ec3a3a13d31b38456050d565c3bc")
        finally:
            shutil.rmtree(d, ignore_errors=True)
        self.assertEqual(len(build.tool_hash()), 64)  # the tool's own folder

    def test_ref_to_member(self):
        self.assertEqual(build.ref_to_member("?Component/X.bgyml"), "Component/X.bgyml")
        self.assertEqual(build.ref_to_member("Work/Component/X.gyml"), "Component/X.bgyml")
        self.assertIsNone(build.ref_to_member(3))

    def test_info_rows(self):
        rows = [{"__RowId": "B"}, {"__RowId": "D"}]
        player = {"__RowId": "Player_Child", "ActorName": "Player", "ELinkUserName": "Player",
                  "SLinkUserName": "Player_Child", "CalcRadius": 20.0, "FmdbName": "Player_Child"}
        new = build.info_row(player, "C")
        self.assertEqual(new["FmdbName"], "Player_Child")
        self.assertNotIn("ActorName", new)
        self.assertEqual(new["ELinkUserName"], "Player")  # the effect user (row 310)
        self.assertNotIn("ELinkUserName", build.info_row(player, "C", effects=False))
        self.assertEqual(new["SLinkUserName"], "Player_Child")  # the sound user (issue 131)
        self.assertNotIn("SLinkUserName", build.info_row(player, "C", sound=False))
        self.assertEqual(new["CalcRadius"], 100000.0)
        out = build.upsert_rows(rows, [new, {"__RowId": "A"}])
        self.assertEqual([r["__RowId"] for r in out], ["A", "B", "C", "D"])
        again = build.upsert_rows(out, [new])
        self.assertEqual(len(again), 4)

    def test_stand_in(self):
        # Issue 85: a projectile copy's stand-in is the shootable's model only.
        seed = {"Components": {
            "ModelInfoRef": "?Component/ModelInfo/Seed.engine__component__ModelInfo.bgyml",
            "LODRef": "?Component/LODParam/Shared.engine__component__LODParam.bgyml",
            "PhysicsRef": "?Component/Physics/Seed.engine__component__PhysicsParam.bgyml",
            "ShootableRef": "?Component/ShootableParam/Seed.game__component__ShootableParam.bgyml",
            "ELinkRef": "?Component/ELink/Seed.engine__component__ELinkParam.bgyml",
            "AttackRef": "?GameBalance/AttackParam/Seed.game__gamebalance__AttackParam.bgyml",
        }}
        members = {
            "Actor/Shootable_DekuSeed.engine__actor__ActorParam.bgyml": byml.dumps(seed),
            "Component/ModelInfo/Seed.engine__component__ModelInfo.bgyml": byml.dumps({"FmdbName": "Seed"}),
            "Component/LODParam/Shared.engine__component__LODParam.bgyml": byml.dumps({}),
            "Component/Physics/Seed.engine__component__PhysicsParam.bgyml": byml.dumps({}),
            "Component/ShootableParam/Seed.game__component__ShootableParam.bgyml": byml.dumps({}),
        }
        pack, ap, names = build.build_stand_in(members, "Shootable_DekuSeed", "CoopShot_Seed")
        comps = byml.loads(ap)["Components"]
        self.assertEqual(comps["ModelInfoRef"], seed["Components"]["ModelInfoRef"])
        for k in ("PhysicsRef", "ShootableRef", "ELinkRef", "AttackRef"):
            self.assertNotIn(k, comps)
        self.assertEqual(comps["ActorLogicNodeRef"], build.FIXED_COMPONENTS["ActorLogicNodeRef"])
        self.assertEqual(names, ["Actor/CoopShot_Seed.engine__actor__ActorParam.bgyml",
                                 "Component/LODParam/Shared.engine__component__LODParam.bgyml",
                                 "Component/ModelInfo/Seed.engine__component__ModelInfo.bgyml"])
        self.assertEqual(sorted(sarc.read(pack)), names)
        row = build.stand_in_row({"__RowId": "Shootable_DekuSeed", "ActorName": "Item_DekuSeed",
                                  "ELinkUserName": "Shootable_DekuSeed", "SLinkUserName": "Shootable_DekuSeed",
                                  "FmdbName": "Item_Shootable_DekuSeed"}, "CoopShot_Seed")
        self.assertEqual(row["FmdbName"], "Item_Shootable_DekuSeed")
        for k in ("ActorName", "ELinkUserName", "SLinkUserName"):
            self.assertNotIn(k, row)
        self.assertEqual(row["CalcRadius"], 100000.0)  # calculated wherever it is, as the puppet
        self.assertEqual(row["__RowId"], "CoopShot_Seed")
        with self.assertRaises(build.BuildError):
            build.make_stand_in_param({"PhysicsRef": "x"})
        # The hook's CoopSpawn::StandIn makes these same ones.
        self.assertEqual([n for _, n in build.STAND_INS],
                         ["CoopShot_Seed", "CoopShot_Arrow", "CoopShot_Hook", "CoopShot_HookLong",
                          "CoopShot_Lure", "CoopShot_SinkingLure", "CoopShot_Bomb",
                          "CoopShot_Bombchu", "CoopShot_Boomerang", "CoopRide_Epona", "CoopShotFx_Seed", "CoopShotFx_Arrow",
                          "CoopShotTrail_Seed"])

    def test_field_stand_in_is_the_fields_effect_user_only(self):
        # Row 343: another player's Din's Fire dome is a stand-in with ExpandFireField's ELink user and its LOD;
        # none of the field's AI, physics, sensor, attack, chemical or shootable (it would burn and hit here).
        field = {"Components": {
            "AIInfoRef": "?AI/AIInfo/ExpandFireField.engine__actor__AIInfo.bgyml",
            "ChemicalRef": "?Component/ChemicalParam/ExpandFireField.game__component__ChemicalParam.bgyml",
            "ELinkRef": "?Component/ELink/ExpandFireField.engine__component__ELinkParam.bgyml",
            "LODRef": "?Component/LODParam/Default.engine__component__LODParam.bgyml",
            "PhysicsRef": "?Component/Physics/ExpandFireField.engine__component__PhysicsParam.bgyml",
            "SensorHitRef": "?Component/SensorHitParam/ExplosionActorCommon.game__component__SensorHitParam.bgyml",
            "ShootableRef": "?Component/ShootableParam/ExpandFireField.game__component__ShootableParam.bgyml",
            "XLinkRef": "?Component/XLink/ActorBasic.engine__component__XLinkParam.bgyml",
        }}
        members = {
            "Actor/ExpandFireField.engine__actor__ActorParam.bgyml": byml.dumps(field),
            "Component/ELink/ExpandFireField.engine__component__ELinkParam.bgyml":
                byml.dumps({"UserName": "ExpandFireField"}),
            "Component/LODParam/Default.engine__component__LODParam.bgyml": byml.dumps({}),
            "Component/Physics/ExpandFireField.engine__component__PhysicsParam.bgyml": byml.dumps({}),
            "AI/AIInfo/ExpandFireField.engine__actor__AIInfo.bgyml": byml.dumps({}),
        }
        self.assertEqual(build.FIELD_STAND_INS, (("CoopFx_DinFire", "ExpandFireField"),))  # CoopSpawn::CastFieldStandIn
        pack, ap, names = build.build_field_stand_in(members, "ExpandFireField", "CoopFx_DinFire")
        comps = byml.loads(ap)["Components"]
        self.assertEqual(comps["ELinkRef"], field["Components"]["ELinkRef"])
        for k in ("AIInfoRef", "ChemicalRef", "PhysicsRef", "SensorHitRef", "ShootableRef", "ModelInfoRef"):
            self.assertNotIn(k, comps)
        self.assertEqual(comps["ActorLogicNodeRef"], build.FIXED_COMPONENTS["ActorLogicNodeRef"])
        self.assertEqual(names, ["Actor/CoopFx_DinFire.engine__actor__ActorParam.bgyml",
                                 "Component/ELink/ExpandFireField.engine__component__ELinkParam.bgyml",
                                 "Component/LODParam/Default.engine__component__LODParam.bgyml"])
        self.assertEqual(sorted(sarc.read(pack)), names)
        row = build.impact_row({"__RowId": "ExpandFireField", "ActorName": "ExpandFireField",
                                "ELinkUserName": "ExpandFireField", "FmdbName": "x"},
                               "CoopFx_DinFire", "ExpandFireField", None)
        self.assertEqual(row["ELinkUserName"], "ExpandFireField")
        self.assertNotIn("ActorName", row)
        self.assertEqual(row["__RowId"], "CoopFx_DinFire")
        with self.assertRaises(build.BuildError):
            build.build_field_stand_in({"Actor/X.engine__actor__ActorParam.bgyml": byml.dumps({"Components": {}})},
                                       "X", "CoopFx_X")

    def test_effect_stand_in_keeps_the_shootables_xlink_users(self):
        # Issue 166: the hook plays the shootable's hit effect on this copy with the game's own
        # emit, so the copy keeps the shootable's ELink/SLink/XLink params and user names. No AI.
        seed = {"Components": {
            "ModelInfoRef": "?Component/ModelInfo/Seed.engine__component__ModelInfo.bgyml",
            "PhysicsRef": "?Component/Physics/Seed.engine__component__PhysicsParam.bgyml",
            "ELinkRef": "?Component/ELink/Seed.engine__component__ELinkParam.bgyml",
            "SLinkRef": "?Component/SLink/Seed.engine__component__SLinkParam.bgyml",
            "XLinkRef": "?Component/XLink/Seed.engine__component__XLinkParam.bgyml",
            "AIInfoRef": "?AI/AIInfo/Seed.engine__actor__AIInfo.bgyml",
            "AttackRef": "?GameBalance/AttackParam/Seed.game__gamebalance__AttackParam.bgyml",
            "ShootableRef": "?Component/ShootableParam/Seed.game__component__ShootableParam.bgyml",
            "SensorRef": "?Component/Sensor/Seed.engine__component__SensorParam.bgyml",
            "LifeRef": "?Component/Life/Seed.game__component__LifeParam.bgyml",
        }}
        members = {
            "Actor/Shootable_DekuSeed.engine__actor__ActorParam.bgyml": byml.dumps(seed),
            "Component/ModelInfo/Seed.engine__component__ModelInfo.bgyml": byml.dumps({"FmdbName": "Seed"}),
            "Component/Physics/Seed.engine__component__PhysicsParam.bgyml": byml.dumps({}),
            "Component/ELink/Seed.engine__component__ELinkParam.bgyml": byml.dumps({"UserName": "Shootable_DekuSeed"}),
            "Component/SLink/Seed.engine__component__SLinkParam.bgyml": byml.dumps({"UserName": "Shootable_DekuSeed"}),
            "Component/XLink/Seed.engine__component__XLinkParam.bgyml": byml.dumps({}),
        }
        self.assertEqual(build.STAND_IN_XLINK, ("CoopShotFx_Seed", "CoopShotFx_Arrow", "CoopShotTrail_Seed",
                                                "CoopShot_Hook", "CoopShot_HookLong", "CoopShot_Boomerang"))
        # design-trial-weapon-looks-0144 P5: the tip and boomerang stand-ins keep the shootable's own effect user
        # (a copy wears its thrower's Coop_Look_* keys), still nothing that can hit or move by itself.
        for src, name in (("Shootable_Hook", "CoopShot_Hook"), ("Weapon_Boomerang", "CoopShot_Boomerang")):
            _, tip_ap, _ = build.build_stand_in(
                {f"Actor/{src}.engine__actor__ActorParam.bgyml": byml.dumps(seed)}, src, name)
            tip = byml.loads(tip_ap)["Components"]
            self.assertEqual(tip["ELinkRef"], seed["Components"]["ELinkRef"])
            for k in ("PhysicsRef", "AIInfoRef", "AttackRef", "ShootableRef", "SensorRef", "LifeRef"):
                self.assertNotIn(k, tip)
            tip_row = build.stand_in_row({"__RowId": src, "ActorName": src, "ELinkUserName": "U"}, name)
            self.assertEqual(tip_row["ELinkUserName"], "U")
            self.assertNotIn("ActorName", tip_row)
        pack, ap, names = build.build_stand_in(members, "Shootable_DekuSeed", "CoopShotFx_Seed")
        comps = byml.loads(ap)["Components"]
        for k in ("ModelInfoRef", "ELinkRef", "XLinkRef"):
            self.assertEqual(comps[k], seed["Components"][k])
        # Its sound user is the shared ReactionHit (the wall-hit sounds), in its own SLink param.
        self.assertEqual(comps["SLinkRef"], "?" + build.slink_path("CoopShotFx_Seed"))
        for k in ("PhysicsRef", "AIInfoRef", "AttackRef", "ShootableRef", "SensorRef", "LifeRef"):
            self.assertNotIn(k, comps)
        # Nothing that can hit, be hit, sense or move by itself: only the model, the xlink users and
        # the shared defaults. (The copy stands where the owner's shot hit an enemy or a switch.)
        self.assertEqual(set(comps), set(build.STAND_IN_COMPONENTS) & set(seed["Components"])
                         | set(build.STAND_IN_XLINK_COMPONENTS) | set(build.FIXED_COMPONENTS))
        files = sarc.read(pack)
        self.assertIn("Component/ELink/Seed.engine__component__ELinkParam.bgyml", files)
        self.assertIn("Component/XLink/Seed.engine__component__XLinkParam.bgyml", files)
        self.assertEqual(byml.loads(files[build.slink_path("CoopShotFx_Seed")]), {"UserName": "ReactionHit"})
        self.assertFalse([n for n in names if n.startswith("AI/")])
        self.assertEqual(build.STAND_IN_SLINK_USER, {"CoopShotFx_Seed": "ReactionHit",
                                                     "CoopShotFx_Arrow": "ReactionHit", "CoopShotTrail_Seed": "ReactionHit"})
        # The plain stand-in of the same shootable is unchanged: the shared XLink param, no users.
        _, plain, _ = build.build_stand_in(members, "Shootable_DekuSeed", "CoopShot_Seed")
        plain = byml.loads(plain)["Components"]
        self.assertEqual(plain["XLinkRef"], build.FIXED_COMPONENTS["XLinkRef"])
        self.assertNotIn("ELinkRef", plain)
        source_row = {"__RowId": "Shootable_DekuSeed", "ActorName": "Item_DekuSeed",
                      "ELinkUserName": "Shootable_DekuSeed", "SLinkUserName": "Shootable_DekuSeed"}
        row = build.stand_in_row(source_row, "CoopShotFx_Seed")
        self.assertEqual(row["ELinkUserName"], "Shootable_DekuSeed")
        self.assertEqual(row["SLinkUserName"], "ReactionHit")
        self.assertNotIn("ActorName", row)
        self.assertEqual(row["__RowId"], "CoopShotFx_Seed")
        self.assertNotIn("ELinkUserName", build.stand_in_row(source_row, "CoopShot_Seed"))

    def test_seed_stand_in_plays_its_tail(self):
        # Issue 198 (row 8): with the impacts' AI template the trail stand-in is CoopShotFx_Seed (the seed's
        # ELink, SLink and XLink, the shared ReactionHit sound user) plus an AI root that plays the seed's Tail.
        from puppet_pack import ainb
        seed = {"Components": {
            "ModelInfoRef": "?Component/ModelInfo/Seed.engine__component__ModelInfo.bgyml",
            "ELinkRef": "?Component/ELink/Seed.engine__component__ELinkParam.bgyml",
            "SLinkRef": "?Component/SLink/Seed.engine__component__SLinkParam.bgyml",
            "XLinkRef": "?Component/XLink/Seed.engine__component__XLinkParam.bgyml",
        }}
        members = {
            "Actor/Shootable_DekuSeed.engine__actor__ActorParam.bgyml": byml.dumps(seed),
            "Component/ModelInfo/Seed.engine__component__ModelInfo.bgyml": byml.dumps({"FmdbName": "Seed"}),
        }
        self.assertEqual(list(build.STAND_IN_EFFECTS), ["CoopShotTrail_Seed"])
        pack, ap, names = build.build_stand_in(members, "Shootable_DekuSeed", "CoopShotTrail_Seed",
                                               fake_emit_ainb())
        comps = byml.loads(ap)["Components"]
        _, fx_ap, _ = build.build_stand_in(members, "Shootable_DekuSeed", "CoopShotFx_Seed", fake_emit_ainb())
        fx = byml.loads(fx_ap)["Components"]
        self.assertEqual(comps["ModelInfoRef"], seed["Components"]["ModelInfoRef"])
        self.assertEqual(comps["XLinkRef"], fx["XLinkRef"])
        self.assertEqual(comps["SLinkRef"], "?" + build.slink_path("CoopShotTrail_Seed"))
        self.assertEqual(comps["ELinkRef"],
                         "?Component/ELink/CoopShotTrail_Seed.engine__component__ELinkParam.bgyml")
        files = sarc.read(pack)
        self.assertEqual(sorted(files), names)
        self.assertEqual(byml.loads(files[comps["ELinkRef"][1:]]), {"UserName": "Shootable_DekuSeed"})
        self.assertEqual(byml.loads(files[comps["SLinkRef"][1:]]), {"UserName": "ReactionHit"})
        self.assertEqual(byml.loads(files[comps["AIInfoRef"][1:]]),
                         {"RootAIRef": "Work/AI/Root/CoopShotTrail_Seed.root.ain"})
        root = files["AI/CoopShotTrail_Seed.root.ainb"]
        self.assertEqual(ainb.describe(root),
                         ("OneShotXLinkSearchAndEmit", "Tail", True, False, "CoopShotTrail_Seed.root"))
        flags, at = ainb.root_flags(root)  # the game's root flag on the root node, and only there
        self.assertEqual([i for i, f in flags.items() if f], [at])
        row = build.stand_in_row({"__RowId": "Shootable_DekuSeed", "ActorName": "Item_DekuSeed",
                                  "ELinkUserName": "Shootable_DekuSeed", "SLinkUserName": "Shootable_DekuSeed"},
                                 "CoopShotTrail_Seed", True)
        self.assertEqual(row["ELinkUserName"], "Shootable_DekuSeed")
        self.assertEqual(row["SLinkUserName"], "ReactionHit")
        self.assertNotIn("ActorName", row)
        # The fallbacks stay as they were: no AI on CoopShot_Seed or CoopShotFx_Seed, even with the template.
        self.assertNotIn("AIInfoRef", fx)
        _, plain, _ = build.build_stand_in(members, "Shootable_DekuSeed", "CoopShot_Seed", fake_emit_ainb())
        self.assertNotIn("AIInfoRef", byml.loads(plain)["Components"])
        self.assertNotIn("ELinkRef", byml.loads(plain)["Components"])
        _, arrow, _ = build.build_stand_in(members, "Shootable_DekuSeed", "CoopShot_Arrow", fake_emit_ainb())
        self.assertNotIn("AIInfoRef", byml.loads(arrow)["Components"])
        self.assertNotIn("ELinkUserName", build.stand_in_row({"ELinkUserName": "x"}, "CoopShot_Arrow", True))

    def test_effect_files_have_the_room_of_the_sources_files(self):
        # forms-pick-342: the trail stand-in's and the impacts' own params were sized as the file and 4 KB (an 84-byte
        # ELinkParam: 4180, where the game's identical one has 5160); CoopShotTrail_Seed was dropped on every create.
        # Each param gets the game's entry of the IMPACT_SOURCE file of its kind (the dump romfs' numbers here); the
        # AI root keeps the template's entry and its bytes.
        src = "Shootable_ScrubBusinessSees"
        ap = f"Actor/{src}.engine__actor__ActorParam.bgyml"
        game = {ap: 9768,
                f"Component/ELink/{src}.engine__component__ELinkParam.bgyml": 5160,
                "Component/SLink/Item_DekuNut.engine__component__SLinkParam.bgyml": 5320,
                f"AI/AIInfo/{src}.engine__actor__AIInfo.bgyml": 5312,
                build.IMPACT_TEMPLATE: 2200}
        members = {p: byml.dumps({"Components": {}} if p == ap else {"UserName": "x"}) for p in game}
        members[build.IMPACT_TEMPLATE] = fake_emit_ainb()
        t = rstb.Rstb()
        for p, n in game.items():
            t.add_new(p, n)
        want = {"ELink/": 5160, "SLink/": 5320, "AIInfo/": 5312, "Actor/": 9768}
        for name, elink, slink, key in build.IMPACTS:
            for path, data in build.impact_files(fake_emit_ainb(), name, elink, slink, key).items():
                with self.subTest(path=path):
                    entry = build.effect_entry(t, path, data, members)
                    if path.endswith(".ainb"):
                        self.assertEqual(entry, max(2200 + len(data), len(data) + build.PACK_SIZE_MARGIN))
                    else:
                        self.assertGreaterEqual(entry, next(n for k, n in want.items() if k in path), path)
        # (no file of that kind in the source: the file and the margin, as before)
        self.assertEqual(build.effect_entry(t, "Component/X/Y.z__X.bgyml", b"12", members),
                         2 + build.PACK_SIZE_MARGIN)

    def test_size_guard_trail_and_impacts(self):
        # pack-size-guard: every file of the seed trail (CoopShotTrail_Seed) and the impacts (CoopHit_*) with an entry
        # has the room the game gives its kind (size_guard), with the source's files given game-like entries; one
        # shrunk to its bytes and 4 KB (their sizing before forms-pick-342) fails.
        from test_size_guard import assert_guarded, game_like
        src = build.IMPACT_SOURCE
        ap = f"Actor/{src}.engine__actor__ActorParam.bgyml"
        members = {p: byml.dumps({"Components": {}} if p == ap else {"UserName": "x"})
                   for p in (ap, f"Component/ELink/{src}.engine__component__ELinkParam.bgyml",
                             "Component/SLink/Item_DekuNut.engine__component__SLinkParam.bgyml",
                             f"AI/AIInfo/{src}.engine__actor__AIInfo.bgyml")}
        members[build.IMPACT_TEMPLATE] = fake_emit_ainb()
        game = {src: members}
        t = game_like(game)
        new = {}
        for name, elink, slink, key in build.IMPACTS:
            new[name] = build.impact_files(fake_emit_ainb(), name, elink, slink, key)
        for name, (elink, key) in build.STAND_IN_EFFECTS.items():
            new[name] = build.effect_files(fake_emit_ainb(), name, elink, None, key)[0]
        for files in new.values():
            for path, data in files.items():
                t.add_new(path, build.effect_entry(t, path, data, members))
        own = [p for files in new.values() for p in files]
        self.assertGreaterEqual(assert_guarded(self, game, game_like(game), new, t, want=own), len(own))

    def test_impact(self):
        # Issue 166: an impact actor plays one xlink key where a copy lands.
        from puppet_pack import ainb
        files = build.impact_files(fake_emit_ainb(), "CoopHit_SeedSpark", "Shootable_DekuSeed", None,
                                   "Hit_AdditionalAttacker")
        comps = byml.loads(files["Actor/CoopHit_SeedSpark.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(comps["ELinkRef"],
                         "?Component/ELink/CoopHit_SeedSpark.engine__component__ELinkParam.bgyml")
        self.assertNotIn("SLinkRef", comps)
        self.assertNotIn("ModelInfoRef", comps)
        self.assertEqual(comps["ActorLogicNodeRef"], build.FIXED_COMPONENTS["ActorLogicNodeRef"])
        self.assertEqual(byml.loads(files[comps["ELinkRef"][1:]]), {"UserName": "Shootable_DekuSeed"})
        info = byml.loads(files[comps["AIInfoRef"][1:]])
        self.assertEqual(info, {"RootAIRef": "Work/AI/Root/CoopHit_SeedSpark.root.ain"})
        self.assertIn("AI/CoopHit_SeedSpark.root.ainb", files)
        self.assertEqual(ainb.describe(files["AI/CoopHit_SeedSpark.root.ainb"]),
                         ("OneShotXLinkSearchAndEmit", "Hit_AdditionalAttacker", True, False,
                          "CoopHit_SeedSpark.root"))
        sound = build.impact_files(fake_emit_ainb(), "CoopHit_SeedSound", None, "ReactionHit",
                                   "Hit_SlingShot_Bullet")
        comps = byml.loads(sound["Actor/CoopHit_SeedSound.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertNotIn("ELinkRef", comps)
        self.assertEqual(byml.loads(sound[comps["SLinkRef"][1:]]), {"UserName": "ReactionHit"})
        self.assertEqual(ainb.describe(sound["AI/CoopHit_SeedSound.root.ainb"])[1:4],
                         ("Hit_SlingShot_Bullet", False, True))
        row = build.impact_row({"__RowId": "Shootable_ScrubBusinessSees", "ActorName": "Item_DekuNut",
                                "ELinkUserName": "Shootable_ScrubBusinessSees", "SLinkUserName": "Item_DekuNut",
                                "FmdbName": "Item_ScrubBusinessSeed",
                                "ModelProjectName": "Item_ScrubBusinessSeed",
                                "InstanceHeapSize": 129832, "PreActorRenderInfoHeapSize": 7384},
                               "CoopHit_SeedSound", None, "ReactionHit")
        self.assertEqual(row, {"__RowId": "CoopHit_SeedSound", "SLinkUserName": "ReactionHit",
                               "InstanceHeapSize": 129832, "PreActorRenderInfoHeapSize": 0,
                               "CalcRadius": 100000.0, "CoreUsedLevel": byml.UInt(0)})
        # The hook's CoopProjectiles::ImpactActors asks for these.
        self.assertEqual([i[0] for i in build.IMPACTS],
                         ["CoopHit_SeedSpark", "CoopHit_SeedSound", "CoopHit_Arrow", "CoopHit_ArrowSound"])

    def test_bomb_stand_in_keeps_its_animations(self):
        # Issue 169: the held bomb's stand-in has the model and the animation set (its fuse can
        # blink), and no physics, life, liftable or AI.
        bomb = {"Components": {
            "ModelInfoRef": "?Component/ModelInfo/Item_Bomb.engine__component__ModelInfo.bgyml",
            "ASRef": "?AS/LiftableExplodeObject_BallBomb.root.asb",
            "ASInfoRef": "?Component/ASInfo/Default.engine__component__ASInfo.bgyml",
            "AnimationRef": "?Component/AnimationParam/Bomb.engine__component__AnimationParam.bgyml",
            "PhysicsRef": "?Component/Physics/Item_Bomb.engine__component__PhysicsParam.bgyml",
            "LifeRef": "?Component/LifeParam/Item_Bomb.game__component__LifeParam.bgyml",
            "LiftableRef": "?Component/LiftableParam/Item_Bomb.game__component__LiftableParam.bgyml",
            "AIInfoRef": "?AI/AIInfo/Item_Bomb.engine__actor__AIInfo.bgyml",
        }}
        members = {
            "Actor/Item_Bomb.engine__actor__ActorParam.bgyml": byml.dumps(bomb),
            "Component/ModelInfo/Item_Bomb.engine__component__ModelInfo.bgyml":
                byml.dumps({"FmdbName": "Obj_Bomb"}),
            "Component/AnimationParam/Bomb.engine__component__AnimationParam.bgyml": byml.dumps({}),
            "Component/Physics/Item_Bomb.engine__component__PhysicsParam.bgyml": byml.dumps({}),
        }
        pack, ap, names = build.build_stand_in(members, "Item_Bomb", "CoopShot_Bomb")
        comps = byml.loads(ap)["Components"]
        for k in ("ModelInfoRef", "ASRef", "ASInfoRef", "AnimationRef"):
            self.assertEqual(comps[k], bomb["Components"][k])
        for k in ("PhysicsRef", "LifeRef", "LiftableRef", "AIInfoRef"):
            self.assertNotIn(k, comps)
        self.assertIn("Component/AnimationParam/Bomb.engine__component__AnimationParam.bgyml", names)
        self.assertNotIn("Component/Physics/Item_Bomb.engine__component__PhysicsParam.bgyml", names)
        # Other stand-ins stay model-only.
        _, seed_ap, _ = build.build_stand_in(
            {"Actor/Shootable_DekuSeed.engine__actor__ActorParam.bgyml": byml.dumps(bomb)},
            "Shootable_DekuSeed", "CoopShot_Seed")
        self.assertNotIn("ASRef", byml.loads(seed_ap)["Components"])
        # Issue 85: the hookshot tip keeps its animations (the chain), the boomerang does not.
        for src, name in (("Shootable_Hook", "CoopShot_Hook"),
                          ("Shootable_HookLong", "CoopShot_HookLong")):
            _, hook_ap, _ = build.build_stand_in(
                {f"Actor/{src}.engine__actor__ActorParam.bgyml": byml.dumps(bomb)}, src, name)
            hook = byml.loads(hook_ap)["Components"]
            self.assertEqual(hook["ASRef"], bomb["Components"]["ASRef"])
            self.assertNotIn("AIInfoRef", hook)
        _, boom_ap, _ = build.build_stand_in(
            {"Actor/Weapon_Boomerang.engine__actor__ActorParam.bgyml": byml.dumps(bomb)},
            "Weapon_Boomerang", "CoopShot_Boomerang")
        boom = byml.loads(boom_ap)["Components"]
        self.assertNotIn("ASRef", boom)
        self.assertNotIn("PhysicsRef", boom)
        self.assertIn("ModelInfoRef", boom)
        # Issue 199: the ridden horse keeps her animations (the hook plays the rider's horse's), and
        # none of her AI, physics or riding.
        horse_src = dict(bomb, Components=dict(bomb["Components"], AIScheduleRef="x", RidableRef="y",
                                               HorseRef="z"))
        _, horse_ap, _ = build.build_stand_in(
            {"Actor/Animal_Epona_Adult.engine__actor__ActorParam.bgyml": byml.dumps(horse_src)},
            "Animal_Epona_Adult", "CoopRide_Epona")
        horse = byml.loads(horse_ap)["Components"]
        self.assertEqual(horse["ASRef"], bomb["Components"]["ASRef"])
        for k in ("AIScheduleRef", "RidableRef", "HorseRef", "PhysicsRef"):
            self.assertNotIn(k, horse)

    def test_ride_hit(self):
        # P3 (design-anim-sync-all, horse hit): CoopRide_Epona gets her target sensor chain only (no character
        # controller, entity, matter body or attack sensor), her SensorHitRef and a Life of her own with no
        # calculator extension (pvp_life), so our Link's blade can hit another player's horse.
        ph = "Component/Physics/Animal_Epona_Adult.engine__component__PhysicsParam.bgyml"
        cs = "Phive/ControllerSetParam/Epona.phive__ControllerSetParam.bgyml"
        tgt = "Phive/RigidBodySensorParam/Horse_Tgt_0.phive__RigidBodySensorParam.bgyml"
        atk = "Phive/RigidBodySensorParam/Horse_Atk_0.phive__RigidBodySensorParam.bgyml"
        shape = "Phive/ShapeParam/Horse_Tgt.phive__ShapeParam.bgyml"
        ctl = "Phive/RigidBodyControllerSensorParam/Horse_Tgt.phive__RigidBodyControllerSensorParam.bgyml"
        ccol = "Phive/ContactCollectionSensorParam/AnimalReceipt.phive__ContactCollectionSensorParam.bgyml"
        hitp = "Component/SensorHitParam/Horse.game__component__SensorHitParam.bgyml"
        life = "Component/LifeParam/Animal_Horse.game__component__LifeParam.bgyml"
        dmg = "Life/DamageParameters/Horse.game__life__DamageParameters.bgyml"
        lp = "Life/LifeParameters/Animal_Horse.game__life__LifeParameters.bgyml"
        work = lambda p: "Work/" + p[:-len(".bgyml")] + ".gyml"
        src = {"Components": {"ModelInfoRef": "?Component/ModelInfo/E.engine__component__ModelInfo.bgyml",
                              "ASRef": "?Component/ASParam/E.engine__component__ASParam.bgyml",
                              "PhysicsRef": "?" + ph, "SensorHitRef": "?" + hitp, "LifeRef": "?" + life,
                              "AIScheduleRef": "x", "RidableRef": "y"}}
        members = {
            "Actor/Animal_Epona_Adult.engine__actor__ActorParam.bgyml": byml.dumps(src),
            ph: byml.dumps({"ControllerSetPath": work(cs)}),
            cs: byml.dumps({
                "PathCharacterController": "Work/Phive/CharacterControllerParam/H.phive__CharacterControllerParam.gyml",
                "CColEntityNamePathAry": [{"Name": "Body", "FilePath": "x"}],
                "MatterRigidBodyNamePathAry": [{"Name": "M", "FilePath": "y"}],
                "CColSensorNamePathAry": [{"Name": "TgtContact", "FilePath": work(ccol)},
                                          {"Name": "AtkContact", "FilePath": "z"}],
                "ControllerSensorNamePathAry": [{"Name": "Tgt", "FilePath": work(ctl)}, {"Name": "Atk", "FilePath": "z"}],
                "RigidBodySensorNamePathAry": [{"Name": "TgtBody", "FilePath": work(tgt)},
                                               {"Name": "Kick", "FilePath": work(atk)}],
                "AliasSensorList": [{"AliasSensor": "Tgt", "ControllerName": "Tgt", "RigidBodyName": "TgtBody"}],
                "ShapeNamePathAry": [{"Name": "Body_Body", "FilePath": "b"}, {"Name": "Tgt_TgtBody", "FilePath": work(shape)},
                                     {"Name": "Atk_Atk", "FilePath": "a"}]}),
            tgt: byml.dumps({"LayerSensor": "Animal", "ShapeName": "Tgt_TgtBody"}),
            atk: byml.dumps({"LayerSensor": "Animal", "ShapeName": "Atk_Atk"}),
            shape: byml.dumps({"Radius": 1.0}), ctl: byml.dumps({"Units": []}), ccol: byml.dumps({"Mask": "AnimalReceipt"}),
            hitp: byml.dumps({"AtHitInfoBufferSize": 8}),
            life: byml.dumps({"DamageParameters": work(dmg), "LifeParameters": work(lp)}),
            dmg: byml.dumps({"DamageCalculatorExtensionType": byml.UInt(2067386005), "GuardCalculatorExtensionType": byml.UInt(1)}),
            lp: byml.dumps({"LifeGameDataSyncParam": "", "MaxLife": 220}),
        }
        comps = build.flatten_actor_param(members, "Animal_Epona_Adult")
        hit = build.ride_hit(members, comps, "CoopRide_Epona")
        pack, ap, names = build.build_stand_in(members, "Animal_Epona_Adult", "CoopRide_Epona", None, hit)
        horse = byml.loads(ap)["Components"]
        self.assertEqual(horse["SensorHitRef"], "?" + hitp)
        self.assertEqual(horse["ASRef"], src["Components"]["ASRef"])
        for k in ("AIScheduleRef", "RidableRef"):
            self.assertNotIn(k, horse)
        files = sarc.read(pack)
        own_cs = byml.loads(files[build.ref_to_member(byml.loads(files[build.ref_to_member(horse["PhysicsRef"])])
                                                      ["ControllerSetPath"])])
        self.assertEqual(sorted(own_cs), sorted(list(build.RIDE_HIT_SENSORS) + ["ShapeNamePathAry"]))
        self.assertEqual([e["Name"] for e in own_cs["RigidBodySensorNamePathAry"]], ["TgtBody"])
        self.assertEqual([e["Name"] for e in own_cs["ShapeNamePathAry"]], ["Tgt_TgtBody"])
        for p in (tgt, shape, ctl, ccol, hitp):
            self.assertIn(p, names)
        self.assertNotIn(atk, names)
        own_life = byml.loads(files[build.ref_to_member(horse["LifeRef"])])
        self.assertNotEqual(horse["LifeRef"], "?" + life)
        own_dmg = byml.loads(files[build.ref_to_member(own_life["DamageParameters"])])
        self.assertEqual(own_dmg["DamageCalculatorExtensionType"], byml.UInt(build.EXTENSION_NONE))
        self.assertEqual(own_dmg["GuardCalculatorExtensionType"], byml.UInt(build.EXTENSION_NONE))
        self.assertNotIn("LifeGameDataSyncParam", byml.loads(files[build.ref_to_member(own_life["LifeParameters"])]))
        # A source without the target sensor: no hit files (the build logs it and keeps the model-only copy).
        del members[tgt]
        with self.assertRaises(build.BuildError):
            build.ride_hit(members, comps, "CoopRide_Epona")

    def test_actor_param_chain(self):
        members = fake_player_pack("Adult")
        self.assertEqual([p for p, _ in build.actor_param_chain(members, "Player_Adult")],
                         ["Actor/Player_Adult.engine__actor__ActorParam.bgyml",
                          "Actor/Player_Base.engine__actor__ActorParam.bgyml"])
        # No $parent: the file alone. A deeper chain: every file.
        solo = {"Actor/S.engine__actor__ActorParam.bgyml": byml.dumps({"Components": {}})}
        self.assertEqual(len(build.actor_param_chain(solo, "S")), 1)
        deep = dict(members)
        base = byml.loads(deep["Actor/Player_Base.engine__actor__ActorParam.bgyml"])
        base["$parent"] = "Work/Actor/Root.engine__actor__ActorParam.gyml"
        deep["Actor/Player_Base.engine__actor__ActorParam.bgyml"] = byml.dumps(base)
        deep["Actor/Root.engine__actor__ActorParam.bgyml"] = byml.dumps({"Components": {}})
        self.assertEqual(len(build.actor_param_chain(deep, "Player_Adult")), 3)

    def test_info_row_heap(self):
        adult = {"__RowId": "Player_Adult", "InstanceHeapSize": 10245064}
        self.assertEqual(build.info_row(adult, "A")["InstanceHeapSize"], 10245064)  # the player's
        row = build.info_row(adult, "A", 20000000)  # --heap
        self.assertEqual(row["InstanceHeapSize"], 20000000)
        self.assertEqual(row["__RowId"], "A")
        self.assertEqual(adult["InstanceHeapSize"], 10245064)  # the game's row is not changed
        big = build.info_row({"__RowId": "P", "InstanceHeapSize": byml.UInt(9000000)}, "A", 6000000)
        self.assertIsInstance(big["InstanceHeapSize"], byml.UInt)
        self.assertEqual(big["InstanceHeapSize"].v, 6000000)


@unittest.skipIf(zstandard is None, "needs the zstandard package")
def fake_bntx(name, blocks=None, fmt=0x1C):
    """A one-texture BNTX as tunic.py reads it: the name, a BRTI with the format at +0x1C and a
    BRTD (size at +8) holding the blocks (the image size at BRTI +0x50)."""
    if blocks is None:
        blocks = []
        for i in range(8):  # BC3: 8 alpha bytes, two greens, indices
            blocks.append(bytes(8) + struct.pack("<HHI", 0x2a05 + i * 0x20, 0x1903, 0xE4E4E4E4))
        blocks.append(bytes(16))  # padding
    # The string section has room for either tunic name, as in the game's two tiles.
    strs = b"_STR" + struct.pack("<H", len(name)) + name.encode() + b"\x00"
    head = b"BNTX" + bytes(12) + strs + bytes(0x30 - len(strs)) + b"_DIC" + bytes(4)
    data = b"".join(blocks)
    # (the image's own size at +0x50: look_live.texels)
    brti = b"BRTI" + bytes(0x18) + struct.pack("<I", fmt << 8 | 6) + bytes(0x30) + struct.pack("<I", len(data)) + bytes(4)
    brtd = b"BRTD" + bytes(4) + struct.pack("<Q", 0x10 + len(data)) + data
    return head + brti + brtd


def void_block(r, g, b, a=255):
    """A one-colour ASTC block (void extent, RGBA16)."""
    v = 0x1FC | (3 << 10) | (((1 << 52) - 1) << 12)
    for k, c in enumerate((r, g, b, a)):
        v |= (c << 8 | c) << (64 + 16 * k)
    return v.to_bytes(16, "little")


def bc1_block(c0, c1, idx=0xE4E4E4E4):
    return struct.pack("<HHI", c0, c1, idx)


class TunicExtraTest(unittest.TestCase):
    """The adult's other tunic textures (#202): only green parts change, in place."""

    def test_look_file_round_trip(self):
        from puppet_pack import look_live, tunic
        a, b = fake_bntx("Angin_Tile_A_Alb"), fake_bntx("Mt_Vest_Player_Adult_Alb", [bc1_block(1, 2)], fmt=0x1A)
        blob = look_live.pack([("Angin_Tile_A_Alb", a), ("Mt_Vest_Player_Adult_Alb", b)])
        self.assertEqual(blob[:16], b"COOPLOOK" + struct.pack("<II", 1, 2))
        self.assertEqual(look_live.unpack(blob), [("Angin_Tile_A_Alb", look_live.texels(a)),
                                                  ("Mt_Vest_Player_Adult_Alb", bc1_block(1, 2))])
        self.assertEqual(len(look_live.texels(a)), 9 * 16)
        # each texture's texels with where they start in its file: the data block's header in front
        offs = [o for _, o, _ in look_live.unpack_offsets(blob)]
        self.assertEqual(offs, [look_live.offset(a), look_live.offset(b)])
        self.assertEqual(a[offs[0] - 16:offs[0] - 12], b"BRTD")
        with self.assertRaises(tunic.TunicError):
            look_live.unpack(blob[:-1])
        with self.assertRaises(tunic.TunicError):
            look_live.unpack(b"COOPLOOX" + blob[8:])
        with self.assertRaises(tunic.TunicError):
            look_live.pack([("n" * 64, a)])

    def test_gear_file(self):
        from puppet_pack import look_live
        have = {"Mt_Weapon_Shield_Hylian_Alb": fake_bntx("Mt_Weapon_Shield_Hylian_Alb", [bc1_block(1, 2)], fmt=0x1A),
                "Mt_Weapon_Sword_Master_Alb": fake_bntx("Mt_Weapon_Sword_Master_Alb")}
        said = []
        blob = look_live.gear(have.get, said.append)
        self.assertEqual([n for n, _ in look_live.unpack(blob)],
                         ["Mt_Weapon_Shield_Hylian_Alb", "Mt_Weapon_Sword_Master_Alb"])   # GEAR's order
        self.assertEqual(len(said), 1)
        self.assertIn("Mt_Weapon_Shield_Mirror_Alb", said[0])
        self.assertIsNone(look_live.gear(lambda name: None, said.append))

    def test_gear_names_match_the_module(self):
        """The module's table (hookshot/src/coop_look_parts.cpp) names the same colour textures; the
        metalness ones after them come with metal.bin (look_metal)."""
        import re
        from puppet_pack import look_live, look_metal
        src = os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_look_parts.cpp")
        with open(src, encoding="utf-8") as f:
            text = f.read()
        gear = text[text.index("kGear = {"):text.index("};", text.index("kGear = {"))]
        names = re.findall(r'\{"((?:Mt|Npc)_[A-Za-z0-9_.]+)", Format::', gear)
        self.assertEqual(tuple(names) + look_metal.TEXTURES, look_live.GEAR)

    def test_tunic_names_match_the_module(self):
        """The module paints your own tunic from green.bin (hookshot/src/coop_look_parts.cpp
        TunicTextures): the same textures in green.bin's order (write_tunics: the tile, the dark tile,
        tunic_extra.EXTRA), the tile recoloured whole as tunic.py does, the rest only in their green."""
        import re
        from puppet_pack import tunic, tunic_extra
        src = os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_look_parts.cpp")
        with open(src, encoding="utf-8") as f:
            text = f.read()
        table = text[text.index("kTunic = {"):text.index("};", text.index("kTunic = {"))]
        rows = re.findall(r'\{(kTunicTile|"[A-Za-z0-9_]+"), Format::(\w+), T::Takes::(\w+)\}', table)
        names = [tunic.TILE if n == "kTunicTile" else n.strip('"') for n, _, _ in rows]
        self.assertEqual(names, [tunic.TILE, tunic.DARK] + list(tunic_extra.EXTRA))
        with open(src[:-4] + ".h", encoding="utf-8") as f:
            self.assertIn(f'kTunicTile = "{tunic.TILE}"', f.read().replace("constexpr const char* ", ""))
        self.assertEqual([t for _, _, t in rows], ["all", "all"] + ["green"] * len(tunic_extra.EXTRA))

    def test_body_boots(self):
        """Each tunic colour's body model names boots of its own, as the module names and marks them
        (hookshot/src/coop_look_parts.cpp BootsName, kLetters, BootsTexels)."""
        import re
        from puppet_pack import look_items, look_live, tunic
        for b in look_items.BODY_BOOTS:
            self.assertIn(b, look_live.GEAR)   # your own Link's are painted as gear
            self.assertEqual(len(look_items.boots_name(b, "pink")), len(b))
        self.assertEqual(look_items.boots_name("Mt_Leather_Player_Child_Alb", "pink"), "PM_Leather_Player_Child_Alb")
        self.assertEqual(look_items.boots_mark("pink"), ord("M"))
        with self.assertRaises(look_items.TunicError):
            look_items.boots_name("Angin_Tile_A_Alb", "red")
        model = b"\0Mt_Boots_Player_Adult_Alb\0Mt_Boots\0Mt_Leather_Player_Child_Alb\0"
        got = look_items.body_model_for(model, "red")
        self.assertEqual(got, b"\0PR_Boots_Player_Adult_Alb\0Mt_Boots\0PR_Leather_Player_Child_Alb\0")
        self.assertEqual(look_items.body_model_for(b"\0nothing\0", "red"), b"\0nothing\0")
        src = os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_look_parts.cpp")
        with open(src, encoding="utf-8") as f:
            text = f.read()
        letters = dict(re.findall(r"""\{"([a-z]+)", '([A-Z])'\}""", text))
        self.assertEqual(letters, {c: v[0] for c, v in tunic.COLORS.items()})
        boots = re.search(r"kBoots = \{([^}]*)\}", text).group(1)
        self.assertEqual(tuple(re.findall(r'"([^"]+)"', boots)), look_items.BODY_BOOTS)

    def test_body_hair(self):
        """hair-link: each colour's child model names a hair copy of its own (the child's name has no
        file: the game's UnifyTex gives it the adult's), as the module names and marks it
        (hookshot/src/coop_look_parts.cpp ChildHairName, BootsTexels)."""
        from puppet_pack import look_items, look_live, tunic
        self.assertIn(look_items.HAIR, look_items.BODY_BOOTS)
        self.assertIn(look_items.HAIR, look_live.GEAR)
        self.assertEqual(look_items.child_hair_name("pink"), "Coop_M_Child_Hairs_Alb")
        self.assertEqual(len(look_items.child_hair_name("pink")), len(look_items.CHILD_HAIR))
        self.assertEqual(look_items.child_hair_mark("pink"), ord("m"))
        src = os.path.join(os.path.dirname(__file__), "..", "..", "..", "hookshot", "src", "coop_look_parts.cpp")
        with open(src, encoding="utf-8") as f:
            text = f.read()
        self.assertIn('return std::string("Coop_") + letter + "_Child_Hairs_Alb";', text)
        self.assertIn("l.letter - 'A' + 'a'", text)   # the lower-case mark
        # the child's model: its hair renamed only when the pack has the hair copies
        child = b"\0Mt_Hairs\0Player_Child_Hairs_Alb\0Mt_Leather_Player_Child_Alb\0"
        self.assertEqual(look_items.body_model_for(child, "red"),
                         b"\0Mt_Hairs\0Coop_R_Child_Hairs_Alb\0PR_Leather_Player_Child_Alb\0")
        self.assertEqual(look_items.body_model_for(child, "red", ("Mt_Leather_Player_Child_Alb",)),
                         b"\0Mt_Hairs\0Player_Child_Hairs_Alb\0PR_Leather_Player_Child_Alb\0")
        adult = b"\0Mt_Hairs_Player_Adult_Alb\0"
        self.assertEqual(look_items.body_model_for(adult, "red"), b"\0PR_Hairs_Player_Adult_Alb\0")

    def test_renamed_bntx(self):
        """hair-link: a one-texture BNTX under a name of another length, laid out as the game's hair
        texture (dump: _STR at 416, 56 bytes; _DIC's entry bit 1); nothing after the strings moves."""
        from puppet_pack import look_items, tunic
        old = look_items.HAIR
        strs = (b"_STR" + struct.pack("<III", 0x60, 0x60, 0) + struct.pack("<I", 1) + b"\0\0\0\0"
                + struct.pack("<H", len(old)) + old.encode() + b"\0")
        strs += b"\0" * (56 - len(strs))
        data = b"BNTX" + b"\0" * 412 + strs + b"_DIC" + b"\x01\0\0\0" + b"\xff" * 4 + b"tail" * 8
        out = tunic.renamed_bntx(data, old, "Coop_R_Child_Hairs_Alb")
        self.assertEqual(len(out), len(data))
        self.assertEqual(out[:440], data[:440])
        self.assertEqual(out[440:442], struct.pack("<H", 22))
        self.assertEqual(out[442:465], b"Coop_R_Child_Hairs_Alb\0")
        self.assertEqual(out[472:], data[472:])
        with self.assertRaises(tunic.TunicError):   # another dictionary bit ('a' ends in bit 0)
            tunic.renamed_bntx(data, old, "Coop_R_Child_Hairs_Ala")
        with self.assertRaises(tunic.TunicError):   # too long for the section
            tunic.renamed_bntx(data, old, "Coop_R_Child_Hairs_Alb_and_more_b")
        with self.assertRaises(tunic.TunicError):   # not its name
            tunic.renamed_bntx(data, "Mt_Other", "Coop_R_Child_Hairs_Alb")

    def test_names(self):
        from puppet_pack import tunic_extra as te
        for n in te.EXTRA:
            self.assertEqual(len(te.extra_name(n, "red")), len(n))
        self.assertEqual(te.extra_name("Mt_Vest_Player_Adult_Alb", "red"), "Mt_Vest_Coop_R_Adult_Alb")

    def test_is_green(self):
        from puppet_pack import tunic_extra as te
        for c in ((55, 66, 47), (65, 83, 43), (67, 65, 42)):  # tunic greens, olive
            self.assertTrue(te.is_green(c), c)
        for c in ((120, 96, 72), (146, 134, 114), (200, 200, 200), (0, 0, 0), (208, 32, 32)):
            self.assertFalse(te.is_green(c), c)  # leather, cloth, grey, black, red

    def test_ise_round_trip(self):
        # every colour range, every value count of a block: encode, read back the same
        from puppet_pack import texture as tx, tunic_extra as te
        import random
        rnd = random.Random(7)
        for rng in tx._COLOUR_RANGES:
            t, q, b = tx._ISE[rng]
            for count in range(2, 19, 2):
                vals = [(rnd.randrange(3) if t else rnd.randrange(5) if q else None, rnd.randrange(1 << b))
                        for _ in range(count)]
                bits, length = te._ise_encode(vals, rng)
                self.assertEqual(length, tx._ise_bits(count, rng))
                self.assertLess(bits, 1 << length)
                self.assertEqual(te._ise_read(bits << 17, 17, count, rng), vals, (rng, count))

    def test_quant(self):
        from puppet_pack import texture as tx, tunic_extra as te
        for rng in (256, 192, 80, 24, 12):
            b = tx._ISE[rng][2]
            for v in (0, 37, 128, 255):
                d, m = te._quant(rng)[v]
                got = tx._unq_colour(d or 0, m, b, rng)
                self.assertLessEqual(abs(got - v), 256 // rng + 2, (rng, v, got))

    def test_astc_void_extent(self):
        from puppet_pack import tunic_extra as te
        src = fake_bntx("Mt_Vest_Player_Adult_Alb", blocks=[void_block(55, 66, 47), void_block(146, 134, 114)],
                        fmt=0x34)
        out = te.recolor(src, "red")
        self.assertEqual(len(out), len(src))
        start = out.find(b"BRTD") + 0x10
        v = int.from_bytes(out[start:start + 16], "little")
        r, g, b = ((v >> (64 + 16 * k)) & 0xFF for k in range(3))
        self.assertGreater(r, g)
        self.assertGreater(r, b)
        self.assertEqual(out[start + 16:start + 32], src[start + 16:start + 32])  # not green: kept

    def test_bc1_only_green(self):
        from puppet_pack import tunic, tunic_extra as te
        green = tunic.pack565((55, 66, 47))
        brown = tunic.pack565((120, 96, 72))
        src = fake_bntx("Mt_Angin_Acs_Player_Adult_Alb", blocks=[bc1_block(green, green - 1), bc1_block(brown, brown - 1)],
                        fmt=0x1A)
        out = te.recolor(src, "blue")
        start = out.find(b"BRTD") + 0x10
        c0 = tunic.unpack565(struct.unpack_from("<H", out, start)[0])
        self.assertGreater(c0[2], c0[1])  # blue now
        self.assertEqual(out[start + 8:start + 16], src[start + 8:start + 16])  # brown kept
        self.assertEqual(te.for_puppet(src, out, "Mt_Angin_Acs_Player_Adult_Alb", "green"),
                         src.replace(b"Mt_Angin_Acs_Player_Adult_Alb\x00", b"Mt_Angin_Acs_Coop_G_Adult_Alb\x00"))

    def test_direct_never_swaps(self):
        # a bright red first end over a darker second: plain values would swap them, blue
        # contraction cannot hold the red; the candidates still decode in order
        from puppet_pack import texture as tx, tunic_extra as te
        ok = []
        for cand in te._direct((188, 28, 28), (120, 20, 20), 255, 255, False):
            e0, e1 = tx._endpoints(8, cand)
            ok.append(e0[0] > 100 and e1[0] > 100 and e0[0] > 2 * e0[1] and e1[0] > 2 * e1[1])
        self.assertTrue(any(ok[2:]))  # the fallbacks hold a red pair


class TunicTest(unittest.TestCase):
    def test_dark_tile(self):
        # #202: the child's tunic body is the dark tile (ASTC in the game): your colour's copy is
        # the main BC3 tile recoloured darker, under the dark tile's name.
        from puppet_pack import tunic
        tile, dark = fake_bntx(tunic.TILE), fake_bntx(tunic.DARK, blocks=[b"\x77" * 16] * 4, fmt=0x2E)
        own = tunic.self_dark_tile(tile, dark, "red")
        self.assertEqual(len(own), len(tile))
        self.assertEqual(own.count(b"Angin_Tile_A_Dark_Alb\x00"), 1)
        self.assertNotIn(b"Angin_Tile_A_Alb\x00", own)
        self.assertEqual(tunic._brti(own)[0], tunic.BC3)
        light = tunic.self_tile(tile, "red")
        self.assertLess(tunic.average_luma(own), tunic.average_luma(light))
        # the puppet's: renamed to the colour's dark name; green is the game's dark tile renamed
        self.assertIn(b"Angin_Tile_R_Dark_Alb\x00", tunic.dark_tile_for(tile, dark, "red"))
        self.assertEqual(tunic.dark_tile_for(tile, dark, "green"),
                         dark.replace(b"Angin_Tile_A_Dark_Alb\x00", b"Angin_Tile_G_Dark_Alb\x00"))
        # the child model names both; the adult only the main tile
        child = b"FRES\x00Angin_Tile_A_Alb\x00Angin_Tile_A_Dark_Alb\x00"
        self.assertEqual(tunic.model_for(child, "red"),
                         b"FRES\x00Angin_Tile_R_Alb\x00Angin_Tile_R_Dark_Alb\x00")
        self.assertEqual(tunic.model_for(child, "red", dark=False),
                         b"FRES\x00Angin_Tile_R_Alb\x00Angin_Tile_A_Dark_Alb\x00")
        self.assertEqual(tunic.model_for(b"FRES\x00Angin_Tile_A_Alb\x00", "red"), b"FRES\x00Angin_Tile_R_Alb\x00")
        with self.assertRaises(tunic.TunicError):  # string sections not in the same place
            tunic.with_name_of(tile, b"BNTX" + bytes(4) + dark[16:])

    def test_recolor_bc3(self):
        from puppet_pack import tunic
        src = fake_bntx("Angin_Tile_A_Alb")
        out = tunic.recolor_bntx(src, (0xD0, 0x20, 0x20), "Angin_Tile_A_Alb", "Angin_Tile_R_Alb")
        self.assertEqual(len(out), len(src))
        self.assertIn(b"Angin_Tile_R_Alb\x00", out)
        self.assertNotIn(b"Angin_Tile_A_Alb\x00", out)
        start = out.find(b"BRTD") + 0x10
        reds = 0
        for k in range(8):
            q = start + 16 * k
            self.assertEqual(out[q:q + 8], src[q:q + 8])  # alpha untouched
            self.assertEqual(out[q + 12:q + 16], src[q + 12:q + 16])  # indices untouched
            for (c,) in struct.iter_unpack("<H", out[q + 8:q + 12]):
                r, g, b = tunic.unpack565(c)
                self.assertGreaterEqual(r, g)
                self.assertGreaterEqual(r, b)
                reds += r > 2 * g
        self.assertGreater(reds, 8)
        pad = start + 16 * 8
        self.assertEqual(out[pad:pad + 16], bytes(16))  # padding stays zero

    def test_average_becomes_target(self):
        from puppet_pack import tunic
        src = fake_bntx("Angin_Tile_A_Alb")
        out = tunic.recolor_bntx(src, (0x20, 0x50, 0xE0), "Angin_Tile_A_Alb", "Angin_Tile_B_Alb")
        lin = [tunic._lin(c) for c in (0x20, 0x50, 0xE0)]
        self.assertAlmostEqual(tunic.average_luma(out), tunic._luma(lin), delta=0.02)

    def test_bc1_keeps_mode(self):
        from puppet_pack import tunic
        four, n0, n1, idx = True, 5, 9, 0b11100100  # mode flips: swap and remap
        a, b, x = tunic._bc1_order(four, n0, n1, idx)
        self.assertEqual((a, b), (9, 5))
        self.assertEqual(x & 0xFF, 0b10110001)
        a, b, x = tunic._bc1_order(False, 9, 5, 0b11100100)  # 3-colour: 2 and 3 stay
        self.assertEqual((a, b, x & 0xFF), (5, 9, 0b11100001))
        self.assertEqual(tunic._bc1_order(True, 7, 7, 0xFFFF), (7, 7, 0))

    def test_errors(self):
        from puppet_pack import tunic
        with self.assertRaises(tunic.TunicError):
            tunic.recolor_bntx(fake_bntx("Angin_Tile_A_Alb", fmt=0x20), (1, 2, 3), "Angin_Tile_A_Alb", "Angin_Tile_R_Alb")
        with self.assertRaises(tunic.TunicError):
            tunic.rename(b"x", "Angin_Tile_A_Alb", "Angin_Tile_RR_Alb")
        with self.assertRaises(tunic.TunicError):
            tunic.model_for(b"no tile here", "red")

    def test_rename_names_every_entry(self):
        # fix-tunic-names-count-0144 (rows 1438/1466): a model whose string tables name the tunic texture twice
        from puppet_pack import tunic
        entry = lambda s: struct.pack("<H", len(s)) + s.encode() + b"\x00"
        model = b"FRES" + entry("Angin_Tile_A_Alb") + bytes(2) + entry("Angin_Tile_A_Alb") + entry("XAngin_Tile_A_Alb")
        out = tunic.model_for(model, "red", dark=False)
        self.assertEqual(out, b"FRES" + entry("Angin_Tile_R_Alb") + bytes(2) + entry("Angin_Tile_R_Alb") +
                         entry("XAngin_Tile_A_Alb"))   # (the tail of a longer name stays)
        self.assertEqual(tunic.rename_names(out, "Angin_Tile_R_Alb", "Angin_Tile_A_Alb"), model)
        with self.assertRaises(tunic.TunicError):   # (two copies, neither an entry)
            tunic.model_for(b"FRES\x00Angin_Tile_A_Alb\x00Angin_Tile_A_Alb\x00", "red")
        # review-0144-al: the second entry is the name of a texture the model carries (an embedded BNTX): kept
        tail = entry("Angin_Tile_A_Alb") + bytes(8)
        bntx = b"BNTX\x00\x00\x00\x00" + bytes(20) + struct.pack("<I", 32 + len(tail)) + tail
        with self.assertRaises(tunic.TunicError):
            tunic.model_for(b"FRES" + entry("Angin_Tile_A_Alb") + bytes(4) + bntx, "red")
        after = b"FRES" + bntx + entry("Angin_Tile_A_Alb") + bytes(2) + entry("Angin_Tile_A_Alb")
        with self.assertRaises(tunic.TunicError):   # (one of three inside it)
            tunic.model_for(after, "red", dark=False)
        outside = b"FRES" + b"BNTX\x00\x00\x00\x00" + bytes(20) + struct.pack("<I", 32) + entry("Angin_Tile_A_Alb") + \
            bytes(2) + entry("Angin_Tile_A_Alb")   # (a BNTX before both copies, ending before them: renamed)
        self.assertEqual(tunic.model_for(outside, "red", dark=False).count(b"Angin_Tile_R_Alb\x00"), 2)

    def test_names_fit(self):
        from puppet_pack import tunic
        letters = [l for l, _ in tunic.COLORS.values()]
        self.assertEqual(len(set(letters)), len(letters))
        self.assertNotIn("A", letters)
        for c in tunic.COLORS:
            self.assertEqual(len(tunic.tile_name(c)), len(tunic.TILE))
            self.assertTrue(tunic.tile_name(c).endswith("_Alb"))


def pvp_body_files(actor):
    """A _Pvp copy's body files in its manifest: body_paths and (row 383) its own target sensor and collection
    (native_copy.pvp_targets: `<actor>_Tgt_<the player's file>`), cut from the test romfs' player files."""
    own = build.native_copy._own_path
    tgt = f"{actor}_{build.native_copy.PVP_TGT_INFIX}"
    return sorted([*build.body_paths(actor),
                   own("Phive/RigidBodySensorParam/Player_Tgt_Body.phive__RigidBodySensorParam.bgyml", tgt),
                   own("Phive/ContactCollectionSensorParam/PlayerReceipt.phive__ContactCollectionSensorParam.bgyml",
                       tgt)])


class FullBuildTest(unittest.TestCase):
    """The whole tool on a made-up romfs with made-up dictionaries."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="puppet_pack_test_")
        self.romfs = os.path.join(self.dir, "romfs")
        rnd = random.Random(1)
        words = [f"Component{i}/Param{i}.bgyml" for i in range(50)]
        samples = [" ".join(rnd.choice(words) for _ in range(40)).encode() for _ in range(400)]
        zsdic = {}
        for name, did in (("zs.zsdic", 1), ("pack.zsdic", 4)):
            d = zstandard.train_dictionary(4096, samples, dict_id=did)
            zsdic[name] = d.as_bytes()
        self.dicts_raw = zstandard.ZstdCompressor().compress(sarc.write(zsdic))
        self.write("Pack/ZsDic.pack.zs", self.dicts_raw)
        pack_dict = zstandard.ZstdCompressionDict(zsdic["pack.zsdic"])
        for v in ("Child", "Adult"):
            p = sarc.write(fake_player_pack(v))
            self.write(f"Pack/Actor/Player_{v}.pack.zs",
                       zstandard.ZstdCompressor(dict_data=pack_dict).compress(p))
        plain = zstandard.ZstdCompressor()
        ai = [{"__RowId": "Animal", "CalcRadius": 1.0},
              {"__RowId": "Player_Adult", "ActorName": "Player", "FmdbName": "Player_Adult",
               "InstanceHeapSize": 10245064, "SLinkUserName": "Player_Adult"},
              {"__RowId": "Player_Base", "FmdbName": "Player_Adult", "InstanceHeapSize": 6012792},
              {"__RowId": "Player_Child", "ActorName": "Player", "FmdbName": "Player_Child",
               "InstanceHeapSize": 5692448}]
        gai = [{"__RowId": r["__RowId"]} for r in ai]
        self.ai_bytes = byml.dumps(ai)
        self.write("RSDB/ActorInfo.Product.999.rstbl.byml.zs", plain.compress(self.ai_bytes))
        self.write("RSDB/GameActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(gai)))
        t = rstb.Rstb()
        t.set("RSDB/ActorInfo.Product.999.rstbl.byml", 1000)
        t.set("RSDB/GameActorInfo.Product.999.rstbl.byml", 500)
        for v in ("Child", "Adult"):
            t.set(f"Actor/Player_{v}.engine__actor__ActorParam.bgyml", 8000)
        t.set("Actor/Player_Base.engine__actor__ActorParam.bgyml", 13336)
        self.write("System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs", plain.compress(t.dumps()))
        # The tunic tile and the two player models (puppet_pack.tunic).
        self.write("Tex/Angin_Tile_A_Alb.bntx.zs", plain.compress(fake_bntx("Angin_Tile_A_Alb")))
        self.write("Tex/Angin_Tile_A_Dark_Alb.bntx.zs",
                   plain.compress(fake_bntx("Angin_Tile_A_Dark_Alb", blocks=[b"\x77" * 16] * 4, fmt=0x2E)))
        self.write("Tex/Mt_Vest_Player_Adult_Alb.bntx.zs",
                   plain.compress(fake_bntx("Mt_Vest_Player_Adult_Alb", blocks=[void_block(55, 66, 47)] * 2, fmt=0x34)))
        self.write("Tex/Mt_Angin_Acs_Player_Adult_Alb.bntx.zs",
                   plain.compress(fake_bntx("Mt_Angin_Acs_Player_Adult_Alb",
                                            blocks=[struct.pack("<HHI", 0x3A25, 0x2A05, 0)] * 2, fmt=0x1A)))
        # The child's cap knot, headband, collar and back string (hand test of a768c36).
        self.write("Tex/Mt_Cloth_Parts_Player_Child_Alb.bntx.zs",
                   plain.compress(fake_bntx("Mt_Cloth_Parts_Player_Child_Alb", blocks=[void_block(55, 66, 47)] * 2,
                                            fmt=0x34)))
        self.write("Tex/Mt_Vest_Player_Child_Alb.bntx.zs",
                   plain.compress(fake_bntx("Mt_Vest_Player_Child_Alb", blocks=[void_block(55, 66, 47)] * 2, fmt=0x34)))
        # The child's straps (BC1, half green).
        self.write("Tex/Mt_PantsParts_Player_Child_Alb.bntx.zs",
                   plain.compress(fake_bntx("Mt_PantsParts_Player_Child_Alb",
                                            blocks=[struct.pack("<HHI", 0x3A25, 0x2A05, 0)] * 2, fmt=0x1A)))
        for v in ("Child", "Adult"):
            dark = (b"\x15\x00Angin_Tile_A_Dark_Alb\x00\x1f\x00Mt_Cloth_Parts_Player_Child_Alb\x00"
                    b"\x18\x00Mt_Vest_Player_Child_Alb\x00\x1e\x00Mt_PantsParts_Player_Child_Alb\x00") if v == "Child" else \
                b"\x18\x00Mt_Vest_Player_Adult_Alb\x00\x1d\x00Mt_Angin_Acs_Player_Adult_Alb\x00"
            self.write(f"Model/Player_{v}.Player_{v}.bfres.zs",
                       plain.compress(b"FRES" + bytes(12) + b"\x10\x00Angin_Tile_A_Alb\x00" + dark
                                      + f"Player_{v}\x00".encode()))

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def write(self, rel, data):
        p = os.path.join(self.romfs, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def add_hylian_shield(self, anim_entry=None):
        """The Hylian Shield in the test romfs: its pack, model, texture and ActorInfo rows. `anim_entry`: also its
        AnimationParam (one resource, as the game's), with this size-table entry."""
        from puppet_pack import zs
        plain = zstandard.ZstdCompressor()
        item = "Weapon_Shield_Hylian"
        info = f"Component/ModelInfo/{item}.engine__component__ModelInfo.bgyml"
        ap = {"Components": {"ModelInfoRef": "?" + info, "ShieldRef": "?Component/ShieldParam/X.bgyml"}}
        members = {f"Actor/{item}.engine__actor__ActorParam.bgyml": byml.dumps(ap),
                   info: byml.dumps({"FmdbName": item, "ModelProjectName": item}),
                   "Component/ShieldParam/X.bgyml": byml.dumps({"A": 1})}
        if anim_entry is not None:
            anim = f"Component/AnimationParam/{item}.engine__component__AnimationParam.bgyml"
            ap["Components"]["AnimationRef"] = "?" + anim
            members[f"Actor/{item}.engine__actor__ActorParam.bgyml"] = byml.dumps(ap)
            members[anim] = byml.dumps({"AnimationResources": [{"ModelProjectName": f"{item}_Animation"}]})
            path = os.path.join(self.romfs, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs")
            t = rstb.Rstb.loads(zs.Dicts.from_romfs(self.romfs).decompress(build.read(path)))
            t.set(anim, anim_entry)
            self.write("System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs", plain.compress(t.dumps()))
        self.write(f"Pack/Actor/{item}.pack.zs", plain.compress(sarc.write(members)))
        # (its strings as the game's: a u16 length, the name, a NUL; the model's name, then the file's)
        model = (b"FRES" + bytes(12) + b"\x1b\x00Mt_Weapon_Shield_Hylian_Alb\x00" + struct.pack("<H", len(item)) +
                 f"{item}\x00".encode() + struct.pack("<H", 2 * len(item) + 1) + f"{item}.{item}\x00".encode())
        self.write(f"Model/{item}.{item}.bfres.zs", plain.compress(model))
        tex = fake_bntx("Mt_Weapon_Shield_Hylian_Alb", [bc1_block(1, 2)], fmt=0x1A)
        self.write("Tex/Mt_Weapon_Shield_Hylian_Alb.bntx.zs", plain.compress(tex))
        ai = byml.loads(zs.Dicts.from_romfs(self.romfs).decompress(
            build.read(os.path.join(self.romfs, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))
        ai.append({"__RowId": item, "ActorName": item, "FmdbName": item, "ModelProjectName": item,
                   "InstanceHeapSize": 124720})
        self.write("RSDB/ActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(ai)))
        gai = [{"__RowId": r["__RowId"]} for r in ai]
        self.write("RSDB/GameActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(gai)))
        return item, model, tex

    def test_look_items(self):
        # Gear colours on the puppets (look_items): per slot, a copy of each coloured item with
        # its own model project and textures, the game's own left as they were.
        from puppet_pack import look_items, look_live, zs
        item, model, tex = self.add_hylian_shield()
        mod = os.path.join(self.dir, "mod")
        said = []
        m = build.build(self.romfs, mod, log=said.append, tunics=("red",), look_copies=4)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        self.assertIsNotNone(m["look_items"], said)
        self.assertEqual(m["look_items"]["actors"], [item])
        self.assertTrue(any("Weapon_Shield_Mirror" in line for line in said))   # not in this romfs: said
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        for k in (1, 2):
            actor = f"{item}_Look{k}"
            self.assertEqual(rows[actor]["ActorName"], actor)
            self.assertEqual(rows[actor]["ModelProjectName"], actor)
            self.assertEqual(rows[actor]["FmdbName"], item)
            self.assertEqual(rows[actor]["InstanceHeapSize"], 124720)
            files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{actor}.pack.zs"))))
            self.assertNotIn(f"Actor/{item}.engine__actor__ActorParam.bgyml", files)
            comps = byml.loads(files[f"Actor/{actor}.engine__actor__ActorParam.bgyml"])["Components"]
            self.assertEqual(comps["ShieldRef"], "?Component/ShieldParam/X.bgyml")
            mi = byml.loads(files[comps["ModelInfoRef"][1:]])
            self.assertEqual(mi, {"FmdbName": item, "ModelProjectName": actor})
            got = d.decompress(build.read(os.path.join(out, f"Model/{actor}.{item}.bfres.zs")))
            self.assertEqual(len(got), len(model))
            self.assertIn(f"C{k}_Weapon_Shield_Hylian_Alb\x00".encode(), got)
            self.assertNotIn(b"Mt_Weapon_Shield_Hylian_Alb\x00", got)
            name = look_items.tex_name("Mt_Weapon_Shield_Hylian_Alb", k)
            got = d.decompress(build.read(os.path.join(out, f"Tex/{name}.bntx.zs")))
            renamed = tex.replace(b"Mt_Weapon_Shield_Hylian_Alb\x00", name.encode() + b"\x00")
            self.assertEqual(got, look_live.mark_bntx(renamed, k))   # marked: told from your own by its texels
            self.assertEqual(look_live.texels(got)[:-1], look_live.texels(renamed)[:-1])   # only the last byte
            self.assertEqual(look_live.texels(got)[-1], look_live.texels(renamed)[-1] ^ k)
            for f in (f"Pack/Actor/{actor}.pack", f"Actor/{actor}.engine__actor__ActorParam.bgyml",
                      f"Model/{actor}.{item}.bfres", f"Tex/{name}.bntx"):
                self.assertGreater(t.get(f) or 0, 0, f)
        self.assertEqual(m["look_items"]["copies"], 4)   # the pool asked for
        # (row 198) and one more, the neutral copy: the game's colours, marked with its number, never painted
        self.assertEqual(m["look_items"]["neutral"], 5)
        name = look_items.tex_name("Mt_Weapon_Shield_Hylian_Alb", 5)
        got = d.decompress(build.read(os.path.join(out, f"Tex/{name}.bntx.zs")))
        renamed = tex.replace(b"Mt_Weapon_Shield_Hylian_Alb\x00", name.encode() + b"\x00")
        self.assertEqual(got, look_live.mark_bntx(renamed, 5))
        self.assertTrue(os.path.exists(os.path.join(out, f"Pack/Actor/{item}_Look4.pack.zs")))
        self.assertTrue(os.path.exists(os.path.join(out, f"Pack/Actor/{item}_Look5.pack.zs")))    # (the neutral)
        self.assertFalse(os.path.exists(os.path.join(out, f"Pack/Actor/{item}_Look6.pack.zs")))

        # The game's own item is not in the pack.
        self.assertFalse(os.path.exists(os.path.join(out, f"Pack/Actor/{item}.pack.zs")))
        self.assertFalse(os.path.exists(os.path.join(out, "Tex/Mt_Weapon_Shield_Hylian_Alb.bntx.zs")))
        # None asked for: none made.
        m = build.build(self.romfs, os.path.join(self.dir, "mod0"), log=lambda *_: None, tunics=("red",), look_copies=0)
        self.assertIsNone(m["look_items"])

    def test_blade_copies(self):
        # held-piece: every player item with the game's weapon component (WeaponRef, through its
        # $parents) gets one copy per player number, `<item>_Blade<n>`, on a model project copy of
        # its own per number, read from the romfs; a shield (no WeaponRef), an enemy's weapon
        # (PerimeterAnalyserRef) and a `_Base` get none. Row 198: the copy's model names gear
        # textures of its own (`W<a..p>_`), marked with BLADE_MARK_BASE + its number, so your own
        # Link's colour (drawn over the game's texture, found by its texels) never reaches it.
        from puppet_pack import look_items, zs
        plain = zstandard.ZstdCompressor()
        item = "Weapon_Sword_Kokiri"
        d = zs.Dicts.from_romfs(self.romfs)
        ai = byml.loads(d.decompress(build.read(os.path.join(self.romfs, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))

        def add(name, project, comps, parent=None):
            info = f"Component/ModelInfo/{name}.engine__component__ModelInfo.bgyml"
            ap = {"Components": dict(comps, ModelInfoRef="?" + info)}
            members = {info: byml.dumps({"FmdbName": project, "ModelProjectName": project})}
            if parent:
                ap["$parent"] = "Work/Actor/Weapon_Sword_Base.engine__actor__ActorParam.gyml"
                members["Actor/Weapon_Sword_Base.engine__actor__ActorParam.bgyml"] = byml.dumps(
                    {"Components": {"WeaponRef": "?Component/WeaponParam/W.bgyml"}})
            members[f"Actor/{name}.engine__actor__ActorParam.bgyml"] = byml.dumps(ap)
            self.write(f"Pack/Actor/{name}.pack.zs", plain.compress(sarc.write(members)))
            ai.append({"__RowId": name, "ActorName": name, "FmdbName": project, "ModelProjectName": project,
                       "InstanceHeapSize": 1000})

        add(item, item, {}, parent=True)                                   # WeaponRef from its parent
        add("Weapon_Sword_KokiriTwin", item, {"WeaponRef": "?W"})          # the same model project
        add("Weapon_Shield_Wood", "Weapon_Shield_Wood", {"ShieldRef": "?S"})
        add("Weapon_PoeLamp", item, {"WeaponRef": "?W", "PerimeterAnalyserRef": "?P"})
        add("Weapon_Sword_Base", item, {"WeaponRef": "?W"})
        model = b"FRES" + bytes(12) + b"\x1b\x00Mt_Weapon_Sword_Kokiri_Alb\x00" + f"{item}\x00".encode()
        raw = plain.compress(model)
        self.write(f"Model/{item}.{item}.bfres.zs", raw)
        tex = fake_bntx("Mt_Weapon_Sword_Kokiri_Alb", [bc1_block(1, 2)], fmt=0x1A)
        self.write("Tex/Mt_Weapon_Sword_Kokiri_Alb.bntx.zs", plain.compress(tex))
        self.write("RSDB/ActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(ai)))
        self.write("RSDB/GameActorInfo.Product.999.rstbl.byml.zs",
                   plain.compress(byml.dumps([{"__RowId": r["__RowId"]} for r in ai])))
        mod = os.path.join(self.dir, "modb")
        said = []
        m = build.build(self.romfs, mod, log=said.append, tunics=(), look_copies=0, blade_copies=3)
        out = os.path.join(mod, "romfs")
        self.assertIsNone(m["look_items"])
        self.assertEqual(m["blade_items"]["copies"], 3, said)
        self.assertEqual(m["blade_items"]["actors"], [item, "Weapon_Sword_KokiriTwin"])
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        model_copies = [f for f in m["blade_items"]["files"] if f.startswith("Model/")]
        self.assertEqual(len(model_copies), 3)   # once per project and number, not per item
        for n in (1, 2, 3):
            project = look_items.blade_name(item, n)
            for name in (item, "Weapon_Sword_KokiriTwin"):
                actor = look_items.blade_name(name, n)
                self.assertEqual(rows[actor]["ModelProjectName"], project)
                self.assertEqual(rows[actor]["FmdbName"], item)
                files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{actor}.pack.zs"))))
                comps = byml.loads(files[f"Actor/{actor}.engine__actor__ActorParam.bgyml"])["Components"]
                self.assertEqual(byml.loads(files[comps["ModelInfoRef"][1:]]),
                                 {"FmdbName": item, "ModelProjectName": project})
            actor = look_items.blade_name(item, n)
            # The model under the copy's project, as long as the game's, naming its own gear texture.
            got = d.decompress(build.read(os.path.join(out, f"Model/{actor}.{item}.bfres.zs")))
            name = look_items.blade_tex_name("Mt_Weapon_Sword_Kokiri_Alb", n)
            self.assertEqual(name, "W%s_Weapon_Sword_Kokiri_Alb" % "abc"[n - 1])
            self.assertEqual(len(got), len(model))
            self.assertIn(name.encode() + b"\x00", got)
            self.assertNotIn(b"Mt_Weapon_Sword_Kokiri_Alb\x00", got)
            # Its texture: the game's texels under that name, marked BLADE_MARK_BASE + n (never a look copy's
            # 1..8, a boots colour's letter or the tunic's marks).
            got = d.decompress(build.read(os.path.join(out, f"Tex/{name}.bntx.zs")))
            renamed = tex.replace(b"Mt_Weapon_Sword_Kokiri_Alb\x00", name.encode() + b"\x00")
            self.assertEqual(got, look_live.mark_bntx(renamed, look_items.BLADE_MARK_BASE + n))
            self.assertEqual(look_live.texels(got)[-1], look_live.texels(renamed)[-1] ^ (0x80 + n))
            self.assertIn(f"Tex/{name}.bntx.zs", m["blade_items"]["files"])
            for f in (f"Pack/Actor/{actor}.pack", f"Model/{actor}.{item}.bfres", f"Tex/{name}.bntx"):
                self.assertGreater(t.get(f) or 0, 0, f)
        marks = {look_items.blade_mark(n) for n in range(1, look_items.BLADE_COPIES + 1)}
        self.assertFalse(marks & set(range(1, 9)))                                   # the look copies'
        self.assertFalse(marks & {look_items.boots_mark(c) for c in look_items.COLORS})   # the boots colours'
        self.assertFalse(marks & {0xA5, 0x5A})                                       # the tunic's
        with self.assertRaises(look_items.TunicError):
            look_items.blade_tex_name("Mt_Weapon_Sword_Kokiri_Alb", look_items.BLADE_COPIES + 1)
        self.assertFalse(os.path.exists(os.path.join(out, f"Pack/Actor/{item}_Blade4.pack.zs")))
        self.assertEqual(look_items.BLADE_COPIES, 16)   # the protocol's kMaxPlayers
        for none in ("Weapon_Shield_Wood", "Weapon_PoeLamp", "Weapon_Sword_Base"):
            self.assertFalse(os.path.exists(os.path.join(out, f"Pack/Actor/{none}_Blade1.pack.zs")), none)
        m = build.build(self.romfs, os.path.join(self.dir, "modb0"), log=lambda *_: None, tunics=(), blade_copies=0)
        self.assertIsNone(m["blade_items"])

    def test_navi_copies_name_navis_own_as(self):
        # Row 316 (Status_Red): the fairy copies (Dm_Npc_Navi_Look<k>) name Navi's own AS file (its Mat_Status_Red
        # command), the game's own Dm_Npc_Navi file has none; every other item keeps its own ASRef.
        from puppet_pack import look_items
        mi = "Component/ModelInfo/{}.engine__component__ModelInfo.bgyml"

        def members_of(item):
            return {
                f"Actor/{item}.engine__actor__ActorParam.bgyml": byml.dumps(
                    {"$parent": "Work/Actor/Dm_Npc_Base.engine__actor__ActorParam.gyml",
                     "Components": {"ModelInfoRef": "?" + mi.format(item), "ASRef": f"?AS/{item}.root.asb"}}),
                mi.format(item): byml.dumps({"FmdbName": item, "ModelProjectName": "Npc_Navi",
                                             "ModelVariationAnims": [{"Fmab": "Npc_Navi_Color.fmab", "Frame": 0.0}]}),
            }

        self.assertIn(look_items.NAVI_ITEM, look_items.ITEMS)
        for slot in (1, 5):
            _, ap, _ = look_items.copy_pack(members_of("Dm_Npc_Navi"), "Dm_Npc_Navi", slot)
            comps = byml.loads(ap)["Components"]
            self.assertEqual(comps["ASRef"], "?AS/Npc_Navi.root.asb")
            self.assertEqual(comps["ModelInfoRef"], "?" + mi.format(f"Dm_Npc_Navi_Look{slot}"))
        other = "Armor_Adult_Zora"
        _, ap, _ = look_items.copy_pack(members_of(other), other, 1)
        self.assertEqual(byml.loads(ap)["Components"]["ASRef"], f"?AS/{other}.root.asb")

    def test_look_copy_keeps_the_whole_model_info(self):
        # held-piece: a copy's ModelInfo is the item's own with only the model project renamed,
        # its `$parent`s merged in (the Giant's Knife names its model only through one), so the
        # Biggoron's colour anims and the Giant's broken SubModel stay on the copies.
        from puppet_pack import look_items
        mi = "Component/ModelInfo/{}.engine__component__ModelInfo.bgyml"
        item = "Weapon_Sword_Giant"
        members = {
            f"Actor/{item}.engine__actor__ActorParam.bgyml": byml.dumps(
                {"Components": {"ModelInfoRef": "?" + mi.format(item + "_With_SubModel")}}),
            mi.format(item + "_With_SubModel"): byml.dumps({
                "$parent": "Work/" + mi.format(item)[:-len(".bgyml")] + ".gyml",
                "IsExclusiveControl": True,
                "ModelVariationAnims": [{"Fmab": "A.fmab", "Frame": 1.0}, {"Fmab": "B.fmab", "Frame": 1.0}],
                "SubModels": [{"FmdbName": "Weapon_Sword_BrokenBiggoron", "ModelProjectName": "Weapon_Sword_Biggoron",
                               "SearchModelKey": "Broken"},
                              {"FmdbName": "Other", "ModelProjectName": "Other"}],
            }),
            mi.format(item): byml.dumps({
                "DebugModelScale": {"X": 1.0, "Y": 1.0, "Z": 1.0},
                "FmdbName": "Weapon_Sword_Biggoron", "ModelProjectName": "Weapon_Sword_Biggoron",
                "ModelVariationAnims": [{"Fmab": "A.fmab", "Frame": 1.0}],
            }),
        }
        self.assertEqual(look_items.model_info(members, item)[:2], ("Weapon_Sword_Biggoron", "Weapon_Sword_Biggoron"))
        pack, ap, info = look_items.copy_pack(members, item, 2)
        got = byml.loads(info)
        self.assertNotIn("$parent", got)
        self.assertEqual(got["FmdbName"], "Weapon_Sword_Biggoron")
        self.assertEqual(got["ModelProjectName"], f"{item}_Look2")
        self.assertEqual(got["DebugModelScale"], {"X": 1.0, "Y": 1.0, "Z": 1.0})
        self.assertTrue(got["IsExclusiveControl"])
        self.assertEqual([a["Fmab"] for a in got["ModelVariationAnims"]], ["A.fmab", "B.fmab"])   # the child's list
        self.assertEqual(got["SubModels"][0]["ModelProjectName"], f"{item}_Look2")
        self.assertEqual(got["SubModels"][0]["FmdbName"], "Weapon_Sword_BrokenBiggoron")
        self.assertEqual(got["SubModels"][1]["ModelProjectName"], "Other")   # not the item's project: kept
        self.assertEqual(sarc.read(pack)[look_items.model_info_path(f"{item}_Look2")], info)
        # Its size-table entry is made from both files (crash-0116-a: build.chain_entry).
        self.assertEqual(look_items.model_info_chain(members, item),
                         [mi.format(item + "_With_SubModel"), mi.format(item)])
        self.assertIn(item, look_items.ITEMS)
        self.assertIn("Weapon_Sword_BrokenGiant", look_items.ITEMS)
        # A $parent that is not in the pack, or that loops, is said, not guessed.
        broken = dict(members)
        del broken[mi.format(item)]
        with self.assertRaises(look_items.TunicError):
            look_items.model_info(broken, item)
        looped = dict(members)
        looped[mi.format(item)] = byml.dumps({"$parent": "Work/" + mi.format(item + "_With_SubModel")[:-6] + ".gyml"})
        with self.assertRaises(look_items.TunicError):
            look_items.model_info(looped, item)

    def retarget_on(self):
        from puppet_pack import look_items
        old = look_items.COPY_RETARGET
        look_items.COPY_RETARGET = True
        self.addCleanup(setattr, look_items, "COPY_RETARGET", old)

    def test_look_copy_keeps_the_items_animation_param(self):
        # Row 198 (gear-colour-198-3, lane gc198-l5b): the game did not make a shield copy that has its own
        # IsRetarget AnimationParam, even sized with room (both games: 'shield copy Weapon_Shield_Hylian_Look1 was
        # not made by the game'); the puppet wore the game's shield, drawn in the viewer's own colours. By default no
        # copy (Look slot, neutral, blade) gets one: its ActorParam keeps the item's AnimationRef, no new file, no
        # size-table entry for it.
        from puppet_pack import look_items, zs
        self.assertFalse(look_items.COPY_RETARGET)
        item, _, _ = self.add_hylian_shield(anim_entry=5344)
        mod = os.path.join(self.dir, "mod")
        said = []
        m = build.build(self.romfs, mod, log=said.append, tunics=("red",), look_copies=4)
        self.assertIsNotNone(m["look_items"], said)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        game = sarc.read(d.decompress(build.read(os.path.join(self.romfs, f"Pack/Actor/{item}.pack.zs"))))
        item_ref = byml.loads(game[look_items.actor_param_path(item)])["Components"]["AnimationRef"]
        for k in range(1, m["look_items"]["neutral"] + 1):
            actor = look_items.actor_name(item, k)
            files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{actor}.pack.zs"))))
            path = look_items.animation_param_path(actor)
            self.assertNotIn(path, files, actor)
            self.assertIsNone(t.get(path), actor)
            comps = byml.loads(files[look_items.actor_param_path(actor)])["Components"]
            self.assertEqual(comps["AnimationRef"], item_ref, actor)
            self.assertNotIn(b"IsRetarget", b"".join(v for n, v in files.items() if "AnimationParam" in n), actor)

    def test_animated_look_copy_keeps_the_model_project(self):
        # Row 320 (the row 184 back-hang, seen as "a Deku Shield": the child's Hylian Shield copy hung turned on a
        # puppet's back, its wooden back face out): the game plays an item's clips on the model project they were
        # made for, and a retargeted copy is refused (row 198). So a copy of an item whose AnimationParam names
        # resources keeps the item's model project, with a model of its own in it (as the game's own doors and
        # masks): FmdbName `L<k>_` + the item's [3:], as long, the same dictionary bit; the model's name and file
        # name changed to it, its gear textures the slot's as before. The AnimationParam stays the item's.
        from puppet_pack import look_items, tunic, zs
        item, model, _ = self.add_hylian_shield(anim_entry=5344)
        mod = os.path.join(self.dir, "mod")
        said = []
        m = build.build(self.romfs, mod, log=said.append, tunics=("red",), look_copies=4)
        self.assertEqual(m["look_items"]["actors"], [item], said)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        game = sarc.read(d.decompress(build.read(os.path.join(self.romfs, f"Pack/Actor/{item}.pack.zs"))))
        item_ref = byml.loads(game[look_items.actor_param_path(item)])["Components"]["AnimationRef"]
        self.assertEqual(m["look_items"]["twins"], [item])
        for k in range(1, m["look_items"]["neutral"] + 1):
            # The 0.12.0 copy, as it was (the fallback): its own project, the item's FmdbName.
            plain_copy = look_items.actor_name(item, k)
            self.assertEqual((rows[plain_copy]["ModelProjectName"], rows[plain_copy]["FmdbName"]), (plain_copy, item))
            files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{plain_copy}.pack.zs"))))
            comps = byml.loads(files[look_items.actor_param_path(plain_copy)])["Components"]
            self.assertEqual(byml.loads(files[comps["ModelInfoRef"][1:]]), {"FmdbName": item, "ModelProjectName": plain_copy})
            got = d.decompress(build.read(os.path.join(out, f"Model/{plain_copy}.{item}.bfres.zs")))
            self.assertEqual(got, model.replace(b"Mt_Weapon_Shield_Hylian_Alb\x00", f"C{k}_Weapon_Shield_Hylian_Alb\x00".encode()))
            # Its twin in the item's own project.
            actor = look_items.twin_name(plain_copy)
            self.assertEqual(actor, f"{item}_Look{k}_A")
            fm = f"L{k}_pon_Shield_Hylian"
            self.assertEqual(look_items.copy_fmdb(item, look_items.look_tag(k)), fm)
            self.assertEqual((len(fm), tunic._dict_bit(fm)), (len(item), tunic._dict_bit(item)))
            self.assertEqual(rows[actor]["ModelProjectName"], item)   # the item's: its clips play on it
            self.assertEqual(rows[actor]["FmdbName"], fm)
            self.assertEqual(rows[actor]["ActorName"], actor)
            files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{actor}.pack.zs"))))
            comps = byml.loads(files[look_items.actor_param_path(actor)])["Components"]
            self.assertEqual(byml.loads(files[comps["ModelInfoRef"][1:]]), {"FmdbName": fm, "ModelProjectName": item})
            self.assertEqual(comps["AnimationRef"], item_ref)
            self.assertNotIn(look_items.animation_param_path(actor), files)
            m_rel = f"Model/{item}.{fm}.bfres"
            got = d.decompress(build.read(os.path.join(out, m_rel + ".zs")))
            self.assertEqual(len(got), len(model))
            self.assertIn(struct.pack("<H", len(fm)) + fm.encode() + b"\x00", got)            # the model's name
            self.assertIn(f"{item}.{fm}\x00".encode(), got)                                   # the file's
            self.assertNotIn(struct.pack("<H", len(item)) + f"{item}\x00".encode(), got)
            self.assertIn(f"C{k}_Weapon_Shield_Hylian_Alb\x00".encode(), got)                  # the slot's texture
            self.assertIn(m_rel + ".zs", m["look_items"]["files"])
            self.assertGreater(t.get(m_rel) or 0, 0)
            self.assertFalse(os.path.exists(os.path.join(out, f"Model/{actor}.{item}.bfres.zs")))   # no own project
            self.assertIn(f"Pack/Actor/{actor}.pack.zs", m["look_items"]["files"])
        # The game's own model and pack are not in the pack.
        self.assertFalse(os.path.exists(os.path.join(out, f"Model/{item}.{item}.bfres.zs")))
        self.assertFalse(os.path.exists(os.path.join(out, f"Pack/Actor/{item}.pack.zs")))
        # A model whose name is not there once: no twins (said); its 0.12.0 copies are made all the same.
        self.write(f"Model/{item}.{item}.bfres.zs", zstandard.ZstdCompressor().compress(b"FRES" + bytes(12)))
        said = []
        out2 = os.path.join(self.dir, "mod2")
        m = build.build(self.romfs, out2, log=said.append, tunics=("red",), look_copies=4)
        self.assertEqual((m["look_items"]["actors"], m["look_items"]["twins"]), ([item], []))
        self.assertTrue(any(item in line and "no twins" in line for line in said), said)
        self.assertTrue(os.path.exists(os.path.join(out2, "romfs", f"Pack/Actor/{item}_Look1.pack.zs")))
        self.assertFalse(os.path.exists(os.path.join(out2, "romfs", f"Pack/Actor/{item}_Look1_A.pack.zs")))

    def test_animated_blade_copies_keep_the_model_project(self):
        # Row 320, the wearer copies the same way: a held item whose AnimationParam names resources (the Deku Stick,
        # the bottles, the fishing rod) keeps its model project; one model per number in it (`B<letter>_`), shared
        # by the items on that model.
        from puppet_pack import look_items, zs
        plain = zstandard.ZstdCompressor()
        d = zs.Dicts.from_romfs(self.romfs)
        ai = byml.loads(d.decompress(build.read(os.path.join(self.romfs, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))
        project = "Item_DekuStick"
        an = "Component/AnimationParam/Item_DekuStick.engine__component__AnimationParam.bgyml"
        for name in ("Weapon_DekuStick", "Weapon_DekuStickTwin"):
            info = f"Component/ModelInfo/{name}.engine__component__ModelInfo.bgyml"
            members = {info: byml.dumps({"FmdbName": project, "ModelProjectName": project}),
                       an: byml.dumps({"AnimationResources": [{"ModelProjectName": "Item_DekuStick_Animation"}]}),
                       f"Actor/{name}.engine__actor__ActorParam.bgyml": byml.dumps(
                           {"Components": {"WeaponRef": "?W", "ModelInfoRef": "?" + info, "AnimationRef": "?" + an}})}
            self.write(f"Pack/Actor/{name}.pack.zs", plain.compress(sarc.write(members)))
            ai.append({"__RowId": name, "ActorName": name, "FmdbName": project, "ModelProjectName": project})
        model = b"FRES" + bytes(12) + struct.pack("<H", len(project)) + f"{project}\x00".encode()
        self.write(f"Model/{project}.{project}.bfres.zs", plain.compress(model))
        self.write(f"Model/{project}.{project}_Small.bfres.zs", plain.compress(model))   # (not its ModelInfo's)
        self.write("RSDB/ActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(ai)))
        self.write("RSDB/GameActorInfo.Product.999.rstbl.byml.zs",
                   plain.compress(byml.dumps([{"__RowId": r["__RowId"]} for r in ai])))
        mod = os.path.join(self.dir, "modd")
        said = []
        m = build.build(self.romfs, mod, log=said.append, tunics=(), look_copies=0, blade_copies=2)
        out = os.path.join(mod, "romfs")
        self.assertEqual(m["blade_items"]["actors"], ["Weapon_DekuStick", "Weapon_DekuStickTwin"], said)
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(m["blade_items"]["twins"], ["Weapon_DekuStick", "Weapon_DekuStickTwin"])
        self.assertEqual(sorted(f for f in m["blade_items"]["files"] if f.startswith("Model/")),
                         [f"Model/{project}.Ba_m_DekuStick.bfres.zs", f"Model/{project}.Bb_m_DekuStick.bfres.zs",
                          f"Model/{project}_Blade1.{project}.bfres.zs", f"Model/{project}_Blade1.{project}_Small.bfres.zs",
                          f"Model/{project}_Blade2.{project}.bfres.zs", f"Model/{project}_Blade2.{project}_Small.bfres.zs"])
        for n, fm in ((1, "Ba_m_DekuStick"), (2, "Bb_m_DekuStick")):
            for name in ("Weapon_DekuStick", "Weapon_DekuStickTwin"):
                plain_copy = look_items.blade_name(name, n)   # (0.12.0's, the fallback)
                self.assertEqual((rows[plain_copy]["ModelProjectName"], rows[plain_copy]["FmdbName"]),
                                 (f"{project}_Blade{n}", project))
                actor = look_items.twin_name(plain_copy)
                self.assertEqual((rows[actor]["ModelProjectName"], rows[actor]["FmdbName"]), (project, fm))
                files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{actor}.pack.zs"))))
                comps = byml.loads(files[f"Actor/{actor}.engine__actor__ActorParam.bgyml"])["Components"]
                self.assertEqual(byml.loads(files[comps["ModelInfoRef"][1:]]), {"FmdbName": fm, "ModelProjectName": project})
                self.assertEqual(comps["AnimationRef"], "?" + an)
            got = d.decompress(build.read(os.path.join(out, f"Model/{project}.{fm}.bfres.zs")))
            self.assertIn(struct.pack("<H", len(fm)) + f"{fm}\x00".encode(), got)
            self.assertEqual(d.decompress(build.read(os.path.join(out, f"Model/{project}_Blade{n}.{project}.bfres.zs"))),
                             model)   # (0.12.0's: the game's bytes)

    def test_copy_fmdb_names(self):
        # Row 320: a copy's FmdbName in the item's project, and what is refused rather than guessed.
        from puppet_pack import look_items
        self.assertEqual(look_items.copy_fmdb("Item_DekuStick", look_items.blade_tag(1)), "Ba_m_DekuStick")
        self.assertEqual(look_items.copy_fmdb("Armor_Adult_Goron", look_items.look_tag(9)), "L9_or_Adult_Goron")
        self.assertEqual(look_items.blade_tag(16), "Bp")
        # G5 (0.13.0): the pool's 15 copies and the neutral 16th, one character each (CoopLookParts::kCopyChars).
        self.assertEqual(look_items.COPIES, 15)
        self.assertEqual(len(look_items.COPY_CHARS), look_items.COPIES + 1)
        self.assertEqual(look_items.look_tag(10), "La")
        self.assertEqual(look_items.look_tag(16), "Lg")
        self.assertEqual(look_items.tex_name("Mt_Weapon_Shield_Hylian_Alb", 15), "Cf_Weapon_Shield_Hylian_Alb")
        self.assertEqual(look_items.tex_name("Npc_Navi_Body_Alb", 12), "Ccn_Navi_Body_Alb")
        names = {look_items.tex_name("Mt_Weapon_Shield_Hylian_Alb", k) for k in range(1, 17)}
        self.assertEqual(len(names), 16)
        self.assertEqual({len(n) for n in names}, {len("Mt_Weapon_Shield_Hylian_Alb")})   # as long
        self.assertEqual(look_items.copy_fmdb("Armor_Adult_Goron", look_items.look_tag(13)), "Ld_or_Adult_Goron")
        with self.assertRaises(look_items.TunicError):
            look_items.tex_name("Mt_Weapon_Shield_Hylian_Alb", 17)
        for bad in (lambda: look_items.copy_fmdb("Abc", "L1"), lambda: look_items.copy_fmdb("Abcd", "L"),
                    lambda: look_items.copy_fmdb("L1_x", "L1"), lambda: look_items.look_tag(17), lambda: look_items.look_tag(0),
                    lambda: look_items.blade_tag(17)):
            with self.assertRaises(look_items.TunicError):
                bad()
        # The model's name must be there exactly once (u16 length + name + NUL); the file's name is changed with it.
        model = b"FRES" + struct.pack("<H", 6) + b"Item_A\x00" + struct.pack("<H", 13) + b"Item_A.Item_A\x00"
        got = look_items.model_in_project(model, "Item_A", "Item_A", "Bc")
        self.assertEqual(got, b"FRES" + struct.pack("<H", 6) + b"Bc_m_A\x00" + struct.pack("<H", 13) + b"Item_A.Bc_m_A\x00")
        for bad in (b"FRES", model + struct.pack("<H", 6) + b"Item_A\x00"):
            with self.assertRaises(look_items.TunicError):
                look_items.model_in_project(bad, "Item_A", "Item_A", "Bc")

    def test_animated_items_keep_project_only_with_resources(self):
        from puppet_pack import look_items
        ap = "Actor/{}.engine__actor__ActorParam.bgyml"
        an = "Component/AnimationParam/{}.engine__component__AnimationParam.bgyml"

        def members(res):
            m = {ap.format("X"): byml.dumps({"Components": {"AnimationRef": "?" + an.format("X")}})}
            m[an.format("X")] = byml.dumps({"AnimationResources": res} if res is not None else {})
            return m
        self.assertTrue(look_items.keeps_project(members([{"ModelProjectName": "X_Animation"}]), "X"))
        self.assertFalse(look_items.keeps_project(members([]), "X"))      # the swords' (no clips of their own)
        self.assertFalse(look_items.keeps_project(members(None), "X"))
        self.assertFalse(look_items.keeps_project({ap.format("X"): byml.dumps({"Components": {}})}, "X"))
        self.retarget_on()   # (row 184's switch: the retargeted param instead)
        self.assertFalse(look_items.keeps_project(members([{"ModelProjectName": "X_Animation"}]), "X"))

    def test_look_copy_retargets_its_animations(self):
        # Row 184: a copy names a model project of its own, so the item's animation project plays on it
        # only retargeted (as the game's child Epona plays the adult's clips). The copy gets its own
        # AnimationParam with IsRetarget on every resource; the item's own file stays as it was.
        # (Row 198: off by default, look_items.COPY_RETARGET; this is the param the switch gives back.)
        from puppet_pack import look_items
        self.retarget_on()
        ap = "Actor/{}.engine__actor__ActorParam.bgyml"
        mi = "Component/ModelInfo/{}.engine__component__ModelInfo.bgyml"
        an = "Component/AnimationParam/{}.engine__component__AnimationParam.bgyml"
        item = "Weapon_Shield_Hylian"
        game_anim = byml.dumps({"AnimationResources": [{"ModelProjectName": "Weapon_Shield_Hylian_Animation"},
                                                       {"IsRetarget": True, "ModelProjectName": "Other"}]})
        members = {
            ap.format(item): byml.dumps({"Components": {"ModelInfoRef": "?" + mi.format(item),
                                                        "AnimationRef": "?" + an.format(item),
                                                        "ASRef": "?AS/Weapon_Shield_Hylian.root.asb"}}),
            mi.format(item): byml.dumps({"FmdbName": item, "ModelProjectName": item}),
            an.format(item): game_anim,
        }
        actor = look_items.actor_name(item, 1)
        pack, ap_bytes, _ = look_items.copy_pack(members, item, 1)
        files = sarc.read(pack)
        comps = byml.loads(ap_bytes)["Components"]
        self.assertEqual(comps["AnimationRef"], "?" + an.format(actor))
        self.assertEqual(comps["ASRef"], "?AS/Weapon_Shield_Hylian.root.asb")   # its AS and AI stay the game's
        got = byml.loads(files[an.format(actor)])
        self.assertEqual(got["AnimationResources"],
                         [{"IsRetarget": True, "ModelProjectName": "Weapon_Shield_Hylian_Animation"},
                          {"IsRetarget": True, "ModelProjectName": "Other"}])
        self.assertEqual(files[an.format(item)], game_anim)   # the item's own, untouched
        self.assertEqual(look_items.item_animation_param(members, item)[0], an.format(item))
        # A blade copy (copy_pack_as with a shared project) gets the same.
        pack2, ap2, _ = look_items.copy_pack_as(members, item, "Weapon_Shield_Hylian_Blade1", "P_Blade1")
        self.assertEqual(byml.loads(ap2)["Components"]["AnimationRef"],
                         "?" + an.format("Weapon_Shield_Hylian_Blade1"))
        self.assertIn(an.format("Weapon_Shield_Hylian_Blade1"), sarc.read(pack2))
        # The swords' AnimationParam has no resources: nothing to retarget, the copy keeps the game's ref.
        sword = "Weapon_Sword_Kokiri"
        common = an.format("EquipItemCommon")
        swords = {
            ap.format(sword): byml.dumps({"Components": {"ModelInfoRef": "?" + mi.format(sword),
                                                         "AnimationRef": "?" + common}}),
            mi.format(sword): byml.dumps({"FmdbName": sword, "ModelProjectName": sword}),
            common: byml.dumps({}),
        }
        self.assertIsNone(look_items.copy_animation_param(swords, sword, look_items.actor_name(sword, 1)))
        _, sap, _ = look_items.copy_pack(swords, sword, 1)
        self.assertEqual(byml.loads(sap)["Components"]["AnimationRef"], "?" + common)
        # No AnimationRef at all (the gauntlets): None, no file.
        bare = {ap.format(sword): byml.dumps({"Components": {"ModelInfoRef": "?" + mi.format(sword)}}),
                mi.format(sword): swords[mi.format(sword)]}
        self.assertIsNone(look_items.copy_animation_param(bare, sword, look_items.actor_name(sword, 1)))

    def test_build_from_nup_has_the_gear(self):
        # The 0.11.0 kit made its pack from the player's .nup, which took out only dumpcheck's files:
        # coop_look/gear.bin had the boots alone (your own sword, shields and gauntlets kept the
        # game's colours) and no item copies were made (the puppets' gear neither).
        from puppet_pack import look_live
        item, model, _ = self.add_hylian_shield()
        # Every model of the item's project (a shield's burnt one too), not one hit per pattern.
        self.write(f"Model/{item}.{item}_fracture.bfres.zs", zstandard.ZstdCompressor().compress(model))
        tid = int(dumpcheck.TITLE_ID, 16)
        game = os.path.join(self.dir, "game.nup")
        nup.write_nup(game, [(tid | 0x800, 0x20000, nup.KIND_UPDATE,
                              {k: (v, nup.CODEC_RAW) for k, v in self.romfs_files().items()})])
        with nup.Nup(game) as n:
            from puppet_pack import zs
            got = build.nup_look_files(n, zs.Dicts.from_romfs(self.romfs))
        self.assertEqual(sorted(got), ["Model/Weapon_Shield_Hylian.Weapon_Shield_Hylian.bfres.zs",
                                       "Model/Weapon_Shield_Hylian.Weapon_Shield_Hylian_fracture.bfres.zs",
                                       "Pack/Actor/Weapon_Shield_Hylian.pack.zs",
                                       "Tex/Mt_Weapon_Shield_Hylian_Alb.bntx.zs"])
        a, b = os.path.join(self.dir, "gear_dir"), os.path.join(self.dir, "gear_nup")
        quiet = io.StringIO()
        with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
            self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", a, "--any-version"]), 0)
            self.assertEqual(build.main(["--romfs", game, "--mod-dir", b, "--any-version"]), 0)
        gear = os.path.join(look_live.DIR, look_live.GEAR_FILE)
        names = [n for n, _ in look_live.unpack(build.read(os.path.join(b, gear)))]
        self.assertIn("Mt_Weapon_Shield_Hylian_Alb", names)
        self.assertEqual(build.read(os.path.join(a, gear)), build.read(os.path.join(b, gear)))
        ma, mb = (json.loads(build.read(os.path.join(d, "coop_puppet.json"))) for d in (a, b))
        self.assertEqual(mb["look_items"]["actors"], [item])
        self.assertEqual(ma["look_items"], mb["look_items"])

    def test_look_copy_animation_param_has_room(self):
        # Row 198 (0.11.9): a copy's AnimationParam adds IsRetarget (row 184), and the game parses a param in a heap
        # of its size-table entry, which grows with its fields (the game's own: 5344 for one resource, 5376 with
        # IsRetarget). Sized as the item's, the game refused to make every shield copy (the puppets kept the game's
        # shield, drawn in your own colours). Every copy, the neutral one too, gets room for what it adds.
        # (Row 198 again: the game refused them sized so too; off by default, COPY_RETARGET.)
        from puppet_pack import look_items, zs
        self.retarget_on()
        item, _, _ = self.add_hylian_shield(anim_entry=5344)
        mod = os.path.join(self.dir, "mod")
        said = []
        m = build.build(self.romfs, mod, log=said.append, tunics=("red",), look_copies=4)
        self.assertIsNotNone(m["look_items"], said)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        for k in range(1, m["look_items"]["neutral"] + 1):
            actor = look_items.actor_name(item, k)
            files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{actor}.pack.zs"))))
            path = look_items.animation_param_path(actor)
            self.assertEqual(byml.loads(files[path])["AnimationResources"],
                             [{"IsRetarget": True, "ModelProjectName": f"{item}_Animation"}])
            self.assertEqual(t.get(path), 5344 + look_items.RETARGET_ROOM, actor)
            self.assertGreaterEqual(t.get(path), 5376)   # (the game's own entry of that shape)
        # The rule alone: one resource without the field gets the room; one that had it, or none, gets nothing more.
        an = "Component/AnimationParam/{}.engine__component__AnimationParam.bgyml"
        ap = "Actor/{}.engine__actor__ActorParam.bgyml"

        def members(resources):
            return {ap.format(item): byml.dumps({"Components": {"AnimationRef": "?" + an.format(item)}}),
                    an.format(item): byml.dumps({"AnimationResources": resources})}
        two = members([{"ModelProjectName": "A"}, {"IsRetarget": False, "ModelProjectName": "B"}])
        self.assertEqual(look_items.copy_animation_param_entry(two, item, 5464, b"x", 0),
                         5464 + look_items.RETARGET_ROOM)
        self.assertEqual(look_items.copy_animation_param_entry(members([{"IsRetarget": True, "ModelProjectName": "A"}]),
                                                               item, 5376, b"x", 0), 5376)
        self.assertEqual(look_items.copy_animation_param_entry(two, item, 10, b"x" * 100, 0x1000), 100 + 0x1000)

    def test_look_item_names(self):
        from puppet_pack import look_items, look_live
        for g in look_live.GEAR:
            for k in (1, 4):
                self.assertEqual(len(look_items.tex_name(g, k)), len(g))
        self.assertEqual(look_items.tex_name("Mt_Weapon_Sword_Biggoron_Alb.00", 3), "C3_Weapon_Sword_Biggoron_Alb.00")
        with self.assertRaises(look_items.TunicError):
            look_items.tex_name("Angin_Tile_A_Alb", 1)
        self.assertEqual(look_items.actor_name("Armor_Adult_Zora", 2), "Armor_Adult_Zora_Look2")
        # Row 316: Navi's own textures (Npc_ -> C<k>n_, the module's SlotName) and the fairy's copies.
        self.assertEqual(look_items.tex_name("Npc_Navi_Wings_Alb.00", 2), "C2n_Navi_Wings_Alb.00")
        self.assertEqual(look_items.tex_name("Mt_Hair_Dm_Npc_Navi_Alb", 9), "C9_Hair_Dm_Npc_Navi_Alb")
        self.assertIn("Dm_Npc_Navi", look_items.ITEMS)
        for g in ("Npc_Navi_Body_Alb.00", "Npc_Navi_Wings_Emc.01", "Mt_Hair_Dm_Npc_Navi_Alb"):
            self.assertIn(g, look_live.GEAR)

    def test_build_liftable_auto_without_ruto(self):
        # Row 317: the kit's pack asks for liftable="auto" (--puppet-liftable=auto): a romfs without Ruto's pack makes
        # the pack without lifting (a note), never a failed pack; --puppet-liftable alone stays strict.
        said = []
        m = build.build(self.romfs, os.path.join(self.dir, "mod-auto"), log=said.append, liftable="auto")
        self.assertNotIn("liftable", m)
        self.assertTrue(any("--puppet-liftable auto" in s and "no lifting" in s for s in said), said)
        with self.assertRaises(build.BuildError):
            build.build(self.romfs, os.path.join(self.dir, "mod-strict"), log=lambda *_: None, liftable=True)

    def test_build_cloth_falls_back(self):
        # Row 313: cloth is on by default; a puppet whose cloth cannot be made is built without it (a note), never a
        # failed pack (a failed pack shows no other player at all).
        from unittest import mock
        real = build.puppet_cloth

        def no_cloth(members, player_components, actor, *a, **k):
            if actor == "CoopPuppet_Adult":
                raise build.BuildError("no cloth key")
            return real(members, player_components, actor, *a, **k)
        said = []
        with mock.patch.object(build, "puppet_cloth", no_cloth):
            build.build(self.romfs, os.path.join(self.dir, "mod-cloth"), log=said.append)
        self.assertTrue(any("note: cloth: CoopPuppet_Adult" in s and "no cloth physics" in s for s in said), said)
        self.assertFalse(any("note: cloth: CoopPuppet_Child:" in s for s in said), said)

    def test_cloth_default_on(self):
        # Row 313 DONE MEANS ON: build() and the command line make cloth unless --no-cloth is given.
        import inspect
        self.assertTrue(inspect.signature(build.build).parameters["cloth"].default)

    def test_build(self):
        from puppet_pack import zs
        before = {}
        for root, _, names in os.walk(self.romfs):
            for n in names:
                p = os.path.join(root, n)
                before[p] = build.read(p)
        mod = os.path.join(self.dir, "mod")
        m = build.build(self.romfs, mod, log=lambda *_: None)
        # Input untouched.
        for p, b in before.items():
            self.assertEqual(build.read(p), b)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        for v in ("Child", "Adult"):
            raw = build.read(os.path.join(out, f"Pack/Actor/CoopPuppet_{v}.pack.zs"))
            self.assertEqual(zs.frame_dict_id(raw), 4)
            files = sarc.read(d.decompress(raw))
            self.assertIn(f"Actor/CoopPuppet_{v}.engine__actor__ActorParam.bgyml", files)
        ai_raw = build.read(os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))
        self.assertEqual(zs.frame_dict_id(ai_raw), 0)
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(ai_raw))}
        self.assertEqual(list(rows), ["Animal", "CoopPuppet_Adult", "CoopPuppet_Child", "Player_Adult",
                                      "Player_Base", "Player_Child"])
        # Each puppet keeps its player's instance heap; the game's rows stay.
        self.assertEqual(rows["CoopPuppet_Adult"]["InstanceHeapSize"], 10245064)
        self.assertEqual(rows["CoopPuppet_Child"]["InstanceHeapSize"], 5692448)
        self.assertEqual(rows["Player_Adult"]["InstanceHeapSize"], 10245064)
        self.assertEqual(rows["CoopPuppet_Adult"]["SLinkUserName"], "Player_Adult")
        gai = byml.loads(d.decompress(build.read(os.path.join(out, "RSDB/GameActorInfo.Product.999.rstbl.byml.zs"))))
        self.assertIn({"__RowId": "CoopPuppet_Child"}, gai)
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertGreater(t.get("Pack/Actor/CoopPuppet_Child.pack"), 0)
        # Issue 111: the merged ActorParam gets the player's entry plus Player_Base's.
        self.assertEqual(t.get("Actor/CoopPuppet_Adult.engine__actor__ActorParam.bgyml"), 8000 + 13336)
        self.assertEqual(t.get("Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"), 8000 + 13336)
        self.assertEqual(t.get("Actor/Player_Adult.engine__actor__ActorParam.bgyml"), 8000)
        self.assertGreaterEqual(t.get("RSDB/ActorInfo.Product.999.rstbl.byml"), 1000)
        man = json.loads(build.read(os.path.join(mod, "coop_puppet.json")))
        self.assertEqual([a["actor"] for a in man["actors"]], ["CoopPuppet_Child", "CoopPuppet_Adult"])
        self.assertIs(man["sound"], True)
        self.assertEqual(man["footsteps"], "puppet")
        # row 707 phase 2: the native copies' own footstep param (none made in this romfs: no copy, "player")
        self.assertEqual(man["native_footsteps"], "puppet" if man["native_copies"] else "player")
        self.assertIsNone(man["sound_user"])
        # The puppet's footstep param has its own entry; the made-up table has none for the
        # player's file, so it is the file plus the margin.
        for a in man["actors"]:
            fs = a["footstep"]
            self.assertEqual(fs["param"], f"Component/SoundFootStepParam/{a['actor']}.game__component__SoundFootStepParam.bgyml")
            self.assertEqual(t.get(fs["param"]), fs["size"])
            self.assertGreater(fs["size"], build.PACK_SIZE_MARGIN)
        self.assertEqual(man["shots"], [])  # the made-up romfs has no shootables
        self.assertEqual(man["impacts"], [])  # nor the Business Scrub's seed
        self.assertEqual([a["instance_heap"] for a in man["actors"]], [5692448, 10245064])
        self.assertEqual([a["param_size"] for a in man["actors"]], [21336, 21336])
        for a in man["actors"]:
            self.assertIn("EquipmentUser_Weapon", a["equipment_keys"])
            self.assertIn("EquipmentUser_Shield", a["equipment_keys"])
        self.assertEqual(man["tool_sha256"], build.tool_hash())  # the kit compares it (pack-hint)
        # Running again gives the same files.
        first = {r: build.read(os.path.join(out, r)) for r in
                 ("RSDB/ActorInfo.Product.999.rstbl.byml.zs", "Pack/Actor/CoopPuppet_Child.pack.zs")}
        build.build(self.romfs, mod, log=lambda *_: None)
        for r, b in first.items():
            self.assertEqual(build.read(os.path.join(out, r)), b)

    def test_build_impacts(self):
        # Issue 166: with the Business Scrub seed's pack in the romfs, the impacts are made.
        from puppet_pack import zs
        d = zs.Dicts.from_romfs(self.romfs)
        scrub = {"Actor/Shootable_ScrubBusinessSees.engine__actor__ActorParam.bgyml":
                 byml.dumps({"Components": {}}), build.IMPACT_TEMPLATE: fake_emit_ainb()}
        self.write("Pack/Actor/Shootable_ScrubBusinessSees.pack.zs", d.compress(sarc.write(scrub), "pack.zsdic"))
        ai = byml.loads(self.ai_bytes) + [{"__RowId": "Shootable_ScrubBusinessSees", "InstanceHeapSize": 129832,
                                           "ELinkUserName": "Shootable_ScrubBusinessSees"}]
        ai.sort(key=lambda r: r["__RowId"])
        self.write("RSDB/ActorInfo.Product.999.rstbl.byml.zs", zstandard.ZstdCompressor().compress(byml.dumps(ai)))
        mod = os.path.join(self.dir, "mod")
        build.build(self.romfs, mod, log=lambda *_: None)
        man = json.loads(build.read(os.path.join(mod, "coop_puppet.json")))
        self.assertEqual([(i["actor"], i["elink"], i["slink"], i["key"]) for i in man["impacts"]],
                         [tuple(i) for i in build.IMPACTS])
        out = os.path.join(mod, "romfs")
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(rows["CoopHit_Arrow"]["ELinkUserName"], "NormalArrow")
        self.assertEqual(rows["CoopHit_Arrow"]["SLinkUserName"], "NormalArrow")
        self.assertNotIn("ELinkUserName", rows["CoopHit_ArrowSound"])
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        for i in man["impacts"]:
            files = sarc.read(d.decompress(build.read(os.path.join(out, i["pack"]))))
            self.assertEqual(sorted(files), i["members"])
            for m in i["members"]:
                self.assertGreater(t.get(m), len(files[m]))
            self.assertGreater(t.get(i["pack"][:-3]), 0)

    def test_build_heap_switch(self):
        from puppet_pack import zs
        mod = os.path.join(self.dir, "mod2")
        m = build.build(self.romfs, mod, log=lambda *_: None, heaps={"CoopPuppet_Adult": 20000000})
        self.assertEqual([a["instance_heap"] for a in m["actors"]], [5692448, 20000000])
        rows = byml.loads(zs.Dicts.from_romfs(self.romfs).decompress(build.read(
            os.path.join(mod, "romfs", "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))
        heap = {r["__RowId"]: r.get("InstanceHeapSize") for r in rows}
        self.assertEqual(heap["CoopPuppet_Adult"], 20000000)
        self.assertEqual(heap["Player_Adult"], 10245064)  # the switch never touches the game's row

    def test_missing_parent_size_fails(self):
        t = rstb.Rstb()
        t.set("RSDB/ActorInfo.Product.999.rstbl.byml", 1000)
        t.set("RSDB/GameActorInfo.Product.999.rstbl.byml", 500)
        for v in ("Child", "Adult"):
            t.set(f"Actor/Player_{v}.engine__actor__ActorParam.bgyml", 8000)
        self.write("System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs",
                   zstandard.ZstdCompressor().compress(t.dumps()))
        with self.assertRaises(build.BuildError):
            build.build(self.romfs, os.path.join(self.dir, "mod4"), log=lambda *_: None)

    def test_main_heap_switch(self):
        mod = os.path.join(self.dir, "mod3")
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--heap", "Bad=1", "--any-version"]), 2)
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version",
                                     "--heap", "CoopPuppet_Adult=20000000"]), 0)
        man = json.loads(build.read(os.path.join(mod, "coop_puppet.json")))
        self.assertEqual(man["actors"][1]["instance_heap"], 20000000)

    def test_footstep_size_follows_player_entry(self):
        from puppet_pack import zs
        d = zs.Dicts.from_romfs(self.romfs)
        rs = "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(self.romfs, rs))))
        t.set("Component/SoundFootStepParam/Player_Child.game__component__SoundFootStepParam.bgyml", 5584)
        self.write(rs, zstandard.ZstdCompressor().compress(t.dumps()))
        m = build.build(self.romfs, os.path.join(self.dir, "mod6"), log=lambda *_: None)
        child = m["actors"][0]["footstep"]
        self.assertGreaterEqual(child["size"], 5584)
        self.assertLess(child["size"], 5584 + 0x200)

    def test_main_no_seed_trail(self):
        # Issue 198 (row 8): the seed trail stand-in is in the pack by default; --no-seed-trail leaves it
        # out, --seed-trail (the default now) still works.
        from unittest import mock
        mod = os.path.join(self.dir, "mod7")
        for extra, want in (([], True), (["--no-seed-trail"], False), (["--seed-trail"], True),
                            (["--seed-trail", "--no-seed-trail"], False)):
            with mock.patch.object(build, "build", return_value={}) as b:
                build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version"] + extra)
            self.assertIs(b.call_args.kwargs["stand_in_effects"], want)
        # The real build takes it too (this romfs has no stand-in sources, so nothing changes).
        m = build.build(self.romfs, os.path.join(self.dir, "mod8"), log=lambda *_: None,
                        stand_in_effects=False)
        self.assertTrue(all(s["effect"] is None for s in m["shots"]))

    def test_main_player_footsteps(self):
        from puppet_pack import zs
        mod = os.path.join(self.dir, "mod5")
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version",
                                     "--player-footsteps"]), 0)
        man = json.loads(build.read(os.path.join(mod, "coop_puppet.json")))
        self.assertIs(man["sound"], True)
        self.assertEqual(man["footsteps"], "player")
        self.assertEqual(man["native_footsteps"], "player")
        self.assertEqual([a["footstep"] for a in man["actors"] if not a["tunic"]], [None, None])
        d = zs.Dicts.from_romfs(self.romfs)
        files = sarc.read(d.decompress(build.read(os.path.join(mod, "romfs", "Pack/Actor/CoopPuppet_Child.pack.zs"))))
        self.assertIn("Component/SoundFootStepParam/Player_Child.game__component__SoundFootStepParam.bgyml", files)
        self.assertNotIn("Component/SoundFootStepParam/CoopPuppet_Child.game__component__SoundFootStepParam.bgyml", files)

    def test_main_sound_user(self):
        from puppet_pack import zs
        mod = os.path.join(self.dir, "mod7")
        # Only an SLink user some actor has.
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version",
                                     "--sound-user", "Nobody"]), 1)
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version",
                                     "--sound-user", "Player_Adult"]), 0)
        man = json.loads(build.read(os.path.join(mod, "coop_puppet.json")))
        self.assertEqual(man["sound_user"], "Player_Adult")
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(rows["CoopPuppet_Child"]["SLinkUserName"], "Player_Adult")
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertGreater(t.get("Component/SLink/CoopPuppet_Child.engine__component__SLinkParam.bgyml"), 0)

    def test_main_ships_neither_ootrr_file(self):
        # design-ootrr-buttons R1: the game's packs hold OOTRR's boots change member; a whole build ships neither the
        # hold counter graph nor a changed copy of that member (test_ootrr_files).
        from test_ootrr_files import BOOTS_MEMBER, ootrr_clashes
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompress(self.dicts_raw))
        pack_dict = zstandard.ZstdCompressionDict(bytes(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            members = fake_player_pack(v)
            members[BOOTS_MEMBER] = b"the game's boots change"
            self.write(f"Pack/Actor/Player_{v}.pack.zs",
                       zstandard.ZstdCompressor(dict_data=pack_dict).compress(sarc.write(members)))
        mod = os.path.join(self.dir, "mod_ootrr")
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version"]), 0)
        self.assertEqual(ootrr_clashes(os.path.join(mod, "romfs"), self.romfs), [])

    def test_main_no_sound(self):
        from puppet_pack import zs
        mod = os.path.join(self.dir, "mod4")
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version", "--no-sound"]), 0)
        man = json.loads(build.read(os.path.join(mod, "coop_puppet.json")))
        self.assertIs(man["sound"], False)
        self.assertEqual(man["footsteps"], "player")
        self.assertEqual([a["footstep"] for a in man["actors"] if not a["tunic"]], [None, None])
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertNotIn("SLinkUserName", rows["CoopPuppet_Adult"])
        files = sarc.read(d.decompress(build.read(os.path.join(out, "Pack/Actor/CoopPuppet_Adult.pack.zs"))))
        self.assertFalse([n for n in files if "SLink" in n or "SoundFootStep" in n])

    def add_perception_and_guards(self):
        """InterestSpotActor (the puppets' perception), a stealth guard placed in Castle and a townsperson
        placed in Town (both made-up packs)."""
        pack_dict = zstandard.ZstdCompressionDict(sarc.read(zstandard.ZstdDecompressor().decompress(
            self.dicts_raw))["pack.zsdic"])
        z = zstandard.ZstdCompressor(dict_data=pack_dict)
        self.write(f"Pack/Actor/{build.PERCEPTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_perception_pack())))
        for name, aff in (("Npc_Guard", build.GUARD_AFFILIATION),
                          ("Npc_Town", "Component/AffiliationParam/NpcCommon.game__component__AffiliationParam.bgyml")):
            self.write(f"Pack/Actor/{name}.pack.zs", z.compress(sarc.write({build.actor_param_path(name): byml.dumps(
                {"Components": {"AffiliationRef": "?" + aff}})})))
        plain = zstandard.ZstdCompressor()
        rs = os.path.join(self.romfs, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs")
        t = rstb.Rstb.loads(zstandard.ZstdDecompressor().decompress(build.read(rs)))
        for path in (build.PERCEPTION_PHYSICS, build.PERCEPTION_CONTROLLERS):
            t.set(path, 800)
        self.write("System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs", plain.compress(t.dumps()))
        for area, scene, actors in (("Castle", "Castle_Dynamic", ["Npc_Guard", "Enemy_X"]),
                                    ("Town", "Town_Static", ["Npc_Town", "Npc_NoPack"])):
            self.write(f"Banc/{area}/{scene}.bcett.byml.zs", plain.compress(byml.dumps(
                {"Actors": [{"Gyaml": a, "Hash": byml.UInt64(i + 1), "Translate": [0.0, 0.0, 0.0]}
                            for i, a in enumerate(actors)], "FilePath": "x"})))

    def test_build_quiet_puppets_for_guard_scenes(self):
        # Issue 150 (review-boss-sync must-fix): with perception (on by default) each puppet has a
        # quiet copy (no perception) and the scenes with a stealth guard are listed for it.
        self.add_perception_and_guards()
        d = zs.Dicts.from_romfs(self.romfs)
        self.assertEqual(build.guard_scenes(self.romfs, d), {"Castle": ["Npc_Guard"]})
        mod = os.path.join(self.dir, "mod_quiet")
        m = build.build(self.romfs, mod, log=lambda *_: None, tunics=("red",), look_copies=0, perception=True)
        self.assertTrue(m["perception"])
        self.assertEqual(m["quiet_scenes"], ["Castle"])
        self.assertEqual(m["guards"], {"Castle": ["Npc_Guard"]})
        made = {a["actor"]: a for a in m["actors"]}
        for loud in ("CoopPuppet_Child", "CoopPuppet_Adult", "CoopPuppet_Child_Red", "CoopPuppet_Adult_Red"):
            quiet = build.quiet_name(loud)
            self.assertIn(quiet, made)
            self.assertIsNotNone(made[loud]["perception"])
            self.assertFalse(made[loud]["quiet"])
            self.assertIsNone(made[quiet]["perception"])
            self.assertTrue(made[quiet]["quiet"])
            self.assertEqual(made[quiet]["tunic"], made[loud]["tunic"])
            files = sarc.read(d.decompress(build.read(os.path.join(mod, "romfs", made[quiet]["pack"]))))
            comps = byml.loads(files[build.actor_param_path(quiet)])["Components"]
            for k in ("AffiliationRef", "PerceptionEmitterRef"):
                self.assertNotIn(k, comps)
            # The quiet copy's Physics is the cloth alone (row 313).
            self.assertEqual(comps["PhysicsRef"], "?" + build.cloth_paths(quiet)[0])
            self.assertEqual(sorted(byml.loads(files[build.cloth_paths(quiet)[1]])), sorted(build.CLOTH_KEYS))
            loud_comps = byml.loads(sarc.read(d.decompress(build.read(os.path.join(
                mod, "romfs", made[loud]["pack"]))))[build.actor_param_path(loud)])["Components"]
            self.assertIn("PerceptionEmitterRef", loud_comps)
        rows = {r["__RowId"] for r in byml.loads(d.decompress(build.read(
            os.path.join(mod, "romfs", "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertTrue({"CoopPuppet_ChildQuiet", "CoopPuppet_AdultQuiet_Red"} <= rows)

    def test_build_no_perception(self):
        self.add_perception_and_guards()
        m = build.build(self.romfs, os.path.join(self.dir, "mod_loud"), log=lambda *_: None, perception=False)
        self.assertFalse(m["perception"])
        # On by default since the lane proof (perception-on-a): the default pack is the perceived one with quiet copies.
        d = build.build(self.romfs, os.path.join(self.dir, "mod_default"), log=lambda *_: None, look_copies=0)
        self.assertTrue(d["perception"])
        self.assertEqual(d["quiet_scenes"], ["Castle"])
        self.assertEqual(m["quiet_scenes"], [])
        self.assertFalse([a for a in m["actors"] if a["quiet"] or a["perception"]])

    def test_build_body(self):
        # --puppet-body: every puppet (and its quiet copy) has its body files, each with a size-table entry.
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        pack_dict = zstandard.ZstdCompressionDict(zsdic["pack.zsdic"])
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", zstandard.ZstdCompressor(dict_data=pack_dict).compress(
                sarc.write(with_body(fake_player_pack(v)))))
        self.add_perception_and_guards()
        m = build.build(self.romfs, os.path.join(self.dir, "mod_body"), log=lambda *_: None, look_copies=0, body=True)
        self.assertTrue(m["body"])
        self.assertTrue(m["actors"])
        for a in m["actors"]:
            self.assertEqual(sorted(a["body"]), sorted(build.body_paths(a["actor"])), a["actor"])
            self.assertTrue(all(size >= build.PACK_SIZE_MARGIN for size in a["body"].values()))
        d = build.build(self.romfs, os.path.join(self.dir, "mod_nobody"), log=lambda *_: None, look_copies=0)
        self.assertFalse(d["body"])
        self.assertFalse([a for a in d["actors"] if a["body"]])

    def test_size_guard_every_new_pack(self):
        # pack-size-guard: the whole tool on this romfs, its game files given game-like size-table entries: every
        # file of every pack actor it adds (puppets and their quiet and PvP twins, colour puppets, gear-colour copies
        # ...) with an entry has the room the game gives its kind (size_guard); one shrunk to its bytes and 4 KB fails.
        # (The gear copies' ModelInfo, renamed '<item>_LookN' and longer than the item's, had the item's entry alone.)
        from puppet_pack import zs
        from test_size_guard import assert_guarded, game_like
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_attention_pack())))
        self.add_hylian_shield()
        d = zs.Dicts.from_romfs(self.romfs)
        actor_dir = os.path.join(self.romfs, "Pack", "Actor")
        game = {f[:-len(".pack.zs")]: sarc.read(d.decompress(build.read(os.path.join(actor_dir, f))))
                for f in os.listdir(actor_dir)}
        rs = "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"
        game_table = game_like(game, rstb.Rstb.loads(d.decompress(build.read(os.path.join(self.romfs, rs)))))
        self.write(rs, zstandard.ZstdCompressor().compress(game_table.dumps()))
        mod = os.path.join(self.dir, "mod_guard")
        build.build(self.romfs, mod, log=lambda *_: None, tunics=("red", "blue"), look_copies=2, pvp=True)
        out = os.path.join(mod, "romfs", "Pack", "Actor")
        new = {f[:-len(".pack.zs")]: sarc.read(d.decompress(build.read(os.path.join(out, f))))
               for f in os.listdir(out) if f[:-len(".pack.zs")] not in game}
        families = {n.split("_")[0] + ("_Look" if "_Look" in n else "") for n in new}
        self.assertTrue({"CoopPuppet", "Weapon_Look"} <= families, sorted(new))
        self.assertTrue(any(n.endswith(build.PVP_SUFFIX) for n in new), sorted(new))
        table = rstb.Rstb.loads(d.decompress(build.read(os.path.join(mod, "romfs", rs))))
        self.assertGreater(assert_guarded(self, game, game_table, new, table), len(new))

    def test_build_body_auto(self):
        # Row 317: the kit asks for body="auto" (--puppet-body=auto): a player file without the body's pieces (this
        # romfs: no PhysicsRef) makes the pack with no body and no lift on that puppet (a note), never a failed pack;
        # --puppet-body alone stays strict.
        said = []
        m = build.build(self.romfs, os.path.join(self.dir, "mod_body_auto"), log=said.append, look_copies=0, body="auto")
        self.assertFalse(m["body"])
        self.assertFalse([a for a in m["actors"] if a["body"]])
        self.assertNotIn("liftable", m)
        self.assertTrue(any("--puppet-body auto" in s and "no body and is not liftable" in s for s in said), said)
        with self.assertRaises(build.BuildError):
            build.build(self.romfs, os.path.join(self.dir, "mod_body_strict"), log=lambda *_: None, look_copies=0,
                        body=True)

    def test_build_pvp(self):
        # --puppet-pvp: every puppet (and its quiet copy) has a _Pvp twin, each of its files in the size table.
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        with self.assertRaises(build.BuildError):  # no ATTENTION_SOURCE pack
            build.build(self.romfs, os.path.join(self.dir, "mod_nopvp_src"), log=lambda *_: None, look_copies=0,
                        pvp=True)
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_attention_pack())))
        m = build.build(self.romfs, os.path.join(self.dir, "mod_pvp"), log=lambda *_: None, look_copies=0, pvp=True)
        self.assertTrue(m["pvp"])
        names = [a["actor"] for a in m["actors"]]
        plain = [n for n in names if not n.endswith(build.PVP_SUFFIX)]
        self.assertTrue(plain)
        self.assertEqual(sorted(build.pvp_name(n) for n in plain), sorted(set(names) - set(plain)))
        for a in m["actors"]:
            if a["actor"].endswith(build.PVP_SUFFIX):
                sender, clients = build.attention_paths(a["actor"])
                self.assertEqual(sorted(a["pvp"]), sorted([sender, *clients.values(), *pvp_life_files(a["actor"]), pvp_calc_file(a["actor"]), *pvp_navi_files(a["actor"]), pvp_ref("ReactionRef", a["actor"])[1:]]),
                                 a["actor"])
                self.assertTrue(all(size >= build.PACK_SIZE_MARGIN for size in a["pvp"].values()))
                self.assertEqual(sorted(a["body"]), pvp_body_files(a["actor"]))  # row 383: + its own Tgt files
            else:
                self.assertNotIn("pvp", a)
                self.assertIsNone(a["body"])  # the plain puppet has no body without --puppet-body
        off = build.build(self.romfs, os.path.join(self.dir, "mod_pvp_off"), log=lambda *_: None, look_copies=0)
        self.assertNotIn("pvp", off)
        self.assertEqual([a["actor"] for a in off["actors"]], plain)
        on_plain = {a["actor"]: a for a in m["actors"] if a["actor"] in plain}
        for a in off["actors"]:  # the plain puppets as before
            self.assertEqual(a["pack_bytes"], on_plain[a["actor"]]["pack_bytes"], a["actor"])
            self.assertEqual(build.read(os.path.join(self.dir, "mod_pvp_off", "romfs", a["pack"])),
                             build.read(os.path.join(self.dir, "mod_pvp", "romfs", a["pack"])), a["actor"])

    def test_build_pvp_enemy_cursor(self):
        # PvP gap 3 (pvp-cursor): every _Pvp actor has LockOnCursorAsEnemy in the pack's tag table (the game's enemy
        # lock-on cursor), the plain puppets none (friendly co-op keeps the normal cursor), the size entry raised.
        from puppet_pack import tag_table
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_attention_pack())))
        rows = [(tag_table.ACTOR_PREFIX, n, tag_table.ACTOR_SUFFIX, frozenset(t)) for n, t in
                (("Obj_AttentionRock_A_01", {tag_table.LOCK_ON_ENEMY}), ("Player_Child", {"IsGamePlayer"}))]
        game_tags = byml.dumps(tag_table.table(rows, ["IsGamePlayer", tag_table.LOCK_ON_ENEMY]))
        tag_rel = "RSDB/Tag.Product.999.rstbl.byml.zs"
        self.write(tag_rel, zstandard.ZstdCompressor().compress(game_tags))
        rs = "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"
        d = zs.Dicts.from_romfs(self.romfs)
        sizes = rstb.Rstb.loads(d.decompress(build.read(os.path.join(self.romfs, rs))))
        sizes.set(tag_rel[:-3], 300)
        self.write(rs, zstandard.ZstdCompressor().compress(sizes.dumps()))
        mod = os.path.join(self.dir, "mod_pvp_cursor")
        m = build.build(self.romfs, mod, log=lambda *_: None, look_copies=0, pvp=True)
        self.assertEqual(m["tag_table"], tag_rel)
        out = d.decompress(build.read(os.path.join(mod, "romfs", tag_rel)))
        names = [a["actor"] for a in m["actors"]]
        pvp = [n for n in names if n.endswith(build.PVP_SUFFIX)]
        self.assertTrue(pvp)
        for n in names:
            self.assertEqual(tag_table.has_tag(out, n), n in pvp, n)
        self.assertTrue(tag_table.has_tag(out, "Obj_AttentionRock_A_01"))     # the game's own rows as they were
        self.assertFalse(tag_table.has_tag(out, "Player_Child"))
        got = rstb.Rstb.loads(d.decompress(build.read(os.path.join(mod, "romfs", rs))))
        self.assertGreaterEqual(got.get(tag_rel[:-3]), 300 + len(out) - len(game_tags))
        # PvP off: no _Pvp actor, the tag table untouched (not in the pack).
        off = build.build(self.romfs, os.path.join(self.dir, "mod_pvp_cursor_off"), log=lambda *_: None,
                          look_copies=0)
        self.assertNotIn("tag_table", off)
        self.assertFalse(os.path.exists(os.path.join(self.dir, "mod_pvp_cursor_off", "romfs", tag_rel)))

    def test_build_pvp_auto(self):
        # Row 309: the kit asks for pvp="auto" (--puppet-pvp=auto, true PvP on by default). A romfs without a piece
        # (no attention source; a player file without the body's pieces) makes the pack with no _Pvp copy and no
        # "pvp" in the manifest (a note), never a failed pack; with every piece it is the strict pack.
        said = []
        m = build.build(self.romfs, os.path.join(self.dir, "mod_pvp_auto_none"), log=said.append, look_copies=0,
                        pvp="auto")
        self.assertNotIn("pvp", m)
        self.assertFalse([a for a in m["actors"] if a["actor"].endswith(build.PVP_SUFFIX)])
        self.assertTrue(any("--puppet-pvp auto" in s and "no _Pvp copies" in s for s in said), said)
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_attention_pack())))
        said.clear()
        # The attention source is there, the player files lack the body's pieces (this romfs: no PhysicsRef).
        m = build.build(self.romfs, os.path.join(self.dir, "mod_pvp_auto_nobody"), log=said.append, look_copies=0,
                        pvp="auto")
        self.assertNotIn("pvp", m)
        self.assertTrue(any("--puppet-pvp auto" in s and "no _Pvp copies" in s for s in said), said)
        with self.assertRaises(build.BuildError):
            build.build(self.romfs, os.path.join(self.dir, "mod_pvp_strict"), log=lambda *_: None, look_copies=0,
                        pvp=True)
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        auto = build.build(self.romfs, os.path.join(self.dir, "mod_pvp_auto"), log=lambda *_: None, look_copies=0,
                           pvp="auto")
        strict = build.build(self.romfs, os.path.join(self.dir, "mod_pvp_strict2"), log=lambda *_: None, look_copies=0,
                             pvp=True)
        self.assertTrue(auto["pvp"])
        self.assertEqual([a["actor"] for a in auto["actors"]], [a["actor"] for a in strict["actors"]])
        for a, b in zip(auto["actors"], strict["actors"]):
            self.assertEqual(a["pack_bytes"], b["pack_bytes"], a["actor"])

    def test_build_liftable_without_carry_by_default(self):
        # lift-create-0121: 0.13.0 rc1's young copies were never made (state 4) with the carried pose on. By default
        # (no --puppet-carry) a young copy is liftable (Ruto's LiftableRef, its Lift prompt) but keeps Link's own AS
        # root and AnimationParam: no carry AS file, no retargeted Ruto animations, in no pack.
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        self.write(f"Pack/Actor/{build.LIFTABLE_SOURCE}.pack.zs", z.compress(sarc.write(fake_ruto_pack())))
        zd = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic[build.CARRY_AS_DICT]))
        self.write(f"AS/Player_{asb_carry.CARRY_VARIANTS[0]}.root.asb.zs", zd.compress(fake_asb()))
        out = os.path.join(self.dir, "mod_lift_nocarry")
        m = build.build(self.romfs, out, log=lambda *_: None, look_copies=0, body=True, liftable=True)
        self.assertFalse(os.path.exists(os.path.join(out, "romfs", asb_carry.CARRY_AS + ".zs")))
        young = [a for a in m["actors"] if a["from"] == "Player_Child" and not a["skin"] and "no_lift_of" not in a]
        self.assertTrue(young)
        dicts = build.zs.Dicts.from_romfs(self.romfs)
        for a in young:
            self.assertNotIn("carry", a["liftable"], a["actor"])
            pack = sarc.read(dicts.decompress(build.read(os.path.join(out, "romfs", a["pack"]))))
            comps = byml.loads(pack[build.actor_param_path(a["actor"])])["Components"]
            self.assertEqual(comps["LiftableRef"], "?" + a["liftable"]["param"], a["actor"])
            self.assertNotEqual(comps["ASRef"], "?" + asb_carry.CARRY_AS, a["actor"])
            self.assertNotIn(asb_carry.carry_animation_path(a["actor"]), pack, a["actor"])
            for name, data in pack.items():
                if "AnimationParam/" in name:
                    res = byml.loads(data).get("AnimationResources", [])
                    self.assertFalse([r for r in res if r.get("ModelProjectName") == asb_carry.RUTO_ANIMATION], name)

    def test_build_liftable_and_pvp_together(self):
        # --puppet-liftable and --puppet-pvp in one pack: every young puppet and its _Pvp twin are liftable; their
        # carry twins (puppet-carry-0121) have the carried pose, the copies never; the adult ones are never liftable;
        # every _Pvp twin has its PvP files.
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_attention_pack())))
        self.write(f"Pack/Actor/{build.LIFTABLE_SOURCE}.pack.zs", z.compress(sarc.write(fake_ruto_pack())))
        zd = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic[build.CARRY_AS_DICT]))
        self.write(f"AS/Player_{asb_carry.CARRY_VARIANTS[0]}.root.asb.zs", zd.compress(fake_asb()))
        self.write(asb_carry.RUTO_MODEL + ".zs", zstandard.ZstdCompressor().compress(fake_fres()))
        m = build.build(self.romfs, os.path.join(self.dir, "mod_lift_pvp"), log=lambda *_: None, look_copies=0,
                        liftable=True, pvp=True, carry=True)
        self.assertTrue(m["pvp"])
        twins = [a for a in m["actors"] if a["actor"].endswith(build.PVP_SUFFIX)]
        self.assertTrue([a for a in twins if a["from"] == "Player_Child"])
        self.assertTrue([a for a in twins if a["from"] == "Player_Adult"])
        for a in m["actors"]:
            if "no_lift_of" in a:   # (lift-create-0121-2: the no-lift twins, test_build_no_lift_twins)
                self.assertNotIn("liftable", a, a["actor"])
            elif a["from"] == "Player_Child" and not a["skin"] and "carry_of" not in a:
                self.assertNotIn("carry", a["liftable"], a["actor"])   # (the copy: never the carry pieces)
            elif a["from"] == "Player_Child" and not a["skin"]:
                self.assertEqual(a["liftable"]["carry"]["as"], asb_carry.CARRY_AS, a["actor"])
                pack = sarc.read(build.zs.Dicts.from_romfs(self.romfs).decompress(
                    build.read(os.path.join(self.dir, "mod_lift_pvp", "romfs", a["pack"]))))
                comps = byml.loads(pack[build.actor_param_path(a["actor"])])["Components"]
                self.assertEqual(comps["LiftableRef"], "?" + a["liftable"]["param"], a["actor"])
                self.assertEqual(comps["ASRef"], "?" + asb_carry.CARRY_AS, a["actor"])
                # Row 312: the plain young copy and its _Pvp twin both offer Lift: a sender with Ruto's Lift client,
                # sized (the _Pvp twin's is its PvP sender, the Lift client after LockOn and AutoAim).
                sender, client = build.lift_prompt_paths(a["actor"])
                self.assertEqual(a["liftable"]["prompt"]["sender"], sender, a["actor"])
                self.assertEqual(comps["AttentionSenderRef"], "?" + sender, a["actor"])
                self.assertIn(client, pack)
                self.assertIn(build._work_ref(client), byml.loads(pack[sender])["ClientList"], a["actor"])
                if a in twins:
                    self.assertEqual(len(byml.loads(pack[sender])["ClientList"]), 3, a["actor"])
                    self.assertEqual(a["pvp"][sender], a["liftable"]["prompt"]["sizes"][0], a["actor"])
            elif a["from"] == "Player_Adult" and "no_lift_of" not in a:
                # build-carry-any-age-0144: the adult copy is lifted and offers Lift too, without the carried pose.
                self.assertIn("liftable", a, a["actor"])
                self.assertNotIn("carry", a["liftable"], a["actor"])
            if a in twins:
                sender, clients = build.attention_paths(a["actor"])
                self.assertEqual(sorted(a["pvp"]), sorted([sender, *clients.values(), *pvp_life_files(a["actor"]), pvp_calc_file(a["actor"]), *pvp_navi_files(a["actor"]), pvp_ref("ReactionRef", a["actor"])[1:]]), a["actor"])
            else:
                self.assertNotIn("pvp", a)

    def test_build_carry_twins(self):
        # puppet-carry-0121 (row 7): with --puppet-carry every lifting young copy (and its _Pvp copy) gets a carry
        # twin `<copy>_Carry` (before `_Pvp`, as the hook's CarryActor) with the carried pose: the carry AS root, the
        # AnimationParam retargeting Ruto's clips, and Ruto's skeleton file beside them. The copies themselves are
        # byte for byte the packs made without --puppet-carry (0.13.0 rc2's, whose Links were seen). Without Ruto's
        # model in the romfs: no skeleton, no carry twins (a note), the copies as before.
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_attention_pack())))
        self.write(f"Pack/Actor/{build.LIFTABLE_SOURCE}.pack.zs", z.compress(sarc.write(fake_ruto_pack())))
        zd = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic[build.CARRY_AS_DICT]))
        self.write(f"AS/Player_{asb_carry.CARRY_VARIANTS[0]}.root.asb.zs", zd.compress(fake_asb()))
        args = dict(look_copies=0, body=True, liftable=True, pvp=True)
        said = []
        no_ruto = build.build(self.romfs, os.path.join(self.dir, "mod_carry_none"), log=said.append, carry=True, **args)
        self.assertFalse([a for a in no_ruto["actors"] if "carry_of" in a])
        self.assertTrue(any(asb_carry.RUTO_SKELETON in s and "Eaten" in s for s in said), said)
        self.write(asb_carry.RUTO_MODEL + ".zs", zstandard.ZstdCompressor().compress(fake_fres()))
        off = build.build(self.romfs, os.path.join(self.dir, "mod_carry_off"), log=lambda *_: None, **args)
        said = []
        out = os.path.join(self.dir, "mod_carry_on")
        m = build.build(self.romfs, out, log=said.append, carry=True, **args)
        self.assertFalse(os.path.exists(os.path.join(self.dir, "mod_carry_off", "romfs", asb_carry.RUTO_SKELETON + ".zs")))
        by_name = {a["actor"]: a for a in m["actors"]}
        carry = [a for a in m["actors"] if "carry_of" in a]
        self.assertTrue(carry)
        self.assertTrue(any(f"{len(carry)} carry twins" in s for s in said), said)
        # The copies (and the no-lift twins) are 0.13.0 rc2's, byte for byte; only the carry twins are added.
        self.assertEqual([a["actor"] for a in m["actors"] if "carry_of" not in a], [a["actor"] for a in off["actors"]])
        for a in off["actors"]:
            self.assertEqual(build.read(os.path.join(out, "romfs", a["pack"])),
                             build.read(os.path.join(self.dir, "mod_carry_off", "romfs", a["pack"])), a["actor"])
        lifting = [a for a in off["actors"] if "liftable" in a]
        # Carry twins only beside the young lifting copies (asb_carry.CARRY_VARIANTS); the adult ones lift without.
        self.assertEqual(len(carry), len([a for a in lifting if a["from"] == "Player_Child"]))
        self.assertTrue([a for a in lifting if a["from"] == "Player_Adult"])
        dicts = build.zs.Dicts.from_romfs(self.romfs)
        skel = dicts.decompress(build.read(os.path.join(out, "romfs", asb_carry.RUTO_SKELETON + ".zs")))
        self.assertEqual(skel, asb_carry.retarget_skeleton(fake_fres()))
        table = rstb.Rstb.loads(dicts.decompress(build.read(os.path.join(
            out, "romfs", "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertIsNotNone(table.get(asb_carry.RUTO_SKELETON))
        rows = {r["__RowId"] for r in byml.loads(dicts.decompress(build.read(
            os.path.join(out, "romfs", "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        for a in lifting:
            if a["from"] != "Player_Child":
                continue   # (no carry twin beside an adult copy)
            name = a["actor"]
            pvp = name.endswith(build.PVP_SUFFIX)
            twin = build.pvp_name(build.carry_name(name[:-len(build.PVP_SUFFIX)])) if pvp else build.carry_name(name)
            self.assertIn(twin, by_name, name)
            t = by_name[twin]
            self.assertEqual(t["carry_of"], name)
            self.assertIn(twin, rows)
            self.assertEqual(t["liftable"]["carry"]["as"], asb_carry.CARRY_AS, twin)
            pack = sarc.read(dicts.decompress(build.read(os.path.join(out, "romfs", t["pack"]))))
            comps = byml.loads(pack[build.actor_param_path(twin)])["Components"]
            self.assertEqual(comps["ASRef"], "?" + asb_carry.CARRY_AS, twin)
            self.assertEqual(comps["LiftableRef"], "?" + t["liftable"]["param"], twin)
            anim = byml.loads(pack[asb_carry.carry_animation_path(twin)])
            self.assertIn({"IsRetarget": True, "ModelProjectName": asb_carry.RUTO_ANIMATION}, anim["AnimationResources"])

    def test_build_no_lift_twins(self):
        # lift-create-0121-2 (row 317 safety net): beside every lifting young copy (and its _Pvp twin) a no-lift twin
        # `<copy>_NoLift` (before `_Pvp`, as the hook's NoLiftActor) built with liftable=None and no body of its own
        # (the _Pvp twin keeps its PvP body): no LiftableRef, no Lift prompt, no carry, its own ActorInfo row. The
        # hook switches a player to it after the game drops the lifting copy's create 3x. No twins without lifting.
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(with_pvp(fake_player_pack(v), v))))
        self.add_perception_and_guards()
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(fake_attention_pack())))
        self.write(f"Pack/Actor/{build.LIFTABLE_SOURCE}.pack.zs", z.compress(sarc.write(fake_ruto_pack())))
        out = os.path.join(self.dir, "mod_lift_twins")
        said = []
        m = build.build(self.romfs, out, log=said.append, look_copies=0, body=True, liftable=True, pvp=True)
        by_name = {a["actor"]: a for a in m["actors"]}
        lifting = [a for a in m["actors"] if "liftable" in a]
        twins = [a for a in m["actors"] if "no_lift_of" in a]
        self.assertTrue([a for a in lifting if not a["actor"].endswith(build.PVP_SUFFIX)])
        self.assertTrue([a for a in lifting if a["actor"].endswith(build.PVP_SUFFIX)])
        self.assertEqual(len(twins), len(lifting))
        self.assertTrue(any(f"{len(twins)} no-lift twins" in s for s in said), said)
        rows = {r["__RowId"] for r in byml.loads(build.zs.Dicts.from_romfs(self.romfs).decompress(build.read(
            os.path.join(out, "romfs", "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        dicts = build.zs.Dicts.from_romfs(self.romfs)
        for a in lifting:
            name = a["actor"]
            pvp = name.endswith(build.PVP_SUFFIX)
            twin = (build.pvp_name(build.nolift_name(name[:-len(build.PVP_SUFFIX)])) if pvp
                    else build.nolift_name(name))
            self.assertIn(twin, by_name, name)
            t = by_name[twin]
            self.assertEqual(t["no_lift_of"], name)
            self.assertEqual(t["from"], a["from"])   # (both ages: build-carry-any-age-0144)
            self.assertIn(twin, rows)
            self.assertNotIn("liftable", t, twin)
            pack = sarc.read(dicts.decompress(build.read(os.path.join(out, "romfs", t["pack"]))))
            comps = byml.loads(pack[build.actor_param_path(twin)])["Components"]
            self.assertNotIn("LiftableRef", comps, twin)
            self.assertNotIn(build.lift_prompt_paths(twin)[1], pack, twin)
            if pvp:   # the _Pvp twin keeps its PvP body and files
                self.assertEqual(sorted(t["body"]), pvp_body_files(twin), twin)
                self.assertTrue(t["pvp"], twin)
            else:     # the config of the runs that made young puppets: no body
                self.assertIsNone(t["body"], twin)
        # build-carry-any-age-0144: twins beside both ages' lifting copies.
        self.assertEqual({a["from"] for a in twins}, {"Player_Child", "Player_Adult"})
        # No lifting: no twins (the pack as before).
        off = build.build(self.romfs, os.path.join(self.dir, "mod_lift_twins_off"), log=lambda *_: None,
                          look_copies=0, body=True, pvp=True)
        self.assertFalse([a for a in off["actors"] if "no_lift_of" in a or build.NOLIFT_SUFFIX in a["actor"]])
        self.assertEqual(build.nolift_name("CoopPuppet_ChildQuiet_Red"), "CoopPuppet_ChildQuiet_Red_NoLift")

    def test_quiet_name(self):
        self.assertEqual(build.quiet_name("CoopPuppet_Child"), "CoopPuppet_ChildQuiet")
        self.assertEqual(build.quiet_name("CoopPuppet_Adult_Green"), "CoopPuppet_AdultQuiet_Green")
        with self.assertRaises(build.BuildError):
            build.quiet_name("Npc_Guard")

    def test_build_writes_the_room_table(self):
        mod = os.path.join(self.dir, "mod_rooms")
        self.write("Banc/Dun/Dun_Static.bcett.byml.zs", zstandard.ZstdCompressor().compress(byml.dumps(
            {"Actors": [{"Gyaml": "A", "Hash": byml.UInt64(1), "Translate": [1.0, 2.0, 3.0],
                         "Dynamic": {"DefaultDungeonRoomIndex": 4}},
                        {"Gyaml": "B", "Hash": byml.UInt64(2), "Translate": [9.0, 9.0, 9.0]}],
             "FilePath": "x"})))
        m = build.build(self.romfs, mod, log=lambda *_: None)
        text = build.read(os.path.join(mod, "coop_rooms.txt")).decode()
        self.assertEqual([line for line in text.splitlines() if not line.startswith("#")], ["Dun 4 1.00 2.00 3.00"])
        self.assertEqual(m["rooms"], {"scenes": 1, "rooms": 1, "placements": 1})

    def test_build_writes_the_map_table(self):
        self.write(map_captures.CAPTURE.replace("*", "MapCaptureInfo.game__MapCaptureInfo"),
                   byml.dumps(MapCapturesTest.CAPTURE))
        self.write(map_captures.MENU.replace("*", "MapMenuInfo.game__ui__MapMenuInfo"),
                   byml.dumps(MapCapturesTest.MENU))
        m = build.build(self.romfs, os.path.join(self.dir, "mod_maps"), log=lambda *_: None)
        text = build.read(os.path.join(self.dir, "mod_maps", "coop_maps.txt")).decode()
        self.assertEqual([line for line in text.splitlines() if not line.startswith("#")], MapCapturesTest.ROWS)
        self.assertEqual(m["maps"], 2)

    def test_place_test(self):
        from puppet_pack import place_test, zs
        mod = os.path.join(self.dir, "mod")
        banc = "Banc/Test/Test_Dynamic.bcett.byml.zs"
        self.write(banc, zstandard.ZstdCompressor().compress(byml.dumps(
            {"Actors": [{"Gyaml": "Animal", "Hash": byml.UInt64(5)}], "FilePath": "x"})))
        with self.assertRaises(build.BuildError):
            place_test.place(self.romfs, mod, banc, [("CoopPuppet_Child", (1, 2, 3))], log=lambda *_: None)
        build.build(self.romfs, mod, log=lambda *_: None)
        place_test.place(self.romfs, mod, banc, [("CoopPuppet_Child", (1, 2, 3))], log=lambda *_: None)
        d = zs.Dicts.from_romfs(self.romfs)
        doc = byml.loads(d.decompress(build.read(os.path.join(mod, "romfs", banc))))
        self.assertEqual([a["Gyaml"] for a in doc["Actors"]], ["Animal", "CoopPuppet_Child"])
        self.assertEqual(doc["Actors"][1]["Translate"], [1.0, 2.0, 3.0])
        self.assertNotIn("Dynamic", doc["Actors"][1])
        # Instance parameters go into the placement's Dynamic table, only for that actor.
        place_test.place(self.romfs, mod, banc, [("CoopPuppet_Child", (1, 2, 3)), ("Animal", (4, 5, 6))],
                         log=lambda *_: None,
                         params={"CoopPuppet_Child": {"EquipmentUser_Weapon": "Weapon_Sword_Kokiri"}})
        doc = byml.loads(d.decompress(build.read(os.path.join(mod, "romfs", banc))))
        self.assertEqual(doc["Actors"][1]["Dynamic"], {"EquipmentUser_Weapon": "Weapon_Sword_Kokiri"})
        self.assertNotIn("Dynamic", doc["Actors"][2])

    def romfs_files(self):
        out = {}
        for root, _, names in os.walk(self.romfs):
            for n in names:
                p = os.path.join(root, n)
                out[os.path.relpath(p, self.romfs).replace("\\", "/")] = build.read(p)
        return out

    def test_build_from_nup_matches_folder(self):
        files = self.romfs_files()
        tid = int(dumpcheck.TITLE_ID, 16)
        # Base holds old tables and stale packs; the update holds the real ones.
        base = {k: (b"stale " + k.encode(), nup.CODEC_RAW) for k in files}
        base["Model/Only_In_Base.bfres.zs"] = (b"x", nup.CODEC_RAW)
        update = {k: (v, nup.CODEC_ZSTD if i % 2 else nup.CODEC_RAW) for i, (k, v) in enumerate(files.items())}
        game = os.path.join(self.dir, "game.nup")
        nup.write_nup(game, [(tid, 0, nup.KIND_BASE, base), (tid | 0x800, 0x20000, nup.KIND_UPDATE, update)])
        a, b = os.path.join(self.dir, "from_dir"), os.path.join(self.dir, "from_nup")
        quiet = io.StringIO()
        with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
            self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", a, "--any-version"]), 0)
            self.assertEqual(build.main(["--romfs", game, "--mod-dir", b, "--any-version"]), 0)
            # Version 999 is not the game's: refused without --any-version.
            self.assertEqual(build.main(["--romfs", game, "--mod-dir", b + "2"]), 1)

        def tree(d):
            return {os.path.relpath(os.path.join(r, n), d): build.read(os.path.join(r, n))
                    for r, _, ns in os.walk(d) for n in ns}
        self.assertEqual(tree(a), tree(b))
        self.assertGreater(len(tree(a)), 4)

    def write_game_nup(self):
        """This romfs as a .nup (base game + update, as test_build_from_nup_matches_folder)."""
        files = self.romfs_files()
        tid = int(dumpcheck.TITLE_ID, 16)
        update = {k: (v, nup.CODEC_ZSTD if i % 2 else nup.CODEC_RAW) for i, (k, v) in enumerate(files.items())}
        game = os.path.join(self.dir, "game.nup")
        nup.write_nup(game, [(tid, 0, nup.KIND_BASE, {k: (b"stale", nup.CODEC_RAW) for k in files}),
                             (tid | 0x800, 0x20000, nup.KIND_UPDATE, update)])
        return game

    def manifest_of(self, mod):
        hits = [os.path.join(r, n) for r, _, ns in os.walk(mod) for n in ns if n == "coop_puppet.json"]
        self.assertEqual(len(hits), 1, hits)
        with open(hits[0], encoding="utf-8") as f:
            return json.load(f)

    def test_build_from_nup_quiet_scenes_match_folder(self):
        # review-0140-a: guard_scenes opens the scene-placed Npc_ packs; a .nup build extracted none, so a kit pack's
        # quiet_scenes was [] (puppets kept perception where stealth guards stand: a guard saw the other puppet).
        self.add_perception_and_guards()
        game = self.write_game_nup()
        a, b = os.path.join(self.dir, "q_dir"), os.path.join(self.dir, "q_nup")
        quiet = io.StringIO()
        with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
            self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", a, "--any-version", "--look-copies", "0"]), 0)
            self.assertEqual(build.main(["--romfs", game, "--mod-dir", b, "--any-version", "--look-copies", "0"]), 0)
        ma, mb = self.manifest_of(a), self.manifest_of(b)
        self.assertEqual(ma["quiet_scenes"], ["Castle"])
        self.assertEqual(mb["quiet_scenes"], ma["quiet_scenes"])
        self.assertEqual(mb, ma)
        # Only the placed Npc_ packs that exist are taken (Npc_NoPack has none), never other placements (Enemy_X).
        with nup.Nup(game) as n:
            self.assertEqual(build.nup_scene_npc_files(n, self.romfs, zs.Dicts.from_romfs(self.romfs)),
                             ["Pack/Actor/Npc_Guard.pack.zs", "Pack/Actor/Npc_Town.pack.zs"])

    def test_nup_build_reads_every_file_a_folder_build_opens(self):
        """carry-design-a: dumpcheck's REQUIRED/OPTIONAL is a hand-kept list (NupFilesCoverTest checks only the
        constants it knows), and 0.13.0 found 3 files a folder build read that a .nup build left out. This compares
        the two paths themselves, on the same build options:
          - every RomFS file a folder build opens (audit hook 'open') is one the .nup build reads (Nup.read:
            extracted, or read through hud.NupReader), and the two packs' manifests match;
          - every RomFS file a folder build LOOKS FOR and does not find here (os.path.isfile/exists, or a glob
            with no hit: the made-up romfs has no fonts, no death table, ...) is extracted from a .nup that has
            it (extract_nup on this romfs plus a stand-in file at each such path). That is how the 3 misses and
            the fonts (talk_marks) slipped: the test romfs had none of them, so no open was ever seen."""
        import glob
        import re
        from puppet_pack import native_copy
        self.add_perception_and_guards()
        # Files no build reads must stay out of the .nup build (it extracts by name, not everything).
        self.write("Pack/Actor/Npc_Unplaced.pack.zs", b"not placed in any scene")
        game = self.write_game_nup()
        root = os.path.normcase(os.path.abspath(self.romfs)) + os.sep
        opened, looked, globs, tracing = set(), set(), set(), [False]

        def rel(p):
            p = os.path.abspath(os.fsdecode(p))
            return p[len(root):].replace("\\", "/") if os.path.normcase(p).startswith(root) else None

        def hook(event, args):
            if not tracing[0] or not args or not isinstance(args[0], (str, bytes, os.PathLike)):
                return
            r = rel(args[0])
            if r is None or event not in ("open", "glob.glob"):
                return
            tracing[0] = False   # (the checks below open/glob too)
            try:
                if event == "open":
                    mode = args[1] if len(args) > 1 and isinstance(args[1], str) else "r"
                    if not set(mode) & set("wax+") and os.path.isfile(os.path.join(self.romfs, r)):
                        opened.add(r)
                elif not glob.glob(os.path.join(self.romfs, r)):
                    globs.add(r)
            finally:
                tracing[0] = True
        sys.addaudithook(hook)   # (cannot be removed: inert outside `tracing`)

        def probe(real):
            def probed(p, *args, **kw):
                hit = real(p, *args, **kw)
                if tracing[0] and not hit and isinstance(p, (str, bytes, os.PathLike)) and rel(p) is not None:
                    looked.add(rel(p))
                return hit
            return probed
        read_from_nup, real_read = [], nup.Nup.read

        def nup_read(n, rel_path):
            read_from_nup.append(rel_path)
            return real_read(n, rel_path)
        mods = os.path.join(self.dir, "mods")   # (not beside romfs: find_characters lists the mod folder's neighbours)
        a, b = os.path.join(mods, "t_dir"), os.path.join(mods, "t_nup")
        quiet = io.StringIO()
        with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
            with mock.patch("os.path.isfile", probe(os.path.isfile)), mock.patch("os.path.exists", probe(os.path.exists)):
                tracing[0] = True
                try:
                    self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", a, "--any-version"]), 0)
                finally:
                    tracing[0] = False
            with mock.patch.object(nup.Nup, "read", nup_read):
                self.assertEqual(build.main(["--romfs", game, "--mod-dir", b, "--any-version"]), 0)
        self.assertIn("Pack/Actor/Npc_Guard.pack.zs", opened)
        self.assertGreater(len(opened), 10)
        self.assertEqual(sorted(opened - set(read_from_nup)), [], "a folder build opens these; a .nup build never reads them")
        self.assertNotIn("Pack/Actor/Npc_Unplaced.pack.zs", read_from_nup)
        self.assertEqual(self.manifest_of(b), self.manifest_of(a))

        # What the folder build looked for and did not find: a stand-in at each path (a glob: one name it matches).
        wanted = {r for r in looked if "*" not in r and "?" not in r}
        wanted |= {re.sub(r"\[(.)\]", r"\1", r).replace("*", "999").replace("?", "t") for r in globs}
        for known in (native_copy.PLAYER_DEATH_TABLE, "Pack/Actor/ExpandFireField.pack.zs"):
            self.assertIn(known, wanted)   # (the 0.13.0 misses are among them: the trace sees what the romfs lacks)
        self.assertIn("Font2/Font999.bfarc.zs", wanted)
        files = self.romfs_files()
        stand_in = zstandard.ZstdCompressor().compress(sarc.write({"x": b"y"}))
        for r in wanted:
            files.setdefault(r, stand_in)
        full = os.path.join(self.dir, "full.nup")
        nup.write_nup(full, [(int(dumpcheck.TITLE_ID, 16), 0, nup.KIND_BASE,
                              {k: (v, nup.CODEC_RAW) for k, v in files.items()})])
        with nup.Nup(full) as n:
            got = set(build.extract_nup(n, tempfile.mkdtemp(dir=self.dir), menus=False))
        self.assertEqual(sorted(wanted - got), [], "a folder build looks for these; a .nup build never takes them")

    def test_build_body_boots(self):
        """The child's boots (his leather texture, named in his model): a copy per colour, named by
        that colour's body model, marked (look_items.BODY_BOOTS); the adult's are not in this romfs."""
        from puppet_pack import look_items, look_live, zs
        plain = zs.Dicts.from_romfs(self.romfs)
        leather = fake_bntx("Mt_Leather_Player_Child_Alb", blocks=[b"\x55" * 16] * 2, fmt=0x32)
        self.write("Tex/Mt_Leather_Player_Child_Alb.bntx.zs", plain.compress(leather))
        m_rel = "Model/Player_Child.Player_Child.bfres.zs"
        model = plain.decompress(build.read(os.path.join(self.romfs, m_rel)))
        self.write(m_rel, plain.compress(model + b"\x1b\x00Mt_Leather_Player_Child_Alb\x00"))
        said = []
        mod = os.path.join(self.dir, "mod_boots")
        build.build(self.romfs, mod, log=said.append, tunics=["pink", "green"])
        out = os.path.join(mod, "romfs")
        d = zs.Dicts.from_romfs(self.romfs)
        for c, letter in (("pink", "M"), ("green", "G")):
            child = d.decompress(build.read(os.path.join(out, f"Model/CoopTunic_Child_{c.capitalize()}.Player_Child.bfres.zs")))
            self.assertIn(f"P{letter}_Leather_Player_Child_Alb\x00".encode(), child)
            self.assertNotIn(b"Mt_Leather_Player_Child_Alb\x00", child)
            got = d.decompress(build.read(os.path.join(out, f"Tex/P{letter}_Leather_Player_Child_Alb.bntx.zs")))
            renamed = leather.replace(b"Mt_Leather_Player_Child_Alb\x00", f"P{letter}_Leather_Player_Child_Alb\x00".encode())
            self.assertEqual(got, look_live.mark_bntx(renamed, ord(letter)))
        self.assertFalse(os.path.exists(os.path.join(out, "Tex/PM_Boots_Player_Adult_Alb.bntx.zs")))
        self.assertTrue(any("Mt_Boots_Player_Adult_Alb" in line for line in said))
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertGreater(t.get("Tex/PM_Leather_Player_Child_Alb.bntx") or 0, 0)

    def test_build_tunics(self):
        from puppet_pack import tunic, zs
        mod = os.path.join(self.dir, "mod_t")
        m = build.build(self.romfs, mod, log=lambda *_: None, tunics=["red", "blue", "green"], test_tunic="red")
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        self.assertEqual(sorted(m["tunics"]), ["blue", "green", "red"])
        game_tile = d.decompress(build.read(os.path.join(self.romfs, "Tex/Angin_Tile_A_Alb.bntx.zs")))
        # green: the game's own tile under the green name, not recoloured (#202)
        green = d.decompress(build.read(os.path.join(out, "Tex/Angin_Tile_G_Alb.bntx.zs")))
        # (the puppets' copies are marked: their texels are never your own Link's, tunic.TUNIC_MARK)
        from puppet_pack import look_live as _ll
        unmark = lambda b: _ll.mark_bntx(b, tunic.TUNIC_MARK)
        # (your own Link's copies are marked too, their own way: tunic.SELF_MARK, npc-colour)
        selfmark = lambda b: _ll.mark_bntx(b, tunic.SELF_MARK)
        self.assertEqual(unmark(green), game_tile.replace(b"Angin_Tile_A_Alb\x00", b"Angin_Tile_G_Alb\x00"))
        self.assertNotEqual(_ll.texels(green), _ll.texels(game_tile))
        # your own Link: per colour but green, the tile recoloured under the game's name, beside
        # romfs/ (the kit copies one in); as long as the game's tile, so its size entry stands
        self.assertEqual(m["self_tiles"], {"red": "coop_self/red.bntx.zs", "blue": "coop_self/blue.bntx.zs"})
        self.assertFalse(os.path.exists(os.path.join(mod, "coop_self", "green.bntx.zs")))
        self.assertFalse(os.path.exists(os.path.join(out, "Tex", "Angin_Tile_A_Alb.bntx.zs")))
        for c in ("red", "blue"):
            own = d.decompress(build.read(os.path.join(mod, m["self_tiles"][c])))
            self.assertEqual(len(own), len(game_tile))
            self.assertIn(b"Angin_Tile_A_Alb\x00", own)
            self.assertNotEqual(own, game_tile)
            recoloured = d.decompress(build.read(os.path.join(out, f"Tex/{tunic.tile_name(c)}.bntx.zs")))
            self.assertEqual(own, selfmark(unmark(recoloured)).replace(tunic.tile_name(c).encode() + b"\x00",
                                                                       b"Angin_Tile_A_Alb\x00"))
        for c in ("red", "blue", "green"):
            tile = d.decompress(build.read(os.path.join(out, f"Tex/{tunic.tile_name(c)}.bntx.zs")))
            self.assertIn(tunic.tile_name(c).encode() + b"\x00", tile)
            for v in ("Child", "Adult"):
                model = d.decompress(build.read(os.path.join(out, f"Model/CoopTunic_{v}_{c.capitalize()}.Player_{v}.bfres.zs")))
                self.assertIn(tunic.tile_name(c).encode() + b"\x00", model)
                self.assertIn(f"Player_{v}".encode(), model)
                files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/CoopPuppet_{v}_{c.capitalize()}.pack.zs"))))
                ap = byml.loads(files[f"Actor/CoopPuppet_{v}_{c.capitalize()}.engine__actor__ActorParam.bgyml"])
                mi = ap["Components"]["ModelInfoRef"]
                self.assertEqual(byml.loads(files[mi[1:]]),
                                 {"FmdbName": f"Player_{v}", "ModelProjectName": f"CoopTunic_{v}_{c.capitalize()}"})
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(rows["CoopPuppet_Adult_Blue"]["ModelProjectName"], "CoopTunic_Adult_Blue")
        # --test-tunic: the plain puppets use the red model too
        self.assertEqual(rows["CoopPuppet_Adult"]["ModelProjectName"], "CoopTunic_Adult_Red")
        self.assertEqual(m["test_tunic"], "red")
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertIsNotNone(t.get("Tex/Angin_Tile_B_Alb.bntx"))
        self.assertIsNotNone(t.get("Model/CoopTunic_Child_Red.Player_Child.bfres"))
        # the dark tile (#202): per colour for the puppets, your own beside romfs/, and the child
        # models name the colour's dark tile
        game_dark = d.decompress(build.read(os.path.join(self.romfs, "Tex/Angin_Tile_A_Dark_Alb.bntx.zs")))
        self.assertEqual(m["self_dark_tiles"],
                         {"red": "coop_self/red.dark.bntx.zs", "blue": "coop_self/blue.dark.bntx.zs"})
        for c in ("red", "blue"):
            own = d.decompress(build.read(os.path.join(mod, m["self_dark_tiles"][c])))
            self.assertEqual(own, selfmark(tunic.self_dark_tile(game_tile, game_dark, c)))
            self.assertGreaterEqual(t.get(f"Tex/{tunic.dark_name(c)}.bntx"), len(own))
        self.assertEqual(unmark(d.decompress(build.read(os.path.join(out, "Tex/Angin_Tile_G_Dark_Alb.bntx.zs")))),
                         game_dark.replace(b"Angin_Tile_A_Dark_Alb\x00", b"Angin_Tile_G_Dark_Alb\x00"))
        child = d.decompress(build.read(os.path.join(out, "Model/CoopTunic_Child_Blue.Player_Child.bfres.zs")))
        self.assertIn(b"Angin_Tile_B_Dark_Alb\x00", child)
        self.assertNotIn(b"Angin_Tile_A_Dark_Alb\x00", child)
        # the adult's other tunic textures (#202): per colour for the puppets, the adult model
        # copies name them, and your own in self_files with the tiles
        adult = d.decompress(build.read(os.path.join(out, "Model/CoopTunic_Adult_Red.Player_Adult.bfres.zs")))
        for n in ("Mt_Vest", "Mt_Angin_Acs"):
            self.assertIn(f"{n}_Coop_R_Adult_Alb\x00".encode(), adult)
            self.assertNotIn(f"{n}_Player_Adult_Alb\x00".encode(), adult)
            self.assertTrue(os.path.isfile(os.path.join(out, f"Tex/{n}_Coop_G_Adult_Alb.bntx.zs")))
        # the child's cap knot / headband / collar and back string: the same, in the child copies
        child_red = d.decompress(build.read(os.path.join(out, "Model/CoopTunic_Child_Red.Player_Child.bfres.zs")))
        for n in ("Mt_Cloth_Parts", "Mt_Vest", "Mt_PantsParts"):
            self.assertIn(f"{n}_Coop_R_Child_Alb\x00".encode(), child_red)
            self.assertNotIn(f"{n}_Player_Child_Alb\x00".encode(), child_red)
            self.assertTrue(os.path.isfile(os.path.join(out, f"Tex/{n}_Coop_R_Child_Alb.bntx.zs")))
        self.assertNotIn(b"Mt_Vest_Coop_R_Adult_Alb\x00", child_red)
        self.assertNotIn(b"_Child_Alb\x00", adult)
        # your own Link: its own S copies and model copies naming them (colour-agree), never the
        # puppets' letter copies
        self.assertEqual(m["self_files"]["red"], {
            "Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/red.Angin_Tile_S_Alb.bntx.zs",
            "Tex/Angin_Tile_S_Dark_Alb.bntx.zs": "coop_self/red.Angin_Tile_S_Dark_Alb.bntx.zs",
            "Tex/Mt_Cloth_Parts_Coop_S_Child_Alb.bntx.zs": "coop_self/red.Mt_Cloth_Parts_Coop_S_Child_Alb.bntx.zs",
            "Tex/Mt_Vest_Coop_S_Child_Alb.bntx.zs": "coop_self/red.Mt_Vest_Coop_S_Child_Alb.bntx.zs",
            "Tex/Mt_PantsParts_Coop_S_Child_Alb.bntx.zs": "coop_self/red.Mt_PantsParts_Coop_S_Child_Alb.bntx.zs",
            "Tex/Mt_Vest_Coop_S_Adult_Alb.bntx.zs": "coop_self/red.Mt_Vest_Coop_S_Adult_Alb.bntx.zs",
            "Tex/Mt_Angin_Acs_Coop_S_Adult_Alb.bntx.zs": "coop_self/red.Mt_Angin_Acs_Coop_S_Adult_Alb.bntx.zs",
            "Model/Player_Adult.Player_Adult.bfres.zs": "coop_self/red.Player_Adult.bfres.zs",
            "Model/Player_Child.Player_Child.bfres.zs": "coop_self/red.Player_Child.bfres.zs"})
        for v, names in (("Child", ("Angin_Tile_S_Alb", "Angin_Tile_S_Dark_Alb", "Mt_Cloth_Parts_Coop_S_Child_Alb",
                                    "Mt_Vest_Coop_S_Child_Alb", "Mt_PantsParts_Coop_S_Child_Alb")),
                         ("Adult", ("Angin_Tile_S_Alb", "Mt_Vest_Coop_S_Adult_Alb", "Mt_Angin_Acs_Coop_S_Adult_Alb"))):
            own_model = d.decompress(build.read(os.path.join(mod, f"coop_self/red.Player_{v}.bfres.zs")))
            game_model = d.decompress(build.read(os.path.join(self.romfs, f"Model/Player_{v}.Player_{v}.bfres.zs")))
            self.assertEqual(len(own_model), len(game_model))   # the game's size entry stands
            for n in names:
                self.assertIn(n.encode() + b"\x00", own_model, n)
            self.assertNotIn(b"Angin_Tile_R_Alb\x00", own_model)
            self.assertNotIn(b"_Coop_R_", own_model)
        for rel in m["self_files"]["red"]:
            if rel.startswith("Tex/"):
                self.assertIsNotNone(t.get(rel[:-3]), rel)   # a size entry for every own texture
        # your own textures hold the texels the module finds them by (look files); the puppets' not
        own_tile = d.decompress(build.read(os.path.join(mod, m["self_files"]["red"]["Tex/Angin_Tile_S_Alb.bntx.zs"])))
        pup_tile = d.decompress(build.read(os.path.join(out, "Tex/Angin_Tile_R_Alb.bntx.zs")))
        red_look = dict(_ll.unpack(build.read(os.path.join(mod, "coop_look/red.bin"))))
        self.assertEqual(_ll.texels(own_tile), red_look["Angin_Tile_A_Alb"])
        self.assertNotEqual(_ll.texels(pup_tile), red_look["Angin_Tile_A_Alb"])
        self.assertEqual(_ll.texels(selfmark(unmark(pup_tile))), red_look["Angin_Tile_A_Alb"])
        # green has its own S copies too (npc-colour): the game's tunic textures are on Mido's and
        # Saria's models, so your own Link never wears them; green's are the game's, marked
        self.assertEqual(sorted(m["self_files"]["green"]), sorted(m["self_files"]["red"]))
        own_green = d.decompress(build.read(os.path.join(mod, m["self_files"]["green"]["Tex/Angin_Tile_S_Alb.bntx.zs"])))
        self.assertEqual(own_green, selfmark(game_tile).replace(b"Angin_Tile_A_Alb\x00", b"Angin_Tile_S_Alb\x00"))
        own_green_dark = d.decompress(build.read(os.path.join(
            mod, m["self_files"]["green"]["Tex/Angin_Tile_S_Dark_Alb.bntx.zs"])))
        self.assertEqual(own_green_dark,
                         selfmark(game_dark).replace(b"Angin_Tile_A_Dark_Alb\x00", b"Angin_Tile_S_Dark_Alb\x00"))
        self.assertGreaterEqual(t.get("Tex/Angin_Tile_S_Dark_Alb.bntx"), max(len(own_green_dark), len(game_tile)))
        green_model = d.decompress(build.read(os.path.join(mod, "coop_self/green.Player_Child.bfres.zs")))
        self.assertIn(b"Angin_Tile_S_Alb\x00", green_model)
        self.assertNotIn(b"Angin_Tile_A_Alb\x00", green_model)
        self.assertNotIn(b"Mt_Vest_Player_Child_Alb\x00", green_model)
        self.assertFalse(os.path.exists(os.path.join(mod, "coop_self", "green.dark.bntx.zs")))
        vest = d.decompress(build.read(os.path.join(mod, m["self_files"]["red"]["Tex/Mt_Vest_Coop_S_Adult_Alb.bntx.zs"])))
        game_vest = d.decompress(build.read(os.path.join(self.romfs, "Tex/Mt_Vest_Player_Adult_Alb.bntx.zs")))
        self.assertEqual(len(vest), len(game_vest))
        self.assertNotEqual(vest, game_vest)
        # the game's dark tile's entry holds the BC3 copy the kit puts in its place
        self.assertGreaterEqual(t.get("Tex/Angin_Tile_A_Dark_Alb.bntx"), len(game_tile))
        # your colour changed while the game runs (look_live): per colour, green too, the texels of
        # every tunic texture your Link wears, each as long as the game's own (written over them)
        from puppet_pack import look_live, tunic_extra
        expect = {c: f"coop_look/{c}.bin" for c in ("red", "blue", "green")}
        expect.update({f"puppet-{c}": f"coop_look/puppet-{c}.bin" for c in ("red", "blue")})   # (not green: the game's)
        self.assertEqual(m["look_files"], expect)
        # (0.11.9, exact puppet tunics) the puppets' copies as written: found in memory by these texels, the same
        # textures in the same order as green.bin's
        pup_red = look_live.unpack(build.read(os.path.join(mod, "coop_look/puppet-red.bin")))
        self.assertEqual(pup_red[0], ("Angin_Tile_R_Alb", _ll.texels(pup_tile)))
        green_look = look_live.unpack(build.read(os.path.join(mod, "coop_look/green.bin")))
        self.assertEqual(len(pup_red), len(green_look))
        self.assertFalse(os.path.exists(os.path.join(mod, "coop_look/puppet-green.bin")))
        names = ["Angin_Tile_A_Alb", "Angin_Tile_A_Dark_Alb"] + list(tunic_extra.EXTRA)
        game = {n: look_live.texels(d.decompress(build.read(os.path.join(self.romfs, f"Tex/{n}.bntx.zs"))))
                for n in names}
        looks = {c: look_live.unpack(build.read(os.path.join(mod, m["look_files"][c]))) for c in m["look_files"]}
        # green: the game's own marked as your own green copies are; no colour's texels are ever a
        # texture of the game's (the module finds your own Link's by them: npc-colour)
        self.assertEqual(looks["green"], [(n, look_live.mark(game[n], tunic.SELF_MARK)) for n in names])
        for c in looks:
            for n, data in looks[c]:
                self.assertNotIn(data, game.values(), (c, n))
        for c in ("red", "blue"):
            self.assertEqual([n for n, _ in looks[c]], names)
            for n, data in looks[c]:
                if n != tunic.DARK:   # (the dark tile: the kit's BC3 copy, below)
                    self.assertEqual(len(data), len(game[n]), n)
            self.assertNotEqual(looks[c][0][1], game[names[0]])
        # the tile is your own tile's; the dark tile the BC3 copy the kit puts over the game's for your
        # colour (self_dark_tiles): what the game's memory holds then
        self.assertEqual(looks["red"][0][1], look_live.texels(d.decompress(build.read(
            os.path.join(mod, m["self_tiles"]["red"])))))
        self.assertEqual(looks["red"][1][1], look_live.texels(d.decompress(build.read(
            os.path.join(mod, m["self_dark_tiles"]["red"])))))

    def test_build_look_files_without_green(self):
        from puppet_pack import look_live
        mod = os.path.join(self.dir, "mod_l")
        m = build.build(self.romfs, mod, log=lambda *_: None, tunics=["red"])
        # green is always there (to go back to), marked as your own green copies would be: never the
        # game's own texels, which Mido's model shares (npc-colour)
        from puppet_pack import tunic
        self.assertEqual(sorted(m["look_files"]), ["green", "puppet-red", "red"])   # (0.11.9: the puppets' red copy)
        green = look_live.unpack(build.read(os.path.join(mod, "coop_look", "green.bin")))
        self.assertEqual(green[0][0], "Angin_Tile_A_Alb")
        d = zs.Dicts.from_romfs(self.romfs)
        game_tile = look_live.texels(d.decompress(build.read(os.path.join(self.romfs, "Tex/Angin_Tile_A_Alb.bntx.zs"))))
        self.assertEqual(green[0][1], look_live.mark(game_tile, tunic.SELF_MARK))

    def test_build_no_tile_no_tunics(self):
        os.remove(os.path.join(self.romfs, "Tex", "Angin_Tile_A_Alb.bntx.zs"))
        m = build.build(self.romfs, os.path.join(self.dir, "mod_n"), log=lambda *_: None, tunics=["red"])
        self.assertEqual(m["tunics"], {})
        self.assertEqual(m["self_tiles"], {})
        self.assertFalse(m["tunics_off"])  # asked for, none made: the kit says so
        self.assertEqual(sorted(a["actor"] for a in m["actors"]), ["CoopPuppet_Adult", "CoopPuppet_Child"])

    def test_build_from_nup_writes_the_room_table(self):
        # A .nup gave "coop_rooms.txt: 0 placements in 0 rooms of 0 dungeons": only the pack's own
        # sources were taken out of it, not the scene files the room table is made from.
        self.write("Banc/Dun/Dun_Static.bcett.byml.zs", zstandard.ZstdCompressor().compress(byml.dumps(
            {"Actors": [{"Gyaml": "A", "Hash": byml.UInt64(1), "Translate": [1.0, 2.0, 3.0],
                         "Dynamic": {"DefaultDungeonRoomIndex": 4}}], "FilePath": "x"})))
        self.write("Banc/Dun/Dun_Static.other.zs", b"not a scene file")
        tid = int(dumpcheck.TITLE_ID, 16)
        game = os.path.join(self.dir, "game.nup")
        nup.write_nup(game, [(tid | 0x800, 0x20000, nup.KIND_UPDATE,
                              {k: (v, nup.CODEC_RAW) for k, v in self.romfs_files().items()})])
        with nup.Nup(game) as n:
            self.assertEqual(build.nup_scene_files(n), ["Banc/Dun/Dun_Static.bcett.byml.zs"])
        mod = os.path.join(self.dir, "from_nup_rooms")
        quiet = io.StringIO()
        with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
            self.assertEqual(build.main(["--romfs", game, "--mod-dir", mod, "--any-version"]), 0)
        text = build.read(os.path.join(mod, "coop_rooms.txt")).decode()
        self.assertEqual([line for line in text.splitlines() if not line.startswith("#")], ["Dun 4 1.00 2.00 3.00"])
        manifest = json.loads(build.read(os.path.join(mod, "coop_puppet.json")))
        self.assertEqual(manifest["rooms"], {"scenes": 1, "rooms": 1, "placements": 1})

    def make_model_mod(self, name="model_mod", exefs=False, change=True):
        """A made-up character model mod (skin.py): the adult player pointed at a model of its own,
        the child left as the game's, an AS root replaced in place, new files and an in-place one."""
        from puppet_pack import zs
        d = zs.Dicts.from_romfs(self.romfs)
        plain = zstandard.ZstdCompressor()
        root = os.path.join(self.dir, name)
        romfs = os.path.join(root, "romfs")

        def put(rel, data):
            path = os.path.join(romfs, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
        pack_dict = zstandard.ZstdCompressionDict(d.by_name["pack.zsdic"].as_bytes())
        adult = fake_player_pack("Adult")
        if change:
            ap_path = "Actor/Player_Adult.engine__actor__ActorParam.bgyml"
            doc = byml.loads(adult[ap_path])
            doc["Components"]["ModelInfoRef"] = "?Component/ModelInfo/Player_Mod_Adult.engine__component__ModelInfo.bgyml"
            doc["Components"]["AnimationRef"] = "?Component/AnimationParam/Player_Mod_Adult.engine__component__AnimationParam.bgyml"
            adult[ap_path] = byml.dumps(doc)
            adult["Component/ModelInfo/Player_Mod_Adult.engine__component__ModelInfo.bgyml"] = byml.dumps(
                {"FmdbName": "Player_Mod_Adult", "ModelProjectName": "Npc_Mod_Adult"})
            adult["Component/AnimationParam/Player_Mod_Adult.engine__component__AnimationParam.bgyml"] = byml.dumps(
                {"AnimationResources": [{"IsRetarget": True, "ModelProjectName": "Mod__Adult_01_Animation",
                                         "RetargetModel": "Skeleton"}]})
        for v, files in (("Adult", adult), ("Child", fake_player_pack("Child"))):
            put(f"Pack/Actor/Player_{v}.pack.zs", zstandard.ZstdCompressor(dict_data=pack_dict).compress(sarc.write(files)))
        put("AS/Player_Adult.root.asb.zs", plain.compress(b"ASB mod root"))
        put("Model/Npc_Mod_Adult.Player_Mod_Adult.bfres.zs", plain.compress(b"FRES mod model"))
        put("Model/Mod__Adult_01_Animation.Skeleton.bfres.zs", plain.compress(b"FRES mod anim"))
        put("Model/Player_Adult.Player_Adult.bfres.zs", plain.compress(b"FRES replaced in place"))
        put("Mals/USen.Product.110.sarc.zs", plain.compress(b"text"))
        # Gear: a Goron tunic made for the mod's body (its own model), and a sword it ships unchanged.
        goron = "Armor_Adult_Goron"
        g_info = "Component/ModelInfo/Armor_Goron.engine__component__ModelInfo.bgyml"
        put(f"Pack/Actor/{goron}.pack.zs", plain.compress(sarc.write({
            f"Actor/{goron}.engine__actor__ActorParam.bgyml": byml.dumps(
                {"Components": {"ModelInfoRef": "?" + g_info, "ArmorRef": "?Component/ArmorParam/G.bgyml"}}),
            g_info: byml.dumps({"FmdbName": "Player_Mod_Adult_Goron", "ModelProjectName": "Npc_Mod_Adult"}),
            "Component/ArmorParam/G.bgyml": byml.dumps({"A": 1})})))
        put("Model/Npc_Mod_Adult.Player_Mod_Adult_Goron.bfres.zs", plain.compress(b"FRES mod goron"))
        sword = "Weapon_Sword_Kokiri"
        s_info = "Component/ModelInfo/Sword.engine__component__ModelInfo.bgyml"
        put(f"Pack/Actor/{sword}.pack.zs", plain.compress(sarc.write({
            f"Actor/{sword}.engine__actor__ActorParam.bgyml": byml.dumps({"Components": {"ModelInfoRef": "?" + s_info}}),
            s_info: byml.dumps({"FmdbName": sword, "ModelProjectName": sword})})))
        ai = byml.loads(d.decompress(build.read(os.path.join(self.romfs, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))
        if not any(r["__RowId"] == goron for r in ai):
            ai.append({"__RowId": goron, "ActorName": goron, "FmdbName": "Armor_Adult_Goron",
                       "ModelProjectName": "Armor_Adult_Goron", "InstanceHeapSize": 1000})
            ai.append({"__RowId": sword, "FmdbName": sword, "ModelProjectName": sword})
            self.write("RSDB/ActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(ai)))
            gai = [{"__RowId": r["__RowId"]} for r in ai]
            self.write("RSDB/GameActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(gai)))
        t = rstb.Rstb()
        t.set("Model/Npc_Mod_Adult.Player_Mod_Adult.bfres", 777777)
        t.set("AS/Player_Adult.root.asb", 3000000)
        put("System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs", plain.compress(t.dumps()))
        if exefs:
            os.makedirs(os.path.join(root, "exefs"))
        # The game's own table knows the model the mod replaces in place.
        tpath = os.path.join(self.romfs, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs")
        game = rstb.Rstb.loads(d.decompress(build.read(tpath)))
        game.set("Model/Player_Adult.Player_Adult.bfres", 50000)
        game.set("AS/Player_Adult.root.asb", 2000000)
        self.write("System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs", plain.compress(game.dumps()))
        return root

    def test_build_skin_effects_only_on_request(self):
        """A mod's own copy of a game effect (a recoloured sword glow) reaches every sword with that
        effect, so a skin takes it only with skin_effects (--skin-effects), as it is, with a size entry and
        in the skin's hash."""
        mod_src = self.make_model_mod()
        plain = zstandard.ZstdCompressor()
        rel = "Effect/Weapon_Sword_Master.Test.vsetb.byml.zs"
        data = b"VFXB red glow" + bytes(51)
        self.write(rel, plain.compress(b"VFXB game glow" + bytes(50)))
        path = os.path.join(mod_src, "romfs", *rel.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(plain.compress(data))
        d = zs.Dicts.from_romfs(self.romfs)
        plain_mod = os.path.join(self.dir, "mod_no_effects")
        [off] = build.build(self.romfs, plain_mod, log=lambda _l: None, skins=[("Mod", mod_src)], look_copies=0)["skins"]
        self.assertNotIn(rel, off["files"])
        self.assertFalse(os.path.exists(os.path.join(plain_mod, "romfs", *rel.split("/"))))
        fx_mod = os.path.join(self.dir, "mod_effects")
        [on] = build.build(self.romfs, fx_mod, log=lambda _l: None, skins=[("Mod", mod_src)], look_copies=0,
                           skin_effects=True)["skins"]
        self.assertIn(rel, on["files"])
        self.assertEqual(d.decompress(build.read(os.path.join(fx_mod, "romfs", *rel.split("/")))), data)
        # (design-custom-models-0145 r2.5: the hash is the mod folder's own, the same whatever the build takes of it)
        self.assertEqual(on["sha256"], off["sha256"])
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            fx_mod, "romfs", "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertGreaterEqual(t.get(rel[:-3]) or 0, len(data))

    def test_build_skin_effects_new_replaced_and_other_version(self):
        """With --skin-effects: a replaced game effect file is taken once; a mod's new effect file is a
        new file (taken once, not again as an effect: one entry in files, one size entry); a link table
        made for another game version is skipped with a line, never taken as a new file."""
        mod_src = self.make_model_mod()
        plain = zstandard.ZstdCompressor()
        replaced = "Effect/Weapon_Sword_Master.Test.vsetb.byml.zs"
        new = "Effect/Mod_Own_Glow.Test.vsetb.byml.zs"
        table = "ELink2/elink2.Product.999.belnk.zs"
        other = "ELink2/elink2.Product.998.belnk.zs"
        self.write(replaced, plain.compress(b"VFXB game glow" + bytes(50)))
        self.write(table, plain.compress(b"ELNK game table" + bytes(49)))
        for rel, body in ((replaced, b"VFXB red"), (new, b"VFXB own"), (table, b"ELNK mod"), (other, b"ELNK old")):
            path = os.path.join(mod_src, "romfs", *rel.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(plain.compress(body + bytes(56)))
        said = []
        mod = os.path.join(self.dir, "mod_effects_kinds")
        [entry] = build.build(self.romfs, mod, log=said.append, skins=[("Mod", mod_src)], look_copies=0,
                              skin_effects=True)["skins"]
        for rel in (replaced, new, table):
            self.assertEqual(entry["files"].count(rel), 1, rel)
            self.assertTrue(os.path.exists(os.path.join(mod, "romfs", *rel.split("/"))), rel)
        self.assertNotIn(other, entry["files"])
        self.assertFalse(os.path.exists(os.path.join(mod, "romfs", *other.split("/"))))
        self.assertTrue(any(other in line and "left out" in line for line in said), said)
        # Without the switch the new effect resource still comes (a new file), the game's copies do not.
        [off] = build.build(self.romfs, os.path.join(self.dir, "mod_effects_off"), log=lambda _l: None,
                            skins=[("Mod", mod_src)], look_copies=0)["skins"]
        self.assertEqual([f for f in off["files"] if f.startswith(("Effect/", "ELink2/"))], [new])

    def make_recolour_sword(self, mod_src, game_model=True):
        """The game's Master Sword on its own model, the dark sword's model in the game (or not),
        and the mod's sword pack naming the dark model with no model file of its own."""
        plain = zstandard.ZstdCompressor()
        sword, dark = "Weapon_Sword_Master", "Weapon_Sword_Master_Dark"
        info = "Component/ModelInfo/Master.engine__component__ModelInfo.bgyml"

        def sword_pack(model):
            return plain.compress(sarc.write({
                f"Actor/{sword}.engine__actor__ActorParam.bgyml": byml.dumps({"Components": {"ModelInfoRef": "?" + info}}),
                info: byml.dumps({"FmdbName": model, "ModelProjectName": model})}))
        self.write(f"Pack/Actor/{sword}.pack.zs", sword_pack(sword))
        if game_model:
            self.write(f"Model/{dark}.{dark}.bfres.zs", plain.compress(b"FRES game dark sword"))
        d = zs.Dicts.from_romfs(self.romfs)
        ai = byml.loads(d.decompress(build.read(os.path.join(self.romfs, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))
        ai.append({"__RowId": sword, "ActorName": sword, "FmdbName": sword, "ModelProjectName": sword})
        self.write("RSDB/ActorInfo.Product.999.rstbl.byml.zs", plain.compress(byml.dumps(ai)))
        self.write("RSDB/GameActorInfo.Product.999.rstbl.byml.zs",
                   plain.compress(byml.dumps([{"__RowId": r["__RowId"]} for r in ai])))
        with open(os.path.join(mod_src, "romfs", "Pack", "Actor", f"{sword}.pack.zs"), "wb") as f:
            f.write(sword_pack(dark))
        return sword, dark, info

    def test_build_skin_gear_on_a_model_the_game_has(self):
        """A mod that points an item at another model the game already has (a recolour mod: the Master
        Sword on the dark sword's model) brings no model file of its own; the skin still gets a copy of
        the item naming the game's model, the game's item stays the game's, and the wearer's own Link
        is not given the mod's item pack (it would replace the game's item for every Link there)."""
        mod_src = self.make_model_mod()
        sword, dark, info = self.make_recolour_sword(mod_src)
        mod = os.path.join(self.dir, "mod_skin_gear")
        m = build.build(self.romfs, mod, log=lambda _l: None, skins=[("Mod", mod_src)], look_copies=0)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        [entry] = m["skins"]
        self.assertEqual(entry["gear"], {"Armor_Adult_Goron": "Armor_Adult_Goron_Skin_Mod",
                                         sword: f"{sword}_Skin_Mod"})
        g = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{sword}_Skin_Mod.pack.zs"))))
        self.assertEqual(byml.loads(g[f"Component/ModelInfo/{sword}_Skin_Mod.engine__component__ModelInfo.bgyml"]),
                         {"FmdbName": dark, "ModelProjectName": dark})
        self.assertFalse(os.path.exists(os.path.join(out, f"Model/{dark}.{dark}.bfres.zs")))  # the game's model
        self.assertFalse(os.path.exists(os.path.join(out, f"Pack/Actor/{sword}.pack.zs")))   # the game's item stays
        self.assertEqual(list(entry["self_files"]), ["Pack/Actor/Player_Adult.pack.zs"])     # the player pack only
        self.assertFalse(os.path.exists(os.path.join(mod, f"coop_skin_self/Mod/{sword}.pack.zs")))
        # A model neither the mod nor the game has: still no copy (the Kokiri sword of make_model_mod).
        self.assertNotIn("Weapon_Sword_Kokiri", entry["gear"])

    def test_build_skin_gear_asks_the_game_not_the_folder(self):
        """From a .nup the romfs folder holds only some of the game's files: the game is asked through
        game_has and game_read (the reader), not the folder. And an item whose model is nowhere is
        left out with a line."""
        mod_src = self.make_model_mod()
        sword, dark, _info = self.make_recolour_sword(mod_src, game_model=False)  # not in the folder
        said = []
        mod = os.path.join(self.dir, "mod_skin_reader")

        def has(path):
            return path == f"Model/{dark}.{dark}.bfres.zs" or os.path.isfile(os.path.join(self.romfs, path))
        m = build.build(self.romfs, mod, log=said.append, skins=[("Mod", mod_src)], look_copies=0,
                        game_has=has, game_read=lambda path: build.read(os.path.join(self.romfs, path)))
        self.assertIn(sword, m["skins"][0]["gear"])
        # The folder alone (no reader): the model is nowhere, so the sword is left out, said in the log.
        said = []
        m = build.build(self.romfs, os.path.join(self.dir, "mod_skin_folder"), log=said.append,
                        skins=[("Mod", mod_src)], look_copies=0)
        self.assertNotIn(sword, m["skins"][0]["gear"])
        self.assertTrue(any(f"{sword} left out" in line and dark in line for line in said), said)

    def test_build_skin(self):
        from puppet_pack import skin
        mod_src = self.make_model_mod()
        mod = os.path.join(self.dir, "mod_skin")
        said = []
        m = build.build(self.romfs, mod, log=said.append, skins=[("Mod", mod_src)], look_copies=0)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        [entry] = m["skins"]
        # Only the age the mod changes; the child is the game's own, left out.
        self.assertEqual(entry["variants"], ["Adult"])
        self.assertEqual(entry["models"], {"Adult": "Npc_Mod_Adult"})
        self.assertEqual(entry["actors"], {"Adult": "CoopPuppet_Adult_Skin_Mod"})
        self.assertEqual(entry["as"], {"Adult": "AS/CoopSkin_Mod_Adult.root.asb"})
        self.assertEqual(len(entry["sha256"]), 64)
        self.assertTrue(any("skin Mod: Adult" in line and "Child unchanged" in line for line in said))
        # The mod's new files come along; what it replaces in place and its text do not.
        self.assertEqual(sorted(entry["files"]), ["AS/CoopSkin_Mod_Adult.root.asb.zs",
                                                  "Model/Mod__Adult_01_Animation.Skeleton.bfres.zs",
                                                  "Model/Npc_Mod_Adult.Player_Mod_Adult.bfres.zs",
                                                  "Model/Npc_Mod_Adult.Player_Mod_Adult_Goron.bfres.zs",
                                                  "Pack/Actor/Armor_Adult_Goron_Skin_Mod.pack.zs"])
        # Gear: only the piece with a model of the mod's own, as a copy of its own; the game's stays.
        self.assertEqual(entry["gear"], {"Armor_Adult_Goron": "Armor_Adult_Goron_Skin_Mod"})
        self.assertFalse(os.path.exists(os.path.join(out, "Pack/Actor/Armor_Adult_Goron.pack.zs")))
        g = sarc.read(d.decompress(build.read(os.path.join(out, "Pack/Actor/Armor_Adult_Goron_Skin_Mod.pack.zs"))))
        g_comps = byml.loads(g["Actor/Armor_Adult_Goron_Skin_Mod.engine__actor__ActorParam.bgyml"])["Components"]
        g_info = "Component/ModelInfo/Armor_Adult_Goron_Skin_Mod.engine__component__ModelInfo.bgyml"
        self.assertEqual(g_comps["ModelInfoRef"], "?" + g_info)
        self.assertEqual(byml.loads(g[g_info]), {"FmdbName": "Player_Mod_Adult_Goron", "ModelProjectName": "Npc_Mod_Adult"})
        self.assertIn("Component/ArmorParam/G.bgyml", g)
        self.assertFalse(os.path.exists(os.path.join(out, "Model/Player_Adult.Player_Adult.bfres.zs")))
        self.assertFalse(os.path.exists(os.path.join(out, "AS/Player_Adult.root.asb.zs")))
        self.assertFalse(os.path.exists(os.path.join(out, "Mals")))
        self.assertEqual(d.decompress(build.read(os.path.join(out, "AS/CoopSkin_Mod_Adult.root.asb.zs"))), b"ASB mod root")
        # The skin puppet: the mod's model and animations, its own AS copy.
        files = sarc.read(d.decompress(build.read(os.path.join(out, "Pack/Actor/CoopPuppet_Adult_Skin_Mod.pack.zs"))))
        comps = byml.loads(files["Actor/CoopPuppet_Adult_Skin_Mod.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(comps["ASRef"], "?AS/CoopSkin_Mod_Adult.root.asb")
        self.assertEqual(comps["ModelInfoRef"], "?Component/ModelInfo/Player_Mod_Adult.engine__component__ModelInfo.bgyml")
        self.assertIn("Component/AnimationParam/Player_Mod_Adult.engine__component__AnimationParam.bgyml", files)
        # The plain puppet keeps the game's AS and model.
        plain = sarc.read(d.decompress(build.read(os.path.join(out, "Pack/Actor/CoopPuppet_Adult.pack.zs"))))
        pc = byml.loads(plain["Actor/CoopPuppet_Adult.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(pc["ASRef"], "?AS/Player_Adult.root.asb")
        self.assertEqual(pc["ModelInfoRef"], "?Component/ModelInfo/Adult.engine__component__ModelInfo.bgyml")
        # ActorInfo: the skin's row names the mod's model and adds its animations.
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        row = rows["CoopPuppet_Adult_Skin_Mod"]
        self.assertEqual(row["ModelProjectName"], "Npc_Mod_Adult")
        self.assertEqual(row["FmdbName"], "Player_Mod_Adult")
        self.assertIn({"ModelProjectName": "Mod__Adult_01_Animation"}, row["AnimationResources"])
        self.assertNotIn("ActorName", row)
        self.assertNotIn("CoopPuppet_Child_Skin_Mod", rows)
        self.assertEqual(rows["CoopPuppet_Adult"]["FmdbName"], "Player_Adult")
        g_row = rows["Armor_Adult_Goron_Skin_Mod"]
        self.assertEqual((g_row["ActorName"], g_row["ModelProjectName"], g_row["FmdbName"], g_row["InstanceHeapSize"]),
                         ("Armor_Adult_Goron_Skin_Mod", "Npc_Mod_Adult", "Player_Mod_Adult_Goron", 1000))
        self.assertEqual(rows["Armor_Adult_Goron"]["ModelProjectName"], "Armor_Adult_Goron")
        self.assertNotIn("Weapon_Sword_Kokiri_Skin_Mod", rows)
        # Size table: the mod's own entries, the bigger AS entry for the copy.
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            out, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertEqual(t.get("Model/Npc_Mod_Adult.Player_Mod_Adult.bfres"), 777777)
        self.assertEqual(t.get("AS/CoopSkin_Mod_Adult.root.asb"), 3000000)
        self.assertEqual(t.get("AS/Player_Adult.root.asb"), 2000000)  # the game's own stays
        self.assertGreater(t.get("Model/Mod__Adult_01_Animation.Skeleton.bfres") or 0, 0)  # no mod entry: from the file
        self.assertGreater(t.get("Pack/Actor/CoopPuppet_Adult_Skin_Mod.pack") or 0, 0)
        # Your own Link in the skin: the mod's player pack beside the pack (not in romfs/), its AS on the copy.
        self.assertEqual(entry["self_files"], {"Pack/Actor/Player_Adult.pack.zs": "coop_skin_self/Mod/Player_Adult.pack.zs"})
        self.assertFalse(os.path.exists(os.path.join(out, "Pack/Actor/Player_Adult.pack.zs")))
        own = sarc.read(d.decompress(build.read(os.path.join(mod, "coop_skin_self/Mod/Player_Adult.pack.zs"))))
        base = byml.loads(own["Actor/Player_Base.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(base["ASRef"], "?AS/CoopSkin_Mod_Adult.root.asb")
        top = byml.loads(own["Actor/Player_Adult.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertIn("Player_Mod_Adult", top["ModelInfoRef"])
        self.assertGreater(t.get("Pack/Actor/Player_Adult.pack") or 0, 0)
        actors = {a["actor"]: a for a in m["actors"]}
        self.assertEqual(actors["CoopPuppet_Adult_Skin_Mod"]["skin"], "Mod")
        self.assertIsNone(actors["CoopPuppet_Adult"]["skin"])
        self.assertIsNone(m["test_skin"])
        # The same mod gives the same hash.
        m2 = build.build(self.romfs, os.path.join(self.dir, "mod_skin2"), log=lambda *_: None,
                         skins=[("Mod", mod_src)], look_copies=0)
        self.assertEqual(m2["skins"][0]["sha256"], entry["sha256"])
        self.assertEqual(skin.actor_name("Adult", "Mod"), "CoopPuppet_Adult_Skin_Mod")

    def test_build_model_only_skin(self):
        """design-custom-models-0145 P1: a model-only folder (romfs/Model/Player_Adult.Player_Adult.bfres.zs + Tex) is a
        skin puppet whose model is the folder's under CoopSkin_<id>_Adult; its row names that project and the game's
        FmdbName; the plain puppet keeps the game's model."""
        import test_coop_models as tcm
        plain = zstandard.ZstdCompressor(write_content_size=True)
        mats = [("Mt_Body", ["Angin_Tile_A_Alb", "Mt_Vest_Player_Adult_Alb"]), ("Mt_Hair", ["Mt_Angin_Acs_Player_Adult_Alb"])]
        self.write("Model/Player_Adult.Player_Adult.bfres.zs", plain.compress(tcm.fake_model(materials=mats)))
        tpath = os.path.join(self.romfs, "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs")
        d = zs.Dicts.from_romfs(self.romfs)
        game = rstb.Rstb.loads(d.decompress(build.read(tpath)))
        game.set("Model/Player_Adult.Player_Adult.bfres", 300000)
        self.write("System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs", plain.compress(game.dumps()))
        src = os.path.join(self.dir, "ss_model")
        mine = [("Mt_Body", ["Mt_Body_SSOld_Alb", "Mt_Vest_Player_Adult_Alb"]), ("Mt_Hair", ["Mt_Angin_Acs_Player_Adult_Alb"])]
        tcm.CoopModelsTest.put(src, "romfs/Model/Player_Adult.Player_Adult.bfres.zs",
                               plain.compress(tcm.fake_model(materials=mine, pad=5000)))
        tcm.CoopModelsTest.put(src, "romfs/Tex/Mt_Body_SSOld_Alb.bntx.zs", plain.compress(tcm.fake_tex()))
        said = []
        mod = os.path.join(self.dir, "mod_model_only")
        m = build.build(self.romfs, mod, log=said.append, skins=[("SS", src)], look_copies=0)
        [entry] = m["skins"]
        self.assertEqual((entry["form"], entry["variants"], entry["actors"]),
                         ("model", ["Adult"], {"Adult": "CoopPuppet_Adult_Skin_SS"}), said)
        out = os.path.join(mod, "romfs")
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        row = rows["CoopPuppet_Adult_Skin_SS"]
        self.assertEqual((row["ModelProjectName"], row["FmdbName"]), ("CoopSkin_SS_Adult", "Player_Adult"))
        self.assertNotEqual(rows["CoopPuppet_Adult"].get("ModelProjectName"), "CoopSkin_SS_Adult")
        files = sarc.read(d.decompress(build.read(os.path.join(out, "Pack/Actor/CoopPuppet_Adult_Skin_SS.pack.zs"))))
        comps = byml.loads(files["Actor/CoopPuppet_Adult_Skin_SS.engine__actor__ActorParam.bgyml"])["Components"]
        info = files[comps["ModelInfoRef"][1:]]
        self.assertEqual(byml.loads(info), {"FmdbName": "Player_Adult", "ModelProjectName": "CoopSkin_SS_Adult"})
        self.assertEqual(comps["ASRef"], "?AS/Player_Adult.root.asb")   # (Link's own AS: the same skeleton)
        self.assertTrue(os.path.exists(os.path.join(out, "Model", "CoopSkin_SS_Adult.Player_Adult.bfres.zs")))
        self.assertTrue(os.path.exists(os.path.join(out, "Tex", "Mt_Body_SSOld_Alb.bntx.zs")))
        self.assertEqual(entry["sha256"], tcm.coop_models.folder_hash(
            os.path.join(src, "romfs"), tcm.coop_models.romfs_files(os.path.join(src, "romfs")), build.read))

    def test_build_skin_quiet_copy(self):
        # With puppets the game's perception sees, each skin puppet has its quiet copy too.
        self.add_perception_and_guards()
        mod_src = self.make_model_mod()
        m = build.build(self.romfs, os.path.join(self.dir, "mod_skin_q"), log=lambda *_: None,
                        skins=[("Mod", mod_src)], look_copies=0, perception=True)
        actors = {a["actor"]: a for a in m["actors"]}
        self.assertTrue(actors["CoopPuppet_AdultQuiet_Skin_Mod"]["quiet"])
        self.assertEqual(actors["CoopPuppet_AdultQuiet_Skin_Mod"]["skin"], "Mod")
        self.assertFalse(actors["CoopPuppet_Adult_Skin_Mod"]["quiet"])

    def test_build_test_skin(self):
        mod_src = self.make_model_mod()
        mod = os.path.join(self.dir, "mod_test_skin")
        m = build.build(self.romfs, mod, log=lambda *_: None, skins=[("Mod", mod_src)], test_skin="mod",
                        tunics=["red"], look_copies=0)
        d = zs.Dicts.from_romfs(self.romfs)
        out = os.path.join(mod, "romfs")
        self.assertEqual(m["test_skin"], "Mod")
        for actor in ("CoopPuppet_Adult", "CoopPuppet_Adult_Red"):
            files = sarc.read(d.decompress(build.read(os.path.join(out, f"Pack/Actor/{actor}.pack.zs"))))
            comps = byml.loads(files[f"Actor/{actor}.engine__actor__ActorParam.bgyml"])["Components"]
            self.assertEqual(comps["ASRef"], "?AS/CoopSkin_Mod_Adult.root.asb", actor)
            self.assertIn("Player_Mod_Adult", comps["ModelInfoRef"], actor)
        # The child: the mod does not change it, so the child puppets stay Link.
        files = sarc.read(d.decompress(build.read(os.path.join(out, "Pack/Actor/CoopPuppet_Child.pack.zs"))))
        comps = byml.loads(files["Actor/CoopPuppet_Child.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertNotIn("Player_Mod", comps["ModelInfoRef"])
        with self.assertRaises(build.BuildError):
            build.build(self.romfs, os.path.join(self.dir, "mod_x"), log=lambda *_: None,
                        skins=[("Mod", mod_src)], test_skin="Other", look_copies=0)

    def test_find_characters_v4_profile_mods_list(self):
        # design-longshot4-install I6: on Longshot 4 the pack is the profile's manual mod <profile>/mods/coop-puppet
        # (made in mods/_coop-puppet.new); the Character Select mod beside it is off when profile.json's entry says so.
        prof = os.path.join(self.dir, "v4profile")
        cs = os.path.join(prof, "mods", "OoT CS")
        os.makedirs(os.path.join(cs, "romfs", "Model"))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 1, "PreActorRenderInfoHeapSize": 1} for v in build.VARIANTS},
               "characters": [{"number": 7, "name": "Made Up", "file": 5}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        with open(os.path.join(cs, "romfs", "Model", "Player_Child_C005.Player_Child.bfres.zs"), "wb") as f:
            f.write(b"made up")
        pack = os.path.join(prof, "mods", "_coop-puppet.new")
        os.makedirs(pack)
        self.assertEqual(build.find_characters(pack, log=lambda *_: None)["files"], {5: ["Child"]})   # no profile.json: on
        def profile(on):
            with open(os.path.join(prof, "profile.json"), "w", encoding="utf-8") as f:
                json.dump({"v": 1, "mods": [{"id": "local/OoT CS", "path": "mods/OoT CS", "on": on}]}, f)
        profile(False)
        self.assertTrue(build.profile_mod_off(os.path.join(prof, "mods"), "OoT CS"))
        self.assertIsNone(build.find_characters(pack, log=lambda *_: None))
        profile(True)
        self.assertFalse(build.profile_mod_off(os.path.join(prof, "mods"), "oot cs"))
        self.assertEqual(build.find_characters(pack, log=lambda *_: None)["numbers"], {5: 7})

    def test_profile_mod_off_is_longshot_s_rule(self):
        # (review CHANGES round 4: merge_tables.profile_switch, as kit-paths.ps1 Test-KitModListOff and the module's
        # TomlRows: only the first entry with the folder's exact id, its mod.toml id else local/<folder>, switches it)
        prof = os.path.join(self.dir, "v4rule")
        mods = os.path.join(prof, "mods")
        os.makedirs(os.path.join(mods, "OoT CS"))
        os.makedirs(os.path.join(mods, "seed"))
        with open(os.path.join(mods, "seed", "mod.toml"), "w", encoding="utf-8") as f:
            f.write('id = "local/randomizer-ab"\n')
        self.assertFalse(build.profile_mod_off(mods, "seed"))   # no profile.json: not a v4 profile, on

        def profile(entries, **extra):
            with open(os.path.join(prof, "profile.json"), "w", encoding="utf-8") as f:
                json.dump({"v": 1, "mods": entries, **extra}, f)
        profile([])
        self.assertFalse(build.profile_mod_off(mods, "OoT CS"))   # plain, no entry, not recorded: on
        self.assertTrue(build.profile_mod_off(mods, "seed"))      # a mod.toml id with no entry: off (mod.rs:1568)
        profile([], mods_recorded=True)
        self.assertTrue(build.profile_mod_off(mods, "OoT CS"))    # recorded: a plain folder with no entry is off (:1840)
        profile([{"id": "local/seed", "path": "mods/seed", "on": True},
                 {"id": "local/oot cs", "path": "mods/OoT CS", "on": False}])
        self.assertTrue(build.profile_mod_off(mods, "seed"))      # a stale local/<folder> entry is not its switch
        self.assertFalse(build.profile_mod_off(mods, "OoT CS"))   # nor an entry in another case with its path
        profile([{"id": "someone/old", "path": "mods/OoT CS", "on": False}])
        self.assertFalse(build.profile_mod_off(mods, "OoT CS"))   # nor a renamed mod's stale entry under another id
        profile([{"id": "local/randomizer-ab", "on": True}, {"id": "local/randomizer-ab", "on": False}])
        self.assertFalse(build.profile_mod_off(mods, "seed"))     # its own id: the first entry stands
        with open(os.path.join(prof, "profile.json"), "w", encoding="utf-8") as f:
            f.write('{"mods": [{"id": 3}]}')
        self.assertTrue(build.profile_mod_off(mods, "seed"))      # not a list: the defaults
        self.assertFalse(build.profile_mod_off(mods, "OoT CS"))

    def test_find_characters_follows_models_and_mods_list(self):
        # C #58 (lane 051234): only the models there count (a UI-only Character Select gives no characters), and a mod
        # switched off in the Mods tab gives none (the game loads none of its models).
        mods = os.path.join(self.dir, "mods_list")
        cs = os.path.join(mods, "OoT Character Select")
        os.makedirs(os.path.join(cs, "romfs", "Model"))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 1, "PreActorRenderInfoHeapSize": 1} for v in build.VARIANTS},
               "characters": [{"number": 7, "name": "Made Up", "file": 5}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        pack = os.path.join(mods, "contents", "0400486024DEC000", "coop-puppet")
        os.makedirs(pack)
        self.assertIsNone(build.find_characters(pack, log=lambda *_: None))   # UI-only: no models
        with open(os.path.join(cs, "romfs", "Model", "Player_Child_C005.Player_Child.bfres.zs"), "wb") as f:
            f.write(b"made up")
        self.assertEqual(build.find_characters(pack, log=lambda *_: None)["files"], {5: ["Child"]})
        with open(os.path.join(mods, "coop-mods.list"), "w", encoding="utf-8", newline="") as f:
            f.write("coop-mods 1\r\non contents/0400486024DEC000/coop-puppet\r\noff oot character select\r\n")
        self.assertIsNone(build.find_characters(pack, log=lambda *_: None))
        with open(os.path.join(mods, "coop-mods.list"), "w", encoding="utf-8") as f:
            f.write("coop-mods 1\non OoT Character Select\n")
        self.assertEqual(build.find_characters(pack, log=lambda *_: None)["numbers"], {5: 7})
        # Original game's "default off" (report 266): no row for it in such a list is off, as the game reads it.
        with open(os.path.join(mods, "coop-mods.list"), "w", encoding="utf-8") as f:
            f.write("coop-mods 1\ndefault off\non contents/0400486024DEC000/coop-puppet\n")
        self.assertTrue(build.mod_list_off(mods, "OoT Character Select"))
        self.assertIsNone(build.find_characters(pack, log=lambda *_: None))
        with open(os.path.join(mods, "coop-mods.list"), "w", encoding="utf-8") as f:
            f.write("coop-mods 1\ndefault off\non OoT Character Select\n")
        self.assertFalse(build.mod_list_off(mods, "OoT Character Select"))

    def test_charsel_native_wanted(self):
        # Co-op's own Characters tab (charsel_ui.py) unless Character Select is in the mods (on, with models) with a
        # code patch of his: then his files and code are the tab's (kit-paths.ps1 Test-KitCharselNative, the same).
        mods = os.path.join(self.dir, "mods_native")
        pack = os.path.join(mods, "contents", "0400486024DEC000", "coop-puppet")
        os.makedirs(pack)
        self.assertTrue(build.charsel_native_wanted(pack))   # no mods
        cs = os.path.join(mods, "OoT Character Select")
        os.makedirs(os.path.join(cs, "romfs", "Model"))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 1, "PreActorRenderInfoHeapSize": 1} for v in build.VARIANTS},
               "characters": [{"number": 7, "name": "Made Up", "file": 5}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        with open(os.path.join(cs, "romfs", "Model", "Player_Child_C005.Player_Child.bfres.zs"), "wb") as f:
            f.write(b"made up")
        self.assertTrue(build.charsel_native_wanted(pack))   # his models, no code of his
        os.makedirs(os.path.join(cs, "exefs"))
        with open(os.path.join(cs, "exefs", "E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"), "wb") as f:
            f.write(b"IPS32EEOF")
        self.assertFalse(build.charsel_native_wanted(pack))  # his code: his tab
        os.remove(os.path.join(cs, "romfs", "Model", "Player_Child_C005.Player_Child.bfres.zs"))
        self.assertIsNone(build.find_characters(pack, log=lambda *_: None))
        self.assertFalse(build.charsel_native_wanted(pack))  # his default part alone (no NPC models), his code: his tab
        with open(os.path.join(mods, "coop-mods.list"), "w", encoding="utf-8") as f:
            f.write("coop-mods 1\noff OoT Character Select\n")
        self.assertTrue(build.charsel_native_wanted(pack))   # switched off: ours

    def test_character_select_nested(self):
        # Rows 2095-2097: his release zip extracted into mods puts the mod at <zip folder>/mods/OoT Character Select. The
        # game and the merge tool find it there (merge_tables.find_mods); the pack tool must too, or it keeps co-op's own
        # Characters tab beside his and both add his saved values. Each folder is found once in the contents layout.
        mods = os.path.join(self.dir, "mods_nested")
        pack = os.path.join(mods, "contents", "0400486024DEC000", "coop-puppet")
        os.makedirs(os.path.join(pack, "romfs"))
        cs = os.path.join(mods, "OoT-Character-Select-v0.2.0", "mods", "OoT Character Select")
        os.makedirs(os.path.join(cs, "romfs", "Model"))
        os.makedirs(os.path.join(cs, "exefs"))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 1, "PreActorRenderInfoHeapSize": 1} for v in build.VARIANTS},
               "characters": [{"number": 7, "name": "Made Up", "file": 5}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        with open(os.path.join(cs, "romfs", "Model", "Player_Child_C005.Player_Child.bfres.zs"), "wb") as f:
            f.write(b"made up")
        self.assertTrue(build.charsel_native_wanted(pack))   # his models, no code of his
        name = "OoT-Character-Select-v0.2.0/mods/OoT Character Select"
        self.assertEqual([n for _r, n, _d in build.character_select_mods(pack)], [name])
        found = build.find_characters(pack, log=lambda *_: None)
        self.assertEqual((found["mod"], found["dir"]), (name, os.path.join(mods, name)))
        with open(os.path.join(cs, "exefs", "E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"), "wb") as f:
            f.write(b"IPS32EEOF")
        self.assertFalse(build.charsel_native_wanted(pack))  # his code one folder deep: his tab
        # (a copy under the pack's own title folder is found once, from there; one in a '_' folder never)
        inner = os.path.join(mods, "contents", "0400486024DEC000", "zip", "mods", "CS")
        os.makedirs(os.path.join(inner, "romfs"))
        with open(os.path.join(inner, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        hidden = os.path.join(mods, "_old", "mods", "CS")
        os.makedirs(os.path.join(hidden, "exefs"))
        with open(os.path.join(hidden, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        self.assertEqual([(r, n) for r, n, _d in build.character_select_mods(pack)],
                         [(os.path.dirname(pack), "zip/mods/CS"), (mods, name)])
        # Switched off in the Mods tab by its own nested name: left out, co-op's tab again.
        with open(os.path.join(mods, "coop-mods.list"), "w", encoding="utf-8") as f:
            f.write("coop-mods 1\noff " + name + "\noff contents/0400486024DEC000/zip/mods/CS\n")
        self.assertEqual(list(build.character_select_mods(pack)), [])
        self.assertTrue(build.charsel_native_wanted(pack))

    def test_charsel_native_wanted_v4_profile(self):
        # Row 530 round 2: on Longshot 4 (<profile>/mods/coop-puppet, one root) Character Select with his code switched
        # off in profile.json wants co-op's own tab, as find_characters leaves him out and the kit's
        # Test-KitCharselNative (Get-KitCharacterSelectSeen -Folder, Test-KitModListOff) says: one off test
        # (build.py mod_switched_off), so the pack's "charsel_native_wanted" and the kit agree (no remake every start).
        prof = os.path.join(self.dir, "v4native")
        cs = os.path.join(prof, "mods", "OoT CS")
        os.makedirs(os.path.join(cs, "exefs"))
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump({"format": 1, "mod": "OoT Character Select", "characters": [{"number": 0}]}, f)
        with open(os.path.join(cs, "exefs", "E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"), "wb") as f:
            f.write(b"IPS32EEOF")
        pack = os.path.join(prof, "mods", "coop-puppet")
        os.makedirs(pack)
        self.assertFalse(build.charsel_native_wanted(pack))   # no profile.json: on, his code: his tab
        def profile(on):
            with open(os.path.join(prof, "profile.json"), "w", encoding="utf-8") as f:
                json.dump({"v": 1, "mods": [{"id": "local/OoT CS", "path": "mods/OoT CS", "on": on}]}, f)
        profile(False)
        self.assertTrue(build.charsel_native_wanted(pack))    # switched off in profile.json: ours
        self.assertTrue(build.charsel_native_wanted(os.path.join(prof, "mods", "_coop-puppet.new")))  # its make folder too
        profile(True)
        self.assertFalse(build.charsel_native_wanted(pack))   # on again: his
        # The same off test for both: a mod switched off is left out of find_characters and of the tab's decision.
        roots = build.mod_roots(pack)
        self.assertEqual(roots, [os.path.join(prof, "mods")])
        profile(False)
        self.assertTrue(build.mod_switched_off(roots, roots[0], "OoT CS"))
        self.assertEqual(list(build.character_select_mods(pack)), [])

    def test_build_cloth(self):
        # Row 313: every puppet has a Physics of its own with Link's cloth only, sized in the table; a character of the
        # Character Select mod names its own cloth file when the mod has one (Player_<Age>_C<two letters>), else Link's.
        from puppet_pack import zs
        mods = os.path.join(self.dir, "mods_cloth")
        cs = os.path.join(mods, "OoT Character Select")
        os.makedirs(os.path.join(cs, "romfs", "Model"))
        os.makedirs(os.path.join(cs, "romfs", "Phive", "Cloth"))
        for v in build.VARIANTS:
            with open(os.path.join(cs, "romfs", "Model", f"Player_{v}_C005.Player_{v}.bfres.zs"), "wb") as f:
                f.write(b"made up")
        with open(os.path.join(cs, "romfs", "Phive", "Cloth", "Player_Adult_CAF.Nin_Ounce_NVN2.bphcl"), "wb") as f:
            f.write(b"made up")
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 0x7000000, "PreActorRenderInfoHeapSize": 0x60000}
                               for v in build.VARIANTS},
               "characters": [{"number": 0, "name": "Link"}, {"number": 7, "name": "Made Up", "file": 5}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        mod = os.path.join(mods, "pack")
        m = build.build(self.romfs, mod, log=lambda *_: None, look_copies=0,
                        characters=build.find_characters(mod, log=lambda *_: None))
        self.assertTrue(m["cloth"])
        d = zs.Dicts.from_romfs(self.romfs)
        rs = [n for n in os.listdir(os.path.join(mod, "romfs", "System", "Resource")) if n.endswith(".rsizetable.zs")]
        table = rstb.Rstb.loads(d.decompress(build.read(os.path.join(mod, "romfs", "System", "Resource", rs[0]))))
        actors = {a["actor"]: a for a in m["actors"]}
        want = {"CoopPuppet_Adult_C005": "Work/Phive/Cloth/Player_Adult_CAF.phcl",   # the mod's own file
                "CoopPuppet_Child_C005": None, "CoopPuppet_Child": None}             # no file / not a character
        for actor, path in want.items():
            made = actors[actor]
            self.assertEqual(made["cloth"]["path"], path)
            phys, cset = build.cloth_paths(actor)
            self.assertEqual(sorted(made["cloth"]["files"]), sorted((phys, cset)))
            for f, size in made["cloth"]["files"].items():
                self.assertEqual(table.get(f), size)
            files = sarc.read(d.decompress(build.read(os.path.join(mod, "romfs", made["pack"]))))
            self.assertEqual(byml.loads(files[build.actor_param_path(actor)])["Components"]["PhysicsRef"], "?" + phys)
            own = byml.loads(files[cset])
            self.assertEqual(sorted(own), sorted(build.CLOTH_KEYS))
            self.assertEqual(own["ClothList"], [{"Name": "Default", "Path": path or "Work/Phive/Cloth/Player_Child.phcl"}])
            self.assertIn("Phive/ClothReaction/Linl_Hat.phive__ClothReaction.bgyml", files)   # what the cloth names
        # Row 317 (review-rows-c130-13): with --puppet-body the character's own cloth goes into the body's ControllerSet
        # (add_body), so its size-table entry is sized from that file (puppet_body with cloth_path), never Link's.
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        zc = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", zc.compress(sarc.write(with_body(fake_player_pack(v)))))
        bmod = os.path.join(mods, "pack_body")
        seen = []
        real = build.puppet_body

        def spy(members, comps, actor, sensors=False, cloth_path=None):
            seen.append((actor, cloth_path))
            return real(members, comps, actor, sensors, cloth_path)
        with mock.patch.object(build, "puppet_body", spy):
            bm = build.build(self.romfs, bmod, log=lambda *_: None, look_copies=0, body=True,
                             characters=build.find_characters(bmod, log=lambda *_: None))
        # Every body made or sized for the character names its own cloth (the sizing call too, not only add_body).
        c005 = [c for a, c in seen if a == "CoopPuppet_Adult_C005"]
        self.assertTrue(c005)
        self.assertEqual(set(c005), {"Work/Phive/Cloth/Player_Adult_CAF.phcl"})
        brs = [n for n in os.listdir(os.path.join(bmod, "romfs", "System", "Resource")) if n.endswith(".rsizetable.zs")]
        btable = rstb.Rstb.loads(d.decompress(build.read(os.path.join(bmod, "romfs", "System", "Resource", brs[0]))))
        bmade = {a["actor"]: a for a in bm["actors"]}["CoopPuppet_Adult_C005"]
        bfiles = sarc.read(d.decompress(build.read(os.path.join(bmod, "romfs", bmade["pack"]))))
        cset = [f for f in bmade["body"] if "ControllerSetParam" in f]
        self.assertTrue(cset, bmade["body"])
        for f in cset:
            self.assertEqual(byml.loads(bfiles[f])["ClothList"],
                             [{"Name": "Default", "Path": "Work/Phive/Cloth/Player_Adult_CAF.phcl"}])
            self.assertGreaterEqual(btable.get(f), len(bfiles[f]))
            self.assertEqual(btable.get(f), bmade["body"][f])
        # --no-cloth: the pack before row 313 (no Physics of its own, nothing in the manifest).
        m = build.build(self.romfs, os.path.join(mods, "pack2"), log=lambda *_: None, look_copies=0, cloth=False)
        self.assertFalse(m["cloth"])
        self.assertNotIn("cloth", m["actors"][0])

    def test_build_characters(self):
        # A Character Select mod beside the pack (made-up data): a puppet per character and age it has a
        # model file for, the plain puppet with that model project and the list's heap sizes.
        mods = os.path.join(self.dir, "mods_cs")
        cs = os.path.join(mods, "OoT Character Select")
        os.makedirs(os.path.join(cs, "romfs", "Model"))
        with open(os.path.join(cs, "romfs", "Model", "Player_Adult_C005.Player_Adult.bfres.zs"), "wb") as f:
            f.write(b"made up")
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 0x7000000, "PreActorRenderInfoHeapSize": 0x60000}
                               for v in build.VARIANTS},
               "characters": [{"number": 0, "name": "Link"}, {"number": 7, "name": "Made Up", "file": 5},
                              {"number": 8, "name": "No File", "file": 6}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        mod = os.path.join(mods, "pack")
        found = build.find_characters(mod, log=lambda *_: None)
        self.assertEqual(found["files"], {5: ["Adult"]})
        self.assertEqual(found["numbers"], {5: 7})
        self.assertIsNone(found["colours"])
        # G4 (g4-charsel-step2): build() hands native_copy the characters' real Players (made there: test_native_copy),
        # per age the character has a model for, with its puppet's project, clips, cloth and heaps.
        asked = {}
        real_add = build.native_copy.add_native_copies

        def add(*a, **k):
            asked.update(k)
            return real_add(*a, **k)
        build.native_copy.add_native_copies = add
        try:
            m = build.build(self.romfs, mod, log=lambda *_: None, tunics=["red"], look_copies=0, characters=found)
        finally:
            build.native_copy.add_native_copies = real_add
        actors = {a["actor"]: a for a in m["actors"]}
        self.assertEqual(asked["projects"], {"Adult": "CoopLink_Adult", "Child": "CoopLink_Child"})
        self.assertEqual(list(asked["characters"]), ["Adult"])   # no Child model file
        (c,) = asked["characters"]["Adult"]
        self.assertEqual((c["file"], c["project"]), (5, "Player_Adult_C005"))
        self.assertEqual(c["heaps"], {"InstanceHeapSize": 0x7000000, "PreActorRenderInfoHeapSize": 0x60000})
        self.assertIsNone(c["cloth_path"])   # (the mod has no cloth file for it: Link's cloth)
        self.assertIsInstance(c["params"], dict)
        self.assertEqual(actors["CoopPuppet_Adult_C005"]["character"], 5)
        self.assertEqual(actors["CoopPuppet_Adult_C005"]["model"], "Player_Adult_C005")
        self.assertIsNone(actors["CoopPuppet_Adult_C005"]["tunic"])
        self.assertGreaterEqual(actors["CoopPuppet_Adult_C005"]["instance_heap"], 0x7000000)
        self.assertNotIn("CoopPuppet_Child_C005", actors)   # no model file for that age
        self.assertNotIn("CoopPuppet_Adult_C006", actors)   # listed, no file
        self.assertIsNone(actors["CoopPuppet_Adult"]["character"])
        self.assertIsNone(actors["CoopPuppet_Adult_Red"]["character"])
        self.assertEqual(m["characters"]["numbers"], {"5": 7})
        # The puppet is the game's player pack under its own name: nothing of the mod's is copied.
        self.assertFalse(os.path.exists(os.path.join(mod, "romfs", "Model", "Player_Adult_C005.Player_Adult.bfres.zs")))
        # The mod's colour routine for a puppet goes into the manifest as the list names it; one that does not read
        # leaves the characters out (said in the log).
        doc["puppet_colours"] = {"offset": 0x2E1A000, "head": "FD7BBFA9" * 4, "bits": 4}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        found = build.find_characters(mod, log=lambda *_: None)
        self.assertEqual(found["colours"], {"offset": 0x2E1A000, "head": "fd7bbfa9" * 4})
        m = build.build(self.romfs, os.path.join(mods, "pack3"), log=lambda *_: None, look_copies=0, characters=found)
        self.assertEqual(m["characters"]["colours"], {"offset": 0x2E1A000, "head": "fd7bbfa9" * 4})
        doc["puppet_colours"]["head"] = "xyz"
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        self.assertIsNone(build.find_characters(mod, log=lambda *_: None))
        del doc["puppet_colours"]
        # Nothing of the mod's tables without copies of them in its romfs: the game's rows, its Player rows raised.
        d = zs.Dicts.from_romfs(self.romfs)
        out_ai = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(mod, "romfs", "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(build._num(out_ai["Player_Adult"]["InstanceHeapSize"]), 0x7000000)
        self.assertEqual(build._num(out_ai["Player_Child"]["PreActorRenderInfoHeapSize"]), 0x60000)
        self.assertEqual(out_ai["Player_Adult"]["FmdbName"], "Player_Adult")   # the rest of the row as the game's
        self.assertEqual(out_ai["Animal"], {"__RowId": "Animal", "CalcRadius": 1.0})
        # R1 (g4-charsel-native): the mod's hook gives the project Player_<Age> the VIEWER's pick, so the other players'
        # plain Links name the game's model under a project of their own (a byte copy), the colour puppets keep theirs.
        for v in build.VARIANTS:
            self.assertEqual(actors[f"CoopPuppet_{v}"]["model"], f"CoopLink_{v}")
            self.assertEqual(out_ai[f"CoopPuppet_{v}"]["ModelProjectName"], f"CoopLink_{v}")
            self.assertNotEqual(out_ai[f"Player_{v}"].get("ModelProjectName"), f"CoopLink_{v}")   # your own Link: the mod's
            game_model = build.read(os.path.join(self.romfs, "Model", f"Player_{v}.Player_{v}.bfres.zs"))
            self.assertEqual(build.read(os.path.join(mod, "romfs", "Model", f"CoopLink_{v}.Player_{v}.bfres.zs")),
                             game_model)
        self.assertEqual(actors["CoopPuppet_Adult_Red"]["model"], "CoopTunic_Adult_Red")
        # Another mod's list, or another format, is not ours.
        doc["mod"] = "Something Else"
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        self.assertIsNone(build.find_characters(mod, log=lambda *_: None))
        m = build.build(self.romfs, os.path.join(mods, "pack2"), log=lambda *_: None, look_copies=0)
        self.assertIsNone(m["characters"])
        # Without the mod: the pack as before (the plain puppets name the player's project, no Link copy).
        self.assertIsNone({a["actor"]: a for a in m["actors"]}["CoopPuppet_Adult"]["model"])
        self.assertFalse(os.path.exists(os.path.join(mods, "pack2", "romfs", "Model", "CoopLink_Adult.Player_Adult.bfres.zs")))

    def test_build_characters_keeps_the_mods_tables(self):
        # Review of #299 (2, 3): the pack's ActorInfo, GameActorInfo and size table replace the mod's own copies, so
        # the mod's rows and entries go into the pack's (solo too: the player's own Link keeps the mod's heaps).
        plain = zstandard.ZstdCompressor()
        mods = os.path.join(self.dir, "mods_cs2")
        cs = os.path.join(mods, "OoT Character Select")
        romfs = os.path.join(cs, "romfs")
        os.makedirs(os.path.join(romfs, "Model"))
        os.makedirs(os.path.join(romfs, "RSDB"))
        os.makedirs(os.path.join(romfs, "System", "Resource"))
        for name, data in (("Player_Adult_C005.Player_Adult.bfres", b"x" * 300),
                           ("Player_Child_C009.Player_Child.bfres", b"y" * 5000)):
            with open(os.path.join(romfs, "Model", name + ".zs"), "wb") as f:
                f.write(plain.compress(data))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {"Adult": {"InstanceHeapSize": 0x1000000, "PreActorRenderInfoHeapSize": 0x60000},
                               "Child": {"InstanceHeapSize": 0x100, "PreActorRenderInfoHeapSize": 0x60000}},
               "characters": [{"number": 7, "file": 5}, {"number": 20, "file": 9}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        d = zs.Dicts.from_romfs(self.romfs)
        ai = byml.loads(d.decompress(build.read(os.path.join(self.romfs, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))
        mod_ai = [dict(r) for r in ai]
        for r in mod_ai:
            if r["__RowId"] == "Player_Adult":
                r["InstanceHeapSize"] = 0x2000000      # larger than characters.json's: kept
            if r["__RowId"] == "Player_Base":
                r["InstanceHeapSize"] = 7000000        # any row the mod changed
        mod_ai.append({"__RowId": "Cs_MadeUp", "InstanceHeapSize": 5})   # a row the mod adds
        with open(os.path.join(romfs, "RSDB", "ActorInfo.Product.999.rstbl.byml.zs"), "wb") as f:
            f.write(plain.compress(byml.dumps(mod_ai)))
        t = rstb.Rstb()
        t.set("Model/Player_Adult_C005.Player_Adult.bfres", 123456)   # the mod's own entry for its model
        t.set("Layout/MadeUp.bflyt", 999)                             # and for any file of its own
        t.set("Actor/Player_Base.engine__actor__ActorParam.bgyml", 5)  # smaller than the game's: the game's stays
        with open(os.path.join(romfs, "System", "Resource", "ResourceSizeTable.Product.999.Test.rsizetable.zs"), "wb") as f:
            f.write(plain.compress(t.dumps()))
        mod = os.path.join(mods, "pack")
        found = build.find_characters(mod, log=lambda *_: None)
        self.assertEqual(found["numbers"], {5: 7, 9: 20})
        said = []
        m = build.build(self.romfs, mod, log=said.append, look_copies=0, characters=found)
        self.assertEqual(m["characters"]["numbers"], {"5": 7, "9": 20})
        self.assertIn("CoopPuppet_Child_C009", {a["actor"] for a in m["actors"]})
        out_ai = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(mod, "romfs", "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(build._num(out_ai["Player_Adult"]["InstanceHeapSize"]), 0x2000000)
        self.assertEqual(build._num(out_ai["Player_Child"]["InstanceHeapSize"]), 5692448)   # the game's was larger
        self.assertEqual(build._num(out_ai["Player_Child"]["PreActorRenderInfoHeapSize"]), 0x60000)
        self.assertEqual(build._num(out_ai["Player_Base"]["InstanceHeapSize"]), 7000000)
        self.assertEqual(out_ai["Cs_MadeUp"], {"__RowId": "Cs_MadeUp", "InstanceHeapSize": 5})
        self.assertIn("CoopPuppet_Adult_C005", out_ai)                 # the pack's own rows too
        self.assertIn("CoopPuppet_Adult", out_ai)
        table = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            mod, "romfs", "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertEqual(table.get("Model/Player_Adult_C005.Player_Adult.bfres"), 123456)
        self.assertEqual(table.get("Model/Player_Child_C009.Player_Child.bfres"), 5024 + build.PACK_SIZE_MARGIN)
        self.assertEqual(table.get("Layout/MadeUp.bflyt"), 999)
        self.assertEqual(table.get("Actor/Player_Base.engine__actor__ActorParam.bgyml"), 13336)
        self.assertTrue(any("size-table entries from OoT Character Select" in line for line in said), said)
        # A size table for another game version: only the model files are sized (from the files).
        os.rename(os.path.join(romfs, "System", "Resource", "ResourceSizeTable.Product.999.Test.rsizetable.zs"),
                  os.path.join(romfs, "System", "Resource", "ResourceSizeTable.Product.998.Test.rsizetable.zs"))
        mod2 = os.path.join(mods, "pack2")
        build.build(self.romfs, mod2, log=lambda *_: None, look_copies=0, characters=build.find_characters(mod2))
        table = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            mod2, "romfs", "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertEqual(table.get("Model/Player_Adult_C005.Player_Adult.bfres"), 320 + build.PACK_SIZE_MARGIN)
        self.assertIsNone(table.get("Layout/MadeUp.bflyt"))
        # Without the mod (--no-characters, or none installed): the game's Player rows, as before.
        mod3 = os.path.join(self.dir, "plain_pack")
        build.build(self.romfs, mod3, log=lambda *_: None, look_copies=0)
        out_ai = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(mod3, "romfs", "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(build._num(out_ai["Player_Adult"]["InstanceHeapSize"]), 10245064)
        self.assertNotIn("PreActorRenderInfoHeapSize", out_ai["Player_Child"])
        self.assertNotIn("Cs_MadeUp", out_ai)

    def test_character_puppets_take_the_mods_retargeted_clips(self):
        # The cow's legs (2026-11-23): the mod gives the player's AnimationParam IsRetarget in its own Player packs
        # (a character's legs keep their own lengths only with retargeted clips). A character's puppet is built from
        # the player's pack, so it takes the mod's AnimationParam; the Link puppets keep the game's.
        plain = zstandard.ZstdCompressor()
        mods = os.path.join(self.dir, "mods_cs3")
        cs = os.path.join(mods, "OoT Character Select")
        romfs = os.path.join(cs, "romfs")
        os.makedirs(os.path.join(romfs, "Model"))
        os.makedirs(os.path.join(romfs, "Pack", "Actor"))
        with open(os.path.join(romfs, "Model", "Player_Adult_C005.Player_Adult.bfres.zs"), "wb") as f:
            f.write(plain.compress(b"x" * 300))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 0x100, "PreActorRenderInfoHeapSize": 0x100}
                               for v in ("Adult", "Child")},
               "characters": [{"number": 7, "file": 5}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        anim = "Component/AnimationParam/P.engine__component__AnimationParam.bgyml"
        game = fake_player_pack("Adult")
        theirs = dict(game)
        theirs[anim] = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player", "IsRetarget": True}] * 4})
        theirs["Component/ModelInfo/P.engine__component__ModelInfo.bgyml"] = byml.dumps({"FmdbName": "Mod"})
        with open(os.path.join(romfs, "Pack", "Actor", "Player_Adult.pack.zs"), "wb") as f:
            f.write(plain.compress(sarc.write(theirs)))
        # The game's size table has an entry for the player's AnimationParam: it grows by the mod's growth.
        d = zs.Dicts.from_romfs(self.romfs)
        rs = "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(self.romfs, rs))))
        t.set(anim, 5344)
        self.write(rs, plain.compress(t.dumps()))
        mod = os.path.join(mods, "pack")
        said = []
        build.build(self.romfs, mod, log=said.append, look_copies=0, characters=build.find_characters(mod))

        def member(actor, path):
            raw = build.read(os.path.join(mod, "romfs", "Pack", "Actor", f"{actor}.pack.zs"))
            return sarc.read(d.decompress(raw)).get(path)
        self.assertEqual(member("CoopPuppet_Adult_C005", anim), theirs[anim])
        self.assertEqual(member("CoopPuppet_Adult", anim), game[anim])          # a Link puppet: the game's
        # Only the AnimationParam is the mod's: its other changes to the pack are not taken.
        info = "Component/ModelInfo/P.engine__component__ModelInfo.bgyml"
        self.assertIn(member("CoopPuppet_Adult_C005", info), (None, game[info]))
        out = rstb.Rstb.loads(d.decompress(build.read(os.path.join(mod, "romfs", rs))))
        self.assertEqual(out.get(anim), build.character_param_entry(5344, game[anim], theirs[anim]))
        self.assertGreater(out.get(anim), 5344)
        self.assertTrue(any("Player_Adult puppets take OoT Character Select's" in line for line in said), said)

        def manifest_anims():   # (row 285's bridge test reads this from the lane's pack)
            with open(os.path.join(mod, "coop_puppet.json"), encoding="utf-8") as f:
                return json.load(f)["characters"]["animation_params"]
        self.assertEqual(manifest_anims(), {"Adult": [anim]})
        # A mod without its own Player pack: the game's, as before.
        os.remove(os.path.join(romfs, "Pack", "Actor", "Player_Adult.pack.zs"))
        mod = os.path.join(mods, "pack2")
        build.build(self.romfs, mod, log=lambda *_: None, look_copies=0, characters=build.find_characters(mod))
        self.assertEqual(member("CoopPuppet_Adult_C005", anim), game[anim])
        self.assertEqual(manifest_anims(), {})

    def test_character_own_sets(self):
        # A character with clips of its own (the cow, 2026-11-23): the mod's AnimationParam names Player_<age>_<set>C_
        # Animation, which the mod's code turns into the PLAYER's pick. A puppet names its character's file itself.
        p = "Component/AnimationParam/A.bgyml"
        doc = {"AnimationResources": [{"ModelProjectName": n, "IsRetarget": True} for n in
                                      ("Player_Adult_02_Animation", "Player_Adult_04C_Animation",
                                       "Player_Adult_01C_Animation")]}
        data = byml.dumps(doc)
        has = {build.own_set_file("Adult", "04", 111)}
        self.assertEqual(build.own_set_file("Adult", "04", 111), "Model/Player_Adult_04_Animation_C111.anim.bfres.zs")

        def names(out):
            return [r["ModelProjectName"] for r in byml.loads(out[p])["AnimationResources"]]
        out = build.character_own_sets({p: data}, 111, has.__contains__)
        self.assertEqual(names(out), ["Player_Adult_02_Animation", "Player_Adult_04_Animation_C111",
                                      "Player_Adult_01_Animation"])     # 01: no file of its own, the game's set
        self.assertTrue(all(r["IsRetarget"] for r in byml.loads(out[p])["AnimationResources"]))
        out = build.character_own_sets({p: data}, 5, has.__contains__)     # a character without own clips
        self.assertEqual(names(out), ["Player_Adult_02_Animation", "Player_Adult_04_Animation",
                                      "Player_Adult_01_Animation"])
        # Nothing to rename (a mod without own clips): the same bytes, as before.
        plain = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player", "IsRetarget": True}]})
        self.assertIs(build.character_own_sets({p: plain}, 111, has.__contains__)[p], plain)
        self.assertEqual(build.character_own_sets({}, 111, has.__contains__), {})
        # Only the whole name: a longer or other name is left alone.
        odd = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player_Adult_04C_Animation_X"},
                                                 {"ModelProjectName": "Player_Kid_04C_Animation"}]})
        self.assertIs(build.character_own_sets({p: odd}, 111, has.__contains__)[p], odd)

    def test_character_puppets_name_their_own_clip_files(self):
        # Build: the cow (file 111) has its own set 04, file 5 has none; each puppet names its own file or the game's
        # set, and the size-table entry covers the longest param of them.
        plain = zstandard.ZstdCompressor()
        mods = os.path.join(self.dir, "mods_cs_own")
        cs = os.path.join(mods, "OoT Character Select")
        romfs = os.path.join(cs, "romfs")
        os.makedirs(os.path.join(romfs, "Model"))
        os.makedirs(os.path.join(romfs, "Pack", "Actor"))
        for f in (5, 111):
            with open(os.path.join(romfs, "Model", f"Player_Adult_C{f:03d}.Player_Adult.bfres.zs"), "wb") as out:
                out.write(plain.compress(b"x" * 300))
        with open(os.path.join(romfs, build.own_set_file("Adult", "04", 111)), "wb") as out:
            out.write(plain.compress(b"y" * 300))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 0x100, "PreActorRenderInfoHeapSize": 0x100}
                               for v in ("Adult", "Child")},
               "characters": [{"number": 7, "file": 5}, {"number": 113, "file": 111}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        anim = "Component/AnimationParam/P.engine__component__AnimationParam.bgyml"
        game = fake_player_pack("Adult")
        theirs = dict(game)
        theirs[anim] = byml.dumps({"AnimationResources": [{"ModelProjectName": n, "IsRetarget": True} for n in
                                                          ("Player_Adult_02_Animation", "Player_Adult_04C_Animation",
                                                           "Player_Adult_01C_Animation")]})
        with open(os.path.join(romfs, "Pack", "Actor", "Player_Adult.pack.zs"), "wb") as f:
            f.write(plain.compress(sarc.write(theirs)))
        d = zs.Dicts.from_romfs(self.romfs)
        rs = "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"
        t = rstb.Rstb.loads(d.decompress(build.read(os.path.join(self.romfs, rs))))
        t.set(anim, 5344)
        self.write(rs, plain.compress(t.dumps()))
        mod = os.path.join(mods, "pack")
        build.build(self.romfs, mod, log=lambda *_: None, look_copies=0, characters=build.find_characters(mod))

        def member(actor, path):
            raw = build.read(os.path.join(mod, "romfs", "Pack", "Actor", f"{actor}.pack.zs"))
            return sarc.read(d.decompress(raw)).get(path)

        def names(data):
            return [r["ModelProjectName"] for r in byml.loads(data)["AnimationResources"]]
        cow = member("CoopPuppet_Adult_C111", anim)
        self.assertEqual(names(cow), ["Player_Adult_02_Animation", "Player_Adult_04_Animation_C111",
                                      "Player_Adult_01_Animation"])
        self.assertEqual(names(member("CoopPuppet_Adult_C005", anim)),
                         ["Player_Adult_02_Animation", "Player_Adult_04_Animation", "Player_Adult_01_Animation"])
        self.assertEqual(member("CoopPuppet_Adult", anim), game[anim])          # a Link puppet: the game's
        out = rstb.Rstb.loads(d.decompress(build.read(os.path.join(mod, "romfs", rs))))
        self.assertEqual(out.get(anim), max(build.character_param_entry(5344, game[anim], theirs[anim]),
                                            build.character_param_entry(5344, game[anim], cow)))

    def test_character_animation_params(self):
        a, b = "Component/AnimationParam/A.bgyml", "Component/AnimationParam/B.bgyml"
        game = {a: b"1", b: b"2", "Component/ModelInfo/M.bgyml": b"3"}
        mod = {a: b"1", b: b"22", "Component/ModelInfo/M.bgyml": b"33", "Component/AnimationParam/New.bgyml": b"4"}
        self.assertEqual(build.character_animation_params(game, mod), {b: b"22"})   # changed AnimationParams only
        self.assertEqual(build.character_animation_params(game, {}), {})
        self.assertEqual(build.character_param_entry(5344, b"x" * 100, b"x" * 180), 5344 + 96)
        self.assertEqual(build.character_param_entry(5344, b"x" * 100, b"x" * 100), 5344)
        self.assertEqual(build.character_param_entry(5344, b"x" * 100, b"x" * 50), 5344)
    def test_build_character_voices(self):
        # The Character Select mod's voice hook gives every Player_<Age> request the VIEWER's pick, so each puppet's
        # row names its own sound list (made-up data): a character with a voice list its Player_<Age>_V<NN>, every
        # other puppet CoopPuppet_<Age>, a copy of the game's Player_<Age> list the pack's BarslistPack adds to the
        # mod's. Without the mod, without voice lists or without sound: the pack as before.
        plain = zstandard.ZstdCompressor()
        rel_list = "Sound/ResourceListPack/BarslistPack.Product.111.byml.zs"
        game = {"BarslistTable": {
            "Player": {"Bars": ["Player.bars"]},
            "Player_Child": {"Bars": ["Player.bars", "Player_Child.bars"], "ChoiceAsset": ["SE_Child.casset.byml"]},
            "Player_Adult": {"Bars": ["Player.bars", "Player_Adult.bars"], "ChoiceAsset": ["SE_Adult.casset.byml"]}}}
        os.makedirs(os.path.dirname(os.path.join(self.romfs, rel_list)), exist_ok=True)
        with open(os.path.join(self.romfs, rel_list), "wb") as f:
            f.write(plain.compress(byml.dumps(game)))
        self.write_link_voices(plain)
        mods = os.path.join(self.dir, "mods_voices")
        cs = os.path.join(mods, "OoT Character Select")
        romfs = os.path.join(cs, "romfs")
        os.makedirs(os.path.join(romfs, "Model"))
        os.makedirs(os.path.dirname(os.path.join(romfs, rel_list)))
        for name in ("Player_Adult_C005.Player_Adult.bfres", "Player_Child_C009.Player_Child.bfres"):
            with open(os.path.join(romfs, "Model", name + ".zs"), "wb") as f:
                f.write(plain.compress(b"made up"))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 0x100, "PreActorRenderInfoHeapSize": 0x100}
                               for v in build.VARIANTS},
               "characters": [{"number": 7, "file": 5}, {"number": 20, "file": 9}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        theirs = json.loads(json.dumps(game))
        theirs["BarslistTable"]["Player_Adult_V07"] = {"Bars": ["PlayerVoice_Adult_X.bars", "Player.bars",
                                                                "Player_Adult.bars"]}
        theirs["BarslistTable"]["Player_Child_V05"] = {"Bars": ["PlayerVoice_Child_Y.bars", "Player.bars"]}
        theirs["BarslistTable"]["Enemy_Made_Up"] = {"Bars": ["Enemy.bars"]}
        mod_file = os.path.join(romfs, rel_list)
        with open(mod_file, "wb") as f:
            f.write(plain.compress(byml.dumps(theirs)))
        d = zs.Dicts.from_romfs(self.romfs)

        def rows(root):
            return {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
                os.path.join(root, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}

        game_rows = rows(self.romfs)
        mod = os.path.join(mods, "pack")
        said = []
        native = {}   # (this made-up romfs has no death table, so no real Player copy: what the copies are asked with)

        def native_copies(*_a, **kw):
            native.update(kw)
            return [{"actor": "CoopNative_Adult", "sound_list": kw["sound_lists"]["Adult"]}] + [
                {"actor": f"CoopNative_{v}_C{c['file']:03d}", "sound_list": c["sound_list"]}
                for v, cs_ in kw["characters"].items() for c in cs_]

        with mock.patch.object(build.native_copy, "add_native_copies", native_copies):
            m = build.build(self.romfs, mod, log=said.append, tunics=["red"], look_copies=0,
                            characters=build.find_characters(mod, log=lambda *_: None))
        out = byml.loads(d.decompress(build.read(os.path.join(mod, "romfs", rel_list))))["BarslistTable"]
        for k, v in theirs["BarslistTable"].items():
            if "_V" not in k:
                self.assertEqual(out[k], v)                               # the mod's other lists kept
        # 7 and 5 are no picker rows here, so no voice is made for them: silent, and no list names the mod's
        # PlayerVoice_* archives (the kit deleted them).
        self.assert_no_missing_voice(out, mod)
        self.assertEqual(out["Player_Adult_V07"]["Bars"], ["CoopVoice_Adult_Silent.bars", "Player.bars",
                                                           "Player_Adult.bars"])
        self.assertEqual(out["Player_Child_V05"]["Bars"][0], "CoopVoice_Child_Silent.bars")
        self.assertTrue(any("no voice for #5, #7" in line and "they are silent" in line for line in said), said)
        self.assertEqual(out["CoopPuppet_Child"], game["BarslistTable"]["Player_Child"])
        self.assertEqual(out["CoopPuppet_Adult"], game["BarslistTable"]["Player_Adult"])
        ai = rows(os.path.join(mod, "romfs"))
        self.assertEqual(ai["CoopPuppet_Adult_C005"]["SLinkUserName"], "Player_Adult_V07")   # its own voice
        self.assertEqual(ai["CoopPuppet_Child_C009"]["SLinkUserName"], "CoopPuppet_Child")   # 20 = V14: none
        self.assertEqual(ai["CoopPuppet_Child"]["SLinkUserName"], "CoopPuppet_Child")
        self.assertEqual(ai["CoopPuppet_Adult_Red"]["SLinkUserName"], "CoopPuppet_Adult")
        for v in build.VARIANTS:   # the player's own Link keeps its list (the hook gives it the pick's voice)
            self.assertEqual(ai[f"Player_{v}"].get("SLinkUserName"), game_rows[f"Player_{v}"].get("SLinkUserName"))
        self.assertEqual(m["sound_lists"]["CoopPuppet_Adult_C005"], "Player_Adult_V07")
        self.assertEqual(m["sound_lists"]["CoopPuppet_Child_Red"], "CoopPuppet_Child")
        self.assertEqual(set(m["sound_lists"]), {a["actor"] for a in m["actors"]} | set(m["native_copies"]))
        # fix-puppet-voices-0152: the real Player copies too (each names its puppet's list, never the player's own name).
        self.assertEqual(native["sound_lists"], {"Child": "CoopPuppet_Child", "Adult": "CoopPuppet_Adult"})
        self.assertEqual({a: m["sound_lists"][a] for a in m["native_copies"]},
                         {"CoopNative_Adult": "CoopPuppet_Adult", "CoopNative_Adult_C005": "Player_Adult_V07",
                          "CoopNative_Child_C009": "CoopPuppet_Child"})
        with open(mod_file, "rb") as f:
            sha = hashlib.sha256(f.read()).hexdigest()
        # (row 489: voices_made says whether the voice step made them; without numpy it did not, by design;
        # row 490: no --voice-cache -> voice_cache "off")
        self.assertEqual(m["characters"]["barslist"], {"file": rel_list, "sha256": sha, "voices": True,
                                                       "voices_made": voices.np is not None,
                                                       **({} if voices.np is not None else
                                                          {"voices_why": "numpy is not installed",
                                                           "voices_no_numpy": True}),
                                                       "voice_cache": "off"})
        table = rstb.Rstb.loads(d.decompress(build.read(os.path.join(
            mod, "romfs", "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"))))
        self.assertGreaterEqual(table.get(rel_list[:-3]), len(byml.dumps({"BarslistTable": out})))
        self.assertTrue(any("2 voice lists" in line for line in said), said)

        # The --sound-user test switch still names one list for all, and the BarslistPack stays the mod's own.
        pack = os.path.join(mods, "pack_user")
        user = next(r["SLinkUserName"] for r in game_rows.values() if r.get("SLinkUserName"))
        m = build.build(self.romfs, pack, log=lambda *_: None, look_copies=0, sound_user=user,
                        characters=build.find_characters(pack, log=lambda *_: None))
        self.assertNotIn("sound_lists", m)
        self.assertEqual(rows(os.path.join(pack, "romfs"))["CoopPuppet_Adult_C005"]["SLinkUserName"], user)
        self.assertFalse(os.path.exists(os.path.join(pack, "romfs", rel_list)))

        # Every case below: no BarslistPack in the pack, every puppet with the player's sound list, as before.
        def as_before(pack, m):
            self.assertFalse(os.path.exists(os.path.join(pack, "romfs", rel_list)))
            self.assertNotIn("sound_lists", m)
            for actor, row in rows(os.path.join(pack, "romfs")).items():
                for v in build.VARIANTS:
                    if actor.startswith((f"CoopPuppet_{v}", f"CoopNative_{v}")):
                        self.assertEqual(row.get("SLinkUserName"), game_rows[f"Player_{v}"].get("SLinkUserName"),
                                         actor)

        # The mod's lists without a voice: recorded (the kit sees a change of the file), nothing else.
        del theirs["BarslistTable"]["Player_Adult_V07"], theirs["BarslistTable"]["Player_Child_V05"]
        with open(mod_file, "wb") as f:
            f.write(plain.compress(byml.dumps(theirs)))
        pack = os.path.join(mods, "pack_novoice")
        m = build.build(self.romfs, pack, log=lambda *_: None, look_copies=0,
                        characters=build.find_characters(pack, log=lambda *_: None))
        as_before(pack, m)
        self.assertFalse(m["characters"]["barslist"]["voices"])
        # No BarslistPack in the mod.
        os.remove(mod_file)
        pack = os.path.join(mods, "pack_nolist")
        m = build.build(self.romfs, pack, log=lambda *_: None, look_copies=0,
                        characters=build.find_characters(pack, log=lambda *_: None))
        as_before(pack, m)
        self.assertNotIn("barslist", m["characters"])
        # One that does not read: said, as before.
        with open(mod_file, "wb") as f:
            f.write(b"not a list")
        pack, said = os.path.join(mods, "pack_bad"), []
        m = build.build(self.romfs, pack, log=said.append, look_copies=0,
                        characters=build.find_characters(pack, log=lambda *_: None))
        as_before(pack, m)
        self.assertTrue(any("could not be read" in line and "sound list" in line for line in said), said)
        # No mod at all, and a pack without sound.
        pack = os.path.join(self.dir, "pack_nomod")
        m = build.build(self.romfs, pack, log=lambda *_: None, look_copies=0)
        as_before(pack, m)
        self.assertIsNone(m["characters"])
        pack = os.path.join(mods, "pack_silent")
        m = build.build(self.romfs, pack, log=lambda *_: None, look_copies=0, sound=False,
                        characters=build.find_characters(pack, log=lambda *_: None))
        self.assertFalse(os.path.exists(os.path.join(pack, "romfs", rel_list)))
        self.assertNotIn("sound_lists", m)

    def write_link_voices(self, plain):
        """Link's voice archive per age in the made-up game: two clips, one streamed, all silent (no numpy)."""
        def amta(name):
            raw = name.encode("latin1") + b"\0"
            d = bytearray((0x34 + len(raw) + 3) & ~3)
            d[0:4] = b"AMTA"
            struct.pack_into("<I", d, 8, len(d))
            struct.pack_into("<I", d, 0x24, 0x10)
            d[0x34:0x34 + len(raw)] = raw
            return bytes(d)

        def bwav_(prefetch, n):
            d = bytearray(0x80)
            struct.pack_into("<4sHH", d, 0, b"BWAV", 0xFEFF, 1)
            struct.pack_into("<HH", d, 0x0C, prefetch, 1)
            struct.pack_into("<HHIII", d, 0x10, 1, 0, 48000, n, n)
            struct.pack_into("<II", d, 0x10 + 0x30, 0x80, 0x80)
            return bytes(d) + bytes((n + 13) // 14 * 8)

        res = os.path.join(self.romfs, "Sound", "Resource")
        os.makedirs(os.path.join(res, "Stream"), exist_ok=True)
        for v in build.VARIANTS:
            rows = [(f"Vo_Pl{v}_Jump_S_01", 0), (f"Vo_Pl{v}_Wait_01", 1), ("SE_Not_A_Voice", 0)]
            assets = [(zlib.crc32(n.encode()), amta(n), bwav_(p, 280)) for n, p in rows]
            with open(os.path.join(res, f"Player_{v}.bars.zs"), "wb") as f:
                f.write(plain.compress(voices.bwav.bars_build(assets)))
            with open(os.path.join(res, "Stream", f"Vo_Pl{v}_Wait_01.bwav"), "wb") as f:
                f.write(bwav_(0, 280))

    def assert_no_missing_voice(self, out, pack):
        """No list names the mod's PlayerVoice_* archives (the kit deletes them); every CoopVoice_* is in the pack."""
        for k, row in out.items():
            for b in row.get("Bars", []):
                self.assertFalse(b.startswith("PlayerVoice_"), (k, b))
                if b.startswith("CoopVoice_"):
                    self.assertTrue(os.path.isfile(os.path.join(pack, "romfs", "Sound", "Resource", b + ".zs")),
                                    (k, b))

    def test_build_character_voices_not_made(self):
        # A character whose voice is not made gets the silent archive, never the mod's deleted PlayerVoice_* nor
        # Link's clips, and the log names it and why: numpy missing, a broken rule, a picker row the table does
        # not know.
        plain = zstandard.ZstdCompressor()
        rel_list = "Sound/ResourceListPack/BarslistPack.Product.111.byml.zs"
        game = {"BarslistTable": {
            "Player": {"Bars": ["Player.bars"]},
            "Player_Child": {"Bars": ["Player.bars", "Player_Child.bars"]},
            "Player_Adult": {"Bars": ["Player.bars", "Player_Adult.bars"]}}}
        os.makedirs(os.path.dirname(os.path.join(self.romfs, rel_list)), exist_ok=True)
        with open(os.path.join(self.romfs, rel_list), "wb") as f:
            f.write(plain.compress(byml.dumps(game)))
        self.write_link_voices(plain)
        d = zs.Dicts.from_romfs(self.romfs)

        def mod_with(name):
            mods = os.path.join(self.dir, "mods_" + name)
            cs = os.path.join(mods, "OoT Character Select")
            romfs = os.path.join(cs, "romfs")
            os.makedirs(os.path.join(romfs, "Model"))
            os.makedirs(os.path.dirname(os.path.join(romfs, rel_list)))
            with open(os.path.join(romfs, "Model", "Player_Adult_C005.Player_Adult.bfres.zs"), "wb") as f:
                f.write(plain.compress(b"made up"))
            doc = {"format": 1, "mod": "OoT Character Select",
                   "actor_heaps": {v: {"InstanceHeapSize": 0x100, "PreActorRenderInfoHeapSize": 0x100}
                                   for v in build.VARIANTS},
                   "characters": [{"number": 0, "picker": True, "name": "Link"},
                                  {"number": 7, "file": 5, "picker": True, "name": name}]}
            with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
                json.dump(doc, f)
            theirs = json.loads(json.dumps(game))
            theirs["BarslistTable"]["Player_Adult_V07"] = {"Bars": [f"PlayerVoice_Adult_{name}.bars", "Player.bars",
                                                                    "Player_Adult.bars"]}
            theirs["BarslistTable"]["Player_Adult_V00"] = {"Bars": ["PlayerVoice_Adult_Link.bars", "Player.bars"]}
            with open(os.path.join(romfs, rel_list), "wb") as f:
                f.write(plain.compress(byml.dumps(theirs)))
            return os.path.join(mods, "pack")

        def run(name, why, tag):
            pack, said = mod_with(name), []
            pack = pack + "_" + tag
            m = build.build(self.romfs, pack, log=said.append, look_copies=0,
                            characters=build.find_characters(pack, log=lambda *_: None))
            out = byml.loads(d.decompress(build.read(os.path.join(pack, "romfs", rel_list))))["BarslistTable"]
            self.assert_no_missing_voice(out, pack)
            for v in build.VARIANTS:   # a list for both ages, the silent archive before Link's
                self.assertEqual(out[f"Player_{v}_V07"]["Bars"], [f"CoopVoice_{v}_Silent.bars", "Player.bars",
                                                                  f"Player_{v}.bars"])
            # Link: no list of ours; the mod's own for Link becomes the game's Player_<Age> list (Link's clips).
            self.assertNotIn("Player_Child_V00", out)
            self.assertEqual(out["Player_Adult_V00"], game["BarslistTable"]["Player_Adult"])
            self.assertEqual(m["sound_lists"]["CoopPuppet_Adult_C005"], "Player_Adult_V07")
            line = [x for x in said if "no voice for" in x]
            self.assertEqual(len(line), 1, said)
            self.assertIn(f"no voice for {name} (", line[0])
            self.assertIn(why, line[0])
            self.assertIn("they are silent", line[0])
            self.assertTrue(os.path.isfile(os.path.join(pack, "romfs", "Sound", "Resource", "Stream",
                                                        "V9zPlAdult_Wait_01.bwav")))
            # row 489: coop_puppet.json says the voices were not made and why (the kit's pack hint reads it)
            bars = m["characters"]["barslist"]
            self.assertIs(bars["voices_made"], False)
            self.assertIn(why, bars["voices_why"])
            return m, said

        with mock.patch.object(voices, "np", None):
            m, said = run("Saria", "numpy is not installed", "nonumpy")
        # no numpy is by design (C2-1): the old quiet line, no WARNING, and the pack hint keeps quiet about it
        self.assertIs(m["characters"]["barslist"]["voices_no_numpy"], True)
        self.assertFalse([x for x in said if x.startswith("WARNING:")], said)
        m, said = run("Made_Up_New", "Made_Up_New (#7) is not in voice_table.json", "newrow")
        self.assertIs(m["characters"]["barslist"]["voices_no_numpy"], False)
        # row 489: every kit 0.12.0-0.13.1 shipped without voice_table.json. The pack is still made (silent archive),
        # but the log says it with a WARNING line and the manifest names the file.
        gone = os.path.join(self.dir, "no_such_folder", "voice_table.json")
        # (only voices.build's read fails: the later Link lookup reads the real table, so run()'s Link checks hold)
        with mock.patch.object(voices, "np", voices.np or object()), \
                mock.patch.object(voices, "load_table", side_effect=[
                    FileNotFoundError(2, "No such file or directory", gone), voices.load_table()]):
            m, said = run("Malon", "voice_table.json", "notable")
        warn = [x for x in said if x.startswith("WARNING:")]
        self.assertEqual(len(warn), 1, said)
        self.assertIn("will be silent", warn[0])
        self.assertIn("voice_table.json", warn[0])
        self.assertIs(m["characters"]["barslist"]["voices_no_numpy"], False)
        if voices.np is None:
            self.skipTest("numpy is not installed")
        with mock.patch.object(voices.vm, "check", side_effect=ValueError("Saria: keeps Link's voice")):
            run("Ruto", "keeps Link's voice", "rule")

    def test_build_character_voices_made(self):
        self.build_character_voices_made(from_nup=False)

    def test_build_character_voices_made_from_nup(self):
        # nup-parity-0140: a kit's pack is made from the player's .nup, and a .nup build extracts no sound file;
        # the game's BarslistPack and voice archives were read from the extracted folder, so with Character Select
        # every kit's puppets kept the player's sound list (no character voices). They are read from the .nup now.
        self.build_character_voices_made(from_nup=True)

    def voice_mod(self, name="mods_made"):
        """The romfs with Link's voices and a Character Select mod with Saria (#7) in mods/<name>.
        -> (dictionaries, mods folder, BarslistPack rel)."""
        plain = zstandard.ZstdCompressor()
        rel_list = "Sound/ResourceListPack/BarslistPack.Product.111.byml.zs"
        game = {"BarslistTable": {
            "Player": {"Bars": ["Player.bars"]},
            "Player_Child": {"Bars": ["Player.bars", "Player_Child.bars"]},
            "Player_Adult": {"Bars": ["Player.bars", "Player_Adult.bars"]}}}
        os.makedirs(os.path.dirname(os.path.join(self.romfs, rel_list)), exist_ok=True)
        with open(os.path.join(self.romfs, rel_list), "wb") as f:
            f.write(plain.compress(byml.dumps(game)))
        self.write_link_voices(plain)
        d = zs.Dicts.from_romfs(self.romfs)
        mods = os.path.join(self.dir, name)
        cs = os.path.join(mods, "OoT Character Select")
        romfs = os.path.join(cs, "romfs")
        os.makedirs(os.path.join(romfs, "Model"))
        os.makedirs(os.path.dirname(os.path.join(romfs, rel_list)))
        with open(os.path.join(romfs, "Model", "Player_Adult_C005.Player_Adult.bfres.zs"), "wb") as f:
            f.write(plain.compress(b"made up"))
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 0x100, "PreActorRenderInfoHeapSize": 0x100}
                               for v in build.VARIANTS},
               "characters": [{"number": 0, "picker": True, "name": "Link"},
                              {"number": 7, "file": 5, "picker": True, "name": "Saria"}]}
        with open(os.path.join(cs, build.CHARACTERS_FILE), "w", encoding="utf-8") as f:
            json.dump(doc, f)
        theirs = json.loads(json.dumps(game))
        theirs["BarslistTable"]["Player_Adult_V07"] = {"Bars": ["PlayerVoice_Adult_Saria.bars", "Player.bars",
                                                                "Player_Adult.bars"]}
        with open(os.path.join(romfs, rel_list), "wb") as f:
            f.write(plain.compress(byml.dumps(theirs)))
        return d, mods, rel_list

    def test_build_character_voices_cached(self):
        # Row 490 (reports/design-voice-cache.md): with --voice-cache the voices made once are kept and put back into
        # the next pack byte for byte (voices.build not called, numpy not needed), until a game file they were made
        # from changes. A make whose voices fail keeps nothing.
        d, mods, rel_list = self.voice_mod("mods_cached")
        res, stream = voices.RESOURCE, voices.STREAM
        archive = voices.bwav.bars_build([])
        made = {"files": {f"{res}/CoopVoice_{v}_Custom_Saria.bars": archive for v in build.VARIANTS},
                "lists": {v: {7: f"CoopVoice_{v}_Custom_Saria.bars"} for v in build.VARIANTS}}
        made["files"][f"{stream}/V0aPlAdult_Wait_01.bwav"] = b"made up stream"
        kept = [f"{res}/CoopVoice_{v}_Custom_Saria.bars.zs" for v in build.VARIANTS] + [
            f"{stream}/V0aPlAdult_Wait_01.bwav"]
        sizes = "System/Resource/ResourceSizeTable.Product.999.Test.rsizetable.zs"
        cache = os.path.join(self.dir, "voice-cache")

        def fake_build(files, names, log=print, resume=None):
            # (row 526: with a cache dir every make gets the per-archive resume store, voices.build's own argument)
            self.assertIsInstance(resume, build.voice_cache.Partial)
            self.assertIsNotNone(files.bars(f"{res}/Player_Adult.bars"))   # (read: an input of the set)
            self.assertIsNone(files.stream(f"{stream}/Not_In_The_Game.bwav"))
            return made

        def run(tag, cache_dir=cache):
            pack, said = os.path.join(mods, tag), []
            m = build.build(self.romfs, pack, log=said.append, look_copies=0, voice_cache_dir=cache_dir,
                            characters=build.find_characters(pack, log=lambda *_: None))
            return os.path.join(pack, "romfs"), said, m

        def lists(out):
            return byml.loads(d.decompress(build.read(os.path.join(out, rel_list))))["BarslistTable"]

        def size_table(out):
            return rstb.Rstb.loads(d.decompress(build.read(os.path.join(out, sizes))))

        with mock.patch.object(voices, "build", side_effect=fake_build):
            out1, said, m = run("pack")
        self.assertIn("voices: made now: none kept yet", said)
        self.assertTrue(any(x.startswith("voices: made in ") for x in said), said)
        self.assertTrue(any(x.startswith("voices: kept for the next update (3 files") for x in said), said)
        self.assertEqual(m["characters"]["barslist"]["voice_cache"], "stored")

        with mock.patch.object(voices, "build", side_effect=AssertionError("made again")),                 mock.patch.object(voices, "np", None):
            out2, said, m = run("pack2")
        self.assertTrue(any(x.startswith("voices: kept from before, not made again (3 files; ") for x in said), said)
        self.assertIn("put back 3 voice files", said)
        self.assertFalse([x for x in said if "no voice for" in x], said)
        self.assertEqual(m["characters"]["barslist"]["voice_cache"], "hit")
        self.assertTrue(m["characters"]["barslist"]["voices"])
        for rel in kept:
            self.assertEqual(build.read(os.path.join(out2, rel)), build.read(os.path.join(out1, rel)), rel)
        self.assertEqual(lists(out2), lists(out1))
        for v in build.VARIANTS:
            self.assertEqual(lists(out2)[f"Player_{v}_V07"]["Bars"][0], f"CoopVoice_{v}_Custom_Saria.bars")
            r = f"{res}/CoopVoice_{v}_Custom_Saria.bars"
            self.assertEqual(size_table(out2).get(r), size_table(out1).get(r))
            self.assertIsNotNone(size_table(out2).get(r))

        # A game file the set was made from changes (here: the same archive, packed again): made again.
        p = os.path.join(self.romfs, *f"{res}/Player_Adult.bars.zs".split("/"))
        raw = build.read(p)
        with open(p, "wb") as f:
            f.write(zstandard.ZstdCompressor(level=1, write_content_size=False).compress(d.decompress(raw)))
        self.assertNotEqual(build.read(p), raw)
        with mock.patch.object(voices, "build", side_effect=fake_build) as again:
            _, said, m = run("pack3")
        self.assertEqual(again.call_count, 1)
        self.assertIn(f"voices: made now: the game's sound files changed ({res}/Player_Adult.bars.zs)", said)
        self.assertEqual(m["characters"]["barslist"]["voice_cache"], "stored")

        # No voice made (no numpy): nothing kept, the characters silent as before.
        other = os.path.join(self.dir, "voice-cache-2")
        with mock.patch.object(voices, "np", None):
            _, said, m = run("pack4", other)
        self.assertEqual(m["characters"]["barslist"]["voice_cache"], "failed")
        self.assertFalse(os.path.isdir(other) and [n for n in os.listdir(other) if not n.startswith(".")])
        self.assertTrue(any("no voice for Saria" in x for x in said), said)

    def build_character_voices_made(self, from_nup):
        # The whole pack build with voices made (voices.build stands in with made-up files): every made archive and
        # stream file is written, each list names its own archive first. Regression: build() once imported the
        # voices module over its own local "voices" dict, so every pack whose voices were made stopped with a
        # TypeError while writing them.
        d, mods, rel_list = self.voice_mod()
        res, stream = voices.RESOURCE, voices.STREAM
        archive = voices.bwav.bars_build([])
        made = {"files": {f"{res}/CoopVoice_{v}_Custom_Saria.bars": archive for v in build.VARIANTS},
                "lists": {v: {7: f"CoopVoice_{v}_Custom_Saria.bars"} for v in build.VARIANTS}}
        made["files"][f"{stream}/V0aPlAdult_Wait_01.bwav"] = b"made up stream"
        pack, said = os.path.join(mods, "pack"), []
        with mock.patch.object(voices, "build", return_value=made) as voices_build:
            if not from_nup:
                m = build.build(self.romfs, pack, log=said.append, look_copies=0,
                                characters=build.find_characters(pack, log=lambda *_: None))
            else:
                from puppet_pack import hud
                files = {}
                for base, _d, names in os.walk(self.romfs):
                    for n in names:
                        files[os.path.relpath(os.path.join(base, n), self.romfs).replace("\\", "/")] = (
                            build.read(os.path.join(base, n)), nup.CODEC_RAW)
                game = os.path.join(self.dir, "voices.nup")
                nup.write_nup(game, [(int(dumpcheck.TITLE_ID, 16), 0, nup.KIND_BASE, files)])
                extracted = tempfile.mkdtemp(dir=self.dir)
                with nup.Nup(game) as n:
                    build.extract_nup(n, extracted)
                    self.assertFalse(os.path.exists(os.path.join(extracted, rel_list)))   # (no sound file extracted)
                    reader = hud.NupReader(n)
                    m = build.build(extracted, pack, log=said.append, look_copies=0, game_reader=reader,
                                    game_has=lambda p: build._reader_has(reader, p), game_read=reader.read,
                                    characters=build.find_characters(pack, log=lambda *_: None))
                    # voices.build reads the game's own voices from the .nup
                    self.assertIsNotNone(voices_build.call_args[0][0].bars(f"{voices.RESOURCE}/Player_Adult.bars"))
        out = byml.loads(d.decompress(build.read(os.path.join(pack, "romfs", rel_list))))["BarslistTable"]
        self.assert_no_missing_voice(out, pack)
        for v in build.VARIANTS:
            self.assertEqual(out[f"Player_{v}_V07"]["Bars"], [f"CoopVoice_{v}_Custom_Saria.bars", "Player.bars",
                                                              f"Player_{v}.bars"])
            got = os.path.join(pack, "romfs", res, f"CoopVoice_{v}_Custom_Saria.bars.zs")
            self.assertEqual(d.decompress(build.read(got)), archive)
        with open(os.path.join(pack, "romfs", stream, "V0aPlAdult_Wait_01.bwav"), "rb") as f:
            self.assertEqual(f.read(), b"made up stream")
        self.assertFalse([x for x in said if "no voice for" in x], said)   # nobody silent: all made
        self.assertTrue(any("wrote 3 voice files" in x for x in said), said)
        self.assertEqual(m["sound_lists"]["CoopPuppet_Adult_C005"], "Player_Adult_V07")
        self.assertTrue(m["characters"]["barslist"]["voices"])

    def test_skin_refusals(self):
        cases = [
            (("Mod", self.make_model_mod("with_code", exefs=True)), "exefs"),
            (("Mod", self.make_model_mod("unchanged", change=False)), "does not change the player's model"),
            (("Bad-Id", self.make_model_mod("bad_id")), "skin id"),
            (("Mod", os.path.join(self.dir, "nothing_here")), "no romfs folder"),
        ]
        # A skin that cannot be built is left out with a line; the pack is built without it.
        for i, (sk, words) in enumerate(cases):
            said = []
            m = build.build(self.romfs, os.path.join(self.dir, f"mod_r{i}"), log=said.append,
                            skins=[sk], look_copies=0)
            self.assertEqual(m["skins"], [])
            self.assertTrue(any(f"skin {sk[0]}: left out" in s and words in s for s in said), said)
        good = self.make_model_mod("twice")
        said = []
        m = build.build(self.romfs, os.path.join(self.dir, "mod_r9"), log=said.append,
                        skins=[("Mod", good), ("mod", good)], look_copies=0)
        self.assertEqual([e["id"] for e in m["skins"]], ["Mod"])
        self.assertTrue(any("skin mod: left out" in s for s in said), said)

    def test_broken_skin_costs_only_itself(self):
        # One broken model (here a size table that does not decode) is left out; the good one is built
        # whole, and nothing of the broken one is in the pack.
        good = self.make_model_mod("good")
        bad = self.make_model_mod("bad")
        table = os.path.join(bad, "romfs", "System", "Resource")
        os.makedirs(table, exist_ok=True)
        with open(os.path.join(table, "ResourceSizeTable.Product.999.Test.rsizetable.zs"), "wb") as f:
            f.write(b"not a table")
        mod = os.path.join(self.dir, "mod_broken")
        said = []
        m = build.build(self.romfs, mod, log=said.append, skins=[("Bad", bad), ("Good", good)], look_copies=0)
        self.assertEqual([e["id"] for e in m["skins"]], ["Good"])
        self.assertTrue(any("skin Bad: left out" in s and "size table" in s for s in said), said)
        self.assertFalse(os.path.exists(os.path.join(mod, "romfs", "AS", "CoopSkin_Bad_Adult.root.asb.zs")))
        # --test-skin naming the skin that was left out says so (not "no --skin with that id").
        with self.assertRaisesRegex(build.BuildError, "left out"):
            build.build(self.romfs, os.path.join(self.dir, "mod_broken2"), log=lambda *_: None,
                        skins=[("Bad", bad), ("Good", good)], test_skin="bad", look_copies=0)

    def test_reader_has_is_exact(self):
        # "Does the game have this file": an exact name, never a glob pattern. Through the real readers the
        # build is given (a stand-in reader once hid that the .nup one has no listdir, and every skin was left out).
        from puppet_pack import hud

        class Nup:
            def listdir(self, d):
                if d not in ("Model",):
                    raise KeyError(d)
                return {"A[1].bfres.zs": ("f", 0), "Sub": ("d", 1)}
        root = os.path.join(self.dir, "reader_romfs")
        os.makedirs(os.path.join(root, "Model", "Sub"))
        with open(os.path.join(root, "Model", "A[1].bfres.zs"), "wb") as f:
            f.write(b"x")
        for r in (hud.NupReader(Nup()), hud.DirReader(root)):
            self.assertTrue(build._reader_has(r, "Model/A[1].bfres.zs"), r)
            self.assertFalse(build._reader_has(r, "Model/A*.bfres.zs"), r)
            self.assertFalse(build._reader_has(r, "Model/Sub"), r)
            self.assertFalse(build._reader_has(r, "Nope/A.bfres.zs"), r)

    def test_main_builds_a_skin(self):
        # Review of #276: from the command line every --skin was "left out: AttributeError: 'DirReader'
        # object has no attribute 'listdir'" (the tests called build.build directly). main, as players run it.
        mod_src = self.make_model_mod()
        mod = os.path.join(self.dir, "mod_main_skin")
        self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version",
                                     "--skin", f"Mod={mod_src}"]), 0)
        with open(os.path.join(mod, "coop_puppet.json"), encoding="utf-8") as f:
            manifest = json.load(f)
        self.assertEqual([s["id"] for s in manifest["skins"]], ["Mod"])
        self.assertTrue(os.path.exists(os.path.join(mod, "romfs", "Pack", "Actor", "CoopPuppet_Adult_Skin_Mod.pack.zs")))

    def test_skin_table_and_files(self):
        from puppet_pack import skin
        # The size table named like the game's, else the newest version's.
        game = "System/Resource/ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs"
        older = "System/Resource/ResourceSizeTable.Product.110.Nin_Ounce_NVN2.rsizetable.zs"
        newer = "System/Resource/ResourceSizeTable.Product.120.Nin_Ounce_NVN2.rsizetable.zs"
        self.assertEqual(skin.pick_table([older, game, newer], game), game)
        self.assertEqual(skin.pick_table([older, newer], game), newer)
        self.assertEqual(skin.pick_table([older, newer]), newer)
        self.assertIsNone(skin.pick_table([]))
        # A file the game has is a replacement even when its size table does not list it.
        sk = skin.Skin("S", self.dir, {}, None, ["Model/New.bfres.zs", "Model/Replaced.bfres.zs"])

        class NoTable:
            def get(self, _):
                return None
        have = {"Model/Replaced.bfres.zs"}
        self.assertEqual(skin.new_files(sk, NoTable(), game_has=lambda p: p in have), ["Model/New.bfres.zs"])
        # Symlinks in a mod folder are skipped.
        root = os.path.join(self.dir, "links")
        os.makedirs(os.path.join(root, "Model"))
        with open(os.path.join(root, "Model", "a.bfres.zs"), "wb") as f:
            f.write(b"x")
        try:
            os.symlink(os.path.join(root, "Model", "a.bfres.zs"), os.path.join(root, "Model", "b.bfres.zs"))
        except (OSError, NotImplementedError):
            self.skipTest("this system makes no symlinks")
        self.assertEqual(skin._walk(root), ["Model/a.bfres.zs"])

    def test_two_versions_of_one_mod(self):
        # Outfit variants of one mod name their models the same: identical files are shared, and the skin
        # with a model file of other contents under the same path gets its model project under its own name.
        a = self.make_model_mod("version_a")
        b = self.make_model_mod("version_b")
        m = build.build(self.romfs, os.path.join(self.dir, "mod_v1"), log=lambda *_: None,
                        skins=[("A", a), ("B", b)], look_copies=0)
        self.assertEqual([e["id"] for e in m["skins"]], ["A", "B"])
        self.assertIn("Model/Npc_Mod_Adult.Player_Mod_Adult.bfres.zs", m["skins"][1]["files"])
        with open(os.path.join(b, "romfs", "Model", "Npc_Mod_Adult.Player_Mod_Adult.bfres.zs"), "wb") as f:
            f.write(zstandard.ZstdCompressor().compress(b"FRES another outfit"))
        # Both add a model under the game's own Player_Adult project, of other contents: that project is not
        # renamed (it names the game's own files too); B uses A's copy.
        for mod_dir, body in ((a, b"FRES npc link a"), (b, b"FRES npc link b")):
            with open(os.path.join(mod_dir, "romfs", "Model", "Player_Adult.Npc_Link_Adult.bfres.zs"), "wb") as f:
                f.write(zstandard.ZstdCompressor().compress(body))
        said = []
        m = build.build(self.romfs, os.path.join(self.dir, "mod_v2"), log=said.append,
                        skins=[("A", a), ("B", b)], look_copies=0)
        # Both are built: B's model project gets a name of its own, and every name of it in B's packs follows.
        self.assertEqual([e["id"] for e in m["skins"]], ["A", "B"])
        self.assertEqual(m["skins"][1]["renamed"], {"Npc_Mod_Adult": "Npc_Mod_Adult_B"})
        self.assertEqual(m["skins"][0]["renamed"], {})
        self.assertIn("Model/Npc_Mod_Adult_B.Player_Mod_Adult.bfres.zs", m["skins"][1]["files"])
        self.assertIn("Model/Npc_Mod_Adult.Player_Mod_Adult.bfres.zs", m["skins"][0]["files"])
        self.assertEqual(m["skins"][1]["models"], {"Adult": "Npc_Mod_Adult_B"})
        self.assertTrue(any("skin B: model project Npc_Mod_Adult -> Npc_Mod_Adult_B" in s for s in said), said)
        self.assertTrue(any("skin B: Model/Player_Adult.Npc_Link_Adult.bfres.zs differ" in s for s in said), said)
        self.assertIn("Model/Player_Adult.Npc_Link_Adult.bfres.zs", m["skins"][0]["files"])
        self.assertNotIn("Model/Player_Adult.Npc_Link_Adult.bfres.zs", m["skins"][1]["files"])
        out = os.path.join(self.dir, "mod_v2", "romfs")
        d = zs.Dicts.from_romfs(self.romfs)
        self.assertEqual(d.decompress(build.read(os.path.join(out, "Model/Npc_Mod_Adult_B.Player_Mod_Adult.bfres.zs"))),
                         b"FRES another outfit")
        rows = {r["__RowId"]: r for r in byml.loads(d.decompress(build.read(
            os.path.join(out, "RSDB/ActorInfo.Product.999.rstbl.byml.zs"))))}
        self.assertEqual(rows["CoopPuppet_Adult_Skin_B"]["ModelProjectName"], "Npc_Mod_Adult_B")
        self.assertEqual(rows["CoopPuppet_Adult_Skin_A"]["ModelProjectName"], "Npc_Mod_Adult")
        self.assertEqual(rows["Armor_Adult_Goron_Skin_B"]["ModelProjectName"], "Npc_Mod_Adult_B")
        g = sarc.read(d.decompress(build.read(os.path.join(out, "Pack/Actor/Armor_Adult_Goron_Skin_B.pack.zs"))))
        info = byml.loads(g["Component/ModelInfo/Armor_Adult_Goron_Skin_B.engine__component__ModelInfo.bgyml"])
        self.assertEqual(info["ModelProjectName"], "Npc_Mod_Adult_B")

    def test_skin_cli(self):
        mod_src = self.make_model_mod()
        quiet = io.StringIO()
        with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
            self.assertEqual(build.main(["--romfs", self.romfs, "--mod-dir", os.path.join(self.dir, "cli"),
                                         "--any-version", "--no-hud", "--skin", "noequals"]), 2)

    def test_not_a_romfs(self):
        with self.assertRaises(build.BuildError):
            build.build(self.dir, os.path.join(self.dir, "mod"), log=lambda *_: None)


class LoadRootTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.user = os.path.join(self.dir, "user")
        os.makedirs(os.path.join(self.user, "config"))

    def tearDown(self):
        shutil.rmtree(self.dir)

    def write_ini(self, load_dir):
        with open(os.path.join(self.user, "config", "qt-config.ini"), "w", encoding="utf-8") as f:
            f.write("[Data%20Storage]\nload_directory\\default=false\n")
            f.write(f"load_directory={load_dir}\n")

    def test_no_config(self):
        self.assertEqual(build.load_root(self.user), os.path.join(self.user, "load"))

    def test_configured_elsewhere(self):
        other = os.path.join(self.dir, "other", "load")
        os.makedirs(other)
        self.write_ini(other.replace("\\", "/"))
        self.assertEqual(os.path.normcase(build.load_root(self.user)), os.path.normcase(other))

    def test_configured_missing_folder(self):
        self.write_ini(os.path.join(self.dir, "gone").replace("\\", "/"))
        self.assertEqual(build.load_root(self.user), os.path.join(self.user, "load"))


@unittest.skipIf(zstandard is None, "needs the zstandard package")
class NupTest(unittest.TestCase):
    """A tiny made-up .nup: base plus update, raw and zstd files."""

    TID = int(dumpcheck.TITLE_ID, 16)

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.path = os.path.join(self.dir, "game.nup")
        self.base = {"Pack/ZsDic.pack.zs": (b"dict v1", nup.CODEC_RAW),
                     "Pack/Actor/Player_Child.pack.zs": (b"child v1" * 100, nup.CODEC_ZSTD),
                     "RSDB/ActorInfo.Product.100.rstbl.byml.zs": (b"old", nup.CODEC_RAW),
                     "Model/Base.bin": (b"", nup.CODEC_RAW)}
        self.update = {"Pack/Actor/Player_Child.pack.zs": (b"child v2" * 100, nup.CODEC_ZSTD),
                       "RSDB/ActorInfo.Product.111.rstbl.byml.zs": (b"new", nup.CODEC_ZSTD)}
        nup.write_nup(self.path, [(self.TID, 0, nup.KIND_BASE, self.base),
                                  (self.TID | 0x800, 0x10000, nup.KIND_UPDATE, {}),
                                  (self.TID | 0x800, 0x20000, nup.KIND_UPDATE, self.update)])

    def tearDown(self):
        shutil.rmtree(self.dir)

    def test_merge_update_wins(self):
        self.assertTrue(nup.is_nup(self.path))
        with nup.Nup(self.path) as n:
            self.assertEqual(n.best_update()["version"], 0x20000)
            self.assertEqual(n.read("Pack/Actor/Player_Child.pack.zs"), b"child v2" * 100)
            self.assertEqual(n.read("Pack/ZsDic.pack.zs"), b"dict v1")
            self.assertEqual(n.read("Model/Base.bin"), b"")
            self.assertEqual(n.glob("RSDB/ActorInfo.Product.*.rstbl.byml.zs"),
                             ["RSDB/ActorInfo.Product.100.rstbl.byml.zs",
                              "RSDB/ActorInfo.Product.111.rstbl.byml.zs"])
            self.assertEqual(dumpcheck.nup_files(n)["RSDB/ActorInfo.Product.*.rstbl.byml.zs"],
                             "RSDB/ActorInfo.Product.111.rstbl.byml.zs")
            with self.assertRaises(nup.NupError):
                n.read("Pack/Nope.zs")

    def test_nup_files_has_the_stand_in_sources(self):
        from puppet_pack import look_items, native_copy, tag_table
        # The pack built from a .nup (before this fix) had "shots": []: only REQUIRED was extracted, so
        # every STAND_INS source was "left out". They are read from the .nup when it has them.
        self.assertEqual({f"Pack/Actor/{src}.pack.zs" for src, _ in build.STAND_INS} |
                         {f"Pack/Actor/{build.IMPACT_SOURCE}.pack.zs"} |
                         {"Tex/Angin_Tile_A_Alb.bntx.zs", "Tex/Angin_Tile_A_Dark_Alb.bntx.zs",
                          "Tex/Mt_Vest_Player_Adult_Alb.bntx.zs", "Tex/Mt_Angin_Acs_Player_Adult_Alb.bntx.zs",
                          "Tex/Mt_Cloth_Parts_Player_Child_Alb.bntx.zs", "Tex/Mt_Vest_Player_Child_Alb.bntx.zs",
                          "Tex/Mt_PantsParts_Player_Child_Alb.bntx.zs", "Tex/Mt_Boots_Player_Adult_Alb.bntx.zs",
                          "Tex/Mt_Leather_Player_Child_Alb.bntx.zs",
                          "Tex/Mt_Glove_Player_Adult_Alb.bntx.zs",        # leather-link: look_items.BODY_BOOTS (adult
                          "Tex/Mt_Leater_Upper_Player_Adult_Alb.bntx.zs",   # gloves, upper leather; dumpcheck.OPTIONAL)
                          "Tex/Mt_Hairs_Player_Adult_Alb.bntx.zs"} |  # hair-link: look_items.HAIR (BODY_BOOTS)
                         {f"Model/Player_{v}.Player_{v}.bfres.zs" for v in build.VARIANTS} |
                         {f"Pack/Actor/{src}.pack.zs" for src in (build.PERCEPTION_SOURCE, build.LIFTABLE_SOURCE,
                                                                   build.ATTENTION_SOURCE)} |
                         {f"AS/Player_{asb_carry.CARRY_VARIANTS[0]}.root.asb.zs",    # build.py's carry_src
                          asb_carry.RUTO_MODEL + ".zs"} |   # (puppet-carry-0121: asb_carry.RUTO_SKELETON's source)
                         {native_copy.PLAYER_DEATH_TABLE,     # 0.13.0 gate: the native copies' death table,
                          f"Pack/Actor/{build.FIELD_STAND_INS[0][1]}.pack.zs",   # the Din's Fire dome's source,
                          tag_table.GLOB} |                    # the _Pvp players' tags (NupFilesCoverTest)
                         # design-native-copies-uses-0144 U2: the gear twins' items the looks do not extract, and
                         # the shields' shared collection (ResidentCommon)
                         {f"Pack/Actor/{i}.pack.zs" for i in native_copy.GEAR if i not in look_items.ITEMS} |
                         {native_copy.GEAR_SHARED_PACK} |
                         # design-trial-weapon-looks-0144 P1: the effect table the weapon looks go in + the static sets
                         {"/".join(build.ELINK_GLOB), "/".join(build.STATIC_EFFECT_GLOB)} |
                         {"/".join(g) for g in (build.EFFECT_LIST_GLOB, *build.ELEMENT_EFFECT_GLOBS)},
                         set(dumpcheck.OPTIONAL))
        seed = "Pack/Actor/Shootable_DekuSeed.pack.zs"
        nup.write_nup(self.path, [(self.TID, 0, nup.KIND_BASE, dict(self.base, **{seed: (b"seed", nup.CODEC_RAW)}))])
        with nup.Nup(self.path) as n:
            files = dumpcheck.nup_files(n)
        self.assertEqual(files[seed], seed)
        self.assertNotIn("Pack/Actor/NormalArrow.pack.zs", files)  # optional: not there, no error

    def test_standalone_update(self):
        nup.write_nup(self.path, [(self.TID, 0x20000, nup.KIND_UPDATE, self.update)])
        with nup.Nup(self.path) as n:
            self.assertEqual(n.read("RSDB/ActorInfo.Product.111.rstbl.byml.zs"), b"new")

    def test_damaged_file_and_cut_short(self):
        data = bytearray(build.read(self.path))
        with nup.Nup(self.path) as n:
            _name, _size, eoff, _esize, _sha, _codec = n.files[n.listdir("Pack")["ZsDic.pack.zs"][1]]
        data[eoff] ^= 0xFF
        with open(self.path, "wb") as f:
            f.write(data)
        with nup.Nup(self.path) as n:
            with self.assertRaises(nup.NupError):
                n.read("Pack/ZsDic.pack.zs")
        with open(self.path, "wb") as f:
            f.write(data[:len(data) // 2])
        with self.assertRaises(nup.NupError):
            nup.Nup(self.path)
        self.assertEqual([p.code for p in dumpcheck.check_nup(self.path)], ["nup-bad"])

    def patch_toc(self, change):
        """Changes the TOC bytes in place and fixes the TOC hash, as a crafted file would."""
        data = bytearray(build.read(self.path))
        sup = nup.SUPER.unpack_from(data, 0)
        toc_off, toc_size = sup[3], sup[4]
        toc = bytearray(data[toc_off:toc_off + toc_size])
        change(toc)
        data[toc_off:toc_off + toc_size] = toc
        data[24:56] = hashlib.sha256(bytes(toc)).digest()
        with open(self.path, "wb") as f:
            f.write(data)

    def test_unsafe_names_refused(self):
        for bad in ("..", ".", "..\\..\\evil.zs", "a\\b", "C:evil", "a\0b"):
            nup.write_nup(self.path, [(self.TID, 0, nup.KIND_BASE, {f"Pack/{bad}": (b"x", nup.CODEC_RAW)})])
            with self.assertRaises(nup.NupError, msg=repr(bad)):
                nup.Nup(self.path)
        nup.write_nup(self.path, [(self.TID, 0, nup.KIND_BASE, {"Pack//x": (b"x", nup.CODEC_RAW)})])
        with self.assertRaises(nup.NupError):
            nup.Nup(self.path)

    def test_write_under_stays_inside(self):
        root = os.path.join(self.dir, "out")
        os.makedirs(root)
        for rel in ("../evil", "a/../../evil", "..\\evil", "C:/evil", "/evil", "a//b", ""):
            with self.assertRaises(nup.NupError, msg=repr(rel)):
                nup.write_under(root, rel, b"x")
        self.assertFalse(os.path.exists(os.path.join(self.dir, "evil")))
        dst = nup.write_under(root, "Pack/ok.zs", b"ok")
        self.assertEqual(build.read(dst), b"ok")
        self.assertTrue(os.path.realpath(dst).startswith(os.path.realpath(root) + os.sep))

    def test_bad_child_index(self):
        def change(toc):
            pool_off = nup.TOC.unpack_from(toc, 0)[4]
            struct.pack_into("<I", toc, pool_off - 4, 0xFFFF)
        self.patch_toc(change)
        with self.assertRaises(nup.NupError):
            nup.Nup(self.path)

    def test_zstd_larger_than_stored_size(self):
        # The child pack's stored size says 10 bytes; the frame holds 800.
        with nup.Nup(self.path) as n:
            index = n.listdir("Pack/Actor")["Player_Child.pack.zs"][1]

        def change(toc):
            _m, npk, ndirs, _nf, _po, _ps, _r = nup.TOC.unpack_from(toc, 0)
            at = nup.TOC.size + npk * nup.PACKAGE.size + ndirs * nup.DIR.size + index * nup.FILE.size + 8
            struct.pack_into("<Q", toc, at, 10)
        self.patch_toc(change)
        with nup.Nup(self.path) as n:
            with self.assertRaises(nup.NupError):
                n.read("Pack/Actor/Player_Child.pack.zs")

    def test_check_nup(self):
        # Missing most of what the pack needs.
        self.assertEqual([p.code for p in dumpcheck.check_nup(self.path)], ["nup-partial"])
        full = {pat.replace("*", "111"): (dumpcheck.ZSTD_MAGIC, nup.CODEC_RAW) for pat in dumpcheck.REQUIRED}
        nup.write_nup(self.path, [(self.TID | 0x800, 1, nup.KIND_UPDATE, full)])
        self.assertEqual(dumpcheck.check_nup(self.path), [])
        nup.write_nup(self.path, [(0x0100000000010000, 1, nup.KIND_BASE, full)])
        self.assertEqual([p.code for p in dumpcheck.check_nup(self.path)], ["nup-other"])


class DumpCheckTest(unittest.TestCase):
    """What the emulator's Dump RomFS can leave behind, and what the check says."""

    FILES = (
        "Pack/ZsDic.pack.zs",
        "Pack/Actor/Player_Child.pack.zs",
        "Pack/Actor/Player_Adult.pack.zs",
        "RSDB/ActorInfo.Product.111.rstbl.byml.zs",
        "RSDB/GameActorInfo.Product.111.rstbl.byml.zs",
        "System/Resource/ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs",
        "Model/Some.bfres.zs",
    )

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.user = os.path.join(self.dir, "user")
        self.romfs = os.path.join(self.user, "dump", dumpcheck.TITLE_ID, "romfs")

    def tearDown(self):
        shutil.rmtree(self.dir)

    def put(self, rel, data=dumpcheck.ZSTD_MAGIC + b"rest"):
        path = os.path.join(self.romfs, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def full_dump(self):
        for rel in self.FILES:
            self.put(rel)

    def codes(self, **kw):
        return [p.code for p in dumpcheck.check_romfs(self.romfs, **kw)]

    def run_main(self, *extra):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = dumpcheck.main(["--user-dir", self.user, *extra])
        return code, out.getvalue()

    def test_complete_dump_is_found(self):
        self.full_dump()
        self.assertEqual(self.codes(), [])
        code, out = self.run_main()
        self.assertEqual(code, 0)
        self.assertIn(f"romfs={self.romfs}", out)

    def test_no_dump(self):
        code, out = self.run_main()
        self.assertEqual(code, 2)
        self.assertIn("no RomFS dump", out)
        self.assertIn("prod.keys", out)

    def write_user(self, rel, text):
        p = os.path.join(self.user, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)

    def test_keys_too_old(self):
        # The player's case: master keys up to 15, the update needs gen 0x17.
        self.write_user("keys/prod.keys", "".join(f"master_key_{i:02x} = {'0' * 32}\n" for i in range(0x16)))
        self.write_user("log/eden_log.txt",
                        "[ 1.0] Loader <Error> core\\file_sys\\content_archive.cpp:NCA:48: "
                        "Cannot decrypt abc.nca: keys for gen 0x17+ required.\n")
        probs = dumpcheck.check_keys(self.user)
        self.assertEqual([p.code for p in probs], ["keys-old"])
        self.assertIn("master_key_16", probs[0].message)
        self.assertIn("master_key_15", probs[0].message)
        code, out = self.run_main()
        self.assertEqual(code, 2)
        self.assertIn("too old", out)
        # With master_key_16 the keys are new enough.
        self.write_user("keys/prod.keys", "master_key_16 = " + "0" * 32 + "\n")
        self.assertEqual(dumpcheck.check_keys(self.user), [])

    @unittest.skipIf(zstandard is None, "needs the zstandard package")
    def test_nup_in_game_list_wins(self):
        games = os.path.join(self.dir, "games")
        os.makedirs(games)
        game = os.path.join(games, "Game [x].nup")
        full = {pat.replace("*", "111"): (dumpcheck.ZSTD_MAGIC, nup.CODEC_RAW) for pat in dumpcheck.REQUIRED}
        nup.write_nup(game, [(int(dumpcheck.TITLE_ID, 16), 0x20000, nup.KIND_UPDATE, full)])
        self.write_user("config/qt-config.ini",
                        "[UI]\nPaths\\gamedirs\\size=2\nPaths\\gamedirs\\1\\path=SDMC\n"
                        f"Paths\\gamedirs\\2\\path={games.replace(os.sep, '/')}\n")
        os.makedirs(os.path.join(self.romfs, "Pack"))  # a broken dump is ignored
        code, out = self.run_main()
        self.assertEqual(code, 0)
        self.assertIn(f"romfs={os.path.normpath(game)}", out)
        code, out = self.run_main("--romfs", game)
        self.assertEqual(code, 0)

    def test_keys_one_folder_too_deep(self):
        deep = os.path.join(self.user, "keys", "keys")
        os.makedirs(deep)
        open(os.path.join(deep, "prod.keys"), "w").close()
        codes = [p.code for p in dumpcheck.check_setup(self.user)]
        self.assertIn("keys-deep", codes)
        self.assertNotIn("keys", codes)

    def test_skeleton(self):
        os.makedirs(os.path.join(self.romfs, "Pack", "Actor"))
        self.assertEqual(self.codes(), ["skeleton"])
        self.assertEqual(self.run_main()[0], 1)

    def test_partial(self):
        self.full_dump()
        os.remove(os.path.join(self.romfs, "Pack", "Actor", "Player_Adult.pack.zs"))
        self.assertEqual(self.codes(), ["partial"])

    def test_stopped_mid_file(self):
        self.full_dump()
        self.put("Pack/Actor/Player_Child.pack.zs", b"\0" * 64)
        self.assertEqual(self.codes(), ["damaged"])

    def test_manual_dumped_instead(self):
        self.put("html-document/index.html", b"<html>")
        self.assertEqual(self.codes(), ["not-game"])

    def test_base_game_without_update(self):
        for rel in self.FILES:
            self.put(rel.replace(".111.", ".100."))
        self.assertEqual(self.codes(), ["version"])
        self.assertEqual(self.codes(any_version=True), [])

    def test_two_versions(self):
        self.full_dump()
        self.put("RSDB/ActorInfo.Product.100.rstbl.byml.zs")
        self.assertEqual(self.codes(), ["mixed"])

    def test_dump_root_setting(self):
        other = os.path.join(self.dir, "elsewhere")
        self.romfs = os.path.join(other, dumpcheck.TITLE_ID, "romfs")
        self.full_dump()
        os.makedirs(os.path.join(self.user, "config"))
        with open(os.path.join(self.user, "config", "qt-config.ini"), "w", encoding="utf-8") as f:
            f.write(f"dump_directory={other.replace(os.sep, '/')}\n")
        self.assertEqual([os.path.normcase(p) for p in dumpcheck.find_dumps(self.user)],
                         [os.path.normcase(self.romfs)])

    def test_parent_folder_given(self):
        self.full_dump()
        for given in (os.path.join(self.user, "dump"), os.path.dirname(self.romfs), self.romfs):
            self.assertEqual(dumpcheck.resolve(given), self.romfs)
        code, out = self.run_main("--romfs", os.path.join(self.user, "dump"))
        self.assertEqual(code, 0)

    def test_exe_given_as_game_is_no_folder(self):
        # report Sammy-Sama 12-10 (0.14.0): longshot.exe went to check_romfs as a folder ("No folder ...longshot.exe",
        # "Delete the folder ...longshot.exe"); a file that is no .nup is said as one, with what the game file is
        exe = os.path.join(self.dir, "LongshotLauncher-data", "builds", "v3.0.0-rc.3", "longshot.exe")
        os.makedirs(os.path.dirname(exe))
        with open(exe, "wb") as f:
            f.write(b"MZ\x90\x00")
        problems = dumpcheck.check_romfs(exe)
        self.assertEqual([p.code for p in problems], ["not-nup"])
        self.assertIn("Longshot's own program", str(problems[0]))
        self.assertIn(".nup your dumper wrote", str(problems[0]))
        self.assertNotIn("folder", problems[0].message)
        self.assertNotIn("Delete", str(problems[0]))
        code, out = self.run_main("--romfs", exe)
        self.assertEqual(code, 1)
        self.assertIn("not your game file", out)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            code = build.main(["--romfs", exe, "--mod-dir", os.path.join(self.dir, "mod")])
        self.assertEqual(code, 1)
        self.assertIn("Longshot's own program", err.getvalue())
        self.assertNotIn("No folder", err.getvalue())

    def test_nothing_at_path_says_no_delete(self):
        problems = dumpcheck.check_romfs(os.path.join(self.dir, "gone"))
        self.assertEqual([p.code for p in problems], ["missing"])
        self.assertNotIn("Delete", str(problems[0]))

    def test_build_main_refuses_bad_dump(self):
        os.makedirs(os.path.join(self.romfs, "Pack"))
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            code = build.main(["--romfs", self.romfs, "--mod-dir", os.path.join(self.dir, "mod")])
        self.assertEqual(code, 1)
        self.assertIn("Skeleton", err.getvalue())


class MapCapturesTest(unittest.TestCase):
    # Made-up numbers in the game's shape: entry i of the captures is the map of entry i of the menu.
    CAPTURE = {"MapCaptureParamArray": [
        {"CameraPos": {"X": -5.0, "Y": 120.0, "Z": -12.0}, "Height": 300.0,
         "CaptureParamData": {"01": {"MapCaptureParam": {"Near": -20.0}}, "00": {"MapCaptureParam": {"Near": -95.0}}}},
        {"CameraPos": {"X": 0.0, "Y": 200.0, "Z": 3.0}, "Height": 214.0, "IsDungeon": True,
         "CaptureParamData": {"00": {"MapCaptureParam": {}}, "01": {"MapCaptureParam": {"Far": 105.0, "Near": 93.5}}}},
        {"CaptureParamData": {"00": {"MapCaptureParam": {}}}},   # no camera: left out
        {"CameraPos": {"X": 1.0, "Y": 1.0, "Z": 1.0}, "Height": 9.0},  # past the menu's entries: left out
    ]}
    MENU = {"MapMenuParamArray": [
        {"LocationName": "Forest", "BancName": ["Forest_Child", "Forest_Adult"],
         "ChangeBancInfo": [{"BancName": "Forest_Adult_Alternative"}]},
        {"LocationName": "Temple", "BancName": ["Temple", "Temple"]},
        {"LocationName": "Nowhere", "BancName": ["Nowhere_Child", "Nowhere_Adult"]},
    ]}
    ROWS = ["map Forest -5 -12 120 300 0 Forest_Child,Forest_Adult,Forest_Adult_Alternative -95:- -20:-",
            "map Temple 0 3 200 214 1 Temple -:- 93.5:105"]

    def test_rows_in_order_with_floors(self):
        rows = map_captures.render(map_captures.captures(self.CAPTURE, self.MENU)).splitlines()
        self.assertEqual([r for r in rows if not r.startswith("#")], self.ROWS)

    def test_floors_in_their_number_order(self):
        cap = {"MapCaptureParamArray": [{"CameraPos": {"X": 0.0, "Y": 200.0, "Z": 0.0}, "Height": 10.0,
                                         "CaptureParamData": {str(i).zfill(1 if i > 9 else 2): {"MapCaptureParam": {"Near": float(i)}}
                                                              for i in (10, 2, 0, 1)}}]}
        menu = {"MapMenuParamArray": [{"LocationName": "Tower", "BancName": ["Tower", "Tower"]}]}
        c = map_captures.captures(cap, menu)[0]
        self.assertEqual([n for n, _f in c["floors"]], [0.0, 1.0, 2.0, 10.0])

    def test_missing_files_give_an_empty_table(self):
        d = tempfile.mkdtemp()
        try:
            out = os.path.join(d, "coop_maps.txt")
            self.assertEqual(map_captures.write_table(d, out), 0)
            self.assertTrue(all(line.startswith("#") for line in build.read(out).decode().splitlines()))
            self.assertEqual(map_captures.main(["--romfs", d, "--out", out]), 1)
        finally:
            shutil.rmtree(d)

    @unittest.skipUnless(os.environ.get("COOP_TEST_ROMFS"), "set COOP_TEST_ROMFS to the game's romfs")
    def test_real_romfs_the_field_is_the_biggest_area(self):
        # Only with the player's own game: checks the order rule (entry i is the map of entry i).
        d = tempfile.mkdtemp()
        try:
            out = os.path.join(d, "coop_maps.txt")
            self.assertGreater(map_captures.write_table(os.environ["COOP_TEST_ROMFS"], out), 20)
            caps = map_captures.captures(map_captures._load(os.environ["COOP_TEST_ROMFS"], map_captures.CAPTURE),
                                         map_captures._load(os.environ["COOP_TEST_ROMFS"], map_captures.MENU))
            areas = [c for c in caps if not c["dungeon"]]
            self.assertEqual(max(areas, key=lambda c: c["height"])["location"], "HyruleField")
            self.assertTrue(all(c["dungeon"] for c in caps if c["location"] in ("InsideTheDekuTree", "FireTemple")))
        finally:
            shutil.rmtree(d)


class DungeonRoomsTest(unittest.TestCase):
    def test_thin_keeps_points_a_step_apart_in_order(self):
        pts = [[0, 0, 0], [0.5, 0, 0], [1.0, 0, 0], [3, 0, 0], [3, 0.2, 0]]
        self.assertEqual(dungeon_rooms.thin(pts), [[0, 0, 0], [1.0, 0, 0], [3, 0, 0]])

    def test_render_sorted_rows(self):
        text = dungeon_rooms.render({"B": {2: [[1, 2, 3]]}, "A": {1: [[0, 0, 0], [0.1, 0, 0]], 0: [[-1.234, 5, 6]]}})
        rows = [line for line in text.splitlines() if not line.startswith("#")]
        self.assertEqual(rows, ["A 0 -1.23 5.00 6.00", "A 1 0.00 0.00 0.00", "B 2 1.00 2.00 3.00"])

    @unittest.skipUnless(os.environ.get("COOP_TEST_ROMFS"), "set COOP_TEST_ROMFS to the game's romfs")
    def test_real_romfs_each_placement_in_its_own_room(self):
        # Only with the player's own game; nothing of it is kept in the repo.
        rooms = dungeon_rooms.scene_rooms(os.environ["COOP_TEST_ROMFS"])
        self.assertTrue(rooms)
        for scene, by_room in rooms.items():
            pts = [(r, p) for r, ps in by_room.items() for p in dungeon_rooms.thin(ps)]
            for room, p in pts:
                best = min(pts, key=lambda q: (q[1][0] - p[0]) ** 2 + (2 * (q[1][1] - p[1])) ** 2
                           + (q[1][2] - p[2]) ** 2)
                self.assertEqual(best[0], room, f"{scene} {p}")


class BossDoorsTest(unittest.TestCase):
    """design-boss-door-entry-0142 phase 0: boss_doors.py's pure parts (the table is checked in live_events_test)."""

    def test_forward_of_rotate(self):
        self.assertEqual(boss_doors.forward([0.0, 0.0, 0.0]), (0.0, 1.0))           # Shadow's door: +Z
        self.assertEqual(boss_doors.forward([-3.14159, 0.0, -3.14159]), (0.0, -1.0))  # Jabu-Jabu's: -Z
        self.assertEqual(boss_doors.forward([0.0, -1.5708, 0.0]), (-1.0, 0.0))     # Fire's: -X

    def test_is_door(self):
        self.assertTrue(boss_doors.is_door("Obj_InsideJabu_Jabu_SwitchShutter_A_01"))
        self.assertTrue(boss_doors.is_door("Obj_DoorWood_A_01"))
        self.assertFalse(boss_doors.is_door("Obj_DoorChainLock_A_02"))
        self.assertFalse(boss_doors.is_door("EventRequestActor"))

    def test_door_row_nearest_door_by_weighted_height_and_its_asker(self):
        def actor(gyaml, h, at, **dyn):
            return {"Gyaml": gyaml, "Hash": h, "Translate": list(at), "Rotate": [0.0, 0.0, 0.0], "Dynamic": dyn}
        boss = actor("Enemy_DungeonBoss_X", 1, (0.0, 80.0, -60.0))
        low = actor("Obj_A_SwitchShutter_A_04", 2, (0.0, 59.5, -40.0), ShutterEvent="Common_Boss")
        up = actor("Obj_A_SwitchShutter_A_03", 3, (0.0, 105.0, -47.0), ShutterEvent="Other")  # nearer in plain 3D
        quiet = actor("Obj_A_SwitchShutter_A_06", 4, (0.0, 80.0, -58.0))                     # no event: no door
        asker = actor("EventRequestActor", 5, (1.0, 81.0, -62.0), RequestEventName="X_Appear")
        row = boss_doors.door_row(3, "S", "Enemy_DungeonBoss_X", "X_Appear", [boss, low, up, quiet, asker])
        self.assertEqual(row["door"], 2)
        self.assertEqual(row["asker"], (1.0, 81.0, -62.0))
        self.assertEqual(row["lock"], 0)
        with self.assertRaises(ValueError):
            boss_doors.door_row(3, "S", "Enemy_DungeonBoss_X", "Y_Appear", [boss, low])


class PlaceRoomsTest(unittest.TestCase):
    """deku-ladder: a live place's own room is its room graph's vote, kept only when it is not a tie and our Link
    near the place is guessed in that room (review round 5)."""

    def test_a_tie_is_no_room(self):
        self.assertIsNone(place_rooms.choose({3: 1, 2: 1}))  # Jabu's GreenTentacle asker
        self.assertIsNone(place_rooms.choose({}))
        self.assertEqual(place_rooms.choose({17: 3, 5: 1}), 17)

    def test_a_room_link_is_never_in_near_the_place_is_not_kept(self):
        # Rooms 5 and 6 around the place; room 7's only placement 45 m away (Ganon's BarrierRemove_Water).
        points = [(5, 0.0, 0.0, 0.0), (5, 6.0, 0.0, 0.0), (6, 0.0, 0.0, 8.0), (7, 45.0, 0.0, 0.0)]
        room, why = place_rooms.place_room({7: 1}, points, (0.0, 0.0, 0.0))
        self.assertEqual(room, -1)
        self.assertIn("voted", why)
        room, _ = place_rooms.place_room({5: 2, 6: 1}, points, (0.0, 0.0, 0.0))
        self.assertEqual(room, 5)
        room, why = place_rooms.place_room({5: 1, 6: 1}, points, (0.0, 0.0, 0.0))
        self.assertEqual((room, why[:5]), (-1, "a tie"))

    def test_the_guess_is_coop_rooms(self):
        points = [(1, 0.0, 0.0, 0.0), (2, 0.0, 4.0, 0.0)]
        self.assertEqual(place_rooms.guess(points, (0.0, 1.5, 0.0)), 1)  # height counts twice
        self.assertEqual(place_rooms.guess(points, (0.0, 2.5, 0.0)), 2)
        self.assertIsNone(place_rooms.guess(points, (30.0, 0.0, 0.0)))  # beyond kFar


# Carry seat (P0 probe branch; coord reports/carry-design-b.md MERGED PLAN): the young puppet's RidableRef.
class CarrySeat(unittest.TestCase):
    def test_two_seats_at_the_lifter_bind_bone(self):
        p = byml.loads(byml.dumps(build.carry_seat_param()))
        self.assertTrue(p["IsCheckSafeGetOff"])
        self.assertTrue(p["IsWarpWhenNoSafe"])
        self.assertEqual([int(s["RidableType"].v if hasattr(s["RidableType"], "v") else s["RidableType"]) for s in p["Seats"]],
                         [4045965626, 1659278454])  # Morpha's tentacle, then the Like Like (Link's RiderParam takes both)
        for s in p["Seats"]:
            self.assertEqual(s["SaddleBoneName"], "Weapon_R")
            self.assertAlmostEqual(s["SaddleOffset"]["Z"], 0.05008, places=4)

    def test_add_carry_seat_refs_its_own_member(self):
        doc, files = {"Components": {}}, {}
        path, data = build.add_carry_seat(doc, "CoopPuppet_Child", files)
        self.assertEqual(doc["Components"]["RidableRef"], "?" + path)
        self.assertEqual(files[path], data)
        self.assertTrue(path.startswith("Component/RidableParam/CoopPuppet_Child."))

    # fix-crash-evidence-0144: the seat only when the seat ride can run (--puppet-carry-seat, the probe's pack).
    def test_add_carry_seat_default_build_has_no_ridable(self):
        lift = build.liftable_param(fake_ruto_pack())
        _, ap, names, _ = build.build_pack(fake_player_pack("Child"), "Child", liftable=lift)
        self.assertIn("LiftableRef", byml.loads(ap)["Components"])   # still liftable
        self.assertNotIn("RidableRef", byml.loads(ap)["Components"])
        self.assertFalse([n for n in names if n.startswith("Component/RidableParam/")])

    def test_add_carry_seat_only_with_the_seat_option(self):
        lift = build.liftable_param(fake_ruto_pack())
        pack, ap, names, _ = build.build_pack(fake_player_pack("Child"), "Child", liftable=lift, carry_seat=True)
        own = "Component/RidableParam/CoopPuppet_Child.game__component__RidableParam.bgyml"
        self.assertEqual(byml.loads(ap)["Components"]["RidableRef"], "?" + own)
        self.assertEqual(byml.loads(sarc.read(pack)[own]), byml.loads(byml.dumps(build.carry_seat_param())))
        # (no lifting, no seat: the option alone gives none; an adult copy has one only where adults lift:
        # LIFTABLE_VARIANTS, ("Child", "Adult") once build-carry-any-age-0144 is in)
        _, plain, _, _ = build.build_pack(fake_player_pack("Child"), "Child", carry_seat=True)
        self.assertNotIn("RidableRef", byml.loads(plain)["Components"])
        _, adult, _, _ = build.build_pack(fake_player_pack("Adult"), "Adult", liftable=lift, carry_seat=True)
        self.assertEqual("RidableRef" in byml.loads(adult)["Components"], "Adult" in build.LIFTABLE_VARIANTS)
        _, adult, _, _ = build.build_pack(fake_player_pack("Adult"), "Adult", liftable=lift)
        self.assertNotIn("RidableRef", byml.loads(adult)["Components"])   # the default build: no seat at any age


class NupFilesCoverTest(unittest.TestCase):
    """0.13.0 release gate (testkit-0130 test_native_player): a .nup build extracts only dumpcheck's REQUIRED +
    OPTIONAL (+ scene, menu and look files), so every file the build reads straight from the romfs by a constant
    must be named there; else a kit pack (made from the player's .nup) silently lacks what the test lanes' RomFS
    folder packs have (native copies, Din's Fire dome, the _Pvp players' tags)."""

    def test_every_constant_source_is_extracted_from_a_nup(self):
        from puppet_pack import native_copy, tag_table
        named = set(dumpcheck.REQUIRED + dumpcheck.OPTIONAL)
        want = {native_copy.PLAYER_DEATH_TABLE: "native_copy.PLAYER_DEATH_TABLE",
                tag_table.GLOB: "tag_table.GLOB", "/".join(build.ELINK_GLOB): "build.ELINK_GLOB",
                "/".join(build.STATIC_EFFECT_GLOB): "build.STATIC_EFFECT_GLOB"}
        sources = [s for s, _ in build.STAND_INS] + [s for _, s in build.FIELD_STAND_INS]
        sources += [s for _, s, _, _ in build.IMPACTS if s]
        sources += [build.IMPACT_SOURCE, build.LIFTABLE_SOURCE, build.ATTENTION_SOURCE, build.PERCEPTION_SOURCE]
        for s in sources:
            want.setdefault(f"Pack/Actor/{s}.pack.zs", s)
        missing = sorted(f"{path} ({why})" for path, why in want.items() if path not in named)
        self.assertEqual(missing, [], "read by the build but not extracted from a .nup")

    def test_nup_files_picks_the_new_ones(self):
        from puppet_pack import native_copy

        class FakeNup:
            files = [native_copy.PLAYER_DEATH_TABLE, "Pack/Actor/ExpandFireField.pack.zs",
                     "RSDB/Tag.Product.111.rstbl.byml.zs"]

            def glob(self, pattern):
                import fnmatch
                return [f for f in self.files if fnmatch.fnmatchcase(f, pattern)]

        found = dumpcheck.nup_files(FakeNup())
        self.assertEqual(found[native_copy.PLAYER_DEATH_TABLE], native_copy.PLAYER_DEATH_TABLE)
        self.assertEqual(found["Pack/Actor/ExpandFireField.pack.zs"], "Pack/Actor/ExpandFireField.pack.zs")
        self.assertEqual(found["RSDB/Tag.Product.*.rstbl.byml.zs"], "RSDB/Tag.Product.111.rstbl.byml.zs")

if __name__ == "__main__":
    unittest.main()
