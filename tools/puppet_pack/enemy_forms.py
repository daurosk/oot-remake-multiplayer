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
import copy
import os
import struct

from . import ainb, byml, msbt
from .boss_beaten import murmur3

# The kinds (forms-kinds-342): (the enemy's actor, the form's actor, the moves the hook's driver asks as (the enemy's
# action-root command BY ITS FULL NAME, `Verb` or `Verb:Variation`, the game's action verb number, root_only)). The
# hook's rows are lichii/hook/coop_enemy_forms_kinds.h kKinds (the same actors, order, verbs and variations:
# tests/test_enemy_forms.py). check_form proves at pack time, from the player's own romfs, that its action root has
# each command by that full name, that each verb is one the enemy's own AI asks (asked_verbs: the plain verb number,
# also for a variation) unless the row marks it root_only, and that the AI the form keeps (its action layer) starts no
# event and writes no GameData; else the kind is left out of the pack (never made).
# design-form-actions-all phase 1 (coord reports/design-form-actions-all-appendix.md T1, one row each): every button's
# move. root_only (design N3): in the action root, asked by none of the kind's AI (its "asked:" list in coord
# reports/design-form-actions-all-tools/actscan.txt); the game's request function does not look at who asks (design
# F2), so a bare ask starts it.
# (The Moblin with club, Enemy_Moblin_Club: none of its AI asks Walk or Run, only Wait 40, Search 73 and BasicAttack
# 112; since design-form-kinds-families-0143 phase 4 it is a turret, its stick its root-only Turn: below.)
_R = True  # root_only
KINDS = (
    # design-form-move P1 (3): the Stalchild has no Run (R1), the Torch Slug no Walk (R2), the Tektites no Walk (C3):
    # the hook's rows no longer ask them. This list is check_form's only (no pack byte depends on it).
    ("Enemy_Stalchild", "CoopForm_Stalchild",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Disappear", 96, False), ("Appear", 95, False))),
    ("Enemy_Moblin", "CoopForm_Moblin",
     (("Walk", 1, False), ("RushAttack", 116, False), ("DodgeAttack", 118, False), ("LookAround", 72, False))),
    ("Enemy_Stalfos", "CoopForm_Stalfos",
     (("Run", 4, False), ("BasicAttack", 112, False), ("ConsecutiveAttack", 180, _R), ("JumpAttack:Chance", 114, _R),
      ("Jump", 13, False), ("BackStep", 9, False), ("SideStep:Left", 8, False), ("SideStep:Right", 8, False),
      ("Provoke", 80, False), ("Uproar:Appear", 78, False))),
    ("Enemy_Wolfos", "CoopForm_Wolfos",
     (("Walk", 1, False), ("Run", 4, False), ("BasicAttack", 112, False), ("Jump:ToBehind", 13, False),
      ("Jump", 13, False), ("BackStep", 9, False), ("BackFlip", 10, False), ("StepJump", 31, False),
      ("Provoke", 80, False), ("Search", 73, _R))),
    # P4 (forms-kinds-p4): ground movers whose own AI asks a walk and an attack (reports/forms-kinds-342-p4-tools scan).
    ("Enemy_Dinolfos", "CoopForm_Dinolfos",
     (("Walk", 1, False), ("Run", 4, False), ("BasicAttack", 112, _R), ("BasicAttack:Fast", 112, _R),
      ("RushAttack", 116, False), ("Jump", 13, False), ("BackStep", 9, False), ("SideStep:Left", 8, False),
      ("SideStep:Right", 8, False), ("StepJump", 31, _R), ("Uproar", 78, False), ("LookAround", 72, False),
      ("Cower", 89, _R))),
    ("Enemy_IronKnuckle_Black", "CoopForm_IronKnuckle_Black",
     (("Walk", 1, False), ("Run", 4, False), ("BasicAttack", 112, False), ("LargeAttack", 113, _R),
      ("DodgeAttack", 118, False), ("Sit", 189, False), ("StandUp", 85, False))),
    ("Enemy_LikeLike", "CoopForm_LikeLike",
     (("Walk", 1, False), ("BasicAttack", 112, False))),
    ("Enemy_TorchSlug", "CoopForm_TorchSlug",
     (("Run", 4, False), ("BasicAttack", 112, False), ("Summon", 102, False), ("Discover", 51, False),
      ("Appear", 95, False))),
    ("Enemy_ReDead", "CoopForm_ReDead",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Walk:Paralysis", 1, False), ("Crouch", 12, False),
      ("Sit", 189, False), ("Stand", 190, False), ("Tired", 215, False))),
    ("Enemy_Gibdo", "CoopForm_Gibdo",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Walk:Paralysis", 1, False), ("Crouch", 12, False),
      ("Sit", 189, False), ("Stand", 190, False), ("Tired", 215, False), ("Appear", 95, False))),
    # P5 (forms-kinds-p5): the next ground movers of the same scan, each with its own kill counter and game name.
    ("Enemy_IronKnuckle_Silver", "CoopForm_IronKnuckle_Silver",
     (("Walk", 1, False), ("Run", 4, False), ("BasicAttack", 112, False), ("LargeAttack", 113, _R),
      ("DodgeAttack", 118, False), ("Sit", 189, False), ("StandUp", 85, False))),
    ("Enemy_IronKnuckle_White", "CoopForm_IronKnuckle_White",
     (("Walk", 1, False), ("Run", 4, False), ("BasicAttack", 112, False), ("LargeAttack", 113, _R),
      ("DodgeAttack", 118, False), ("Sit", 189, False), ("StandUp", 85, False))),
    ("Enemy_Wolfos_White", "CoopForm_Wolfos_White",
     (("Walk", 1, False), ("Run", 4, False), ("BasicAttack", 112, False), ("Jump:ToBehind", 13, False),
      ("Jump", 13, False), ("BackStep", 9, False), ("BackFlip", 10, False), ("StepJump", 31, False),
      ("Provoke", 80, False), ("Search", 73, _R))),
    ("Enemy_Dodongo", "CoopForm_Dodongo",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("SpinAttack", 117, False), ("Discover", 51, False),
      ("Eat", 39, False))),
    ("Enemy_BabyDodongo", "CoopForm_BabyDodongo",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Dive", 93, False), ("Appear", 95, False),
      ("Eat", 39, False))),
    # P6 (forms-kinds-p6): the scan of every Enemy_* pack (coop_enemy_forms_kinds.h top: the rows and those left out).
    ("Enemy_Freezard", "CoopForm_Freezard",
     (("Run", 4, False), ("BasicAttack", 112, False), ("Disappear", 96, False), ("Appear", 95, False),
      ("PreLaunch", 179, False))),
    ("Enemy_MiddleBoss_Lizalfos", "CoopForm_MiddleBoss_Lizalfos",
     (("Walk", 1, False), ("Run", 4, False), ("BasicAttack", 112, False), ("BasicAttack:Fast", 112, False),
      ("Jump:Bend", 13, False), ("Jump", 13, False), ("StepJump", 31, _R), ("Provoke", 80, False), ("Uproar", 78, _R),
      ("Stretch", 48, False), ("Cower", 89, False), ("LookAround", 72, False), ("Appear", 95, False))),
    # Tektites (appendix T2 a): Run is its travelling hop (the stick), Walk its JumpAttack module (the hop that hits),
    # Jump its first big jump.
    ("Enemy_Tektite_Blue", "CoopForm_Tektite_Blue",
     (("Run", 4, False), ("Walk", 1, False), ("Jump", 13, False), ("Discover", 51, False))),
    ("Enemy_Tektite_Red", "CoopForm_Tektite_Red",
     (("Run", 4, False), ("Walk", 1, False), ("Jump", 13, False), ("Discover", 51, False))),
    # P7 (forms-kinds-p7): the one kind P5/P6 left out that passes with its own asks and its AI starts no event and
    # writes no GameData (coop_enemy_forms_kinds.h top).
    ("Enemy_MiddleBoss_BigOcto", "CoopForm_MiddleBoss_BigOcto",
     (("Walk", 1, False), ("SpinAttack", 117, False), ("Warp", 23, False), ("Jump", 13, False),
      ("TurnAround", 21, False))),
    # design-form-kinds-families-0143 phase 1 (appendix A): the flyers. Each asks its own Walk (its module flies it:
    # ExecutePhysicsSetForwardDirY, Keese's SetMoveUpDir), BasicAttack (the swoop, a body sensor) and Wait. Not
    # mapped: Land 32 (a world verb), Fly 7, Fire Keese's Metamorphose 201 (left to the game), Guay's Disappear 96
    # (deletes the actor: FORM_FATAL_NODES).
    ("Enemy_Keese", "CoopForm_Keese", (("Walk", 1, False), ("BasicAttack", 112, False))),
    ("Enemy_Keese_Fire", "CoopForm_Keese_Fire", (("Walk", 1, False), ("BasicAttack", 112, False))),
    ("Enemy_Keese_Ice", "CoopForm_Keese_Ice", (("Walk", 1, False), ("BasicAttack", 112, False))),
    ("Enemy_Guay", "CoopForm_Guay", (("Walk", 1, False), ("BasicAttack", 112, False))),
    # design-form-kinds-families-0143 phase 2 (appendix B): the floaters. Each asks its own Walk (its module keeps it
    # at its floating height: ExecuteFloatingMovement, ExecuteFloatingUpAndDown, ExecuteEnemyBiriMove). Bubbles: the
    # attack (Red: JumpAttack, the only one its AI asks) and ZR Dash:Patrol. Poe: A Transform (its fade), never Vanish
    # 101 (reaches OneShotDeathRequestDeath: FORM_FATAL_NODES). Biri: A Jump; its rest Wait is root-only
    # (REST_ROOT_ONLY).
    ("Enemy_Bubble_Blue", "CoopForm_Bubble_Blue",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Dash:Patrol", 169, False))),
    ("Enemy_Bubble_White", "CoopForm_Bubble_White",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Dash:Patrol", 169, False))),
    ("Enemy_Bubble_Red", "CoopForm_Bubble_Red",
     (("Walk", 1, False), ("JumpAttack", 114, False), ("Dash:Patrol", 169, False))),
    ("Enemy_Poe", "CoopForm_Poe", (("Walk", 1, False), ("BasicAttack", 112, False), ("Transform", 100, False))),
    ("Enemy_Biri", "CoopForm_Biri", (("Walk", 1, False), ("BasicAttack", 112, False), ("Jump", 13, False))),
    # design-form-kinds-families-0143 phase 3 (appendix C): the ground kinds the old rules left out, reachable by
    # root_only moves (F3). Floormaster: Walk / Run (asked), RushAttack root_only; its Hide reaches
    # OneShotDeathRequestDeath (the divide into small hands: FORM_FATAL_NODES), so it has no hide pair. Gohma Larva:
    # Walk (asked), BasicAttack root_only (its leap). Armos: BattleRun root_only (its hop), BasicAttack root_only, L its
    # Rest (the statue, asked) left by its GetUp (asked). Leever and Big Leever are left out: check_form refuses them
    # (no EnemyAttack body sensor, attack_plan: their touch hurts by an entity attack, SensorHitParam
    # IsUseAlwaysEntityAt), their Run moves on sand only (design-forms-missing-kinds-0152 phase 5), and their Disappear
    # ends the actor (FORM_FATAL_NODES).
    ("Enemy_Floormaster", "CoopForm_Floormaster",
     (("Walk", 1, False), ("Run", 4, False), ("RushAttack", 116, _R))),
    ("Enemy_Gohma_Larva", "CoopForm_Gohma_Larva", (("Walk", 1, False), ("BasicAttack", 112, _R))),
    ("Enemy_Amos", "CoopForm_Amos",
     (("BattleRun", 203, _R), ("BasicAttack", 112, _R), ("Rest", 262, False), ("GetUp", 90, False))),
    # design-form-kinds-families-0143 phase 4 (appendix D): the shooters and turrets. A turret's stick asks its own Turn
    # 22 (root_only on the Octorok and the Moblin with club: in the root, asked by none of their AI; the Deku Baba's AI
    # asks it): it never walks (design Q3). Octorok: A hides (Hide 92) and, hidden, Wait rises it. Moblin with club: L
    # its Search. Green Bubble: Walk, ZR Dash:Patrol as the other Bubbles. Deku Baba: its bite is a body sensor, A Dive
    # 93. The Octorok's, the club's and the Green Bubble's attack is a shot: FORM_SHOTS (R3). Peahat is left out:
    # check_form refuses it (its attack bodies are on layer AttackAll, not EnemyAttack; coop_enemy_forms_kinds.h).
    ("Enemy_Octorok", "CoopForm_Octorok",
     (("Turn", 22, _R), ("BasicAttack", 112, False), ("Hide", 92, False), ("Wait", 40, False))),
    ("Enemy_Moblin_Club", "CoopForm_Moblin_Club",
     (("Turn", 22, _R), ("BasicAttack", 112, False), ("Search", 73, False))),
    ("Enemy_Bubble_Green", "CoopForm_Bubble_Green",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Dash:Patrol", 169, False))),
    ("Enemy_Dekubaba", "CoopForm_Dekubaba", (("Turn", 22, False), ("BasicAttack", 112, False), ("Dive", 93, False))),
    # design-form-kinds-families-0143 phase 5 (appendix E): the water kinds, each asked only what its own AI asks. Stinger:
    # Walk, BasicAttack, its hide pair Dive / JumpOut. Shell Blade: Swim (its only travel move), BasicAttack. Made on land
    # by the guess rule (N6 not read; the hook logs its guess once per form).
    ("Enemy_Stinger", "CoopForm_Stinger",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Dive", 93, False), ("JumpOut", 91, False))),
    ("Enemy_ShellBlade", "CoopForm_ShellBlade", (("Swim", 84, False), ("BasicAttack", 112, False))),
    # design-form-kinds-families-0143 phase 6 (appendix F): the wall and thread kinds. Neither asks a walk: turrets, the
    # stick their root's Turn (root_only), L LockOnWait (asked). Off their wall / thread by the guess rule (N5 not read;
    # the hook logs its guess once per form).
    ("Enemy_Skullwalltula", "CoopForm_Skullwalltula",
     (("Turn", 22, _R), ("BasicAttack", 112, False), ("LockOnWait", 65, False))),
    ("Enemy_Skulltula", "CoopForm_Skulltula", (("Turn", 22, _R), ("BasicAttack", 112, False), ("LockOnWait", 65, False))),
    # design-form-kinds-families-0143 phase 7 (appendix G): the mini-bosses. Dark Link's swings are root_only (it mirrors
    # Link: no AI asks them); its Walk, Dash, Rolling are asked. Poe Meg's Walk is root_only; her Disappear is not mapped
    # (it makes her MegDummy copies, her ActorHolder). Amy, Beth, Joelle: the Poe's moves, all asked.
    ("Enemy_MiddleBoss_DarkLink", "CoopForm_MiddleBoss_DarkLink",
     (("Walk", 1, False), ("BasicAttack", 112, _R), ("Charge", 67, _R), ("Dash", 169, False), ("JumpAttack", 114, _R),
      ("BackFlip", 10, _R), ("SideStep:Left", 8, _R), ("SideStep:Right", 8, _R),
      ("Rolling", 99, False))),
    ("Enemy_MiddleBoss_Poe_Meg", "CoopForm_MiddleBoss_Poe_Meg",
     (("Walk", 1, _R), ("BasicAttack", 112, False), ("Provoke", 80, False), ("Cower", 89, False))),
    ("Enemy_Poe_Amy", "CoopForm_Poe_Amy", (("Walk", 1, False), ("BasicAttack", 112, False), ("Transform", 100, False))),
    ("Enemy_Poe_Beth", "CoopForm_Poe_Beth", (("Walk", 1, False), ("BasicAttack", 112, False), ("Transform", 100, False))),
    ("Enemy_Poe_Joelle", "CoopForm_Poe_Joelle",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Transform", 100, False))),
    # design-forms-missing-kinds-0152 phase 2: the composer brothers, the Poe's moves, all asked. The Big Poe and the
    # field Poe (Enemy_Poe_Hyrule) are left out: neither has an EnemyAttack body sensor (attack_plan refuses them). The
    # Big Poe has no Shooter either; the field Poe's one attack is Strafe's PoeHyrule_Bullet_FireBall, whose body meets
    # ground, objects and players only (HitOnlyGroundAndObjectAndPlayer), never an enemy.
    ("Enemy_Poe_Sharp", "CoopForm_Poe_Sharp",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Transform", 100, False))),
    ("Enemy_Poe_Flat", "CoopForm_Poe_Flat",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Transform", 100, False))),
    # design-forms-missing-kinds-0152 phase 3: the Big Green Bubble (its three attacks are in its root, asked by none of
    # its AI) and the Bari (all asked; its split holder dropped, FORM_DROP_HOLDER). The Skull Kid is left out: its only
    # attack is a shot, and by the code read an enemy's shot leaves on EnemyAttack, whatever its sensor file says
    # (coop_enemy_forms_kinds.h top), so a form's needles would not hurt an enemy.
    ("Enemy_Bubble_Green_Big", "CoopForm_Bubble_Green_Big",
     (("Walk", 1, False), ("BasicAttack", 112, _R), ("RushAttack", 116, _R), ("JumpAttack", 114, _R),
      ("Dash:Patrol", 169, False), ("Tired", 215, False))),
    ("Enemy_Bari", "CoopForm_Bari",
     (("Walk", 1, False), ("BasicAttack", 112, False), ("Disappear", 96, False), ("Appear", 95, False),
      ("Shout", 207, False))),
    # design-forms-missing-kinds-0152 phase 4: Dead Hand (R-reach: only its Appear writes GameData, never mapped; its hands'
    # holder dropped). Its Walk and Walk:Crouch are asked by no ActionVerb of its AI. The Mad Scrub is left out for the
    # Skull Kid's reason: no attack body, one shot (ScrubDeku_DekuNut) that leaves on EnemyAttack (coop_enemy_forms_kinds.h top).
    ("Enemy_DeadHand", "CoopForm_DeadHand",
     (("Walk", 1, _R), ("BasicAttack", 112, False), ("Walk:Crouch", 1, _R), ("StandUp", 85, False))),
)
# (the enemy's actor, the form's actor). The hook (coop_enemy_forms.h kForms) makes these same ones.
FORMS = tuple((enemy, actor) for enemy, actor, _ in KINDS)
MOVES = {actor: moves for _, actor, moves in KINDS}
# Asked of every kind: Wait when the stick is let go (coop_enemy_forms.h verb::kWait, Move's default).
COMMON_MOVES = (("Wait", 40, False),)
# design-form-kinds-families-0143 R1 (F3): kinds whose rest move Wait is in their action root but asked by none of their
# AI (the dump romfs, 2026-12-13: Biri; Leever and Big Leever too, but check_form refuses them on their attack sensor,
# phase 3). check_form takes their Wait as root_only; the hook still asks Wait 40 at rest for every kind
# (coop_enemy_forms.h verb::kWait).
REST_ROOT_ONLY = ("CoopForm_Biri",)


def common_moves(name):
    """COMMON_MOVES of form `name`: its Wait root_only when it is in REST_ROOT_ONLY."""
    if name in REST_ROOT_ONLY:
        return tuple((c, v, True) for c, v, _ in COMMON_MOVES)
    return COMMON_MOVES
# AI node types a form's kept AI must not hold (forms-kinds-p7, review-a105-6): a node starting an event (the
# mid-bosses' brain roots: BossCommon.StartEvent.module) or writing the save's GameData (the Gerudo Thief's
# InterruptDie: OneShotSetNonStructGameDataBool, its "defeated" record). A form is the player, made by the game
# at his place: it must never start its enemy's fight event or change the save. Matched as parts of the type name.
FORM_REFUSED_NODES = ("StartEvent", "SetNonStructGameData", "SetGameData")
# design-forms-missing-kinds-0152 R-reach: the commands of the main action root a form can run besides its row's moves
# (and every Interrupt*): the asks the hook leaves to the game (coop_enemy_forms_game.h WorldVerb: Land, Fall, the hit
# reactions) and the slot's empty None. Every other ask on a form that is not ours is answered "taken" and never runs
# (coop_enemy_forms_game.cpp OnRequest; a copy, Foe or Villain: coop_form_copies_game.cpp OnRequest), so a refused node only
# an unmapped command reaches (Dead Hand's Appear: OneShotSetGameDataBool) can not run on a form (refused_nodes).
FORM_WORLD_COMMANDS = ("Land", "Fall", "None")
# design-form-kinds-families-0143 R2 (F6): node types that END the actor (Guay, Leever and Big Leever Disappear:
# OneShotGenericDeleteThisActor / OneShotActorSleepThis; Poe Vanish: OneShotDeathRequestDeath). A kind's mapped
# command whose tree (fatal_moves: its root node, every link, every module it runs) holds one would delete the form
# under the player (Leave::form_gone), so check_form refuses the row. Matched as parts of the type name.
FORM_FATAL_NODES = ("DeleteThisActor", "ActorSleepThis", "DeathRequestDeath")
# Shipped moves R2 would refuse, kept as they ship (as P1_KEPT): the dump romfs (read 2026-12-13) has the Stalchild's
# Disappear module (Stalchild.action.Disappear) reach OneShotGenericDeleteThisActor and the Baby Dodongo's Dive module
# (BabyDodongo.action.dive) reach OneShotActorSleepThis, both the hide pair's sink since 0.13 (Stalchild row 0, P1) and
# P5. The rule holds for every other move of every row.
FATAL_KEPT = {"CoopForm_Stalchild": ("Disappear",), "CoopForm_BabyDodongo": ("Dive",)}
# Moves kept exactly as P1 shipped them (0.13.0, A #105 21:57: row 0 stays as it is): checked against the action root
# only, not by asked_verbs. The Stalchild's Run is asked by none of its AI (dump romfs, 2026-11-29); no game run has
# shown it either way. design-form-move P1 (3) R1: the Stalchild's Run is no longer a move of its row, so nothing is
# kept unasked now (the rule stays for a later row).
P1_KEPT = {}
# The game's shared AI pack (Pack/AI.Global.Product.<n>.pack.zs): the Stalfos', Wolfos' and every Simple fight AI
# are there, not in the enemy's own pack.
AI_GLOBAL_GLOB = "AI.Global.Product.*.pack.zs"
# Components a form has not (build_form). Besides the save record and the drops: the enemy's perception receiver
# (its brain's sight: PerceptionTargetSearchAndSet picks a target with it) and its attention sender (Link's lock-on
# and auto-aim find it: on his own form, at distance 0, the camera swung to it, forms-design-342 3 case B). Of the
# 447 BSA actors of the dump romfs, 5 run without PerceptionReceiverRef and 7 without AttentionSenderRef (both: the
# player's own Player_Child / Player_Adult / Player_Base, and Animal_Butterfly), so a BSA actor needs neither. The
# form's PerceptionEmitterRef stays (enemies see it, the player's affiliation makes it their foe).
# design-form-world-parity-0143 Phase 2 (a): and its life condition (GameLifeConditionRef). Of the 20 kinds only Enemy_Stalfos
# has one (ActorSystem/GameLifeCondition/Enemy: a distance / camera rule that deletes the actor; the lane romfs, read
# 12-13); the 19 others and the spirit (spirit_fairy.py) have none, so a form is never deleted by it while the player
# is on it. Not the player's NoDelete: a form ends by kRequestDelete (coop_puppet.h) and no read says NoDelete leaves
# that call alone. check_form_life refuses a form (and so its Villain) that still has one.
FORM_DROP_COMPONENTS = ("ActorGameDataSetting", "DropRef", "PerceptionReceiverRef", "AttentionSenderRef",
                        "GameLifeConditionRef")
FORM_LIFE_CONDITION = "GameLifeConditionRef"
# design-forms-missing-kinds-0152 R-holder: kinds whose ActorHolder makes whole enemies out of them (the Bari's death: 3
# Enemy_Biri). They would be real enemies on one game only, so the form, its copy, its Foe and its Villain have no
# ActorHolderRef. The two nodes its InterruptDie runs take that (main+0x29ac010 QueryActorHolderGetMaxSizeOfActorHolderData
# answers 0, main+0x93f340 OneShotActorHolderTryCancelSleepActor fails: both test the component for null).
# Dead Hand's holder makes its hands (Enemy_DeadHand_Hand, up to 6), asked by its brain only (DeadHand.brain.hide), which a
# form has not: no command of its action root takes the holder.
FORM_DROP_HOLDER = ("CoopForm_Bari", "CoopForm_DeadHand")


def drops_holder(name):
    """Whether form actor `name` (CoopForm_<X>, or its Copy, Foe or Villain) is of a FORM_DROP_HOLDER kind."""
    return "CoopForm_" + name.partition("_")[2] in FORM_DROP_HOLDER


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
    out = {f"{BSA_PARAM_DIR}{name}{BSA_PARAM_SUFFIX}": bsa_member,
           f"{SCHEDULER_DIR}{name}{SCHEDULER_SUFFIX}": sched_member}
    out.update({own: src for src, own in defeat_plan(members, source, name, flatten, ref_to_member).values()})
    return out


# design-form-damage phase D2 step 1 (owner: "a form's own death counts no kill"; D16): an enemy's death raises its
# kill counter from its own EnemyCommonParam (`IsIncrementDefeatedNumOnDeath: true`, `DefeatedNumGameDataHash`;
# defeat_counters.py: ActorParam `GameParameterTableRef` -> the table's Components `EnemyCommonParam`). The form has its
# own table (the enemy's own file, its `$parent` kept, only EnemyCommonParam repointed) and its own EnemyCommonParam (the
# enemy's own file with `IsIncrementDefeatedNumOnDeath: false`): every other enemy-common value stays the enemy's. Its
# plain copy and its Foe carry the same two files (they are made from the form's). All 20 kinds' table and
# EnemyCommonParam are in their own pack, with no `$parent` on the EnemyCommonParam (dump romfs, read 12-04).
DEFEAT_KEY = "IsIncrementDefeatedNumOnDeath"
GPT_DIR, GPT_SUFFIX = "GameParameter/GameParameterTable/", ".engine__actor__GameParameterTable.bgyml"
ECP_DIR, ECP_SUFFIX = "GameParameter/EnemyCommonParam/", ".game__enemy__EnemyCommonParam.bgyml"


def defeat_plan(members, source, name, flatten, ref_to_member):
    """{"table": (enemy member, form's member), "common": (enemy member, form's member)} of enemy `source`'s
    GameParameterTable and EnemyCommonParam. FormError when either is not in its pack (the form would count a kill)."""
    table_src = ref_to_member(dict(flatten(members, source)).get("GameParameterTableRef"))
    if not table_src or table_src not in members:
        raise FormError(f"{source} has no GameParameterTable in its pack (its form would count a kill)")
    common_src = ref_to_member((byml.loads(members[table_src]).get("Components") or {}).get("EnemyCommonParam"))
    if not common_src or common_src not in members:
        raise FormError(f"{source}'s GameParameterTable names no EnemyCommonParam of its own pack")
    return {"table": (table_src, f"{GPT_DIR}{name}{GPT_SUFFIX}"),
            "common": (common_src, f"{ECP_DIR}{name}{ECP_SUFFIX}")}


def defeat_files(members, plan):
    """({member: bytes} of the form's own GameParameterTable and EnemyCommonParam, its GameParameterTableRef)."""
    table_src, table_own = plan["table"]
    common_src, common_own = plan["common"]
    table = dict(byml.loads(members[table_src]))
    table["Components"] = dict(table.get("Components") or {}, EnemyCommonParam="?" + common_own)
    common = dict(byml.loads(members[common_src]))
    common[DEFEAT_KEY] = False
    return {table_own: byml.dumps(table), common_own: byml.dumps(common)}, "?" + table_own


def check_defeat(files, name, actor_param_path, ref_to_member):
    """FormError unless actor `name`'s GameParameterTable names an EnemyCommonParam in `files` with
    IsIncrementDefeatedNumOnDeath false (D2 step 1; the form's, its copy's and its Foe's)."""
    comps = (byml.loads(files[actor_param_path(name)]) or {}).get("Components") or {}
    table = ref_to_member(comps.get("GameParameterTableRef"))
    if not table or table not in files:
        raise FormError(f"{name}'s GameParameterTable is not in its pack ({table})")
    common = ref_to_member((byml.loads(files[table]).get("Components") or {}).get("EnemyCommonParam"))
    if not common or common not in files:
        raise FormError(f"{name}'s EnemyCommonParam is not in its pack ({common})")
    if byml.loads(files[common]).get(DEFEAT_KEY) is not False:
        raise FormError(f"{name}'s death would count a kill ({DEFEAT_KEY} is not false)")


# design-form-world-parity-0143 Phase 2 (b) (OWNER Q1 yes, 12-13 03:33 UTC: "the hearts are Link's"): the world hurts a form
# by Link's own numbers. A DamageParameters file (Life/DamageParameters/*.game__life__DamageParameters) holds
# ExternalDamageParameters (hits: defence, reactions, IsMergeSameFrameHitInfo), InternalDamageParameters (the world: fall,
# electric shock, lava, burn, frozen, poison bog, scorching, under water) and the two calculator types (every kind and
# Player_Child / Player_Adult, the lane romfs, read 12-13). The enemies' internal numbers are sized for a 2-9 life enemy
# (fall 20 = 5 hearts from 15 m on the Stalchild, Moblin, Stalfos and both Wolfos; Torch Slug lava 999); Link's are
# fall 2 from 10 m + 0.2 / m, shock 0, lava 1 (Player.game__life__DamageParameters, both ages share it).
# The form has its own LifeParam (named after it): the enemy's own file, its `$parent` and LifeParameters kept, whose
# DamageParameters is the form's own file = the enemy's merged with InternalDamageParameters := the player's whole block.
# ExternalDamageParameters and the calculator types stay the enemy's (owner 12-04: "Damage should also be the same as
# native enemies"). The Villain is built from the form's files and gets both; the Foe keeps the enemy's own LifeParam
# (its own, MaxLife 1000: make_foe_variant). Two kinds' LifeParam name no DamageParameters of their own (Enemy_Dinolfos ->
# Enemy_Lizalfos's, Enemy_Tektite_Blue -> Enemy_Tektite_Red's, by `$parent`): the merged chain is read.
FORM_WORLD_DAMAGE_KEY = "InternalDamageParameters"
LIFE_DAMAGE_DIR, LIFE_DAMAGE_SUFFIX = "Life/DamageParameters/", ".game__life__DamageParameters.bgyml"


def life_plan(members, source, name, flatten, ref_to_member, shared=None):
    """{"life": (the enemy's LifeParam member, the form's own), "damage": (the enemy's DamageParameters member, the
    form's own)}. FormError when the enemy's LifeParam is not in its pack or names (through its chain) no
    DamageParameters in its pack or `shared`."""
    shared = shared or {}
    life_src = ref_to_member(dict(flatten(members, source)).get("LifeRef"))
    if not life_src or life_src not in members:
        raise FormError(f"{source} has no LifeParam in its pack")
    dmg_src = ref_to_member(_merged(life_src, ref_to_member, members, shared).get("DamageParameters"))
    if not dmg_src or (dmg_src not in members and dmg_src not in shared):
        raise FormError(f"{source}'s LifeParam names no DamageParameters in its pack ({dmg_src})")
    return {"life": (life_src, f"{LIFE_PARAM_DIR}{name}{LIFE_PARAM_SUFFIX}"),
            "damage": (dmg_src, f"{LIFE_DAMAGE_DIR}{name}{LIFE_DAMAGE_SUFFIX}")}


def player_world_damage(player_members, player_components, ref_to_member, shared=None):
    """(the player's DamageParameters member, its merged InternalDamageParameters block) from the player's pack and
    merged ActorParam. FormError naming what is missing (the kind is left out, as every other build check)."""
    shared = shared or {}
    life = ref_to_member(player_components.get("LifeRef"))
    if not life or life not in player_members:
        raise FormError(f"the player's pack has no LifeParam ({life})")
    dmg = ref_to_member(_merged(life, ref_to_member, player_members, shared).get("DamageParameters"))
    if not dmg or dmg not in player_members:
        raise FormError(f"the player's pack has no DamageParameters ({dmg})")
    block = _merged(dmg, ref_to_member, player_members, shared).get(FORM_WORLD_DAMAGE_KEY)
    if not isinstance(block, dict) or not block:
        raise FormError(f"the player's DamageParameters has no {FORM_WORLD_DAMAGE_KEY}")
    return dmg, block


def form_life_files(members, plan, world, ref_to_member, shared=None):
    """({member: bytes} of the form's own LifeParam and DamageParameters (life_plan's names), its LifeRef). `world`:
    the player's InternalDamageParameters block (player_world_damage)."""
    life_src, life_own = plan["life"]
    dmg_src, dmg_own = plan["damage"]
    dmg = _merged(dmg_src, ref_to_member, members, shared or {})
    dmg[FORM_WORLD_DAMAGE_KEY] = world
    life = dict(byml.loads(members[life_src]))  # the enemy's own file: its $parent and LifeParameters kept
    life["DamageParameters"] = _work(dmg_own)
    return {life_own: byml.dumps(life), dmg_own: byml.dumps(dmg)}, "?" + life_own


def life_sources(members, source, name, flatten, ref_to_member, player_members, player_components, shared=None):
    """{the form's own life file: [the game's files it is made from]} for build.py's size table (as attack_sources):
    its LifeParam is the enemy's own file (its $parent kept, not merged); its DamageParameters holds the enemy's
    merged chain and the player's block, so it gets the room of both."""
    packs = (members, shared or {})
    plan = life_plan(members, source, name, flatten, ref_to_member, shared)
    player_dmg, _ = player_world_damage(player_members, player_components, ref_to_member, shared)
    chain = [p for p, _ in _chain(plan["damage"][0], ref_to_member, *packs)[0]]
    chain += [p for p, _ in _chain(player_dmg, ref_to_member, player_members, shared or {})[0]]
    return {plan["life"][1]: [plan["life"][0]], plan["damage"][1]: chain}


def check_form_life(files, name, actor_param_path, ref_to_member, enemy_damage=None, world=None):
    """FormError when actor `name` (a form or its Villain) keeps a life condition (Phase 2 (a)), or, given
    `enemy_damage` (the enemy's merged DamageParameters) and `world` (the player's block): unless its LifeParam is
    its form's own and names a DamageParameters in `files` whose InternalDamageParameters is `world` and whose
    every other key is the enemy's (Phase 2 (b))."""
    comps = (byml.loads(files[actor_param_path(name)]) or {}).get("Components") or {}
    if FORM_LIFE_CONDITION in comps:
        raise FormError(f"{name} keeps a {FORM_LIFE_CONDITION} ({comps[FORM_LIFE_CONDITION]}): the game may delete it")
    if enemy_damage is None:
        return
    life = ref_to_member(comps.get("LifeRef"))
    if not life or not life.startswith(LIFE_PARAM_DIR + "CoopForm_") or life not in files:
        raise FormError(f"{name}'s LifeParam is not its form's own ({life})")
    dmg = ref_to_member(byml.loads(files[life]).get("DamageParameters"))
    if not dmg or not dmg.startswith(LIFE_DAMAGE_DIR + "CoopForm_") or dmg not in files:
        raise FormError(f"{name}'s DamageParameters is not its form's own ({dmg})")
    doc = byml.loads(files[dmg])
    if doc.get(FORM_WORLD_DAMAGE_KEY) != world:
        raise FormError(f"{name}'s {FORM_WORLD_DAMAGE_KEY} is not the player's")
    rest = {k: v for k, v in doc.items() if k != FORM_WORLD_DAMAGE_KEY}
    if rest != {k: v for k, v in enemy_damage.items() if k != FORM_WORLD_DAMAGE_KEY}:
        raise FormError(f"{name}'s DamageParameters is not the enemy's but for {FORM_WORLD_DAMAGE_KEY}")


# design-form-attack phase A1 (owner 12-04: "attacks dont do anything"): the form's attack sensors authored as the
# player's. Every kind swings its enemy's own attack sensors (Phive/RigidBodySensorParam `LayerSensor: EnemyAttack`,
# their contact collection `EnemyAttackReceipt` = Player, TgtHitAll, Tree, CustomReceiver), which the game pairs with
# the player layer only: enemies and the others' `_Pvp` copies take hits on `EnemyReceipt` (no EnemyAttack bit), so
# no hit record was ever made (romfs Bootup PhiveConfig masks; design-form-attack 2 A3-A9). The form's own copies:
# - each attack sensor on `PlayerAttack` (Player_Child Player_Atk_Punch / _Elbow: PlayerAttack, no
#   EnableLayerHitMask) and without the sensor's own EnableLayerHitMask (Enemy_ReDead's arms: EnemyAttackReceipt,
#   Enemy_BabyDodongo's body: HitToPlayer; design step 3b, design-form-attack-2 02:0x 12-04);
# - each `EnemyAttackReceipt` collection entry of its ControllerSet -> Link's sword's `AttackAllReceipt`
#   (Weapon_Sword_Kokiri.pack ControllerSetParam/EquipmentWithAtkBase AtkContactCollection, `LayerHitMask: Default`:
#   pots and other Objects break as under the sword; the filter table row PlayerAttack has no Player, so our own
#   hidden Link is never hit; A12);
# - its SensorHitParam (the enemy's: ResidentCommon.pack Component/SensorHitParam/EnemyCommonNotAlwaysEntityAt,
#   `IsThroughSameAffiliation: true`) with `IsThroughSameAffiliation: false`, as the player's own SensorHitParam/Player:
#   the form and a `_Pvp` copy both have the player's affiliation (A13).
# - (step 3c, design-form-attack-3 appendix Part C) each TARGET sensor (merged LayerSensor `Enemy`) authored as the
#   Player's own Player_Child Player_Tgt_Body: `LayerSensor: Player`, `EnableSubLayerHitMask: PlayerTgt`, no
#   EnableLayerHitMask. Real enemies' attacks reach it (EnemyAttackReceipt holds Player), and the form's own PlayerAttack
#   swing never can (the filter's PlayerAttack row has no Player: fable-gate F1 closed by construction). Each collection
#   a target sensor uses (by the ControllerSet's sensor controllers' units) whose mask is EnemyReceipt or HitAll -> the
#   Player's own `PlayerReceipt` (Player_Child.pack, its ControllerSet's Tgt; design-form-attack 3c, 12-04 02:18). (Enemy_
#   MiddleBoss_BigOcto's Tgt also holds its Lip: neither EnemyReceipt nor PlayerReceipt has the Enemy layer, so the Lip
#   reaches what it did. Enemy_Stalchild's cannot-dive Area has its own mask: kept.)
# The enemy's files are never edited in place (the game shares a file by its path): the form's are named after it,
# and its PhysicsParam and ControllerSet are its own to point at them (merged, no `$parent`, as native_copy's).
# Every other file is the enemy's, unchanged. Nothing of the hook decides a hit.
FORM_ATTACK_FROM = "EnemyAttack"
FORM_ATTACK_LAYER = "PlayerAttack"
FORM_ATTACK_RECEIPT = "EnemyAttackReceipt"
FORM_SENSOR_OWN_MASK = "EnableLayerHitMask"
FORM_TARGET_FROM = "Enemy"
FORM_TARGET_LAYER = "Player"
FORM_TARGET_SUB_KEY, FORM_TARGET_SUB_MASK = "EnableSubLayerHitMask", "PlayerTgt"
FORM_TARGET_COLLECTION = "Phive/ContactCollectionSensorParam/PlayerReceipt.phive__ContactCollectionSensorParam.bgyml"
FORM_TARGET_COLLECTION_FROM = ("EnemyReceipt", "HitAll")
FORM_ATTACK_COLLECTION = "Phive/ContactCollectionSensorParam/AttackAllReceipt.phive__ContactCollectionSensorParam.bgyml"
FORM_ATTACK_COLLECTION_PACK = "Pack/Actor/Weapon_Sword_Kokiri.pack.zs"
FORM_SENSOR_HIT_PACK = "Pack/ResidentCommon.pack.zs"
PHYSICS_DIR, PHYSICS_SUFFIX = "Component/Physics/", ".engine__component__PhysicsParam.bgyml"
CONTROLLER_SET_DIR, CONTROLLER_SET_SUFFIX = "Phive/ControllerSetParam/", ".phive__ControllerSetParam.bgyml"
SENSOR_DIR, SENSOR_SUFFIX = "Phive/RigidBodySensorParam/", ".phive__RigidBodySensorParam.bgyml"
SENSOR_HIT_DIR, SENSOR_HIT_SUFFIX = "Component/SensorHitParam/", ".game__component__SensorHitParam.bgyml"


def _chain(path, ref_to_member, *packs):
    """([(member path, document)] of `path` and its `$parent` chain, each found in the first of `packs` holding it;
    the `$parent` ref of the first parent in none of them, or None). A parent outside the packs (the resident
    Component/Physics/ProjectBase of every enemy's PhysicsParam) is the game's to find by its ref."""
    chain, seen, outside = [], set(), None
    while path and path not in seen:
        seen.add(path)
        pack = next((p for p in packs if path in p), None)
        if pack is None:
            if not chain:
                raise FormError(f"{path} is in no pack the form is made from")
            outside = chain[-1][1].get("$parent")
            break
        doc = byml.loads(pack[path])
        if not isinstance(doc, dict):
            raise FormError(f"{path} is not a map")
        chain.append((path, doc))
        path = ref_to_member(doc.get("$parent"))
    return chain, outside


def _merged(path, ref_to_member, *packs):
    """`path` with its in-pack `$parent` chain merged (child wins); a parent outside the packs is kept as its
    `$parent` (as native_copy._merged)."""
    chain, outside = _chain(path, ref_to_member, *packs)
    out = {"$parent": outside} if outside else {}
    for _, doc in reversed(chain):
        out.update({k: v for k, v in doc.items() if k != "$parent"})
    return out


def _own_sensor(name, src):
    stem = src[len(SENSOR_DIR):].split(".")[0]
    return f"{SENSOR_DIR}{name}_{stem}{SENSOR_SUFFIX}"


def attack_plan(members, source, name, flatten, ref_to_member, shared=None):
    """The form's own attack files, from enemy `source`'s pack `members`: {"physics", "controller", "sensor_hit":
    (enemy member, form's member), "sensors": {enemy member: form's member} (every sensor whose merged LayerSensor is
    EnemyAttack), "targets": {enemy member: form's member} (every sensor whose merged LayerSensor is Enemy), "collections": [ControllerSet collection names repointed to FORM_ATTACK_COLLECTION]}. FormError
    when the enemy has no such sensor (its attack is a weapon actor or a shot: not a body sensor) or no physics /
    SensorHitParam to give the form. `shared`: other packs' members a collection file may be in (ResidentCommon holds
    most enemies' EnemyReceipt)."""
    shared = shared or {}
    comps = dict(flatten(members, source))
    phys_src = ref_to_member(comps.get("PhysicsRef"))
    if not phys_src or phys_src not in members:
        raise FormError(f"{source} has no PhysicsParam in its pack")
    cs_src = ref_to_member(_merged(phys_src, ref_to_member, members).get("ControllerSetPath"))
    if not cs_src or cs_src not in members:
        raise FormError(f"{source}'s PhysicsParam names no ControllerSet in its pack")
    hit_src = ref_to_member(comps.get("SensorHitRef"))
    if not hit_src:
        raise FormError(f"{source} has no SensorHitRef")
    cs = _merged(cs_src, ref_to_member, members)
    sensors, targets = {}, {}
    for e in cs.get("RigidBodySensorNamePathAry") or []:
        src = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if src and src in members:
            layer = _merged(src, ref_to_member, members).get("LayerSensor")
            if layer == FORM_ATTACK_FROM:
                sensors[src] = _own_sensor(name, src)
            elif layer == FORM_TARGET_FROM:
                targets[src] = _own_sensor(name, src)
    if not sensors:
        raise FormError(f"{source} has no {FORM_ATTACK_FROM} sensor (its attack is not a body sensor)")
    target_names = {e.get("Name") for e in cs.get("RigidBodySensorNamePathAry") or []
                    if isinstance(e, dict) and ref_to_member(e.get("FilePath")) in targets}
    users = {}  # collection name -> {is a target sensor's unit, ...}
    for e in cs.get("ControllerSensorNamePathAry") or []:
        src = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if src and src in members:
            for u in _merged(src, ref_to_member, members).get("RigidBodyControllerUnitAry") or []:
                if isinstance(u, dict):
                    users.setdefault(u.get("ContactCollectionName"), set()).add(u.get("Name") in target_names)
    collections, target_collections = [], []
    for e in cs.get("CColSensorNamePathAry") or []:
        src = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        mask = (_merged(src, ref_to_member, members, shared).get("LayerHitMask")
                if src and (src in members or src in shared) else None)
        if mask == FORM_ATTACK_RECEIPT:
            collections.append(e.get("Name"))
        elif mask in FORM_TARGET_COLLECTION_FROM and True in users.get(e.get("Name"), ()):
            target_collections.append(e.get("Name"))
    return {"physics": (phys_src, f"{PHYSICS_DIR}{name}{PHYSICS_SUFFIX}"),
            "controller": (cs_src, f"{CONTROLLER_SET_DIR}{name}{CONTROLLER_SET_SUFFIX}"),
            "sensor_hit": (hit_src, f"{SENSOR_HIT_DIR}{name}{SENSOR_HIT_SUFFIX}"),
            "sensors": sensors, "targets": targets, "collections": collections,
            "target_collections": target_collections}


def attack_sources(members, source, name, flatten, ref_to_member, shared=None):
    """{the form's own attack file: [the game's files it is merged from]} (attack_plan), for build.py's size table
    (build.chain_entry: the game parses each in a heap of its entry; a merged file needs the room of every file in
    it). `shared`: the packs' members the SensorHitParam may be in (ResidentCommon)."""
    plan = attack_plan(members, source, name, flatten, ref_to_member, shared)
    packs = (members, shared or {})
    out = {}
    for key in ("physics", "controller", "sensor_hit"):
        src, own = plan[key]
        out[own] = [p for p, _ in _chain(src, ref_to_member, *packs)[0]]
    for src, own in list(plan["sensors"].items()) + list(plan["targets"].items()):
        out[own] = [p for p, _ in _chain(src, ref_to_member, *packs)[0]]
    return out


def form_attack_files(members, plan, shared, ref_to_member):
    """({member: bytes} of the form's own attack files, the form's PhysicsRef, its SensorHitRef) for `plan`
    (attack_plan). `shared` holds FORM_ATTACK_COLLECTION (Weapon_Sword_Kokiri's pack), FORM_TARGET_COLLECTION (the
    player's pack) and the enemy's SensorHitParam when it is not in the enemy's pack (ResidentCommon); copied verbatim
    / edited as above."""
    shared = shared or {}
    files = {}
    if FORM_ATTACK_COLLECTION in members:
        files[FORM_ATTACK_COLLECTION] = members[FORM_ATTACK_COLLECTION]
    elif FORM_ATTACK_COLLECTION in shared:
        files[FORM_ATTACK_COLLECTION] = shared[FORM_ATTACK_COLLECTION]
    else:
        raise FormError(f"no {FORM_ATTACK_COLLECTION} (Link's sword's collection, {FORM_ATTACK_COLLECTION_PACK})")
    for src, own in plan["sensors"].items():
        doc = _merged(src, ref_to_member, members)
        doc["LayerSensor"] = FORM_ATTACK_LAYER
        doc.pop(FORM_SENSOR_OWN_MASK, None)
        files[own] = byml.dumps(doc)
    for src, own in plan["targets"].items():
        doc = _merged(src, ref_to_member, members)
        doc["LayerSensor"] = FORM_TARGET_LAYER
        doc[FORM_TARGET_SUB_KEY] = FORM_TARGET_SUB_MASK
        doc.pop(FORM_SENSOR_OWN_MASK, None)
        files[own] = byml.dumps(doc)
    own_sensors = {**plan["sensors"], **plan["targets"]}
    cs_src, cs_own = plan["controller"]
    cs = _merged(cs_src, ref_to_member, members)
    repoint = {n: FORM_ATTACK_COLLECTION for n in plan["collections"]}
    if plan["target_collections"]:
        target = members.get(FORM_TARGET_COLLECTION) or shared.get(FORM_TARGET_COLLECTION)
        if target is None:
            raise FormError(f"no {FORM_TARGET_COLLECTION} (the Player's target collection, Player_Child's pack)")
        files[FORM_TARGET_COLLECTION] = target
        repoint.update({n: FORM_TARGET_COLLECTION for n in plan["target_collections"]})
    cs["RigidBodySensorNamePathAry"] = [
        dict(e, FilePath=_work(own_sensors[ref_to_member(e.get("FilePath"))]))
        if isinstance(e, dict) and ref_to_member(e.get("FilePath")) in own_sensors else e
        for e in cs.get("RigidBodySensorNamePathAry") or []]
    cs["CColSensorNamePathAry"] = [
        dict(e, FilePath=_work(repoint[e.get("Name")])) if isinstance(e, dict) and e.get("Name") in repoint else e
        for e in cs.get("CColSensorNamePathAry") or []]
    files[cs_own] = byml.dumps(cs)
    phys_src, phys_own = plan["physics"]
    phys = _merged(phys_src, ref_to_member, members)
    phys["ControllerSetPath"] = _work(cs_own)
    files[phys_own] = byml.dumps(phys)
    hit_src, hit_own = plan["sensor_hit"]
    hit = _merged(hit_src, ref_to_member, members, shared)
    hit["IsThroughSameAffiliation"] = False
    files[hit_own] = byml.dumps(hit)
    return files, "?" + phys_own, "?" + hit_own


def check_form_attack(files, name, actor_param_path, ref_to_member, shared=None):
    """Raise FormError unless the built form `files` swings the player's attack (the pack check of design-form-attack
    A1, per kind): its ActorParam -> PhysicsParam -> ControllerSet are its own, no sensor of it is still on
    EnemyAttack or Enemy (its targets are the Player's: step 3c) and none of its attack sensors has its own EnableLayerHitMask, no collection entry is still
    EnemyAttackReceipt, no collection a target sensor uses is still an enemy's (EnemyReceipt / HitAll: `shared` holds
    the packs those files may be in), and its SensorHitParam is its own with IsThroughSameAffiliation false. Returns the number of
    its PlayerAttack sensor bodies (ControllerSet entries)."""
    comps = (byml.loads(files[actor_param_path(name)]) or {}).get("Components") or {}
    phys = ref_to_member(comps.get("PhysicsRef"))
    hit = ref_to_member(comps.get("SensorHitRef"))
    if phys != f"{PHYSICS_DIR}{name}{PHYSICS_SUFFIX}" or phys not in files:
        raise FormError(f"{name}'s PhysicsRef is not its own ({phys})")
    if hit != f"{SENSOR_HIT_DIR}{name}{SENSOR_HIT_SUFFIX}" or hit not in files:
        raise FormError(f"{name}'s SensorHitRef is not its own ({hit})")
    if byml.loads(files[hit]).get("IsThroughSameAffiliation") is not False:
        raise FormError(f"{name}'s SensorHitParam passes through its own affiliation")
    cs_path = ref_to_member(_merged(phys, ref_to_member, files).get("ControllerSetPath"))
    if cs_path != f"{CONTROLLER_SET_DIR}{name}{CONTROLLER_SET_SUFFIX}" or cs_path not in files:
        raise FormError(f"{name}'s ControllerSet is not its own ({cs_path})")
    cs = _merged(cs_path, ref_to_member, files)
    attack = 0
    for e in cs.get("RigidBodySensorNamePathAry") or []:
        path = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if not path or path not in files:
            continue
        sensor = _merged(path, ref_to_member, files)
        if sensor.get("LayerSensor") in (FORM_ATTACK_FROM, FORM_TARGET_FROM):
            raise FormError(f"{name}'s sensor {e.get('Name')} is still on {sensor.get('LayerSensor')}")
        if sensor.get("LayerSensor") == FORM_TARGET_LAYER and (
                sensor.get(FORM_TARGET_SUB_KEY) != FORM_TARGET_SUB_MASK or FORM_SENSOR_OWN_MASK in sensor):
            raise FormError(f"{name}'s target sensor {e.get('Name')} is not authored as the Player's")
        if sensor.get("LayerSensor") == FORM_ATTACK_LAYER:
            if FORM_SENSOR_OWN_MASK in sensor:
                raise FormError(f"{name}'s attack sensor {e.get('Name')} keeps its own {FORM_SENSOR_OWN_MASK}")
            attack += 1
    shared = shared or {}
    target_names = set()
    for e in cs.get("RigidBodySensorNamePathAry") or []:
        path = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if path in files and _merged(path, ref_to_member, files).get("LayerSensor") == FORM_TARGET_LAYER:
            target_names.add(e.get("Name"))
    target_collections = set()
    for e in cs.get("ControllerSensorNamePathAry") or []:
        path = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if path in files:
            for u in _merged(path, ref_to_member, files).get("RigidBodyControllerUnitAry") or []:
                if isinstance(u, dict) and u.get("Name") in target_names:
                    target_collections.add(u.get("ContactCollectionName"))
    for e in cs.get("CColSensorNamePathAry") or []:
        path = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if not path or (path not in files and path not in shared):
            continue
        mask = _merged(path, ref_to_member, files, shared).get("LayerHitMask")
        if mask == FORM_ATTACK_RECEIPT:
            raise FormError(f"{name}'s collection {e.get('Name')} is still {FORM_ATTACK_RECEIPT}")
        if e.get("Name") in target_collections and mask in FORM_TARGET_COLLECTION_FROM:
            raise FormError(f"{name}'s target collection {e.get('Name')} is still an enemy's ({mask})")
    if not attack:
        raise FormError(f"{name} has no {FORM_ATTACK_LAYER} sensor")
    return attack


def build_form(members, source, name, player_members, player_components, flatten, collect, ref_to_member,
               actor_param_path, ai_global=None, shared=None):
    """{member path: bytes} of form `name` made from enemy `source` (its pack `members`). The enemy's pack files are
    kept (its action roots and modules are named as `Work/AI/Root/*.ain` and loaded from the actor's own pack), less
    its own ActorParam, every AI file only its dropped roots run (dropped_ai_files) and its action-sequence
    containers; the form's ActorParam (flat, no `$parent`), BSAParam (form_bsa) and SchedulerParam (form_scheduler)
    are its own, and its brain root is the player's (FORM_BRAIN_ROOT, from `player_members`, verbatim).
    `player_members` and `player_components` are the player's pack and merged ActorParam (for its affiliation and
    brain root); `ai_global` the game's AI.Global pack (modules followed through it); `shared` the members of the
    other game packs the form's attack files come from (FORM_ATTACK_COLLECTION_PACK, FORM_SENSOR_HIT_PACK:
    form_attack_files; its attack sensors are the player's, checked by check_form_attack). The other arguments are
    build.py's readers (passed in: build.py imports this file)."""
    ai_global = ai_global or {}
    comps = dict(flatten(members, source))
    for k in FORM_DROP_COMPONENTS:
        comps.pop(k, None)
    if drops_holder(name):
        comps.pop("ActorHolderRef", None)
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
    from_player = {k: player_members[k] for k in (FORM_TARGET_COLLECTION,) if k in player_members}
    attack, comps["PhysicsRef"], comps["SensorHitRef"] = form_attack_files(
        members, attack_plan(members, source, name, flatten, ref_to_member, shared),
        {**from_player, **(shared or {})}, ref_to_member)
    files.update(attack)
    defeat, comps["GameParameterTableRef"] = defeat_files(
        members, defeat_plan(members, source, name, flatten, ref_to_member))
    files.update(defeat)
    life_plan_ = life_plan(members, source, name, flatten, ref_to_member, shared)
    _, world = player_world_damage(player_members, player_components, ref_to_member, shared)
    life, comps["LifeRef"] = form_life_files(members, life_plan_, world, ref_to_member, shared)
    files.update(life)
    shooter = form_shooter_files(members, source, name, flatten, ref_to_member)  # (R3: FORM_SHOTS kinds only)
    if shooter:
        files[shooter[0]] = shooter[1]
        comps["ShooterRef"] = "?" + shooter[0]
    holder = form_holder_files(members, source, name, flatten, ref_to_member)  # (actions-all P4: FORM_HOLDER_SHOTS)
    if holder:
        files[holder[0]] = holder[1]
        comps["ActorHolderRef"] = "?" + holder[0]
    files[actor_param_path(name)] = byml.dumps({"Components": comps})
    check_form_holder(files, name, actor_param_path, ref_to_member)
    check_form_attack(files, name, actor_param_path, ref_to_member, shared)
    check_defeat(files, name, actor_param_path, ref_to_member)
    check_form_life(files, name, actor_param_path, ref_to_member,
                    _merged(life_plan_["damage"][0], ref_to_member, members, shared or {}), world)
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


def form_commands(root_commands, moves):
    """The commands of a main action root (`root_commands`) a form with these `moves` can run: its moves, every hit
    reaction (Interrupt*, each variation) and FORM_WORLD_COMMANDS (R-reach)."""
    mapped = {c for c, _, _ in moves}
    return {c for c in root_commands
            if c in mapped or c.startswith("Interrupt") or c.split(":")[0] in FORM_WORLD_COMMANDS}


def unreached_nodes(members, ai_global, bsa, sched, ref_to_member, moves):
    """{(AI file, node type)} only the commands of the main action root (ActionSlotMainAin) that a form with these
    `moves` never runs (form_commands) reach (R-reach). Not in it: a node one of the form's commands reaches too, a node of
    a file another kept root runs (ai_roots: the other action slots, the interrupt root), and a node no command reaches
    (nothing here proves it never runs)."""
    main = _ai_member(bsa.get("ActionSlotMainAin"))
    data = _from(members, ai_global, main) if main else None
    if not data:
        return set()
    try:
        commands = ainb.command_names(data)
        runs = form_commands(commands, moves)
        ran, rest = set(), set()
        for c in commands:
            (ran if c in runs else rest).update(command_nodes(members, ai_global, main, data, c))
    except (ainb.AinbError, struct.error):
        return set()  # (unreadable: every kept file counts, as before)
    kept, _ = ai_roots(members, bsa, sched, ref_to_member)
    others = _reach(members, ai_global, kept - {main})
    return {(f, t) for f, t in rest - ran if f not in others}


def refused_nodes(members, ai_global, bsa, sched, ref_to_member, moves=None):
    """[(AI file, node type)] of the form's kept AI files whose node type holds a FORM_REFUSED_NODES part, sorted; with
    the row's `moves`, less those only a command the form never runs reaches (R-reach, unreached_nodes)."""
    unreached = (unreached_nodes(members, ai_global, bsa, sched, ref_to_member, moves) if moves is not None else set())
    out = set()
    for f, data in kept_ai_files(members, ai_global, bsa, sched, ref_to_member).items():
        try:
            types = ainb.node_names(data)
        except ainb.AinbError:
            continue
        out.update((f, t) for t in types if any(part in t for part in FORM_REFUSED_NODES) and (f, t) not in unreached)
    return sorted(out)


def _node_children(f, i):
    """The node indices node `i` of AI file `f` (ainb._File) links to, every link kind (a node with no body in place,
    as a made-up file's: none)."""
    base = ainb.HEADER + ainb.COMMAND * f.commands
    (body,) = struct.unpack_from("<I", f.data, base + ainb.NODE * i + ainb.NODE_BODY)
    counts = body + ainb.BODY_LINKS
    if body < base + ainb.NODE * f.nodes or counts + 2 * ainb.LINK_KINDS > f.pool:
        return []
    total = sum(f.data[counts + 2 * k] for k in range(ainb.LINK_KINDS))
    if counts + 2 * ainb.LINK_KINDS + 4 * total > f.pool:
        return []
    out = []
    for link in struct.unpack_from(f"<{total}I", f.data, counts + 2 * ainb.LINK_KINDS):
        if 0 <= link <= f.pool - 0x10:
            (child,) = struct.unpack_from("<I", f.data, link)
            if child < f.nodes:
                out.append(child)
    return out


def _command_root(f, c):
    (root,) = struct.unpack_from("<h", f.data, ainb.HEADER + ainb.COMMAND * c + 0x14)
    return root


def command_tree(members, ai_global, data, command):
    """The node types command `command` of AI file `data` (an action root) runs (command_nodes)."""
    return {t for _, t in command_nodes(members, ai_global, None, data, command)}


def command_nodes(members, ai_global, member, data, command):
    """{(AI file, node type)} command `command` of AI file `data` (an action root, `member`) runs: its root node, every
    node linked from it, and every command of each module (`<X>.module`) one of them runs, from the pack or else
    AI.Global, each module opened once (as the design's fsum.py collects them). An unreadable module is left out."""
    out, opened = set(), set()

    def walk(file, fdata, roots):
        f = ainb._File(fdata)
        names = f.node_names()
        seen, todo = set(), list(roots)
        while todo:
            i = todo.pop()
            if i in seen or not 0 <= i < f.nodes:
                continue
            seen.add(i)
            out.add((file, names[i]))
            module = _module_member(names[i])
            if module and module not in opened:
                opened.add(module)
                sub = _from(members, ai_global, module)
                if sub:
                    try:
                        sf = ainb._File(sub)
                        walk(module, sub, [_command_root(sf, c) for c in range(sf.commands)])
                    except (ainb.AinbError, struct.error):
                        pass
            todo.extend(_node_children(f, i))

    names = ainb.command_names(data)
    if command in names:
        walk(member, data, [_command_root(ainb._File(data), names.index(command))])
    return out


def fatal_moves(members, ai_global, root, commands):
    """[(command, node type)] of `commands` whose tree in action root `root` (command_tree) holds a FORM_FATAL_NODES
    node (it ends the actor), sorted."""
    out = set()
    for c in commands:
        try:
            types = command_tree(members, ai_global, root, c)
        except (ainb.AinbError, struct.error) as e:
            raise FormError(f"the action root's {c}: {e}") from None
        out.update((c, t) for t in types if any(part in t for part in FORM_FATAL_NODES))
    return sorted(out)


def check_form(members, source, name, ai_global, flatten, ref_to_member):
    """Raise FormError unless form `name` (made from enemy `source`, its pack `members`) can be driven with no AI of its
    own: its SchedulerParam is one form_scheduler takes (no custom scheduler), its action root (BSAParam
    ActionSlotMainAin) has a command for each of the kind's MOVES by its full name (`Verb` or `Verb:Variation`; else
    the game has no such move to play), each but a root_only row asked by the enemy's own AI (asked_verbs, the plain
    verb number: the game itself asks it; read from the enemy's AI though the form keeps none of it), and none of the
    AI files the form keeps (kept_ai_files: the action layer) holds a FORM_REFUSED_NODES node (an event start or a
    GameData write) but where only a command the form never runs reaches it (R-reach, unreached_nodes), no mapped command ends the actor (fatal_moves, FORM_FATAL_NODES; FATAL_KEPT aside), and its attack
    is a body sensor (attack_plan). `ai_global` is the game's AI.Global pack ({member:
    bytes}, empty when the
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
    every = tuple(moves) + common_moves(name)  # (R1: REST_ROOT_ONLY)
    # (each command by its FULL name: a variation `Verb:Name` is its own command of the root, design-form-actions-all
    # F3; the game runs it when the request's plug names it)
    missing = [c for c, _, _ in every if c not in commands]
    if missing:
        raise FormError(f"{source}'s action root has no {', '.join(missing)} command")
    fatal = fatal_moves(members, ai_global, root, [c for c, _, _ in every if c not in FATAL_KEPT.get(name, ())])
    if fatal:  # (design-form-kinds-families-0143 R2)
        raise FormError(f"{source}'s move ends the actor: " + ", ".join(f"{c} {t}" for c, t in fatal))
    asked = asked_verbs(members, ai_global, bsa, ref_to_member, {c.split(":")[0]: v for c, v, _ in every})
    unasked = [c for c, v, root_only in every
               if not root_only and v not in asked and c not in P1_KEPT.get(name, ())]
    if unasked:
        raise FormError(f"no AI of {source} asks {', '.join(unasked)}")
    attack_plan(members, source, name, flatten, ref_to_member)  # (its attack is a body sensor: design-form-attack A1)
    refused = refused_nodes(members, ai_global, bsa, sched, ref_to_member, every)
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
# K2 (fable-gate-0140c round 2, design-fix-carry-form): nor a `LiftableRef`: our Link's picker must never offer Lift
# beside another player's form. None of the 20 kinds' enemies has one (romfs, every FORMS enemy's merged ActorParam,
# read 12-04; Enemy_BabyDodongo has a LifterRef, the lifter side); dropped so a later kind cannot bring one.
COPY_VARIANT = True
COPY_DROP_COMPONENTS = ("SensorHitRef", "LiftableRef")


def copy_name(form_name):
    """CoopForm_<X> -> CoopFormCopy_<X> (the hook's CoopFormCopies::CopyActorFor makes the same name)."""
    prefix = "CoopForm_"
    if not form_name.startswith(prefix):
        raise FormError(f"{form_name} is not a form actor name")
    return "CoopFormCopy_" + form_name[len(prefix):]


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
    own_shooter = shooter_path(form_name)
    if own_shooter in files and comps.get("ShooterRef") == "?" + own_shooter:
        # (R3: the copy shoots the shot's copy, which hits nothing)
        out[shooter_path(name)] = _repoint_shooter(byml.loads(files[own_shooter]), shot_copy_name(form_name))
        comps["ShooterRef"] = "?" + shooter_path(name)
    holder = comps.get("ActorHolderRef")
    if form_name in FORM_HOLDER_SHOTS and holder and holder[1:] in files:
        # (actions-all P4: the copy's holder makes the bubble's copy, which hits nothing)
        doc, _ = _repoint_actor(byml.loads(files[holder[1:]]), shot_name(form_name), shot_copy_name(form_name),
                                lambda r: r)
        out[_own_like(holder[1:], name)] = byml.dumps(doc)
        comps["ActorHolderRef"] = "?" + _own_like(holder[1:], name)
    out[actor_param_path(name)] = byml.dumps({"Components": comps})
    return name, out


# design-form-kinds-families-0143 R3 (F7, phase 4): a shooter's shot is a second actor its Shooter component makes
# (ShooterParam ShootableActorSettings[].Actor; the attack command runs ExecuteShooterPrepareWithTarget + OneShotShooterShoot).
# The form's Shooter names its own shot, CoopFormShot_<X>: the shot's pack with its attack re-authored as the form's
# body is (attack_plan / form_attack_files: EnemyAttack -> PlayerAttack, its own SensorHitParam); a shot whose sensor
# is AttackAll (the Octorok's nut: it already hits enemies and players alike, as a reflected nut does) keeps it. The
# copy's Shooter names CoopFormShotCopy_<X> (no SensorHitRef: it hits nothing, as the copy); the Foe and the Villain
# keep the enemy's own Shooter (FOE_KEEP_COMPONENTS, VILLAIN_KEEP_COMPONENTS). One shot per kind, named here so the
# build can fetch its pack (forms_game_files); a Shooter naming another shot leaves the kind out (FormError).
FORM_SHOTS = {
    "CoopForm_Octorok": "Octorok_Bullet",
    "CoopForm_Moblin_Club": "Enemy_MoblinClub_ShockWave",
    "CoopForm_Bubble_Green": "Bubble_Green_Bullet_Aura",
}
# design-form-actions-all P4 (appendix A2): the two shot kinds of the first 20.
# - Dodongo (F9): its fire's damage is its own Atk sensor body `Bullet` (A1 re-authors it with the body); its Shooter's
#   actor Dodongo_Bullet_Fire is a side-less fire element (ChemicalElement only): kept, no authoring. FORM_SHOTS_KEPT names
#   the one shot such a kind's kept Shooter may make; any other leaves the kind out (form_shooter_files).
# - Big Octo (F10): its bubbles are not a Shooter's but its ActorHolder's (ActorHolderRef, setting Shabom ->
#   Enemy_Shabom_BigOctoChild, a whole enemy: $parent Enemy_Shabom, its own brain). The form's holder names the form's
#   own bubble CoopFormShot_<X> (build_shots with the player's AffiliationRef, FORM_DROP_COMPONENTS dropped: the bubble's
#   own brain flies it at the form's targets, N6); the copy's holder its copy (no SensorHitRef); the Foe and the Villain
#   keep the enemy's holder (FOE_KEEP_COMPONENTS, VILLAIN_KEEP_COMPONENTS). Could fail (accepted, A2): the Big Octo's
#   ShabomBreak body (HitOnlyEnemy) no longer pops a player-side bubble on touch: they live their AliveTime (480 frames).
FORM_SHOTS_KEPT = {"CoopForm_Dodongo": "Dodongo_Bullet_Fire"}
FORM_HOLDER_SHOTS = {"CoopForm_MiddleBoss_BigOcto": "Enemy_Shabom_BigOctoChild"}
# A holder shot whose ActorParam's $parent is in another pack (F10: the bubble's Enemy_Shabom): that pack is read too,
# its members under the shot's own (the shot's win).
FORM_SHOT_PARENTS = {"Enemy_Shabom_BigOctoChild": "Enemy_Shabom"}
SHOOTER_DIR, SHOOTER_SUFFIX = "Component/ShooterParam/", ".game__component__ShooterParam.bgyml"
SHOT_ACTOR_REF = "Work/Actor/{}.engine__actor__ActorParam.gyml"


def shot_name(form_name):
    """CoopForm_<X> -> CoopFormShot_<X> (the form's own shot)."""
    prefix = "CoopForm_"
    if not form_name.startswith(prefix):
        raise FormError(f"{form_name} is not a form actor name")
    return "CoopFormShot_" + form_name[len(prefix):]


def shot_copy_name(form_name):
    """CoopForm_<X> -> CoopFormShotCopy_<X> (the copy's shot: no hits)."""
    return "CoopFormShotCopy_" + shot_name(form_name)[len("CoopFormShot_"):]


def form_shot_source(form_name):
    """The game actor form form_name's own shot is made from (a Shooter's, FORM_SHOTS, or a holder's,
    FORM_HOLDER_SHOTS); None for a kind with no shot of its own."""
    return FORM_SHOTS.get(form_name) or FORM_HOLDER_SHOTS.get(form_name)


def form_shot_packs():
    """The game actors whose packs the shots are made from (each shot, then each FORM_SHOT_PARENTS parent)."""
    shots = list(FORM_SHOTS.values()) + list(FORM_HOLDER_SHOTS.values())
    return shots + [FORM_SHOT_PARENTS[s] for s in shots if s in FORM_SHOT_PARENTS]


def _own_like(src, actor):
    """src's member path with its file stem replaced by actor (same dir, same suffix)."""
    d, f = src.rsplit("/", 1)
    dot = f.find(".")
    return f"{d}/{actor}{f[dot:] if dot >= 0 else ''}"


def _repoint_actor(node, old, new, ref_to_member):
    """(node with every ref to actor old's ActorParam, or the bare name old, made actor new's; count changed)."""
    if isinstance(node, dict):
        out, n = {}, 0
        for k, v in node.items():
            out[k], c = _repoint_actor(v, old, new, ref_to_member)
            n += c
        return out, n
    if isinstance(node, list):
        out, n = [], 0
        for v in node:
            v2, c = _repoint_actor(v, old, new, ref_to_member)
            out.append(v2)
            n += c
        return out, n
    if isinstance(node, str):
        if node == old:
            return new, 1
        if node.endswith("ActorParam.gyml") or node.endswith("ActorParam.bgyml"):
            if ref_to_member(node) == ref_to_member(SHOT_ACTOR_REF.format(old)):
                return SHOT_ACTOR_REF.format(new), 1
    return node, 0


def form_holder_files(members, source, name, flatten, ref_to_member):
    """(member, bytes) of form name's own ActorHolderParam naming its bubble shot_name(name) where the enemy's names
    FORM_HOLDER_SHOTS[name] (the rest, MaxActors and IsAutoRecreate, as the enemy's); None for another kind.
    FormError when the enemy has no holder or its holder never names that actor."""
    want = FORM_HOLDER_SHOTS.get(name)
    if not want:
        return None
    src = ref_to_member(dict(flatten(members, source)).get("ActorHolderRef"))
    if not src or src not in members:
        raise FormError(f"{source} has no ActorHolderParam in its pack (FORM_HOLDER_SHOTS)")
    doc, n = _repoint_actor(_merged(src, ref_to_member, members), want, shot_name(name), ref_to_member)
    if not n:
        raise FormError(f"{source}'s ActorHolder never makes {want} (FORM_HOLDER_SHOTS)")
    return _own_like(src, name), byml.dumps(doc)


def holder_source(members, source, flatten, ref_to_member):
    """The enemy's own ActorHolderParam member (the size table's source), or None."""
    return ref_to_member(dict(flatten(members, source)).get("ActorHolderRef"))


def check_form_holder(files, name, actor_param_path, ref_to_member):
    """A FORM_HOLDER_SHOTS form's holder must name its own bubble and never the enemy's (whose attack sensor is on
    EnemyAttack: it would hurt players, not enemies); a FORM_DROP_HOLDER kind's form, Foe and Villain have none.
    FormError else."""
    comps = (byml.loads(files[actor_param_path(name)]) or {}).get("Components") or {}
    if drops_holder(name) and comps.get("ActorHolderRef"):
        raise FormError(f"{name} keeps an ActorHolder (FORM_DROP_HOLDER)")
    want = FORM_HOLDER_SHOTS.get(name)
    if not want:
        return
    own = ref_to_member(comps.get("ActorHolderRef"))
    if not own or own not in files:
        raise FormError(f"{name}'s ActorHolder is not its own")
    _, enemy_refs = _repoint_actor(byml.loads(files[own]), want, want, ref_to_member)
    _, own_refs = _repoint_actor(byml.loads(files[own]), shot_name(name), shot_name(name), ref_to_member)
    if enemy_refs or not own_refs:
        raise FormError(f"{name}'s ActorHolder still makes {want}, not {shot_name(name)}")


def shooter_path(actor):
    """The ShooterParam member of the actor's own Shooter."""
    return f"{SHOOTER_DIR}{actor}{SHOOTER_SUFFIX}"


def _repoint_shooter(doc, actor):
    """ShooterParam doc (merged) with every ShootableActorSettings entry naming actor, as bytes."""
    doc = dict(doc)
    doc["ShootableActorSettings"] = [dict(e, Actor=SHOT_ACTOR_REF.format(actor)) if isinstance(e, dict) else e
                                     for e in doc.get("ShootableActorSettings") or []]
    return byml.dumps(doc)


def shooter_actors(members, source, flatten, ref_to_member):
    """The actors enemy source's Shooter makes (its merged ShooterParam's ShootableActorSettings, by name); [] when it
    has no Shooter."""
    src = ref_to_member(dict(flatten(members, source)).get("ShooterRef"))
    if not src:
        return []
    if src not in members:
        raise FormError(f"{source}'s ShooterParam is not in its pack")
    out = []
    for e in _merged(src, ref_to_member, members).get("ShootableActorSettings") or []:
        actor = ref_to_member(e.get("Actor")) if isinstance(e, dict) else None
        out.append(actor.split("/")[-1].split(".")[0] if actor else None)
    return out


def form_shooter_files(members, source, name, flatten, ref_to_member):
    """(member, bytes) of form name's own ShooterParam naming its shot (R3), for a FORM_SHOTS kind; else None.
    FormError when the enemy's Shooter does not make exactly the shot FORM_SHOTS names."""
    want = FORM_SHOTS.get(name)
    if not want:
        kept = FORM_SHOTS_KEPT.get(name)
        if kept:
            shots = shooter_actors(members, source, flatten, ref_to_member)
            if shots != [kept]:
                raise FormError(f"{source}'s Shooter makes {shots}, not {kept} (FORM_SHOTS_KEPT)")
        return None
    shots = shooter_actors(members, source, flatten, ref_to_member)
    if shots != [want]:
        raise FormError(f"{source}'s Shooter makes {shots}, not {want} (FORM_SHOTS)")
    src = ref_to_member(dict(flatten(members, source))["ShooterRef"])
    return shooter_path(name), _repoint_shooter(_merged(src, ref_to_member, members), shot_name(name))


def build_shots(shot_members, shot_source, form_name, flatten, ref_to_member, actor_param_path, shared=None,
                affiliation=None, extra_files=None):
    """{shot actor: {member path: bytes}} of form form_name's shot (shot_name) and its copy's (shot_copy_name), from the
    game's shot shot_source (its pack shot_members): the shot's files less its own ActorParam, a flat ActorParam of its
    own; the form's shot has its EnemyAttack sensors re-authored as the form's body (attack_plan, form_attack_files;
    shared as build_form's), the copy's has no COPY_DROP_COMPONENTS. A shot with no EnemyAttack sensor (AttackAll: it
    hits enemies already) keeps its sensors. A holder's shot (FORM_HOLDER_SHOTS, a whole enemy: the Big Octo's bubble)
    is on the player's side as the form is: `affiliation` (the player's AffiliationRef) replaces its own, its
    FORM_DROP_COMPONENTS are dropped and `extra_files` (the affiliation's members) are added."""
    shared = shared or {}
    comps = dict(flatten(shot_members, shot_source))
    if affiliation:
        comps["AffiliationRef"] = affiliation
        for k in FORM_DROP_COMPONENTS:
            comps.pop(k, None)
    if not comps.get("PhysicsRef"):
        raise FormError(f"{shot_source} has no PhysicsParam (not a shot this rule knows)")
    name = shot_name(form_name)
    files = {k: v for k, v in shot_members.items() if k != actor_param_path(shot_source)}
    for k, v in (extra_files or {}).items():
        files.setdefault(k, v)
    try:
        plan = attack_plan(shot_members, shot_source, name, flatten, ref_to_member, shared)
    except FormError:
        plan = None  # (AttackAll: kept as the game authors it)
    if plan:
        attack, comps["PhysicsRef"], comps["SensorHitRef"] = form_attack_files(shot_members, plan, shared,
                                                                               ref_to_member)
        files.update(attack)
    form_files = dict(files)
    form_files[actor_param_path(name)] = byml.dumps({"Components": comps})
    if plan:
        check_form_attack(form_files, name, actor_param_path, ref_to_member, shared)
    copy_comps = {k: v for k, v in comps.items() if k not in COPY_DROP_COMPONENTS}
    copy_files = dict(files)
    copy_files[actor_param_path(shot_copy_name(form_name))] = byml.dumps({"Components": copy_comps})
    return {name: form_files, shot_copy_name(form_name): copy_files}


def shot_attack_sources(shot_members, shot_source, form_name, flatten, ref_to_member, shared=None):
    """attack_sources of form form_name's shot (none when it keeps the game's sensors)."""
    try:
        return attack_sources(shot_members, shot_source, shot_name(form_name), flatten, ref_to_member, shared)
    except FormError:
        return {}


# The strip's names (A #105 01:35): each form's enemy as the game itself names it, in every language the romfs has.
# Each Mals archive (romfs/Mals/<code>.Product.<n>.sarc.zs: USen, JPja, EUfr ...) holds ActorMsg/Enemy.msbt, whose
# label <enemy>_Name is the enemy's name as the game shows it ("Enemy_IronKnuckle_Black_Name": "Iron Knuckle" in
# USen). Its grammar tags (gender, article) are left out: only the text. Written to NAMES_FILE beside
# coop_puppet.json, one "<form actor>\t<Mals code>\t<name>" line each (UTF-8); the hook's coop_enemy_forms_ui.h
# ParseFormNames reads it and shows the game's language (its font set has those letters).
NAMES_FILE = "coop_form_names.txt"
NAMES_MSBT = "ActorMsg/Enemy.msbt"
MALS_SUFFIX = ".sarc.zs"


# design-form-attack A3p (appendix Part C, mechanism 2; review-0140-e 02:15 change 2; D3 step 1): the copy a VICTIM's game shows
# for an attacking formed player while PvP is on, `CoopFormFoe_<X>`. The game of the body that is hit makes the hit: the Foe is
# the form's files with the ENEMY's own attack authoring back, so the swing the victim sees touches their real Link exactly as
# that enemy's (hearts, armour, guard, knockback, the ReDead / Gibdo grab), with no number of ours:
# (a) its attack sensors are the enemy's own files (EnemyAttack, their own masks); its attack collection is its own copy of the
#     enemy's with only `LayerHitMask: HitToPlayer` (PhiveConfig LayerHitMaskSensorCollection HitToPlayer = Player,
#     CustomReceiver; the game's own Player-only mask, Enemy_BabyDodongo's _Atk: EnemyAttackReceipt also reaches TgtHitAll and
#     Tree, C16); its SensorHitRef is the enemy's own; (1a-2, review-0140-e-2 n1: which of a sensor's own EnableLayerHitMask
#     and its collection's mask wins is not read) an attack sensor with its own mask other than HitToPlayer (Enemy_ReDead /
#     Enemy_Gibdo _AtkCondition, _Arm_00-03, _Stomach: EnemyAttackReceipt) gets the Foe's own copy with only that key
#     HitToPlayer (a subset: it can only narrow, layer Player stays);
# (b) its AffiliationRef is the enemy's own;
# (c) (design-form-damage D2 step 2, replaces A3p's "every target sensor NoHit") its hurt (target) sensors are the enemy's own
#     files, untouched (LayerSensor Enemy, their own masks and collections: EnemyReceipt / HitAll): a sword, shot or bomb hits
#     the enemy-sized body with the enemy's own pairing; the form's step-3c Player authoring never reaches the Foe (those
#     files are the form's own, not in the Foe's pack). Its LifeRef is its own LifeParam: the enemy's own file (its `$parent`
#     and DamageParameters kept: the enemy's defence) whose LifeParameters is its own copy with `MaxLife: 1000` (N4: the
#     hitter's count on the Foe is never clamped by a small enemy life; the form's real life is on the form's game, D1);
# (d) DropRef, ActorGameDataSetting, PerceptionReceiverRef stay dropped; AttentionSenderRef is the enemy's own (lock-on and
#     Navi pick the body the player sees); its GameParameterTable / EnemyCommonParam are the form's (D2 step 1: no kill).
# Its PhysicsParam and ControllerSet are its own (named after it); the form's own A1 files are not in its pack.
# (D2 step 3, Split (3)) A kind whose Foe must not attack (Like Like, NC4: where its swallow keeps the shield / tunic is not
# read; a Foe never dies on the victim's game, so taken gear would never drop back) still has a Foe, so every kind has one
# hit body: each of its attack sensors is its own copy with `LayerSensor: NoHit`, its hurt sensors as (c).
FOE_ATTACK_OFF = ()  # (design-form-grab phase 3: the Like Like's Foe swallows again, FOE_ATTACK_OWN below)
# design-form-grab phase 3 (NG4, G10 / G12): a Like Like Foe swallows and spits a player (its own BasicAttack's grab: the
# game's ride, bites and mash, G1-G5) and takes nothing for good: its AttackRef is its own copy of the enemy's
# AttackParam whose entry 0 lacks the two attributes no ReDead entry has (the theft's only candidate switch, unproven:
# the game's way back is the Like Like's own death drop, which a Foe never has). An AttackParam whose entry 0 shows
# neither attribute (its shape not as read) keeps the old rule: the Foe swings no attack (FOE_ATTACK_OFF_LAYER), said
# by the build's log line. The enemy's own file is never changed.
FOE_ATTACK_OWN = (
    ("Enemy_LikeLike", (3962767906, 3040948153)),
)
FOE_ATTACK_OWN_REASON = ("NC4: its AttackParam entry 0 shows no theft attribute to take out, so its swallow could keep "
                         "the shield / tunic; a Foe never dies on the victim's game, so taken gear would never drop back")
FOE_ATTACK_MASK = "HitToPlayer"
FOE_ATTACK_OFF_LAYER = "NoHit"
FOE_MAX_LIFE = 1000
LIFE_PARAM_DIR, LIFE_PARAM_SUFFIX = "Component/LifeParam/", ".game__component__LifeParam.bgyml"
ATTACK_PARAM_DIR, ATTACK_PARAM_SUFFIX = "GameBalance/AttackParam/", ".game__gamebalance__AttackParam.bgyml"
LIFE_PARAMETERS_DIR, LIFE_PARAMETERS_SUFFIX = "Life/LifeParameters/", ".game__life__LifeParameters.bgyml"
# design-form-kinds-families-0143 R3: and its Shooter (a FORM_SHOTS kind's Foe shoots the enemy's own shot: the victim's
# game owns a PvP hit, design 4.1); no change for a kind whose form keeps the enemy's Shooter.
FOE_KEEP_COMPONENTS = ("SensorHitRef", "AffiliationRef", "AttentionSenderRef", "ShooterRef",
                       "ActorHolderRef")  # the enemy's own (actions-all P4: the Big Octo's own bubbles)
# K2b (fable-gate-0140c-2): a Foe is never liftable either (as COPY_DROP_COMPONENTS' LiftableRef: no kind has one today).
FOE_DROP_COMPONENTS = ("LiftableRef",)


def foe_name(form_name):
    """CoopForm_<X> -> CoopFormFoe_<X>."""
    prefix = "CoopForm_"
    if not form_name.startswith(prefix):
        raise FormError(f"{form_name} is not a form actor name")
    return "CoopFormFoe_" + form_name[len(prefix):]


# Heroes and Villains (docs/heroes-villains.md, "One team"): the Villain, `CoopFormVillain_<X>`, a third variant per kind. It
# is the form itself (its driver, verbs, anchor-facing ActorParam, own SensorHitRef with IsThroughSameAffiliation false, so
# a Hero's PvP strike still lands) with the enemy's own AffiliationRef and AttentionSenderRef kept back as the Foe keeps
# them: the real enemies treat it as one of their own and the player's lock-on and Navi pick the body.
VILLAIN_KEEP_COMPONENTS = ("AffiliationRef", "AttentionSenderRef", "ShooterRef",
                           "ActorHolderRef")  # the enemy's own (R3: its shot too; actions-all P4: its bubbles)
FOE_REFUSED = ()  # kinds with no Foe, so no Villain; none today (Like Like has a Foe that swings no attack, FOE_ATTACK_OFF)


def villain_name(form_name):
    """CoopForm_<X> -> CoopFormVillain_<X>."""
    prefix = "CoopForm_"
    if not form_name.startswith(prefix):
        raise FormError(f"{form_name} is not a form actor name")
    return "CoopFormVillain_" + form_name[len(prefix):]


def make_villain_variant(files, form_name, members, source, flatten, ref_to_member, actor_param_path):
    """(name, {member path: bytes}) of the Villain of form `form_name` from the form's own pack `files` (build_form's
    answer) and the enemy `source`'s pack `members`: the same files, its ActorParam under the Villain's name with the
    enemy's own VILLAIN_KEEP_COMPONENTS (one the enemy has none of is left out). FormError for a FOE_REFUSED kind."""
    name = villain_name(form_name)
    if source in FOE_REFUSED:
        raise FormError(f"{source} has no Foe, so no Villain")
    form_ap = actor_param_path(form_name)
    if form_ap not in files:
        raise FormError(f"{form_name} has no ActorParam")
    comps = dict((byml.loads(files[form_ap]) or {}).get("Components") or {})
    enemy = dict(flatten(members, source))
    if drops_holder(name):
        enemy.pop("ActorHolderRef", None)
    for key in VILLAIN_KEEP_COMPONENTS:
        if enemy.get(key):
            comps[key] = enemy[key]
        else:
            comps.pop(key, None)
    out = {k: v for k, v in files.items() if k != form_ap}
    out[actor_param_path(name)] = byml.dumps({"Components": comps})
    check_villain(out, name, members, source, flatten, actor_param_path, ref_to_member)
    return name, out


def check_villain(files, name, members, source, flatten, actor_param_path, ref_to_member):
    """Raise FormError unless the Villain `files` has the enemy's own AffiliationRef and AttentionSenderRef (as the
    enemy `source` of `members` has them) and its SensorHitRef is its form's own with IsThroughSameAffiliation false."""
    comps = (byml.loads(files[actor_param_path(name)]) or {}).get("Components") or {}
    enemy = dict(flatten(members, source))
    if drops_holder(name):
        enemy.pop("ActorHolderRef", None)
    for key in VILLAIN_KEEP_COMPONENTS:
        if comps.get(key) != (enemy.get(key) or None):
            raise FormError(f"{name}'s {key} is not the enemy's")
    hit = ref_to_member(comps.get("SensorHitRef"))
    if hit == ref_to_member(enemy.get("SensorHitRef")) or hit not in files:
        raise FormError(f"{name}'s SensorHitRef is not its form's own ({hit})")
    if byml.loads(files[hit]).get("IsThroughSameAffiliation") is not False:
        raise FormError(f"{name}'s SensorHitParam passes through its own affiliation")
    check_form_life(files, name, actor_param_path, ref_to_member)  # (Phase 2 (a): never deleted either)


def foe_attack_off(source, members=None, flatten=None, ref_to_member=None):
    """The reason the Foe of enemy `source` swings no attack (FOE_ATTACK_OFF; a FOE_ATTACK_OWN kind whose AttackParam
    entry 0 shows no attribute to take out, when its pack `members` are given), else None."""
    reason = dict(FOE_ATTACK_OFF).get(source)
    if reason is None and source in dict(FOE_ATTACK_OWN) and members is not None:
        if foe_attack_param(members, source, flatten, ref_to_member) is None:
            reason = FOE_ATTACK_OWN_REASON
    return reason


def _is_hash(value, h):
    """`value` names attribute hash `h` (a number, or its decimal / hex text)."""
    value = _num(value)
    if isinstance(value, bool):
        return False
    if isinstance(value, int):
        return value == h
    if isinstance(value, str):
        text = value.strip().lower()
        return text in (str(h), f"{h:#x}", f"{h:08x}")
    return False


def strip_attack_attributes(doc, drop):
    """(a copy of AttackParam `doc` whose entry 0 has none of the attribute hashes `drop`, how many were taken out).
    Entry 0: the first item of the first list of tables in `doc` (`doc` itself when it holds none). An attribute is a
    key named by the hash, a value that is the hash, or a list item that is the hash or a table holding it."""
    out = copy.deepcopy(doc)
    entries = None
    if isinstance(out, list):
        entries = out
    elif isinstance(out, dict):
        entries = next((v for k, v in out.items() if k != "$parent" and isinstance(v, list) and v
                        and isinstance(v[0], dict)), None)
    entry = entries[0] if entries else out
    if not isinstance(entry, dict):
        return out, 0
    hit = lambda v: any(_is_hash(v, h) for h in drop)
    taken = 0
    for key in list(entry):
        value = entry[key]
        if hit(key) or hit(value):
            del entry[key]
            taken += 1
        elif isinstance(value, list):
            kept = [x for x in value if not (hit(x) or (isinstance(x, dict) and any(hit(v) for v in x.values())))]
            taken += len(value) - len(kept)
            entry[key] = kept
    return out, taken


def foe_attack_param(members, source, flatten, ref_to_member):
    """(the enemy's AttackParam member, the Foe's own copy's merged document, attributes taken out) for a FOE_ATTACK_OWN
    kind; None when the enemy names no AttackParam in its pack or its entry 0 shows none of the attributes."""
    drop = dict(FOE_ATTACK_OWN).get(source)
    if not drop:
        return None
    src = ref_to_member(dict(flatten(members, source)).get("AttackRef"))
    if not src or src not in members:
        return None
    doc, taken = strip_attack_attributes(_merged(src, ref_to_member, members), drop)
    return (src, doc, taken) if taken else None


def foe_plan(members, source, form_name, flatten, ref_to_member, shared=None):
    """The Foe's own files' names: {"physics", "controller", "life", "life_parameters": (enemy member, Foe member),
    "targets": {enemy hurt sensor: itself} (the enemy's own, D2), "collections": {enemy collection member: Foe collection
    member} (each EnemyAttackReceipt one an attack sensor uses), "masks": {enemy attack sensor: Foe sensor} (1a-2; for a
    FOE_ATTACK_OFF kind every attack sensor, made NoHit)}, from A1's attack_plan of the enemy. FormError when the enemy's
    LifeParam or its LifeParameters is not in its pack."""
    name = foe_name(form_name)
    plan = attack_plan(members, source, name, flatten, ref_to_member, shared)
    life_src = ref_to_member(dict(flatten(members, source)).get("LifeRef"))
    if not life_src or life_src not in members:
        raise FormError(f"{source} has no LifeParam in its pack")
    lp_src = ref_to_member(_merged(life_src, ref_to_member, members).get("LifeParameters"))
    if not lp_src or lp_src not in members:
        raise FormError(f"{source}'s LifeParam names no LifeParameters in its pack")
    cs = _merged(plan["controller"][0], ref_to_member, members)
    collections = {}
    for e in cs.get("CColSensorNamePathAry") or []:
        src = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if e.get("Name") in plan["collections"] and src not in collections:
            stem = src.split("/")[-1].split(".")[0]
            collections[src] = f"Phive/ContactCollectionSensorParam/{name}_{stem}.phive__ContactCollectionSensorParam.bgyml"
    off = foe_attack_off(source, members, flatten, ref_to_member) is not None
    own_attack = None if off else foe_attack_param(members, source, flatten, ref_to_member)
    masks = {src: own for src, own in plan["sensors"].items()
             if off or _merged(src, ref_to_member, members).get(FORM_SENSOR_OWN_MASK) not in (None, FOE_ATTACK_MASK)}
    return {"name": name, "physics": plan["physics"], "controller": plan["controller"],
            "targets": {src: src for src in plan["targets"]},
            "life": (life_src, f"{LIFE_PARAM_DIR}{name}{LIFE_PARAM_SUFFIX}"),
            "life_parameters": (lp_src, f"{LIFE_PARAMETERS_DIR}{name}{LIFE_PARAMETERS_SUFFIX}"),
            "collections": collections, "attack_names": plan["collections"], "masks": masks, "attack_off": off,
            "attack_param": (own_attack[0], f"{ATTACK_PARAM_DIR}{name}{ATTACK_PARAM_SUFFIX}", own_attack[1])
                            if own_attack else None}


def make_foe_variant(files, form_name, members, source, flatten, ref_to_member, actor_param_path, shared=None):
    """(name, {member path: bytes}) of the Foe of form `form_name` (A3p, above) from the form's own pack `files`
    (build_form's answer) and the enemy `source`'s pack `members` (a FOE_ATTACK_OFF enemy's swings no attack)."""
    shared = shared or {}
    form_ap = actor_param_path(form_name)
    if form_ap not in files:
        raise FormError(f"{form_name} has no ActorParam")
    plan = foe_plan(members, source, form_name, flatten, ref_to_member, shared)
    name = plan["name"]
    form_own = set(attack_sources(members, source, form_name, flatten, ref_to_member, shared))
    form_own |= {k for k in (FORM_ATTACK_COLLECTION, FORM_TARGET_COLLECTION) if k not in members}  # (n2: the form's only)
    form_own |= {own for _, own in life_plan(members, source, form_name, flatten, ref_to_member, shared).values()}
    out = {k: v for k, v in files.items() if k != form_ap and k not in form_own}
    enemy = dict(flatten(members, source))
    if drops_holder(name):
        enemy.pop("ActorHolderRef", None)
    comps = dict((byml.loads(files[form_ap]) or {}).get("Components") or {})
    for key in FOE_KEEP_COMPONENTS:
        if enemy.get(key):
            comps[key] = enemy[key]
        else:
            comps.pop(key, None)
    for key in FOE_DROP_COMPONENTS:
        comps.pop(key, None)
    for src, own in plan["collections"].items():
        doc = _merged(src, ref_to_member, members, shared)
        doc["LayerHitMask"] = FOE_ATTACK_MASK
        out[own] = byml.dumps(doc)
    for src, own in plan["masks"].items():
        doc = _merged(src, ref_to_member, members)
        if plan["attack_off"]:
            doc["LayerSensor"] = FOE_ATTACK_OFF_LAYER
        else:
            doc[FORM_SENSOR_OWN_MASK] = FOE_ATTACK_MASK
        out[own] = byml.dumps(doc)
    for src in plan["targets"]:  # (D2: the enemy's own hurt sensor files; build_form keeps every enemy file)
        if src not in out:
            raise FormError(f"{name} lacks the enemy's hurt sensor {src}")
    own_sensors = dict(plan["masks"])
    life_src, life_own = plan["life"]
    lp_src, lp_own = plan["life_parameters"]
    life = dict(byml.loads(members[life_src]))  # the enemy's own file: its $parent and DamageParameters kept
    life["LifeParameters"] = _work(lp_own)
    out[life_own] = byml.dumps(life)
    lp = _merged(lp_src, ref_to_member, members)
    lp["MaxLife"] = FOE_MAX_LIFE
    out[lp_own] = byml.dumps(lp)
    comps["LifeRef"] = "?" + life_own
    if plan["attack_param"]:  # design-form-grab phase 3: its own AttackParam, entry 0 with no theft attribute
        _, attack_own, attack_doc = plan["attack_param"]
        out[attack_own] = byml.dumps(attack_doc)
        comps["AttackRef"] = "?" + attack_own
    # (the enemy's own attack sensor files are in the form's pack already: it keeps every enemy file but its AI)
    cs_src, _ = plan["controller"]
    cs_own = f"{CONTROLLER_SET_DIR}{name}{CONTROLLER_SET_SUFFIX}"
    cs = _merged(cs_src, ref_to_member, members)
    cs["RigidBodySensorNamePathAry"] = [
        dict(e, FilePath=_work(own_sensors[ref_to_member(e.get("FilePath"))]))
        if isinstance(e, dict) and ref_to_member(e.get("FilePath")) in own_sensors else e
        for e in cs.get("RigidBodySensorNamePathAry") or []]
    cs["CColSensorNamePathAry"] = [
        dict(e, FilePath=_work(plan["collections"][ref_to_member(e.get("FilePath"))]))
        if isinstance(e, dict) and e.get("Name") in plan["attack_names"] else e
        for e in cs.get("CColSensorNamePathAry") or []]
    out[cs_own] = byml.dumps(cs)
    phys_src, _ = plan["physics"]
    phys_own = f"{PHYSICS_DIR}{name}{PHYSICS_SUFFIX}"
    phys = _merged(phys_src, ref_to_member, members)
    phys["ControllerSetPath"] = _work(cs_own)
    out[phys_own] = byml.dumps(phys)
    comps["PhysicsRef"] = "?" + phys_own
    out[actor_param_path(name)] = byml.dumps({"Components": comps})
    check_foe(out, name, actor_param_path, ref_to_member, shared, attack_off=plan["attack_off"])
    check_form_holder(out, name, actor_param_path, ref_to_member)
    return name, out


def check_foe(files, name, actor_param_path, ref_to_member, shared=None, attack_off=False):
    """Raise FormError unless the Foe `files` has its own ControllerSet with hurt sensors on the enemy's layer (Enemy, D2;
    none authored as the Player's: 3c) and whose attack sensors are EnemyAttack with no own mask but HitToPlayer (1a-2)
    (`attack_off`: none on EnemyAttack, D2 step 3), whose attack collections are not EnemyAttackReceipt, its own
    LifeParam with MaxLife FOE_MAX_LIFE, no kill on death (check_defeat) and no LiftableRef (K2b). Returns its attack
    sensor bodies."""
    shared = shared or {}
    comps = (byml.loads(files[actor_param_path(name)]) or {}).get("Components") or {}
    if any(k in comps for k in FOE_DROP_COMPONENTS):
        raise FormError(f"{name} keeps {', '.join(k for k in FOE_DROP_COMPONENTS if k in comps)}")
    life = ref_to_member(comps.get("LifeRef"))
    if life != f"{LIFE_PARAM_DIR}{name}{LIFE_PARAM_SUFFIX}" or life not in files:
        raise FormError(f"{name}'s LifeParam is not its own ({life})")
    lp = ref_to_member(byml.loads(files[life]).get("LifeParameters"))
    if lp not in files or byml.loads(files[lp]).get("MaxLife") != FOE_MAX_LIFE:
        raise FormError(f"{name}'s MaxLife is not {FOE_MAX_LIFE}")
    check_defeat(files, name, actor_param_path, ref_to_member)
    phys = ref_to_member(comps.get("PhysicsRef"))
    cs_path = ref_to_member(_merged(phys, ref_to_member, files).get("ControllerSetPath")) if phys in files else None
    if cs_path != f"{CONTROLLER_SET_DIR}{name}{CONTROLLER_SET_SUFFIX}" or cs_path not in files:
        raise FormError(f"{name}'s ControllerSet is not its own ({cs_path})")
    cs = _merged(cs_path, ref_to_member, files)
    attack = hurt = 0
    for e in cs.get("RigidBodySensorNamePathAry") or []:
        path = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if not path or path not in files:
            continue
        sensor = _merged(path, ref_to_member, files, shared)
        if sensor.get("LayerSensor") == FORM_TARGET_LAYER:
            raise FormError(f"{name}'s sensor {e.get('Name')} is authored as the Player's (the form's 3c reached the Foe)")
        if sensor.get("LayerSensor") == FORM_TARGET_FROM:
            hurt += 1
        if sensor.get("LayerSensor") == FORM_ATTACK_FROM:
            if attack_off:
                raise FormError(f"{name}'s attack sensor {e.get('Name')} still swings ({FORM_ATTACK_FROM})")
            if sensor.get(FORM_SENSOR_OWN_MASK) not in (None, FOE_ATTACK_MASK):
                raise FormError(f"{name}'s attack sensor {e.get('Name')} keeps its own mask "
                                f"{sensor.get(FORM_SENSOR_OWN_MASK)}")
            attack += 1
    for e in cs.get("CColSensorNamePathAry") or []:
        path = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if path and (path in files or path in shared):
            if _merged(path, ref_to_member, files, shared).get("LayerHitMask") == FORM_ATTACK_RECEIPT:
                raise FormError(f"{name}'s attack collection {e.get('Name')} is not {FOE_ATTACK_MASK}")
    if not hurt:
        raise FormError(f"{name} has no {FORM_TARGET_FROM} hurt sensor (it takes no hit)")
    if not attack and not attack_off:
        raise FormError(f"{name} has no {FORM_ATTACK_FROM} sensor")
    return attack


def foe_sources(members, source, form_name, flatten, ref_to_member, shared=None):
    """{the Foe's own file: [the game's files merged into it]} for build.py's size table (as attack_sources)."""
    plan = foe_plan(members, source, form_name, flatten, ref_to_member, shared)
    name = plan["name"]
    packs = (members, shared or {})
    chain = lambda src: [p for p, _ in _chain(src, ref_to_member, *packs)[0]]  # noqa: E731
    out = {f"{PHYSICS_DIR}{name}{PHYSICS_SUFFIX}": chain(plan["physics"][0]),
           f"{CONTROLLER_SET_DIR}{name}{CONTROLLER_SET_SUFFIX}": chain(plan["controller"][0])}
    for src, own in list(plan["collections"].items()) + list(plan["masks"].items()):
        out[own] = chain(src)
    out[plan["life"][1]] = [plan["life"][0]]  # (the enemy's own file, its $parent kept, not merged)
    out[plan["life_parameters"][1]] = chain(plan["life_parameters"][0])
    if plan["attack_param"]:  # design-form-grab phase 3
        out[plan["attack_param"][1]] = chain(plan["attack_param"][0])
    return out


def check_rows_effects(source_row, rows):
    """D4 (A3p's check): every row of a form, its copy and its Foe keeps the enemy's ELink and SLink users (its effects
    and sounds are the enemy's own, started by the action's own animation events). FormError naming the row and key."""
    keys = [k for k in source_row if "ELink" in k or "SLink" in k]
    for row in rows:
        for k in keys:
            if row.get(k) != source_row[k]:
                raise FormError(f"{row.get('__RowId')}'s {k} is not the enemy's")
    return len(keys)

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
