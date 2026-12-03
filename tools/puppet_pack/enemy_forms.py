"""Enemy forms (row 342; design: coord reports enemy-forms-342 and forms-design-342 section 3, docs/enemy-forms.md):
a player can play as an enemy kind they killed. The body is the game's own enemy, made from the player's own romfs at
pack time: `CoopForm_<Enemy>` is the enemy's ActorParam (its `$parent` chain merged) and its pack's files, with NO AI
of the enemy's own but its action layer (row 342 P-AI): nothing of the enemy decides, aims or moves by itself; every
move comes from the player's pad through the BSA's own request function (main+0xc08f0) on action slot 0 with no node,
as the game itself asks (main+0xc3290; lichii/hook/coop_enemy_forms_game.h kNoNode/kFormSlot).

- kept: the action roots (BSAParam ActionSlotMainAin / SubAin / SPAin ...) and every module they run, the hit
  reactions (the SchedulerParam's InterruptSeqParam and its interrupt root), the AS, physics, life, hit sensors,
  animations, shapes, effects and sounds: the game's own, unchanged.
- dropped (form_bsa, form_scheduler, dropped_ai_files): the brain root (replaced by the player's own one-node
  `Player.brain.root`, copied verbatim from the player's pack: BrainAinPath is never empty in the game's BSAParams),
  the utility roots (UtilityAinPath, PostSensorUtilityAinPath, NoCalcSkipUtilityAin: empty, as the game ships them),
  every brain verb's action-sequence container (BrainVerbs empty, as the player's own SchedulerParam) and the
  movement-control (pathfinding) sequence (MovementControlSeqParam empty, as 61 of the romfs' 124 SchedulerParams),
  each AI file only those reach; the perception receiver (no target is found by sight) and the attention sender (Link
  never locks on to his own form): components the player's own ActorParam has neither of. Every value cited at
  FORM_EMPTY_BSA_KEYS / FORM_BRAIN_ROOT / FORM_DROP_COMPONENTS (dump romfs, read 2026-12-02).
- the player's affiliation (`AffiliationRef` of the player's ActorParam): enemies take it for a foe and its attacks
  hit enemies, as Link's do.
- no `ActorGameDataSetting` (never in the save: a game-made actor) and no `DropRef` (a form drops nothing).

No AI file is made by us (issue 198: actors with a new AI root made by us were refused by the game): the one-node
brain root is the game's own file. Made with `build.py --enemy-forms`, which the kit passes (forms are on by default;
the hook's LICHII_COOP_ENEMY_FORMS=0 turns them off); a pack made without the flag has no form. One form per KINDS row
(forms-kinds-342), each checked by check_form. Nothing from the game is in this file.
"""
import os

from . import ainb, byml, msbt
from .boss_beaten import murmur3

# The kinds (forms-kinds-342): (the enemy's actor, the form's actor, the moves the hook's driver asks as (the enemy's
# action-root command, the game's action verb number)). The hook's rows are lichii/hook/coop_enemy_forms_kinds.h
# kKinds (the same actors, order and verbs: tests/test_enemy_forms.py). check_form proves at pack time, from the
# player's own romfs, that every move is one the enemy's own AI asks (asked_verbs), that its action root has a command
# for it, and that the AI the form keeps (its action layer) starts no event and writes no GameData; else the kind is
# left out of the pack (never made).
# (Not a kind: the Moblin with club, Enemy_Moblin_Club: none of its AI asks Walk or Run, only Wait 40, Search 73 and
# BasicAttack 112, so it could not be moved with its own asked moves.)
KINDS = (
    ("Enemy_Stalchild", "CoopForm_Stalchild",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112), ("Disappear", 96), ("Appear", 95))),
    ("Enemy_Moblin", "CoopForm_Moblin",
     (("Walk", 1), ("RushAttack", 116), ("DodgeAttack", 118))),
    ("Enemy_Stalfos", "CoopForm_Stalfos",
     (("Run", 4), ("BasicAttack", 112), ("Jump", 13), ("BackStep", 9))),
    ("Enemy_Wolfos", "CoopForm_Wolfos",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112), ("Jump", 13), ("BackFlip", 10))),
    # P4 (forms-kinds-p4): ground movers whose own AI asks a walk and an attack (reports/forms-kinds-342-p4-tools scan).
    ("Enemy_Dinolfos", "CoopForm_Dinolfos",
     (("Walk", 1), ("Run", 4), ("RushAttack", 116), ("Jump", 13), ("BackStep", 9))),
    ("Enemy_IronKnuckle_Black", "CoopForm_IronKnuckle_Black",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112), ("DodgeAttack", 118))),
    ("Enemy_LikeLike", "CoopForm_LikeLike",
     (("Walk", 1), ("BasicAttack", 112))),
    ("Enemy_TorchSlug", "CoopForm_TorchSlug",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112))),
    ("Enemy_ReDead", "CoopForm_ReDead",
     (("Walk", 1), ("BasicAttack", 112))),
    ("Enemy_Gibdo", "CoopForm_Gibdo",
     (("Walk", 1), ("BasicAttack", 112))),
    # P5 (forms-kinds-p5): the next ground movers of the same scan, each with its own kill counter and game name.
    ("Enemy_IronKnuckle_Silver", "CoopForm_IronKnuckle_Silver",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112), ("DodgeAttack", 118))),
    ("Enemy_IronKnuckle_White", "CoopForm_IronKnuckle_White",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112), ("DodgeAttack", 118))),
    ("Enemy_Wolfos_White", "CoopForm_Wolfos_White",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112), ("Jump", 13), ("BackFlip", 10))),
    ("Enemy_Dodongo", "CoopForm_Dodongo",
     (("Walk", 1), ("BasicAttack", 112), ("SpinAttack", 117))),
    ("Enemy_BabyDodongo", "CoopForm_BabyDodongo",
     (("Walk", 1), ("BasicAttack", 112), ("Dive", 93), ("Appear", 95))),
    # P6 (forms-kinds-p6): the scan of every Enemy_* pack (coop_enemy_forms_kinds.h top: the rows and those left out).
    ("Enemy_Freezard", "CoopForm_Freezard",
     (("Run", 4), ("BasicAttack", 112), ("Disappear", 96), ("Appear", 95))),
    ("Enemy_MiddleBoss_Lizalfos", "CoopForm_MiddleBoss_Lizalfos",
     (("Walk", 1), ("Run", 4), ("BasicAttack", 112), ("Jump", 13))),
    ("Enemy_Tektite_Blue", "CoopForm_Tektite_Blue",
     (("Walk", 1), ("Run", 4), ("Jump", 13))),
    ("Enemy_Tektite_Red", "CoopForm_Tektite_Red",
     (("Walk", 1), ("Run", 4), ("Jump", 13))),
    # P7 (forms-kinds-p7): the one kind P5/P6 left out that passes with its own asks and its AI starts no event and
    # writes no GameData (coop_enemy_forms_kinds.h top).
    ("Enemy_MiddleBoss_BigOcto", "CoopForm_MiddleBoss_BigOcto",
     (("Walk", 1), ("SpinAttack", 117), ("Jump", 13))),
)
# (the enemy's actor, the form's actor). The hook (coop_enemy_forms.h kForms) makes these same ones.
FORMS = tuple((enemy, actor) for enemy, actor, _ in KINDS)
MOVES = {actor: moves for _, actor, moves in KINDS}
# Asked of every kind: Wait when the stick is let go (coop_enemy_forms.h verb::kWait, Move's default).
COMMON_MOVES = (("Wait", 40),)
# AI node types a form's kept AI must not hold (forms-kinds-p7, review-a105-6): a node starting an event (the
# mid-bosses' brain roots: BossCommon.StartEvent.module) or writing the save's GameData (the Gerudo Thief's
# InterruptDie: OneShotSetNonStructGameDataBool, its "defeated" record). A form is the player, made by the game
# at his place: it must never start its enemy's fight event or change the save. Matched as parts of the type name.
FORM_REFUSED_NODES = ("StartEvent", "SetNonStructGameData", "SetGameData")
# Moves kept exactly as P1 shipped them (0.13.0, A #105 21:57: row 0 stays as it is): checked against the action root
# only, not by asked_verbs. The Stalchild's Run is asked by none of its AI (dump romfs, 2026-11-29); no game run has
# shown it either way.
P1_KEPT = {"CoopForm_Stalchild": ("Run",)}
# The game's shared AI pack (Pack/AI.Global.Product.<n>.pack.zs): the Stalfos', Wolfos' and every Simple fight AI
# are there, not in the enemy's own pack.
AI_GLOBAL_GLOB = "AI.Global.Product.*.pack.zs"
# Components a form has not (build_form). Besides the save record and the drops: the enemy's perception receiver
# (its brain's sight: PerceptionTargetSearchAndSet picks a target with it) and its attention sender (Link's lock-on
# and auto-aim find it: on his own form, at distance 0, the camera swung to it, forms-design-342 3 case B). Of the
# 447 BSA actors of the dump romfs, 5 run without PerceptionReceiverRef and 7 without AttentionSenderRef (both: the
# player's own Player_Child / Player_Adult / Player_Base, and Animal_Butterfly), so a BSA actor needs neither. The
# form's PerceptionEmitterRef stays (enemies see it, the player's affiliation makes it their foe).
FORM_DROP_COMPONENTS = ("ActorGameDataSetting", "DropRef", "PerceptionReceiverRef", "AttentionSenderRef")
# The form's brain root: the player's own (Player_Child's and Player_Adult's BSAParam BrainAinPath; their packs hold
# the same 581-byte AI/Player.brain.root.ainb: one command `Root`, one node ExecuteGenericSetResultSuccess). It sets
# no brain verb, so the form's BSA stays in the verb it is made in (0: lichii/hook/coop_enemy_forms.h
# SetDrivenBrainVerbNow) and no brain-verb container is ever looked up; copied verbatim into the form's pack (no AI file of ours, issue 198). BrainAinPath is never empty: all
# 162 BSAParams of the dump romfs name a brain root.
FORM_BRAIN_ROOT = "Work/AI/Root/Player.brain.root.ain"
# BSAParam roots a form has none of (empty, as the game ships them; of the 162 BSAParams of the dump romfs):
# UtilityAinPath empty in 5 (Animal_Butterfly's ...), PostSensorUtilityAinPath in 138, NoCalcSkipUtilityAin in 145.
# (ActionSlotSubAin 149, ActionSlotSPAin 103, ActionSlotSP2Ain and SP3Ain all 162 are empty too: action slots, kept
# as the enemy has them.) The game reads each key by name into the BSAParam (main+0x2d1f3b0, one present flag each
# at +0x12d..+0x13e); none is required.
FORM_EMPTY_BSA_KEYS = ("UtilityAinPath", "PostSensorUtilityAinPath", "NoCalcSkipUtilityAin")
# The body's own reactions the hook lets the game run on a form (lichii/hook/coop_enemy_forms_game.h kInterruptVerbs,
# the same numbers): every action verb whose game name starts with `Interrupt`, by the game's enum number (its 282
# ActionVerb names in decompressed main, file offset 0x3eea566 after "None"). The kept interrupt root asks them from
# the damage and guard tables; check_form proves each Interrupt* command of a form's action roots is one of them.
INTERRUPT_VERBS = {
    "InterruptRestraintRideOnPlayer": 44,
    "InterruptRestraintRideOnEnemy": 45,
    "InterruptSpecialAction01": 47,
    "InterruptTerror": 53,
    "InterruptGuardBeam": 63,
    "InterruptCrouchGuard": 81,
    "InterruptCollisionAvoidance": 123,
    "InterruptRestraintRideOnSword": 127,
    "InterruptSmallHit": 134,
    "InterruptMediumHit": 135,
    "InterruptHugeHit": 136,
    "InterruptSmash": 137,
    "InterruptStealthHit": 138,
    "InterruptWeakPointHit": 139,
    "InterruptCriticalHit": 140,
    "InterruptDie": 141,
    "InterruptGuard": 142,
    "InterruptGuardAndRiposte": 143,
    "InterruptGuardBreak": 144,
    "InterruptGuardJustRepelled": 145,
    "InterruptRepelled": 146,
    "InterruptCombust": 147,
    "InterruptFrozen": 148,
    "InterruptParalyze": 149,
    "InterruptGust": 150,
    "InterruptWet": 151,
    "InterruptLightChemical": 152,
    "InterruptFall": 153,
    "InterruptBigFall": 154,
    "InterruptFallDamage": 155,
    "InterruptAbyssFall": 156,
    "InterruptDrown": 157,
    "InterruptStruggle": 158,
    "InterruptWaitForEventStart": 159,
    "InterruptEaten": 160,
    "InterruptThrown": 162,
    "InterruptThrownToOnGround": 163,
    "InterruptDown": 165,
    "InterruptFrozenBreak": 166,
    "InterruptFallFromRidable": 194,
    "InterruptBrokenArmor": 195,
    "InterruptNayruLoveGuardBreak": 198,
    "InterruptSlip": 204,
    "InterruptCrashedByObject": 219,
    "InterruptShock": 222,
    "InterruptDownDamage": 224,
    "InterruptFed": 226,
    "InterruptWaitForJoinEvent": 236,
    "InterruptSleepParalysis": 239,
    "InterruptBoomerang": 240,
    "InterruptHookshot": 241,
    "InterruptHammer": 242,
    "InterruptNayruLoveGuard": 248,
    "InterruptLightArrow": 251,
    "InterruptAttackCollide": 254,
    "InterruptGuardFaile": 256,
    "InterruptAbsorbShoot": 259,
    "InterruptSpecialAction02": 263,
    "InterruptSpecialAction03": 264,
    "InterruptOcarinaNotice": 265,
    "InterruptSongOfTheStormNoticeInside": 266,
    "InterruptSongOfTheStormNoticeOutside": 267,
    "InterruptSpecialAction04": 268,
    "InterruptSpecialAction05": 269,
    "InterruptSpecialAction06": 274,
    "InterruptSpecialAction07": 275,
    "InterruptSpecialAction08": 276,
    "InterruptSpecialAction09": 277,
    "InterruptSpecialAction10": 278,
    "InterruptStrongGust": 279,
    "InterruptWeakGust": 280,
    "InterruptStagger": 281,
}
# BSAParam keys whose roots are the action layer (kept): the action slots.
ACTION_SLOT_PREFIX = "ActionSlot"
# The battle presentation every form gets (row 342 review-a105-6 13): the game's own no-BGM, no-battle-group one
# (BattlePresentationParam EnemyNoBattleBgm: 4 start conditions, no BgmName, no BattleGroupNameHash; the plain
# Moblin's own, and the parent of EnemyCommon). A form must never keep its enemy's: the mid-boss ones
# (Enemy_IronKnuckle_Pair, Enemy_MiddleBoss_Lizalfos: $parent EnemyMiddleBoss, IsEnabledBattleGroup True, a
# BattleGroupNameHash; EnemyMiddleBoss itself: BGM_MiddleBoss) play the mid-boss music and join the real mid-boss
# fight's battle group; EnemyCommon plays BGM_EnemyBattle. Every enemy pack of the dump romfs holds this member
# (coord reports/forms-kinds-342-p6-tools/p6presentation.py); a pack without it is left out (FormError).
FORM_BATTLE_PRESENTATION = ("Component/BattlePresentationParam/EnemyNoBattleBgm"
                            ".game__component__BattlePresentationParam.bgyml")

BSA_PARAM_DIR = "Component/BSAParam/"
BSA_PARAM_SUFFIX = ".game__component__BSAParam.bgyml"
SCHEDULER_DIR = "BSA/SchedulerParam/"
SCHEDULER_SUFFIX = ".game__bsa__SchedulerParam.bgyml"


class FormError(ValueError):
    pass


def _work(member):
    """A pack member path as a `Work/...gyml` reference (as the game's BSAParam names its scheduler)."""
    return "Work/" + (member[:-6] + ".gyml" if member.endswith(".bgyml") else member)


def _num(v):
    return v.v if isinstance(v, byml._Num) else v


def form_scheduler(scheduler):
    """The form's SchedulerParam (row 342 P-AI): the enemy's, with no brain verb (BrainVerbs empty: no action-sequence
    container, so none of the enemy's fight, wander or event AI runs; the player's own SchedulerParam has none either)
    and no movement-control sequence (MovementControlSeqParam empty: its root, e.g.
    EnemyBasePathFindingUser.movectrlseq, turns and walks the enemy to its target; 61 of the dump romfs' 124
    SchedulerParams ship it empty, among them the Moblin's, Like Like's and Freezard's). Its InterruptSeqParam (the hit
    reactions: damage, guard, die) is the enemy's own. A custom scheduler (an AI root that schedules, as the player's)
    is refused: it is AI."""
    if not isinstance(scheduler, dict) or not isinstance(scheduler.get("BrainVerbs"), list):
        raise FormError("the enemy's SchedulerParam has no BrainVerbs list")
    if scheduler.get("UseCustomScheduler") or scheduler.get("CustomSchedulerAin"):
        raise FormError("the enemy's SchedulerParam uses a custom scheduler (an AI root)")
    out = dict(scheduler)
    out["BrainVerbs"] = []
    if "MovementControlSeqParam" in out:
        out["MovementControlSeqParam"] = ""
    return out


def form_bsa(bsa):
    """The form's BSAParam (row 342 P-AI): the enemy's, its brain root the player's (FORM_BRAIN_ROOT) and its utility
    roots (FORM_EMPTY_BSA_KEYS) empty. The action slots and every other key stay the enemy's."""
    out = dict(bsa)
    out["BrainAinPath"] = FORM_BRAIN_ROOT
    for key in FORM_EMPTY_BSA_KEYS:
        if key in out:
            out[key] = ""
    return out


def param_sources(members, source, name, flatten, ref_to_member):
    """{the form's own param member: the enemy's member it is made from}: its BSAParam and SchedulerParam (build_form
    writes them under the form's name). build.py sizes each from its source's size-table entry (build.chain_entry):
    the game parses a param in a heap of its entry, and its entries run ~5.3 KB (BSAParam) and 5.7-7.7 KB
    (SchedulerParam) over the file (every Enemy_* pack of the dump romfs). Sized as the file and 4 KB, every form
    create was dropped by the game (row 342, rc3 and rc17d: 'CoopForm_<X>: request dropped' right after its pack
    loaded; the issue 111 lesson)."""
    comps = dict(flatten(members, source))
    bsa_member = ref_to_member(comps.get("BSARef"))
    if not bsa_member or bsa_member not in members:
        raise FormError(f"{source} has no BSAParam in its pack")
    sched_member = ref_to_member(byml.loads(members[bsa_member]).get("SchedulerParamPath"))
    if not sched_member or sched_member not in members:
        raise FormError(f"{source}'s BSAParam names no SchedulerParam in its pack")
    return {f"{BSA_PARAM_DIR}{name}{BSA_PARAM_SUFFIX}": bsa_member,
            f"{SCHEDULER_DIR}{name}{SCHEDULER_SUFFIX}": sched_member}


def build_form(members, source, name, player_members, player_components, flatten, collect, ref_to_member,
               actor_param_path, ai_global=None):
    """{member path: bytes} of form `name` made from enemy `source` (its pack `members`). The enemy's pack files are
    kept (its action roots and modules are named as `Work/AI/Root/*.ain` and loaded from the actor's own pack), less
    its own ActorParam, every AI file only its dropped roots run (dropped_ai_files) and its action-sequence
    containers; the form's ActorParam (flat, no `$parent`), BSAParam (form_bsa) and SchedulerParam (form_scheduler)
    are its own, and its brain root is the player's (FORM_BRAIN_ROOT, from `player_members`, verbatim).
    `player_members` and `player_components` are the player's pack and merged ActorParam (for its affiliation and
    brain root); `ai_global` the game's AI.Global pack (modules followed through it). The other arguments are
    build.py's readers (passed in: build.py imports this file)."""
    ai_global = ai_global or {}
    comps = dict(flatten(members, source))
    for k in FORM_DROP_COMPONENTS:
        comps.pop(k, None)
    if FORM_BATTLE_PRESENTATION not in members:
        raise FormError(f"{source}'s pack has no {FORM_BATTLE_PRESENTATION} (the no-battle presentation)")
    comps["BattlePresentationRef"] = "?" + FORM_BATTLE_PRESENTATION
    aff = player_components.get("AffiliationRef")
    if not aff:
        raise FormError("the player's ActorParam has no AffiliationRef")
    comps["AffiliationRef"] = aff
    brain_member = _ai_member(FORM_BRAIN_ROOT)
    brain = player_members.get(brain_member)
    if not brain:
        raise FormError(f"the player's pack has no {brain_member}")
    check_form_brain(brain)

    bsa_member = ref_to_member(comps.get("BSARef"))
    if not bsa_member or bsa_member not in members:
        raise FormError(f"{source} has no BSAParam in its pack")
    bsa = dict(byml.loads(members[bsa_member]))
    sched_member = ref_to_member(bsa.get("SchedulerParamPath"))
    if not sched_member or sched_member not in members:
        raise FormError(f"{source}'s BSAParam names no SchedulerParam in its pack")
    enemy_sched = byml.loads(members[sched_member])
    sched = form_scheduler(enemy_sched)

    dropped = set(dropped_ai_files(members, ai_global, bsa, enemy_sched, ref_to_member))
    files = {k: v for k, v in members.items()
             if k != actor_param_path(source) and k not in dropped and not _is_container(k)}
    aff_member = ref_to_member(aff)
    if aff_member in player_members:
        for k, v in collect(player_members, {"r": aff}).items():
            files.setdefault(k, v)
    files[brain_member] = brain
    own_sched = f"{SCHEDULER_DIR}{name}{SCHEDULER_SUFFIX}"
    own_bsa = f"{BSA_PARAM_DIR}{name}{BSA_PARAM_SUFFIX}"
    bsa = form_bsa(bsa)
    bsa["SchedulerParamPath"] = _work(own_sched)
    files[own_sched] = byml.dumps(sched)
    files[own_bsa] = byml.dumps(bsa)
    comps["BSARef"] = "?" + own_bsa
    files[actor_param_path(name)] = byml.dumps({"Components": comps})
    return files


def check_form_brain(data):
    """Raise FormError unless `data` (the player's brain root, FORM_BRAIN_ROOT) is a root that sets and selects no brain
    verb: no node type naming a BrainVerb (OneShotBSABrainVerbSetter, SelectorBSABrainVerbUpdater ...). So the form's
    brain verb stays 0 and the form copies' caller never sets one (coop_enemy_forms.h SetDrivenBrainVerbNow needs a
    verb its own brain chose first)."""
    try:
        types = ainb.node_names(data)
    except ainb.AinbError as e:
        raise FormError(f"the player's brain root: {e}") from None
    if not types:
        raise FormError("the player's brain root has no node")
    verbs = sorted({t for t in types if "BrainVerb" in t})
    if verbs:
        raise FormError(f"the player's brain root sets or selects a brain verb ({', '.join(verbs)})")


def _ai_member(ain_path):
    """`Work/AI/Root/[Enemy/]X.ain` (an AI root as the game's params name it) as its file: `AI/X.ainb`."""
    if not isinstance(ain_path, str) or not ain_path.endswith(".ain"):
        return None
    return "AI/" + ain_path.rsplit("/", 1)[-1] + "b"


def _ai_file(members, ai_global, ain_path):
    member = _ai_member(ain_path)
    if member is None:
        return None
    return members.get(member) if member in members else ai_global.get(member)


ASKED_ROOT_KEYS = ("ActionSlotMainAin", "BrainAinPath", "UtilityAinPath")


def _from(members, ai_global, f):
    return members.get(f) if f in members else ai_global.get(f)


def _asked_files(members, ai_global, bsa):
    """{member: bytes} of the AI files asked_verbs reads (as P2-P6): the pack's own .ainb, the BSAParam roots
    ASKED_ROOT_KEYS and every action-sequence container's AinPath, from its pack or else AI.Global."""
    names = {k for k in members if k.endswith(".ainb")}
    for key in ASKED_ROOT_KEYS:
        if _ai_member(bsa.get(key)):
            names.add(_ai_member(bsa.get(key)))
    for _, seq in _container_seqs(members):
        if _ai_member(seq.get("AinPath")):
            names.add(_ai_member(seq.get("AinPath")))
    return {f: data for f in names if (data := _from(members, ai_global, f))}


def _module_member(node_type):
    """`BossCommon.StartEvent.module` (a node that runs a module) as its file: `AI/BossCommon.StartEvent.module.ainb`;
    else None."""
    return "AI/" + node_type + ".ainb" if node_type.endswith(".module") else None


def _is_container(member):
    return "ActionSeqContainer/" in member and member.endswith(".bgyml")


def _param_root(members, ref_to_member, ref, key):
    """The AI root (`Work/AI/Root/...ain`) named by `key` of the param `ref` names (a SchedulerParam's
    InterruptSeqParam -> InterruptSeqAinPath, MovementControlSeqParam -> MoveControlSeqAinPath), when the param is in
    the pack; else None."""
    member = ref_to_member(ref) if isinstance(ref, str) and ref else None
    if not member or member not in members:
        return None
    try:
        return byml.loads(members[member]).get(key)
    except byml.BymlError:
        return None


def ai_roots(members, bsa, sched, ref_to_member):
    """(kept, dropped): the AI files (`AI/X.ainb`) of the enemy's roots a form keeps (its action layer: every
    BSAParam action slot, ACTION_SLOT_PREFIX, and the hit reactions' interrupt root, InterruptSeqParam's
    InterruptSeqAinPath) and those it drops (every other BSAParam root: brain, utility, post-sensor, no-calc-skip ...;
    every action-sequence container's AinPath; the movement-control root; a custom scheduler root)."""
    kept, dropped = set(), set()
    for key, value in bsa.items():
        if isinstance(key, str) and (key.endswith("Ain") or key.endswith("AinPath")) and _ai_member(value):
            (kept if key.startswith(ACTION_SLOT_PREFIX) else dropped).add(_ai_member(value))
    sched = sched if isinstance(sched, dict) else {}
    interrupt = _ai_member(_param_root(members, ref_to_member, sched.get("InterruptSeqParam"), "InterruptSeqAinPath"))
    if interrupt:
        kept.add(interrupt)
    for f in (_ai_member(_param_root(members, ref_to_member, sched.get("MovementControlSeqParam"),
                                     "MoveControlSeqAinPath")),
              _ai_member(sched.get("CustomSchedulerAin"))):
        if f:
            dropped.add(f)
    for _, seq in _container_seqs(members):
        if _ai_member(seq.get("AinPath")):
            dropped.add(_ai_member(seq.get("AinPath")))
    return kept, dropped - kept


def _reach(members, ai_global, roots):
    """{member: bytes} of `roots` and, followed recursively, every module their nodes run (a node type `<X>.module`),
    each from the pack or else AI.Global; a file in neither is left out."""
    todo, out = set(roots), {}
    while todo:
        f = todo.pop()
        if f in out:
            continue
        data = _from(members, ai_global, f)
        if not data:
            continue
        out[f] = data
        try:
            types = ainb.node_names(data)
        except ainb.AinbError:
            continue
        todo.update(m for m in map(_module_member, types) if m and m not in out)
    return out


def dropped_ai_files(members, ai_global, bsa, sched, ref_to_member):
    """The pack's AI files a form leaves out, sorted: those its dropped roots (ai_roots) run and its kept roots do
    not. A file neither reaches stays (nothing here proves it is the enemy's AI)."""
    kept, dropped = ai_roots(members, bsa, sched, ref_to_member)
    keep = _reach(members, ai_global, kept)
    return sorted(f for f in _reach(members, ai_global, dropped) if f in members and f not in keep)


def kept_ai_files(members, ai_global, bsa, sched, ref_to_member):
    """{member: bytes} of every AI file a form made from these `members` keeps and can run: its kept roots (ai_roots)
    and the pack's other AI files less dropped_ai_files, with every module they run, followed recursively, each from
    its pack or else AI.Global (`ai_global`); a file in neither is left out. (The form's brain root, the player's, is
    checked by check_form_brain.)"""
    kept, _ = ai_roots(members, bsa, sched, ref_to_member)
    dropped = set(dropped_ai_files(members, ai_global, bsa, sched, ref_to_member))
    return _reach(members, ai_global, kept | {k for k in members if k.endswith(".ainb") and k not in dropped})


def _container_seqs(members):
    """(member, ActionSeq dict) of every action-sequence container in the pack."""
    for k, data in members.items():
        if "ActionSeqContainer/" not in k or not k.endswith(".bgyml"):
            continue
        try:
            seqs = byml.loads(data).get("ActionSeqs") or []
        except byml.BymlError:
            continue
        for seq in seqs:
            if isinstance(seq, dict):
                yield k, seq


def asked_verbs(members, ai_global, bsa, ref_to_member, names):
    """The action verbs the enemy's own AI asks: every `ActionVerb` parameter of its AI files (_asked_files: the
    pack's, and those its BSAParam roots ASKED_ROOT_KEYS and action-sequence containers name, from its pack or
    AI.Global: the ask nodes' ExecuteBSAInvokeActionVerbWithArgs and the AI's verb checks), and each container
    ActionSeq's own ActionVerb / ApproachMoveActionVerb (murmur3 of the verb's name: an ActionSeq_Simple asks it),
    matched by `names` ({name: number}). (The same files as P2-P6: not kept_ai_files' wider set, so a verb only a
    shared module asks does not count.)"""
    by_hash = {murmur3(n): v for n, v in names.items()}
    out = set()
    for _, seq in _container_seqs(members):
        for key in ("ActionVerb", "ApproachMoveActionVerb"):
            v = by_hash.get(_num(seq.get(key)))
            if v is not None:
                out.add(v)
    for data in _asked_files(members, ai_global, bsa).values():
        try:
            out.update(ainb.int_params(data, "ActionVerb"))
        except ainb.AinbError:
            pass
    return out


def refused_nodes(members, ai_global, bsa, sched, ref_to_member):
    """[(AI file, node type)] of the form's kept AI files whose node type holds a FORM_REFUSED_NODES part, sorted."""
    out = set()
    for f, data in kept_ai_files(members, ai_global, bsa, sched, ref_to_member).items():
        try:
            types = ainb.node_names(data)
        except ainb.AinbError:
            continue
        out.update((f, t) for t in types if any(part in t for part in FORM_REFUSED_NODES))
    return sorted(out)


def check_form(members, source, name, ai_global, flatten, ref_to_member):
    """Raise FormError unless form `name` (made from enemy `source`, its pack `members`) can be driven with no AI of its
    own: its SchedulerParam is one form_scheduler takes (no custom scheduler), its action root (BSAParam
    ActionSlotMainAin) has a command for each of the kind's MOVES (else the game has no such move to play), each asked
    by the enemy's own AI (asked_verbs: the game itself asks it; read from the enemy's AI though the form keeps none
    of it), and none of the AI files the form keeps (kept_ai_files: the action layer) holds a FORM_REFUSED_NODES node
    (an event start or a GameData write). `ai_global` is the game's AI.Global pack ({member: bytes}, empty when the
    romfs has none). Returns how many AI files the form keeps."""
    moves = MOVES.get(name)
    if moves is None:
        raise FormError(f"{name} is not a kind")
    comps = dict(flatten(members, source))
    bsa_member = ref_to_member(comps.get("BSARef"))
    if not bsa_member or bsa_member not in members:
        raise FormError(f"{source} has no BSAParam in its pack")
    bsa = byml.loads(members[bsa_member])
    sched_member = ref_to_member(bsa.get("SchedulerParamPath"))
    if not sched_member or sched_member not in members:
        raise FormError(f"{source}'s BSAParam names no SchedulerParam in its pack")
    sched = byml.loads(members[sched_member])
    form_scheduler(sched)
    root = _ai_file(members, ai_global, bsa.get("ActionSlotMainAin"))
    if not root:
        raise FormError(f"{source}'s action root is in neither its pack nor AI.Global")
    try:
        commands = set(ainb.command_names(root))
    except ainb.AinbError as e:
        raise FormError(f"{source}'s action root: {e}") from None
    reactions = set()
    for key, value in bsa.items():
        data = _ai_file(members, ai_global, value) if str(key).startswith(ACTION_SLOT_PREFIX) else None
        if data:
            try:
                reactions.update(c.split(":")[0] for c in ainb.command_names(data) if c.startswith("Interrupt"))
            except ainb.AinbError:
                pass
    unknown = sorted(reactions - set(INTERRUPT_VERBS))
    if unknown:  # (a reaction the hook would refuse: not in its kInterruptVerbs)
        raise FormError(f"{source}'s action roots play a reaction the hook does not know: {', '.join(unknown)}")
    every = tuple(moves) + COMMON_MOVES
    missing = [c for c, _ in every if c not in commands]
    if missing:
        raise FormError(f"{source}'s action root has no {', '.join(missing)} command")
    asked = asked_verbs(members, ai_global, bsa, ref_to_member, dict(every))
    unasked = [c for c, v in every if v not in asked and c not in P1_KEPT.get(name, ())]
    if unasked:
        raise FormError(f"no AI of {source} asks {', '.join(unasked)}")
    refused = refused_nodes(members, ai_global, bsa, sched, ref_to_member)
    if refused:
        raise FormError(f"{source}'s kept AI starts an event or writes GameData: "
                        + ", ".join(f"{f} {t}" for f, t in refused))
    return len(kept_ai_files(members, ai_global, bsa, sched, ref_to_member))


def read_ai_global(pack_dir, read_pack):
    """The game's AI.Global pack ({member: bytes}) from `pack_dir` (romfs/Pack); `read_pack(path)` -> {member: bytes}.
    None there: empty (the kinds whose fight AI is only there are then left out)."""
    try:
        names = sorted((_product(n), n) for n in os.listdir(pack_dir) if _product(n) is not None)
    except OSError:
        return {}
    return read_pack(os.path.join(pack_dir, names[-1][1])) if names else {}


def _product(n):
    """The number of an `AI.Global.Product.<n>.pack.zs` name (newest = highest, by number), else None."""
    head, tail = AI_GLOBAL_GLOB.split("*")
    mid = n[len(head):len(n) - len(tail)] if n.startswith(head) and n.endswith(tail) else ""
    return int(mid) if mid.isdigit() else None


def form_row(source_row, name, overrides):
    """The form's ActorInfo row: the enemy's (model, heaps, its ELink and SLink users so its effects and sounds
    play), calculated wherever it is (`overrides`: build.INFO_OVERRIDES, as the puppet)."""
    row = dict(source_row)
    row.update(overrides)
    row["__RowId"] = name
    return row


# Row 342 P3 (forms-sync-342): the other games' copy of a player's form. Every other game makes `CoopFormCopy_<X>`
# where that player's form is and asks it the moves the form's game asked (lichii/hook/coop_form_copies.h), so the
# others see the real enemy with its own animations. It must not fight on their game: the form's game already
# landed every hit (on its own enemies natively, on another game's as DAMAGE to their owner), and hits on the form
# are its own game's (P1: Link's hearts). So the copy is the form without `SensorHitRef`: the SensorHit component
# holds both the hits an actor gives and the hits it takes (SensorHitParam: AtHitInfoBufferSize and
# TgHitInfoBufferSize, docs/native-puppets.md "Being hit, guarding"); the puppets have none either. Its body,
# model, animations, AI, effects and sounds are the form's.
COPY_VARIANT = True
COPY_DROP_COMPONENTS = ("SensorHitRef",)


def copy_name(form_name):
    """CoopForm_<X> -> CoopFormCopy_<X> (the hook's CoopFormCopies::CopyActorFor makes the same name)."""
    prefix = "CoopForm_"
    if not form_name.startswith(prefix):
        raise FormError(f"{form_name} is not a form actor name")
    return "CoopFormCopy_" + form_name[len(prefix):]


#
# design-342-forms F0 probe (reports/design-342-forms-appendix.md A, items 1 and 8): PROBE KIT ONLY. Off unless the pack
# is built with COOP_FORMS_PROBE=1 in its environment; the normal kit never has it. Then PROBE_FORM gets:
# - a seat of its own (RidableRef) on its root bone, one seat per candidate type in appendix A item 1's order; the hook's
#   probe (LICHII_COOP_FORM_PROBE=<seat>) rides one of them. Root: bone 0 of romfs Model/Enemy_Stalchild.Enemy_Stalchild
#   .bfres (read with bfres.Bfres 2026-12-03: 'Root', 96 bones). The types: Morpha's tentacle group 4045965626 and the
#   Like Like 1659278454 as the carry probe's pack (build.py CARRY_SEAT_TYPES, carry-seat-p0), the horse 2067386005
#   (Animal_Horse.RidableParam, design-342-forms section 2). IsCheckSafeGetOff / IsWarpWhenNoSafe: both enemies' keys.
# - its PvP twin `<copy>_Pvp` (make_pvp_twin): the plain copy's files with the ENEMY's own AffiliationRef and SensorHitRef.
PROBE_ENV = "COOP_FORMS_PROBE"
PROBE_FORM = "CoopForm_Stalchild"
PROBE_SEAT_BONE = "Root"
PROBE_SEAT_TYPES = (4045965626, 2067386005, 1659278454)  # seat 0 Morpha group, 1 horse, 2 Like Like
PVP_SUFFIX = "_Pvp"
PVP_TWIN_KEYS = ("AffiliationRef", "SensorHitRef")


def probe_on(environ=None):
    """The F0 probe pack (COOP_FORMS_PROBE=1): only then probe_seat / make_pvp_twin are used."""
    environ = os.environ if environ is None else environ
    return environ.get(PROBE_ENV) == "1"


def probe_seat_param():
    return {
        "IsCheckSafeGetOff": True,
        "IsWarpWhenNoSafe": True,
        "Seats": [{"RidableType": byml.UInt(t), "SaddleBoneName": PROBE_SEAT_BONE,
                   "SaddleOffset": {"X": 0.0, "Y": 0.0, "Z": 0.0}} for t in PROBE_SEAT_TYPES],
    }


def probe_seat(files, form_name, actor_param_path):
    """Adds the probe seat (probe_seat_param) to form `form_name`'s ActorParam in `files` (in place). Returns the
    RidableParam member path."""
    ap = actor_param_path(form_name)
    if ap not in files:
        raise FormError(f"{form_name} has no ActorParam")
    doc = byml.loads(files[ap])
    comps = dict(doc.get("Components") or {})
    path = f"Component/RidableParam/{form_name}.game__component__RidableParam.bgyml"
    files[path] = byml.dumps(probe_seat_param())
    comps["RidableRef"] = "?" + path
    files[ap] = byml.dumps({"Components": comps})
    return path


def make_pvp_twin(copy_files, copy, enemy_components, actor_param_path):
    """(name, {member: bytes}) of `<copy>_Pvp`: the plain copy's files (make_copy_variant's answer) under the twin's
    name, its ActorParam with the enemy's own PVP_TWIN_KEYS (`enemy_components`: the enemy's flat ActorParam)."""
    name = copy + PVP_SUFFIX
    ap = actor_param_path(copy)
    if ap not in copy_files:
        raise FormError(f"{copy} has no ActorParam")
    comps = dict(byml.loads(copy_files[ap]).get("Components") or {})
    for k in PVP_TWIN_KEYS:
        if not enemy_components.get(k):
            raise FormError(f"the enemy's ActorParam has no {k}")
        comps[k] = enemy_components[k]
    out = {k: v for k, v in copy_files.items() if k != ap}
    out[actor_param_path(name)] = byml.dumps({"Components": comps})
    return name, out


def make_copy_variant(files, form_name, actor_param_path):
    """{member path: bytes} of the copy of form `form_name` from the form's own pack `files` (build_form's
    answer): the same files, its ActorParam under the copy's name, without COPY_DROP_COMPONENTS."""
    name = copy_name(form_name)
    form_ap = actor_param_path(form_name)
    if form_ap not in files:
        raise FormError(f"{form_name} has no ActorParam")
    doc = byml.loads(files[form_ap])
    comps = dict(doc.get("Components") or {})
    for k in COPY_DROP_COMPONENTS:
        comps.pop(k, None)
    out = {k: v for k, v in files.items() if k != form_ap}
    out[actor_param_path(name)] = byml.dumps({"Components": comps})
    return name, out


# The strip's names (A #105 01:35): each form's enemy as the game itself names it, in every language the romfs has.
# Each Mals archive (romfs/Mals/<code>.Product.<n>.sarc.zs: USen, JPja, EUfr ...) holds ActorMsg/Enemy.msbt, whose
# label <enemy>_Name is the enemy's name as the game shows it ("Enemy_IronKnuckle_Black_Name": "Iron Knuckle" in
# USen). Its grammar tags (gender, article) are left out: only the text. Written to NAMES_FILE beside
# coop_puppet.json, one "<form actor>\t<Mals code>\t<name>" line each (UTF-8); the hook's coop_enemy_forms_ui.h
# ParseFormNames reads it and shows the game's language (its font set has those letters).
NAMES_FILE = "coop_form_names.txt"
NAMES_MSBT = "ActorMsg/Enemy.msbt"
MALS_SUFFIX = ".sarc.zs"


def mals_archives(mals_dir):
    """{Mals code: archive path} of romfs/Mals: the highest Product number per code ("USen.Product.110.sarc.zs")."""
    best = {}
    try:
        names = os.listdir(mals_dir)
    except OSError:
        return {}
    for n in names:
        parts = n.split(".")
        if not n.endswith(MALS_SUFFIX) or len(parts) != 5 or parts[1] != "Product" or not parts[2].isdigit():
            continue
        code, num = parts[0], int(parts[2])
        if code not in best or num > best[code][0]:
            best[code] = (num, os.path.join(mals_dir, n))
    return {code: path for code, (_, path) in sorted(best.items())}


def game_names(msbts, sources):
    """{enemy: {Mals code: name}} for each of `sources` (enemy actors) from `msbts` ({Mals code: Msbt of
    NAMES_MSBT}). A language without the label, or whose text is empty, is left out for that enemy."""
    out = {}
    for source in sources:
        label = source + "_Name"
        row = {}
        for code, m in sorted(msbts.items()):
            try:
                items = m.text(label)
            except KeyError:
                continue
            text = "".join(i for i in items if isinstance(i, str)).strip()
            text = " ".join(text.replace("\t", " ").split())
            if text:
                row[code] = text
        if row:
            out[source] = row
    return out


def names_text(forms, names):
    """NAMES_FILE's text: one line per (form actor, Mals code), the forms in `forms`' order ((enemy, actor) pairs)."""
    lines = []
    for source, actor in forms:
        for code, text in sorted(names.get(source, {}).items()):
            lines.append(f"{actor}\t{code}\t{text}")
    return "".join(line + "\n" for line in lines)
