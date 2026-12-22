"""Tests for the enemy forms' actors (row 342, enemy_forms.py). Synthetic data only: no game files.

    python tools/puppet_pack/tests/test_enemy_forms.py
"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import build, byml, enemy_forms, rstb, spirit_fairy  # noqa: E402
from puppet_pack.boss_beaten import murmur3  # noqa: E402

LAND = 860217336     # Enemy_Stalchild_LandBattle's brain verb (romfs SchedulerParam)
EVENT = 1811304898   # EnemyBase_EventAIAndHidden's
OTHER = 12345        # a brain verb of another container (P-AI: no brain verb is kept)

AP = "Actor/Enemy_Stalchild.engine__actor__ActorParam.bgyml"
BASE = "Actor/EnemyBase.engine__actor__ActorParam.bgyml"
BSA = "Component/BSAParam/Enemy_Stalchild.game__component__BSAParam.bgyml"
SCHED = "BSA/SchedulerParam/Enemy_Stalchild.game__bsa__SchedulerParam.bgyml"
AI = "AI/Enemy_Stalchild.action.root.ainb"
PRES_DIR = "Component/BattlePresentationParam/"
PRES_SUFFIX = ".game__component__BattlePresentationParam.bgyml"
NO_BGM = PRES_DIR + "EnemyNoBattleBgm" + PRES_SUFFIX
MID_BOSS = PRES_DIR + "Enemy_IronKnuckle_Pair" + PRES_SUFFIX
PLAYER_AFF = "Component/AffiliationParam/Player.game__component__AffiliationParam.bgyml"
PLAYER_BB = "Component/Blackboard/BlackboardParamTable/ComponentAffiliation.engine__component__BlackboardParamTable.bgyml"
PLAYER_BRAIN = "AI/Player.brain.root.ainb"  # the player's own brain root (enemy_forms.FORM_BRAIN_ROOT)
ISP = "BSA/InterruptSeqParam/Enemy_Stalchild.game__bsa__InterruptSeqParam.bgyml"
MCS = "BSA/MovementControlSequnceParameters/Enemy_Stalchild.game__bsa__MovementControlSequnceParameters.bgyml"
# design-form-attack A1: the enemy's attack as the romfs authors it (Enemy_Stalfos / Enemy_ReDead, read 12-04).
PHYS = "Component/Physics/Enemy_Stalchild.engine__component__PhysicsParam.bgyml"
PROJECT_BASE = "Work/Component/Physics/ProjectBase.engine__component__PhysicsParam.gyml"  # resident: in no pack
CS = "Phive/ControllerSetParam/Enemy_Stalchild.phive__ControllerSetParam.bgyml"
CS_BASE = "Phive/ControllerSetParam/Enemy_Common.phive__ControllerSetParam.bgyml"
SENSOR = "Phive/RigidBodySensorParam/"
ATK_0 = SENSOR + "Enemy_Stalchild_Atk_0.phive__RigidBodySensorParam.bgyml"
ATK_1 = SENSOR + "Enemy_Stalchild_Atk_1.phive__RigidBodySensorParam.bgyml"
ATK_BASE = SENSOR + "Enemy_Atk_Base.phive__RigidBodySensorParam.bgyml"
TGT_0 = SENSOR + "Enemy_Stalchild_Tgt_0.phive__RigidBodySensorParam.bgyml"
TGT_BASE = SENSOR + "Enemy_Tgt_Base.phive__RigidBodySensorParam.bgyml"
CCOL = "Phive/ContactCollectionSensorParam/"
ENEMY_ATK_RECEIPT = CCOL + "EnemyAttackReceipt.phive__ContactCollectionSensorParam.bgyml"
ENEMY_HIT_ALL = CCOL + "EnemyHitAll.phive__ContactCollectionSensorParam.bgyml"
SENSOR_HIT = "Component/SensorHitParam/EnemyCommonNotAlwaysEntityAt.game__component__SensorHitParam.bgyml"
ENEMY_RECEIPT = CCOL + "EnemyReceipt.phive__ContactCollectionSensorParam.bgyml"  # (ResidentCommon, as the romfs)
CTL = "Phive/RigidBodyControllerSensorParam/"
CTL_TGT = CTL + "Enemy_Stalchild_Tgt.phive__RigidBodyControllerSensorParam.bgyml"
CTL_ATK = CTL + "Enemy_Stalchild_Atk.phive__RigidBodyControllerSensorParam.bgyml"
# design-form-damage D2: the enemy's kill count and life as the romfs authors them (Enemy_Stalchild, read 12-04).
GPT = "GameParameter/GameParameterTable/Enemy_Stalchild.engine__actor__GameParameterTable.bgyml"
GPT_COMMON = "Work/GameParameter/GameParameterTable/Enemy_Common.engine__actor__GameParameterTable.gyml"  # (other pack)
ECP = "GameParameter/EnemyCommonParam/Enemy_Stalchild.game__enemy__EnemyCommonParam.bgyml"
LIFE = "Component/LifeParam/Enemy_Stalchild.game__component__LifeParam.bgyml"
LIFE_DEFAULT = "Work/Component/LifeParam/Default.game__component__LifeParam.gyml"  # (other pack)
LIFE_DMG = "Work/Life/DamageParameters/Enemy_Stalchild.game__life__DamageParameters.gyml"
LIFE_LP = "Life/LifeParameters/Enemy_Stalchild.game__life__LifeParameters.bgyml"
# design-form-world-parity-0143 Phase 2: the enemy's and the player's DamageParameters as the lane romfs authors them
# (Enemy_Stalchild, Player_Child, read 12-13; only the keys a test reads).
LIFE_DMG_M = LIFE_DMG[len("Work/"):-5] + ".bgyml"
ENEMY_INTERNAL = {"ElectricShockDamageParameters": {"Damage": 20},
                  "FallDamageParameters": {"FallDamageMin": 20, "FallDamageStartHeight": 15.0},
                  "LavaDamageParameters": {"ContinuousDamage": 0, "Damage": 0}}
ENEMY_EXTERNAL = {"IsMergeSameFrameHitInfo": True, "GuardableAngleMaxDeg": 90.0}
PLAYER_LIFE = "Component/LifeParam/Player.game__component__LifeParam.bgyml"
PLAYER_DMG = "Life/DamageParameters/Player.game__life__DamageParameters.bgyml"
PLAYER_INTERNAL = {"ElectricShockDamageParameters": {"Damage": 0},
                   "FallDamageParameters": {"FallDamageMin": 2, "FallDamageStartHeight": 10.0},
                   "LavaDamageParameters": {"ContinuousDamage": 0, "Damage": 1}}
FORM_LIFE = "Component/LifeParam/CoopForm_Stalchild.game__component__LifeParam.bgyml"
FORM_DMG = "Life/DamageParameters/CoopForm_Stalchild.game__life__DamageParameters.bgyml"


def damage_doc(internal, external):
    return byml.dumps({"DamageCalculatorExtensionType": "Enemy", "ExternalDamageParameters": external,
                       "GuardCalculatorExtensionType": "Enemy", "InternalDamageParameters": internal})


def w(path):
    return "Work/" + path[:-6] + ".gyml"


def shared_members():
    """The other game packs' files a form's attack is made from: Link's sword's collection (Weapon_Sword_Kokiri)
    and the enemies' SensorHitParam (ResidentCommon), as the romfs has them."""
    return {
        enemy_forms.FORM_ATTACK_COLLECTION: byml.dumps({"LayerHitMask": "Default",
                                                        "SortTypePoint": "DistanceFromSelfLastPosition"}),
        SENSOR_HIT: byml.dumps({"AtHitInfoBufferSize": 8, "IsThroughSameAffiliation": True,
                                "TgHitInfoBufferSize": 8}),
        ENEMY_RECEIPT: byml.dumps({"LayerHitMask": "EnemyReceipt"}),
    }


def attack_members():
    return {
        PHYS: byml.dumps({"$parent": PROJECT_BASE, "ControllerSetPath": w(CS)}),
        CS_BASE: byml.dumps({"ClothReactionDefault": "x",
                             "CColSensorNamePathAry": [{"FilePath": w(ENEMY_HIT_ALL), "Name": "Tgt"}]}),
        CS: byml.dumps({"$parent": w(CS_BASE),
                        "CColSensorNamePathAry": [{"FilePath": w(ENEMY_HIT_ALL), "Name": "Tgt"},
                                                  {"FilePath": w(ENEMY_ATK_RECEIPT), "Name": "Atk"},
                                                  {"FilePath": w(ENEMY_RECEIPT), "Name": "TgtArm"}],
                        "ControllerSensorNamePathAry": [{"FilePath": w(CTL_TGT), "Name": "Tgt"},
                                                        {"FilePath": w(CTL_ATK), "Name": "Atk"}],
                        "RigidBodySensorNamePathAry": [{"FilePath": w(TGT_0), "Name": "TgtBody"},
                                                       {"FilePath": w(ATK_0), "Name": "Punch_R"},
                                                       {"FilePath": w(ATK_0), "Name": "Punch_L"},
                                                       {"FilePath": w(ATK_1), "Name": "Arm_00"}],
                        "ShapeNamePathAry": [{"FilePath": "Work/Phive/ShapeParam/X.phive__ShapeParam.gyml",
                                              "Name": "Atk_AtkWeapon"}]}),
        ATK_0: byml.dumps({"LayerSensor": "EnemyAttack", "MotionType": byml.UInt(4269567940),
                           "ShapeName": "Atk_AtkWeapon"}),
        # (Enemy_ReDead's arms: their own EnableLayerHitMask EnemyAttackReceipt; here from a parent)
        ATK_BASE: byml.dumps({"LayerSensor": "EnemyAttack", "EnableLayerHitMask": "EnemyAttackReceipt"}),
        ATK_1: byml.dumps({"$parent": w(ATK_BASE), "ShapeName": "Atk_AtkArm"}),
        TGT_BASE: byml.dumps({"LayerSensor": "Enemy", "EnableLayerHitMask": "EnemyReceipt"}),
        TGT_0: byml.dumps({"$parent": w(TGT_BASE), "ShapeName": "Tgt_Body"}),
        ENEMY_ATK_RECEIPT: byml.dumps({"LayerHitMask": "EnemyAttackReceipt",
                                       "SortTypePoint": "DistanceFromSelfLastPosition"}),
        ENEMY_HIT_ALL: byml.dumps({"LayerHitMask": "HitAll"}),
        CTL_TGT: byml.dumps({"RigidBodyControllerUnitAry": [{"ContactCollectionName": "Tgt", "Name": "TgtBody"}]}),
        CTL_ATK: byml.dumps({"RigidBodyControllerUnitAry": [{"ContactCollectionName": "Atk", "Name": "Punch_R"},
                                                            {"ContactCollectionName": "Atk", "Name": "Punch_L"},
                                                            {"ContactCollectionName": "Atk", "Name": "Arm_00"},
                                                            {"ContactCollectionName": "TgtArm", "Name": "Arm_00"}]}),
    }


def enemy_members():
    return {
        BASE: byml.dumps({"Components": {
            "AffiliationRef": "?Component/AffiliationParam/EnemyCommon.game__component__AffiliationParam.bgyml",
            "SensorHitRef": "?" + SENSOR_HIT, "PhysicsRef": "?" + PHYS,
            "GameParameterTableRef": "?" + GPT, "LifeRef": "?" + LIFE,
            "DropRef": "?Component/DropParam/Drop_LowLevelEnemy_00.game__component__DropParam.bgyml"}}),
        AP: byml.dumps({"$parent": "Work/Actor/EnemyBase.engine__actor__ActorParam.gyml", "Components": {
            "BSARef": "?" + BSA,
            "ActorGameDataSetting": "?Component/ActorGameDataSetting/BancResetNoItemWarp.game__component__ActorGameDataSetting.bgyml",
            "ModelInfoRef": "?Component/ModelInfo/Enemy_Stalchild.engine__component__ModelInfo.bgyml",
            # A mid-boss presentation (as Enemy_IronKnuckle_Black's in the romfs): never the form's.
            "BattlePresentationRef": "?" + MID_BOSS}}),
        MID_BOSS: byml.dumps({"$parent": "Work/" + PRES_DIR + "EnemyMiddleBoss" + PRES_SUFFIX[:-6] + ".gyml",
                              "BattleGroupNameHash": byml.UInt(1853412701), "IsEnabledBattleGroup": True}),
        NO_BGM: byml.dumps({"BattlePresentationConditionList": []}),
        BSA: byml.dumps({"ActionSlotMainAin": "Work/AI/Root/Enemy_Stalchild.action.root.ain",
                         "BrainAinPath": "Work/AI/Root/Enemy_Stalchild.brain.root.ain",
                         "SchedulerParamPath": "Work/BSA/SchedulerParam/Enemy_Stalchild.game__bsa__SchedulerParam.gyml"}),
        SCHED: byml.dumps({"BrainVerbs": [
            {"ActionSeqContainer": "Work/Game/BSA/ActionSeqContainer/Enemy_Stalchild_LandBattle.game__bsa__ActionSeqContainer.gyml",
             "BrainVerb": byml.UInt(LAND), "EnterProcs": [], "LeaveProcs": []},
            {"ActionSeqContainer": "Work/Game/BSA/ActionSeqContainer/EnemyBase_EventAIAndHidden.game__bsa__ActionSeqContainer.gyml",
             "BrainVerb": byml.UInt(EVENT), "EnterProcs": [], "LeaveProcs": []},
            {"ActionSeqContainer": "Work/Game/BSA/ActionSeqContainer/EnemyBase_Wander.game__bsa__ActionSeqContainer.gyml",
             "BrainVerb": byml.UInt(OTHER), "EnterProcs": [], "LeaveProcs": []}],
            "UseCustomScheduler": False, "CustomSchedulerAin": "",
            "InterruptSeqParam": "Work/" + ISP[:-6] + ".gyml",
            "MovementControlSeqParam": "Work/" + MCS[:-6] + ".gyml"}),
        ISP: byml.dumps({"InterruptSeqAinPath": "Work/AI/Root/EnemyCommon.interruptseq.root.ain",
                         "InterruptSeqParam": {"DrownWaterDepth": 1.3}}),
        MCS: byml.dumps({"MoveControlSeqAinPath": "Work/AI/Root/EnemyBasePathFindingUser.movectrlseq.root.ain",
                         "RotateStartAngle": 90.0}),
        AI: b"AIB fake",
        "Component/ModelInfo/Enemy_Stalchild.engine__component__ModelInfo.bgyml": byml.dumps({"FmdbName": "x"}),
        GPT: byml.dumps({"$parent": GPT_COMMON, "Components": {"EnemyCommonParam": "?" + ECP, "Other": "?x"}}),
        ECP: byml.dumps({"DefeatedNumGameDataHash": byml.UInt(123), "DefeatedNumGameDataName":
                         "?DefeatedEnemyNum.Enemy_Stalchild", "IsIncrementDefeatedNumOnDeath": True, "LookAngle": 60.0}),
        LIFE: byml.dumps({"$parent": LIFE_DEFAULT, "DamageParameters": LIFE_DMG, "LifeParameters": w(LIFE_LP)}),
        LIFE_LP: byml.dumps({"LifeGameDataSyncParam": "", "MaxLife": 2, "MaxLifeAlternateSettings": {}}),
        LIFE_DMG_M: damage_doc(ENEMY_INTERNAL, ENEMY_EXTERNAL),
        **attack_members(),
    }


def player_brain(nodes=("ExecuteGenericSetResultSuccess",)):
    """The player's brain root as the game ships it (Player_Child / Player_Adult: one command `Root`, one node
    ExecuteGenericSetResultSuccess)."""
    return fake_ainb(commands=["Root"], nodes=nodes)


def player():
    members = {
        PLAYER_AFF: byml.dumps({"BlackboardTableRef": "Work/" + PLAYER_BB[:-6] + ".gyml", "DefaultAffiliation": byml.UInt(1)}),
        PLAYER_BB: byml.dumps({}),
        PLAYER_BRAIN: player_brain(),
        enemy_forms.FORM_TARGET_COLLECTION: byml.dumps({"LayerHitMask": "PlayerReceipt",
                                                        "SortTypePoint": "DistanceFromOtherLastPosition"}),
        PLAYER_LIFE: byml.dumps({"$parent": LIFE_DEFAULT, "DamageParameters": w(PLAYER_DMG)}),
        PLAYER_DMG: damage_doc(PLAYER_INTERNAL, {"IsMergeSameFrameHitInfo": False}),
    }
    return members, {"AffiliationRef": "?" + PLAYER_AFF, "LifeRef": "?" + PLAYER_LIFE}


def form(members=None, player_parts=None, gai=None, shared=None):
    pm, pc = player_parts or player()
    return enemy_forms.build_form(members or enemy_members(), "Enemy_Stalchild", "CoopForm_Stalchild", pm, pc,
                                  build.flatten_actor_param, build.collect_members, build.ref_to_member,
                                  build.actor_param_path, gai, shared_members() if shared is None else shared)


def hook_kinds():
    """The rows of lichii/hook/coop_enemy_forms_kinds.h kKinds: (enemy, actor, {(verb, variation)}, {root-only
    (verb, variation)}): its walk, run and hide pair (plain numbers) and every Ask (`{.verb = V, .variant = "N",
    .root_only = true}`, design-form-actions-all P1) of its buttons and poses."""
    import re
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    with open(os.path.join(root, "lichii", "hook", "coop_enemy_forms_kinds.h"), encoding="utf-8") as f:
        text = f.read()
    table = text[text.index("kKinds{{"):text.index("}};", text.index("kKinds{{"))]
    starts = list(re.finditer(r'\{\.enemy = "(\w+)", \.actor = "(\w+)",', table))
    rows = []
    for i, m in enumerate(starts):
        body = table[m.end():starts[i + 1].start() if i + 1 < len(starts) else len(table)]
        moves, root_only = set(), set()
        for key in ("walk", "run", "sink", "rise"):
            f = re.search(r"\." + key + r" = (\d+)\b", body)
            if f and int(f.group(1)):
                moves.add((int(f.group(1)), ""))
        for a in re.finditer(r'\{\.verb = (\d+)((?:, \.\w+ = (?:"\w+"|true|false))*)\}', body):
            variant = re.search(r'\.variant = "(\w+)"', a.group(2))
            move = (int(a.group(1)), variant.group(1) if variant else "")
            moves.add(move)
            if ".root_only = true" in a.group(2):
                root_only.add(move)
        rows.append((m.group(1), m.group(2), moves, root_only))
    return rows


def hook_plain_moves():
    """{actor: {(verb, "")}} of the plain-number moves (walk, run, sink, rise) of each kKinds row that no Ask of the row
    also holds: they carry no root_only mark in the hook."""
    import re
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    with open(os.path.join(root, "lichii", "hook", "coop_enemy_forms_kinds.h"), encoding="utf-8") as f:
        text = f.read()
    table = text[text.index("kKinds{{"):text.index("}};", text.index("kKinds{{"))]
    starts = list(re.finditer(r'\{\.enemy = "(\w+)", \.actor = "(\w+)",', table))
    out = {}
    for i, m in enumerate(starts):
        body = table[m.end():starts[i + 1].start() if i + 1 < len(starts) else len(table)]
        plain = {(int(f.group(1)), "") for key in ("walk", "run", "sink", "rise")
                 for f in [re.search(r"\." + key + r" = (\d+)\b", body)] if f and int(f.group(1))}
        asks = {(int(a.group(1)), "") for a in re.finditer(r"\{\.verb = (\d+)\}", body)}
        out[m.group(2)] = plain - asks
    return out


def hook_appears():
    """{actor: Kind::appear} of lichii/hook/coop_enemy_forms_kinds.h kKinds (0: nothing asked first)."""
    import re
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    with open(os.path.join(root, "lichii", "hook", "coop_enemy_forms_kinds.h"), encoding="utf-8") as f:
        text = f.read()
    table = text[text.index("kKinds{{"):text.index("}};", text.index("kKinds{{"))]
    starts = list(re.finditer(r'\{\.enemy = "(\w+)", \.actor = "(\w+)",', table))
    out = {}
    for i, m in enumerate(starts):
        body = table[m.end():starts[i + 1].start() if i + 1 < len(starts) else len(table)]
        a = re.search(r"\.appear = (\d+)\b", body)
        out[m.group(2)] = int(a.group(1)) if a else 0
    return out


def fake_ainb(commands=(), nodes=(), verbs=()):
    """A minimal AI file as ainb.py reads one: commands (names), nodes (type names) and `ActionVerb` immediate
    parameters with `verbs` (0x10 each after the nodes: name, 0x0000ffff, type, value), the string pool last."""
    import struct
    strings = b""
    offsets = {}
    for n in list(commands) + list(nodes) + (["ActionVerb"] if verbs else []):
        if n not in offsets:
            offsets[n] = len(strings)
            strings += n.encode() + b"\0"
    head = bytearray(0x74)
    head[0:4] = b"AIB "
    pool = 0x74 + 0x18 * len(commands) + 0x3C * len(nodes) + 0x10 * len(verbs)
    struct.pack_into("<IIII", head, 4, 0x408, 0, len(commands), len(nodes))
    struct.pack_into("<I", head, 0x24, pool)
    body = bytearray()
    for c in commands:
        e = bytearray(0x18)
        struct.pack_into("<I", e, 0, offsets[c])
        body += e
    for n in nodes:
        e = bytearray(0x3C)
        struct.pack_into("<I", e, 8, offsets[n])
        body += e
    for v in verbs:
        body += struct.pack("<IIII", offsets["ActionVerb"], 0xFFFF, 0x800000, v)
    return bytes(head + body + strings)


def fake_brain_root(selectors=((12, 44, 62),), other=True, extra=()):
    """A minimal brain root as ainb.brain_verb_cases reads one (the game's layout, Enemy_Wolfos.brain.root of the dump):
    one SelectorBSABrainVerbUpdater per entry of `selectors` with a standard link `__CHILD_ENUM[k]` per brain verb
    (the game's BrainVerb enum number as the link's value) to one dummy child each, and its __CHILD_ENUM_OTHER link to
    an Alert node (type 10) when `other`, then one plain node per type name in `extra` (a node the brain root also
    runs, e.g. a `<X>.module`). Bodies after the nodes, the string pool last."""
    import struct
    names = ["Root", "SelectorBSABrainVerbUpdater", "ExecuteGenericDummyAction", "", "__CHILD_ENUM[0]",
             "__CHILD_ENUM_OTHER"] + list(extra)
    offsets, strings = {}, b""
    for n in names:
        if n in offsets:
            continue
        offsets[n] = len(strings)
        strings += n.encode() + b"\0"
    nodes = []  # (type, name, cases or None)
    for cases in selectors:
        nodes.append((0, "SelectorBSABrainVerbUpdater", tuple(cases)))
    first_child = len(nodes)
    nodes += [(0, "ExecuteGenericDummyAction", None) for c in selectors for _ in c]
    alert = len(nodes)
    nodes.append((10, "", None))
    nodes += [(0, n, None) for n in extra]
    base = 0x74 + 0x18
    out = bytearray(base + 0x3C * len(nodes))
    out[0:4] = b"AIB "
    struct.pack_into("<IIII", out, 4, 0x408, 0, 1, len(nodes))
    struct.pack_into("<I", out, 0x74, offsets["Root"])
    child = first_child
    for i, (typ, name, cases) in enumerate(nodes):
        struct.pack_into("<HH", out, base + 0x3C * i, typ, i)
        struct.pack_into("<I", out, base + 0x3C * i + 8, offsets[name])
        if cases is None:
            continue
        struct.pack_into("<I", out, base + 0x3C * i + 0x14, len(out))
        links = [(child + k, "__CHILD_ENUM[0]", v) for k, v in enumerate(cases)]
        child += len(cases)
        if other:
            links.append((alert, "__CHILD_ENUM_OTHER", 0))
        counts = bytearray(20)
        counts[2 * 2] = len(links)  # (all standard links, kind 2)
        out += bytes(0x90) + counts
        table = len(out)
        out += bytes(4 * len(links))
        for k, (node, label, value) in enumerate(links):
            struct.pack_into("<I", out, table + 4 * k, len(out))
            out += struct.pack("<IIII", node, offsets[label], 0, value)
    struct.pack_into("<I", out, 0x24, len(out))
    return bytes(out + strings)


def fake_tree_ainb(commands, nodes, links=None):
    """An AI file with node links as the game's (ainb.py layout; design-form-kinds-families-0143 R2): `commands` as
    (name, root node index), `nodes` as type names, `links` {node: [child nodes]} as standard links (kind 2) in each
    node's body (0x90 bytes, then 10 (count, first) pairs, then one u32 offset per link, each link u32 child, u32 name,
    u32, u32), the bodies after the nodes, the string pool last."""
    import struct
    links = links or {}
    offsets, strings = {}, b""
    for n in [c for c, _ in commands] + list(nodes):
        if n not in offsets:
            offsets[n] = len(strings)
            strings += n.encode() + b"\0"
    base = 0x74 + 0x18 * len(commands)
    out = bytearray(base + 0x3C * len(nodes))
    out[0:4] = b"AIB "
    struct.pack_into("<IIII", out, 4, 0x408, 0, len(commands), len(nodes))
    for i, (name, root) in enumerate(commands):
        struct.pack_into("<I", out, 0x74 + 0x18 * i, offsets[name])
        struct.pack_into("<h", out, 0x74 + 0x18 * i + 0x14, root)
    for i, n in enumerate(nodes):
        struct.pack_into("<HH", out, base + 0x3C * i, 0, i)
        struct.pack_into("<I", out, base + 0x3C * i + 8, offsets[n])
        children = links.get(i, ())
        if not children:
            continue
        struct.pack_into("<I", out, base + 0x3C * i + 0x14, len(out))
        counts = bytearray(20)
        counts[2 * 2] = len(children)
        out += bytes(0x90) + counts
        table = len(out)
        out += bytes(4 * len(children))
        for k, child in enumerate(children):
            struct.pack_into("<I", out, table + 4 * k, len(out))
            out += struct.pack("<IIII", child, 0, 0, 0)
    struct.pack_into("<I", out, 0x24, len(out))
    return bytes(out + strings)


BRAIN = "AI/Enemy_Stalchild.brain.root.ainb"
CONT = "Game/BSA/ActionSeqContainer/Enemy_Stalchild_LandBattle.game__bsa__ActionSeqContainer.bgyml"
FIGHT_AI = "AI/Enemy_Stalchild_LandBattle.actionseq.root.ainb"
STALCHILD_MOVES = ["Walk", "Run", "BasicAttack", "Disappear", "Appear", "Wait"]
STALCHILD_ASKS = (1, 40, 96, 112)  # its fight AI's ActionVerbs (Appear 95: the container's Simple, below)


def checked_members(fight_nodes=("ExecuteBSAInvokeActionVerbWithArgs",), commands=STALCHILD_MOVES, fight_in_pack=True,
                    asks=STALCHILD_ASKS, simple_verb="Appear", brain=None):
    m = enemy_members()
    m[AI] = fake_ainb(commands=commands, nodes=("ExecuteGenericDummyAction",))
    m[CONT] = byml.dumps({"ActionSeqs": [
        {"$type": "game__bsa__ActionSeq_Simple", "AinPath": "Work/AI/Root/Simple.actionseq.root.ain",
         "ActionVerb": byml.UInt(murmur3(simple_verb))},
        {"$type": "game__bsa__ActionSeq_RangeKeepMove",
         "AinPath": "Work/AI/Root/Enemy_Stalchild_LandBattle.actionseq.root.ain"}]})
    fight = fake_ainb(nodes=("QueryBSAGetActionVerb",) + tuple(fight_nodes), verbs=asks)
    gai = {BRAIN: fake_brain_root() if brain is None else brain}  # (the game's brain roots are in AI.Global)
    (m if fight_in_pack else gai)[FIGHT_AI] = fight
    return m, gai


def check(members, gai, name="CoopForm_Stalchild"):
    return enemy_forms.check_form(members, "Enemy_Stalchild", name, gai, build.flatten_actor_param,
                                  build.ref_to_member)


class CheckFormVariationTest(unittest.TestCase):
    """design-form-actions-all P1: a row's command is checked by its full name (`Verb:Variation`), and a root_only row
    by the action root only."""

    def with_moves(self, extra):
        from unittest import mock
        moves = tuple(enemy_forms.MOVES["CoopForm_Stalchild"]) + tuple(extra)
        return mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Stalchild": moves})

    def test_a_variation_command_must_be_in_the_root(self):
        with self.with_moves((("Walk:Paralysis", 1, False),)):
            m, gai = checked_members(commands=STALCHILD_MOVES + ["Walk:Paralysis"])
            self.assertEqual(check(m, gai), 1)
            m, gai = checked_members()  # (no Walk:Paralysis in its root: the plain Walk is not it)
            with self.assertRaisesRegex(enemy_forms.FormError, "no Walk:Paralysis command"):
                check(m, gai)

    def test_a_variation_needs_its_plain_verb_asked_unless_root_only(self):
        with self.with_moves((("Jump:Chance", 13, False),)):
            m, gai = checked_members(commands=STALCHILD_MOVES + ["Jump:Chance"])
            with self.assertRaisesRegex(enemy_forms.FormError, "asks Jump:Chance"):
                check(m, gai)
        with self.with_moves((("Jump:Chance", 13, True),)):
            m, gai = checked_members(commands=STALCHILD_MOVES + ["Jump:Chance"])
            self.assertEqual(check(m, gai), 1)

    def test_root_only_still_needs_the_command(self):
        with self.with_moves((("LargeAttack", 113, True),)):
            m, gai = checked_members()
            with self.assertRaisesRegex(enemy_forms.FormError, "no LargeAttack command"):
                check(m, gai)


class CheckFormTest(unittest.TestCase):
    """A kind is made only when the game can drive it (forms-kinds-342): its fight AI names an ask node and its
    action root plays every move the hook asks."""

    def test_a_drivable_kind_passes(self):
        m, gai = checked_members()
        self.assertEqual(check(m, gai), 1)  # (it keeps one AI file: its action root)

    def test_no_ask_node_is_needed(self):
        # P-AI (forms-ai-off-342-3: the pad asks with no node, as the game does at main+0xc3290): a fight AI with no
        # ask node no longer leaves a kind out; the form keeps none of it.
        m, gai = checked_members(fight_nodes=())
        self.assertEqual(check(m, gai), 1)

    def test_a_fight_ai_in_ai_global_counts_only_with_it(self):
        m, gai = checked_members(fight_in_pack=False)
        self.assertEqual(check(m, gai), 1)
        with self.assertRaisesRegex(enemy_forms.FormError, "asks Walk"):
            check(m, {BRAIN: gai[BRAIN]})  # (its asks are read from it)

    def test_a_move_the_action_root_lacks_is_left_out(self):
        m, gai = checked_members(commands=["Walk", "Run", "BasicAttack", "Disappear", "Appear:Fast", "Wait"])
        with self.assertRaisesRegex(enemy_forms.FormError, "no Appear command"):
            check(m, gai)  # (a variation is not the plain command the hook asks)

    def test_no_fight_verb_needed_or_unknown_kind(self):
        m, gai = checked_members()
        sched = byml.loads(m[SCHED])
        sched["BrainVerbs"] = [v for v in sched["BrainVerbs"] if enemy_forms._num(v["BrainVerb"]) != LAND]
        m[SCHED] = byml.dumps(sched)
        self.assertEqual(check(m, gai), 1)  # (P-AI: no brain verb is held)
        with self.assertRaisesRegex(enemy_forms.FormError, "not a kind"):
            check(*checked_members(), name="CoopForm_Nothing")
        m, gai = checked_members()
        del m[CONT]
        with self.assertRaisesRegex(enemy_forms.FormError, "asks Appear"):
            check(m, gai)  # (its Simple container's verb was the only ask of Appear)
        m, gai = checked_members()
        sched = byml.loads(m[SCHED])
        sched["UseCustomScheduler"] = True
        m[SCHED] = byml.dumps(sched)
        with self.assertRaisesRegex(enemy_forms.FormError, "custom scheduler"):
            check(m, gai)

    def test_every_move_must_be_one_its_own_ai_asks(self):
        # (review-a105-3: a move the enemy's AI never asks may need what only its AI sets up)
        m, gai = checked_members(asks=(40, 96, 112), simple_verb="Appear")
        with self.assertRaisesRegex(enemy_forms.FormError, "asks Walk"):
            check(m, gai)
        m, gai = checked_members(simple_verb="Wait")
        with self.assertRaisesRegex(enemy_forms.FormError, "asks Appear"):
            check(m, gai)  # Appear only asked by the Simple container's own verb
        m, gai = checked_members(fight_in_pack=False)
        self.assertEqual(check(m, gai), 1)  # asks read from AI.Global too
        m, gai = checked_members()
        self.assertEqual(enemy_forms.asked_verbs(m, gai, byml.loads(m[BSA]), build.ref_to_member, {"Appear": 95}),
                         {1, 40, 95, 96, 112})

    def test_a_kind_whose_kept_ai_starts_an_event_or_writes_gamedata_is_left_out(self):
        # P7 (review-a105-6): Nabooru's Iron Knuckle and the Gerudo Thief start their fight event from the brain root
        # (BossCommon.StartEvent.module); the Thief's InterruptDie writes its GameData (a save write). A form must not.
        # P-AI: the brain root and the fight AI are not the form's (dropped), so only its action layer counts.
        self.assertEqual(enemy_forms.FORM_REFUSED_NODES, ("StartEvent", "SetNonStructGameData", "SetGameData"))
        for node in ("BossCommon.StartEvent.module", "OneShotSetNonStructGameDataBool"):
            with self.subTest(node=node):
                m, gai = checked_members()
                m[BRAIN] = fake_brain_root(extra=(node,))
                self.assertEqual(check(m, gai), 1)  # (the brain root is dropped with it)
                m, gai = checked_members(fight_in_pack=False,
                                         fight_nodes=("ExecuteBSAInvokeActionVerbWithArgs", node))
                self.assertEqual(check(m, gai), 1)  # (the fight AI too)
                # ... but in the action root, or in a module of it (pack or AI.Global), it is the form's
                m, gai = checked_members()
                m[AI] = fake_ainb(commands=STALCHILD_MOVES, nodes=("ExecuteGenericDummyAction", node))
                with self.assertRaisesRegex(enemy_forms.FormError, "kept AI starts an event or writes GameData"):
                    check(m, gai)
        m, gai = checked_members()
        bsa = byml.loads(m[BSA])
        sched = byml.loads(m[SCHED])
        self.assertEqual(enemy_forms.refused_nodes(m, gai, bsa, sched, build.ref_to_member), [])

    def test_a_move_that_ends_the_actor_is_refused(self):
        # design-form-kinds-families-0143 R2 (F6): a mapped command whose tree (its root node, every link, every
        # module it runs, pack or AI.Global) holds a FORM_FATAL_NODES node would delete the form: Guay's Disappear.
        from unittest import mock
        self.assertEqual(enemy_forms.FORM_FATAL_NODES, ("DeleteThisActor", "ActorSleepThis", "DeathRequestDeath"))
        moves = (("Walk", 1, False), ("Disappear", 96, False))
        cmds = [("Walk", 0), ("Disappear", 1), ("Wait", 0), ("Fly", 4)]
        module = "AI/Guay.action.disappear.module.ainb"
        for fatal in ("OneShotGenericDeleteThisActor", "OneShotActorSleepThis", "OneShotDeathRequestDeath"):
            for in_pack in (True, False):
                with self.subTest(node=fatal, module_in_pack=in_pack), \
                        mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Stalchild": moves}), \
                        mock.patch.dict(enemy_forms.FATAL_KEPT, {"CoopForm_Stalchild": ()}):  # (as a new row)
                    m, gai = checked_members()
                    # Disappear (node 1) -> a selector (2) -> the module (3); the fatal node only in the module
                    m[AI] = fake_tree_ainb(cmds, ("ExecuteGenericDummyAction", "Root", "SelectorBool",
                                                  "Guay.action.disappear.module", "ExecuteFly"), {1: [2], 2: [3]})
                    (m if in_pack else gai)[module] = fake_tree_ainb(
                        [("Root", 0)], ("Sequential", "ExecuteGenericDummyAction", fatal), {0: [1, 2]})
                    with self.assertRaisesRegex(enemy_forms.FormError, "move ends the actor: Disappear " + fatal):
                        check(m, gai)
                    self.assertEqual(enemy_forms.fatal_moves(m, gai, m[AI], ["Walk", "Wait"]), [])
        with mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Stalchild": moves}):
            # the fatal node in a command no row maps (Fly, node 4 -> 5) is not the form's concern
            m, gai = checked_members()
            m[AI] = fake_tree_ainb(cmds, ("ExecuteGenericDummyAction", "Root", "SelectorBool", "ExecuteGenericDummy",
                                          "ExecuteFly", "OneShotGenericDeleteThisActor"), {1: [2], 2: [3], 4: [5]})
            self.assertEqual(check(m, gai), 1)
            self.assertEqual(enemy_forms.fatal_moves(m, gai, m[AI], ["Fly"]),
                             [("Fly", "OneShotGenericDeleteThisActor")])

    def test_the_shipped_sinks_are_kept(self):
        # FATAL_KEPT: the Stalchild's Disappear and the Baby Dodongo's Dive reach a FORM_FATAL_NODES node in the dump
        # romfs and ship since 0.13 (the hide pair's sink); no other row is kept, and every kept move is a row's move.
        self.assertEqual(enemy_forms.FATAL_KEPT,
                         {"CoopForm_Stalchild": ("Disappear",), "CoopForm_BabyDodongo": ("Dive",)})
        for actor, kept in enemy_forms.FATAL_KEPT.items():
            self.assertTrue(set(kept) <= {c for c, _, _ in enemy_forms.MOVES[actor]})
        m, gai = checked_members()
        m[AI] = fake_tree_ainb([(c, 1 if c == "Disappear" else 0) for c in STALCHILD_MOVES],
                               ("ExecuteGenericDummyAction", "OneShotGenericDeleteThisActor"))
        self.assertEqual(check(m, gai), 1)  # (the Stalchild's own Disappear: kept)
        from unittest import mock
        with mock.patch.dict(enemy_forms.FATAL_KEPT, {"CoopForm_Stalchild": ()}):
            with self.assertRaisesRegex(enemy_forms.FormError, "move ends the actor: Disappear"):
                check(m, gai)

    def test_the_flyers_ask_walk_and_the_swoop_only(self):
        # design-form-kinds-families-0143 phase 1 (appendix A): the four flyers, after the 20 shipped rows.
        self.assertEqual([a for _, a in enemy_forms.FORMS[20:24]],
                         ["CoopForm_Keese", "CoopForm_Keese_Fire", "CoopForm_Keese_Ice", "CoopForm_Guay"])
        for _, actor in enemy_forms.FORMS[20:24]:
            self.assertEqual(enemy_forms.MOVES[actor], (("Walk", 1, False), ("BasicAttack", 112, False)))
        self.assertEqual(enemy_forms.COMMON_MOVES, (("Wait", 40, False),))  # (every row's rest, unchanged)
        self.assertEqual(len(enemy_forms.KINDS), 50)  # (+ phase 2's five floaters, phase 3's three ground kinds, phase 4's four)

    def test_the_floaters_ask_their_own_moves(self):
        # design-form-kinds-families-0143 phase 2 (appendix B): the five floaters, after the flyers.
        self.assertEqual([a for _, a in enemy_forms.FORMS[24:29]],
                         ["CoopForm_Bubble_Blue", "CoopForm_Bubble_White", "CoopForm_Bubble_Red", "CoopForm_Poe",
                          "CoopForm_Biri"])
        dash = ("Dash:Patrol", 169, False)
        self.assertEqual(enemy_forms.MOVES["CoopForm_Bubble_Blue"],
                         (("Walk", 1, False), ("BasicAttack", 112, False), dash))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Bubble_White"], enemy_forms.MOVES["CoopForm_Bubble_Blue"])
        self.assertEqual(enemy_forms.MOVES["CoopForm_Bubble_Red"],
                         (("Walk", 1, False), ("JumpAttack", 114, False), dash))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Poe"],
                         (("Walk", 1, False), ("BasicAttack", 112, False), ("Transform", 100, False)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Biri"],
                         (("Walk", 1, False), ("BasicAttack", 112, False), ("Jump", 13, False)))
        # the Poe never maps Vanish (its tree reaches OneShotDeathRequestDeath, R2), no row maps it
        for actor, moves in enemy_forms.MOVES.items():
            self.assertNotIn("Vanish", [c.split(":")[0] for c, _, _ in moves], actor)
        self.assertEqual(enemy_forms.FATAL_KEPT,
                         {"CoopForm_Stalchild": ("Disappear",), "CoopForm_BabyDodongo": ("Dive",)})
        # the Poe's lantern is a component (ActorHolderRef) the form keeps
        self.assertNotIn("ActorHolderRef", enemy_forms.FORM_DROP_COMPONENTS)

    def test_the_ground_kinds_ask_their_walk_and_a_root_only_attack(self):
        # design-form-kinds-families-0143 phase 3 (appendix C): Floormaster, Gohma Larva, Armos after the floaters;
        # each attack root_only (F3). Floormaster maps no Hide (its tree reaches OneShotDeathRequestDeath, R2); the
        # Leevers are left out (check_form: no EnemyAttack body sensor) and no row maps Disappear but the shipped sinks.
        self.assertEqual([a for _, a in enemy_forms.FORMS[29:32]],
                         ["CoopForm_Floormaster", "CoopForm_Gohma_Larva", "CoopForm_Amos"])
        self.assertEqual(enemy_forms.MOVES["CoopForm_Floormaster"],
                         (("Walk", 1, False), ("Run", 4, False), ("RushAttack", 116, True)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Gohma_Larva"], (("Walk", 1, False), ("BasicAttack", 112, True)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Amos"],
                         (("BattleRun", 203, True), ("BasicAttack", 112, True), ("Rest", 262, False),
                          ("GetUp", 90, False)))
        for actor in ("CoopForm_Leever", "CoopForm_Leever_Big"):
            self.assertNotIn(actor, enemy_forms.MOVES)
        self.assertNotIn("Hide", [c for c, _, _ in enemy_forms.MOVES["CoopForm_Floormaster"]])
        for actor, moves in enemy_forms.MOVES.items():
            if any(c == "Disappear" for c, _, _ in moves):
                self.assertIn(actor, ("CoopForm_Stalchild", "CoopForm_Freezard", "CoopForm_Bari"), actor)
        self.assertEqual(enemy_forms.REST_ROOT_ONLY, ("CoopForm_Biri",))  # (the Leevers' rows are out)

    def test_the_shooters_and_turrets_ask_their_own_turn_and_attack(self):
        # design-form-kinds-families-0143 phase 4 (appendix D): Octorok, Moblin with club, Green Bubble, Deku Baba after
        # the ground kinds. A turret's stick is its own Turn (root_only where none of its AI asks it); three shoot
        # (FORM_SHOTS, R3); the Peahat is left out (no EnemyAttack body sensor).
        self.assertEqual([a for _, a in enemy_forms.FORMS[32:36]],
                         ["CoopForm_Octorok", "CoopForm_Moblin_Club", "CoopForm_Bubble_Green", "CoopForm_Dekubaba"])
        self.assertEqual(enemy_forms.MOVES["CoopForm_Octorok"],
                         (("Turn", 22, True), ("BasicAttack", 112, False), ("Hide", 92, False), ("Wait", 40, False)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Moblin_Club"],
                         (("Turn", 22, True), ("BasicAttack", 112, False), ("Search", 73, False)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Bubble_Green"],
                         (("Walk", 1, False), ("BasicAttack", 112, False), ("Dash:Patrol", 169, False)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_Dekubaba"],
                         (("Turn", 22, False), ("BasicAttack", 112, False), ("Dive", 93, False)))
        self.assertNotIn("CoopForm_Peahat", enemy_forms.MOVES)
        self.assertEqual(enemy_forms.FORM_SHOTS, {"CoopForm_Octorok": "Octorok_Bullet",
                                                  "CoopForm_Moblin_Club": "Enemy_MoblinClub_ShockWave",
                                                  "CoopForm_Bubble_Green": "Bubble_Green_Bullet_Aura"})
        for name in enemy_forms.FORM_SHOTS:
            self.assertIn(name, enemy_forms.MOVES)
        self.assertEqual(enemy_forms.shot_name("CoopForm_Octorok"), "CoopFormShot_Octorok")
        self.assertEqual(enemy_forms.shot_copy_name("CoopForm_Octorok"), "CoopFormShotCopy_Octorok")
        with self.assertRaises(enemy_forms.FormError):
            enemy_forms.shot_name("Enemy_Octorok")

    def test_the_water_kinds_ask_their_own_moves(self):
        # design-form-kinds-families-0143 phase 5 (appendix E): Stinger and Shell Blade after the shooters, each mapping
        # only what its own AI asks (N6 guessed: the hook logs it); no shot, no root-only move.
        self.assertEqual([a for _, a in enemy_forms.FORMS[36:38]], ["CoopForm_Stinger", "CoopForm_ShellBlade"])
        self.assertEqual(enemy_forms.MOVES["CoopForm_Stinger"],
                         (("Walk", 1, False), ("BasicAttack", 112, False), ("Dive", 93, False), ("JumpOut", 91, False)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_ShellBlade"], (("Swim", 84, False), ("BasicAttack", 112, False)))
        for actor in ("CoopForm_Stinger", "CoopForm_ShellBlade"):
            self.assertNotIn(actor, enemy_forms.FORM_SHOTS)
            self.assertNotIn(actor, enemy_forms.REST_ROOT_ONLY)

    def test_the_wall_and_thread_kinds_turn_and_bite(self):
        # design-form-kinds-families-0143 phase 6 (appendix F): Skullwalltula and Skulltula after the water kinds; their
        # stick is the root's Turn (root_only: none of their AI asks it), L their asked LockOnWait.
        self.assertEqual([a for _, a in enemy_forms.FORMS[38:40]], ["CoopForm_Skullwalltula", "CoopForm_Skulltula"])
        for actor in ("CoopForm_Skullwalltula", "CoopForm_Skulltula"):
            self.assertEqual(enemy_forms.MOVES[actor],
                             (("Turn", 22, True), ("BasicAttack", 112, False), ("LockOnWait", 65, False)), actor)
            self.assertNotIn(actor, enemy_forms.FORM_SHOTS)

    def test_the_mini_bosses_ask_their_own_moves(self):
        # design-form-kinds-families-0143 phase 7 (appendix G): Dark Link, Poe Meg, Amy, Beth, Joelle after the wall
        # kinds. Dark Link's swings root_only (no AI asks them); Meg's Walk root_only and her Disappear not mapped (it makes
        # her MegDummy copies); the three sisters ask the Poe's moves.
        self.assertEqual([a for _, a in enemy_forms.FORMS[40:45]],
                         ["CoopForm_MiddleBoss_DarkLink", "CoopForm_MiddleBoss_Poe_Meg", "CoopForm_Poe_Amy",
                          "CoopForm_Poe_Beth", "CoopForm_Poe_Joelle"])
        self.assertEqual(enemy_forms.MOVES["CoopForm_MiddleBoss_DarkLink"],
                         (("Walk", 1, False), ("BasicAttack", 112, True), ("Charge", 67, True), ("Dash", 169, False),
                          ("JumpAttack", 114, True), ("BackFlip", 10, True), ("SideStep:Left", 8, True), ("SideStep:Right", 8, True),
                          ("Rolling", 99, False)))
        self.assertEqual(enemy_forms.MOVES["CoopForm_MiddleBoss_Poe_Meg"],
                         (("Walk", 1, True), ("BasicAttack", 112, False), ("Provoke", 80, False), ("Cower", 89, False)))
        for sister in ("CoopForm_Poe_Amy", "CoopForm_Poe_Beth", "CoopForm_Poe_Joelle"):
            self.assertEqual(enemy_forms.MOVES[sister], enemy_forms.MOVES["CoopForm_Poe"], sister)

    def test_the_composer_brothers_ask_the_poes_moves(self):
        # design-forms-missing-kinds-0152 phase 2: Sharp and Flat after the mini-bosses. The Big Poe and the field Poe are
        # no rows (no EnemyAttack sensor; the romfs test pins it).
        self.assertEqual([a for _, a in enemy_forms.FORMS[45:47]], ["CoopForm_Poe_Sharp", "CoopForm_Poe_Flat"])
        for brother in ("CoopForm_Poe_Sharp", "CoopForm_Poe_Flat"):
            self.assertEqual(enemy_forms.MOVES[brother], enemy_forms.MOVES["CoopForm_Poe"], brother)
            self.assertNotIn(brother, enemy_forms.FORM_SHOTS)
        self.assertEqual(len(enemy_forms.KINDS), 50)

    def test_the_big_green_bubble_and_the_bari_ask_their_own_moves(self):
        # design-forms-missing-kinds-0152 phase 3, after Flat. The Skull Kid is no row (its one attack is a shot).
        self.assertEqual([a for _, a in enemy_forms.FORMS[47:49]], ["CoopForm_Bubble_Green_Big", "CoopForm_Bari"])
        self.assertEqual({c for c, _, root_only in enemy_forms.MOVES["CoopForm_Bubble_Green_Big"] if root_only},
                         {"BasicAttack", "RushAttack", "JumpAttack"})
        self.assertFalse(any(root_only for _, _, root_only in enemy_forms.MOVES["CoopForm_Bari"]))
        self.assertEqual(enemy_forms.FORM_DROP_HOLDER, ("CoopForm_Bari", "CoopForm_DeadHand"))
        for actor in ("CoopForm_Bubble_Green_Big", "CoopForm_Bari"):
            self.assertIsNone(enemy_forms.form_shot_source(actor))
        self.assertNotIn("CoopForm_SkullKid", enemy_forms.MOVES)

    def test_dead_hand_never_maps_its_appear(self):
        # design-forms-missing-kinds-0152 phase 4, after the Bari: its Appear writes the save. The Mad Scrub is no row (its
        # one attack is a shot).
        self.assertEqual([a for _, a in enemy_forms.FORMS[49:]], ["CoopForm_DeadHand"])
        self.assertEqual(enemy_forms.MOVES["CoopForm_DeadHand"],
                         (("Walk", 1, True), ("BasicAttack", 112, False), ("Walk:Crouch", 1, True),
                          ("StandUp", 85, False)))
        self.assertIsNone(enemy_forms.form_shot_source("CoopForm_DeadHand"))
        self.assertNotIn("CoopForm_Scrub_Mad", enemy_forms.MOVES)

    def test_a_refused_node_only_an_unmapped_command_reaches_is_not_the_forms(self):
        # design-forms-missing-kinds-0152 R-reach (Dead Hand's Appear): the hook never runs an ask on a form that is not
        # ours, so a save write only an unmapped command reaches can not run. Mapped, or reached by a hit reaction, Land,
        # another command of the form or another kept root, it is refused as before.
        from unittest import mock
        bad = "OneShotSetGameDataBool"
        module = "AI/Fake.action.record.module.ainb"
        nodes = ("ExecuteGenericDummyAction", "SelectorBool", "Fake.action.record.module")

        def made(extra, links=None, **more):
            m, gai = checked_members()
            cmds = [(c, 0) for c in STALCHILD_MOVES] + [(c, 1) for c in extra]
            m[AI] = fake_tree_ainb(cmds, nodes, links or {1: [2]})
            m[module] = fake_tree_ainb([("Root", 0)], ("Sequential", bad), {0: [1]})
            m.update(more.get("members", {}))
            gai.update(more.get("shared", {}))
            return m, gai

        def refused(m, gai):
            with self.assertRaisesRegex(enemy_forms.FormError, "record.module.ainb " + bad):
                check(m, gai)

        self.assertEqual(check(*made(["Hide"])), 2)  # (the action root and the module: both still kept files)
        m, gai = made(["Hide"])
        bsa, sched = byml.loads(m[BSA]), byml.loads(m[SCHED])
        self.assertEqual(enemy_forms.refused_nodes(m, gai, bsa, sched, build.ref_to_member), [(module, bad)])
        with mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Stalchild": tuple(enemy_forms.MOVES["CoopForm_Stalchild"])
                                                 + (("Hide", 92, True),)}):
            refused(*made(["Hide"]))
        for world in ("InterruptDie", "InterruptSmallHit:Back", "Land", "Fall", "None"):
            with self.subTest(command=world):
                refused(*made(["Hide", world]))
        refused(*made(["Hide"], links={0: [2], 1: [2]}))  # (a move of the row runs the module too)
        refused(*made([]))  # (a pack file no command reaches: nothing proves it never runs)
        interrupt = {"AI/EnemyCommon.interruptseq.root.ainb": fake_ainb(nodes=("Fake.action.record.module",))}
        refused(*made(["Hide"], shared=interrupt))

    def test_the_rest_is_root_only_only_for_rest_root_only_kinds(self):
        # design-form-kinds-families-0143 R1: Wait 40 stays every kind's rest; check_form takes it as root_only only
        # for a kind in REST_ROOT_ONLY (Biri: its root has Wait, none of its AI asks it).
        from unittest import mock
        self.assertEqual(enemy_forms.REST_ROOT_ONLY, ("CoopForm_Biri",))
        self.assertEqual(enemy_forms.common_moves("CoopForm_Biri"), (("Wait", 40, True),))
        for _, actor in enemy_forms.FORMS:
            if actor != "CoopForm_Biri":
                self.assertEqual(enemy_forms.common_moves(actor), (("Wait", 40, False),), actor)
        no_wait_asked = (1, 96, 112)
        m, gai = checked_members(asks=no_wait_asked)
        with self.assertRaisesRegex(enemy_forms.FormError, "asks Wait"):
            check(m, gai)
        with mock.patch.object(enemy_forms, "REST_ROOT_ONLY", ("CoopForm_Stalchild",)):
            self.assertEqual(check(m, gai), 1)
            # root-only still needs the command in the root
            m, gai = checked_members(asks=no_wait_asked, commands=[c for c in STALCHILD_MOVES if c != "Wait"])
            with self.assertRaisesRegex(enemy_forms.FormError, "no Wait command"):
                check(m, gai)

    @unittest.skipUnless(os.environ.get("COOP_TEST_ROMFS"), "needs the game's romfs (COOP_TEST_ROMFS)")
    def test_every_row_passes_check_form_on_the_romfs(self):
        # design-form-kinds-families-0143 phase 1: check_form passes every row (the flyers too) on the game's own
        # packs, and a Guay row mapping Disappear is refused by R2.
        from unittest import mock
        from puppet_pack import sarc, zs
        romfs = os.environ["COOP_TEST_ROMFS"]
        dicts = zs.Dicts.from_romfs(romfs)

        def read(path):
            with open(path, "rb") as f:
                return sarc.read(dicts.decompress(f.read()))

        gai = enemy_forms.read_ai_global(os.path.join(romfs, "Pack"), read)
        packs = {}
        for enemy, actor, _ in enemy_forms.KINDS:
            with self.subTest(actor=actor):
                packs[enemy] = read(os.path.join(romfs, "Pack", "Actor", enemy + ".pack.zs"))
                self.assertGreater(enemy_forms.check_form(packs[enemy], enemy, actor, gai, build.flatten_actor_param,
                                                          build.ref_to_member), 0)
        # design-form-kinds-families-0143 phase 2: the Poe's Vanish is refused by R2, the Biri passes only by
        # REST_ROOT_ONLY, the Poe's lantern (ActorHolder, Weapon_PoeCantera) is in its pack.
        poe = enemy_forms.MOVES["CoopForm_Poe"] + (("Vanish", 101, False),)
        with mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Poe": poe}):
            with self.assertRaisesRegex(enemy_forms.FormError, "move ends the actor: Vanish"):
                enemy_forms.check_form(packs["Enemy_Poe"], "Enemy_Poe", "CoopForm_Poe", gai,
                                       build.flatten_actor_param, build.ref_to_member)
        with mock.patch.object(enemy_forms, "REST_ROOT_ONLY", ()):
            with self.assertRaisesRegex(enemy_forms.FormError, "no AI of Enemy_Biri asks Wait"):
                enemy_forms.check_form(packs["Enemy_Biri"], "Enemy_Biri", "CoopForm_Biri", gai,
                                       build.flatten_actor_param, build.ref_to_member)
        # design-forms-missing-kinds-0152 phase 2: Sharp's and Flat's Vanish is refused too; the Big Poe and the field Poe
        # have no EnemyAttack body sensor, so they are not rows (the rest of the check passes: root-only moves).
        for brother in ("Enemy_Poe_Sharp", "Enemy_Poe_Flat"):
            actor = "CoopForm_" + brother[len("Enemy_"):]
            with mock.patch.dict(enemy_forms.MOVES, {actor: poe}):
                with self.assertRaisesRegex(enemy_forms.FormError, "move ends the actor: Vanish"):
                    enemy_forms.check_form(packs[brother], brother, actor, gai, build.flatten_actor_param,
                                           build.ref_to_member)
        # Phase 3: nor has the Skull Kid (its one attack is its shot); the Bari's holder is what makes its Biris.
        poes = (("Walk", 1, True), ("BasicAttack", 112, True), ("Transform", 100, True))
        skull = (("Walk", 1, True), ("BasicAttack:once", 112, True), ("Jump", 13, False))
        scrub = (("Run", 4, True), ("BasicAttack", 112, True), ("Hide", 92, False), ("GetUp", 90, False))
        for enemy, row in (("Enemy_Poe_Big", poes), ("Enemy_Poe_Hyrule", poes), ("Enemy_SkullKid", skull),
                           ("Enemy_Scrub_Mad", scrub)):  # (phase 4: the Mad Scrub's one attack is a shot too)
            actor = "CoopForm_" + enemy[len("Enemy_"):]
            pack = read(os.path.join(romfs, "Pack", "Actor", enemy + ".pack.zs"))
            with mock.patch.dict(enemy_forms.MOVES, {actor: row}), \
                    mock.patch.object(enemy_forms, "REST_ROOT_ONLY", (actor,)):
                with self.assertRaisesRegex(enemy_forms.FormError, "no EnemyAttack sensor"):
                    enemy_forms.check_form(pack, enemy, actor, gai, build.flatten_actor_param, build.ref_to_member)
        # Phase 4 (R-reach): the rows before Dead Hand hold no refused node at all, so the rule changes none of their answers;
        # Dead Hand is refused with its Appear mapped, the Mad Scrub's Do too, and a hit reaction's write (the Deku Scrub's
        # small hit) stays refused.
        def refused(enemy, moves=None):
            pack = packs.get(enemy) or read(os.path.join(romfs, "Pack", "Actor", enemy + ".pack.zs"))
            bsa = byml.loads(pack[build.ref_to_member(dict(build.flatten_actor_param(pack, enemy))["BSARef"])])
            sched = byml.loads(pack[build.ref_to_member(bsa["SchedulerParamPath"])])
            return [t for _, t in enemy_forms.refused_nodes(pack, gai, bsa, sched, build.ref_to_member, moves)]

        for enemy, _ in enemy_forms.FORMS[:49]:
            self.assertEqual(refused(enemy), [], enemy)
        hand = enemy_forms.MOVES["CoopForm_DeadHand"]
        self.assertEqual(refused("Enemy_DeadHand"), ["OneShotSetGameDataBool"])
        self.assertEqual(refused("Enemy_DeadHand", hand), [])
        with mock.patch.dict(enemy_forms.MOVES, {"CoopForm_DeadHand": hand + (("Appear", 95, False),)}):
            with self.assertRaisesRegex(enemy_forms.FormError, "appear.module.ainb OneShotSetGameDataBool"):
                enemy_forms.check_form(packs["Enemy_DeadHand"], "Enemy_DeadHand", "CoopForm_DeadHand", gai,
                                       build.flatten_actor_param, build.ref_to_member)
        self.assertEqual(refused("Enemy_Scrub_Mad", scrub), [])
        self.assertEqual(refused("Enemy_Scrub_Mad", scrub + (("Do", 0, True),)), ["OneShotSetNonStructGameDataBool"])
        self.assertEqual(refused("Enemy_Scrub_Deku", scrub), ["OneShotSetNonStructGameDataBool"])
        hands = build.ref_to_member(
            dict(build.flatten_actor_param(packs["Enemy_DeadHand"], "Enemy_DeadHand"))["ActorHolderRef"])
        self.assertIn(b"Enemy_DeadHand_Hand", packs["Enemy_DeadHand"][hands])
        split = build.ref_to_member(dict(build.flatten_actor_param(packs["Enemy_Bari"], "Enemy_Bari"))["ActorHolderRef"])
        self.assertIn(b"Enemy_Biri", packs["Enemy_Bari"][split])
        holder = build.ref_to_member(dict(build.flatten_actor_param(packs["Enemy_Poe"], "Enemy_Poe"))["ActorHolderRef"])
        self.assertIn(b"Weapon_PoeCantera", packs["Enemy_Poe"][holder])
        # design-form-kinds-families-0143 phase 3: the Floormaster's Hide (its divide) and the Leevers' Disappear are
        # refused by R2; the Leevers fail the attack rule (no EnemyAttack body sensor), so they are not rows.
        floor = enemy_forms.MOVES["CoopForm_Floormaster"] + (("Hide", 92, False), ("Appear", 95, False))
        with mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Floormaster": floor}):
            with self.assertRaisesRegex(enemy_forms.FormError, "move ends the actor: Hide OneShotDeathRequestDeath"):
                enemy_forms.check_form(packs["Enemy_Floormaster"], "Enemy_Floormaster", "CoopForm_Floormaster", gai,
                                       build.flatten_actor_param, build.ref_to_member)
        for enemy, run in (("Enemy_Leever", (("Run", 4, False),)),
                           ("Enemy_Leever_Big", (("Run", 4, False), ("RushAttack", 116, False)))):
            actor = "CoopForm_" + enemy[len("Enemy_"):]
            pack = read(os.path.join(romfs, "Pack", "Actor", enemy + ".pack.zs"))
            with mock.patch.dict(enemy_forms.MOVES, {actor: run}), \
                    mock.patch.object(enemy_forms, "REST_ROOT_ONLY", (actor,)):
                with self.assertRaisesRegex(enemy_forms.FormError, "no EnemyAttack sensor"):
                    enemy_forms.check_form(pack, enemy, actor, gai, build.flatten_actor_param, build.ref_to_member)
            with mock.patch.dict(enemy_forms.MOVES, {actor: run + (("Disappear", 96, False),)}), \
                    mock.patch.object(enemy_forms, "REST_ROOT_ONLY", (actor,)):
                with self.assertRaisesRegex(enemy_forms.FormError, "move ends the actor: Disappear"):
                    enemy_forms.check_form(pack, enemy, actor, gai, build.flatten_actor_param, build.ref_to_member)
        # design-forms-missing-kinds-0152 phase 5: why neither the Leevers nor the Peahat are rows. The Leevers hurt by an
        # entity attack, but their Run asks for sand; the Peahat hurts by bodies on layer AttackAll, by no entity attack.
        common = read(os.path.join(romfs, *enemy_forms.FORM_SENSOR_HIT_PACK.split("/")))

        def hit_and_layers(enemy):
            pack = read(os.path.join(romfs, "Pack", "Actor", enemy + ".pack.zs"))
            comps = dict(build.flatten_actor_param(pack, enemy))
            merged = lambda ref: enemy_forms._merged(build.ref_to_member(ref), build.ref_to_member, pack, common)
            sensors = merged(merged(comps["PhysicsRef"])["ControllerSetPath"])["RigidBodySensorNamePathAry"]
            layers = {e["Name"]: merged(e["FilePath"]).get("LayerSensor") for e in sensors}
            return pack, merged(comps["SensorHitRef"]).get("IsUseAlwaysEntityAt"), layers

        for enemy in ("Enemy_Leever", "Enemy_Leever_Big"):
            pack, entity_at, layers = hit_and_layers(enemy)
            self.assertIs(entity_at, True, enemy)
            self.assertFalse({"EnemyAttack", "AttackAll"} & set(layers.values()), enemy)
            run = {**gai, **pack}["AI/Leever.action.Run.module.ainb"]
            self.assertIn(b"QueryPhysicsIsMaterialContactToSphere", run)
        pack, entity_at, layers = hit_and_layers("Enemy_Peahat")
        self.assertIsNot(entity_at, True)
        self.assertEqual({n for n, layer in layers.items() if layer == "AttackAll"}, {"Head", "Kick", "Tail"})
        self.assertNotIn("EnemyAttack", layers.values())
        with mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Peahat": (("Run", 4, False),)}):
            with self.assertRaisesRegex(enemy_forms.FormError, "no EnemyAttack sensor"):
                enemy_forms.check_form(pack, "Enemy_Peahat", "CoopForm_Peahat", gai, build.flatten_actor_param,
                                       build.ref_to_member)
        # design-forms-missing-kinds-0152 phase 6: why the Flare Dancer is no row. Its core has nothing that hurts; its fire
        # body does, but has no action root and runs round a centre by its own AI.
        flare = "Enemy_MiddleBoss_FlareDancer"
        pack, entity_at, layers = hit_and_layers(flare)
        self.assertIsNot(entity_at, True)
        self.assertFalse({"EnemyAttack", "AttackAll"} & set(layers.values()))
        with mock.patch.dict(enemy_forms.MOVES,
                             {"CoopForm_MiddleBoss_FlareDancer": (("Run", 4, False), ("Jump", 13, False))}):
            with self.assertRaisesRegex(enemy_forms.FormError, "no EnemyAttack sensor"):
                enemy_forms.check_form(pack, flare, "CoopForm_MiddleBoss_FlareDancer", gai, build.flatten_actor_param,
                                       build.ref_to_member)
        fire, entity_at, layers = hit_and_layers(flare + "_FireBody")
        self.assertIs(entity_at, True)
        self.assertIn("EnemyAttack", layers.values())
        self.assertNotIn("BSARef", dict(build.flatten_actor_param(fire, flare + "_FireBody")))
        self.assertIn(b"MoveCenterPos", fire["AI/" + flare + "_FireBody.root.ainb"])
        self.assertTrue(any(b"QueryFlareDancerFireBodyCalcCircleMoveDir" in data for member, data in fire.items()
                            if member.endswith(".ainb")))
        guay = enemy_forms.MOVES["CoopForm_Guay"] + (("Disappear", 96, False),)
        with mock.patch.dict(enemy_forms.MOVES, {"CoopForm_Guay": guay}):
            with self.assertRaisesRegex(enemy_forms.FormError, "move ends the actor: Disappear"):
                enemy_forms.check_form(packs["Enemy_Guay"], "Enemy_Guay", "CoopForm_Guay", gai,
                                       build.flatten_actor_param, build.ref_to_member)

    def test_the_refused_nodes_are_looked_for_in_every_kept_ai_file(self):
        # review-a105-6 (dbe8b3668): every root the form keeps (each action slot: ActionSlotSubAin, ActionSlotSPAin ...
        # in AI.Global; the hit reactions' interrupt root) and every module a node runs (`<X>.module`, followed
        # recursively: pack first, then AI.Global). The roots P-AI drops (utility, post-sensor, no-calc-skip) do not.
        bad = "OneShotSetNonStructGameDataBool"
        for key, kept in (("ActionSlotSubAin", True), ("ActionSlotSPAin", True), ("PostSensorUtilityAinPath", False),
                          ("NoCalcSkipUtilityAin", False), ("UtilityAinPath", False)):
            with self.subTest(root=key):
                m, gai = checked_members()
                bsa = byml.loads(m[BSA])
                bsa[key] = "Work/AI/Root/Enemy/Enemy_Other.sub.action.root.ain"
                m[BSA] = byml.dumps(bsa)
                gai["AI/Enemy_Other.sub.action.root.ainb"] = fake_ainb(nodes=(bad,))
                if kept:
                    with self.assertRaisesRegex(enemy_forms.FormError, "Enemy_Other.sub.action.root.ainb " + bad):
                        check(m, gai)
                else:
                    self.assertEqual(check(m, gai), 1)
        # The interrupt root (kept: the hit reactions), in AI.Global, runs a module that runs one that writes GameData.
        m, gai = checked_members()
        gai["AI/EnemyCommon.interruptseq.root.ainb"] = fake_ainb(nodes=("EnemyCommon.Die.module",))
        gai["AI/EnemyCommon.Die.module.ainb"] = fake_ainb(nodes=("ExecuteGenericDummyAction", "Inner.Record.module"))
        gai["AI/Inner.Record.module.ainb"] = fake_ainb(nodes=(bad,))
        with self.assertRaisesRegex(enemy_forms.FormError, "Inner.Record.module.ainb " + bad):
            check(m, gai)
        kept = enemy_forms.kept_ai_files(m, gai, byml.loads(m[BSA]), byml.loads(m[SCHED]), build.ref_to_member)
        self.assertIn("AI/EnemyCommon.interruptseq.root.ainb", kept)
        self.assertIn("AI/EnemyCommon.Die.module.ainb", kept)
        self.assertIn("AI/Inner.Record.module.ainb", kept)
        self.assertNotIn(BRAIN, kept)
        self.assertNotIn(FIGHT_AI, kept)
        # The pack's own copy of a module is the one read (pack first); a module in neither is skipped.
        m["AI/Inner.Record.module.ainb"] = fake_ainb(nodes=("ExecuteGenericDummyAction",))
        self.assertEqual(check(m, gai), 4)
        m, gai = checked_members()
        m[AI] = fake_ainb(commands=STALCHILD_MOVES, nodes=("Missing.Thing.module",))
        self.assertEqual(check(m, gai), 1)
        # Only P2-P6's files count for asked moves: a verb a shared module asks is not the enemy's own ask.
        m, gai = checked_members(asks=(40, 96, 112))
        m[BRAIN] = fake_brain_root(extra=("Shared.Walk.module",))
        gai["AI/Shared.Walk.module.ainb"] = fake_ainb(nodes=("ExecuteGenericDummyAction",), verbs=(1,))
        with self.assertRaisesRegex(enemy_forms.FormError, "asks Walk"):
            check(m, gai)

    def test_no_move_is_kept_unasked(self):
        # design-form-move P1 (3) R1: the Stalchild's Run left its row (its AS has no Run clip), so P1's one unasked
        # move is gone: no kind keeps a move its own AI does not ask, and no Run is checked for row 0.
        self.assertEqual(enemy_forms.P1_KEPT, {})
        self.assertNotIn(("Run", 4, False), enemy_forms.MOVES["CoopForm_Stalchild"])
        m, gai = checked_members()  # (STALCHILD_ASKS has no Run 4)
        self.assertEqual(check(m, gai), 1)
        m, gai = checked_members(commands=["Walk", "BasicAttack", "Disappear", "Appear", "Wait"])
        self.assertEqual(check(m, gai), 1)  # (no Run command needed any more)

    def test_the_form_brain_root_sets_no_brain_verb(self):
        # P-AI: the form's brain root is the player's one-node root; it must set and select no brain verb (so the
        # form stays in verb 0 and the copies' caller, which waits for a verb the brain chose, never sets one).
        enemy_forms.check_form_brain(player_brain())
        for nodes in (("OneShotBSABrainVerbSetter", "ExecuteGenericSetResultNone"), ("SelectorBSABrainVerbUpdater",)):
            with self.subTest(nodes=nodes):
                with self.assertRaisesRegex(enemy_forms.FormError, "sets or selects a brain verb"):
                    enemy_forms.check_form_brain(player_brain(nodes))
        with self.assertRaisesRegex(enemy_forms.FormError, "no node"):
            enemy_forms.check_form_brain(player_brain(()))
        with self.assertRaisesRegex(enemy_forms.FormError, "brain root"):
            enemy_forms.check_form_brain(b"AIB fake")
        with self.assertRaisesRegex(enemy_forms.FormError, "brain root"):
            enemy_forms.check_form_brain(fake_brain_root())  # (an enemy's: a brain verb selector)

    def test_brain_verb_cases_reads_the_selectors(self):
        from puppet_pack import ainb
        cases = ainb.brain_verb_cases(fake_brain_root(((1, 12), (62,))))
        self.assertEqual([i for i, _ in cases], [0, 1])
        self.assertEqual(cases[0][1], {1: 2, 12: 3})
        self.assertEqual(cases[1][1], {62: 4})  # (the OTHER link is no case)
        self.assertEqual(ainb.brain_verb_cases(fake_brain_root(((12,),), other=False))[0][1], {12: 1})
        self.assertEqual(ainb.brain_verb_cases(fake_ainb(nodes=["A"])), [])

    def test_ai_global_is_the_newest_product_pack(self):
        with tempfile.TemporaryDirectory() as pack:
            self.assertEqual(enemy_forms.read_ai_global(os.path.join(pack, "none"), None), {})
            self.assertEqual(enemy_forms.read_ai_global(pack, None), {})
            for n in ("AI.Global.Product.99.pack.zs", "AI.Global.Product.111.pack.zs", "AI.Global.Product.x.pack.zs",
                      "AIScheduleParam.pack.zs"):
                open(os.path.join(pack, n), "wb").close()
            seen = []
            self.assertEqual(enemy_forms.read_ai_global(pack, lambda p: seen.append(os.path.basename(p)) or {"a": b""}),
                             {"a": b""})
            self.assertEqual(seen, ["AI.Global.Product.111.pack.zs"])

    def test_ainb_readers(self):
        from puppet_pack import ainb
        data = fake_ainb(commands=["BasicAttack", "Jump:ToBehind"], nodes=["A", "B", "A"])
        self.assertEqual(ainb.command_names(data), ["BasicAttack", "Jump:ToBehind"])
        self.assertEqual(ainb.count_nodes(data, "A"), 2)
        self.assertEqual(ainb.count_nodes(data, "C"), 0)
        self.assertEqual(ainb.int_params(fake_ainb(nodes=["A"], verbs=(1, 112)), "ActionVerb"), [1, 112])
        self.assertEqual(ainb.int_params(data, "ActionVerb"), [])


class EnemyFormTest(unittest.TestCase):
    def test_the_form_keeps_only_its_action_layer(self):
        # Row 342 P-AI (forms-design-342 section 3): no brain, perception, utility or fight AI of the enemy's own.
        m, gai = checked_members()
        gai["AI/Enemy_Stalchild.utility.root.ainb"] = fake_ainb(nodes=("Stalchild.utility.Color.module",))
        m["AI/Stalchild.utility.Color.module.ainb"] = fake_ainb(nodes=("ExecuteGenericDummyAction",))
        m["AI/Stalchild.action.Walk.module.ainb"] = fake_ainb(nodes=("ExecuteGenericDummyAction",))
        m[AI] = fake_ainb(commands=STALCHILD_MOVES, nodes=("Stalchild.action.Walk.module",))
        m["AI/Unnamed.event.root.ainb"] = fake_ainb(nodes=("ExecuteGenericDummyAction",))  # (named by no root)
        bsa = byml.loads(m[BSA])
        bsa.update({"UtilityAinPath": "Work/AI/Root/Enemy_Stalchild.utility.root.ain",
                    "PostSensorUtilityAinPath": "Work/AI/Root/Enemy_Stalchild.utility.postsensor.root.ain",
                    "NoCalcSkipUtilityAin": "", "ActionSlotSubAin": ""})
        m[BSA] = byml.dumps(bsa)
        base = byml.loads(m[BASE])
        base["Components"].update({
            "PerceptionReceiverRef": "?Component/PerceptionReceiverParam/Enemy.game__component__PerceptionReceiverParam.bgyml",
            "PerceptionEmitterRef": "?Component/PerceptionEmitterParam/Enemy.game__component__PerceptionEmitterParam.bgyml",
            "AttentionSenderRef": "?Component/AttentionSenderParam/EnemyCommon_LockOn.game__component__AttentionSenderParam.bgyml"})
        m[BASE] = byml.dumps(base)
        files = form(m, gai=gai)
        comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        # Flat (no $parent), the enemy's own components, the player's affiliation, no save and no drops, no sight
        # and no lock-on (the player's own ActorParam has neither), its perception emitter kept (enemies see it).
        self.assertEqual(comps["ModelInfoRef"], "?Component/ModelInfo/Enemy_Stalchild.engine__component__ModelInfo.bgyml")
        self.assertEqual(comps["AffiliationRef"], "?" + PLAYER_AFF)
        for k in ("ActorGameDataSetting", "DropRef", "PerceptionReceiverRef", "AttentionSenderRef"):
            self.assertNotIn(k, comps)
        self.assertIn("PerceptionEmitterRef", comps)
        own_bsa = "Component/BSAParam/CoopForm_Stalchild.game__component__BSAParam.bgyml"
        self.assertEqual(comps["BSARef"], "?" + own_bsa)
        bsa = byml.loads(files[own_bsa])
        self.assertEqual(bsa["SchedulerParamPath"],
                         "Work/BSA/SchedulerParam/CoopForm_Stalchild.game__bsa__SchedulerParam.gyml")
        self.assertEqual(bsa["ActionSlotMainAin"], "Work/AI/Root/Enemy_Stalchild.action.root.ain")  # its own moves
        self.assertEqual(bsa["ActionSlotSubAin"], "")
        self.assertEqual(bsa["BrainAinPath"], "Work/AI/Root/Player.brain.root.ain")
        self.assertEqual(bsa["BrainAinPath"], enemy_forms.FORM_BRAIN_ROOT)
        for key in ("UtilityAinPath", "PostSensorUtilityAinPath", "NoCalcSkipUtilityAin"):
            self.assertEqual(bsa[key], "", key)
        self.assertEqual(files[PLAYER_BRAIN], player_brain())  # the player's own file, verbatim
        sched = byml.loads(files["BSA/SchedulerParam/CoopForm_Stalchild.game__bsa__SchedulerParam.bgyml"])
        enemy = byml.loads(enemy_members()[SCHED])
        self.assertEqual(sched["BrainVerbs"], [])  # no container: no fight, wander or event AI
        self.assertEqual(sched["MovementControlSeqParam"], "")  # no pathfinding movement control
        self.assertEqual(sched["InterruptSeqParam"], enemy["InterruptSeqParam"])  # its own hit reactions
        self.assertIs(sched["UseCustomScheduler"], False)
        # Its AI files: the action root and its modules; the fight AI, the utility root's module and the containers
        # are gone; a root no param names stays (nothing proves it is the enemy's AI).
        self.assertIn(AI, files)
        self.assertIn("AI/Stalchild.action.Walk.module.ainb", files)
        self.assertIn("AI/Unnamed.event.root.ainb", files)
        for gone in (FIGHT_AI, "AI/Stalchild.utility.Color.module.ainb", CONT, AP):
            self.assertNotIn(gone, files)
        self.assertFalse([k for k in files if enemy_forms._is_container(k)])
        self.assertEqual(enemy_forms.dropped_ai_files(m, gai, byml.loads(m[BSA]), byml.loads(m[SCHED]),
                                                      build.ref_to_member),
                         [FIGHT_AI, "AI/Stalchild.utility.Color.module.ainb"])
        # A module the action layer runs as well is kept, though a dropped root runs it too.
        m["AI/Enemy_Stalchild_LandBattle.actionseq.root.ainb"] = fake_ainb(nodes=("Stalchild.action.Walk.module",))
        self.assertIn("AI/Stalchild.action.Walk.module.ainb", form(m, gai=gai))

    def test_every_form_gets_the_no_battle_presentation(self):
        # review-a105-6 13: a mid-boss enemy's presentation (its BGM, its battle group) is never the form's.
        files = form()
        comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(comps["BattlePresentationRef"], "?" + NO_BGM)
        self.assertEqual(comps["BattlePresentationRef"], "?" + enemy_forms.FORM_BATTLE_PRESENTATION)
        self.assertIn(NO_BGM, files)  # the game's own member, kept from the enemy's pack
        self.assertEqual(byml.loads(files[NO_BGM]), {"BattlePresentationConditionList": []})  # unchanged
        # The others' copy is made from the form's files: the same presentation.
        copy, copy_files = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        copy_comps = byml.loads(copy_files[build.actor_param_path(copy)])["Components"]
        self.assertEqual(copy_comps["BattlePresentationRef"], "?" + NO_BGM)
        # A source with no presentation at all gets it too.
        m = enemy_members()
        ap = byml.loads(m[AP])
        del ap["Components"]["BattlePresentationRef"]
        m[AP] = byml.dumps(ap)
        comps = byml.loads(form(m)["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(comps["BattlePresentationRef"], "?" + NO_BGM)
        # A pack without the member is left out, never given an invented one.
        m = enemy_members()
        del m[NO_BGM]
        with self.assertRaises(enemy_forms.FormError):
            form(m)

    def test_every_other_enemy_file_is_kept(self):
        files = form()
        for k in (BASE, BSA, SCHED, AI, ISP, MCS):  # the AI roots load from the actor's own pack
            self.assertIn(k, files)
        self.assertNotIn(AP, files)
        self.assertEqual(files[AI], b"AIB fake")
        self.assertIn(PLAYER_AFF, files)
        self.assertIn(PLAYER_BB, files)  # what the player's affiliation names comes with it
        self.assertFalse([k for k in files if k.endswith(".ainb") and "CoopForm" in k])  # no AI file of ours (issue 198)

    def test_errors(self):
        m = enemy_members()
        del m[SCHED]
        with self.assertRaises(enemy_forms.FormError):
            form(m)
        m = enemy_members()
        del m[BSA]
        with self.assertRaises(enemy_forms.FormError):
            form(m)
        with self.assertRaises(enemy_forms.FormError):
            form(player_parts=({}, {}))
        with self.assertRaises(enemy_forms.FormError):
            enemy_forms.form_scheduler({"UseCustomScheduler": False})
        with self.assertRaisesRegex(enemy_forms.FormError, "custom scheduler"):  # (an AI root: the player's kind)
            enemy_forms.form_scheduler({"BrainVerbs": [], "UseCustomScheduler": True,
                                        "CustomSchedulerAin": "Work/AI/Root/Player.scheduler.root.ain"})
        pm, pc = player()
        del pm[PLAYER_BRAIN]
        with self.assertRaisesRegex(enemy_forms.FormError, "player's pack has no AI/Player.brain.root.ainb"):
            form(player_parts=(pm, pc))

    def test_row(self):
        row = enemy_forms.form_row({"__RowId": "Enemy_Stalchild", "ELinkUserName": "Enemy_Stalchild",
                                    "SLinkUserName": "Enemy_Stalchild", "CalcRadius": 30.0},
                                   "CoopForm_Stalchild", build.INFO_OVERRIDES)
        self.assertEqual(row["__RowId"], "CoopForm_Stalchild")
        self.assertEqual(row["ELinkUserName"], "Enemy_Stalchild")  # its effects and sounds play
        self.assertEqual(row["CalcRadius"], 100000.0)

    def test_the_hook_makes_the_same_forms(self):
        # The hook's rows (coop_enemy_forms_kinds.h kKinds): the same actors in the same order (row 0 the Stalchild,
        # the default), and the same verbs as the moves the pack checks (one source: each verb's command name here).
        # design-form-actions-all P1: the same moves by verb AND variation (the command's full name here), and the
        # same root-only marks.
        rows = hook_kinds()
        self.assertEqual([(e, a) for e, a, _, _ in rows], list(enemy_forms.FORMS))
        self.assertEqual(enemy_forms.FORMS[0], ("Enemy_Stalchild", "CoopForm_Stalchild"))

        def split(c):
            return c.split(":")[1] if ":" in c else ""

        appears = hook_appears()
        plain = hook_plain_moves()
        self.assertEqual(plain["CoopForm_Amos"], {(203, "")})  # (its BattleRun stick, root only in the pack)
        for enemy, actor, moves, root_only in rows:
            with self.subTest(actor=actor):
                self.assertEqual(actor, "CoopForm_" + enemy[len("Enemy_"):])
                # (the kind's Appear, asked first by the hook: in the pack's checked moves where the row lists it,
                # design-form-swap-effect-0143 phase 3; test_the_hook_asks_appear_only_where_the_pack_checks_it)
                listed = {(v, split(c)) for c, v, _ in enemy_forms.MOVES[actor]}
                appear = {(appears[actor], "")} & listed if appears[actor] else set()
                self.assertEqual(moves | appear, listed)
                # (walk, run and the hide pair are plain numbers in the hook, with no mark: a root-only one of them,
                # the Armos' BattleRun stick, is marked in the pack only)
                self.assertEqual(root_only, {(v, split(c)) for c, v, r in enemy_forms.MOVES[actor] if r} - plain[actor])
        self.assertGreater(sum(len(r[2]) for r in rows), 100)  # (the parser read the asks)

    def test_the_hook_asks_appear_only_where_the_pack_checks_it(self):
        # design-form-swap-effect-0143 phase 3 (fact 11): Torch Slug, Gibdo and Lizalfos rise with their own Appear
        # (95) like the seven before them; their pack rows list it, so check_form proves the action root has the
        # command and the enemy's own AI asks it. Every row listing Appear is a kind the hook asks it of (first, or
        # as its rise).
        appears = hook_appears()
        rises = {actor: moves for _, actor, moves, _ in hook_kinds()}
        for actor in ("CoopForm_TorchSlug", "CoopForm_Gibdo", "CoopForm_MiddleBoss_Lizalfos"):
            with self.subTest(actor=actor):
                self.assertEqual(appears[actor], 95)
                self.assertIn(("Appear", 95, False), enemy_forms.MOVES[actor])
        for actor, moves in enemy_forms.MOVES.items():
            if any(c == "Appear" for c, _, _ in moves):
                with self.subTest(listed=actor):
                    self.assertTrue(appears[actor] == 95 or (95, "") in rises[actor])
        self.assertTrue(all(a in (0, 95) for a in appears.values()))

    def test_the_scheduler_keeps_no_brain_verb(self):
        sched = {"BrainVerbs": [{"BrainVerb": byml.UInt(LAND)}, {"BrainVerb": byml.UInt(OTHER)}],
                 "InterruptSeqParam": "Work/BSA/InterruptSeqParam/X.game__bsa__InterruptSeqParam.gyml",
                 "MovementControlSeqParam": "Work/BSA/MovementControlSequnceParameters/X.gyml",
                 "UseCustomScheduler": False, "CustomSchedulerAin": ""}
        out = enemy_forms.form_scheduler(sched)
        self.assertEqual(out, dict(sched, BrainVerbs=[], MovementControlSeqParam=""))
        self.assertEqual(len(sched["BrainVerbs"]), 2)  # (the enemy's own is not changed)
        self.assertEqual(enemy_forms.form_scheduler({"BrainVerbs": []}), {"BrainVerbs": []})

    def test_the_hook_lets_every_interrupt_verb_run(self):
        # review-forms-342-2: the kept interrupt root asks the body's reactions (guard, repelled, huge hit, frozen ...),
        # not only SmallHit/Die; the hook (OnRequest's WorldVerb) must let each run. One table, both sides.
        import re
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
        with open(os.path.join(root, "lichii", "hook", "coop_enemy_forms_game.h"), encoding="utf-8") as f:
            game = f.read()
        body = game[game.index("kInterruptVerbs[] = {"):]
        body = body[:body.index("};")]
        hook = [int(n) for n in re.findall(r"\b(\d+)\b", body.split("{", 1)[1])]
        self.assertEqual(hook, sorted(enemy_forms.INTERRUPT_VERBS.values()))
        self.assertEqual(len(hook), len(set(hook)))
        self.assertTrue(all(n.startswith("Interrupt") for n in enemy_forms.INTERRUPT_VERBS))
        for name, number in (("InterruptSmallHit", 134), ("InterruptMediumHit", 135), ("InterruptHugeHit", 136),
                             ("InterruptDie", 141), ("InterruptGuard", 142), ("InterruptRepelled", 146),
                             ("InterruptFrozen", 148), ("InterruptDown", 165)):
            self.assertEqual(enemy_forms.INTERRUPT_VERBS[name], number)
        self.assertTrue(all(0 < n < 282 for n in hook))  # (CoopBossNative::addr::kActionVerbCount)
        for v in (1, 4, 40, 112):  # Walk, Run, Wait, BasicAttack: never the world's
            self.assertNotIn(v, hook)
        # (PR 434: OnRequest leaves an ask to the game through LeftToGame, every WorldVerb but a Drown the kind
        # cannot play)
        self.assertIn("LeftToGame(a->verb", open(os.path.join(root, "lichii", "hook", "coop_enemy_forms_game.cpp"),
                                                 encoding="utf-8").read())
        with open(os.path.join(root, "lichii", "hook", "coop_enemy_forms_game.h"), encoding="utf-8") as f:
            self.assertIn("return WorldVerb(v) &&", f.read())

    def test_a_reaction_the_hook_does_not_know_is_left_out(self):
        m, gai = checked_members(commands=STALCHILD_MOVES + ["InterruptSmallHit", "InterruptGuard:Front"])
        self.assertEqual(check(m, gai), 1)
        m, gai = checked_members(commands=STALCHILD_MOVES + ["InterruptMadeUp"])
        with self.assertRaisesRegex(enemy_forms.FormError, "reaction the hook does not know: InterruptMadeUp"):
            check(m, gai)

    def test_the_copies_never_set_a_brain_verb_on_a_form_with_none(self):
        # The form keeps no brain verb (P-AI) and its brain root sets none (check_form_brain). The copies' caller
        # (coop_form_copies_game.cpp, P-SYNC's file) still sets the fight verb, but only once the copy's own brain
        # chose a first verb (SetDrivenBrainVerbNow: `now` != 0), which a form's brain never does.
        import re
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
        hook = os.path.join(root, "lichii", "hook")
        with open(os.path.join(hook, "coop_enemy_forms.h"), encoding="utf-8") as f:
            rules = f.read()
        self.assertRegex(rules, r"inline bool SetDrivenBrainVerbNow\(std::int32_t now\) \{\s*return now != 0 &&")
        with open(os.path.join(hook, "coop_form_copies_game.cpp"), encoding="utf-8") as f:
            copies = f.read()
        for m in re.finditer(r"bn::addr::kSetBrainVerb", copies):
            self.assertIn("CoopEnemyForms::SetDrivenBrainVerbNow(brain_now)", copies[max(0, m.start() - 900):m.start()])

    def test_write_leaves_out_a_missing_enemy(self):
        with tempfile.TemporaryDirectory() as romfs:
            os.makedirs(os.path.join(romfs, "Pack", "Actor"))
            with self.assertRaises(build.BuildError):  # no player pack: the build says so
                build.write_enemy_forms(romfs, romfs, None, rstb.Rstb(), {}, [], [], log=lambda *_: None)


def write_shared_packs(romfs):
    """Weapon_Sword_Kokiri's and ResidentCommon's packs (stored as they are) with shared_members()' files."""
    from puppet_pack import sarc
    sh = shared_members()
    sword = {enemy_forms.FORM_ATTACK_COLLECTION: sh[enemy_forms.FORM_ATTACK_COLLECTION]}
    resident = {k: v for k, v in sh.items() if k not in sword}
    for rel_pack, members in ((enemy_forms.FORM_ATTACK_COLLECTION_PACK, sword),
                              (enemy_forms.FORM_SENSOR_HIT_PACK, resident)):
        path = os.path.join(romfs, *rel_pack.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(sarc.write(members))


class _NoZs:
    """Dicts stand-in: packs stored as they are."""

    @staticmethod
    def decompress(data):
        return data

    @staticmethod
    def compress(data, _dict=None):
        return data


class FormSizeTableTest(unittest.TestCase):
    """forms-pick-342 (rc17d: 'CoopForm_Wolfos: request dropped' right after its pack loaded, rc3 the same for the
    Stalchild): the game parses each param in a heap of its size-table entry, and its own BSAParam / SchedulerParam
    entries run ~5.3 / 5.7-7.7 KB over the file. The form's own params were sized as the file and 4 KB: too small,
    every create dropped. Each must get at least the game's entry of the file it is made from."""

    # (the game's entries of the dump romfs: Enemy_Stalchild's BSAParam 6656, SchedulerParam 6984)
    GAME = {AP: 6000, BASE: 5600, BSA: 6656, SCHED: 6984, GPT: 2400, ECP: 4100}
    GAME_ATTACK = {PHYS: 5000, CS: 34000, CS_BASE: 3000, ATK_0: 3100, ATK_1: 3200, ATK_BASE: 3300, SENSOR_HIT: 4400,
                   TGT_0: 3400, TGT_BASE: 3500}

    def write(self):
        from puppet_pack import sarc
        m, gai = checked_members()
        m.update(gai)  # (no AI.Global pack here: its brain root in the enemy's own)
        pm, _ = player()
        pm = dict(pm)
        pm["Actor/Player_Child.engine__actor__ActorParam.bgyml"] = byml.dumps(
            {"Components": {"AffiliationRef": "?" + PLAYER_AFF, "LifeRef": "?" + PLAYER_LIFE}})
        table = rstb.Rstb()
        for path, size in {**self.GAME, **self.GAME_ATTACK}.items():
            table.add_new(path, size)
        with tempfile.TemporaryDirectory() as romfs:
            os.makedirs(os.path.join(romfs, "Pack", "Actor"))
            for actor, members in (("Player_Child", pm), ("Enemy_Stalchild", m)):
                with open(os.path.join(romfs, "Pack", "Actor", f"{actor}.pack.zs"), "wb") as f:
                    f.write(sarc.write(members))
            write_shared_packs(romfs)
            out = build.write_enemy_forms(romfs, os.path.join(romfs, "out"), _NoZs(), table,
                                          {"Enemy_Stalchild": {"__RowId": "Enemy_Stalchild"}}, [], [],
                                          log=lambda *_: None)
        return m, table, out

    def test_every_own_param_has_the_room_of_the_file_it_is_made_from(self):
        m, table, out = self.write()
        self.assertIn("CoopForm_Stalchild", [f["actor"] for f in out])
        sources = enemy_forms.param_sources(m, "Enemy_Stalchild", "CoopForm_Stalchild", build.flatten_actor_param,
                                            build.ref_to_member)
        self.assertEqual(sorted(sources.values()), sorted([BSA, SCHED, GPT, ECP]))  # (+ D2 step 1: no kill)
        for path, src in sources.items():
            with self.subTest(path=path):
                self.assertGreaterEqual(table.get(path), self.GAME[src])
        # design-form-attack A1: its own physics, ControllerSet (merged with Enemy_Common), attack sensors and
        # SensorHitParam each have the room of every game file merged into it
        attack = enemy_forms.attack_sources(m, "Enemy_Stalchild", "CoopForm_Stalchild", build.flatten_actor_param,
                                            build.ref_to_member, shared_members())
        self.assertEqual(attack[enemy_forms.CONTROLLER_SET_DIR + "CoopForm_Stalchild"
                                + enemy_forms.CONTROLLER_SET_SUFFIX], [CS, CS_BASE])
        self.assertEqual(len(attack), 6)  # physics, ControllerSet, SensorHitParam, Atk_0, Atk_1, Tgt_0
        for path, chain in attack.items():
            with self.subTest(path=path):
                self.assertGreaterEqual(table.get(path), sum(self.GAME_ATTACK.get(p, 0) for p in chain))
                self.assertGreater(table.get(path), 0)
        for actor in ("CoopForm_Stalchild", "CoopFormCopy_Stalchild"):
            with self.subTest(actor=actor):
                # its ActorParam is the enemy's merged with its $parent: the room of both
                self.assertGreaterEqual(table.get(build.actor_param_path(actor)), self.GAME[AP] + self.GAME[BASE])


    def test_size_guard_every_form_and_copy_file(self):
        # pack-size-guard: every file of every CoopForm_* / CoopFormCopy_* pack with an entry has the room the game
        # gives its kind (size_guard: the BSAParam and SchedulerParam of forms-pick-342, the ActorParam, any file a
        # later change adds), with the game's files given game-like entries; one shrunk to its bytes and 4 KB fails.
        from puppet_pack import sarc
        from test_size_guard import assert_guarded, game_like
        m, gai = checked_members()
        m.update(gai)  # (no AI.Global pack here: its brain root in the enemy's own)
        pm, _ = player()
        pm = dict(pm)
        pm["Actor/Player_Child.engine__actor__ActorParam.bgyml"] = byml.dumps(
            {"Components": {"AffiliationRef": "?" + PLAYER_AFF, "LifeRef": "?" + PLAYER_LIFE}})
        game = {"Player_Child": pm, "Enemy_Stalchild": m, "Shared": shared_members()}
        table = game_like(game)
        game_table = game_like(game)
        del game["Shared"]
        with tempfile.TemporaryDirectory() as romfs:
            os.makedirs(os.path.join(romfs, "Pack", "Actor"))
            for actor, members in game.items():
                with open(os.path.join(romfs, "Pack", "Actor", f"{actor}.pack.zs"), "wb") as f:
                    f.write(sarc.write(members))
            write_shared_packs(romfs)
            out = build.write_enemy_forms(romfs, os.path.join(romfs, "out"), _NoZs(), table,
                                          {"Enemy_Stalchild": {"__RowId": "Enemy_Stalchild"}}, [], [],
                                          log=lambda *_: None)
            new = {}
            for f in out:
                with open(os.path.join(romfs, "out", f["pack"]), "rb") as fh:
                    new[f["actor"]] = sarc.read(fh.read())
        self.assertEqual(sorted(new), ["CoopFormCopy_Stalchild", "CoopFormFoe_Stalchild", "CoopFormVillain_Stalchild", "CoopForm_Stalchild"])
        # (the form's own files: named after it, as its BSAParam and SchedulerParam and ActorParam)
        own = [p for p in new["CoopForm_Stalchild"] if "/CoopForm_Stalchild." in p]
        self.assertGreaterEqual(len(own), 3, own)
        self.assertGreaterEqual(assert_guarded(self, game, game_table, new, table, want=own), 3)


class FormAttackTest(unittest.TestCase):
    """design-form-attack A1 (owner 12-04: "attacks dont do anything"): the form's attack sensors are authored as
    the player's (PlayerAttack, Link's sword's AttackAllReceipt, its own SensorHitParam passing no hit through its
    affiliation); the enemy's own files are never changed."""

    FORM_AP = "Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"
    OWN_PHYS = "Component/Physics/CoopForm_Stalchild.engine__component__PhysicsParam.bgyml"
    OWN_CS = "Phive/ControllerSetParam/CoopForm_Stalchild.phive__ControllerSetParam.bgyml"
    OWN_HIT = "Component/SensorHitParam/CoopForm_Stalchild.game__component__SensorHitParam.bgyml"
    OWN_ATK_0 = SENSOR + "CoopForm_Stalchild_Enemy_Stalchild_Atk_0.phive__RigidBodySensorParam.bgyml"
    OWN_ATK_1 = SENSOR + "CoopForm_Stalchild_Enemy_Stalchild_Atk_1.phive__RigidBodySensorParam.bgyml"
    OWN_TGT_0 = SENSOR + "CoopForm_Stalchild_Enemy_Stalchild_Tgt_0.phive__RigidBodySensorParam.bgyml"

    def test_the_attack_sensors_are_the_players(self):
        m = enemy_members()
        files = form(m)
        comps = byml.loads(files[self.FORM_AP])["Components"]
        self.assertEqual(comps["PhysicsRef"], "?" + self.OWN_PHYS)
        self.assertEqual(comps["SensorHitRef"], "?" + self.OWN_HIT)
        phys = byml.loads(files[self.OWN_PHYS])
        self.assertEqual(phys["ControllerSetPath"], w(self.OWN_CS))
        self.assertEqual(phys["$parent"], PROJECT_BASE)  # (the resident parent: the game finds it by its ref)
        cs = byml.loads(files[self.OWN_CS])
        self.assertNotIn("$parent", cs)  # merged with Enemy_Common
        self.assertEqual(cs["ClothReactionDefault"], "x")
        self.assertEqual([(e["Name"], e["FilePath"]) for e in cs["RigidBodySensorNamePathAry"]],
                         [("TgtBody", w(self.OWN_TGT_0)), ("Punch_R", w(self.OWN_ATK_0)), ("Punch_L", w(self.OWN_ATK_0)),
                          ("Arm_00", w(self.OWN_ATK_1))])
        # (Tgt: a target sensor's -> the Player's PlayerReceipt; TgtArm is EnemyReceipt but only the Arm_00 attack
        # sensor uses it: kept)
        self.assertEqual([(e["Name"], e["FilePath"]) for e in cs["CColSensorNamePathAry"]],
                         [("Tgt", w(enemy_forms.FORM_TARGET_COLLECTION)), ("Atk", w(enemy_forms.FORM_ATTACK_COLLECTION)),
                          ("TgtArm", w(ENEMY_RECEIPT))])
        self.assertEqual(files[enemy_forms.FORM_TARGET_COLLECTION], player()[0][enemy_forms.FORM_TARGET_COLLECTION])
        self.assertEqual(cs["ShapeNamePathAry"], byml.loads(m[CS])["ShapeNamePathAry"])
        atk0 = byml.loads(files[self.OWN_ATK_0])
        self.assertEqual(atk0, {**byml.loads(m[ATK_0]), "LayerSensor": "PlayerAttack"})
        atk1 = byml.loads(files[self.OWN_ATK_1])  # merged with its parent, its own mask dropped (step 3b)
        self.assertEqual(atk1, {"LayerSensor": "PlayerAttack", "ShapeName": "Atk_AtkArm"})
        # step 3c: its target sensor as the Player's own (Player_Tgt_Body), merged with its parent, no own mask
        self.assertEqual(byml.loads(files[self.OWN_TGT_0]),
                         {"LayerSensor": "Player", "EnableSubLayerHitMask": "PlayerTgt", "ShapeName": "Tgt_Body"})
        self.assertEqual(files[enemy_forms.FORM_ATTACK_COLLECTION],
                         shared_members()[enemy_forms.FORM_ATTACK_COLLECTION])  # verbatim: LayerHitMask Default
        hit = byml.loads(files[self.OWN_HIT])
        self.assertIs(hit["IsThroughSameAffiliation"], False)
        self.assertEqual({k: v for k, v in hit.items() if k != "IsThroughSameAffiliation"},
                         {"AtHitInfoBufferSize": 8, "TgHitInfoBufferSize": 8})
        self.assertEqual(enemy_forms.check_form_attack(files, "CoopForm_Stalchild", build.actor_param_path,
                                                       build.ref_to_member), 3)  # (bodies: Punch_R, Punch_L share a file)

    def test_the_enemys_own_files_are_unchanged(self):
        m = enemy_members()
        before = dict(m)
        files = form(m)
        self.assertEqual(m, before)
        for k, v in m.items():  # every enemy file the form keeps is byte-identical (the game shares it by path)
            if k in files and k != AP:
                self.assertEqual(files[k], v, k)
        self.assertEqual(files[ATK_0], m[ATK_0])
        self.assertEqual(files[TGT_0], m[TGT_0])
        self.assertEqual(files[TGT_BASE], m[TGT_BASE])
        self.assertEqual(files[ENEMY_ATK_RECEIPT], m[ENEMY_ATK_RECEIPT])

    def test_a_target_collection_shared_with_an_attack_sensor_is_the_players_too(self):
        # (Enemy_MiddleBoss_BigOcto: its Tgt collection also holds its Lip, an attack sensor)
        m = enemy_members()
        m[CTL_TGT] = byml.dumps({"RigidBodyControllerUnitAry": [{"ContactCollectionName": "Tgt", "Name": "TgtBody"},
                                                                {"ContactCollectionName": "Tgt", "Name": "Arm_00"}]})
        cs = byml.loads(form(m)[self.OWN_CS])
        self.assertEqual(cs["CColSensorNamePathAry"][0]["FilePath"], w(enemy_forms.FORM_TARGET_COLLECTION))

    def test_no_player_target_collection_leaves_the_kind_out(self):
        pm, pc = player()
        del pm[enemy_forms.FORM_TARGET_COLLECTION]
        with self.assertRaisesRegex(enemy_forms.FormError, "PlayerReceipt"):
            form(player_parts=(pm, pc))

    def test_the_copy_is_never_liftable(self):
        # K2: an enemy with its own LiftableRef: the form keeps it, the others' copy has none
        m = enemy_members()
        base = byml.loads(m[BASE])
        base["Components"]["LiftableRef"] = "?Component/Liftable/X.game__component__LiftableParam.bgyml"
        m[BASE] = byml.dumps(base)
        files = form(m)
        self.assertIn("LiftableRef", byml.loads(files[self.FORM_AP])["Components"])
        name, copy = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        self.assertNotIn("LiftableRef", byml.loads(copy[build.actor_param_path(name)])["Components"])

    def test_the_copy_has_no_sensor_hit_ref_still(self):
        files = form()
        name, copy = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        comps = byml.loads(copy[build.actor_param_path(name)])["Components"]
        self.assertNotIn("SensorHitRef", comps)
        self.assertEqual(comps["PhysicsRef"], "?" + self.OWN_PHYS)

    def test_a_kind_with_no_enemy_attack_sensor_is_reported(self):
        m = enemy_members()
        m[ATK_0] = byml.dumps({"LayerSensor": "Enemy"})
        m[ATK_BASE] = byml.dumps({"LayerSensor": "Enemy"})
        with self.assertRaisesRegex(enemy_forms.FormError, "no EnemyAttack sensor"):
            enemy_forms.attack_plan(m, "Enemy_Stalchild", "CoopForm_Stalchild", build.flatten_actor_param,
                                    build.ref_to_member)
        with self.assertRaisesRegex(enemy_forms.FormError, "no EnemyAttack sensor"):
            form(m)
        mc, gai = checked_members()
        mc[ATK_0] = m[ATK_0]
        mc[ATK_BASE] = m[ATK_BASE]
        with self.assertRaisesRegex(enemy_forms.FormError, "no EnemyAttack sensor"):
            check(mc, gai)

    def test_missing_sword_collection_or_sensor_hit_leaves_the_kind_out(self):
        for drop in (enemy_forms.FORM_ATTACK_COLLECTION, SENSOR_HIT):
            with self.subTest(drop=drop):
                sh = shared_members()
                del sh[drop]
                with self.assertRaises(enemy_forms.FormError):
                    form(shared=sh)
        m = enemy_members()
        m[enemy_forms.FORM_ATTACK_COLLECTION] = shared_members()[enemy_forms.FORM_ATTACK_COLLECTION]
        sh = shared_members()
        del sh[enemy_forms.FORM_ATTACK_COLLECTION]
        self.assertIn(enemy_forms.FORM_ATTACK_COLLECTION, form(m, shared=sh))  # (Like Like's own pack has it)

    def test_the_pack_check_catches_a_sensor_left_on_enemy_attack(self):
        files = form()
        bad = dict(files)
        bad[self.OWN_ATK_0] = byml.dumps({"LayerSensor": "EnemyAttack"})
        with self.assertRaisesRegex(enemy_forms.FormError, "still on EnemyAttack"):
            enemy_forms.check_form_attack(bad, "CoopForm_Stalchild", build.actor_param_path, build.ref_to_member)
        bad = dict(files)
        bad[self.OWN_ATK_1] = byml.dumps({"LayerSensor": "PlayerAttack", "EnableLayerHitMask": "HitToPlayer"})
        with self.assertRaisesRegex(enemy_forms.FormError, "keeps its own EnableLayerHitMask"):
            enemy_forms.check_form_attack(bad, "CoopForm_Stalchild", build.actor_param_path, build.ref_to_member)
        for doc in ({"LayerSensor": "Enemy"}, {"LayerSensor": "Player"},
                    {"LayerSensor": "Player", "EnableSubLayerHitMask": "PlayerTgt", "EnableLayerHitMask": "EnemyReceipt"}):
            with self.subTest(target=doc):  # step 3c: a target left on Enemy, or not authored as the Player's
                bad = dict(files)
                bad[self.OWN_TGT_0] = byml.dumps(doc)
                with self.assertRaises(enemy_forms.FormError):
                    enemy_forms.check_form_attack(bad, "CoopForm_Stalchild", build.actor_param_path,
                                                  build.ref_to_member)
        bad = dict(files)
        cs = byml.loads(files[self.OWN_CS])
        cs["CColSensorNamePathAry"][0]["FilePath"] = w(ENEMY_HIT_ALL)
        bad[self.OWN_CS] = byml.dumps(cs)
        with self.assertRaisesRegex(enemy_forms.FormError, "target collection Tgt is still an enemy's"):
            enemy_forms.check_form_attack(bad, "CoopForm_Stalchild", build.actor_param_path, build.ref_to_member)
        bad = dict(files)
        bad[self.OWN_HIT] = byml.dumps({"IsThroughSameAffiliation": True})
        with self.assertRaisesRegex(enemy_forms.FormError, "passes through"):
            enemy_forms.check_form_attack(bad, "CoopForm_Stalchild", build.actor_param_path, build.ref_to_member)
        bad = dict(files)
        cs = byml.loads(files[self.OWN_CS])
        cs["CColSensorNamePathAry"][1]["FilePath"] = w(ENEMY_ATK_RECEIPT)
        bad[self.OWN_CS] = byml.dumps(cs)
        with self.assertRaisesRegex(enemy_forms.FormError, "still EnemyAttackReceipt"):
            enemy_forms.check_form_attack(bad, "CoopForm_Stalchild", build.actor_param_path, build.ref_to_member)


class FoeTest(unittest.TestCase):
    """design-form-attack A3p: `CoopFormFoe_<X>`, the copy a victim's game shows while PvP is on: the enemy's own attack
    (sensors, SensorHitRef, affiliation) with a Player-only collection; design-form-damage D2: the enemy's own hurt sensors
    and defence, its own life of 1000, no kill on its death."""

    FOE_AP = "Actor/CoopFormFoe_Stalchild.engine__actor__ActorParam.bgyml"
    FOE_PHYS = "Component/Physics/CoopFormFoe_Stalchild.engine__component__PhysicsParam.bgyml"
    FOE_CS = "Phive/ControllerSetParam/CoopFormFoe_Stalchild.phive__ControllerSetParam.bgyml"
    FOE_LIFE = "Component/LifeParam/CoopFormFoe_Stalchild.game__component__LifeParam.bgyml"
    FOE_LP = "Life/LifeParameters/CoopFormFoe_Stalchild.game__life__LifeParameters.bgyml"
    FOE_ATK_0 = SENSOR + "CoopFormFoe_Stalchild_Enemy_Stalchild_Atk_0.phive__RigidBodySensorParam.bgyml"
    FOE_ATK_COLL = CCOL + "CoopFormFoe_Stalchild_EnemyAttackReceipt.phive__ContactCollectionSensorParam.bgyml"
    FOE_ATK_1 = SENSOR + "CoopFormFoe_Stalchild_Enemy_Stalchild_Atk_1.phive__RigidBodySensorParam.bgyml"

    def foe(self, m=None):
        m = m or enemy_members()
        base = byml.loads(m[BASE])
        base["Components"]["AttentionSenderRef"] = "?Component/AttentionSender/E.game__component__AttentionSenderParam.bgyml"
        m[BASE] = byml.dumps(base)
        files = form(m)
        before = dict(files)
        name, foe = enemy_forms.make_foe_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                 build.flatten_actor_param, build.ref_to_member, build.actor_param_path,
                                                 shared_members())
        self.assertEqual(files, before)  # the form is unchanged
        return m, files, name, foe

    def test_the_foe_swings_the_enemys_own_attack(self):
        m, files, name, foe = self.foe()
        self.assertEqual(name, "CoopFormFoe_Stalchild")
        comps = byml.loads(foe[self.FOE_AP])["Components"]
        enemy = build.flatten_actor_param(m, "Enemy_Stalchild")
        for key in ("SensorHitRef", "AffiliationRef", "AttentionSenderRef"):
            self.assertEqual(comps[key], enemy[key], key)
        self.assertEqual(comps["PhysicsRef"], "?" + self.FOE_PHYS)
        for key in ("DropRef", "ActorGameDataSetting", "PerceptionReceiverRef"):
            self.assertNotIn(key, comps)
        cs = byml.loads(foe[byml.loads(foe[self.FOE_PHYS])["ControllerSetPath"][5:-5] + ".bgyml"])
        self.assertEqual(byml.loads(foe[self.FOE_PHYS])["ControllerSetPath"], w(self.FOE_CS))
        self.assertEqual([(e["Name"], e["FilePath"]) for e in cs["RigidBodySensorNamePathAry"]],
                         [("TgtBody", w(TGT_0)), ("Punch_R", w(ATK_0)), ("Punch_L", w(ATK_0)),
                          ("Arm_00", w(self.FOE_ATK_1))])  # the enemy's own hurt + attack sensor files; Arm_00: 1a-2
        # 1a-2: Arm_00 (its parent's own mask EnemyAttackReceipt, as Enemy_ReDead's arms) -> only that key HitToPlayer
        self.assertEqual(byml.loads(foe[self.FOE_ATK_1]), {"LayerSensor": "EnemyAttack",
                                                           "EnableLayerHitMask": "HitToPlayer", "ShapeName": "Atk_AtkArm"})
        # n2: the form's own collections (the sword's, the Player's) are not the Foe's
        self.assertNotIn(enemy_forms.FORM_ATTACK_COLLECTION, foe)
        self.assertNotIn(enemy_forms.FORM_TARGET_COLLECTION, foe)
        self.assertEqual([(e["Name"], e["FilePath"]) for e in cs["CColSensorNamePathAry"]],
                         [("Tgt", w(ENEMY_HIT_ALL)), ("Atk", w(self.FOE_ATK_COLL)), ("TgtArm", w(ENEMY_RECEIPT))])
        self.assertEqual(byml.loads(foe[self.FOE_ATK_COLL]),
                         {**byml.loads(m[ENEMY_ATK_RECEIPT]), "LayerHitMask": "HitToPlayer"})
        for k in (ATK_0, ATK_1, ATK_BASE, ENEMY_ATK_RECEIPT, TGT_0, TGT_BASE):
            self.assertEqual(foe[k], m[k], k)  # the enemy's own, byte-identical
        for own in enemy_forms.attack_sources(m, "Enemy_Stalchild", "CoopForm_Stalchild", build.flatten_actor_param,
                                              build.ref_to_member, shared_members()):
            self.assertNotIn(own, foe)  # (the form's A1 files are not the Foe's)
        for own in enemy_forms.foe_sources(m, "Enemy_Stalchild", "CoopForm_Stalchild", build.flatten_actor_param,
                                           build.ref_to_member, shared_members()):
            self.assertIn(own, foe)

    def test_d2_the_foe_takes_hits_with_the_enemys_defence_and_a_life_of_1000(self):
        m, files, name, foe = self.foe()
        comps = byml.loads(foe[self.FOE_AP])["Components"]
        self.assertEqual(comps["LifeRef"], "?" + self.FOE_LIFE)
        # the enemy's own LifeParam file ($parent and DamageParameters: its defence), only LifeParameters its own
        self.assertEqual(byml.loads(foe[self.FOE_LIFE]), {**byml.loads(m[LIFE]), "LifeParameters": w(self.FOE_LP)})
        self.assertEqual(byml.loads(foe[self.FOE_LP]), {**byml.loads(m[LIFE_LP]), "MaxLife": 1000})
        self.assertEqual(foe[LIFE_LP], m[LIFE_LP])  # (the enemy's own file is never edited in place)
        # hurt sensors on the enemy's layer: none NoHit, none the form's 3c Player authoring
        cs = byml.loads(foe[self.FOE_CS])
        tgt = [e for e in cs["RigidBodySensorNamePathAry"] if e["Name"] == "TgtBody"][0]
        self.assertEqual(build.ref_to_member(tgt["FilePath"]), TGT_0)
        self.assertEqual(enemy_forms._merged(TGT_0, build.ref_to_member, foe)["LayerSensor"], "Enemy")
        # its target collections are the enemy's (EnemyHitAll, EnemyReceipt), not the Player's PlayerReceipt
        self.assertEqual({e["Name"]: e["FilePath"] for e in cs["CColSensorNamePathAry"]}["TgtArm"], w(ENEMY_RECEIPT))
        enemy_forms.check_defeat(foe, name, build.actor_param_path, build.ref_to_member)
        self.assertNotIn(self.FOE_LIFE, files)  # (the form's life is its own: world-parity Phase 2, below)
        self.assertEqual(byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
                         ["LifeRef"], "?" + FORM_LIFE)
        # world-parity Phase 2: the Foe keeps the enemy's own numbers; the form's own life files are not in its pack
        self.assertNotIn(FORM_LIFE, foe)
        self.assertNotIn(FORM_DMG, foe)

    def test_d2_no_kill_on_the_death_of_a_form_its_copy_or_its_foe(self):
        m, files, name, foe = self.foe()
        own_gpt = "GameParameter/GameParameterTable/CoopForm_Stalchild.engine__actor__GameParameterTable.bgyml"
        own_ecp = "GameParameter/EnemyCommonParam/CoopForm_Stalchild.game__enemy__EnemyCommonParam.bgyml"
        form_comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(form_comps["GameParameterTableRef"], "?" + own_gpt)
        # the enemy's table ($parent and its other params kept), only EnemyCommonParam its own
        self.assertEqual(byml.loads(files[own_gpt]), {"$parent": GPT_COMMON, "Components": {
            "EnemyCommonParam": "?" + own_ecp, "Other": "?x"}})
        self.assertEqual(byml.loads(files[own_ecp]), {**byml.loads(m[ECP]), "IsIncrementDefeatedNumOnDeath": False})
        self.assertEqual(files[ECP], m[ECP])  # (the enemy's own, unchanged: a real Stalchild still counts)
        copy, copy_files = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        for actor, pack in (("CoopForm_Stalchild", files), (copy, copy_files), (name, foe)):
            with self.subTest(actor=actor):
                enemy_forms.check_defeat(pack, actor, build.actor_param_path, build.ref_to_member)
        # an enemy whose table is not in its pack: the form is left out (it would count a kill)
        m2 = enemy_members()
        del m2[GPT]
        with self.assertRaisesRegex(enemy_forms.FormError, "would count a kill"):
            form(m2)

    def test_form_grab_p3_the_like_like_foe_swallows_with_no_theft_attribute(self):
        from unittest import mock
        self.assertEqual(dict(enemy_forms.FOE_ATTACK_OWN)["Enemy_LikeLike"], (3962767906, 3040948153))
        atk = "GameBalance/AttackParam/Enemy_Stalchild.game__gamebalance__AttackParam.bgyml"
        own = "GameBalance/AttackParam/CoopFormFoe_Stalchild.game__gamebalance__AttackParam.bgyml"
        nums = lambda xs: [enemy_forms._num(x) for x in xs]  # noqa: E731

        def members(attack_doc):
            m = enemy_members()
            base = byml.loads(m[BASE])
            base["Components"]["AttackRef"] = "?" + atk
            m[BASE] = byml.dumps(base)
            m[atk] = byml.dumps(attack_doc)
            return m

        drop = (("Enemy_Stalchild", (3962767906, 3040948153)),)
        with mock.patch.object(enemy_forms, "FOE_ATTACK_OWN", drop):
            m = members({"Attacks": [{"Power": 4, "Attributes": [byml.UInt(3962767906), 7], "3040948153": True},
                                     {"Power": 2, "Attributes": [byml.UInt(3962767906)]}]})
            enemy_file = m[atk]
            self.assertIsNone(enemy_forms.foe_attack_off("Enemy_Stalchild", m, build.flatten_actor_param,
                                                         build.ref_to_member))
            _, _, name, foe = self.foe(m)
            self.assertEqual(byml.loads(foe[self.FOE_AP])["Components"]["AttackRef"], "?" + own)
            doc = byml.loads(foe[own])
            self.assertEqual(nums(doc["Attacks"][0]["Attributes"]), [7])  # entry 0: both attributes taken out
            self.assertNotIn("3040948153", doc["Attacks"][0])
            self.assertEqual(enemy_forms._num(doc["Attacks"][0]["Power"]), 4)
            self.assertEqual(nums(doc["Attacks"][1]["Attributes"]), [3962767906])  # only entry 0
            self.assertEqual(m[atk], enemy_file)  # the enemy's own file, byte-identical
            self.assertNotIn(self.FOE_ATK_0, foe)  # no NoHit sensor copy: it swings again
            self.assertIn(own, enemy_forms.foe_sources(m, "Enemy_Stalchild", "CoopForm_Stalchild",
                                                       build.flatten_actor_param, build.ref_to_member,
                                                       shared_members()))
            # entry 0 shows neither attribute (its shape not as read): the old rule, no attack, no own AttackParam
            m2 = members({"Attacks": [{"Power": 4}]})
            self.assertIn("NC4", enemy_forms.foe_attack_off("Enemy_Stalchild", m2, build.flatten_actor_param,
                                                            build.ref_to_member))
            _, _, _, foe2 = self.foe(m2)
            self.assertEqual(byml.loads(foe2[self.FOE_ATK_0])["LayerSensor"], "NoHit")
            self.assertNotIn(own, foe2)
        # the strip itself: a key, a value, a list item, a table in a list; the input untouched
        src = [{"A": 3962767906, "B": ["0xec330a22", 5, {"Hash": 3040948153}], "3962767906": 1, "C": 2}, {"A": 3962767906}]
        out, taken = enemy_forms.strip_attack_attributes(src, (3962767906, 3040948153))
        self.assertEqual(taken, 4)
        self.assertEqual(out[0], {"B": [5], "C": 2})
        self.assertEqual(out[1], {"A": 3962767906})
        self.assertEqual(src[0]["A"], 3962767906)

    def test_d2_like_like_has_a_foe_that_swings_no_attack(self):
        from unittest import mock
        # (design-form-grab phase 3: the Like Like's Foe swallows again; its theft-free AttackParam is the test below)
        self.assertIsNone(enemy_forms.foe_attack_off("Enemy_LikeLike"))
        self.assertIsNone(enemy_forms.foe_attack_off("Enemy_Stalfos"))
        self.assertIn("Enemy_LikeLike", [k for k, *_ in enemy_forms.KINDS])
        with mock.patch.object(enemy_forms, "FOE_ATTACK_OFF", (("Enemy_Stalchild", "test"),)):
            m, files, name, foe = self.foe()
            self.assertEqual(enemy_forms.check_foe(foe, name, build.actor_param_path, build.ref_to_member,
                                                   shared_members(), attack_off=True), 0)
        cs = byml.loads(foe[self.FOE_CS])
        self.assertEqual([(e["Name"], e["FilePath"]) for e in cs["RigidBodySensorNamePathAry"]],
                         [("TgtBody", w(TGT_0)), ("Punch_R", w(self.FOE_ATK_0)), ("Punch_L", w(self.FOE_ATK_0)),
                          ("Arm_00", w(self.FOE_ATK_1))])
        self.assertEqual(byml.loads(foe[self.FOE_ATK_0])["LayerSensor"], "NoHit")
        self.assertEqual(byml.loads(foe[self.FOE_ATK_1])["LayerSensor"], "NoHit")
        self.assertIn("LifeRef", byml.loads(foe[self.FOE_AP])["Components"])
        with self.assertRaisesRegex(enemy_forms.FormError, "has no EnemyAttack"):
            enemy_forms.check_foe(foe, name, build.actor_param_path, build.ref_to_member, shared_members())

    def test_the_form_and_the_plain_copy_do_not_change(self):
        m, files, _, _ = self.foe()
        self.assertEqual(files, form(m))
        comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertNotIn("AttentionSenderRef", comps)  # (the form and the plain copy never: FORM_DROP_COMPONENTS)
        _, copy = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        self.assertNotIn("AttentionSenderRef",
                         byml.loads(copy["Actor/CoopFormCopy_Stalchild.engine__actor__ActorParam.bgyml"])["Components"])

    def test_a_sensor_already_player_only_is_the_enemys_own(self):
        # (Enemy_BabyDodongo's _Atk: own mask HitToPlayer already -> untouched)
        m = enemy_members()
        m[ATK_BASE] = byml.dumps({"LayerSensor": "EnemyAttack", "EnableLayerHitMask": "HitToPlayer"})
        _, _, _, foe = self.foe(m)
        self.assertNotIn(self.FOE_ATK_1, foe)

    def test_the_foe_is_never_liftable(self):
        # K2b: an enemy with its own LiftableRef: the form keeps it, the Foe (as the plain copy) has none
        m = enemy_members()
        base = byml.loads(m[BASE])
        base["Components"]["LiftableRef"] = "?Component/Liftable/X.game__component__LiftableParam.bgyml"
        m[BASE] = byml.dumps(base)
        _, files, _, foe = self.foe(m)
        self.assertIn("LiftableRef", byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"])
        self.assertNotIn("LiftableRef", byml.loads(foe[self.FOE_AP])["Components"])

    def test_the_foe_check_catches_each_left_over(self):
        _, _, name, foe = self.foe()
        ok = enemy_forms.check_foe(foe, name, build.actor_param_path, build.ref_to_member, shared_members())
        self.assertEqual(ok, 3)
        cases = [(self.FOE_ATK_1, {"LayerSensor": "EnemyAttack", "EnableLayerHitMask": "EnemyAttackReceipt"}, "own mask"),
                 (TGT_0, {"LayerSensor": "Player", "EnableSubLayerHitMask": "PlayerTgt"}, "authored as the Player"),
                 (TGT_0, {"LayerSensor": "NoHit"}, "takes no hit"),
                 (self.FOE_LP, {"MaxLife": 2}, "MaxLife is not 1000"),
                 ("GameParameter/EnemyCommonParam/CoopForm_Stalchild.game__enemy__EnemyCommonParam.bgyml",
                  {"IsIncrementDefeatedNumOnDeath": True}, "count a kill"),
                 (self.FOE_ATK_COLL, {"LayerHitMask": "EnemyAttackReceipt"}, "not HitToPlayer"),
                 (self.FOE_AP, {"Components": {**byml.loads(foe[self.FOE_AP])["Components"], "LiftableRef": "?x"}},
                  "LiftableRef")]
        for path, doc, why in cases:
            with self.subTest(why=why):
                bad = dict(foe)
                bad[path] = byml.dumps(doc)
                with self.assertRaisesRegex(enemy_forms.FormError, why):
                    enemy_forms.check_foe(bad, name, build.actor_param_path, build.ref_to_member, shared_members())

    def test_foe_name(self):
        self.assertEqual(enemy_forms.foe_name("CoopForm_Stalfos"), "CoopFormFoe_Stalfos")
        with self.assertRaises(enemy_forms.FormError):
            enemy_forms.foe_name("Enemy_Stalfos")

    def test_the_villain_keeps_the_enemys_affiliation_and_attention_and_the_forms_own_hit(self):
        from unittest import mock
        m, files, _, _ = self.foe()
        name, villain = enemy_forms.make_villain_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                         build.flatten_actor_param, build.ref_to_member,
                                                         build.actor_param_path)
        self.assertEqual(name, "CoopFormVillain_Stalchild")
        self.assertEqual(enemy_forms.villain_name("CoopForm_Stalfos"), "CoopFormVillain_Stalfos")
        comps = byml.loads(villain["Actor/CoopFormVillain_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        form_comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        enemy = build.flatten_actor_param(m, "Enemy_Stalchild")
        for key in ("AffiliationRef", "AttentionSenderRef"):
            self.assertEqual(comps[key], enemy[key], key)
        self.assertEqual(comps["SensorHitRef"], form_comps["SensorHitRef"])  # the form's own: a Hero's strike lands
        self.assertNotEqual(comps["SensorHitRef"], enemy["SensorHitRef"])
        self.assertEqual({k: v for k, v in comps.items() if k not in ("AffiliationRef", "AttentionSenderRef")},
                         {k: v for k, v in form_comps.items() if k not in ("AffiliationRef", "AttentionSenderRef")})
        self.assertEqual({k: v for k, v in villain.items() if "ActorParam" not in k},
                         {k: v for k, v in files.items() if "ActorParam" not in k})
        bad = dict(villain)
        bad[build.ref_to_member(comps["SensorHitRef"])] = byml.dumps({"IsThroughSameAffiliation": True})
        with self.assertRaisesRegex(enemy_forms.FormError, "passes through"):
            enemy_forms.check_villain(bad, name, m, "Enemy_Stalchild", build.flatten_actor_param,
                                      build.actor_param_path, build.ref_to_member)
        with mock.patch.object(enemy_forms, "FOE_REFUSED", ("Enemy_Stalchild",)):
            with self.assertRaisesRegex(enemy_forms.FormError, "no Villain"):
                enemy_forms.make_villain_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                 build.flatten_actor_param, build.ref_to_member, build.actor_param_path)

    def test_rows_keep_the_enemys_effect_and_sound_users(self):
        src = {"__RowId": "Enemy_Stalchild", "ELinkUserName": "Enemy_Stalchild", "SLinkUserName": "Enemy_Stalchild"}
        rows = [enemy_forms.form_row(src, n, build.INFO_OVERRIDES)
                for n in ("CoopForm_Stalchild", "CoopFormCopy_Stalchild", "CoopFormFoe_Stalchild")]
        self.assertEqual(enemy_forms.check_rows_effects(src, rows), 2)
        rows[2]["SLinkUserName"] = "Player"
        with self.assertRaisesRegex(enemy_forms.FormError, "CoopFormFoe_Stalchild's SLinkUserName"):
            enemy_forms.check_rows_effects(src, rows)


class FormWorldParityTest(unittest.TestCase):
    """design-form-world-parity-0143 Phase 2: (a) no form keeps a life condition (the Stalfos' Enemy one deletes it far
    away); (b) the world hurts a form by Link's numbers (InternalDamageParameters), hits by the enemy's own."""

    def test_a_no_form_keeps_a_life_condition(self):
        m = enemy_members()
        ap = byml.loads(m[AP])
        ap["Components"]["GameLifeConditionRef"] = "?ActorSystem/GameLifeCondition/Enemy.game__actor__LifeCondition.bgyml"
        m[AP] = byml.dumps(ap)  # (as Enemy_Stalfos: the only kind with one)
        files = form(m)
        comps = byml.loads(files[build.actor_param_path("CoopForm_Stalchild")])["Components"]
        self.assertNotIn("GameLifeConditionRef", comps)
        name, villain = enemy_forms.make_villain_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                         build.flatten_actor_param, build.ref_to_member,
                                                         build.actor_param_path)
        self.assertNotIn("GameLifeConditionRef", byml.loads(villain[build.actor_param_path(name)])["Components"])
        # the check refuses one that still has it (a form or its Villain)
        bad = dict(files)
        bad[build.actor_param_path("CoopForm_Stalchild")] = byml.dumps({"Components": dict(
            comps, GameLifeConditionRef="?ActorSystem/GameLifeCondition/Enemy.game__actor__LifeCondition.bgyml")})
        with self.assertRaisesRegex(enemy_forms.FormError, "keeps a GameLifeConditionRef"):
            enemy_forms.check_form_life(bad, "CoopForm_Stalchild", build.actor_param_path, build.ref_to_member)
        bad_v = dict(villain)
        bad_v[build.actor_param_path(name)] = byml.dumps({"Components": dict(
            byml.loads(villain[build.actor_param_path(name)])["Components"], GameLifeConditionRef="?x")})
        with self.assertRaisesRegex(enemy_forms.FormError, "keeps a GameLifeConditionRef"):
            enemy_forms.check_villain(bad_v, name, m, "Enemy_Stalchild", build.flatten_actor_param,
                                      build.actor_param_path, build.ref_to_member)

    def test_b_the_world_numbers_are_links_the_rest_the_enemys(self):
        m = enemy_members()
        files = form(m)
        comps = byml.loads(files[build.actor_param_path("CoopForm_Stalchild")])["Components"]
        self.assertEqual(comps["LifeRef"], "?" + FORM_LIFE)
        # its LifeParam: the enemy's own file ($parent and LifeParameters kept), only DamageParameters its own
        self.assertEqual(byml.loads(files[FORM_LIFE]), {**byml.loads(m[LIFE]), "DamageParameters": w(FORM_DMG)})
        dmg = byml.loads(files[FORM_DMG])
        self.assertEqual(dmg["InternalDamageParameters"], PLAYER_INTERNAL)
        enemy = byml.loads(m[LIFE_DMG_M])
        self.assertEqual({k: v for k, v in dmg.items() if k != "InternalDamageParameters"},
                         {k: v for k, v in enemy.items() if k != "InternalDamageParameters"})
        self.assertEqual(dmg["ExternalDamageParameters"], ENEMY_EXTERNAL)  # (hits: the enemy's defence, merge flag)
        self.assertEqual(files[LIFE], m[LIFE])  # (the enemy's own files are never edited in place)
        self.assertEqual(files[LIFE_DMG_M], m[LIFE_DMG_M])
        # the Villain is the form's files: the same life; the plain copy is made from them too
        name, villain = enemy_forms.make_villain_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                         build.flatten_actor_param, build.ref_to_member,
                                                         build.actor_param_path)
        self.assertEqual(byml.loads(villain[build.actor_param_path(name)])["Components"]["LifeRef"], "?" + FORM_LIFE)
        self.assertEqual(villain[FORM_DMG], files[FORM_DMG])

    def test_b_a_damage_file_named_by_the_parent_is_read(self):
        # (Enemy_Dinolfos -> Enemy_Lizalfos's LifeParam, Enemy_Tektite_Blue -> Enemy_Tektite_Red's: no DamageParameters
        # of their own file)
        m = enemy_members()
        parent = "Component/LifeParam/Enemy_Lizalfos.game__component__LifeParam.bgyml"
        m[parent] = byml.dumps({"$parent": LIFE_DEFAULT, "DamageParameters": LIFE_DMG})
        m[LIFE] = byml.dumps({"$parent": w(parent), "LifeParameters": w(LIFE_LP)})
        files = form(m)
        self.assertEqual(byml.loads(files[FORM_LIFE]), {"$parent": w(parent), "LifeParameters": w(LIFE_LP),
                                                        "DamageParameters": w(FORM_DMG)})
        self.assertEqual(byml.loads(files[FORM_DMG])["ExternalDamageParameters"], ENEMY_EXTERNAL)

    def test_b_a_missing_file_leaves_the_kind_out_by_name(self):
        m = enemy_members()
        del m[LIFE_DMG_M]
        with self.assertRaisesRegex(enemy_forms.FormError, "names no DamageParameters"):
            form(m)
        pm, pc = player()
        del pm[PLAYER_DMG]
        with self.assertRaisesRegex(enemy_forms.FormError, "the player's pack has no DamageParameters"):
            form(player_parts=(pm, pc))
        pm, pc = player()
        with self.assertRaisesRegex(enemy_forms.FormError, "the player's pack has no LifeParam"):
            form(player_parts=(pm, {k: v for k, v in pc.items() if k != "LifeRef"}))

    def test_b_the_check_refuses_numbers_that_are_not_links_or_a_changed_defence(self):
        m = enemy_members()
        files = form(m)
        enemy = byml.loads(m[LIFE_DMG_M])
        check = lambda f: enemy_forms.check_form_life(f, "CoopForm_Stalchild", build.actor_param_path,  # noqa: E731
                                                      build.ref_to_member, enemy, PLAYER_INTERNAL)
        check(files)
        bad = dict(files, **{FORM_DMG: damage_doc(ENEMY_INTERNAL, ENEMY_EXTERNAL)})
        with self.assertRaisesRegex(enemy_forms.FormError, "is not the player's"):
            check(bad)
        bad = dict(files, **{FORM_DMG: damage_doc(PLAYER_INTERNAL, {"IsMergeSameFrameHitInfo": False})})
        with self.assertRaisesRegex(enemy_forms.FormError, "is not the enemy's"):
            check(bad)
        ap = build.actor_param_path("CoopForm_Stalchild")
        comps = byml.loads(files[ap])["Components"]
        bad = dict(files, **{ap: byml.dumps({"Components": dict(comps, LifeRef="?" + LIFE)})})
        with self.assertRaisesRegex(enemy_forms.FormError, "LifeParam is not its form's own"):
            check(bad)

    def test_b_the_size_table_gives_the_damage_file_the_room_of_both(self):
        m = enemy_members()
        pm, pc = player()
        src = enemy_forms.life_sources(m, "Enemy_Stalchild", "CoopForm_Stalchild", build.flatten_actor_param,
                                       build.ref_to_member, pm, pc, shared_members())
        self.assertEqual(src, {FORM_LIFE: [LIFE], FORM_DMG: [LIFE_DMG_M, PLAYER_DMG]})


GAME_ROMFS = os.environ.get("COOP_TEST_ROMFS", "")


@unittest.skipUnless(GAME_ROMFS and os.path.isdir(GAME_ROMFS), "COOP_TEST_ROMFS: the game's romfs (read only)")
class FormWorldParityGameFilesTest(unittest.TestCase):
    """Phase 2 on the game's own files: every kind's life files are made, the block is the player's (both ages share
    it), the rest is the enemy's, and no kind keeps a life condition."""

    def test_every_kind(self):
        from puppet_pack import sarc, zs
        dicts = zs.Dicts.from_romfs(GAME_ROMFS)

        def read(rel):
            with open(os.path.join(GAME_ROMFS, *rel.split("/")), "rb") as f:
                return sarc.read(dicts.decompress(f.read()))
        shared = read(enemy_forms.FORM_SENSOR_HIT_PACK)
        blocks = []
        for age in ("Player_Child", "Player_Adult"):
            pm = read(f"Pack/Actor/{age}.pack.zs")
            blocks.append(enemy_forms.player_world_damage(pm, build.flatten_actor_param(pm, age),
                                                          build.ref_to_member, shared)[1])
        self.assertEqual(blocks[0], blocks[1])
        self.assertEqual(blocks[0]["FallDamageParameters"]["FallDamageMin"], 2)
        for source, name in enemy_forms.FORMS:
            with self.subTest(source=source):
                m = read(f"Pack/Actor/{source}.pack.zs")
                plan = enemy_forms.life_plan(m, source, name, build.flatten_actor_param, build.ref_to_member, shared)
                life, ref = enemy_forms.form_life_files(m, plan, blocks[0], build.ref_to_member, shared)
                files = {**m, **life, build.actor_param_path(name): byml.dumps({"Components": dict(
                    {k: v for k, v in build.flatten_actor_param(m, source).items()
                     if k not in enemy_forms.FORM_DROP_COMPONENTS}, LifeRef=ref)})}
                enemy_forms.check_form_life(files, name, build.actor_param_path, build.ref_to_member,
                                            enemy_forms._merged(plan["damage"][0], build.ref_to_member, m, shared),
                                            blocks[0])


class FormCopyTest(unittest.TestCase):
    """Row 342 P3: the other games' copy of a form (enemy_forms.make_copy_variant)."""

    def with_sensor(self):
        return enemy_members()  # (its EnemyBase names the SensorHitParam, as the romfs' enemies)

    def test_the_copy_gives_and_takes_no_hit_but_is_the_form_otherwise(self):
        files = form(self.with_sensor())
        form_comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertIn("SensorHitRef", form_comps)  # the player's own form fights
        name, copy = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        self.assertEqual(name, "CoopFormCopy_Stalchild")
        comps = byml.loads(copy["Actor/CoopFormCopy_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertNotIn("SensorHitRef", comps)
        self.assertEqual({k: v for k, v in form_comps.items() if k not in enemy_forms.COPY_DROP_COMPONENTS}, comps)
        self.assertNotIn("Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml", copy)
        for k, v in files.items():  # every other file is the form's own (its BSA, scheduler, AI, model)
            if k != "Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml":
                self.assertEqual(copy[k], v)
        self.assertEqual(set(copy) - {"Actor/CoopFormCopy_Stalchild.engine__actor__ActorParam.bgyml"},
                         set(files) - {"Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"})

    def test_the_copy_keeps_only_the_action_layer_too(self):
        # P-AI: the copy is made from the form's files, so it has the form's brain root, scheduler and AI files.
        m, gai = checked_members()
        files = form(m, gai=gai)
        _, copy = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        comps = byml.loads(copy["Actor/CoopFormCopy_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        bsa = byml.loads(copy[build.ref_to_member(comps["BSARef"])])
        self.assertEqual(bsa["BrainAinPath"], enemy_forms.FORM_BRAIN_ROOT)
        self.assertEqual(byml.loads(copy[build.ref_to_member(bsa["SchedulerParamPath"])])["BrainVerbs"], [])
        self.assertNotIn(FIGHT_AI, copy)
        self.assertNotIn(CONT, copy)
        for k in ("PerceptionReceiverRef", "AttentionSenderRef"):
            self.assertNotIn(k, comps)

    def test_copy_name_errors(self):
        with self.assertRaises(enemy_forms.FormError):
            enemy_forms.copy_name("Enemy_Stalchild")
        with self.assertRaises(enemy_forms.FormError):
            enemy_forms.make_copy_variant({}, "CoopForm_Stalchild", build.actor_param_path)

    def test_the_hook_makes_the_same_copy_names(self):
        import re
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
        with open(os.path.join(root, "lichii", "hook", "coop_form_copies.h"), encoding="utf-8") as f:
            text = f.read()
        self.assertIsNotNone(re.search(r'kCopyPrefix = "CoopFormCopy_";', text))
        self.assertIsNotNone(re.search(r'kFormPrefix = "CoopForm_";', text))
        self.assertTrue(enemy_forms.COPY_VARIANT)


def _make_msbt(entries):
    """An MSBT's bytes (test_msbt.make_msbt, loaded from beside this file): entries [(label, items)]."""
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        "_test_msbt_for_forms", os.path.join(os.path.dirname(os.path.abspath(__file__)), "test_msbt.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.make_msbt(entries)


class _Plain:
    """dicts for write_form_names: the archives are written uncompressed here."""
    @staticmethod
    def decompress(data):
        return data


class FormNamesTest(unittest.TestCase):
    """A #105 01:35: the strip shows each form by the game's own name (enemy_forms.NAMES_FILE)."""

    def test_game_names_take_the_text_without_its_tags(self):
        from puppet_pack import msbt
        en = msbt.read(_make_msbt([("Enemy_Foo_Name", ["Foo Bar"]), ("Enemy_Bar_Name", [])]))
        de = msbt.read(_make_msbt([("Enemy_Foo_Name", [msbt.Tag(201, 1, b"\x01\x00"), "Das  Foo\t"])]))
        names = enemy_forms.game_names({"USen": en, "EUde": de}, ["Enemy_Foo", "Enemy_Bar", "Enemy_None"])
        self.assertEqual(names, {"Enemy_Foo": {"USen": "Foo Bar", "EUde": "Das Foo"}})

    def test_names_text_one_line_per_form_and_language(self):
        text = enemy_forms.names_text([("Enemy_Foo", "CoopForm_Foo"), ("Enemy_Bar", "CoopForm_Bar")],
                                      {"Enemy_Foo": {"USen": "Foo", "EUde": "Föö"}})
        self.assertEqual(text, "CoopForm_Foo\tEUde\tFöö\nCoopForm_Foo\tUSen\tFoo\n")

    def test_mals_archives_newest_product_per_language(self):
        with tempfile.TemporaryDirectory() as d:
            for n in ("USen.Product.100.sarc.zs", "USen.Product.110.sarc.zs", "EUde.Product.99.sarc.zs",
                      "USen.Product.x.sarc.zs", "readme.txt"):
                open(os.path.join(d, n), "wb").close()
            got = enemy_forms.mals_archives(d)
            self.assertEqual(sorted(got), ["EUde", "USen"])
            self.assertTrue(got["USen"].endswith("USen.Product.110.sarc.zs"))
            self.assertEqual(enemy_forms.mals_archives(os.path.join(d, "missing")), {})

    def test_write_form_names_beside_the_manifest(self):
        from puppet_pack import sarc
        with tempfile.TemporaryDirectory() as d:
            romfs, mod = os.path.join(d, "romfs"), os.path.join(d, "mod")
            os.makedirs(os.path.join(romfs, "Mals"))
            os.makedirs(mod)
            arc = sarc.write({enemy_forms.NAMES_MSBT: _make_msbt([("Enemy_Stalchild_Name", ["Bone Kid"])])})
            with open(os.path.join(romfs, "Mals", "USen.Product.110.sarc.zs"), "wb") as f:
                f.write(arc)
            with open(os.path.join(romfs, "Mals", "EUde.Product.110.sarc.zs"), "wb") as f:
                f.write(b"not an archive")
            forms = [{"actor": "CoopForm_Stalchild", "from": "Enemy_Stalchild"},
                     {"actor": "CoopFormCopy_Stalchild", "from": "Enemy_Stalchild", "copy_of": "CoopForm_Stalchild"}]
            logs = []
            build.write_form_names(romfs, mod, _Plain, forms, logs.append)
            path = os.path.join(mod, enemy_forms.NAMES_FILE)
            with open(path, encoding="utf-8") as f:
                self.assertEqual(f.read(), "CoopForm_Stalchild\tUSen\tBone Kid\n")
            self.assertTrue(any("EUde not read" in line for line in logs))
            build.write_form_names(romfs, mod, _Plain, [], logs.append)  # no form made: the old file goes
            self.assertFalse(os.path.exists(path))

    def test_damaged_zstd_archive_is_a_value_error_and_skipped(self):
        # rc17 audit nit: zstandard's ZstdError is no ValueError, so a damaged .zs used to escape write_form_names'
        # except list and stop the pack build. zs.Dicts.decompress now raises zs.ZsError (a ValueError).
        import zstandard
        from puppet_pack import sarc, zs
        dicts = zs.Dicts(sarc.write({}))
        good = zstandard.ZstdCompressor(write_content_size=True).compress(b"x" * 4000)
        self.assertEqual(dicts.decompress(good), b"x" * 4000)
        bad = good[:6] + bytes(b ^ 0xFF for b in good[6:])
        for raw in (bad, good[:5], zs.ZSTD_MAGIC + b"\x20"):
            with self.assertRaises(zs.ZsError):
                dicts.decompress(raw)
        self.assertTrue(issubclass(zs.ZsError, ValueError))
        with tempfile.TemporaryDirectory() as d:
            romfs, mod = os.path.join(d, "romfs"), os.path.join(d, "mod")
            os.makedirs(os.path.join(romfs, "Mals"))
            os.makedirs(mod)
            arc = sarc.write({enemy_forms.NAMES_MSBT: _make_msbt([("Enemy_Stalchild_Name", ["Bone Kid"])])})
            with open(os.path.join(romfs, "Mals", "USen.Product.110.sarc.zs"), "wb") as f:
                f.write(zstandard.ZstdCompressor(write_content_size=True).compress(arc))
            with open(os.path.join(romfs, "Mals", "EUde.Product.110.sarc.zs"), "wb") as f:
                f.write(bad)
            logs = []
            build.write_form_names(romfs, mod, dicts, [{"actor": "CoopForm_Stalchild", "from": "Enemy_Stalchild"}],
                                   logs.append)
            with open(os.path.join(mod, enemy_forms.NAMES_FILE), encoding="utf-8") as f:
                self.assertEqual(f.read(), "CoopForm_Stalchild\tUSen\tBone Kid\n")
            self.assertTrue(any("EUde not read (damaged zstd frame" in line for line in logs), logs)


class _FakeNupReader:
    """hud.NupReader's read/glob over a dict (a .nup build's game)."""

    def __init__(self, files):
        self.files = files
        self.reads = []

    def read(self, rel):
        self.reads.append(rel)
        if rel not in self.files:
            raise KeyError(rel)
        return self.files[rel]

    def glob(self, pattern):
        import fnmatch
        return sorted(r for r in self.files if fnmatch.fnmatchcase(r, pattern))


class FormsFromNupTest(unittest.TestCase):
    """c493b2279: a .nup build extracts only extract_nup's list; the forms' sources are fetched from the game."""

    def test_forms_game_files_names_every_form_and_the_newest_ai_global(self):
        game = {f"Pack/{enemy_forms.AI_GLOBAL_GLOB.replace('*', n)}": b"" for n in ("100", "110", "99")}
        rels = build.forms_game_files(_FakeNupReader(game))
        self.assertEqual(rels[:-1], [f"Pack/Actor/{s}.pack.zs" for s, _n in enemy_forms.FORMS]
                         + [f"Pack/Actor/{s}.pack.zs" for s in enemy_forms.form_shot_packs()]  # (R3 + P4: the shots)
                         + ["Pack/Actor/Weapon_Sword_Kokiri.pack.zs", "Pack/ResidentCommon.pack.zs"])
        self.assertEqual(rels[-1], f"Pack/{enemy_forms.AI_GLOBAL_GLOB.replace('*', '110')}")

    def test_fetch_writes_missing_keeps_present_skips_absent(self):
        with tempfile.TemporaryDirectory() as romfs:
            os.makedirs(os.path.join(romfs, "Pack", "Actor"))
            with open(os.path.join(romfs, "Pack", "Actor", "Have.pack.zs"), "wb") as f:
                f.write(b"mine")
            reader = _FakeNupReader({"Pack/Actor/Have.pack.zs": b"game", "Pack/Actor/New.pack.zs": b"new"})
            build.fetch_from_game(romfs, reader, ["Pack/Actor/Have.pack.zs", "Pack/Actor/New.pack.zs",
                                                  "Pack/Actor/Gone.pack.zs"])
            with open(os.path.join(romfs, "Pack", "Actor", "Have.pack.zs"), "rb") as f:
                self.assertEqual(f.read(), b"mine")
            with open(os.path.join(romfs, "Pack", "Actor", "New.pack.zs"), "rb") as f:
                self.assertEqual(f.read(), b"new")
            self.assertFalse(os.path.exists(os.path.join(romfs, "Pack", "Actor", "Gone.pack.zs")))
            self.assertNotIn("Pack/Actor/Have.pack.zs", reader.reads)

    def test_fetch_without_reader_does_nothing(self):
        with tempfile.TemporaryDirectory() as romfs:
            build.fetch_from_game(romfs, None, ["Pack/Actor/New.pack.zs"])
            self.assertEqual(os.listdir(romfs), [])


FAIRY_AP = "Actor/Obj_Fairy.engine__actor__ActorParam.bgyml"
FAIRY_MODEL = "Component/ModelInfo/Obj_Fairy.engine__component__ModelInfo.bgyml"


def fairy_members(missing=()):
    comps = {k: "?x/" + k for k in spirit_fairy.SPIRIT_DROP_COMPONENTS if k not in missing}
    comps.update({"ModelInfoRef": "?" + FAIRY_MODEL, "AnimationInfoRef": "?a", "ELinkRef": "?e", "SLinkRef": "?s"})
    return {FAIRY_AP: byml.dumps({"Components": comps}), FAIRY_MODEL: byml.dumps({"FmdbName": "fairy"})}


class SpiritFairyTest(unittest.TestCase):
    def test_drops_exactly_the_listed_components_and_keeps_the_rest(self):
        files = spirit_fairy.make_spirit_fairy(fairy_members(), build.flatten_actor_param, build.actor_param_path)
        own = "Actor/CoopSpiritFairy.engine__actor__ActorParam.bgyml"
        self.assertNotIn(FAIRY_AP, files)
        self.assertEqual(sorted(byml.loads(files[own])["Components"]),
                         ["AnimationInfoRef", "ELinkRef", "ModelInfoRef", "SLinkRef"])
        self.assertIn(FAIRY_MODEL, files)
        spirit_fairy.check_spirit(files, build.actor_param_path)
        # a source that lacks some of them is fine
        files = spirit_fairy.make_spirit_fairy(fairy_members(missing=("CaptureRef", "TargetRef")),
                                               build.flatten_actor_param, build.actor_param_path)
        spirit_fairy.check_spirit(files, build.actor_param_path)
        files[own] = byml.dumps({"Components": {"PhysicsRef": "?x"}})
        with self.assertRaisesRegex(ValueError, "PhysicsRef"):
            spirit_fairy.check_spirit(files, build.actor_param_path)


SHOOTER = "Component/ShooterParam/Enemy_Stalchild.game__component__ShooterParam.bgyml"
SHOT_AP = "Actor/Fake_Bullet.engine__actor__ActorParam.bgyml"


def shooter_members(shot="Fake_Bullet"):
    """enemy_members() with a Shooter making \"shot\" (as Enemy_Octorok's ShooterParam: one ShootableActorSettings)."""
    m = enemy_members()
    ap = byml.loads(m[AP])
    ap["Components"]["ShooterRef"] = "?" + SHOOTER
    m[AP] = byml.dumps(ap)
    m[SHOOTER] = byml.dumps({"ShootableActorSettings": [
        {"Actor": f"Work/Actor/{shot}.engine__actor__ActorParam.gyml", "KeyHash": byml.UInt(2822385070), "MaxActors": 2}]})
    return m


def shot_members():
    """A shot's pack (Enemy_MoblinClub_ShockWave's shape): its ActorParam and an EnemyAttack body sensor."""
    m = attack_members()
    m[SHOT_AP] = byml.dumps({"Components": {"PhysicsRef": "?" + PHYS, "SensorHitRef": "?" + SENSOR_HIT,
                                            "ShootableRef": "?Component/ShootableParam/X.game__component__ShootableParam.bgyml"}})
    return m


class FormShotTest(unittest.TestCase):
    """design-form-kinds-families-0143 R3 (phase 4): the form's Shooter makes its own shot (the attack re-authored as
    the form's body), the copy's the shot's copy (no hits), the Foe and the Villain the enemy's own."""

    def setUp(self):
        from unittest import mock
        p = mock.patch.dict(enemy_forms.FORM_SHOTS, {"CoopForm_Stalchild": "Fake_Bullet"})
        p.start()
        self.addCleanup(p.stop)

    def test_the_form_shoots_its_own_shot(self):
        m = shooter_members()
        files = form(m)
        own = enemy_forms.shooter_path("CoopForm_Stalchild")
        comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(comps["ShooterRef"], "?" + own)
        doc = byml.loads(files[own])
        self.assertEqual(doc["ShootableActorSettings"][0]["Actor"],
                         "Work/Actor/CoopFormShot_Stalchild.engine__actor__ActorParam.gyml")
        self.assertEqual(doc["ShootableActorSettings"][0]["MaxActors"], 2)  # (the rest as the enemy's)
        self.assertEqual(files[SHOOTER], m[SHOOTER])  # the enemy's own file unchanged
        name, copy = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        ccomps = byml.loads(copy[build.actor_param_path(name)])["Components"]
        self.assertEqual(ccomps["ShooterRef"], "?" + enemy_forms.shooter_path(name))
        self.assertEqual(byml.loads(copy[enemy_forms.shooter_path(name)])["ShootableActorSettings"][0]["Actor"],
                         "Work/Actor/CoopFormShotCopy_Stalchild.engine__actor__ActorParam.gyml")
        foe, foe_files = enemy_forms.make_foe_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                      build.flatten_actor_param, build.ref_to_member,
                                                      build.actor_param_path, shared_members())
        self.assertEqual(byml.loads(foe_files[build.actor_param_path(foe)])["Components"]["ShooterRef"], "?" + SHOOTER)
        villain, villain_files = enemy_forms.make_villain_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                                  build.flatten_actor_param, build.ref_to_member,
                                                                  build.actor_param_path)
        self.assertEqual(byml.loads(villain_files[build.actor_param_path(villain)])["Components"]["ShooterRef"],
                         "?" + SHOOTER)

    def test_a_kind_with_no_shot_keeps_the_enemys_shooter(self):
        from unittest import mock
        m = shooter_members()
        with mock.patch.dict(enemy_forms.FORM_SHOTS, {}, clear=True):
            files = form(m)
        comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        self.assertEqual(comps["ShooterRef"], "?" + SHOOTER)
        self.assertNotIn(enemy_forms.shooter_path("CoopForm_Stalchild"), files)

    def test_a_shooter_making_another_shot_leaves_the_kind_out(self):
        with self.assertRaisesRegex(enemy_forms.FormError, "not Fake_Bullet"):
            form(shooter_members(shot="Other_Bullet"))
        m = enemy_members()  # (no Shooter at all)
        with self.assertRaisesRegex(enemy_forms.FormError, "makes \\[\\], not Fake_Bullet"):
            form(m)

    def test_the_shot_hits_as_the_form_and_its_copy_hits_nothing(self):
        s = shot_members()
        before = dict(s)
        shared = {**shared_members(), enemy_forms.FORM_TARGET_COLLECTION: player()[0][enemy_forms.FORM_TARGET_COLLECTION]}
        shots = enemy_forms.build_shots(s, "Fake_Bullet", "CoopForm_Stalchild", build.flatten_actor_param,
                                        build.ref_to_member, build.actor_param_path, shared)
        self.assertEqual(s, before)
        self.assertEqual(sorted(shots), ["CoopFormShotCopy_Stalchild", "CoopFormShot_Stalchild"])
        own = shots["CoopFormShot_Stalchild"]
        self.assertNotIn(SHOT_AP, own)
        self.assertGreater(enemy_forms.check_form_attack(own, "CoopFormShot_Stalchild", build.actor_param_path,
                                                         build.ref_to_member, shared), 0)
        comps = byml.loads(own[build.actor_param_path("CoopFormShot_Stalchild")])["Components"]
        self.assertEqual(comps["ShootableRef"], byml.loads(s[SHOT_AP])["Components"]["ShootableRef"])
        copy = shots["CoopFormShotCopy_Stalchild"]
        ccomps = byml.loads(copy[build.actor_param_path("CoopFormShotCopy_Stalchild")])["Components"]
        self.assertNotIn("SensorHitRef", ccomps)
        self.assertEqual(ccomps["PhysicsRef"], comps["PhysicsRef"])
        self.assertTrue(enemy_forms.shot_attack_sources(s, "Fake_Bullet", "CoopForm_Stalchild",
                                                        build.flatten_actor_param, build.ref_to_member, shared))

    def test_an_attack_all_shot_keeps_its_sensors(self):
        # (Octorok_Bullet: its Body sensor is AttackAll, it hits enemies and players alike)
        s = shot_members()
        for path in (ATK_0, ATK_BASE):
            doc = byml.loads(s[path])
            doc["LayerSensor"] = "AttackAll"
            s[path] = byml.dumps(doc)
        shots = enemy_forms.build_shots(s, "Fake_Bullet", "CoopForm_Stalchild", build.flatten_actor_param,
                                        build.ref_to_member, build.actor_param_path, shared_members())
        comps = byml.loads(shots["CoopFormShot_Stalchild"][build.actor_param_path("CoopFormShot_Stalchild")])["Components"]
        self.assertEqual(comps["PhysicsRef"], "?" + PHYS)
        self.assertEqual(comps["SensorHitRef"], "?" + SENSOR_HIT)
        self.assertEqual(enemy_forms.shot_attack_sources(s, "Fake_Bullet", "CoopForm_Stalchild",
                                                         build.flatten_actor_param, build.ref_to_member,
                                                         shared_members()), {})
        ccomps = byml.loads(shots["CoopFormShotCopy_Stalchild"][
            build.actor_param_path("CoopFormShotCopy_Stalchild")])["Components"]
        self.assertNotIn("SensorHitRef", ccomps)


HOLDER = "Component/ActorHolderParam/Enemy_Stalchild.game__component__ActorHolderParam.bgyml"
BUBBLE_AP = "Work/Actor/Fake_Bubble.engine__actor__ActorParam.gyml"


def holder_members(actor="Fake_Bubble"):
    """enemy_members() with an ActorHolder making \"actor\" (Enemy_MiddleBoss_BigOcto's shape, F10: setting Shabom)."""
    m = enemy_members()
    ap = byml.loads(m[AP])
    ap["Components"]["ActorHolderRef"] = "?" + HOLDER
    m[AP] = byml.dumps(ap)
    m[HOLDER] = byml.dumps({"Settings": [{"Name": "Shabom", "Actor": f"Work/Actor/{actor}.engine__actor__ActorParam.gyml",
                                          "MaxActors": 24, "IsAutoRecreate": True}]})
    return m


class FormShotKindsTest(unittest.TestCase):
    """design-form-actions-all P4 (appendix A2): Dodongo keeps its side-less fire shot (a test only); the Big Octo's
    holder makes the form's own bubble on the player's side, the copy's holder its copy, the Foe and Villain the
    enemy's."""

    def setUp(self):
        from unittest import mock
        p = mock.patch.dict(enemy_forms.FORM_HOLDER_SHOTS, {"CoopForm_Stalchild": "Fake_Bubble"})
        p.start()
        self.addCleanup(p.stop)

    def test_the_real_tables(self):
        self.assertEqual(enemy_forms.FORM_SHOTS_KEPT, {"CoopForm_Dodongo": "Dodongo_Bullet_Fire"})
        self.assertIn(("Enemy_MiddleBoss_BigOcto", "CoopForm_MiddleBoss_BigOcto"), enemy_forms.FORMS)
        self.assertNotIn("CoopForm_Dodongo", enemy_forms.FORM_SHOTS)
        self.assertIn("Enemy_Shabom", enemy_forms.form_shot_packs())
        self.assertIn("Enemy_Shabom_BigOctoChild", enemy_forms.form_shot_packs())

    def test_a_kept_shooter_must_make_its_kept_shot(self):
        from unittest import mock
        with mock.patch.dict(enemy_forms.FORM_HOLDER_SHOTS, {}, clear=True), \
                mock.patch.dict(enemy_forms.FORM_SHOTS_KEPT, {"CoopForm_Stalchild": "Fake_Fire"}):
            files = form(shooter_members(shot="Fake_Fire"))
            comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
            self.assertEqual(comps["ShooterRef"], "?" + SHOOTER)  # (the enemy's own: the fire hits by the form's body)
            with self.assertRaisesRegex(enemy_forms.FormError, "FORM_SHOTS_KEPT"):
                form(shooter_members(shot="Other_Bullet"))

    def test_the_holder_makes_the_forms_own_bubble(self):
        m = holder_members()
        files = form(m)
        comps = byml.loads(files["Actor/CoopForm_Stalchild.engine__actor__ActorParam.bgyml"])["Components"]
        own = "Component/ActorHolderParam/CoopForm_Stalchild.game__component__ActorHolderParam.bgyml"
        self.assertEqual(comps["ActorHolderRef"], "?" + own)
        doc = byml.loads(files[own])
        self.assertEqual(doc["Settings"][0]["Actor"],
                         "Work/Actor/CoopFormShot_Stalchild.engine__actor__ActorParam.gyml")
        self.assertEqual(doc["Settings"][0]["MaxActors"], 24)  # (the rest as the enemy's)
        self.assertEqual(files[HOLDER], m[HOLDER])  # the enemy's own file unchanged
        name, copy = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
        ccomps = byml.loads(copy[build.actor_param_path(name)])["Components"]
        cown = "Component/ActorHolderParam/CoopFormCopy_Stalchild.game__component__ActorHolderParam.bgyml"
        self.assertEqual(ccomps["ActorHolderRef"], "?" + cown)
        self.assertEqual(byml.loads(copy[cown])["Settings"][0]["Actor"],
                         "Work/Actor/CoopFormShotCopy_Stalchild.engine__actor__ActorParam.gyml")
        foe, foe_files = enemy_forms.make_foe_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                      build.flatten_actor_param, build.ref_to_member,
                                                      build.actor_param_path, shared_members())
        self.assertEqual(byml.loads(foe_files[build.actor_param_path(foe)])["Components"]["ActorHolderRef"],
                         "?" + HOLDER)
        villain, villain_files = enemy_forms.make_villain_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                                  build.flatten_actor_param, build.ref_to_member,
                                                                  build.actor_param_path)
        self.assertEqual(byml.loads(villain_files[build.actor_param_path(villain)])["Components"]["ActorHolderRef"],
                         "?" + HOLDER)

    def test_a_split_kind_has_no_holder_in_any_variant(self):
        # design-forms-missing-kinds-0152 R-holder (the Bari): no Biri is made by the form, its copy, Foe or Villain.
        from unittest import mock
        m = holder_members(actor="Enemy_Biri")
        with mock.patch.dict(enemy_forms.FORM_HOLDER_SHOTS, {}, clear=True):
            kept = form(m)  # (any other kind keeps the enemy's holder)
            ap = build.actor_param_path("CoopForm_Stalchild")
            self.assertEqual(byml.loads(kept[ap])["Components"]["ActorHolderRef"], "?" + HOLDER)
            with mock.patch.object(enemy_forms, "FORM_DROP_HOLDER", ("CoopForm_Stalchild",)):
                with self.assertRaisesRegex(enemy_forms.FormError, "keeps an ActorHolder"):
                    enemy_forms.check_form_holder(kept, "CoopForm_Stalchild", build.actor_param_path,
                                                  build.ref_to_member)
                files = form(m)
                made = {"CoopForm_Stalchild": files}
                name, made_files = enemy_forms.make_copy_variant(files, "CoopForm_Stalchild", build.actor_param_path)
                made[name] = made_files
                name, made_files = enemy_forms.make_foe_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                                build.flatten_actor_param, build.ref_to_member,
                                                                build.actor_param_path, shared_members())
                made[name] = made_files
                name, made_files = enemy_forms.make_villain_variant(files, "CoopForm_Stalchild", m, "Enemy_Stalchild",
                                                                    build.flatten_actor_param, build.ref_to_member,
                                                                    build.actor_param_path)
                made[name] = made_files
                self.assertEqual(len(made), 4)
                for actor, pack in made.items():
                    self.assertTrue(enemy_forms.drops_holder(actor), actor)
                    comps = byml.loads(pack[build.actor_param_path(actor)])["Components"]
                    self.assertNotIn("ActorHolderRef", comps, actor)

    def test_a_holder_not_making_the_bubble_leaves_the_kind_out(self):
        with self.assertRaisesRegex(enemy_forms.FormError, "never makes Fake_Bubble"):
            form(holder_members(actor="Other_Bubble"))
        with self.assertRaisesRegex(enemy_forms.FormError, "no ActorHolderParam"):
            form(enemy_members())

    def test_check_form_holder_refuses_the_enemys_bubble(self):
        files = form(holder_members())
        own = "Component/ActorHolderParam/CoopForm_Stalchild.game__component__ActorHolderParam.bgyml"
        files[own] = byml.dumps({"Settings": [{"Name": "Shabom", "Actor": BUBBLE_AP}]})
        with self.assertRaisesRegex(enemy_forms.FormError, "still makes Fake_Bubble"):
            enemy_forms.check_form_holder(files, "CoopForm_Stalchild", build.actor_param_path, build.ref_to_member)

    def test_the_bubble_is_on_the_players_side(self):
        s = shot_members()
        doc = byml.loads(s[SHOT_AP])
        doc["Components"]["AffiliationRef"] = "?Enemy/EnemyCommon"
        doc["Components"]["DropRef"] = "?x"
        s[SHOT_AP] = byml.dumps(doc)
        shared = {**shared_members(), enemy_forms.FORM_TARGET_COLLECTION: player()[0][enemy_forms.FORM_TARGET_COLLECTION]}
        pc = player()[1]
        shots = enemy_forms.build_shots(s, "Fake_Bullet", "CoopForm_Stalchild", build.flatten_actor_param,
                                        build.ref_to_member, build.actor_param_path, shared, pc["AffiliationRef"],
                                        {"Aff/extra.bgyml": b"aff"})
        own = shots["CoopFormShot_Stalchild"]
        comps = byml.loads(own[build.actor_param_path("CoopFormShot_Stalchild")])["Components"]
        self.assertEqual(comps["AffiliationRef"], pc["AffiliationRef"])
        self.assertNotIn("DropRef", comps)
        self.assertIn("Aff/extra.bgyml", own)
        self.assertGreater(enemy_forms.check_form_attack(own, "CoopFormShot_Stalchild", build.actor_param_path,
                                                         build.ref_to_member, shared), 0)
        ccomps = byml.loads(shots["CoopFormShotCopy_Stalchild"][
            build.actor_param_path("CoopFormShotCopy_Stalchild")])["Components"]
        self.assertNotIn("SensorHitRef", ccomps)
        self.assertEqual(ccomps["AffiliationRef"], pc["AffiliationRef"])


if __name__ == "__main__":
    unittest.main()
