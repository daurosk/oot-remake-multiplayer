"""Row 11 G2/G3: native_copy.py makes CoopNative_<Age> from the player's own pack (a small fake pack here)."""

import os
import sys
import unittest

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))

from puppet_pack import build, byml, native_copy  # noqa: E402

AP = "Actor/Player_Adult.engine__actor__ActorParam.bgyml"
BASE = "Actor/Player_Base.engine__actor__ActorParam.bgyml"
PHYS = "Component/Physics/Player.engine__component__PhysicsParam.bgyml"
CS = "Phive/ControllerSetParam/Player.phive__ControllerSetParam.bgyml"
FOR_AREA = "Phive/RigidBodySensorParam/Player_ForArea.phive__RigidBodySensorParam.bgyml"
TGT = "Phive/RigidBodySensorParam/Player_Tgt_Body.phive__RigidBodySensorParam.bgyml"
ATK = "Phive/RigidBodySensorParam/Player_Atk_Punch.phive__RigidBodySensorParam.bgyml"
RECEIPT = "Phive/ContactCollectionSensorParam/PlayerReceipt.phive__ContactCollectionSensorParam.bgyml"
ELASTIC = "Phive/RigidBodyEntityParam/Player_ElasticBody.phive__RigidBodyEntityParam.bgyml"
SWEEP = "Phive/RigidBodyEntityParam/Player_ObjectSweep_Liftable.phive__RigidBodyEntityParam.bgyml"
MATTER = "Phive/CharacterMatterRigidBodyParam/Player.phive__CharacterMatterRigidBodyParam.bgyml"
CLIMB = "Phive/CharacterMatterRigidBodyParam/PlayerClimb.phive__CharacterMatterRigidBodyParam.bgyml"
WEIGHT = "Phive/CharacterMatterRigidBodyParam/PlayerWeight.phive__CharacterMatterRigidBodyParam.bgyml"
PROJECT_BASE = "Work/Phive/CharacterMatterRigidBodyParam/ProjectBase.phive__CharacterMatterRigidBodyParam.gyml"
DAMAGE = "Life/DamageParameters/Player.game__life__DamageParameters.bgyml"
DEATH = "Component/DeathParam/Player.game__component__DeathParam.bgyml"
LIFE = "Component/LifeParam/Player.game__component__LifeParam.bgyml"
LIFE_P = "Life/LifeParameters/Player.game__life__LifeParameters.bgyml"
AFF = "Component/AffiliationParam/Player.game__component__AffiliationParam.bgyml"
EMIT = "Component/PerceptionEmitterParam/Player.game__component__PerceptionEmitterParam.bgyml"
MODEL = "Component/ModelInfo/Player_Adult.engine__component__ModelInfo.bgyml"
SENSOR_HIT = "Component/SensorHitParam/Player.game__component__SensorHitParam.bgyml"
REACTION = "Component/ReactionParam/Player.game__component__ReactionParam.bgyml"
TARGET = "Component/TargetParam/Player.game__component__TargetParam.bgyml"
ATTACK = "GameBalance/AttackParam/Player_Sword.game__gamebalance__AttackParam.bgyml"
# EnemyCommon's clients as build.attention_clients gives them (merged)
CLIENTS = {"LockOn": {"ActionType": byml.UInt(1), "Distance": 20.0},
           "AutoAim": {"ActionType": byml.UInt(2), "Distance": 30.0}}
ANIM = "Component/AnimationParam/Player_Adult.engine__component__AnimationParam.bgyml"
# The player's position calculator chain as the romfs has it (Player_Adult pack: Player -> BattleTargetBase)
CALC = "Component/ActorPositionCalculatorParam/Player.game__component__ActorPositionCalculatorParam.bgyml"
CALC_BASE = "Component/ActorPositionCalculatorParam/BattleTargetBase.game__component__ActorPositionCalculatorParam.bgyml"
# The player's GameParameterTable chain as the romfs has it (Player_Adult pack: Player_Adult -> $parent Player)
GPT = "GameParameter/GameParameterTable/Player_Adult.engine__actor__GameParameterTable.bgyml"
GPT_BASE = "GameParameter/GameParameterTable/Player.engine__actor__GameParameterTable.bgyml"
# design-copy-pack-guards-0142: the player's receiver and room tracker, the romfs's values (Player_Base / Player_Child)
RECEIVER = "Component/AttentionReceiverParam/Player.game__component__AttentionReceiverParam.bgyml"
VSTATS = "Component/VolumeStatsUserParam/Player.game__component__VolumeStatsUserParam.bgyml"


def work(member):
    return "Work/" + member[:-6] + ".gyml"


def fake_members():
    docs = {
        AP: {"$parent": work(BASE), "Components": {"ModelInfoRef": "?" + MODEL}},
        BASE: {"Components": {"PhysicsRef": "?" + PHYS, "LifeRef": "?" + LIFE, "PerceptionEmitterRef": "?" + EMIT,
                              "AffiliationRef": "?" + AFF, "DeathRef": "?" + DEATH,
                              "ModelInfoRef": "?nothing", "PlayerRef": "?Component/PlayerParam/Player.bgyml",
                              "SensorHitRef": "?" + SENSOR_HIT, "ReactionRef": "?" + REACTION,
                              "TargetRef": "?" + TARGET, "ActorPositionCalculatorRef": "?" + CALC,
                              "GameParameterTableRef": "?" + GPT, "AttentionReceiverRef": "?" + RECEIVER,
                              "VolumeStatsUserRef": "?" + VSTATS}},
        RECEIVER: {"HasLockOnState": True, "IsCheckScreen": True, "IsDoActionUITarget": True,
                   "IsReceiveOnlySpecifiedAction": False, "StateKeepTimeStartUpToActive": 60.0,
                   "StateKeepTimeToggleWaitToIdle": 15.0},
        VSTATS: {"IsCheckEveryFrame": True, "IsSetDungeonRoomID": True, "IsUseCastZero": False, "IsUseWorldInfo": True},
        GPT_BASE: {"Category": "GameParameterTableDefault", "Components": {"PlayerGameParam": "?Player/P.bgyml"}},
        GPT: {"$parent": work(GPT_BASE), "Category": "GameParameterTableDefault",
              "Components": {"ImpactIntensityParam": "?GameParameter/I/Player.bgyml"}},
        CALC_BASE: {"ActorPositionData": [{"BoneName": "Skl_Root"}]},
        CALC: {"$parent": work(CALC_BASE), "AttackPosBone": "Root", "AttackPosOffset": {"X": 0.0, "Y": 1.2, "Z": 0.0},
               "AttentionPosBone": "", "OtherActorLookPosBone": "Head"},
        SENSOR_HIT: {"x": 1}, REACTION: {"x": 2}, TARGET: {"x": 3}, ATTACK: {"Power": 2},
        MODEL: {"ModelProjectName": "Player_Adult"},
        AFF: {"DefaultAffiliation": byml.UInt(145979025), "TargetAffiliations": [byml.UInt(2194130537)]},
        PHYS: {"ControllerSetPath": work(CS)},
        CS: {"InitializerName": "Character",
             "RigidBodySensorNamePathAry": [{"FilePath": work(TGT), "Name": "Body_Tgt"},
                                            {"FilePath": work(FOR_AREA), "Name": "ForArea"},
                                            {"FilePath": work(ATK), "Name": "Punch_L"}],
             "CColSensorNamePathAry": [{"FilePath": work(RECEIPT), "Name": "Tgt"},
                                       {"FilePath": work(RECEIPT), "Name": "ForArea"}],
             "RigidBodyEntityNamePathAry": [{"FilePath": work(ELASTIC), "Name": "Body"},
                                            {"FilePath": work(SWEEP), "Name": "SweepLiftable"}],
             "MatterRigidBodyNamePathAry": [{"FilePath": work(MATTER), "Name": "MainMatterRigidBody"},
                                            {"FilePath": work(CLIMB), "Name": "ClimbMatterRigidBody"},
                                            {"FilePath": work(WEIGHT), "Name": "WeightBody"}]},
        FOR_AREA: {"EnableSubLayerHitMask": "HitToArea", "LayerSensor": "Player", "ShapeName": "Player_ForArea"},
        TGT: {"EnableSubLayerHitMask": "PlayerTgt", "LayerSensor": "Player", "ShapeName": "Player_Tgt_Body"},
        ATK: {"EnableSubLayerHitMask": "NoHitVolvagia", "LayerSensor": "PlayerAttack", "ShapeName": "Player_Atk_Punch"},
        RECEIPT: {"LayerHitMask": "PlayerReceipt", "SortTypePoint": "DistanceFromOtherLastPosition"},
        ELASTIC: {"EnableSubLayerHitMask": "HitOnlyElasticBody", "LayerEntity": "Player", "ShapeName": "E"},
        SWEEP: {"EnableLayerHitMask": "ObjectAndSmallObject", "LayerEntity": "Object", "ShapeName": "S"},
        # the romfs's own values (Player_Adult pack): ProjectBase is outside the pack
        MATTER: {"$parent": PROJECT_BASE, "LayerEntity": "Player", "Mass": 10.0, "Shapes": ["Player_Body"],
                 "MassForWater": 7.0, "WaterEffectiveHeight": 1.2},
        CLIMB: {"$parent": PROJECT_BASE, "LayerEntity": "Player", "SubLayerEntity": "ClimbingPlayer", "Mass": 10.0},
        WEIGHT: {"$parent": PROJECT_BASE, "LayerEntity": "Player", "Mass": 90.0},
        DAMAGE: {"DamageCalculatorExtensionType": byml.UInt(145979025),
                 "ExternalDamageParameters": {"DamageRates": {"85358548": 1.0, "388620384": 1.0},
                                              "GuardableAngleMaxDeg": 120.0, "IsForbidInstaKill": False,
                                              "HammerShockwaveDamageParameters": {"Damage": 1, "IsEnable": False},
                                              "ImpulseDamageParameters": {"IntensitySmashDamage": 12}},
                 "InternalDamageParameters": {
                     "BurnDamageParameters": {"BurnContinuousDamage": 1, "IgnitionDamage": 0},
                     "FallDamageParameters": {"FallDamageHighPerMeter": 0.2, "FallDamageHighStart": 20.0,
                                              "FallDamageInstaKillHeight": -1.0, "FallDamageMin": 2,
                                              "FallDamagePerMeter": 0.2, "FallDamageStartHeight": 10.0},
                     "LavaDamageParameters": {"ContinuousDamage": 0, "Damage": 1},
                     "UnderwaterDamageParameters": {"ContinuousDamage": 0, "Damage": 1}}},
        DEATH: {"$parent": "Work/Component/DeathParam/Default.game__component__DeathParam.gyml",
                "DeathProcedures": "Work/System/CombinationDataTableData/Player_game__death__DeathReasonProcedures"
                                   ".pp__CombinationDataTableData.gyml"},
        LIFE: {"$parent": "Work/Component/LifeParam/Default.game__component__LifeParam.gyml",
               "LifeParameters": work(LIFE_P), "DamageParameters": work(DAMAGE)},
        LIFE_P: {"LifeGameDataSyncParam": "Work/Life/LifeGameDataSyncParam/Player.gyml", "MaxLife": 12},
        EMIT: {"AdvancedEmitters": {"AimTerror": "x"}, "IsResidentEmitter": True, "NoEmitUntilConditionsMet": False,
               "SubLayerSensor": "PerceptionPlayer"},
    }
    return {k: byml.dumps(v) for k, v in docs.items()}


def make(pvp=False):
    m = fake_members()
    files, doc, report = native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param,
                                                       CLIENTS if pvp else None)
    return m, files, doc, report


def load(files, ref):
    return byml.loads(files[build.ref_to_member(ref)])


class NativeCopyTest(unittest.TestCase):
    def test_name(self):
        self.assertEqual(native_copy.native_name("Child"), "CoopNative_Child")

    def test_keeps_the_player(self):
        _, files, doc, _ = make()
        comps = doc["Components"]
        self.assertEqual(comps["ModelInfoRef"], "?" + MODEL)  # the child (Player_Adult) wins over Player_Base
        self.assertEqual(comps["PlayerRef"], "?Component/PlayerParam/Player.bgyml")
        self.assertIn(MODEL, files)

    def test_sensors_on_nohit(self):
        _, files, doc, report = make()
        cs = load(files, load(files, doc["Components"]["PhysicsRef"])["ControllerSetPath"])
        self.assertEqual(report["sensors"], ["Body_Tgt", "ForArea", "Punch_L"])
        for e in cs["RigidBodySensorNamePathAry"]:
            self.assertIn("CoopNative_Adult_", e["FilePath"])
            s = load(files, e["FilePath"])
            self.assertEqual(s["LayerSensor"], "NoHit")
            self.assertNotIn("EnableSubLayerHitMask", s)
            self.assertTrue(s["ShapeName"].startswith("Player_"))  # the player's own shape

    def test_collections_collect_nothing(self):
        _, files, doc, _ = make()
        cs = load(files, load(files, doc["Components"]["PhysicsRef"])["ControllerSetPath"])
        for e in cs["CColSensorNamePathAry"]:
            c = load(files, e["FilePath"])
            self.assertEqual(c["LayerHitMask"], "NoHit")
            self.assertEqual(c["SortTypePoint"], "DistanceFromOtherLastPosition")

    def test_only_player_entities_move(self):
        _, files, doc, report = make()
        cs = load(files, load(files, doc["Components"]["PhysicsRef"])["ControllerSetPath"])
        ent = {e["Name"]: e["FilePath"] for e in cs["RigidBodyEntityNamePathAry"]}
        self.assertEqual(load(files, ent["Body"])["LayerEntity"], "NoHit")
        self.assertEqual(ent["SweepLiftable"], work(SWEEP))  # Object layer: the player's own
        self.assertEqual(report["entities"], ["Body"])

    def test_ground_body_is_the_puppets(self):
        m, files, doc, report = make()
        cs = load(files, load(files, doc["Components"]["PhysicsRef"])["ControllerSetPath"])
        matter = {e["Name"]: e["FilePath"] for e in cs["MatterRigidBodyNamePathAry"]}
        self.assertEqual(report["matter"], ["MainMatterRigidBody", "ClimbMatterRigidBody", "WeightBody"])
        main = load(files, matter["MainMatterRigidBody"])
        self.assertEqual(main, build.npc_matter_body(native_copy._merged(m, MATTER)))  # as the puppet's body
        self.assertEqual(main["$parent"], build.MATTER_NPC_PARENT)
        self.assertNotIn("LayerEntity", main)  # Npc_Default's Character / NPC
        self.assertEqual(main["Shapes"], ["Player_Body"])
        for name in ("ClimbMatterRigidBody", "WeightBody"):
            self.assertIn("CoopNative_Adult_", matter[name])
            body = load(files, matter[name])
            self.assertEqual(body["LayerEntity"], "NoHit")
            self.assertEqual(body["$parent"], PROJECT_BASE)
        self.assertEqual(load(files, matter["WeightBody"])["Mass"], 90.0)
        # the character controller still names the same three bodies
        self.assertEqual([e["Name"] for e in cs["MatterRigidBodyNamePathAry"]],
                         [e["Name"] for e in byml.loads(m[CS])["MatterRigidBodyNamePathAry"]])

    def test_no_ground_body_fails(self):
        m = fake_members()
        cs = byml.loads(m[CS])
        cs["MatterRigidBodyNamePathAry"] = cs["MatterRigidBodyNamePathAry"][1:]
        m[CS] = byml.dumps(cs)
        with self.assertRaises(native_copy.NativeCopyError):
            native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param)

    def test_takes_no_damage(self):
        _, files, doc, _ = make()
        life = load(files, doc["Components"]["LifeRef"])
        self.assertIn("CoopNative_Adult_", life["DamageParameters"])
        d = load(files, life["DamageParameters"])
        ext, internal = d["ExternalDamageParameters"], d["InternalDamageParameters"]
        self.assertEqual(set(ext["DamageRates"].values()), {0.0})
        self.assertTrue(ext["IsForbidInstaKill"])
        self.assertEqual(ext["GuardableAngleMaxDeg"], 120.0)  # an angle, not an amount
        self.assertEqual(ext["HammerShockwaveDamageParameters"], {"Damage": 0, "IsEnable": False})
        self.assertEqual(ext["ImpulseDamageParameters"]["IntensitySmashDamage"], 0)
        fall = internal["FallDamageParameters"]
        self.assertEqual((fall["FallDamageMin"], fall["FallDamagePerMeter"], fall["FallDamageHighPerMeter"]),
                         (0, 0.0, 0.0))
        self.assertEqual((fall["FallDamageStartHeight"], fall["FallDamageHighStart"], fall["FallDamageInstaKillHeight"]),
                         (10.0, 20.0, -1.0))
        self.assertIsInstance(fall["FallDamageMin"], int)
        for key in ("BurnDamageParameters", "LavaDamageParameters", "UnderwaterDamageParameters"):
            self.assertEqual(set(internal[key].values()), {0}, key)
        self.assertEqual(d["DamageCalculatorExtensionType"], byml.UInt(145979025))

    def test_never_dies_on_its_own(self):
        _, files, doc, report = make()
        death = load(files, doc["Components"]["DeathRef"])
        self.assertIn("DeathRef", report["components"])
        self.assertEqual(death["$parent"], "Work/Component/DeathParam/Default.game__component__DeathParam.gyml")
        self.assertEqual(build.ref_to_member(death["DeathProcedures"]), native_copy.NATIVE_DEATH_TABLE)
        # the romfs's own Player table (System/CombinationDataTableData), three of its rows
        table = {"CellList": {
            "LifeDepleted___Data": {"$type": "game__death__DeathReasonProceduresCell", "ColumnKey": "Data",
                                    "DeathProcedure": byml.UInt(1645062411), "IsDropItem": False,
                                    "IsIgnoreThisDeathReason": False, "RowKey": "LifeDepleted"},
            "SideCrushed___Data": {"$type": "game__death__DeathReasonProceduresCell", "ColumnKey": "Data",
                                   "DeathProcedure": byml.UInt(1645062411), "RowKey": "SideCrushed"},
            "AI___Data": {"$type": "game__death__DeathReasonProceduresCell", "ColumnKey": "Data",
                          "IsIgnoreThisDeathReason": True, "RowKey": "AI"}},
            "TableType": "Work/System/CombinationDataTable/game__death__DeathReasonProcedures.pp__CombinationDataTable.gyml"}
        out = native_copy.native_death_table(table)
        self.assertEqual(out["TableType"], table["TableType"])
        self.assertEqual(set(out["CellList"]), set(table["CellList"]))
        for key, cell in out["CellList"].items():
            self.assertTrue(cell["IsIgnoreThisDeathReason"], key)
            self.assertNotIn("DeathProcedure", cell)
            self.assertEqual(cell["RowKey"], table["CellList"][key]["RowKey"])
        self.assertFalse(out["CellList"]["LifeDepleted___Data"]["IsDropItem"])

    def test_other_death_table_fails(self):
        m = fake_members()
        m[DEATH] = byml.dumps({"DeathProcedures": "Work/System/CombinationDataTableData/Default_game__death__"
                                                  "DeathReasonProcedures.pp__CombinationDataTableData.gyml"})
        with self.assertRaises(native_copy.NativeCopyError):
            native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param)

    def test_game_files_unchanged(self):
        m, files, _, _ = make()
        for path in (FOR_AREA, TGT, RECEIPT, CS, PHYS, LIFE_P, MATTER, CLIMB, WEIGHT, DAMAGE, DEATH):
            if path in files:
                self.assertEqual(files[path], m[path])

    def test_life_off_the_save(self):
        _, files, doc, _ = make()
        life = load(files, doc["Components"]["LifeRef"])
        self.assertEqual(life["$parent"], "Work/Component/LifeParam/Default.game__component__LifeParam.gyml")
        params = load(files, life["LifeParameters"])
        self.assertNotIn("LifeGameDataSyncParam", params)
        self.assertEqual(params["MaxLife"], 12)

    def test_emitter_as_the_puppet(self):
        m, files, doc, _ = make()
        em = load(files, doc["Components"]["PerceptionEmitterRef"])
        path, data, _ = build.puppet_emitter(m, EMIT, "CoopPuppet_Adult")  # the puppet's own emitter
        self.assertEqual(em, byml.loads(data))
        self.assertTrue(em["IsResidentEmitter"])
        self.assertEqual(em["SubLayerSensor"], "PerceptionPlayer")
        self.assertNotIn("AdvancedEmitters", em)
        self.assertFalse(hasattr(native_copy, "EMITTER_DROP"))  # one source: build.EMITTER_DROP
        self.assertEqual(doc["Components"]["AffiliationRef"], "?" + AFF)  # the player's, as the puppet's

    def test_receiver_and_tracker_guarded(self):
        # design-copy-pack-guards-0142 phase 1: own files that differ from the player's only in the named keys.
        for pvp in (False, True):
            with self.subTest(pvp=pvp):
                m, files, doc, report = make(pvp)
                name = native_copy.native_name("Adult", pvp=pvp)
                for key, src, off in (("AttentionReceiverRef", RECEIVER, {"IsDoActionUITarget"}),
                                      ("VolumeStatsUserRef", VSTATS, {"IsSetDungeonRoomID"})):
                    ref = doc["Components"][key]
                    self.assertEqual(build.ref_to_member(ref), native_copy._own_path(src, name))
                    own, game = load(files, ref), byml.loads(m[src])
                    self.assertEqual(set(own), set(game))
                    self.assertEqual({k for k in own if own[k] != game[k]}, off)
                    self.assertTrue(all(own[k] is False for k in off))
                    self.assertIn(key, report["components"])
                    self.assertTrue(src not in files or files[src] == m[src])  # the player's file untouched

    def test_receiver_key_set_when_inherited(self):
        # A player file that leaves the key to its $parent: the copy still sets it false (never the parent's true).
        m = fake_members()
        doc = byml.loads(m[RECEIVER])
        del doc["IsDoActionUITarget"]
        m[RECEIVER] = byml.dumps(doc)
        files, out, _ = native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param)
        self.assertIs(load(files, out["Components"]["AttentionReceiverRef"])["IsDoActionUITarget"], False)

    def test_no_receiver_component_left_alone(self):
        m = fake_members()
        base = byml.loads(m[BASE])
        del base["Components"]["AttentionReceiverRef"], base["Components"]["VolumeStatsUserRef"]
        m[BASE] = byml.dumps(base)
        _, out, report = native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param)
        self.assertNotIn("AttentionReceiverRef", out["Components"])
        self.assertNotIn("VolumeStatsUserRef", report["components"])

    def test_receiver_not_in_pack_fails(self):
        for path in (RECEIVER, VSTATS):
            m = fake_members()
            del m[path]
            with self.assertRaises(native_copy.NativeCopyError):
                native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param)

    def test_missing_piece_fails(self):
        m = fake_members()
        del m[LIFE]
        with self.assertRaises(native_copy.NativeCopyError):
            native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param)

    def test_grown_files_get_room(self):
        # rc17 (crash-age-0130): an own file longer than the game's one it is made from (the ControllerSet with
        # the copy's longer sensor and body paths) gets room above the game's entry, the way add_native_copies
        # sizes it; on the game's entry alone the first adult copy crashed GeneralFormatAsync_.
        from puppet_pack import rstb
        m, files, _, _ = make()
        name = native_copy.native_name("Adult")
        table = rstb.Rstb(by_name={p: 5000 + 2 * len(d) for p, d in m.items()})
        grown = 0
        for path, data in files.items():
            if not path.split("/")[-1].startswith(name + "_"):
                continue
            game = path.replace(name + "_", "", 1)
            chain = build.chain_paths(m, game)
            entry = native_copy._entry(table, m, chain, data, build.PACK_SIZE_MARGIN)
            held = sum(len(m[p]) for p in chain if p in m)
            base = sum(table.get(p) or 0 for p in chain)
            if len(data) > held:
                grown += 1
                self.assertEqual(entry, base + 2 * (len(data) - held) + build.PACK_SIZE_MARGIN, path)
            else:
                self.assertEqual(entry, max(base, len(data) + build.PACK_SIZE_MARGIN), path)
        self.assertGreater(grown, 0)  # the fake pack's ControllerSet grows, as the real one does
        # The loose death table (no pack members): its game entry, or its bytes and the margin.
        self.assertEqual(native_copy._entry(rstb.Rstb(by_name={"a": 9000}), None, ["a"], b"x" * 10, 0x1000), 9000)

    def test_info_row(self):
        row = native_copy.native_info_row({"__RowId": "Player_Adult", "ActorName": "x", "InstanceHeapSize": 5}, "Adult")
        self.assertEqual(row, {"__RowId": "CoopNative_Adult", "InstanceHeapSize": 5})
        # R1: a pack made with the Character Select mod names the copy's own Link project in the row too.
        row = native_copy.native_info_row({"__RowId": "Player_Adult", "ModelProjectName": "Player_Adult"}, "Adult",
                                          project="CoopLink_Adult")
        self.assertEqual(row, {"__RowId": "CoopNative_Adult", "ModelProjectName": "CoopLink_Adult"})
        # fix-puppet-voices-0152: the sound list its puppet names, not the player's (the hook gives that the viewer's voice).
        src = {"__RowId": "Player_Adult", "SLinkUserName": "Player_Adult"}
        self.assertEqual(native_copy.native_info_row(src, "Adult", sound_list="Player_Adult_V07")["SLinkUserName"],
                         "Player_Adult_V07")
        self.assertEqual(native_copy.native_info_row(src, "Adult")["SLinkUserName"], "Player_Adult")
        self.assertEqual(src["SLinkUserName"], "Player_Adult")

    def _add(self, projects, characters=None, members=None, made_names=None, game=None, pvp=False,
             attention_members=None, own_steps=False, sound_lists=None):
        made_names = made_names or ("CoopNative_Adult",) + (("CoopNative_Adult_Pvp",) if pvp else ())
        # add_native_copies over a made-up romfs (one age, no compression): its pack, rows and size table.
        import tempfile

        class Dicts:
            def decompress(self, data):
                return data

            def compress(self, data, _name=None):
                return data

        class Table:
            def __init__(self):
                self.rows = {}

            def get(self, path):
                return self.rows.get(path)

            def add_new(self, path, size):
                self.rows[path] = size
        romfs = tempfile.mkdtemp()
        out = tempfile.mkdtemp()
        os.makedirs(os.path.join(romfs, "Pack", "Actor"))
        with open(os.path.join(romfs, "Pack", "Actor", "Player_Adult.pack.zs"), "wb") as f:
            f.write(build.sarc.write(members or fake_members()))
        death = os.path.join(romfs, *native_copy.PLAYER_DEATH_TABLE.split("/"))
        os.makedirs(os.path.dirname(death))
        with open(death, "wb") as f:
            f.write(byml.dumps({"CellList": {"AI___Data": {"RowKey": "AI"}}, "TableType": "x"}))
        new_ai, new_gai, table = [], [], Table()
        table.rows.update(game or {})
        made = native_copy.add_native_copies(
            romfs, out, Dicts(), table, {"Player_Adult": {"__RowId": "Player_Adult", "ModelProjectName": "Player_Adult"}},
            new_ai, new_gai, log=lambda *_: None, projects=projects, characters=characters,
            pvp_clients=CLIENTS if pvp else None,
            client_chains={build._client_src(c): [build._client_src(c), "Attention/ClientParam/Base.bgyml"]
                           for c in CLIENTS} if pvp else None, attention_members=attention_members, own_steps=own_steps,
            sound_lists=sound_lists)
        self.rows = {r["__RowId"]: r for r in new_ai}
        self.assertEqual([c["actor"] for c in made], list(made_names))
        self.made, self.out = made, out  # row 707 phase 2: every copy's pack is read back
        self.assertEqual([r["__RowId"] for r in new_ai], list(made_names))
        self.assertEqual([r["__RowId"] for r in new_gai], list(made_names))
        name = made_names[-1]
        with open(os.path.join(out, "Pack", "Actor", f"{name}.pack.zs"), "rb") as f:
            files = build.sarc.read(f.read())
        doc = byml.loads(files[build.actor_param_path(name)])
        return files, doc, new_ai[-1], table

    def test_link_project_r1(self):
        # R1 (g4-charsel-native): the Character Select hook gives the project Player_<Age> the VIEWER's pick, so in a
        # pack made with the mod the copy names the game's Link model under its own project.
        files, doc, row, table = self._add({"Adult": "CoopLink_Adult"})
        info = load(files, doc["Components"]["ModelInfoRef"])
        self.assertEqual(info, {"FmdbName": "Player_Adult", "ModelProjectName": "CoopLink_Adult"})
        self.assertEqual(row["ModelProjectName"], "CoopLink_Adult")
        self.assertIsNotNone(table.get(build.ref_to_member(doc["Components"]["ModelInfoRef"])))

    def test_link_project_model_info_has_the_players_room(self):
        # forms-pick-342: the copy's own ModelInfo (R1) was sized as its 124 bytes and 4 KB (4220), where the game's
        # ModelInfo entries run ~5.2 KB over the file: the rc17d game dropped every CoopNative create. It gets the
        # entry of the player's ModelInfo it stands in for (the dump romfs: Player's 9440), as the colour puppets do.
        files, doc, _, table = self._add({"Adult": "CoopLink_Adult"}, game={MODEL: 9440})
        own = build.ref_to_member(doc["Components"]["ModelInfoRef"])
        self.assertNotEqual(own, MODEL)
        self.assertGreaterEqual(table.get(own), 9440)

    def test_sound_lists(self):
        # fix-puppet-voices-0152 (owner rc4: "The voice is always link"): a real Player copy and its PvP twin name the
        # sound list of their character, Link's copies the list the mod's hook leaves alone; no voice lists: the player's.
        chars = {"Adult": [{"file": 5, "project": "Player_Adult_C005", "params": {}, "sound_list": "Player_Adult_V07"}]}
        names = ("CoopNative_Adult", "CoopNative_Adult_Pvp", "CoopNative_Adult_C005", "CoopNative_Adult_C005_Pvp")
        self._add({"Adult": "CoopLink_Adult"}, chars, self._character_members(), names, pvp=True,
                  sound_lists={"Adult": "CoopPuppet_Adult"})
        want = dict(zip(names, ("CoopPuppet_Adult",) * 2 + ("Player_Adult_V07",) * 2))
        self.assertEqual({n: r.get("SLinkUserName") for n, r in self.rows.items()}, want)
        self.assertEqual({c["actor"]: c["sound_list"] for c in self.made}, want)
        del chars["Adult"][0]["sound_list"]
        self._add({"Adult": "CoopLink_Adult"}, chars, self._character_members(), names, pvp=True)
        self.assertFalse(any("SLinkUserName" in r for r in self.rows.values()))
        self.assertFalse(any("sound_list" in c for c in self.made))

    def test_no_mod_keeps_the_players_project(self):
        files, doc, row, _ = self._add(None)
        self.assertEqual(doc["Components"]["ModelInfoRef"], "?" + MODEL)
        self.assertEqual(row["ModelProjectName"], "Player_Adult")

    # G4 (g4-charsel-step2): a Character Select character's real Player, CoopNative_<Age>_C<nnn>.
    def test_character_name(self):
        self.assertEqual(native_copy.native_name("Adult", 5), "CoopNative_Adult_C005")
        self.assertEqual(native_copy.native_name("Child", 120), "CoopNative_Child_C120")

    def _character_members(self):
        m = fake_members()
        base = byml.loads(m[BASE])
        base["Components"]["AnimationRef"] = "?" + ANIM
        m[BASE] = byml.dumps(base)
        m[ANIM] = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player_Adult_04_Animation"}]})
        cs = byml.loads(m[CS])
        cs["Cloth"] = "Work/Phive/Cloth/Player.phcl"
        cs["ClothList"] = [{"Name": "Hat", "Path": "Work/Phive/Cloth/Player_Adult.phcl"}, "x"]
        m[CS] = byml.dumps(cs)
        return m

    def test_character_copy(self):
        # Its model project (the mod's model, never redirected), its own AnimationParam, its cloth, its heaps; the
        # Link copy is made first and keeps Link's.
        mine = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player_Adult_04_Animation_C005"}]})
        chars = {"Adult": [{"file": 5, "project": "Player_Adult_C005", "params": {ANIM: mine},
                            "cloth_path": "Work/Phive/Cloth/Player_Adult_CAF.phcl",
                            "heaps": {"InstanceHeapSize": 9000000, "PreActorRenderInfoHeapSize": 3}}]}
        files, doc, row, table = self._add({"Adult": "CoopLink_Adult"}, chars, self._character_members(),
                                           ("CoopNative_Adult", "CoopNative_Adult_C005"))
        info = load(files, doc["Components"]["ModelInfoRef"])
        self.assertEqual(info, {"FmdbName": "Player_Adult", "ModelProjectName": "Player_Adult_C005"})
        self.assertEqual(row["ModelProjectName"], "Player_Adult_C005")
        self.assertEqual(row["InstanceHeapSize"], 9000000)
        self.assertEqual(row["PreActorRenderInfoHeapSize"], 3)
        self.assertEqual(files[ANIM], mine)
        phys = load(files, doc["Components"]["PhysicsRef"])
        cs = byml.loads(files[build.ref_to_member(phys["ControllerSetPath"])])
        self.assertEqual(cs["ClothList"], [{"Name": "Hat", "Path": "Work/Phive/Cloth/Player_Adult_CAF.phcl"}, "x"])
        # its own params are its own files, each with a size-table entry; the Link copy's are not touched
        own = [p for p in files if p.split("/")[-1].startswith("CoopNative_Adult_C005_")]
        self.assertTrue(own)
        for p in own:
            self.assertIsNotNone(table.get(p), p)
        self.assertFalse([p for p in files if p.split("/")[-1].startswith("CoopNative_Adult_Player")])

    # Row 707 phase 2 (design-fix-coop-sfx-dropout, design-fix-510 F1): the player's footstep param as the romfs has it
    # (Player_<Age> -> $parent Player); the copy's own file is the puppet's (build.puppet_footstep).
    FS = "Component/SoundFootStepParam/Player_Adult.game__component__SoundFootStepParam.bgyml"
    FS_BASE = "Component/SoundFootStepParam/Player.game__component__SoundFootStepParam.bgyml"

    def _step_members(self, m):
        base = byml.loads(m[BASE])
        base["Components"]["SoundFootStepRef"] = "?" + self.FS
        m[BASE] = byml.dumps(base)
        m[self.FS_BASE] = byml.dumps({"IsUseRayCast": True, "ProcType": byml.UInt(1)})
        m[self.FS] = byml.dumps({"$parent": work(self.FS_BASE), "LandInterval": 5.0})
        return m

    def test_own_footstep_param(self):
        m = self._step_members(fake_members())
        files, doc, report = native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param,
                                                           footstep=build.puppet_footstep)
        own = "Component/SoundFootStepParam/CoopNative_Adult.game__component__SoundFootStepParam.bgyml"
        self.assertEqual(doc["Components"]["SoundFootStepRef"], "?" + own)
        self.assertEqual(byml.loads(files[own]), {"$parent": work(self.FS), **build.FOOTSTEP_OVERRIDES})
        self.assertIn(self.FS, files)  # its $parent and that one's stay in the pack
        self.assertIn(self.FS_BASE, files)
        self.assertIn("SoundFootStepRef", report["components"])
        self.assertEqual(report["footstep"], {own: self.FS})

    def test_player_footsteps_keep_the_players_file(self):
        # --player-footsteps / --no-sound (footstep None): the copy is the one made before phase 2.
        m = self._step_members(fake_members())
        files, doc, report = native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param)
        self.assertEqual(doc["Components"]["SoundFootStepRef"], "?" + self.FS)
        self.assertFalse([p for p in files if p.split("/")[-1].startswith("CoopNative_Adult.")])
        self.assertNotIn("footstep", report)
        self.assertNotIn("SoundFootStepRef", report["components"])

    def test_own_footstep_param_every_copy_name(self):
        # Link's copy, its _Pvp twin, a character's copy and that one's _Pvp twin: each its own file with the
        # puppet's three changes, its ref, and a size-table entry as the puppet's (the player's file's room).
        mine = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player_Adult_04_Animation_C005"}]})
        chars = {"Adult": [{"file": 5, "project": "Player_Adult_C005", "params": {ANIM: mine},
                            "cloth_path": "Work/Phive/Cloth/Player_Adult_CAF.phcl", "heaps": {}}]}
        names = ("CoopNative_Adult", "CoopNative_Adult_Pvp", "CoopNative_Adult_C005", "CoopNative_Adult_C005_Pvp")
        m = self._step_members(self._character_members())
        _, _, _, table = self._add({"Adult": "CoopLink_Adult"}, chars, m, names, game={self.FS: 5584}, pvp=True,
                                   own_steps=True)
        for entry in self.made:
            name = entry["actor"]
            with open(os.path.join(self.out, "Pack", "Actor", f"{name}.pack.zs"), "rb") as f:
                files = build.sarc.read(f.read())
            doc = byml.loads(files[build.actor_param_path(name)])
            own = build.footstep_path(name)
            self.assertEqual(doc["Components"]["SoundFootStepRef"], "?" + own, name)
            self.assertEqual(byml.loads(files[own]), {"$parent": work(self.FS), **build.FOOTSTEP_OVERRIDES}, name)
            size = 5584 + max(0, len(files[own]) - len(m[self.FS]))
            self.assertEqual(table.get(own), max(size, len(files[own]) + build.PACK_SIZE_MARGIN), name)
            self.assertEqual(entry["footstep"], {"param": own, "size": table.get(own)}, name)

    def test_own_footstep_param_off_keeps_every_copy(self):
        m = self._step_members(fake_members())
        _, doc, _, table = self._add(None, members=m, game={self.FS: 5584})
        self.assertEqual(doc["Components"]["SoundFootStepRef"], "?" + self.FS)
        self.assertIsNone(table.get(build.footstep_path("CoopNative_Adult")))
        self.assertNotIn("footstep", self.made[0])

    def test_character_copy_keeps_the_heap_when_bigger(self):
        row = native_copy.native_info_row({"__RowId": "Player_Adult", "InstanceHeapSize": 50}, "Adult",
                                          project="Player_Adult_C001", file=1, heaps={"InstanceHeapSize": 7})
        self.assertEqual(row, {"__RowId": "CoopNative_Adult_C001", "InstanceHeapSize": 50,
                               "ModelProjectName": "Player_Adult_C001"})

    def test_character_without_a_cloth_list_is_left_out(self):
        # No ClothList path to put the character's cloth on: that character is left out (its puppet), Link's stays.
        chars = {"Adult": [{"file": 5, "project": "Player_Adult_C005", "params": {},
                            "cloth_path": "Work/Phive/Cloth/Player_Adult_CAF.phcl", "heaps": {}}]}
        self._add(None, chars)

    def test_character_cloth_left_as_links_without_a_cloth_file(self):
        m = self._character_members()
        files, doc, _ = native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param,
                                                      file=7)[0:3]
        phys = load(files, doc["Components"]["PhysicsRef"])
        cs = byml.loads(files[build.ref_to_member(phys["ControllerSetPath"])])
        self.assertEqual(cs["ClothList"][0]["Path"], "Work/Phive/Cloth/Player_Adult.phcl")
        self.assertTrue(build.ref_to_member(phys["ControllerSetPath"]).split("/")[-1].startswith("CoopNative_Adult_C007_"))

    def test_character_copy_pvp_twin(self):
        # g4-charsel-step2-r: PvP is on by default (rc17), and the module shows a PvP player's character as
        # CoopNative_<Age>_C<nnn>_Pvp (CoopPvpNative::PvpActor of the character's real Player). In a --puppet-pvp pack
        # each character copy gets that twin after it: the character's model, clips, cloth and heaps, plus the
        # twin's Tgt sensor, damage rates, attention sender and AttackParam rows.
        mine = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player_Adult_04_Animation_C005"}]})
        chars = {"Adult": [{"file": 5, "project": "Player_Adult_C005", "params": {ANIM: mine},
                            "cloth_path": "Work/Phive/Cloth/Player_Adult_CAF.phcl",
                            "heaps": {"InstanceHeapSize": 9000000}}]}
        files, doc, row, table = self._add(
            {"Adult": "CoopLink_Adult"}, chars, self._character_members(),
            ("CoopNative_Adult", "CoopNative_Adult_Pvp", "CoopNative_Adult_C005", "CoopNative_Adult_C005_Pvp"),
            pvp=True)
        self.assertEqual(row["__RowId"], "CoopNative_Adult_C005_Pvp")
        self.assertEqual(row["ModelProjectName"], "Player_Adult_C005")
        self.assertEqual(row["InstanceHeapSize"], 9000000)
        self.assertEqual(load(files, doc["Components"]["ModelInfoRef"])["ModelProjectName"], "Player_Adult_C005")
        self.assertEqual(files[ANIM], mine)
        phys = load(files, doc["Components"]["PhysicsRef"])
        cs = byml.loads(files[build.ref_to_member(phys["ControllerSetPath"])])
        self.assertEqual(cs["ClothList"][0]["Path"], "Work/Phive/Cloth/Player_Adult_CAF.phcl")
        sender = build.ref_to_member(doc["Components"]["AttentionSenderRef"])
        self.assertTrue(sender.split("/")[-1].startswith("CoopNative_Adult_C005_Pvp"), sender)
        self.assertIsNotNone(table.get(sender))
        self.assertIn(ATTACK, files)



class NativePvpTwinTest(unittest.TestCase):
    """rc17 (native-pvp-0130): PvP on by default made every copy the puppet's _Pvp one (Planner::NativeKept); the
    native copy's PvP twin CoopNative_<Age>_Pvp has what the puppet's _Pvp copy has (build.add_pvp)."""

    def cs(self, files, doc):
        return load(files, load(files, doc["Components"]["PhysicsRef"])["ControllerSetPath"])

    def test_name(self):
        self.assertEqual(native_copy.native_name("Child", pvp=True), "CoopNative_Child_Pvp")
        self.assertEqual(native_copy.PVP_SUFFIX, build.PVP_SUFFIX)
        self.assertEqual(native_copy.native_name("Adult", pvp=True), build.pvp_name(native_copy.native_name("Adult")))
        self.assertEqual(native_copy.native_name("Adult", 5, pvp=True), "CoopNative_Adult_C005_Pvp")

    def test_plain_copy_unchanged(self):
        _, plain, doc, _ = make()
        self.assertNotIn("AttentionSenderRef", doc["Components"])
        self.assertFalse(any(p.startswith(build.ATTACK_PARAM_DIR) for p in plain))

    def test_keeps_the_players_tgt_only(self):
        _, files, doc, report = make(pvp=True)
        cs = self.cs(files, doc)
        sensors = {e["Name"]: e["FilePath"] for e in cs["RigidBodySensorNamePathAry"]}
        # Row 383: the player's target on an enemy's layer and mask (PhiveConfig: PlayerAttack never hits Player)
        self.assertIn("CoopNative_Adult_Pvp_Tgt_Player_Tgt_Body", sensors["Body_Tgt"])
        tgt = load(files, sensors["Body_Tgt"])
        self.assertEqual((tgt["LayerSensor"], tgt["EnableLayerHitMask"]), ("Enemy", "EnemyReceipt"))
        self.assertEqual(tgt["ShapeName"], "Player_Tgt_Body")
        self.assertNotIn("EnableSubLayerHitMask", tgt)
        self.assertEqual(report["sensors"], ["ForArea", "Punch_L"])
        for name in ("ForArea", "Punch_L"):
            self.assertIn("CoopNative_Adult_Pvp_", sensors[name])
            self.assertEqual(load(files, sensors[name])["LayerSensor"], "NoHit")
        cols = {e["Name"]: e["FilePath"] for e in cs["CColSensorNamePathAry"]}
        self.assertIn("CoopNative_Adult_Pvp_Tgt_PlayerReceipt", cols["Tgt"])
        self.assertEqual(load(files, cols["Tgt"])["LayerHitMask"], "EnemyReceipt")
        self.assertEqual(report["pvp_target"], sorted(p for p in files if "CoopNative_Adult_Pvp_Tgt_" in p
                                                      and ("Tgt_Body" in p or "PlayerReceipt" in p)))
        self.assertEqual(load(files, cols["ForArea"])["LayerHitMask"], "NoHit")
        ent = {e["Name"]: e["FilePath"] for e in cs["RigidBodyEntityNamePathAry"]}
        self.assertEqual(load(files, ent["Body"])["LayerEntity"], "NoHit")  # as the plain copy

    def test_own_position_calculator(self):
        # pvp-aim-pos: the twin's own calculator (adult: Navi Skl_Root + 1.75, cursor + 1.875, camera at Root + 1.2);
        # the plain copy keeps the player's.
        _, files, doc, report = make(pvp=True)
        ref = doc["Components"]["ActorPositionCalculatorRef"]
        self.assertTrue(ref[1:].split("/")[-1].startswith("CoopNative_Adult_Pvp_Player"), ref)
        calc = load(files, ref)
        self.assertEqual((calc["NaviPosBone"], calc["NaviPosYOffset"]), ("Skl_Root", 1.75))
        self.assertEqual((calc["NextAttentionPosBone"], calc["NextAttentionPosYOffset"]), ("Skl_Root", 1.875))
        self.assertEqual((calc["LockOnCameraLookPosBone"], round(calc["LockOnCameraLookPosOffset"]["Y"], 6)), ("Root", 1.2))
        self.assertEqual(calc["ActorPositionData"], [{"BoneName": "Skl_Root"}])   # the parent's merged in
        self.assertIn("ActorPositionCalculatorRef", report["components"])
        _, _, plain, _ = make()
        self.assertEqual(plain["Components"]["ActorPositionCalculatorRef"], "?" + CALC)

    def test_own_navi_param(self):
        # Row 481 phase 2 (design-row481 P2-A, U4 N2): Navi rests over the twin's head. The twin carries Player_<age>'s
        # table (the real Link's): it gets an own cut copy ($parent kept, only NaviAttentionParam added) naming its
        # own param; the player's table is never changed and the plain copy keeps it.
        m, files, doc, report = make(pvp=True)
        own = build.ref_to_member(doc["Components"]["GameParameterTableRef"])
        self.assertEqual(own, native_copy._own_path(GPT, "CoopNative_Adult_Pvp"))
        table = byml.loads(files[own])
        navi_path = "GameParameter/NaviAttentionParam/CoopNative_Adult_Pvp.game__navi__NaviAttentionParam.bgyml"
        self.assertEqual(table, {"$parent": work(GPT_BASE), "Category": "GameParameterTableDefault",
                                 "Components": {"ImpactIntensityParam": "?GameParameter/I/Player.bgyml",
                                                "NaviAttentionParam": "?" + navi_path}})
        self.assertEqual(files[navi_path], build.pvp_navi_param("CoopNative_Adult_Pvp")[1])
        self.assertEqual(sorted(byml.loads(files[navi_path])), ["AtArrivedDistance", "CenterPosOffset"])  # (U5)
        self.assertEqual((files[GPT], files[GPT_BASE]), (m[GPT], m[GPT_BASE]))   # the player's, byte for byte
        self.assertIn("GameParameterTableRef", report["components"])
        _, plain_files, plain, _ = make()
        self.assertEqual(plain["Components"]["GameParameterTableRef"], "?" + GPT)
        self.assertFalse([p for p in plain_files if "NaviAttentionParam" in p])
        # A table ref not in the pack: the twin is left out (as every other missing piece), never a half twin.
        m = fake_members()
        del m[GPT]
        with self.assertRaises(native_copy.NativeCopyError):
            native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param, CLIENTS)

    def test_damage_rates_kept_internal_zero(self):
        _, files, doc, _ = make(pvp=True)
        life = load(files, doc["Components"]["LifeRef"])
        self.assertIn("CoopNative_Adult_Pvp_", life["DamageParameters"])
        self.assertNotIn("LifeGameDataSyncParam", load(files, life["LifeParameters"]))
        d = load(files, life["DamageParameters"])
        ext, internal = d["ExternalDamageParameters"], d["InternalDamageParameters"]
        self.assertEqual(set(ext["DamageRates"].values()), {1.0})
        self.assertTrue(ext["IsForbidInstaKill"])
        self.assertEqual(internal["FallDamageParameters"]["FallDamageMin"], 0)
        self.assertEqual(internal["LavaDamageParameters"]["Damage"], 0)
        death = load(files, doc["Components"]["DeathRef"])
        self.assertEqual(build.ref_to_member(death["DeathProcedures"]), native_copy.NATIVE_DEATH_TABLE)

    def test_lock_on_sender_and_attack_rows(self):
        _, files, doc, report = make(pvp=True)
        sender_path, clients = build.attention_paths("CoopNative_Adult_Pvp")
        self.assertEqual(doc["Components"]["AttentionSenderRef"], "?" + sender_path)
        sender = byml.loads(files[sender_path])
        self.assertEqual(sender["ClientList"], [build._work_ref(clients[c]) for c in build.ATTENTION_CLIENTS])
        for c, path in clients.items():
            self.assertEqual(byml.loads(files[path]), CLIENTS[c])
            self.assertEqual(report["attention"][path], build._client_src(c))
        self.assertIn(ATTACK, files)
        for key, ref in (("SensorHitRef", SENSOR_HIT), ("TargetRef", TARGET)):
            self.assertEqual(doc["Components"][key], "?" + ref)  # the player's own (a real Player)

    def test_enemy_hit_effect(self):
        """Row 383: a hit on the twin plays an enemy's hit effect and sound (the slash), not Link's hurt flash:
        its own ReactionParam, the player's with HitSetting IsFollowAffiliation false on the user "Enemy"."""
        _, files, doc, report = make(pvp=True)
        ref = doc["Components"]["ReactionRef"]
        self.assertEqual(ref, "?" + native_copy._own_path(REACTION, "CoopNative_Adult_Pvp"))
        react = load(files, ref)
        self.assertEqual(react["x"], 2)  # the player's own params kept
        self.assertEqual(react["ExtendedSettings"]["HitSetting"],
                         {"$type": "game__reaction__HitSettingParam", "IsFollowAffiliation": False,
                          "HitReactionUserNameEffect": "Enemy", "HitReactionUserNameSound": "Enemy"})
        self.assertIn("ReactionRef", report["components"])
        self.assertEqual(byml.loads(files[REACTION]), {"x": 2})  # the player's own file untouched
        _, plain, pdoc, _ = make()
        self.assertEqual(pdoc["Components"]["ReactionRef"], "?" + REACTION)  # plain copy: the player's

    def test_enemy_hit_effect_keeps_the_players_hit_setting(self):
        m = fake_members()
        m[REACTION] = byml.dumps({"ExtendedSettings": {"HitSetting": {"$type": "game__reaction__HitSettingParam",
                                                                       "IgnoreGuardResult": False}},
                                  "OverwritePropertiesSound": [{"OverwriteValue": "Player"}]})
        doc = native_copy.pvp_reaction(m, REACTION)
        self.assertFalse(doc["ExtendedSettings"]["HitSetting"]["IgnoreGuardResult"])
        self.assertEqual(doc["ExtendedSettings"]["HitSetting"]["HitReactionUserNameEffect"], "Enemy")
        self.assertEqual(doc["OverwritePropertiesSound"], [{"OverwriteValue": "Player"}])
        m[REACTION] = byml.dumps({"ExtendedSettings": {"HitSetting": {"$type": "other__Param"}}})
        with self.assertRaises(native_copy.NativeCopyError):
            native_copy.pvp_reaction(m, REACTION)

    def test_missing_piece_fails(self):
        for drop in ("ReactionRef", "TargetRef"):
            m = fake_members()
            base = byml.loads(m[BASE])
            del base["Components"][drop]
            m[BASE] = byml.dumps(base)
            with self.assertRaises(native_copy.NativeCopyError):
                native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param, CLIENTS)
        m = fake_members()
        cs = byml.loads(m[CS])
        cs["RigidBodySensorNamePathAry"] = cs["RigidBodySensorNamePathAry"][1:]  # no Body_Tgt
        m[CS] = byml.dumps(cs)
        with self.assertRaises(native_copy.NativeCopyError):
            native_copy.build_native_copy(m, "Adult", build.collect_members, build.flatten_actor_param, CLIENTS)
        with self.assertRaises(native_copy.NativeCopyError):
            native_copy.build_native_copy(fake_members(), "Adult", build.collect_members,
                                          build.flatten_actor_param, {"LockOn": {}})

    def test_added_beside_the_plain_copy_with_room(self):
        # B #203: its own files get the room of the game files they are cut from (chain_entry), never file + 4 KB
        # (forms-pick-342: the game dropped every create of a copy whose params were sized so).
        lock_on = build._client_src("LockOn")
        game = {lock_on: 6000, "Attention/ClientParam/Base.bgyml": 3000, LIFE: 7000, DAMAGE: 9000}
        files, doc, row, table = NativeCopyTest._add(self, None, game=game, pvp=True)
        self.assertEqual(row["__RowId"], "CoopNative_Adult_Pvp")
        _, clients = build.attention_paths("CoopNative_Adult_Pvp")
        self.assertGreaterEqual(table.get(clients["LockOn"]), 9000)
        life_own = build.ref_to_member(doc["Components"]["LifeRef"])
        self.assertGreaterEqual(table.get(life_own), 7000)
        dmg_own = build.ref_to_member(load(files, doc["Components"]["LifeRef"])["DamageParameters"])
        self.assertGreaterEqual(table.get(dmg_own), 9000)
        self.assertIsNotNone(table.get(build.actor_param_path("CoopNative_Adult_Pvp")))
        # Row 481 phase 2: the cut table in the room of the player's table chain, the param in Skulltula's.
        own_gpt = build.ref_to_member(doc["Components"]["GameParameterTableRef"])
        self.assertGreaterEqual(table.get(own_gpt), len(files[own_gpt]) + build.PACK_SIZE_MARGIN)
        navi_path = build.pvp_navi_param("CoopNative_Adult_Pvp")[0]
        self.assertEqual(table.get(navi_path), len(files[navi_path]) + build.PACK_SIZE_MARGIN)  # (no Skulltula here)
        _, _, _, table = NativeCopyTest._add(self, None, game={**game, GPT: 6600, GPT_BASE: 6900,
                                                               build.PVP_NAVI_SIZE_FROM: 5448}, pvp=True)
        self.assertGreaterEqual(table.get(own_gpt), 6600 + 6900)
        self.assertEqual(table.get(navi_path), 5448)

    def test_no_clients_no_twin(self):
        _, _, _, _ = NativeCopyTest._add(self, None)  # (asserts only CoopNative_Adult is made)

    def test_size_guard_every_native_file(self):
        # pack-size-guard: every file of the CoopNative_* packs with an entry (ModelInfo, ActorParam, body, sensors,
        # death table; the PvP twin's attention sender and clients, life and damage) has the room the game gives its
        # kind (size_guard), with the game's files (the player's, Enemy_Amos's EnemyCommon ones) given game-like
        # entries; one shrunk to its bytes and 4 KB fails. With and without Character Select's project, and the twin.
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        from test_size_guard import assert_guarded, game_like
        sender = f"{build.ATTENTION_SENDER_DIR}EnemyCommon{build.ATTENTION_SENDER_SUFFIX}"
        amos = {build._client_src(c): byml.dumps(d) for c, d in CLIENTS.items()}
        amos[sender] = byml.dumps({"ClientList": []})  # (shorter than the twin's: it must get room for the growth)
        game = {"Player_Adult": fake_members(), build.ATTENTION_SOURCE: amos}
        for projects, pvp in (({"Adult": "CoopLink_Adult"}, False), (None, False), (None, True)):
            with self.subTest(projects=projects, pvp=pvp):
                files, doc, _, table = NativeCopyTest._add(self, projects, game=game_like(game).rows, pvp=pvp,
                                                           attention_members=amos)
                name = "CoopNative_Adult_Pvp" if pvp else "CoopNative_Adult"
                want = [build.actor_param_path(name)]
                if projects:
                    want.append(build.ref_to_member(doc["Components"]["ModelInfoRef"]))
                if pvp:
                    s_path, clients = build.attention_paths(name)
                    want += [s_path, *clients.values()]
                self.assertGreaterEqual(assert_guarded(self, game, game_like(game), {name: files}, table, want=want),
                                        len(want))
        # g4-charsel-step2-r2: a character's copy and its PvP twin go through _add_native_pair too: the twin's sender
        # and clients get the same room over ATTENTION_SOURCE's files (attention_members) as Link's twin.
        members = NativeCopyTest._character_members(self)
        mine = byml.dumps({"AnimationResources": [{"ModelProjectName": "Player_Adult_04_Animation_C005"}]})
        chars = {"Adult": [{"file": 5, "project": "Player_Adult_C005", "params": {ANIM: mine},
                            "cloth_path": "Work/Phive/Cloth/Player_Adult_CAF.phcl", "heaps": {}}]}
        game = {"Player_Adult": members, build.ATTENTION_SOURCE: amos}
        rows = game_like(game).rows
        # (the character's AnimationParam keeps the game's path: build.py's character puppets, made before the
        # native copies, already raised that shared entry by the growth, character_param_entry)
        rows[ANIM] = build.character_param_entry(rows[ANIM], members[ANIM], mine)
        name = "CoopNative_Adult_C005_Pvp"
        files, doc, _, table = NativeCopyTest._add(
            self, {"Adult": "CoopLink_Adult"}, chars, members,
            ("CoopNative_Adult", "CoopNative_Adult_Pvp", "CoopNative_Adult_C005", name),
            game=rows, pvp=True, attention_members=amos)
        s_path, clients = build.attention_paths(name)
        want = [build.actor_param_path(name), build.ref_to_member(doc["Components"]["ModelInfoRef"]), s_path,
                *clients.values()]
        self.assertGreaterEqual(assert_guarded(self, game, game_like(game), {name: files}, table, want=want),
                                len(want))


# design-native-copies-uses-0144 U2: the native copy's gear twins, from a small fake sword / shield pack (the romfs's
# own shapes: Weapon_Sword_Kokiri's WeaponAtk + AttackAllReceipt, Weapon_DekuStick's WeaponChemical, Weapon_Shield_*'s
# WeaponTgt + ObjectReceipt from ResidentCommon).
SWORD = "Weapon_Sword_Kokiri"
SHIELD = "Weapon_Shield_Hylian"
W_AP = "Actor/Weapon_Sword_Kokiri.engine__actor__ActorParam.bgyml"
W_PHYS = "Component/Physics/Weapon_Sword_Kokiri.engine__component__PhysicsParam.bgyml"
W_CS = "Phive/ControllerSetParam/Weapon_Sword_Kokiri.phive__ControllerSetParam.bgyml"
W_ATK = "Phive/RigidBodySensorParam/WeaponAtk.phive__RigidBodySensorParam.bgyml"
W_CHEM = "Phive/RigidBodySensorParam/WeaponChemical.phive__RigidBodySensorParam.bgyml"
W_ALL = "Phive/ContactCollectionSensorParam/AttackAllReceipt.phive__ContactCollectionSensorParam.bgyml"
W_CTRL = "Phive/RigidBodyControllerSensorParam/WeaponAtk.phive__RigidBodyControllerSensorParam.bgyml"
W_BODY = "Phive/RigidBodyEntityParam/Weapon_Sword_Kokiri.phive__RigidBodyEntityParam.bgyml"
S_AP = "Actor/Weapon_Shield_Hylian.engine__actor__ActorParam.bgyml"
S_PHYS = "Component/Physics/Weapon_Shield_Hylian.engine__component__PhysicsParam.bgyml"
S_CS = "Phive/ControllerSetParam/Weapon_Shield_Hylian.phive__ControllerSetParam.bgyml"
S_TGT = "Phive/RigidBodySensorParam/WeaponTgt.phive__RigidBodySensorParam.bgyml"
OBJ_RECEIPT = "Phive/ContactCollectionSensorParam/ObjectReceipt.phive__ContactCollectionSensorParam.bgyml"
PHYS_BASE = "Work/Component/Physics/ProjectBase.engine__component__PhysicsParam.gyml"
W_AP_BASE = "Actor/Weapon_Sword_Metal_Base.engine__actor__ActorParam.bgyml"   # (in the item's pack, as the romfs's)


def sword_members():
    docs = {
        W_AP_BASE: {"Components": {"WeaponRef": "?Component/WeaponParam/Metal.bgyml"}},
        W_AP: {"$parent": work(W_AP_BASE),
               "Components": {"PhysicsRef": "?" + W_PHYS, "ModelInfoRef": "?Component/ModelInfo/K.bgyml"}},
        W_PHYS: {"$parent": PHYS_BASE, "ControllerSetPath": work(W_CS)},
        W_CS: {"RigidBodySensorNamePathAry": [{"FilePath": work(W_ATK), "Name": "Weapon"},
                                              {"FilePath": work(W_CHEM), "Name": "Chemical"}],
               "CColSensorNamePathAry": [{"FilePath": work(W_ALL), "Name": "AtkContactCollection"}],
               "ControllerSensorNamePathAry": [{"FilePath": work(W_CTRL), "Name": "Atk"}],
               "RigidBodyEntityNamePathAry": [{"FilePath": work(W_BODY), "Name": "Body"}]},
        W_ATK: {"ComAssignMode": byml.UInt(3117768735), "LayerSensor": "NoHit", "ShapeName": "Atk",
                "SubLayerSensor": "Unspecified", "EnableLayerHitMask": "HitAll"},
        W_CHEM: {"LayerSensor": "ChemicalObject", "ShapeName": "Chemical", "SubLayerSensor": "Unspecified"},
        W_ALL: {"LayerHitMask": "Default", "SortTypePoint": "DistanceFromSelfLastPosition", "SubLayerHitMask": "x"},
        W_CTRL: {"RigidBodyControllerUnitAry": [{"ContactCollectionName": "AtkContactCollection", "Name": "Weapon"}]},
        W_BODY: {"LayerEntity": "SmallObject", "ShapeName": "Body"},
    }
    return {k: byml.dumps(v) for k, v in docs.items()}


def shield_members():
    docs = {
        S_AP: {"Components": {"PhysicsRef": "?" + S_PHYS}},
        S_PHYS: {"$parent": PHYS_BASE, "ControllerSetPath": work(S_CS)},
        S_CS: {"RigidBodySensorNamePathAry": [{"FilePath": work(S_TGT), "Name": "Tgt"}],
               "CColSensorNamePathAry": [{"FilePath": work(OBJ_RECEIPT), "Name": "TgtContactCollection"}]},
        S_TGT: {"EnableLayerHitMask": "HitToCustomReceiver", "LayerSensor": "Object", "ShapeName": "Tgt"},
    }
    return {k: byml.dumps(v) for k, v in docs.items()}


def resident_members():
    return {OBJ_RECEIPT: byml.dumps({"LayerHitMask": "ObjectReceipt",
                                     "SortTypePoint": "DistanceFromOtherLastPosition"})}


class GearTwinTest(unittest.TestCase):
    def twin(self, members=None, item=SWORD, shared=None):
        files, doc, report = native_copy.build_gear_twin(members or sword_members(), item,
                                                         build.flatten_actor_param, shared)
        phys = load(files, doc["Components"]["PhysicsRef"])
        return files, doc, report, phys, load(files, phys["ControllerSetPath"])

    def test_name_fits_the_gear_text(self):
        self.assertEqual(native_copy.gear_name(SWORD), "Weapon_Sword_Kokiri_CopyGear")
        for item in native_copy.GEAR:  # (lichii/hook/coop_puppet.h block::kGearCapacity 0x40, its zero included)
            self.assertLess(len(native_copy.gear_name(item)), 0x40)
        self.assertEqual(len(set(native_copy.GEAR)), len(native_copy.GEAR))

    def test_every_sensor_on_nohit_masks_dropped(self):
        # the swing's WeaponAtk (already NoHit in the data) and the stick's fire sensor WeaponChemical
        files, _, report, _, cs = self.twin()
        self.assertEqual(report["sensors"], ["Weapon", "Chemical"])
        for e in cs["RigidBodySensorNamePathAry"]:
            d = load(files, e["FilePath"])
            self.assertEqual(d["LayerSensor"], "NoHit")
            self.assertFalse(any(k in d for k in native_copy.HIT_MASK_KEYS))
            self.assertTrue(build.ref_to_member(e["FilePath"]).split("/")[-1].startswith(
                "Weapon_Sword_Kokiri_CopyGear_"))
        self.assertEqual(load(files, cs["RigidBodySensorNamePathAry"][0]["FilePath"])["ShapeName"], "Atk")

    def test_contact_collection_collects_nothing(self):
        # N-U3: the game sets the swing's live layer itself, so AttackAllReceipt's mask is what must be NoHit
        files, _, report, _, cs = self.twin()
        self.assertEqual(report["collections"], ["AtkContactCollection"])
        d = load(files, cs["CColSensorNamePathAry"][0]["FilePath"])
        self.assertEqual(d["LayerHitMask"], "NoHit")
        self.assertNotIn("SubLayerHitMask", d)
        self.assertEqual(d["SortTypePoint"], "DistanceFromSelfLastPosition")

    def test_bodies_and_controllers_stay_the_items(self):
        files, _, _, phys, cs = self.twin()
        self.assertEqual(cs["RigidBodyEntityNamePathAry"], [{"FilePath": work(W_BODY), "Name": "Body"}])
        self.assertEqual(cs["ControllerSensorNamePathAry"], [{"FilePath": work(W_CTRL), "Name": "Atk"}])
        self.assertEqual(phys["$parent"], PHYS_BASE)

    def test_game_files_unchanged_and_ap_kept(self):
        m = sword_members()
        files, doc, _, _, _ = self.twin(m)
        self.assertNotIn(W_AP, files)
        self.assertIn(build.actor_param_path("Weapon_Sword_Kokiri_CopyGear"), files)
        for k, v in m.items():
            if k != W_AP:
                self.assertEqual(files[k], v, k)
        self.assertEqual(doc["$parent"], byml.loads(m[W_AP])["$parent"])
        self.assertEqual(doc["Components"]["ModelInfoRef"], "?Component/ModelInfo/K.bgyml")
        self.assertEqual(sword_members(), m)  # (the game's members untouched)

    def test_deterministic(self):
        a = self.twin()[0]
        b = self.twin()[0]
        self.assertEqual(build.sarc.write(a), build.sarc.write(b))

    def test_shield_collection_from_the_shared_pack(self):
        files, _, report, _, cs = self.twin(shield_members(), SHIELD, resident_members())
        self.assertEqual(report, {"sensors": ["Tgt"], "collections": ["TgtContactCollection"]})
        d = load(files, cs["CColSensorNamePathAry"][0]["FilePath"])
        self.assertEqual(d["LayerHitMask"], "NoHit")
        self.assertNotIn(OBJ_RECEIPT, files)  # (only its NoHit copy rides in the twin's pack)
        with self.assertRaises(native_copy.NativeCopyError):
            self.twin(shield_members(), SHIELD)  # (no ResidentCommon: left out, never half guarded)

    def test_refusals(self):
        m = sword_members()
        m[W_CS] = byml.dumps({"$parent": "Work/Phive/ControllerSetParam/Elsewhere.gyml"})
        with self.assertRaises(native_copy.NativeCopyError):
            self.twin(m)
        m = sword_members()
        m[W_CS] = byml.dumps({"ControllerSensorNamePathAry": []})
        with self.assertRaises(native_copy.NativeCopyError):
            self.twin(m)
        m = sword_members()
        del m[W_PHYS]
        with self.assertRaises(native_copy.NativeCopyError):
            self.twin(m)
        m = sword_members()
        del m[W_AP_BASE]   # (an ActorParam chain not whole in the pack: refused, not a failed build)
        with self.assertRaises(native_copy.NativeCopyError):
            self.twin(m)

    def test_add_gear_twins(self):
        import tempfile

        class Dicts:
            def decompress(self, data):
                return data

            def compress(self, data, _name=None):
                return data

        class Table:
            def __init__(self):
                self.rows = {}

            def get(self, path):
                return self.rows.get(path)

            def add_new(self, path, size):
                self.rows[path] = size

        def run(with_resident=True):
            romfs, out = tempfile.mkdtemp(), tempfile.mkdtemp()
            os.makedirs(os.path.join(romfs, "Pack", "Actor"))
            for item, members in ((SWORD, sword_members()), (SHIELD, shield_members())):
                with open(os.path.join(romfs, "Pack", "Actor", f"{item}.pack.zs"), "wb") as f:
                    f.write(build.sarc.write(members))
            if with_resident:
                with open(os.path.join(romfs, *native_copy.GEAR_SHARED_PACK.split("/")), "wb") as f:
                    f.write(build.sarc.write(resident_members()))
            table = Table()
            table.rows.update({W_AP: 3000, W_ALL: 2500, W_ATK: 2600, W_CS: 4000, W_PHYS: 1500, OBJ_RECEIPT: 2400})
            ai = {SWORD: {"__RowId": SWORD, "ActorName": SWORD, "ModelProjectName": "Weapon_Sword_Kokiri"},
                  SHIELD: {"__RowId": SHIELD, "ModelProjectName": "Weapon_Shield_Hylian"}}
            gai = {SWORD: {"__RowId": SWORD, "Category": "Weapon"}}
            new_ai, new_gai, said = [], [], []
            made = native_copy.add_gear_twins(romfs, out, Dicts(), table, ai, gai, new_ai, new_gai, log=said.append)
            return made, new_ai, new_gai, table, out, said

        made, new_ai, new_gai, table, out, said = run()
        names = ["Weapon_Sword_Kokiri_CopyGear", "Weapon_Shield_Hylian_CopyGear"]
        self.assertEqual([g["actor"] for g in made], names)
        self.assertEqual([r["__RowId"] for r in new_ai], names)
        self.assertEqual(new_ai[0]["ActorName"], names[0])
        self.assertEqual(new_ai[0]["ModelProjectName"], "Weapon_Sword_Kokiri")  # (the item's model, unchanged)
        self.assertEqual(new_gai[0], {"__RowId": names[0], "Category": "Weapon"})
        self.assertEqual(new_gai[1], {"__RowId": names[1]})
        with open(os.path.join(out, "Pack", "Actor", f"{names[0]}.pack.zs"), "rb") as f:
            pack = f.read()
        self.assertEqual(len(pack), made[0]["pack_bytes"])
        self.assertEqual(table.get(f"Pack/Actor/{names[0]}.pack"),
                         ((len(pack) + 0x1F) & ~0x1F) + build.PACK_SIZE_MARGIN)
        files = build.sarc.read(pack)
        self.assertGreaterEqual(table.get(build.actor_param_path(names[0])), 3000)
        own = {p: table.get(p) for p in files if p.split("/")[-1].startswith(names[0] + "_")}
        self.assertEqual(len(own), 5)  # (ControllerSet, PhysicsParam, two sensors, one collection)
        self.assertTrue(all(own.values()))
        self.assertGreaterEqual(own[native_copy._own_path(W_ALL, names[0])], 2500)
        self.assertGreaterEqual(own[native_copy._own_path(W_CS, names[0])], 4000)
        self.assertGreaterEqual(table.get(native_copy._own_path(OBJ_RECEIPT, names[1])), 2400)
        self.assertEqual(sum("left out" in s for s in said), len(native_copy.GEAR) - 2)
        again = run()
        self.assertEqual(again[0], made)  # (deterministic: same bytes, same sizes)
        self.assertEqual(again[3].rows, table.rows)
        # without ResidentCommon the shield is left out, said; the sword is still made
        made, *_rest, said = run(with_resident=False)
        self.assertEqual([g["actor"] for g in made], names[:1])
        self.assertTrue(any(s.startswith(names[1] + ":") and "left out" in s for s in said))

    def test_nup_build_extracts_every_gear_pack(self):
        # a .nup build extracts only what dumpcheck.nup_files / build.nup_look_files name
        from puppet_pack import dumpcheck, look_items
        named = set(dumpcheck.OPTIONAL) | {f"Pack/Actor/{i}.pack.zs" for i in look_items.ITEMS}
        for item in native_copy.GEAR:
            self.assertIn(f"Pack/Actor/{item}.pack.zs", named)
        self.assertIn(native_copy.GEAR_SHARED_PACK, named)

    def test_twins_only_beside_copies_and_in_the_manifest(self):
        import inspect
        src = inspect.getsource(build.make_native)
        self.assertIn("add_gear_twins", src)
        self.assertIn("if native_copies else []", src)
        self.assertIn('"native_gear": native_gear', inspect.getsource(build))


if __name__ == "__main__":
    unittest.main()
