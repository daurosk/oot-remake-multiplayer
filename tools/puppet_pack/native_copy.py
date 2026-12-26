"""Row 11 G2: the native copy's own actor, `CoopNative_<Age>` (docs/native-player.md, "World effects").

A remote player's native copy is a real Player (`Player_<Age>`). Made as it is, its physics is the player's:
the game's areas, loading zones, items and enemies see it as this game's Link. This module makes, from the
game's own `Player_<Age>` pack, an actor that is that Player in everything (its ActorParam is the player's with
the `$parent` chain merged, so the same class, AI, AS, model, equipment and components) except:

- **Sensors** (Phive/RigidBodySensorParam, the ControllerSet's RigidBodySensorNamePathAry): every one of them is a
  copy of its own on the sensor layer `NoHit` (Bootup Phive/Config/PhiveConfig.byml LayerSensorCollection[18];
  its row of LayerSensorFilterTable is all 0), with its own Enable*HitMask keys dropped. The player's are
  `Player_ForArea` / `Player_ForArea_Horse` (LayerSensor `Player`, EnableSubLayerHitMask `HitToArea`: area and
  loading-zone triggers), `Player_Tgt_Body` (`Player`, `PlayerTgt`: what attacks, pickups and contact triggers
  hit), `Player_Atk_AtkPlayerBody` / `_Punch` / `_Elbow` (`PlayerAttack`: its body attacks) and
  `Player_Chemical_Body` (`ChemicalObject`: fire, ice, electricity). On `NoHit` nothing in this game hits them
  and they hit nothing.
- **Contact collections** (Phive/ContactCollectionSensorParam, CColSensorNamePathAry `Tgt`, `Atk`, `ForArea`): the
  player's `PlayerReceipt` / `PlayerAttackReceipt` (LayerHitMask `PlayerReceipt` / ...) become copies with
  LayerHitMask `NoHit` (LayerHitMaskSensorCollection: MaskValue 0), so the copy's own code collects no contact.
- **Body entities that are not its ground body** (RigidBodyEntityNamePathAry): `Player_ElasticBody*` (hands and
  feet: grass, cloth, small objects), `Player_ReflectShield` (reflects beams) and `Player_RideAstride` (riding)
  are copies on the entity layer `NoHit` (LayerEntityCollection[14]). The liftable sweep (`Object`) stays the
  player's (G1, patch 0053, keeps the step switches and pots from taking it for the player).
- **Matter bodies** (G3, MatterRigidBodyNamePathAry, all three LayerEntity `Player`): `MainMatterRigidBody` is the
  pack puppet's body (build.npc_matter_body: Npc_Default, LayerEntity Character / SubLayer NPC, Mass 60, with
  Link's own shapes and water values), so this game's Link bumps into the copy as into the puppet and the
  entity-layer queries for `Player` never find it. `ClimbMatterRigidBody` (SubLayer ClimbingPlayer) and
  `WeightBody` (Mass 90: what weighs scales and platforms down) are copies on `NoHit`: the copy's own Player code
  turns them on when it climbs or stands on something, and in this game they would press, tilt or count as the
  player. The character controller (its preset `Player` with the ragdoll it is built for) stays the player's.
- **Damage** (G3, LifeParam DamageParameters): a copy of the player's with every damage amount 0 (DamageRates,
  the internal burn/fall/lava/frozen/poison/scorching/underwater/electric amounts) and IsForbidInstaKill, so
  nothing in this game, nor its own falls, takes the copy's hearts (the puppet has none to take).
- **Death** (G3, DeathRef): the player's DeathParam with its own DeathProcedures table,
  `System/CombinationDataTableData/CoopNative_Player_game__death__DeathReasonProcedures...` (a loose romfs file as
  the game's own): the player's rows (Player_game__death__DeathReasonProcedures) with every reason ignored and no
  procedure. The player's table runs procedure 1645062411 (used by no other actor's table: its game over) on
  LifeDepleted, SideCrushed and UpperCrushed; the copy never dies on its own, as the puppet.
- **Life** (LifeRef -> LifeParameters): the player's `LifeGameDataSyncParam` (GameData hashes 833312128 / 4225768865:
  the save's current and max hearts) is dropped, so the copy's life is its own and never this game's save.
- **Perception** (PerceptionEmitterRef), as the pack puppet's (build.py puppet_emitter / add_perception, on since
  the perception-on-a lane proof): the player's own emitter (resident, SubLayerSensor `PerceptionPlayer`) without
  EMITTER_DROP (`AdvancedEmitters`: AimTerror), with the player's own AffiliationRef (kept: the merged ActorParam
  has it). Enemies see, turn to and swing at the copy as they do at the puppet; their swings pass through (its
  `Tgt` sensor is on NoHit) and its life is not the save's. Stealth-guard scenes never get a real Player at all
  (Planner::ActorFor: a quiet scene gives the quiet puppet).
- **Attention receiver** (AttentionReceiverRef, design-copy-pack-guards-0142 phase 1): the player's
  AttentionReceiverParam with `IsDoActionUITarget` false. The receiver's init (main+0xc4c090) keeps that value as bit 1
  of the receiver's +0x1bc (its param at receiver+0x20: the flag's value at param+0xa2, "set here" at +0xa8, the
  loader main+0x2d1d180), so the copy's own picks never drive this game's action prompt. Every other key stays the
  player's (IsCheckScreen: no reader found in main, so not changed; HasLockOnState: the copy keeps its lock stance).
- **Room tracker** (VolumeStatsUserRef, same design): the player's VolumeStatsUserParam with `IsSetDungeonRoomID` false,
  so a copy never writes this game's one current dungeon room (row 521's byte +0x22 of the tracker), not even on the
  frame it is made.

**The PvP twin, `CoopNative_<Age>_Pvp`** (rc17, native-pvp-0130; built with `--puppet-pvp`): PvP is on by default, and
the hook shows a player whose copy must take PvP hits as their copy's `_Pvp` actor. Before this twin the native copy
had none, so with PvP on every copy was the puppet's `_Pvp` one and nobody saw the native Link. The twin is the native
copy above with what the puppet's `_Pvp` copy has (build.py add_pvp / pvp_sensors), and nothing else:
- its `Tgt` sensor (`Body_Tgt`) and `Tgt` contact collection (build.PVP_SENSORS) are the player's on an enemy's
  target layer and mask (pvp_targets, row 383: the player's own layer is never hit by Link's attacks): our Link's
  sword, shots and blasts hit it with the game's own collision (the Life's last hit id the hook reads, ReadPvpCopies);
  every other sensor, collection and non-ground body is on NoHit as above (its own attacks hit nothing here);
- its damage rates are the player's (the hit's amount, as the puppet's pvp_life); the internal amounts stay 0 and
  insta-kills forbidden; the hook keeps it alive in the Life step (CopyLives) and its death table ignores every reason;
- an attention sender of its own with EnemyCommon's LockOn and AutoAim clients (build.puppet_pvp): Z-targeting and
  aim assist find it;
- the player's AttackParam rows (build.add_pvp).
Its own files get the size-table room of the game files they are cut from (add_native_copies, build.chain_entry).

Read from the pack, never guessed: build() calls this with the members of the romfs's own `Player_<Age>.pack.zs`.

**G4, a Character Select character's real Player** (`CoopNative_<Age>_C<nnn>`, only in a pack made with that mod): the
same copy, made from the same game pack with three of the character's own pieces, the ones its puppet
`CoopPuppet_<Age>_C<nnn>` has (build.py): its ModelInfo names the character's model project `Player_<Age>_C<nnn>`
(the mod's model; its hook only redirects the exact project `Player_<Age>`, so the viewer's own pick never replaces
it), its AnimationParams are the mod's retargeted ones with the character's own clip sets (build.character_own_sets),
and its ControllerSet's ClothList names the character's cloth (build.character_cloth) when the mod has one. Its
ActorInfo row has at least the mod's heaps (characters.json actor_heaps: up to 685 bones); a heap still too small makes
the game refuse or time out the actor, and the module then shows that character as its puppet (Director::NativeFails).
"""

from . import byml

NATIVE_PREFIX = "CoopNative_"
AGES = ("Adult", "Child")

NOHIT_SENSOR = "NoHit"     # PhiveConfig LayerSensorCollection[18]
NOHIT_ENTITY = "NoHit"     # PhiveConfig LayerEntityCollection[14]
NOHIT_MASK = "NoHit"       # PhiveConfig LayerHitMaskSensorCollection: MaskValue 0
HIT_MASK_KEYS = ("EnableLayerHitMask", "EnableSubLayerHitMask", "BlockableLayerHitMask",
                 "BlockableSubLayerHitMask")
# The entity bodies moved off the player's layer: the ones whose LayerEntity is "Player" (the ground bodies are
# in MatterRigidBodyNamePathAry, not here).
PLAYER_ENTITY = "Player"
LIFE_SYNC_KEY = "LifeGameDataSyncParam"
# Damage (G3): every damage amount in the copy's DamageParameters is 0; heights and angles stay.
DAMAGE_KEEP_SUFFIXES = ("Height", "Start", "Deg", "DegForToggle")
DEATH_TABLE_DIR = "System/CombinationDataTableData/"
DEATH_TABLE_SUFFIX = "_game__death__DeathReasonProcedures.pp__CombinationDataTableData.bgyml"
PLAYER_DEATH_TABLE = DEATH_TABLE_DIR + "Player" + DEATH_TABLE_SUFFIX
NATIVE_DEATH_TABLE = DEATH_TABLE_DIR + NATIVE_PREFIX + "Player" + DEATH_TABLE_SUFFIX
DEATH_CELL_DROP = ("DeathProcedure",)

PHYSICS_SUFFIX = ".engine__component__PhysicsParam.bgyml"
CONTROLLER_SET_SUFFIX = ".phive__ControllerSetParam.bgyml"


class NativeCopyError(Exception):
    pass


PVP_SUFFIX = "_Pvp"  # build.PVP_SUFFIX (build imports this module: kept equal by test_native_copy)


def native_name(age, file=None, *, pvp=False, skin=None):
    """`CoopNative_<age>`, a Character Select character's `CoopNative_<age>_C<file:03d>` (G4), an installed model's
    `CoopNative_<age>_Skin_<id>` (design-custom-models-0145 phase 3); `pvp`: its PvP twin (`..._Pvp`, rc17)."""
    return (f"{NATIVE_PREFIX}{age}" + ("" if file is None else f"_C{file:03d}") + ("" if skin is None else f"_Skin_{skin}")
            + (PVP_SUFFIX if pvp else ""))


def _ref(ref):
    """`?Component/X.bgyml` or `Work/Component/X.gyml` -> the pack member path (build.ref_to_member)."""
    if not isinstance(ref, str) or not ref:
        return None
    p = ref[1:] if ref.startswith("?") else ref
    if p.startswith("Work/"):
        p = p[5:]
        if p.endswith(".gyml"):
            p = p[:-5] + ".bgyml"
    return p


def _work(member):
    """A pack member path -> the `Work/... .gyml` form the Phive params use for their file paths."""
    return "Work/" + (member[:-6] + ".gyml" if member.endswith(".bgyml") else member)


def _merged(members, path):
    """A member with its in-pack `$parent` chain merged (child wins); a parent outside the pack is kept as
    the result's `$parent` (the game finds it by the ref)."""
    chain, seen, outside = [], set(), None
    while path and path not in seen:
        if path not in members:
            outside = path
            break
        seen.add(path)
        doc = byml.loads(members[path])
        if not isinstance(doc, dict):
            raise NativeCopyError(f"{path} is not a dictionary")
        chain.append(doc)
        parent = doc.get("$parent")
        path = _ref(parent)
        if path and path not in members:
            outside = parent
            break
    if not chain:
        raise NativeCopyError(f"{path} is not in the pack")
    out = {}
    for doc in reversed(chain):
        out.update({k: v for k, v in doc.items() if k != "$parent"})
    if outside:
        out = {"$parent": outside, **out}
    return out


def _own_path(member, actor):
    """`Phive/RigidBodySensorParam/Player_Tgt_Body.phive__X.bgyml` -> `.../CoopNative_Adult_Player_Tgt_Body...`."""
    folder, _, file = member.rpartition("/")
    return f"{folder}/{actor}_{file}" if folder else f"{actor}_{file}"


def _sensor(doc):
    out = {k: v for k, v in doc.items() if k not in HIT_MASK_KEYS}
    out["LayerSensor"] = NOHIT_SENSOR
    return out


def _entity(doc):
    out = {k: v for k, v in doc.items() if k not in HIT_MASK_KEYS}
    out["LayerEntity"] = NOHIT_ENTITY
    return out


def _collection(doc):
    out = dict(doc)
    out["LayerHitMask"] = NOHIT_MASK
    out.pop("SubLayerHitMask", None)
    return out


# Row 383 (owner rc17s: "attacking other players lacks the enemy hit effect"): the `_Pvp` copy's target sensor was the
# player's own (Phive/RigidBodySensorParam/Player_Tgt_Body: LayerSensor "Player") with the player's `Tgt` contact
# collection (PlayerReceipt). The game's PhiveConfig (Bootup pack, Phive/Config/PhiveConfig.byml) never pairs our
# Link's attacks with that layer: LayerSensorFilterTable row PlayerAttack hits Object, SmallObject, Enemy, NPC,
# Animal, TgtHitAll, Tree, CustomReceiver, never Player, and Link's `Atk` collection (PlayerAttackReceipt) holds no
# Player either. So our sword never touched the copy in the game: no hit-stop, flash, sparks or sound, no Life record
# (owner rc17s logs: 0 `U2 record` / `strike` lines), and the hit came only from the old PVP_HIT path. The copy's
# target now takes an enemy's (Enemy_Amos_Tgt: LayerSensor "Enemy", EnableLayerHitMask "EnemyReceipt"; its `Tgt`
# collection EnemyReceipt): PlayerAttack, AttackAll (blasts), NPCAttack, Object and TgtHitAll reach it, EnemyAttack
# does not (LayerHitMaskSensorCollection EnemyReceipt), so an enemy's swing no longer flashes a copy (review M3).
PVP_TGT_LAYER = "Enemy"          # PhiveConfig LayerSensorCollection[3]
PVP_TGT_MASK = "EnemyReceipt"    # PhiveConfig LayerHitMaskSensorCollection (Enemy_Amos_Tgt, EnemyReceipt collection)
PVP_TGT_LISTS = {"RigidBodySensorNamePathAry": "sensor", "CColSensorNamePathAry": "collection"}
# Its own files are `<actor>_Tgt_<the player's file>`: the player's `Tgt` and `ForArea` collections are one file
# (PlayerReceipt), and ForArea's NoHit copy is `<actor>_<file>`. pvp_target_game gives the game file back (sizes).
PVP_TGT_INFIX = "Tgt"


def pvp_target_game(file_name):
    """`Tgt_<file>` (an own file's name after its `<actor>_`) -> `<file>`; any other name as it is."""
    head = PVP_TGT_INFIX + "_"
    return file_name[len(head):] if file_name.startswith(head) else file_name


def pvp_target_sensor(doc):
    """The `_Pvp` copy's target sensor: the player's shape and motion on an enemy's target layer and mask (row 383)."""
    out = {k: v for k, v in doc.items() if k not in HIT_MASK_KEYS}
    out["LayerSensor"] = PVP_TGT_LAYER
    out["EnableLayerHitMask"] = PVP_TGT_MASK
    return out


def pvp_target_collection(doc):
    """The `_Pvp` copy's `Tgt` contact collection: an enemy's receipt (row 383)."""
    out = {k: v for k, v in doc.items() if k != "SubLayerHitMask"}
    out["LayerHitMask"] = PVP_TGT_MASK
    return out


def pvp_targets(members, actor, cs, names, files):
    """Puts the entries of ControllerSet `cs` that `names` ({list key: names}, build.PVP_SENSORS) names in a
    PVP_TGT_LISTS list on own copies made by pvp_target_sensor / pvp_target_collection (row 383), each written to
    `files` at `_own_path(src, actor + "_Tgt")` (PVP_TGT_INFIX). Returns {own path: the player's member it is cut from}."""
    made = {"sensor": pvp_target_sensor, "collection": pvp_target_collection}
    out = {}
    for key, kind in PVP_TGT_LISTS.items():
        want = names.get(key) or ()
        entries = []
        for e in cs.get(key) or ():
            if isinstance(e, dict) and e.get("Name") in want and e.get("FilePath"):
                src = _ref(e["FilePath"])
                if src not in members:
                    raise NativeCopyError(f"{e['FilePath']} is not in the pack")
                dst = _own_path(src, f"{actor}_{PVP_TGT_INFIX}")
                files[dst] = byml.dumps(made[kind](_merged(members, src)))
                out[dst] = src
                e = {**e, "FilePath": _work(dst)}
            entries.append(e)
        if key in cs:
            cs[key] = entries
    return out


# Row 383 (OWNER 12-01: "When you hit an enemy there's a slash effect that happens on the enemy. This should happen
# in pvp too."). The hit effect and sound are the game's Reaction tables (Bootup pack Reaction/TableParam/HitEffect
# and HitSound): a cell per `<hit result>___<target>`, the target being the property エフェクト攻撃先所属 /
# サウンド攻撃先所属. With HitSetting IsFollowAffiliation true (the default, the player's ReactionParam) the target
# is the receiver's affiliation: the `_Pvp` copy keeps the player's (Player, enemies must still go for it), so our
# sword's HitDamaged___Player cell called ELink ReactionHit `被ダメージ` (RctHit_PlayerDamage_00, Link's own hurt
# flash) and sound `Player_Damage`, and arrows, slingshot, boomerang, hookshot, hammer and Din's fire called ''
# (nothing). An enemy's cell, HitDamaged___Enemy, is `ダメージ` (RctHit_Damage_00, the slash with its hit-stop) +
# `Hit_Sword`; every weapon has an Enemy key. The game's enemies that are not plain "Enemy" pick their row the same
# way: IsFollowAffiliation false + HitReactionUserNameEffect / ...Sound (Enemy_Stalfos, Enemy_Keese, Enemy_Anubis,
# Enemy_DungeonBoss_Ganon; Stalfos's sound user is "Enemy"). So the `_Pvp` copy's own ReactionParam is the player's
# with that HitSetting on "Enemy" (a Targets element of both tables).
PVP_HIT_SETTING_TYPE = "game__reaction__HitSettingParam"
PVP_HIT_USER = "Enemy"  # HitEffect/HitSound Targets element (murmur3 2194130537, the Enemy affiliation)
PVP_HIT_SETTING = {"IsFollowAffiliation": False, "HitReactionUserNameEffect": PVP_HIT_USER,
                   "HitReactionUserNameSound": PVP_HIT_USER}


def pvp_reaction(members, src):
    """The `_Pvp` copy's own ReactionParam: the player's `src` (its `$parent` chain merged) with
    ExtendedSettings.HitSetting on PVP_HIT_SETTING, so a hit on it plays an enemy's hit effect and sound (row 383)."""
    doc = _merged(members, src)
    ext = doc.get("ExtendedSettings")
    ext = dict(ext) if isinstance(ext, dict) else {}
    hit = ext.get("HitSetting")
    hit = dict(hit) if isinstance(hit, dict) else {}
    if hit.get("$type", PVP_HIT_SETTING_TYPE) != PVP_HIT_SETTING_TYPE:
        raise NativeCopyError(f"{src}: its HitSetting is a {hit['$type']}, not a {PVP_HIT_SETTING_TYPE}")
    hit["$type"] = PVP_HIT_SETTING_TYPE
    hit.update(PVP_HIT_SETTING)
    ext["HitSetting"] = hit
    doc["ExtendedSettings"] = ext
    return doc


def _retarget(members, actor, entries, make, files, keep=None, keep_names=()):
    """The ControllerSet list `entries` with each FilePath pointing at a copy of its own (made by `make`)
    in `files`; an entry `keep(doc)` says True for, or whose Name is in `keep_names`, stays the player's.
    Returns (new list, changed names)."""
    out, changed = [], []
    for e in entries or ():
        if not isinstance(e, dict) or not e.get("FilePath") or e.get("Name") in keep_names:
            out.append(e)
            continue
        src = _ref(e["FilePath"])
        if src not in members:
            raise NativeCopyError(f"{e['FilePath']} is not in the pack")
        doc = _merged(members, src)
        if keep is not None and keep(doc):
            out.append(e)
            continue
        dst = _own_path(src, actor)
        files[dst] = byml.dumps(make(doc))
        out.append({**e, "FilePath": _work(dst)})
        changed.append(e.get("Name"))
    return out, changed


def native_controller_set(members, cs_src, actor, files, pvp_keep=None):
    """The player's ControllerSet (merged) with the sensors, the contact collections and the non-ground entity
    bodies on their own NoHit copies. `pvp_keep` (the PvP twin: build.PVP_SENSORS): {list key: names} that stay the
    player's, each of which must be there. Returns (the set, {list key: changed names})."""
    cs = _merged(members, cs_src)
    changes = {}
    keep = pvp_keep or {}
    if not cs.get("RigidBodySensorNamePathAry"):
        raise NativeCopyError(f"the player's ControllerSet {cs_src} has no RigidBodySensorNamePathAry")
    for key in ("RigidBodySensorNamePathAry", "CColSensorNamePathAry"):
        have = {e.get("Name") for e in cs.get(key) or () if isinstance(e, dict)}
        missing = [n for n in keep.get(key, ()) if n not in have]
        if missing:
            raise NativeCopyError(f"the player's ControllerSet {cs_src} has no {'/'.join(missing)} in {key}")
    cs["RigidBodySensorNamePathAry"], changes["sensors"] = _retarget(
        members, actor, cs["RigidBodySensorNamePathAry"], _sensor, files,
        keep_names=keep.get("RigidBodySensorNamePathAry", ()))
    cs["CColSensorNamePathAry"], changes["collections"] = _retarget(
        members, actor, cs.get("CColSensorNamePathAry"), _collection, files,
        keep_names=keep.get("CColSensorNamePathAry", ()))
    cs["RigidBodyEntityNamePathAry"], changes["entities"] = _retarget(
        members, actor, cs.get("RigidBodyEntityNamePathAry"), _entity, files,
        keep=lambda d: d.get("LayerEntity") != PLAYER_ENTITY)
    if keep:
        changes["pvp_target"] = sorted(pvp_targets(members, actor, cs, keep, files))  # row 383
    return cs, changes


def native_life(members, life_src, actor, files, pvp=False):
    """The player's LifeParam (merged) whose LifeParameters is a copy without the save sync and whose
    DamageParameters takes no hearts (native_damage; `pvp`: pvp_damage). Returns the LifeParam document."""
    life = _merged(members, life_src)
    dmg_src = _ref(life.get("DamageParameters"))
    if not dmg_src or dmg_src not in members:
        raise NativeCopyError(f"the player's LifeParam {life_src} has no DamageParameters in the pack")
    dmg_dst = _own_path(dmg_src, actor)
    files[dmg_dst] = byml.dumps((pvp_damage if pvp else native_damage)(_merged(members, dmg_src)))
    life["DamageParameters"] = _work(dmg_dst)
    params_src = _ref(life.get("LifeParameters"))
    if not params_src or params_src not in members:
        raise NativeCopyError(f"the player's LifeParam {life_src} has no LifeParameters in the pack")
    params = _merged(members, params_src)
    params.pop(LIFE_SYNC_KEY, None)
    dst = _own_path(params_src, actor)
    files[dst] = byml.dumps(params)
    life["LifeParameters"] = _work(dst)
    return life


def native_emitter(members, src):
    """The puppet's emitter (build.puppet_emitter): the player's without build.EMITTER_DROP."""
    from .build import EMITTER_DROP  # build imports this module: its table at call time, never a copy
    return {k: v for k, v in _merged(members, src).items() if k not in EMITTER_DROP}


def native_matter(members, entries, actor, files):
    """The ControllerSet's MatterRigidBodyNamePathAry for the copy: the main body is the puppet's
    (build.npc_matter_body), every other one (climb, weight) a NoHit copy. Returns (new list, changed names)."""
    from .build import MATTER_MAIN, npc_matter_body
    out, changed = [], []
    for e in entries or ():
        src = _ref(e.get("FilePath")) if isinstance(e, dict) else None
        if not src:
            out.append(e)
            continue
        if src not in members:
            raise NativeCopyError(f"{e['FilePath']} is not in the pack")
        doc = _merged(members, src)
        made = npc_matter_body(doc) if e.get("Name") == MATTER_MAIN else _entity(doc)
        dst = _own_path(src, actor)
        files[dst] = byml.dumps(made)
        out.append({**e, "FilePath": _work(dst)})
        changed.append(e.get("Name"))
    if MATTER_MAIN not in changed:
        raise NativeCopyError(f"the player's ControllerSet has no {MATTER_MAIN}")
    return out, changed


def _no_damage(value, key=""):
    """`value` with every plain number > 0 set to 0, except under a key ending in DAMAGE_KEEP_SUFFIXES. A dict keeps
    its type (byml.Hash32: DamageRates' hash keys); typed numbers (byml.UInt: hashes) and bools stay."""
    if isinstance(value, dict):
        return type(value)({k: _no_damage(v, str(k)) for k, v in value.items()})
    if type(value) not in (int, float) or key.endswith(DAMAGE_KEEP_SUFFIXES):
        return value
    return type(value)(0) if value > 0 else value


def native_damage(params):
    """The player's merged DamageParameters with every damage amount 0 (rates, the internal amounts; a negative
    value such as FallDamageInstaKillHeight -1 = off stays) and insta-kills forbidden."""
    out = dict(params)
    for key in ("ExternalDamageParameters", "InternalDamageParameters"):
        if isinstance(out.get(key), dict):
            out[key] = _no_damage(out[key])
    ext = dict(out.get("ExternalDamageParameters") or {})
    ext["IsForbidInstaKill"] = True
    out["ExternalDamageParameters"] = ext
    return out


def pvp_damage(params):
    """The PvP twin's DamageParameters: the player's external damage rates (a hit's amount, as the puppet's _Pvp
    copy: build.pvp_life), the internal amounts (its own falls, lava, burns ...) 0 and insta-kills forbidden."""
    out = dict(params)
    if isinstance(out.get("InternalDamageParameters"), dict):
        out["InternalDamageParameters"] = _no_damage(out["InternalDamageParameters"])
    ext = dict(out.get("ExternalDamageParameters") or {})
    ext["IsForbidInstaKill"] = True
    out["ExternalDamageParameters"] = ext
    return out


def native_death_table(table):
    """The copy's DeathReasonProcedures table from the player's: every row's reason ignored, no procedure."""
    out = dict(table)
    cells = {}
    for key, cell in (table.get("CellList") or {}).items():
        c = {k: v for k, v in cell.items() if k not in DEATH_CELL_DROP}
        c["IsIgnoreThisDeathReason"] = True
        cells[key] = c
    if not cells:
        raise NativeCopyError("the player's death table has no rows")
    out["CellList"] = cells
    return out


def _put(files, src, actor, doc):
    dst = _own_path(src, actor)
    files[dst] = byml.dumps(doc)
    return "?" + dst


def native_cloth(cs, cloth_path):
    """G4: the merged ControllerSet `cs` with every ClothList path on `cloth_path` (a character's own cloth)."""
    entries = [e for e in cs.get("ClothList") or () if isinstance(e, dict) and "Path" in e]
    if not entries:
        raise NativeCopyError("the player's ControllerSet has no ClothList path for the character's cloth")
    cs["ClothList"] = [{**e, "Path": cloth_path} if isinstance(e, dict) and "Path" in e else e
                       for e in cs["ClothList"]]
    return cs


RECEIVER_KEY = "AttentionReceiverRef"
RECEIVER_OFF = ("IsDoActionUITarget",)      # main+0xc4c090: bit 1 of the receiver's +0x1bc (the action prompt's target)
VOLUME_STATS_KEY = "VolumeStatsUserRef"
VOLUME_STATS_OFF = ("IsSetDungeonRoomID",)  # row 521: the tracker's byte +0x22 (the game's one current room)


def native_flags_off(members, src, keys):
    """The player's param `src` (merged) with each of `keys` false (design-copy-pack-guards-0142): the rest as the
    player's. A key the player's file does not set is set false too (the copy must not take a default of true)."""
    doc = _merged(members, src)
    for k in keys:
        doc[k] = False
    return doc


def build_native_copy(members, age, collect, flatten, pvp_clients=None, file=None, cloth_path=None, footstep=None,
                      skin=None):
    """(files {member: bytes}, the ActorParam document, report {what: names}) for `CoopNative_<age>` from the
    members of the game's `Player_<age>` pack. `collect` / `flatten` are build.collect_members /
    build.flatten_actor_param (passed in: build imports this module). `pvp_clients` (build.attention_clients):
    the PvP twin `..._Pvp` instead (the module docstring); its report's "attention" maps each
    attention file it made to the EnemyCommon file it is cut from. G4: `file`, a character's copy
    `CoopNative_<age>_C<file>` (`members` then carry the character's AnimationParams); `cloth_path`, its own cloth.
    Both together: that character's PvP twin `CoopNative_<age>_C<file>_Pvp`. `footstep` (build.puppet_footstep, or
    None with --player-footsteps / --no-sound: the player's file, as before): row 707 phase 2 (design-fix-510 F1), the
    copy's own footstep param with the puppet's three changes, so it is no second "ProcType Player" stepper writing the
    game's one step pool (main+0x4402d0) and its steps play on its own user. Its report's "footstep" maps the file
    to the player's file it stands in for (sizes; add_native_copies pops it)."""
    if age not in AGES:
        raise NativeCopyError(f"no such age {age!r}")
    pvp = pvp_clients is not None
    actor = native_name(age, file, pvp=pvp, skin=skin)
    comps = dict(flatten(members, f"Player_{age}"))
    for key in ("PhysicsRef", "LifeRef", "PerceptionEmitterRef", "AffiliationRef", "DeathRef"):
        if not _ref(comps.get(key)) or _ref(comps[key]) not in members:
            raise NativeCopyError(f"Player_{age}'s ActorParam has no {key} in the pack")
    doc = {"Components": comps}
    files = collect(members, doc)
    report = {}
    own_step = footstep(doc, actor) if footstep is not None else None
    if own_step:
        if own_step[2] not in members:
            raise NativeCopyError(f"the player's footstep param {own_step[2]} is not in the pack")
        files[own_step[0]] = own_step[1]  # its $parent, the player's file and that one's parent, stay in the pack
        comps["SoundFootStepRef"] = "?" + own_step[0]

    phys_src = _ref(comps["PhysicsRef"])
    phys = _merged(members, phys_src)
    cs_src = _ref(phys.get("ControllerSetPath"))
    if not cs_src or cs_src not in members:
        raise NativeCopyError(f"the player's physics param {phys_src} has no ControllerSet in the pack")
    pvp_keep = None
    if pvp:
        from .build import PVP_SENSORS  # build imports this module: its table at call time, never a copy
        pvp_keep = {k: v for k, v in PVP_SENSORS.items()
                    if k in ("RigidBodySensorNamePathAry", "CColSensorNamePathAry")}
    cs, report = native_controller_set(members, cs_src, actor, files, pvp_keep)
    if cloth_path:
        cs = native_cloth(cs, cloth_path)
        report["cloth"] = [cloth_path]
    cs["MatterRigidBodyNamePathAry"], report["matter"] = native_matter(
        members, cs.get("MatterRigidBodyNamePathAry"), actor, files)
    cs_dst = _own_path(cs_src, actor)
    files[cs_dst] = byml.dumps(cs)
    phys["ControllerSetPath"] = _work(cs_dst)
    comps["PhysicsRef"] = _put(files, phys_src, actor, phys)

    life_src = _ref(comps["LifeRef"])
    comps["LifeRef"] = _put(files, life_src, actor, native_life(members, life_src, actor, files, pvp))
    em_src = _ref(comps["PerceptionEmitterRef"])
    comps["PerceptionEmitterRef"] = _put(files, em_src, actor, native_emitter(members, em_src))
    death_src = _ref(comps["DeathRef"])
    death = _merged(members, death_src)
    if _ref(death.get("DeathProcedures")) != PLAYER_DEATH_TABLE:
        raise NativeCopyError(f"the player's DeathParam {death_src} does not name {PLAYER_DEATH_TABLE}")
    death["DeathProcedures"] = _work(NATIVE_DEATH_TABLE)
    comps["DeathRef"] = _put(files, death_src, actor, death)
    report["components"] = ["PhysicsRef", "LifeRef", "PerceptionEmitterRef", "DeathRef"]
    # design-copy-pack-guards-0142 phase 1: the copy's receiver drives no action prompt, its tracker sets no room.
    # (A player pack without the component has nothing to guard: left as it is.)
    for key, off in ((RECEIVER_KEY, RECEIVER_OFF), (VOLUME_STATS_KEY, VOLUME_STATS_OFF)):
        if key not in comps:
            continue
        src = _ref(comps[key])
        if not src or src not in members:
            raise NativeCopyError(f"Player_{age}'s ActorParam {key} is not in the pack")
        comps[key] = _put(files, src, actor, native_flags_off(members, src, off))
        report["components"].append(key)
    if pvp:
        report["attention"] = native_pvp_attention(members, comps, actor, files, pvp_clients)
        report["components"].append("AttentionSenderRef")
        # pvp-aim-pos: its own position calculator (Navi, the lock-on cursor and camera at the body, not the feet)
        from .build import pvp_position_calculator, BuildError, POSITION_CALCULATOR_REF
        try:
            calc = pvp_position_calculator(members, comps, actor, age)
        except BuildError as e:
            raise NativeCopyError(str(e)) from e
        for path, (data, _) in calc.items():
            files[path] = data
            comps[POSITION_CALCULATOR_REF] = "?" + path
        report["components"].append(POSITION_CALCULATOR_REF)
        # Row 481 phase 2 (design-row481 U4 N2): Navi over the twin's head. Its table is Player_<age>'s (the real
        # Link's): an own cut copy of it ($parent kept) names the twin's own NaviAttentionParam; the player's is untouched.
        # (A player with no table, never in the romfs: the twin's first table of its own, as the plain `_Pvp` copy's.)
        from .build import pvp_navi_table, pvp_navi_table_path, GAME_PARAM_TABLE_REF
        table_src = _ref(comps.get(GAME_PARAM_TABLE_REF)) or None
        try:
            navi = pvp_navi_table(members, actor, cut_from=table_src)
        except BuildError as e:
            raise NativeCopyError(str(e)) from e
        for path, (data, _) in navi.items():
            files[path] = data
        comps[GAME_PARAM_TABLE_REF] = "?" + (_own_path(table_src, actor) if table_src else pvp_navi_table_path(actor))
        report["components"].append(GAME_PARAM_TABLE_REF)
        react_src = _ref(comps["ReactionRef"])  # (native_pvp_attention checked it is in the pack)
        comps["ReactionRef"] = _put(files, react_src, actor, pvp_reaction(members, react_src))  # row 383
        report["components"].append("ReactionRef")
    if own_step:
        report["components"].append("SoundFootStepRef")
        report["footstep"] = {own_step[0]: own_step[2]}
    return files, doc, report


def native_pvp_attention(members, comps, actor, files, clients):
    """The PvP twin's attention sender and the player's AttackParam rows (build.add_pvp, for a real Player: its
    SensorHit and Target params are already the player's; its Reaction gets its own after this, pvp_reaction).
    Returns {made file: EnemyCommon file}."""
    from .build import (ATTACK_PARAM_DIR, ATTACK_PARAM_SUFFIX, ATTENTION_CLIENTS, ATTENTION_SENDER_DIR,
                        ATTENTION_SENDER_SUFFIX, _client_src, attention_paths)
    for key in ("SensorHitRef", "ReactionRef", "TargetRef"):
        if not _ref(comps.get(key)) or _ref(comps[key]) not in members:
            raise NativeCopyError(f"the player's ActorParam has no {key} in the pack")
    if any(c not in (clients or {}) for c in ATTENTION_CLIENTS):
        raise NativeCopyError("no EnemyCommon LockOn/AutoAim clients")
    sender, client_paths = attention_paths(actor)
    made = {}
    for c, path in client_paths.items():
        files[path] = byml.dumps(clients[c])
        made[path] = _client_src(c)
    files[sender] = byml.dumps({"ClientList": [_work(client_paths[c]) for c in ATTENTION_CLIENTS]})
    made[sender] = f"{ATTENTION_SENDER_DIR}EnemyCommon{ATTENTION_SENDER_SUFFIX}"
    comps["AttentionSenderRef"] = "?" + sender
    for path in sorted(members):
        if path.startswith(ATTACK_PARAM_DIR) and path.endswith(ATTACK_PARAM_SUFFIX):
            files[path] = members[path]
    return made


def native_info_row(player_row, age, drop=("ActorName",), project=None, pvp=False, file=None, heaps=None, skin=None,
                    sound_list=None):
    """The copy's ActorInfo row: the player's (same heap and class), with its own row id (`pvp`: the PvP twin's);
    `project`: the model project it names instead of the player's (build.link_project, R1; a character's, G4).
    G4: `file`, a character's copy; `heaps` ({field: bytes}, characters.json actor_heaps): each at least that big,
    as the character's puppet row.
    `sound_list` (fix-puppet-voices-0152): the sound list the copy asks for (build.puppet_sound_list_for, its puppet's).
    With the player's own name Player_<Age> the Character Select mod's hook gave the copy the VIEWER's voice."""
    from .build import _num
    from . import byml as _byml
    row = {k: v for k, v in player_row.items() if k not in drop}
    row["__RowId"] = native_name(age, file, pvp=pvp, skin=skin)
    if project:
        row["ModelProjectName"] = project
    if sound_list:
        row["SLinkUserName"] = sound_list
    for key, size in (heaps or {}).items():
        old = row.get(key)
        size = max(int(size), int(_num(old or 0)))
        row[key] = type(old)(size) if isinstance(old, _byml._Num) else size
    return row


def _entry(table, members, src_paths, data, margin):
    """A size-table entry for a file made from the game's `src_paths` (build.chain_entry's rule): the sum of their
    entries, plus build.grown_room when the file is longer than they are (rc17, crash-age-0130: CoopNative_Adult's
    ControllerSet and PhysicsParam are the game's Player ones with longer paths, on Player's own entries: the
    first adult copy ran out of its parse heap in GeneralFormatAsync_), or its bytes and the margin."""
    from . import build as b
    entries = sum(table.get(p) or 0 for p in src_paths)
    room = entries + b.grown_room(members, src_paths, data) if entries else 0
    return max(room, len(data) + margin)


def add_native_copies(romfs, out_romfs, dicts, table, ai_rows, new_ai, new_gai, log=print, projects=None,
                      pvp_clients=None, client_chains=None, characters=None, attention_members=None,
                      own_steps=False, skins=None, sound_lists=None):
    """Writes `Pack/Actor/CoopNative_<Age>.pack.zs` for each age the romfs has, with its ActorInfo / GameActorInfo
    rows and size-table entries (as the stand-ins: build.py). `pvp_clients` (build.attention_clients, a
    `--puppet-pvp` pack): also each age's PvP twin `CoopNative_<Age>_Pvp`, its attention files sized by
    `client_chains` ({EnemyCommon file: its chain}, build.chain_entry), with room for what each grew by over
    `attention_members` (build.ATTENTION_SOURCE's files they are cut from; pack-size-guard). `projects` ({age: project}, build.write_link_projects):
    R1, a pack made with the Character Select mod: the copy's ModelInfo names that project, the game's Link model under
    a name the mod's hook never gives the viewer's own pick (it redirects the project Player_<Age>).
    G4: `characters` ({age: [{"file", "project", "params", "cloth_path", "heaps"}]}, build.build): each character's
    copy `CoopNative_<Age>_C<file>`, made after that age's Link copy; `params` ({member: bytes}) are its AnimationParams
    (their size-table entries are the puppets', set before). Without its age's Link copy no character copy is made.
    design-custom-models-0145 phase 3: `skins` ({age: [{"skin", "project"}]}, build.make_native): each installed
    model-only skin's copy `CoopNative_<Age>_Skin_<id>`, the game's player with its ModelInfo naming the skin's project
    (the model has Link's skeleton, coop_models K5, so Link's clips, cloth and heaps), made after that age's Link copy:
    a player in that model is lifted, carried and thrown by the game's own lift as a Link is.
    `own_steps` (row 707 phase 2): each copy gets its own footstep param (build_native_copy `footstep`); False
    (--player-footsteps, --no-sound) keeps the player's file on every copy, as before.
    `sound_lists` ({age: list}, fix-puppet-voices-0152; None: no voice lists, the player's row as before): the sound list
    each Link copy's (and skin's) row names; a character's copy names its own (`characters`' "sound_list").
    Returns the manifest's "native_copies" list
    [{"actor", "from", "pack", "pack_bytes", "changed"}]; an age whose player pack lacks a piece is left out
    with a log line (the module then keeps that age's copies on the puppet)."""
    import os
    from . import build as b
    out = []
    table_src = os.path.join(romfs, *PLAYER_DEATH_TABLE.split("/"))
    if not os.path.isfile(table_src):
        log(f"{NATIVE_DEATH_TABLE}: no {PLAYER_DEATH_TABLE} in this romfs; native copies left out")
        return out
    table_dst = os.path.join(out_romfs, *NATIVE_DEATH_TABLE.split("/"))
    hint = b.longpath.move_hint(table_dst)
    if hint:
        # (player row 437: the longest name of the pack, 42 characters over the next. Longshot cannot read a mod file
        # past longpath.GAME_MAX, and the copies' DeathParam names this one: none made, as without the table above)
        log(f"{NATIVE_DEATH_TABLE}: native copies left out: {hint}")
        return out
    death = byml.dumps(native_death_table(byml.loads(b.read(table_src))))
    b.write(table_dst, death)
    table.add_new(NATIVE_DEATH_TABLE, _entry(table, None, [PLAYER_DEATH_TABLE], death, b.PACK_SIZE_MARGIN))
    for age in AGES:
        player = f"Player_{age}"
        src = os.path.join(romfs, "Pack", "Actor", f"{player}.pack.zs")
        name = native_name(age)
        if not os.path.isfile(src) or player not in ai_rows:
            log(f"{name}: no {player} in this romfs, left out")
            continue
        members = b.sarc.read(dicts.decompress(b.read(src)))
        made = _add_native_pair(members, age, pvp_clients, client_chains, dicts, out_romfs, table, ai_rows, new_ai,
                                new_gai, log, (projects or {}).get(age),
                                attention_members=attention_members, own_steps=own_steps,
                                sound_list=(sound_lists or {}).get(age))
        if not made:
            continue  # (no Link copy of this age: no character copy either)
        out.extend(made)
        for c in (characters or {}).get(age, ()):
            out.extend(_add_native_pair({**members, **(c.get("params") or {})}, age, pvp_clients, client_chains,
                                        dicts, out_romfs, table, ai_rows, new_ai, new_gai, log, c["project"],
                                        file=c["file"], cloth_path=c.get("cloth_path"), heaps=c.get("heaps"),
                                        attention_members=attention_members, own_steps=own_steps,
                                        sound_list=c.get("sound_list") or (sound_lists or {}).get(age)))
        for s in (skins or {}).get(age, ()):
            out.extend(_add_native_pair(members, age, pvp_clients, client_chains, dicts, out_romfs, table, ai_rows,
                                        new_ai, new_gai, log, s["project"], skin=s["skin"],
                                        attention_members=attention_members, own_steps=own_steps,
                                        sound_list=(sound_lists or {}).get(age)))
    return out


def _add_native_pair(members, age, pvp_clients, client_chains, dicts, out_romfs, table, ai_rows, new_ai, new_gai,
                     log, project, file=None, cloth_path=None, heaps=None, attention_members=None, own_steps=False,
                     skin=None, sound_list=None):
    """One copy (Link's or a character's, G4) and, in a `--puppet-pvp` pack, its PvP twin: their manifest entries
    ([] when the plain copy is left out; no twin without it)."""
    out = []
    for pvp in (False, True) if pvp_clients is not None else (False,):
        made = _add_native_copy(members, age, pvp, pvp_clients, client_chains or {}, dicts, out_romfs, table,
                                ai_rows, new_ai, new_gai, log, project, file, cloth_path, heaps,
                                attention_members=attention_members, own_steps=own_steps, skin=skin,
                                sound_list=sound_list)
        if made is None:
            break  # (no plain copy: no twin either)
        out.append(made)
    return out


def _add_native_copy(members, age, pvp, pvp_clients, client_chains, dicts, out_romfs, table, ai_rows,
                     new_ai, new_gai, log, project, file=None, cloth_path=None, heaps=None, attention_members=None,
                     own_steps=False, skin=None, sound_list=None):
    """One copy of add_native_copies: its pack, rows and size-table entries; its manifest entry, or None (left out)."""
    import os
    from . import build as b
    player = f"Player_{age}"
    name = native_name(age, file, pvp=pvp, skin=skin)
    try:
        files, doc, changed = build_native_copy(members, age, b.collect_members, b.flatten_actor_param,
                                                pvp_clients if pvp else None, file=file, cloth_path=cloth_path,
                                                footstep=b.puppet_footstep if own_steps else None, skin=skin)
    except NativeCopyError as e:
        stays = ("that model stays its puppet" if skin is not None else "that age's copies stay the puppet"
                 if file is None else "that character stays its puppet")
        log(f"{name}: {e}; left out ({stays}{' under PvP: its _Pvp copy' if pvp else ''})")
        return None
    attention = changed.pop("attention", {}) if pvp else {}
    own_step = changed.pop("footstep", {})  # row 707 phase 2: {its footstep param: the player's file}
    info_path = None
    if project:
        # Its own ModelInfo sits in the room of the player's (as the colour puppets' do: build.chain_entry of
        # the player's ModelInfo chain). Sized as the file and 4 KB (124 bytes: 4220; the game's ModelInfo
        # entries run ~5.2 KB over the file), the game dropped every CoopNative create in the rc17d game
        # (forms-pick-342: 15 'request ... dropped (state 4)', where rc17, before this ModelInfo, made them).
        # (G4: a character's copy names its model project Player_<Age>_C<nnn> the same way.)
        game_info = b.ref_to_member(doc["Components"].get("ModelInfoRef"))
        info_path, info = b.tunic_model_info(name, age, project)
        files[info_path] = info
        doc["Components"]["ModelInfoRef"] = "?" + info_path
        table.add_new(info_path, _entry(table, members, b.chain_paths(members, game_info) if game_info else [],
                                        info, b.PACK_SIZE_MARGIN))
    ap = byml.dumps(doc)
    ap_path = b.actor_param_path(name)
    files[ap_path] = ap
    pack = b.sarc.write(files)
    dst_rel = f"Pack/Actor/{name}.pack.zs"
    b.write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, b.PACK_DICT))
    new_ai.append(native_info_row(ai_rows[player], age, project=project, pvp=pvp, file=file, heaps=heaps, skin=skin,
                                  sound_list=sound_list))
    new_gai.append({"__RowId": name})
    table.add_new(b.strip_zs(dst_rel), ((len(pack) + 0x1F) & ~0x1F) + b.PACK_SIZE_MARGIN)
    chain = [p for p, _ in b.actor_param_chain(members, player)]
    table.add_new(ap_path, _entry(table, members, chain, ap, b.PACK_SIZE_MARGIN))
    for path, src in attention.items():  # the PvP twin's sender and clients: EnemyCommon's room (as add_pvp)
        # (with ATTENTION_SOURCE's files: a sender longer than EnemyCommon's had its entry alone, pack-size-guard)
        table.add_new(path, b.chain_entry(table, client_chains.get(src) or [src], files[path], attention_members))
    footstep = None
    for path, src in own_step.items():  # the puppet's rule (build.footstep_entry): the player's file's room
        footstep = {"param": path, "size": b.footstep_entry(table, members, path, files[path], src)}
        table.add_new(path, footstep["size"])
    navi_path = b.pvp_navi_param(name)[0] if pvp else None
    if navi_path in files:  # row 481 phase 2: the twin's NaviAttentionParam in the room of Skulltula's (build)
        table.add_new(navi_path, b.chain_entry(table, [b.PVP_NAVI_SIZE_FROM], files[navi_path]))
    for path, data in files.items():  # our own params: the room of the game files each was made from
        if (path in (ap_path, info_path, navi_path) or path in attention or path in own_step
                or not path.split("/")[-1].startswith(name + "_")):
            continue
        folder, _, own = path.replace(name + "_", "", 1).rpartition("/")
        game = f"{folder}/{pvp_target_game(own)}" if folder else pvp_target_game(own)  # (row 383's Tgt_ files)
        table.add_new(path, _entry(table, members, b.chain_paths(members, game), data, b.PACK_SIZE_MARGIN))
    log(f"{name}: {len(files)} files, {len(pack)} bytes -> {dst_rel} (sensors, contact collections and "
        f"non-ground bodies on NoHit, the puppet's ground body, life off the save, no damage or death, "
        f"perceived as the puppet" + (f"; the character's model {project}" if file is not None else "")
        + (f"; the installed model {project}" if skin is not None else "")
        + ("; PvP twin: the Tgt sensor and collection, damage rates, LockOn/AutoAim" if pvp else "") + ")")
    return {"actor": name, "from": player, "pack": dst_rel, "pack_bytes": len(pack), "changed": changed,
            **({"footstep": footstep} if footstep else {}), **({"sound_list": sound_list} if sound_list else {})}


# U2 (design-native-copies-uses-0144, read-native-copies-uses-0144 N-U2/N-U3): the copy's gear twins. A sword's hit lives
# on the WEAPON actor, not the Player: every Weapon_Sword_*, Weapon_Hammer and Weapon_DekuStick has its own
# RigidBodySensorParam/WeaponAtk (LayerSensor NoHit in the data: the game sets the live layer at the swing, as the shoot
# node does from the affiliation) with the contact collection AtkContactCollection (AttackAllReceipt, LayerHitMask
# Default: what collects the swing's contacts), and the stick also WeaponChemical (ChemicalObject: lights torches). The
# thrown boomerang is the worn Weapon_Boomerang itself (Item_Boomerang on PlayerAttack, its areas, AttackAllReceipt).
# Shields carry WeaponTgt (Object, HitToCustomReceiver) with ObjectReceipt, a collection the item packs do not hold
# (ResidentCommon does). So a copy wearing the game's item hits and is hit here whatever its own sensors say.
# `<item>_CopyGear` is the item's own pack with every sensor on NoHit (hit masks dropped) and every contact collection
# collecting nothing (LayerHitMask NoHit): the copy's own rules (native_controller_set). Setting only the sensor layer
# would not do (the game sets it live): the collection's mask is what the swing's contacts go through. Bodies
# (RigidBodyEntity: the boomerang's flight and return, the stick's weight) and the controller sensors (which only name
# the collection) stay the item's. Nothing wears a twin until Director::Equip names it for a native copy (U1); the
# manifest's "native_gear" lists the twins made. The launchers (Weapon_Range_*) have no sensor at all: no twin.
GEAR_SUFFIX = "_CopyGear"
GEAR = ("Weapon_Sword_Kokiri", "Weapon_Sword_Master", "Weapon_Sword_Biggoron", "Weapon_Sword_Giant",
        "Weapon_Sword_BrokenGiant", "Weapon_Hammer", "Weapon_DekuStick", "Weapon_Boomerang",
        "Weapon_Shield_Deku", "Weapon_Shield_Hylian", "Weapon_Shield_Mirror")
GEAR_SHARED_PACK = "Pack/ResidentCommon.pack.zs"   # the shared collections an item pack names (ObjectReceipt)
GEAR_LISTS = (("RigidBodySensorNamePathAry", _sensor, "sensors"),
              ("CColSensorNamePathAry", _collection, "collections"))


def gear_name(item):
    """`Weapon_Sword_Kokiri` -> `Weapon_Sword_Kokiri_CopyGear` (the native copy's harmless twin of the item)."""
    return item + GEAR_SUFFIX


def build_gear_twin(members, item, flatten, shared=None):
    """(files {member: bytes}, the ActorParam document, report {"sensors"/"collections": names}) of `<item>_CopyGear`
    from the members of the game's `<item>` pack. `flatten`: build.flatten_actor_param (passed in: build imports this
    module). `shared`: the members of GEAR_SHARED_PACK, where a sensor or collection the item names but its pack lacks
    is read from (its NoHit copy goes in the twin's pack). The twin's ActorParam is the item's (its `$parent` kept)
    with its own PhysicsRef; every other member is the item's, byte for byte."""
    from .build import actor_param_path
    actor = gear_name(item)
    ap_path = actor_param_path(item)
    if ap_path not in members:
        raise NativeCopyError(f"{item}'s ActorParam is not in its pack")
    from .build import BuildError
    try:
        comps = dict(flatten(members, item))
    except BuildError as e:   # (its ActorParam chain is not whole in its pack: left out, never a failed build)
        raise NativeCopyError(f"{item}: {e}") from e
    phys_src = _ref(comps.get("PhysicsRef"))
    if not phys_src or phys_src not in members:
        raise NativeCopyError(f"{item}'s ActorParam has no PhysicsRef in the pack")
    phys = _merged(members, phys_src)
    cs_src = _ref(phys.get("ControllerSetPath"))
    if not cs_src or cs_src not in members:
        raise NativeCopyError(f"{item}'s physics param {phys_src} has no ControllerSet in the pack")
    cs = _merged(members, cs_src)
    if "$parent" in cs:
        raise NativeCopyError(f"{item}'s ControllerSet {cs_src} has a parent outside the pack (the lists it gives "
                              f"cannot be read here)")
    pool = {**(shared or {}), **members}   # (the item's own file wins)
    files = {k: v for k, v in members.items() if k != ap_path}
    report = {}
    for key, make, what in GEAR_LISTS:
        if cs.get(key):
            cs[key], report[what] = _retarget(pool, actor, cs[key], make, files)
    if not any(report.values()):
        raise NativeCopyError(f"{item} has no sensor or contact collection")
    cs_dst = _own_path(cs_src, actor)
    files[cs_dst] = byml.dumps(cs)
    phys["ControllerSetPath"] = _work(cs_dst)
    doc = byml.loads(members[ap_path])
    if not isinstance(doc, dict):
        raise NativeCopyError(f"{item}'s ActorParam is not a dictionary")
    doc.setdefault("Components", {})["PhysicsRef"] = _put(files, phys_src, actor, phys)
    files[actor_param_path(actor)] = byml.dumps(doc)
    return files, doc, report


def add_gear_twins(romfs, out_romfs, dicts, table, ai_rows, gai_rows, new_ai, new_gai, log=print):
    """Writes `Pack/Actor/<item>_CopyGear.pack.zs` for each GEAR item the romfs has, with its ActorInfo row (the
    item's, under the twin's name: same model, heaps and class), its GameActorInfo row (the item's) and size-table
    entries: the pack's bytes; the ActorParam and each own file in the room of the game files it is made from
    (build.chain_entry's rule, as the copies' own files). An item missing, or one build_gear_twin refuses, is left out
    with a log line (a native copy then keeps the game's item: its family stays off, design U2). Returns the
    manifest's "native_gear" list [{"actor", "from", "pack", "pack_bytes", "changed"}]."""
    import os
    from . import build as b
    shared = {}
    shared_src = os.path.join(romfs, *GEAR_SHARED_PACK.split("/"))
    if os.path.isfile(shared_src):
        shared = b.sarc.read(dicts.decompress(b.read(shared_src)))
    out = []
    for item in GEAR:
        name = gear_name(item)
        src = os.path.join(romfs, "Pack", "Actor", f"{item}.pack.zs")
        if not os.path.isfile(src) or item not in ai_rows:
            log(f"{name}: no {item} in this romfs, left out (a native copy keeps the game's item)")
            continue
        members = b.sarc.read(dicts.decompress(b.read(src)))
        try:
            files, _doc, changed = build_gear_twin(members, item, b.flatten_actor_param, shared)
        except NativeCopyError as e:
            log(f"{name}: {e}; left out (a native copy keeps the game's item)")
            continue
        pack = b.sarc.write(files)
        dst_rel = f"Pack/Actor/{name}.pack.zs"
        b.write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, b.PACK_DICT))
        row = dict(ai_rows[item], __RowId=name)
        if "ActorName" in row:
            row["ActorName"] = name
        new_ai.append(row)
        new_gai.append(dict((gai_rows or {}).get(item, {}), __RowId=name))
        table.add_new(b.strip_zs(dst_rel), ((len(pack) + 0x1F) & ~0x1F) + b.PACK_SIZE_MARGIN)
        ap_path = b.actor_param_path(name)
        table.add_new(ap_path, b.chain_entry(table, [b.actor_param_path(item)], files[ap_path], members))
        pool = {**shared, **members}
        for path, data in files.items():   # our own params: the room of the game files each was made from
            if path == ap_path or not path.split("/")[-1].startswith(name + "_"):
                continue
            game = path.replace(name + "_", "", 1)
            table.add_new(path, _entry(table, pool, b.chain_paths(pool, game), data, b.PACK_SIZE_MARGIN))
        log(f"{name}: {len(files)} files, {len(pack)} bytes -> {dst_rel} (the native copy's {item}: sensors on NoHit, "
            f"contact collections collect nothing; worn only when the module names it)")
        out.append({"actor": name, "from": item, "pack": dst_rel, "pack_bytes": len(pack), "changed": changed})
    return out
